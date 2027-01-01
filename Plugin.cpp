#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
using namespace juce;

static constexpr int order = 10, N = 1 << order, bands = 28, PSOLA_LAT = 2304;
static float bandHz(int b) { return 60.0f * std::pow(16000.0f / 60.0f, b / float(bands - 1)); }
struct Profile { float db[bands] {}; float level = -20, range = 0, space = 0, crest = 16; bool valid = false; };

static Profile analyse(const float* x, int len, double sr, float* delayOut = nullptr)
{
    Profile p;
    dsp::FFT fft(order);
    dsp::WindowingFunction<float> win(N, dsp::WindowingFunction<float>::hann);
    std::vector<float> power(N / 2 + 1), d(2 * N), levels, seq;
    float crestSum = 0;
    for (int s = 0; s + N <= len; s += N / 2)
    {
        double sq = 0; float peak = 0;
        for (int i = 0; i < N; ++i) { sq += x[s + i] * x[s + i]; peak = jmax(peak, std::abs(x[s + i])); }
        float db = Decibels::gainToDecibels((float) std::sqrt(sq / N));
        seq.push_back(db);
        if (db < -50) continue;
        levels.push_back(db);
        crestSum += Decibels::gainToDecibels(peak) - db;
        std::fill(d.begin(), d.end(), 0.0f);
        std::copy(x + s, x + s + N, d.begin());
        win.multiplyWithWindowingTable(d.data(), N);
        fft.performFrequencyOnlyForwardTransform(d.data());
        for (int k = 0; k <= N / 2; ++k) power[k] += d[k] * d[k];
    }
    if (levels.size() < 20) return p;
    float mean = 0;
    for (int b = 0; b < bands; ++b)
    {
        int lo = jlimit(1, N / 2, int(bandHz(b) * 0.89f * N / sr)), hi = jlimit(lo, N / 2, int(bandHz(b) * 1.12f * N / sr));
        float sum = 0;
        for (int k = lo; k <= hi; ++k) sum += power[k];
        p.db[b] = 10.0f * std::log10(sum / float((hi - lo + 1) * levels.size()) + 1.0e-12f);
        mean += p.db[b] / bands;
    }
    for (auto& v : p.db) v -= mean;
    p.crest = crestSum / levels.size();
    // "Space" from phrase-offset decay: after a loud frame, how many ~23ms frames until the
    // level has fallen 12 dB. Slow fall = wet/long tail. Median over offsets, robust to drums.
    {
        std::vector<float> decays;
        for (size_t i = 2; i + 24 < seq.size(); ++i)
        {
            if (seq[i] < -32 || seq[i] < seq[i - 1] || seq[i] < seq[i + 1]) continue; // local peak, loud
            if (seq[i + 6] > seq[i] - 4) continue;                                    // must actually end
            int t = 24;
            for (int j = 1; j <= 24; ++j) if (seq[i + (size_t) j] < seq[i] - 12) { t = j; break; }
            decays.push_back(float(t));
            i += 12;
        }
        if (decays.size() >= 3)
        {
            std::sort(decays.begin(), decays.end());
            float med = decays[decays.size() / 2]; // frames to -12 dB: ~4 dry, ~18 wet
            p.space = jlimit(0.0f, 1.0f, (med - 4.0f) / 14.0f);
        }
        else
        {
            float fall = 0; int falls = 0;
            for (size_t i = 1; i < seq.size(); ++i)
                if (seq[i - 1] > -40 && seq[i] < seq[i - 1] - 1) { fall += jmin(20.0f, seq[i - 1] - seq[i]); ++falls; }
            p.space = falls > 0 ? jlimit(0.0f, 1.0f, (8.0f - fall / falls) / 6.0f) : 0.0f;
        }
        // Echo time: strongest envelope autocorrelation lag in 120-450ms, if it stands out
        if (delayOut != nullptr && seq.size() > 80)
        {
            double mean = 0;
            for (float v : seq) mean += v;
            mean /= double(seq.size());
            const double frameSec = double(N / 2) / sr;
            float bestV = 0; int bestLag = 0;
            for (int lag = int(0.12 / frameSec); lag <= int(0.45 / frameSec); ++lag)
            {
                double ac = 0, e = 1.0e-9;
                for (size_t i = 0; i + (size_t) lag < seq.size(); ++i)
                {
                    double a = jmax(-50.0, double(seq[i])) - mean, b = jmax(-50.0, double(seq[i + (size_t) lag])) - mean;
                    ac += a * b; e += a * a;
                }
                float v = float(ac / e);
                if (v > bestV) { bestV = v; bestLag = lag; }
            }
            *delayOut = bestV > 0.18f ? jlimit(0.12f, 0.45f, float(bestLag * frameSec)) : 0.25f;
        }
    }
    std::sort(levels.begin(), levels.end());
    p.level = levels[levels.size() / 2];
    p.range = levels[levels.size() * 95 / 100] - p.level;
    p.valid = true;
    return p;
}

// Approximate isolation: centre-coherence spectral mask. Mono/centred beat elements still leak;
// this is for analysis, not a clean acapella. v6 adds centre-dominance weighting, a soft vocal-band
// taper, a per-frame noise gate, and time/frequency mask smoothing to cut musical-noise leak.
static std::vector<float> isolate(const AudioBuffer<float>& in, double sr)
{
    const int size = 4096, hop = 1024, len = in.getNumSamples(), bins = size / 2 + 1;
    dsp::FFT fft(12);
    std::vector<float> out((size_t) len), l(2 * size), r(2 * size), w(size), mask((size_t) bins), prev((size_t) bins, 0.0f), mags;
    mags.reserve((size_t) bins);
    for (int i = 0; i < size; ++i) w[i] = 0.5f - 0.5f * std::cos(MathConstants<float>::twoPi * i / size);
    const int right = in.getNumChannels() > 1 ? 1 : 0;
    auto smooth = [](float lo, float hi, float x)
    {
        float t = jlimit(0.0f, 1.0f, (x - lo) / (hi - lo));
        return t * t * (3.0f - 2.0f * t);
    };
    for (int s = 0; s + size <= len; s += hop)
    {
        std::fill(l.begin(), l.end(), 0.0f); std::fill(r.begin(), r.end(), 0.0f);
        for (int i = 0; i < size; ++i) { l[i] = in.getSample(0, s + i) * w[i]; r[i] = in.getSample(right, s + i) * w[i]; }
        fft.performRealOnlyForwardTransform(l.data()); fft.performRealOnlyForwardTransform(r.data());
        mags.clear();
        for (int k = 0; k < bins; ++k)
        {
            float hz = float(k * sr / size);
            if (hz > 120 && hz < 9000) mags.push_back(std::sqrt(l[2*k]*l[2*k] + l[2*k+1]*l[2*k+1]));
        }
        float median = 0.0f;
        if (! mags.empty())
        {
            std::nth_element(mags.begin(), mags.begin() + (int) mags.size() / 2, mags.end());
            median = mags[mags.size() / 2];
        }
        for (int k = 0; k < bins; ++k)
        {
            float a = l[2*k], b = l[2*k+1], c = r[2*k], e = r[2*k+1];
            float sim = jlimit(0.0f, 1.0f, 2.0f * (a*c + b*e) / (a*a + b*b + c*c + e*e + 1.0e-12f));
            float midP = 0.25f * ((a + c) * (a + c) + (b + e) * (b + e));
            float sideP = 0.25f * ((a - c) * (a - c) + (b - e) * (b - e));
            float dom = midP / (midP + sideP + 1.0e-12f);          // 1 = fully centred, 0.5 = uncorrelated
            float hz = float(k * sr / size);
            float band = smooth(70.0f, 170.0f, hz) * (1.0f - smooth(9000.0f, 14000.0f, hz));
            float mag = std::sqrt(midP);
            float gate = mag / (mag + 0.35f * median + 1.0e-12f); // soft-suppress bins under the frame floor
            mask[(size_t) k] = band * gate * sim * sim * std::pow(jlimit(0.0f, 1.0f, (dom - 0.35f) / 0.65f), 1.5f);
        }
        for (int k = 0; k < bins; ++k)
        {
            float a = l[2*k], b = l[2*k+1], c = r[2*k], e = r[2*k+1];
            float m0 = mask[(size_t) jmax(0, k - 1)], m1 = mask[(size_t) k], m2 = mask[(size_t) jmin(bins - 1, k + 1)];
            float m = 0.25f * m0 + 0.5f * m1 + 0.25f * m2;        // frequency smoothing
            m = 0.55f * prev[(size_t) k] + 0.45f * m;             // time smoothing
            prev[(size_t) k] = m;
            l[2*k] = 0.5f * (a + c) * m; l[2*k+1] = 0.5f * (b + e) * m;
        }
        fft.performRealOnlyInverseTransform(l.data());
        for (int i = 0; i < size; ++i) out[s + i] += l[i] * 0.5f;
    }
    return out;
}

struct KeyGuess { int key = 0; float conf = 0, cents = 0, hardness = 0.5f; };
static KeyGuess findKey(const std::vector<float>& x, double sr)
{
    const int size = 8192;
    dsp::FFT fft(13);
    std::vector<float> d(2 * size);
    std::vector<std::pair<float, float>> peaks; // MIDI note, strength
    for (int s = 0; s + size <= (int) x.size(); s += size / 2)
    {
        std::fill(d.begin(), d.end(), 0.0f);
        for (int i = 0; i < size; ++i) d[i] = x[(size_t) (s + i)] * (0.5f - 0.5f * std::cos(MathConstants<float>::twoPi * i / size));
        fft.performFrequencyOnlyForwardTransform(d.data());
        for (int k = jmax(2, int(80 * size / sr)); k < int(1760 * size / sr); ++k)
            if (d[k] > 1.0f && d[k] > d[k - 1] && d[k] >= d[k + 1])
            {
                float a = std::log(d[k - 1] + 1.0e-9f), b = std::log(d[k]), c = std::log(d[k + 1] + 1.0e-9f), den = a - 2 * b + c;
                double bin = k + (den < 0 ? 0.5 * (a - c) / den : 0.0);
                peaks.push_back({ float(69 + 12 * std::log2(bin * sr / size / 440.0)), std::sqrt(d[k]) });
            }
    }
    float sx = 0, sy = 0;
    for (auto& p : peaks) { float a = MathConstants<float>::twoPi * p.first; sx += p.second * std::cos(a); sy += p.second * std::sin(a); }
    const float offset = std::atan2(sy, sx) / MathConstants<float>::twoPi;
    float chroma[12] {};
    double devSum = 0, devWeight = 0;
    for (auto& p : peaks)
    {
        const float w = p.second * (p.first < 72.0f ? 1.0f : p.first < 84.0f ? 0.6f : 0.35f);
        chroma[((roundToInt(p.first - offset) % 12) + 12) % 12] += w;
        const float dev = std::abs(p.first - offset - std::round(p.first - offset));
        devSum += w * dev; devWeight += w;
    }
    // Hard-tuned vocals cluster on semitones (small deviation); natural vocals wander.
    const float meanDev = devWeight > 0 ? float(devSum / devWeight) : 0.25f;
    const float hardness = jlimit(0.0f, 1.0f, 1.0f - meanDev / 0.25f);
    const float prof[2][12] = { { 6.35f,2.23f,3.48f,2.33f,4.38f,4.09f,2.52f,5.19f,2.39f,3.66f,2.29f,2.88f },
                                { 6.33f,2.68f,3.52f,5.38f,2.60f,3.53f,2.54f,4.75f,3.98f,2.69f,3.34f,3.17f } };
    float mc = 0; for (float v : chroma) mc += v / 12;
    float score[24] {};
    for (int m = 0; m < 2; ++m)
        for (int k = 0; k < 12; ++k)
        {
            float mp = 0, xy = 0, xx = 1.0e-9f, yy = 0;
            for (float v : prof[m]) mp += v / 12;
            for (int i = 0; i < 12; ++i) { float y = prof[m][i] - mp, c = chroma[(i + k) % 12] - mc; xy += c * y; xx += c * c; yy += y * y; }
            score[k + 12 * m] = xy / std::sqrt(xx * yy);
        }
    int best = 0;
    for (int i = 1; i < 24; ++i) if (score[i] > score[best]) best = i;
    const int rel = best < 12 ? (best + 9) % 12 + 12 : (best - 12 + 3) % 12;
    float second = -1;
    for (int i = 0; i < 24; ++i) if (i != best && i != rel) second = jmax(second, score[i]);
    const float margin = score[best] - second;
    if (score[best] - score[rel] < 0.05f && chroma[rel % 12] > chroma[best % 12]) best = rel;
    return { best, jlimit(0.0f, 1.0f, margin / 0.15f), offset * 100.0f, hardness };
}

// ---LIMITER---
// Lookahead limiter with 4x inter-sample peak estimate
struct Limiter
{
    std::vector<float> line[2], req, held, hist[2];
    float taps[3][8] {};
    int A = 96, dp = 0, gp = 0;
    float ceil = 0.841f, rel = 0.0003f, follow = 1; // -1.5 dBFS
    double sum = 0;
    int latency() const { return A - 1 + 4; }
    void prepare(double sr)
    {
        A = std::max(8, int(sr * 0.002)); rel = 1.0f - std::exp(-1.0f / float(sr * 0.08));
        for (int c = 0; c < 2; ++c) { line[c].assign((size_t) latency(), 0.0f); hist[c].assign(8, 0.0f); }
        req.assign((size_t) A, 1.0f); held.assign((size_t) A, 1.0f);
        sum = A; follow = 1; dp = gp = 0;
        for (int p = 0; p < 3; ++p)
            for (int k = 0; k < 8; ++k)
            {
                double t = 3.14159265358979 * (k - 3 - 0.25 * (p + 1));
                taps[p][k] = float(std::sin(t) / t * (0.5 + 0.5 * std::cos(t / 4.0)));
            }
    }
    void process(float* x, int chans)
    {
        float peak = 0;
        for (int c = 0; c < chans; ++c)
        {
            auto& h = hist[c];
            for (int k = 0; k < 7; ++k) h[(size_t) k] = h[(size_t) (k + 1)];
            h[7] = x[c];
            peak = std::max(peak, std::max(std::abs(h[3]), std::abs(h[4])));
            for (int p = 0; p < 3; ++p)
            {
                float v = 0;
                for (int k = 0; k < 8; ++k) v += taps[p][k] * h[(size_t) k];
                peak = std::max(peak, std::abs(v));
            }
        }
        req[(size_t) gp] = peak > ceil ? ceil / peak : 1.0f;
        float low = 1;
        for (float v : req) low = std::min(low, v);
        follow = std::min(low, follow + rel * (1.0f - follow));
        sum += follow - held[(size_t) gp];
        held[(size_t) gp] = follow;
        gp = (gp + 1) % A;
        const float g = float(sum / A);
        for (int c = 0; c < chans; ++c)
        {
            const float out = line[c][(size_t) dp];
            line[c][(size_t) dp] = x[c];
            x[c] = std::max(-ceil, std::min(ceil, out * g));
        }
        dp = (dp + 1) % latency();
    }
};
// ---END---

class VoiceFit : public AudioProcessor, private Timer
{
public:
    AudioParameterFloat *amount, *reverbAmt, *delayAmt, *driveAmt, *width, *gainDb, *strength, *deess, *air;
    AudioParameterBool *tuneOn, *bypass;
    AudioParameterChoice *key, *scale, *mode, *tuneMode;
    std::atomic<bool> isolated { false };
    std::atomic<float> conf { 0 }, cents { 0 }, hardness { 0.5f }, widthEst { 0.2f }, spaceEst { 0.5f }, delayEst { 0.25f };
    std::atomic<int> saved { 0 };
    CriticalSection lock;                  // never taken on the audio thread
    Profile ref, mine;
    std::vector<float> wave;
    String songName, error;
    std::atomic<int> busy { 0 };
    std::atomic<bool> learning { false }, playing { false }, dirty { true };

    VoiceFit() : AudioProcessor(BusesProperties().withInput("In", AudioChannelSet::stereo()).withOutput("Out", AudioChannelSet::stereo()))
    {
        auto knob = [this](AudioParameterFloat*& p, const char* id, const char* name, float lo, float hi, float def)
        { addParameter(p = new AudioParameterFloat({ id, 1 }, name, lo, hi, def)); };
        knob(amount, "amount", "Amount", 0, 1, 0.76f);
        knob(reverbAmt, "reverb", "Reverb", 0, 1, 0.15f);
        knob(delayAmt, "delay", "Delay", 0, 1, 0.08f);
        knob(driveAmt, "drive", "Distortion", 0, 1, 0.1f);
        knob(width, "width", "Width", 0, 1, 0.2f);
        knob(gainDb, "gain", "Vocal Volume", -12, 12, 0); // dB, primary vocal level control
        addParameter(tuneOn = new AudioParameterBool({ "tune", 1 }, "Tuning", true));
        addParameter(bypass = new AudioParameterBool({ "bypass", 1 }, "Bypass", false));
        addParameter(key = new AudioParameterChoice({ "key", 1 }, "Key", { "C","C#","D","D#","E","F","F#","G","G#","A","A#","B" }, 0));
        addParameter(scale = new AudioParameterChoice({ "scale", 1 }, "Scale", { "Major", "Minor", "Chromatic" }, 0));
        knob(strength, "strength", "Tune strength", 0, 1, 1.0f);
        knob(deess, "deess", "De-ess", 0, 1, 0.5f);
        knob(air, "air", "Air", 0, 1, 0.0f);
        addParameter(mode = new AudioParameterChoice({ "mode", 1 }, "Mode", { "Lead", "Double", "Adlib" }, 0));
        addParameter(tuneMode = new AudioParameterChoice({ "tuneMode", 1 }, "Tuning mode", { "Built-in", "Auto-Tune Pro 11", "Off" }, 1)); // Pro 11 is the recommended/default mode
        MemoryBlock m;
        if (folder().getChildFile("voice.bin").loadFileAsData(m) && m.getSize() == sizeof(Profile)) m.copyTo(&mine, 0, sizeof(Profile));
        startTimerHz(10);
    }
    ~VoiceFit() override { stopTimer(); pool.removeAllJobs(true, 20000); }

    void prepareToPlay(double rate, int block) override
    {
        while (busy == 2) Thread::sleep(5);   // let voice analysis finish before resizing its buffer
        const ScopedLock sl(lock);
        learning = false; playing = false;
        sr = rate;
        dsp::ProcessSpec spec { rate, (uint32) jmax(1, block), 2 };
        conv.prepare(spec); conv.reset();
        comp.prepare(spec); comp.setAttack(5.0f); comp.setRelease(90.0f);
        verb.setSampleRate(rate); verb.reset();
        for (auto* b : { &tuneBuf, &dryBuf, &olaBuf }) { b->setSize(2, 8192); b->clear(); }
        wsum.assign(8192, 0.0f);
        echo.setSize(2, int(rate * 0.55) + 1); echo.clear();
        haas.assign(size_t(rate * 0.012) + 1, 0.0f);
        take.assign(size_t(rate * 30), 0.0f);
        pitch.assign(2048, 0.0f);
        inPos = 0; nextFrame = 0; anaMark = synMark = 2048.0; markCount = 0;
        for (int i = 0; i < 128; ++i) { framePeriod[i] = 0; frameConf[i] = 0; frameTimes[i] = -1; }
        lim.prepare(rate); dryE = wetE = outE = 0; autoGain = matchGain = 1;
        pos = ePos = hPos = pFill = count = 0;
        phase = mix = sib = half = 0; ratio = target = 1; lowState = 0;
        pitchLow = voiceConf = 0; noteCount = candCount = 0; lastSnapped = candSnapped = -999; smoothNote = -1.0f;
        // Start loud enough for a quiet voice instead of ramping up over the first seconds:
        // seed auto-gain from the learned voice level toward a -15 dB median frame level.
        if (mine.valid) autoGain = jlimit(0.5f, 5.0f, Decibels::decibelsToGain(jlimit(-2.0f, 8.0f, -15.0f - mine.level)) * Decibels::decibelsToGain(9.0f * amount->get()));
        setLatencySamples(PSOLA_LAT + N / 2 + lim.latency());
        rebuild();
    }
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& l) const override
    {
        auto o = l.getMainOutputChannelSet();
        return o == l.getMainInputChannelSet() && (o == AudioChannelSet::mono() || o == AudioChannelSet::stereo());
    }

    void processBlock(AudioBuffer<float>& buf, MidiBuffer&) override
    {
        ScopedNoDenormals noDenormals;
        const int n = buf.getNumSamples(), chans = jmin(2, buf.getNumChannels());
        if (n == 0 || chans == 0 || take.empty()) return;
        if (learning)
        {
            int c = count;
            for (int i = 0; i < n && c < (int) take.size(); ++i) take[(size_t) c++] = buf.getSample(0, i);
            count = c;
        }
        const float amt = amount->get();
        const bool tune = tuneMode->getIndex() == 0 && tuneOn->get(), off = bypass->get(); // Pro 11 mode: Antares slot before VoiceFit, no double-tuning
        // Built-in tuner: streaming PSOLA. Offline test on Shayan's Slow Talk vocal section:
        // granular delay-modulation median pitch deviation 39-44 cents, PSOLA 9 cents.
        int p = pos;
        for (int i = 0; i < n; ++i, p = (p + 1) & 8191)
        {
            for (int c = 0; c < chans; ++c)
            {
                const float x = buf.getSample(c, i);
                tuneBuf.setSample(c, p, x); dryBuf.setSample(c, p, x);
            }
            if (chans == 1) { tuneBuf.setSample(1, p, buf.getSample(0, i)); dryBuf.setSample(1, p, buf.getSample(0, i)); }
            const int64 cur = inPos++;
            while (nextFrame + 1024 <= cur) { detectFrame(nextFrame, chans); nextFrame += 256; }
            const int64 outPos = cur - PSOLA_LAT;
            if (tune)
            {
                while (anaMark <= double(outPos + 768))
                {
                    const float period = periodAt(anaMark);
                    if (period <= 0) { anaMark += 256; continue; }
                    if (markCount < 512) marks[markCount++] = anaMark;
                    else { std::memmove(marks, marks + 1, sizeof(double) * 511); marks[511] = anaMark; }
                    anaMark += period;
                }
                while (synMark <= double(outPos + 384))
                {
                    float ratio = 1.0f;
                    const float period = periodAt(synMark, &ratio);
                    if (period <= 0)
                    {
                        const int L = 512, half = 256;
                        const int64 start = int64(synMark) - half;
                        for (int j = 0; j < L; ++j)
                        {
                            const int64 t = start + j;
                            if (t < 0) continue;
                            const float w = 0.5f - 0.5f * std::cos(MathConstants<float>::twoPi * float(j) / float(L));
                            for (int c = 0; c < chans; ++c)
                                olaBuf.setSample(c, int(t & 8191), olaBuf.getSample(c, int(t & 8191)) + tuneBuf.getSample(c, int(t & 8191)) * w);
                            wsum[(size_t) (t & 8191)] += w;
                        }
                        synMark += 256;
                    }
                    else
                    {
                        const int L = int(std::round(2.0f * period)), half = L / 2;
                        double am = synMark, bd = 1.0e18;
                        for (int m = 0; m < markCount; ++m)
                        {
                            const double d = std::abs(marks[m] - synMark);
                            if (d < bd) { bd = d; am = marks[m]; }
                        }
                        const int64 start = int64(std::round(synMark)) - half;
                        const int64 src = int64(std::round(am)) - half;
                        for (int j = 0; j < L; ++j)
                        {
                            const int64 t = start + j;
                            if (t < 0) continue;
                            const float w = 0.5f - 0.5f * std::cos(MathConstants<float>::twoPi * float(j) / float(L));
                            for (int c = 0; c < chans; ++c)
                                olaBuf.setSample(c, int(t & 8191), olaBuf.getSample(c, int(t & 8191)) + tuneBuf.getSample(c, int((src + j) & 8191)) * w);
                            wsum[(size_t) (t & 8191)] += w;
                        }
                        synMark += period / ratio;
                    }
                }
            }
            else
            {
                // Keep mark timelines current so switching to Built-in does not jump
                if (anaMark < double(outPos + 768)) anaMark = double(outPos + 768);
                if (synMark < double(outPos + 384)) synMark = double(outPos + 384);
            }
            for (int c = 0; c < chans; ++c)
            {
                float y;
                if (outPos < 0) y = 0.0f;
                else if (tune && wsum[(size_t) (outPos & 8191)] > 0.2f)
                    y = olaBuf.getSample(c, int(outPos & 8191)) / wsum[(size_t) (outPos & 8191)];
                else
                    y = dryBuf.getSample(c, int(outPos & 8191));
                buf.setSample(c, i, y);
            }
            if (outPos >= 0)
            {
                olaBuf.setSample(0, int(outPos & 8191), 0.0f);
                olaBuf.setSample(1, int(outPos & 8191), 0.0f);
                wsum[(size_t) (outPos & 8191)] = 0.0f;
            }
        }
        dsp::AudioBlock<float> block = dsp::AudioBlock<float>(buf).getSubsetChannelBlock(0, (size_t) chans);
        dsp::ProcessContextReplacing<float> ctx(block);
        conv.process(ctx);
        // De-esser: turns down the highs only when they dominate
        const float coef = 1.0f - std::exp(-MathConstants<float>::twoPi * 5500.0f / float(sr));
        for (int i = 0; i < n; ++i)
        {
            float x = buf.getSample(0, i);
            lowState += coef * (x - lowState);
            float high = x - lowState;
            sib += 0.01f * (std::abs(high) / (std::abs(x) + 0.001f) - sib);
            float cut = jlimit(0.0f, 0.85f, jlimit(0.0f, 0.6f, (sib - 0.5f) * 2.0f) * deess->get() * 2.0f);
            for (int c = 0; c < chans; ++c) buf.setSample(c, i, buf.getSample(c, i) - cut * high);
        }
        comp.setThreshold(threshold); comp.setRatio(compRatio);
        comp.process(ctx);
        const int md = mode->getIndex();
        const float space = md == 1 ? 0.4f : md == 2 ? 1.5f : 1.0f, echoes = md == 1 ? 0.3f : md == 2 ? 1.8f : 1.0f;
        const float drive = 1.0f + 12.0f * driveAmt->get() * amt;
        const float dl = delayAmt->get() * amt * 0.6f * echoes, wd = width->get() * amt * (md == 1 ? 0.0f : md == 2 ? 0.8f : 0.5f);
        const int eLen = echo.getNumSamples(), dTime = jlimit(1, eLen - 1, int(sr * delayEst.load()));
        for (int i = 0; i < n; ++i)
        {
            for (int c = 0; c < chans; ++c)
            {
                float x = buf.getSample(c, i);
                x = std::tanh(x * drive) / std::sqrt(drive);
                float e = echo.getSample(c, (ePos - dTime + eLen) % eLen);
                echo.setSample(c, ePos, x + e * 0.35f);
                buf.setSample(c, i, x + e * dl);
            }
            ePos = (ePos + 1) % eLen;
        }
        Reverb::Parameters rp;
        rp.roomSize = jlimit(0.2f, 0.9f, 0.35f + 0.45f * spaceEst.load()); rp.damping = 0.5f; rp.dryLevel = 0.5f; rp.width = 1.0f;
        rp.wetLevel = jmin(1.0f, reverbAmt->get() * amt * 0.4f * space);
        verb.setParameters(rp);
        if (chans == 2) verb.processStereo(buf.getWritePointer(0), buf.getWritePointer(1), n);
        else verb.processMono(buf.getWritePointer(0), n);
        const float out = Decibels::decibelsToGain(gainDb->get()), airG = air->get();
        const int latency = PSOLA_LAT + N / 2;
        auto dryAt = [&](int c, int i) { return dryBuf.getSample(c, (pos + i - latency + 16384) & 8191); };
        double d2 = 0, w2 = 0;
        for (int i = 0; i < n; ++i) { float a = dryAt(0, i), b = buf.getSample(0, i); d2 += a * a; w2 += b * b; }
        d2 /= n; w2 /= n;
        const float k = 1.0f - std::exp(-float(n / (sr * 1.5)));
        const bool sounding = d2 > 3.0e-5 && w2 > 1.0e-7; // hold the level through silence
        if (sounding)
        {
            dryE = dryE > 0 ? dryE + k * (d2 - dryE) : d2;
            wetE = wetE > 0 ? wetE + k * (w2 - wetE) : w2;
        }
        const bool fitted = fitReady;
        const float wanted = fitted && wetE > 0 ? jlimit(0.125f, 8.0f, float(std::sqrt(dryE / wetE)) * Decibels::decibelsToGain(9.0f * amt)) : 1.0f;
        const float airCoef = 1.0f - std::exp(-MathConstants<float>::twoPi * 8000.0f / float(sr));
        double o2 = 0;
        for (int i = 0; i < n; ++i)
        {
            float side = 0, x[2] {}, w[2] {};
            if (chans == 2)
            {
                side = haas[(size_t) hPos] * wd;
                haas[(size_t) hPos] = 0.5f * (buf.getSample(0, i) + buf.getSample(1, i));
                hPos = (hPos + 1) % (int) haas.size();
            }
            autoGain += 0.00035f * (wanted - autoGain);
            for (int c = 0; c < chans; ++c)
            {
                float v = buf.getSample(c, i) + (c == 0 ? side : -side);
                airLow[c] += airCoef * (v - airLow[c]);
                w[c] = (v + airG * (v - airLow[c])) * autoGain * out;
                x[c] = off ? dryAt(c, i) * matchGain : w[c];
            }
            lim.process(x, chans);
            o2 += x[0] * x[0];
            for (int c = 0; c < chans; ++c) buf.setSample(c, i, x[c]);
        }
        if (sounding && ! off)
        {
            outE = outE > 0 ? outE + k * (o2 / n - outE) : o2 / n;
            if (dryE > 0) matchGain = jlimit(0.125f, 8.0f, float(std::sqrt(outE / dryE)));
        }
        pos = p;
        const SpinLock::ScopedTryLockType tl(playLock);
        if (tl.isLocked() && playing)
        {
            const double step = songRate / sr;
            for (int i = 0; i < n; ++i)
            {
                int a = int(playPos);
                if (a >= song.getNumSamples()) { playing = false; break; }
                const auto& src = isolated && iso.getNumSamples() > a ? iso : song;
                for (int c = 0; c < chans; ++c) buf.setSample(c, i, src.getSample(jmin(c, src.getNumChannels() - 1), a) * 0.7f);
                playPos += step;
            }
        }
    }

    void loadSong(const File& file)
    {
        if (busy != 0) return;
        busy = 1; playing = false;
        pool.addJob([this, file]
        {
            AudioFormatManager formats;
            formats.registerBasicFormats();
            std::unique_ptr<AudioFormatReader> r(formats.createReaderFor(file));
            Profile p; AudioBuffer<float> b, v; KeyGuess k; float delaySec = 0.25f;
            if (r != nullptr && r->sampleRate > 0 && r->lengthInSamples > 8192)
            {
                int len = (int) jmin((int64) r->lengthInSamples, (int64) (r->sampleRate * 240));
                b.setSize(jmin(2, (int) r->numChannels), len);
                r->read(&b, 0, len, 0, true, true);
                if (b.getNumChannels() > 1)
                {
                    double ll = 0, rr = 0, lr = 0;
                    for (int i = 0; i < len; i += 4) { double a = b.getSample(0, i), c = b.getSample(1, i); ll += a * a; rr += c * c; lr += a * c; }
                    const double corr = (ll > 0 && rr > 0) ? lr / std::sqrt(ll * rr) : 1.0;
                    widthEst = jlimit(0.0f, 1.0f, float(1.0 - corr));
                }
                auto vocal = isolate(b, r->sampleRate);
                p = analyse(vocal.data(), len, r->sampleRate, &delaySec);
                k = findKey(vocal, r->sampleRate);
                v.setSize(1, len); v.copyFrom(0, 0, vocal.data(), len);
            }
            {
                const ScopedLock sl(lock);
                if (p.valid)
                {
                    ref = p; songName = file.getFileNameWithoutExtension(); error = {};
                    wave.assign(400, 0.0f);
                    for (int i = 0; i < 400; ++i)
                        wave[(size_t) i] = b.getMagnitude(int((int64) i * b.getNumSamples() / 400), jmax(1, b.getNumSamples() / 400));
                    fitKey = newKey = k.key; conf = k.conf; cents = k.cents; hardness = k.hardness; spaceEst = p.space; delayEst = delaySec; suggest = true; dirty = true;
                }
                else error = "Couldn't read enough vocal from that file";
            }
            if (p.valid) { const SpinLock::ScopedLockType s(playLock); std::swap(song, b); std::swap(iso, v); songRate = r->sampleRate; playPos = 0; }
            busy = 0;
        });
    }
    void togglePlay()
    {
        const SpinLock::ScopedLockType s(playLock);
        if (song.getNumSamples() > 0) { playPos = 0; playing = ! playing; }
    }
    void toggleLearn()
    {
        if (busy != 0) return;
        if (! learning) { count = 0; learning = true; return; }
        learning = false; busy = 2;
        pool.addJob([this]
        {
            auto p = analyse(take.data(), count, sr);
            const ScopedLock sl(lock);
            if (p.valid) { mine = p; error = {}; suggest = true; dirty = true; folder().createDirectory(); folder().getChildFile("voice.bin").replaceWithData(&p, sizeof(Profile)); }
            else error = "Too quiet or short, try Relearn";
            busy = 0;
        });
    }

    static File folder() { return File::getSpecialLocation(File::userApplicationDataDirectory).getChildFile("VoiceFit"); }
    static File presets() { return folder().getChildFile("Presets"); }
    void savePreset()
    {
        String name;
        { const ScopedLock sl(lock); name = File::createLegalFileName(songName); }
        if (name.isEmpty()) return;
        MemoryBlock m;
        getStateInformation(m);
        presets().createDirectory();
        presets().getChildFile(name + ".voicefit").replaceWithData(m.getData(), m.getSize());
        ++saved;
    }
    void loadPreset(const File& f)
    {
        MemoryBlock m;
        if (! f.loadFileAsData(m)) return;
        Profile voice;
        { const ScopedLock sl(lock); voice = mine; }
        setStateInformation(m.getData(), (int) m.getSize());
        const ScopedLock sl(lock);
        if (voice.valid) { mine = voice; dirty = true; }   // your latest voice wins
    }
    float suggestedStrength() const { return jlimit(0.4f, 1.0f, 0.55f + 0.45f * hardness.load()); }
    int suggestedRetune() const { return jlimit(0, 30, roundToInt(30.0f - 26.0f * hardness.load())); }
    void resetToFit()
    {
        const ScopedLock sl(lock);
        set(amount, 0.76f); set(delayAmt, 0.03f + 0.06f * spaceEst.load()); set(width, jlimit(0.05f, 0.6f, 0.1f + 0.4f * widthEst.load())); set(gainDb, 0); set(strength, suggestedStrength()); set(deess, 0.5f); set(air, 0);
        if (ref.valid)
        {
            set(reverbAmt, 0.08f + 0.35f * ref.space);
            set(driveAmt, jlimit(0.0f, 0.5f, (15.0f - ref.crest) / 12.0f));
        }
        if (fitKey >= 0 && conf >= 0.35f) // low-confidence guess never overrides your key
        {
            key->setValueNotifyingHost(key->convertTo0to1(float(fitKey % 12)));
            scale->setValueNotifyingHost(scale->convertTo0to1(float(fitKey / 12)));
        }
    }
    void flipKey()
    {
        const int s = scale->getIndex();
        if (s > 1) return;
        const int k = (key->getIndex() + (s == 1 ? 3 : 9)) % 12;
        key->setValueNotifyingHost(key->convertTo0to1(float(k)));
        scale->setValueNotifyingHost(scale->convertTo0to1(float(1 - s)));
    }
    void getStateInformation(MemoryBlock& m) override
    {
        const ScopedLock sl(lock);
        MemoryOutputStream o(m, false);
        o.writeInt(0x56460006);
        for (auto* p : getParameters()) o.writeFloat(p->getValue());
        o.write(&ref, sizeof(Profile)); o.write(&mine, sizeof(Profile));
        o.writeString(songName);
        o.writeInt(fitKey); o.writeFloat(conf); o.writeFloat(cents); o.writeFloat(hardness); o.writeFloat(widthEst); o.writeFloat(spaceEst); o.writeFloat(delayEst);
    }
    void setStateInformation(const void* data, int size) override
    {
        MemoryInputStream in(data, (size_t) size, false);
        const int magic = size >= 4 ? in.readInt() : 0;
        const int count_ = magic >= 0x56460004 ? 15 : magic == 0x56460003 ? 14 : magic == 0x56460002 ? 10 : 0;
        if (count_ == 0 || size < int(4 + count_ * 4 + 2 * sizeof(Profile))) return;
        for (int i = 0; i < count_; ++i) getParameters()[i]->setValueNotifyingHost(jlimit(0.0f, 1.0f, in.readFloat()));
        const ScopedLock sl(lock);
        Profile r, v;
        in.read(&r, sizeof(Profile)); in.read(&v, sizeof(Profile));
        ref = r;
        if (v.valid) mine = v;
        songName = in.readString();
        if (magic >= 0x56460003) { fitKey = in.readInt(); conf = in.readFloat(); cents = in.readFloat(); }
        else fitKey = -1;
        if (magic >= 0x56460004 && in.getNumBytesRemaining() >= 12) { hardness = in.readFloat(); widthEst = in.readFloat(); spaceEst = in.readFloat(); }
        if (magic >= 0x56460006 && in.getNumBytesRemaining() >= 4) delayEst = jlimit(0.12f, 0.45f, in.readFloat());
        if (magic < 0x56460004 && ! tuneOn->get()) tuneMode->setValueNotifyingHost(tuneMode->convertTo0to1(2.0f)); // migrate old Tuning Off
        suggest = false; dirty = true;
    }

    AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const String getName() const override { return "VoiceFit"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 2.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const String getProgramName(int) override { return {}; }
    void changeProgramName(int, const String&) override {}

private:
    // Pitch frame centred at frameTime, window 2048, hop 256. This exact detector +
    // centred period median is what measured 9 cents median deviation offline; a causal
    // median measured 32 cents, so PSOLA latency budgets for the centred median.
    void detectFrame(int64 frameTime, int chans)
    {
        float f[2048];
        double sq = 0;
        for (int i = 0; i < 2048; ++i)
        {
            const int64 t = frameTime - 1024 + i;
            float v = 0.0f;
            if (t >= 0)
            {
                v = tuneBuf.getSample(0, int(t & 8191));
                if (chans > 1) v = 0.5f * (v + tuneBuf.getSample(1, int(t & 8191)));
            }
            f[i] = v;
            sq += v * v;
        }
        const float rms = float(std::sqrt(sq / 2048));
        double mean = 0;
        for (float v : f) mean += v;
        mean /= 2048;
        double ac0 = 0;
        for (float& v : f) { v -= float(mean); ac0 += v * v; }
        const int lo = jmax(2, int(sr / 700)), hi = jmin(1024, int(sr / 70));
        float acv[1024] {};
        float best = 0; int lag = 0;
        if (ac0 > 0)
            for (int t = lo; t < hi; ++t)
            {
                double ac = 0;
                for (int i = 0; i + t < 2048; ++i) ac += f[i] * f[i + t];
                acv[t] = float(ac / ac0);
                if (acv[t] > best) { best = acv[t]; lag = t; }
            }
        if (lag > 0)
            for (int t = lo; t < lag; ++t)
                if (acv[t] > best * 0.92f) { lag = t; best = acv[t]; break; } // octave guard
        const int idx = int((frameTime / 256) & 127);
        frameTimes[idx] = frameTime;
        frameConf[idx] = best;
        framePeriod[idx] = (best >= 0.68f && lag > 0 && rms >= 0.0025f) ? float(lag) : 0.0f;
        voiceConf = best;
    }

    // Centred-median period at a timeline position, plus tuning ratio toward the scale.
    float periodAt(double pos, float* ratioOut = nullptr)
    {
        const int64 frame = int64(pos) / 256;
        float vals[5]; int count = 0;
        float centre = 0;
        for (int64 fr = frame - 2; fr <= frame + 2; ++fr)
        {
            if (fr < 0) continue;
            const int idx = int(fr & 127);
            if (frameTimes[idx] != fr * 256) continue;
            if (fr == frame) centre = framePeriod[idx];
            if (framePeriod[idx] > 0) vals[count++] = framePeriod[idx];
        }
        if (centre <= 0 || count < 3)
        {
            if (ratioOut != nullptr) *ratioOut = 1.0f;
            return 0.0f;
        }
        std::sort(vals, vals + count);
        const float period = vals[count / 2];
        if (ratioOut != nullptr)
        {
            const float note = 69.0f + 12.0f * std::log2(float(sr / period) / 440.0f) - cents.load() / 100.0f;
            const int sc = scale->getIndex(), mask = sc == 0 ? 0xAB5 : sc == 1 ? 0x5AD : 0xFFF;
            int snapped = roundToInt(note); float dist = 100;
            for (int m = int(note) - 2; m <= int(note) + 3; ++m)
                if ((mask >> ((m - key->getIndex() + 120) % 12) & 1) != 0 && std::abs(m - note) < dist)
                {
                    dist = std::abs(m - note);
                    snapped = m;
                }
            *ratioOut = dist < 0.10f ? 1.0f
                                     : std::pow(2.0f, strength->get() * (float(snapped) - note) / 12.0f);
        }
        return period;
    }

    static void set(AudioParameterFloat* p, float v) { p->setValueNotifyingHost(p->convertTo0to1(v)); }

    void timerCallback() override
    {
        bool fresh = false;
        if (suggest.exchange(false))
        {
            const ScopedLock sl(lock);
            if (newKey >= 0)
            {
                if (conf >= 0.35f)
                {
                    key->setValueNotifyingHost(key->convertTo0to1(float(newKey % 12)));
                    scale->setValueNotifyingHost(scale->convertTo0to1(float(newKey / 12)));
                } // else keep manual/beat key; status shows low confidence
                newKey = -1;
            }
            if (ref.valid)
            {
                set(reverbAmt, 0.08f + 0.35f * ref.space);
                set(driveAmt, jlimit(0.0f, 0.5f, (15.0f - ref.crest) / 12.0f));
                set(delayAmt, 0.03f + 0.06f * ref.space);
                set(width, jlimit(0.05f, 0.6f, 0.1f + 0.4f * widthEst.load()));
                set(strength, suggestedStrength());
                fresh = mine.valid;
            }
        }
        if (dirty || std::abs(lastAmount - amount->get()) > 0.005f) rebuild();
        if (fresh) savePreset();
    }

    void rebuild()
    {
        const ScopedLock sl(lock);
        dirty = false; lastAmount = amount->get();
        const bool ready = ref.valid && mine.valid;
        float gain[bands] {};
        if (ready)
            for (int b = 0; b < bands; ++b)
            {
                float sum = 0; int c = 0;
                for (int j = jmax(0, b - 1); j <= jmin(bands - 1, b + 1); ++j, ++c) sum += ref.db[j] - mine.db[j];
                // limited so a dark voice isn't pushed into harshness or buried by low cuts
                gain[b] = jlimit(bandHz(b) < 500 ? -6.0f : -9.0f, bandHz(b) < 2000 ? 5.0f : 9.0f, sum / c + (bandHz(b) > 1500.0f && bandHz(b) < 7000.0f ? 1.5f : 0.0f)) * lastAmount;
            }
        std::vector<float> d(2 * N);
        for (int k = 0; k <= N / 2; ++k)
        {
            float hz = jmax(60.0f, float(k * sr / N));
            float at = jlimit(0.0f, bands - 1.0f, std::log(hz / 60.0f) / std::log(16000.0f / 60.0f) * (bands - 1));
            int b = jmin(bands - 2, int(at));
            d[(size_t) (2 * k)] = Decibels::decibelsToGain(jmap(at - b, gain[b], gain[b + 1]));
        }
        dsp::FFT fft(order);
        fft.performRealOnlyInverseTransform(d.data());
        AudioBuffer<float> ir(1, N);
        for (int i = 0; i < N; ++i)
            ir.setSample(0, i, d[(size_t) ((i + N / 2) % N)] * (0.5f - 0.5f * std::cos(MathConstants<float>::twoPi * i / N)));
        conv.loadImpulseResponse(std::move(ir), sr, dsp::Convolution::Stereo::no, dsp::Convolution::Trim::no, dsp::Convolution::Normalise::no);
        threshold = ready ? mine.level - 2.0f : 0.0f;
        compRatio = ready ? 1.0f + lastAmount * jlimit(1.0f, 5.0f, (mine.range - ref.range) / 2.0f + 2.0f) : 1.0f;
        fitReady = ready;
    }

    dsp::Convolution conv;
    dsp::Compressor<float> comp;
    Reverb verb;
    AudioBuffer<float> tuneBuf, dryBuf, olaBuf, echo, song;
    std::vector<float> wsum;
    std::vector<float> take, haas, pitch;
    SpinLock playLock;
    std::atomic<int> count { 0 };
    std::atomic<float> threshold { 0.0f }, compRatio { 1.0f };
    Limiter lim;
    AudioBuffer<float> iso;
    std::atomic<bool> fitReady { false };
    double dryE = 0, wetE = 0, outE = 0;
    float autoGain = 1, matchGain = 1, airLow[2] {};
    int fitKey = -1;
    std::atomic<bool> suggest { false };
    double sr = 44100, songRate = 44100, playPos = 0;
    float lastAmount = 0, phase = 0, ratio = 1, target = 1, mix = 0, sib = 0, lowState = 0, half = 0, smoothNote = -1.0f;
    float pitchLow = 0, voiceConf = 0, noteHist[5] {};
    int pos = 0, ePos = 0, hPos = 0, pFill = 0, newKey = -1, noteCount = 0, lastSnapped = -999, candSnapped = -999, candCount = 0;
    int64 inPos = 0, nextFrame = 0;
    double anaMark = 2048.0, synMark = 2048.0, marks[512] {};
    int markCount = 0;
    float framePeriod[128] {}, frameConf[128] {};
    int64 frameTimes[128] {};
    ThreadPool pool { 1 };
};

class Editor : public AudioProcessorEditor, public FileDragAndDropTarget, private Timer
{
public:
    explicit Editor(VoiceFit& v) : AudioProcessorEditor(v), p(v)
    {
        for (Component* c : std::initializer_list<Component*> { &tabs[0], &tabs[1], &tabs[2], &open, &play, &learn, &save, &load,
                                                               &tune, &bypass, &key, &scale, &status, &info, &source, &flip, &reset, &modeBox, &tuneModeBox, &list, &vocalVol, &vocalVolLabel })
            addAndMakeVisible(c);
        const char* names[] = { "Song", "Presets", "Voice" };
        for (int i = 0; i < 3; ++i) { tabs[i].setButtonText(names[i]); tabs[i].onClick = [this, i] { tab = i; resized(); repaint(); }; }
        AudioParameterFloat* params[] = { p.amount, p.reverbAmt, p.delayAmt, p.driveAmt, p.width, p.gainDb, p.strength, p.deess, p.air };
        for (int i = 0; i < 9; ++i)
        {
            addAndMakeVisible(knobs[i]); addAndMakeVisible(labels[i]);
            knobs[i].setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
            knobs[i].setTextBoxStyle(Slider::TextBoxBelow, false, 60, 18);
            labels[i].setText(params[i]->getName(32), dontSendNotification);
            labels[i].setJustificationType(Justification::centred);
            sa.add(new SliderParameterAttachment(*params[i], knobs[i]));
        }
        vocalVol.setSliderStyle(Slider::LinearHorizontal);
        vocalVol.setTextBoxStyle(Slider::TextBoxRight, false, 76, 24);
        vocalVol.setTextValueSuffix(" dB");
        vocalVol.setColour(Slider::thumbColourId, Colour(0xff4aa8ff));
        vocalVolLabel.setText("Vocal Volume", dontSendNotification);
        vocalVolLabel.setFont(FontOptions(17.0f).withStyle("Bold"));
        vocalVolLabel.setJustificationType(Justification::centredLeft);
        vv = std::make_unique<SliderParameterAttachment>(*p.gainDb, vocalVol);
        knobs[5].setVisible(false); labels[5].setVisible(false); // Vocal Volume slider replaces the small Output knob
        key.addItemList(p.key->choices, 1); scale.addItemList(p.scale->choices, 1);
        ka = std::make_unique<ComboBoxParameterAttachment>(*p.key, key);
        sc = std::make_unique<ComboBoxParameterAttachment>(*p.scale, scale);
        modeBox.addItemList(p.mode->choices, 1);
        mo = std::make_unique<ComboBoxParameterAttachment>(*p.mode, modeBox);
        tuneModeBox.addItemList(p.tuneMode->choices, 1);
        tm = std::make_unique<ComboBoxParameterAttachment>(*p.tuneMode, tuneModeBox);
        source.onClick = [this] { p.isolated = ! p.isolated; };
        flip.onClick = [this] { p.flipKey(); };
        reset.onClick = [this] { p.resetToFit(); };
        list.setTextWhenNothingSelected("Choose a preset");
        list.onChange = [this] { if (list.getSelectedId() > 0) p.loadPreset(files[list.getSelectedId() - 1]); };
        refresh();
        tune.setClickingTogglesState(true); bypass.setClickingTogglesState(true);
        ta = std::make_unique<ButtonParameterAttachment>(*p.tuneOn, tune);
        ba = std::make_unique<ButtonParameterAttachment>(*p.bypass, bypass);
        for (auto* b : { &tune, &bypass }) b->setColour(TextButton::buttonOnColourId, Colour(0xff2d7dd2));
        status.setJustificationType(Justification::centred); info.setJustificationType(Justification::centred);
        open.onClick = [this] { choose("*.wav;*.mp3;*.flac;*.aif;*.m4a", false, [this](File f) { p.loadSong(f); }); };
        play.onClick = [this] { p.togglePlay(); };
        learn.onClick = [this] { p.toggleLearn(); };
        save.onClick = [this] { p.savePreset(); };
        load.onClick = [this] { choose("*.voicefit", false, [this](File f)
            { p.loadPreset(f); }); };
        setSize(600, 640);
        startTimerHz(10);
        timerCallback();
    }
    bool isInterestedInFileDrag(const StringArray&) override { return true; }
    void filesDropped(const StringArray& f, int, int) override { if (! f.isEmpty()) p.loadSong(File(f[0])); }
    void paint(Graphics& g) override
    {
        g.fillAll(Colour(0xff101016));
        g.setColour(Colours::white); g.setFont(22.0f);
        g.drawText("VoiceFit", 16, 8, 140, 30, Justification::centredLeft);
        g.setFont(14.0f);
        const ScopedLock sl(p.lock);
        if (tab == 0)
        {
            g.drawText(p.songName.isEmpty() ? "Drop a song here (vocal isolation is approximate)" : p.songName, 16, 48, 568, 20, Justification::centredLeft);
            g.setColour(Colour(0xff4aa8ff));
            for (size_t i = 0; i < p.wave.size(); ++i)
                g.fillRect(16.0f + float(i) * 1.42f, 120.0f - p.wave[i] * 45.0f, 1.0f, p.wave[i] * 90.0f + 1.0f);
        }
        else if (tab == 1)
            g.drawText("Presets save themselves by song name after a fit. Save updates this one.", 16, 60, 568, 30, Justification::centred);
        else
        {
            g.drawText(p.mine.valid ? "Your voice, low to high. Level " + String(p.mine.level, 1) + " dB, range " + String(p.mine.range, 1) + " dB"
                                    : "Nothing learned yet", 16, 48, 568, 20, Justification::centredLeft);
            g.setColour(Colour(0xff4aa8ff));
            if (p.mine.valid)
                for (int b = 0; b < bands; ++b)
                {
                    float h = jlimit(2.0f, 90.0f, 45.0f + p.mine.db[b] * 1.5f);
                    g.fillRect(20.0f + b * 20.0f, 170.0f - h, 14.0f, h);
                }
        }
    }
    void resized() override
    {
        for (int i = 0; i < 3; ++i) tabs[i].setBounds(330 + i * 86, 10, 82, 26);
        open.setBounds(16, 180, 90, 28); play.setBounds(112, 180, 90, 28); learn.setBounds(208, 180, 140, 28);
        bypass.setBounds(484, 180, 100, 28); status.setBounds(16, 212, 568, 22); info.setBounds(16, 234, 568, 22);
        vocalVolLabel.setBounds(16, 260, 132, 30); vocalVol.setBounds(150, 260, 434, 30);
        tune.setBounds(0, 0, 0, 0); tuneModeBox.setBounds(16, 298, 150, 28); key.setBounds(170, 298, 60, 28); scale.setBounds(234, 298, 96, 28);
        flip.setBounds(334, 298, 96, 28); modeBox.setBounds(434, 298, 72, 28); reset.setBounds(510, 298, 74, 28);
        list.setBounds(140, 96, 320, 28); save.setBounds(190, 134, 100, 30); load.setBounds(310, 134, 100, 30);
        source.setBounds(354, 180, 124, 28);
        for (int i = 0; i < 9; ++i)
        {
            if (i == 5) continue; // Vocal Volume is the big slider above
            const int slot = i < 5 ? i : i - 1;
            const int x = 35 + (slot % 4) * 135, y = 340 + (slot / 4) * 132;
            labels[i].setBounds(x, y, 110, 20); knobs[i].setBounds(x, y + 20, 110, 100);
        }
        open.setVisible(tab == 0); play.setVisible(tab == 0);
        source.setVisible(tab == 0); list.setVisible(tab == 1); learn.setVisible(tab != 1); save.setVisible(tab == 1); load.setVisible(tab == 1);
    }
private:
    void choose(const String& pattern, bool saving, std::function<void(File)> done)
    {
        chooser = std::make_unique<FileChooser>(saving ? "Save preset" : "Open", File(), pattern);
        chooser->launchAsync((saving ? FileBrowserComponent::saveMode | FileBrowserComponent::warnAboutOverwriting : FileBrowserComponent::openMode)
                             | FileBrowserComponent::canSelectFiles,
                             [done](const FileChooser& f) { if (f.getResult() != File()) done(f.getResult()); });
    }
    void refresh()
    {
        seen = p.saved;
        files = VoiceFit::presets().findChildFiles(File::findFiles, false, "*.voicefit");
        list.clear(dontSendNotification);
        for (int i = 0; i < files.size(); ++i) list.addItem(files[i].getFileNameWithoutExtension(), i + 1);
    }
    void timerCallback() override
    {
        if (seen != p.saved) refresh();
        source.setButtonText(p.isolated ? "Hear: Isolated" : "Hear: Original");
        {
            const ScopedLock sl(p.lock);
            status.setText(p.busy == 1 ? "Pulling out the vocal" : p.busy == 2 ? "Fitting to your voice"
                           : p.learning ? "Waiting for your voice: sing dry, then press Stop"
                           : p.error.isNotEmpty() ? p.error : ! p.ref.valid ? "Open or drop a song"
                           : ! p.mine.valid ? "Waiting for your voice: press Learn" : "Fitted to your voice  |  key confidence " + String(roundToInt(p.conf * 100)) + "%"
                              + (p.conf < 0.35f ? " (low, kept your key)" : "") + ", tuning " + String(roundToInt(p.cents.load())) + " cents", dontSendNotification);
            const int tmIdx = p.tuneMode->getIndex();
            info.setText(tmIdx == 1 ? "Auto-Tune Pro 11 mode: put Pro 11 before VoiceFit, " + p.key->choices[p.key->getIndex()] + " " + p.scale->choices[p.scale->getIndex()]
                                      + ", suggested Retune " + String(p.suggestedRetune()) + " (estimated, not copied)"
                         : tmIdx == 2 ? "Tuning off"
                         : "Built-in tuning from song: character " + String(roundToInt(p.hardness * 100)) + "% hard, strength " + String(p.strength->get(), 2)
                                      + ", suggested Pro 11 Retune " + String(p.suggestedRetune()), dontSendNotification);
            learn.setButtonText(p.learning ? "Stop" : p.mine.valid ? "Relearn" : "Learn my voice");
        }
        play.setButtonText(p.playing ? "Stop song" : "Play");
        tune.setButtonText("Tuning"); tune.setVisible(false);
        repaint();
    }
    VoiceFit& p;
    int tab = 0;
    TextButton tabs[3], open { "Open" }, play, learn, source, flip { "Relative key" }, reset { "Reset to fit" }, save { "Save" }, load { "Load" }, tune, bypass { "Bypass" };
    ComboBox key, scale, modeBox, tuneModeBox, list;
    Array<File> files;
    int seen = 0;
    std::unique_ptr<ComboBoxParameterAttachment> mo, tm;
    Label status, info, labels[9];
    Slider knobs[9], vocalVol;
    Label vocalVolLabel;
    std::unique_ptr<SliderParameterAttachment> vv;
    OwnedArray<SliderParameterAttachment> sa;
    std::unique_ptr<ComboBoxParameterAttachment> ka, sc;
    std::unique_ptr<ButtonParameterAttachment> ta, ba;
    std::unique_ptr<FileChooser> chooser;
};

AudioProcessorEditor* VoiceFit::createEditor() { return new Editor(*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new VoiceFit(); }
