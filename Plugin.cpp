#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>

static constexpr int order = 11, N = 1 << order, bands = 28;
static float bandHz(int b) { return 60.0f * std::pow(16000.0f / 60.0f, b / float(bands - 1)); }

struct Profile { std::array<float, bands> db {}; float level = -20, range = 0; bool valid = false; };

// Average tone, typical level and dynamic range of the non-silent parts
static Profile analyse(const float* x, int len, double sr)
{
    Profile p;
    juce::dsp::FFT fft(order);
    juce::dsp::WindowingFunction<float> window(N, juce::dsp::WindowingFunction<float>::hann);
    std::vector<float> power(N / 2 + 1, 0.0f), levels, d(2 * N);
    for (int s = 0; s + N <= len; s += N / 2)
    {
        double sq = 0;
        for (int i = 0; i < N; ++i) sq += x[s + i] * x[s + i];
        float db = juce::Decibels::gainToDecibels((float) std::sqrt(sq / N));
        if (db < -50.0f) continue;
        levels.push_back(db);
        std::fill(d.begin(), d.end(), 0.0f);
        std::copy(x + s, x + s + N, d.begin());
        window.multiplyWithWindowingTable(d.data(), N);
        fft.performFrequencyOnlyForwardTransform(d.data());
        for (int k = 0; k <= N / 2; ++k) power[k] += d[k] * d[k];
    }
    if (levels.size() < 20) return p;
    float mean = 0;
    for (int b = 0; b < bands; ++b)
    {
        int lo = juce::jlimit(1, N / 2, int(bandHz(b) * 0.89f * N / sr));
        int hi = juce::jlimit(lo, N / 2, int(bandHz(b) * 1.12f * N / sr));
        float sum = 0;
        for (int k = lo; k <= hi; ++k) sum += power[k];
        p.db[b] = 10.0f * std::log10(sum / float((hi - lo + 1) * levels.size()) + 1.0e-12f);
        mean += p.db[b] / bands;
    }
    for (auto& v : p.db) v -= mean;   // compare shape, not loudness
    std::sort(levels.begin(), levels.end());
    p.level = levels[levels.size() / 2];
    p.range = levels[levels.size() * 95 / 100] - p.level;
    p.valid = true;
    return p;
}

class VoiceFit : public juce::AudioProcessor, private juce::Timer
{
public:
    juce::AudioParameterFloat* amount;
    Profile ref, mine;
    std::atomic<bool> learning { false }, dirty { true };

    VoiceFit() : AudioProcessor(BusesProperties().withInput("In", juce::AudioChannelSet::stereo())
                                                 .withOutput("Out", juce::AudioChannelSet::stereo()))
    {
        addParameter(amount = new juce::AudioParameterFloat({ "amount", 1 }, "Amount", 0.0f, 1.0f, 0.7f));
        startTimerHz(10);
    }
    ~VoiceFit() override { stopTimer(); }

    void prepareToPlay(double rate, int block) override
    {
        learning = false;
        sr = rate;
        juce::dsp::ProcessSpec spec { rate, (juce::uint32) block, 2 };
        conv.prepare(spec);
        comp.prepare(spec);
        comp.setAttack(8.0f);
        comp.setRelease(120.0f);
        take.assign(size_t(rate * 30), 0.0f);
        count = 0;
        setLatencySamples(N / 2);
        rebuild();
    }
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& l) const override
    {
        auto o = l.getMainOutputChannelSet();
        return o == l.getMainInputChannelSet() && (o == juce::AudioChannelSet::mono() || o == juce::AudioChannelSet::stereo());
    }

    void processBlock(juce::AudioBuffer<float>& buf, juce::MidiBuffer&) override
    {
        juce::ScopedNoDenormals noDenormals;
        if (learning)
        {
            int n = count;
            for (int i = 0; i < buf.getNumSamples() && n < (int) take.size(); ++i)
                take[n++] = buf.getSample(0, i);
            count = n;
        }
        juce::dsp::AudioBlock<float> block(buf);
        juce::dsp::ProcessContextReplacing<float> ctx(block);
        conv.process(ctx);
        comp.setThreshold(threshold);
        comp.setRatio(ratio);
        comp.process(ctx);
    }

    void startLearning() { count = 0; learning = true; }
    void stopLearning()
    {
        learning = false;
        mine = analyse(take.data(), count, sr);
        dirty = true;
    }
    bool loadReference(const juce::File& file)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r(formats.createReaderFor(file));
        if (r == nullptr) return false;
        int len = (int) juce::jmin<juce::int64>(r->lengthInSamples, juce::int64(r->sampleRate * 90));
        juce::AudioBuffer<float> b(1, len);
        r->read(&b, 0, len, 0, true, false);
        auto p = analyse(b.getReadPointer(0), len, r->sampleRate);
        if (! p.valid) return false;
        ref = p;
        dirty = true;
        return true;
    }

    void getStateInformation(juce::MemoryBlock& m) override
    {
        juce::MemoryOutputStream o(m, false);
        o.writeFloat(amount->get());
        o.write(&ref, sizeof(Profile));
        o.write(&mine, sizeof(Profile));
    }
    void setStateInformation(const void* data, int size) override
    {
        if (size != int(sizeof(float) + 2 * sizeof(Profile))) return;
        juce::MemoryInputStream in(data, (size_t) size, false);
        *amount = in.readFloat();
        in.read(&ref, sizeof(Profile));
        in.read(&mine, sizeof(Profile));
        dirty = true;
    }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "VoiceFit"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.05; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

private:
    void timerCallback() override { if (dirty || std::abs(lastAmount - amount->get()) > 0.005f) rebuild(); }

    // Builds the matching EQ (linear-phase FIR) and compressor settings
    void rebuild()
    {
        dirty = false;
        lastAmount = amount->get();
        bool ready = ref.valid && mine.valid;
        std::array<float, bands> gain {};
        if (ready)
            for (int b = 0; b < bands; ++b)
            {
                float sum = 0; int n = 0;
                for (int j = juce::jmax(0, b - 1); j <= juce::jmin(bands - 1, b + 1); ++j, ++n)
                    sum += ref.db[j] - mine.db[j];
                gain[b] = juce::jlimit(-12.0f, 12.0f, sum / n) * lastAmount;
            }
        std::vector<float> d(2 * N, 0.0f);
        for (int k = 0; k <= N / 2; ++k)
        {
            float hz = juce::jmax(60.0f, float(k * sr / N));
            float pos = juce::jlimit(0.0f, bands - 1.0f, std::log(hz / 60.0f) / std::log(16000.0f / 60.0f) * (bands - 1));
            int b = juce::jmin(bands - 2, int(pos));
            d[2 * k] = juce::Decibels::decibelsToGain(juce::jmap(pos - b, gain[b], gain[b + 1]));
        }
        juce::dsp::FFT fft(order);
        fft.performRealOnlyInverseTransform(d.data());
        juce::AudioBuffer<float> ir(1, N);
        for (int i = 0; i < N; ++i)
            ir.setSample(0, i, d[(i + N / 2) % N] * (0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * i / N)));
        using C = juce::dsp::Convolution;
        conv.loadImpulseResponse(std::move(ir), sr, C::Stereo::no, C::Trim::no, C::Normalise::no);
        threshold = ready ? mine.level : 0.0f;
        ratio = ready ? 1.0f + lastAmount * juce::jlimit(0.0f, 5.0f, (mine.range - ref.range) / 2.0f) : 1.0f;
    }

    juce::dsp::Convolution conv;
    juce::dsp::Compressor<float> comp;
    std::vector<float> take;
    std::atomic<int> count { 0 };
    std::atomic<float> threshold { 0.0f }, ratio { 1.0f };
    double sr = 44100;
    float lastAmount = 0;
};

class Editor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit Editor(VoiceFit& v) : AudioProcessorEditor(v), p(v)
    {
        for (auto* c : std::initializer_list<juce::Component*> { &load, &learn, &knob, &status })
            addAndMakeVisible(c);
        knob.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        knob.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 70, 20);
        attach = std::make_unique<juce::SliderParameterAttachment>(*p.amount, knob);
        status.setJustificationType(juce::Justification::centred);
        load.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser>("Reference vocal", juce::File(), "*.wav;*.mp3;*.flac;*.aif");
            chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                [this](const juce::FileChooser& f)
                {
                    if (f.getResult().existsAsFile())
                        error = p.loadReference(f.getResult()) ? "" : "Couldn't read enough audio from that file";
                });
        };
        learn.onClick = [this]
        {
            if (p.learning) { p.stopLearning(); error = p.mine.valid ? "" : "Not enough signal, try again"; }
            else p.startLearning();
        };
        setSize(380, 300);
        startTimerHz(10);
        timerCallback();
    }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff121218));
        g.setColour(juce::Colours::white);
        g.setFont(24.0f);
        g.drawText("VoiceFit", 0, 10, getWidth(), 30, juce::Justification::centred);
    }
    void resized() override
    {
        load.setBounds(20, 55, 165, 32);
        learn.setBounds(195, 55, 165, 32);
        knob.setBounds(120, 105, 140, 130);
        status.setBounds(10, 245, 360, 44);
    }
private:
    void timerCallback() override
    {
        learn.setButtonText(p.learning ? "Stop learning" : "Learn my voice");
        status.setText(p.learning ? "Play your dry vocal, then press Stop"
                       : error.isNotEmpty() ? error
                       : ! p.ref.valid ? "1. Load a reference vocal"
                       : ! p.mine.valid ? "2. Learn your voice" : "Matched. Adjust Amount to taste",
                       juce::dontSendNotification);
    }
    VoiceFit& p;
    juce::TextButton load { "Load reference" }, learn;
    juce::Slider knob;
    juce::Label status;
    juce::String error;
    std::unique_ptr<juce::SliderParameterAttachment> attach;
    std::unique_ptr<juce::FileChooser> chooser;
};

juce::AudioProcessorEditor* VoiceFit::createEditor() { return new Editor(*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new VoiceFit(); }
