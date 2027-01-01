#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
using namespace juce;

static constexpr int order = 10, N = 1 << order, bands = 28, PSOLA_LAT = 2304;
static float bandHz(int b) { return 60.0f * std::pow(16000.0f / 60.0f, b / float(bands - 1)); }
struct Profile { float db[bands] {}; float level = -20, range = 0, space = 0, crest = 16; bool valid = false; };
// Corrupt/old state or voice.bin must never inject NaN/huge values into the EQ or
// compressor. Layout of Profile is unchanged, so v2-v8 states still load.
static float finiteClamp(float v, float lo, float hi, float fallback)
{ return std::isfinite(v) ? jlimit(lo, hi, v) : fallback; }
static void sanitizeProfile(Profile& p)
{
    for (auto& v : p.db) v = finiteClamp(v, -40.0f, 40.0f, 0.0f);
    p.level = finiteClamp(p.level, -60.0f, 0.0f, -20.0f);
    p.range = finiteClamp(p.range, 0.0f, 24.0f, 0.0f);
    p.space = finiteClamp(p.space, 0.0f, 1.0f, 0.0f);
    p.crest = finiteClamp(p.crest, 3.0f, 30.0f, 16.0f);
}

static Profile analyse(const float* x, int len, double sr, float* delayOut = nullptr)
{
    Profile p;
    dsp::FFT fft(order);
    dsp::WindowingFunction<float> win(N, dsp::WindowingFunction<float>::hann);
    std::vector<float> power(N / 2 + 1), d(2 * N), levels, seq, bandDb; // bandDb: per sounding frame, for a median profile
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
        for (int b = 0; b < bands; ++b) // per-frame band level, same scale as the mean below
        {
            int lo = jlimit(1, N / 2, int(bandHz(b) * 0.89f * N / sr)), hi = jlimit(lo, N / 2, int(bandHz(b) * 1.12f * N / sr));
            float sum = 0;
            for (int k = lo; k <= hi; ++k) sum += d[k] * d[k];
            bandDb.push_back(10.0f * std::log10(sum / float(hi - lo + 1) + 1.0e-12f));
        }
    }
    if (levels.size() < 20) return p;
    float mean = 0;
    for (int b = 0; b < bands; ++b)
    {
        int lo = jlimit(1, N / 2, int(bandHz(b) * 0.89f * N / sr)), hi = jlimit(lo, N / 2, int(bandHz(b) * 1.12f * N / sr));
        float sum = 0;
        for (int k = lo; k <= hi; ++k) sum += power[k];
        const float meanDb = 10.0f * std::log10(sum / float((hi - lo + 1) * levels.size()) + 1.0e-12f);
        // Median frame blended 50/50 with the mean-power profile: a few loud 808/drum
        // or beat-only intro frames dominate a pure mean and drag an arbitrary
        // reference profile muddy/dark; the median is the typical sounding frame.
        // Both ref and learned voice use analyse(), so the match stays like-for-like.
        std::vector<float> col;
        col.reserve(levels.size());
        for (size_t f = 0; f < levels.size(); ++f) col.push_back(bandDb[f * (size_t) bands + (size_t) b]);
        std::sort(col.begin(), col.end());
        p.db[b] = 0.5f * meanDb + 0.5f * col[col.size() / 2];
        mean += p.db[b] / bands;
    }
    for (auto& v : p.db) v -= mean;
    p.crest = finiteClamp(crestSum / float(levels.size()), 3.0f, 30.0f, 16.0f);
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
    p.level = finiteClamp(levels[levels.size() / 2], -60.0f, 0.0f, -20.0f);
    p.range = finiteClamp(levels[levels.size() * 95 / 100] - p.level, 0.0f, 24.0f, 0.0f);
    sanitizeProfile(p);
    p.valid = true;
    return p;
}

// JUCE dsp::FFT real-only layout (verified against JUCE source + self-test below):
// interleaved complex bins 0..N-1, bin 0 = DC, bin N/2 = Nyquist, and
// performRealOnlyInverseTransform rebuilds bins > N/2 as conjugates of bins < N/2.
// So masking bins 0..N/2 before the inverse is correct; there is no DC/Nyquist
// packing shift. The self-test proves the peak bin lands where the code expects.
static bool fftPackingOk()
{
    dsp::FFT fft(10);
    std::vector<float> d(2048, 0.0f);
    for (int i = 0; i < 1024; ++i) d[(size_t) i] = std::cos(MathConstants<float>::twoPi * 100.0f * i / 1024.0f);
    fft.performRealOnlyForwardTransform(d.data());
    int best = 0; float bestMag = 0;
    for (int k = 0; k <= 512; ++k)
    {
        const float m = d[2 * k] * d[2 * k] + d[2 * k + 1] * d[2 * k + 1];
        if (m > bestMag) { bestMag = m; best = k; }
    }
    return best == 100;
}

// Approximate isolation v7 (offline prototype, ~/workspace/voicefit-build/v6-proto):
// real coherence from cross/power spectra box-smoothed 5 frames x 5 bins BEFORE the
// ratio, mask = coh^6 x soft band taper, mask smoothed 3x3, Hann analysis+synthesis
// WOLA. Beats v6 mask on side rejection, mask flux (musical noise) and pitch clarity
// in proxy tests, but retains less centre energy, so makeup gain (target 0.8x mid RMS,
// capped +6 dB) is applied -- the isolate must never come out quieter than before.
// analysis=true: softer mask + stronger high-pass taper, cleaner pitch track for
// tuning-hardness estimation only; it eats vocal body, so not for the fitted profile.
// Centred beat elements still leak; this is analysis isolation, not a clean acapella.
static std::vector<float> isolate(const AudioBuffer<float>& in, double sr, bool analysis = false)
{
    const int size = 4096, hop = 1024, len = in.getNumSamples(), bins = size / 2 + 1;
    dsp::FFT fft(12);
    std::vector<float> out((size_t) len, 0.0f), wsum((size_t) len, 0.0f), w(size);
    for (int i = 0; i < size; ++i) w[i] = 0.5f - 0.5f * std::cos(MathConstants<float>::twoPi * i / size);
    const int right = in.getNumChannels() > 1 ? 1 : 0;
    // coh^6 is right for a centred lead over a wide beat, but eats a wide/doubled/
    // adlib reference vocal. Soften the exponent when the mix itself is wide
    // (low L/R correlation); mono is coh=1 everywhere, exponent irrelevant.
    int isoExp = 6;
    if (right == 1 && len > 0)
    {
        double ll = 0, rr = 0, lr = 0;
        for (int i = 0; i < len; i += 4)
        { const double a = in.getSample(0, i), c = in.getSample(1, i); ll += a * a; rr += c * c; lr += a * c; }
        const double corr = (ll > 0 && rr > 0) ? lr / std::sqrt(ll * rr) : 1.0;
        isoExp = corr > 0.65 ? 6 : corr > 0.25 ? 4 : 3;
    }
    auto smooth = [](float lo, float hi, float x)
    {
        float t = jlimit(0.0f, 1.0f, (x - lo) / (hi - lo));
        return t * t * (3.0f - 2.0f * t);
    };
    struct Frame { int start = 0; std::vector<float> l, r, mask; };
    std::deque<Frame> q;
    std::vector<float> pref((size_t) 5 * 3 * (bins + 1)), spec((size_t) 2 * size);
    auto computeMask = [&](Frame& centre)
    {
        // Prefix sums over frequency for cross / pL / pR of each queued frame
        for (int f = 0; f < 5; ++f)
        {
            const Frame& fr = q[(size_t) f];
            for (int t = 0; t < 3; ++t) pref[(size_t) ((f * 3 + t) * (bins + 1))] = 0.0f;
            for (int k = 0; k < bins; ++k)
            {
                const float a = fr.l[2 * k], b = fr.l[2 * k + 1], c = fr.r[2 * k], e = fr.r[2 * k + 1];
                const float vals[3] = { a * c + b * e, a * a + b * b, c * c + e * e };
                for (int t = 0; t < 3; ++t)
                    pref[(size_t) ((f * 3 + t) * (bins + 1) + k + 1)] = pref[(size_t) ((f * 3 + t) * (bins + 1) + k)] + vals[t];
            }
        }
        centre.mask.assign((size_t) bins, 0.0f);
        for (int k = 0; k < bins; ++k)
        {
            const int lo = jmax(0, k - 2), hi = jmin(bins - 1, k + 2);
            double s[3] = { 0, 0, 0 };
            for (int f = 0; f < 5; ++f)
                for (int t = 0; t < 3; ++t)
                    s[t] += pref[(size_t) ((f * 3 + t) * (bins + 1) + hi + 1)] - pref[(size_t) ((f * 3 + t) * (bins + 1) + lo)];
            const float coh = jlimit(0.0f, 1.0f, float(s[0] / std::sqrt(s[1] * s[2] + 1.0e-20)));
            const float hz = float(k * sr / size);
            if (analysis)
            {
                const float taper = smooth(120.0f, 240.0f, hz) * (1.0f - smooth(6000.0f, 10000.0f, hz));
                const float soft = jlimit(0.0f, 1.0f, (coh - 0.25f) / 0.75f);
                centre.mask[(size_t) k] = soft * soft * taper;
            }
            else
            {
                const float taper = smooth(70.0f, 140.0f, hz) * (1.0f - smooth(7000.0f, 11000.0f, hz));
                const float c2 = coh * coh;
                const float m = isoExp == 6 ? c2 * c2 * c2 : isoExp == 4 ? c2 * c2 : coh * c2;
                centre.mask[(size_t) k] = m * taper;
            }
        }
    };
    auto emit = [&]()
    {
        const Frame& fr = q[1];
        std::fill(spec.begin(), spec.end(), 0.0f);
        for (int k = 0; k < bins; ++k)
        {
            float m = 0;
            for (int f = 0; f < 3; ++f)
                for (int dk = -1; dk <= 1; ++dk)
                    m += q[(size_t) f].mask[(size_t) jlimit(0, bins - 1, k + dk)];
            m /= 9.0f; // 3 frames x 3 bins mask smoothing
            spec[(size_t) (2 * k)]     = 0.5f * (fr.l[2 * k]     + fr.r[2 * k])     * m;
            spec[(size_t) (2 * k + 1)] = 0.5f * (fr.l[2 * k + 1] + fr.r[2 * k + 1]) * m;
        }
        fft.performRealOnlyInverseTransform(spec.data());
        for (int i = 0; i < size; ++i)
        {
            const int t = fr.start + i;
            if (t < 0 || t >= len) continue;
            out[(size_t) t] += spec[(size_t) i] * w[(size_t) i];
            wsum[(size_t) t] += w[(size_t) i] * w[(size_t) i];
        }
    };
    auto pushFrame = [&](int start)
    {
        Frame fr;
        fr.start = start;
        fr.l.assign((size_t) 2 * size, 0.0f);
        fr.r.assign((size_t) 2 * size, 0.0f);
        for (int i = 0; i < size; ++i)
        {
            const int t = start + i;
            if (t < 0 || t >= len) continue;
            fr.l[(size_t) i] = in.getSample(0, t) * w[(size_t) i];
            fr.r[(size_t) i] = in.getSample(right, t) * w[(size_t) i];
        }
        fft.performRealOnlyForwardTransform(fr.l.data());
        fft.performRealOnlyForwardTransform(fr.r.data());
        q.push_back(std::move(fr));
        if (q.size() == 5)
        {
            computeMask(q[2]);
            for (int f = 0; f < 2; ++f) if (q[(size_t) f].mask.empty()) q[(size_t) f].mask = q[2].mask; // edge replicate
            emit();
            q.pop_front();
        }
    };
    pushFrame(-2 * hop);
    pushFrame(-hop);
    for (int s = 0; s < len; s += hop) pushFrame(s);
    const int last = ((len - 1) / hop) * hop;
    pushFrame(last + hop);
    pushFrame(last + 2 * hop);
    pushFrame(last + 3 * hop);
    double midSq = 0, isoSq = 0;
    float isoPeak = 0;
    for (int i = 0; i < len; ++i)
    {
        const float mid = 0.5f * (in.getSample(0, i) + in.getSample(right, i));
        midSq += mid * mid;
        out[(size_t) i] = finiteClamp(out[(size_t) i] / jmax(0.1f, wsum[(size_t) i]), -4.0f, 4.0f, 0.0f);
        isoSq += out[(size_t) i] * out[(size_t) i];
        isoPeak = jmax(isoPeak, std::abs(out[(size_t) i]));
    }
    if (len > 0 && isoSq > 0)
    {
        // Makeup: a sparse/quiet vocal in a loud song needs more than v8's +6 dB to
        // clear analyse()'s level gates, so target 0.9x mid RMS capped at +9 dB --
        // but never push the isolate peak past 0.99 (clipping would fake a low
        // crest factor and read as distortion that is not in the reference).
        float gain = jlimit(1.0f, 2.818f, float(0.9 * std::sqrt(midSq / isoSq)));
        if (isoPeak > 0 && isoPeak * gain > 0.99f) gain = jmax(0.7f, 0.99f / isoPeak);
        for (auto& v : out) v *= gain;
    }
    return out;
}

struct KeyGuess { int key = 0, second = -1; float conf = 0, cents = 0, hardness = 0.5f; bool halvesAgree = false; };

static void scoreChroma(const float chroma[12], float score[24])
{
    const float prof[2][12] = { { 6.35f,2.23f,3.48f,2.33f,4.38f,4.09f,2.52f,5.19f,2.39f,3.66f,2.29f,2.88f },
                                { 6.33f,2.68f,3.52f,5.38f,2.60f,3.53f,2.54f,4.75f,3.98f,2.69f,3.34f,3.17f } };
    float mc = 0; for (int i = 0; i < 12; ++i) mc += chroma[i] / 12;
    for (int m = 0; m < 2; ++m)
        for (int k = 0; k < 12; ++k)
        {
            float mp = 0, xy = 0, xx = 1.0e-9f, yy = 0;
            for (float v : prof[m]) mp += v / 12;
            for (int i = 0; i < 12; ++i) { float y = prof[m][i] - mp, c = chroma[(i + k) % 12] - mc; xy += c * y; xx += c * c; yy += y * y; }
            score[k + 12 * m] = xy / std::sqrt(xx * yy);
        }
}
static int relativeKey(int k) { return k < 12 ? (k + 9) % 12 + 12 : (k - 12 + 3) % 12; }
static int bestKey(const float chroma[12], const float score[24])
{
    int best = 0;
    for (int i = 1; i < 24; ++i) if (score[i] > score[best]) best = i;
    const int rel = relativeKey(best);
    if (score[best] - score[rel] < 0.05f && chroma[rel % 12] > chroma[best % 12]) best = rel;
    return best;
}

// Harmonic-downweighted peak chroma for one channel (full mix, not the isolate:
// the vocal melody alone systematically votes the wrong key, the mix carries the
// chord/808 evidence). Peaks near harmonics k=2..8 of the 6 strongest low
// candidate fundamentals get weight / k^2, killing phantom pitch classes.
static void channelChroma(const AudioBuffer<float>& in, int chan, double sr,
                          float total[12], float half1[12], float half2[12])
{
    const int size = 8192, hop = 4096, len = in.getNumSamples();
    dsp::FFT fft(13);
    std::vector<float> d((size_t) 2 * size);
    std::vector<std::pair<float, float>> peaks;
    for (int s = 0; s + size <= len; s += hop)
    {
        std::fill(d.begin(), d.end(), 0.0f);
        for (int i = 0; i < size; ++i)
            d[(size_t) i] = in.getSample(chan, s + i) * (0.5f - 0.5f * std::cos(MathConstants<float>::twoPi * i / size));
        fft.performFrequencyOnlyForwardTransform(d.data());
        peaks.clear();
        for (int k = jmax(2, int(80 * size / sr)); k < int(1760 * size / sr) && k < size / 2; ++k)
            if (d[(size_t) k] > d[(size_t) (k - 1)] && d[(size_t) k] >= d[(size_t) (k + 1)])
            {
                const float a = std::log(d[(size_t) (k - 1)] + 1.0e-9f), b = std::log(d[(size_t) k] + 1.0e-9f),
                            c = std::log(d[(size_t) (k + 1)] + 1.0e-9f), den = a - 2 * b + c;
                const double bin = k + (den < 0 ? 0.5 * (a - c) / den : 0.0);
                peaks.push_back({ float(69 + 12 * std::log2(bin * sr / size / 440.0)), std::sqrt(d[(size_t) k]) });
            }
        if (peaks.empty()) continue;
        std::vector<float> ww(peaks.size());
        for (size_t i = 0; i < peaks.size(); ++i) ww[i] = peaks[i].second;
        std::vector<int> cand(peaks.size());
        for (size_t i = 0; i < peaks.size(); ++i) cand[i] = int(i);
        std::partial_sort(cand.begin(), cand.begin() + jmin(6, (int) cand.size()), cand.end(),
                          [&](int x, int y) { return (peaks[(size_t) x].first < 79 ? peaks[(size_t) x].second : 0)
                                                     > (peaks[(size_t) y].first < 79 ? peaks[(size_t) y].second : 0); });
        for (int ci = 0; ci < jmin(6, (int) cand.size()); ++ci)
        {
            const int c = cand[(size_t) ci];
            if (peaks[(size_t) c].first >= 79.0f) continue;
            for (int k = 2; k <= 8; ++k)
            {
                const float target = peaks[(size_t) c].first + 12.0f * std::log2(float(k));
                for (size_t i = 0; i < peaks.size(); ++i)
                    if (int(i) != c && std::abs(peaks[i].first - target) < 0.45f) ww[i] /= float(k * k);
            }
        }
        float fc[12] {}, sum = 0, rawSum = 0;
        for (size_t i = 0; i < peaks.size(); ++i)
        {
            const float w = ww[i] * (peaks[i].first < 72.0f ? 1.0f : peaks[i].first < 84.0f ? 0.5f : 0.25f);
            fc[((roundToInt(peaks[i].first) % 12) + 12) % 12] += w;
            sum += w; rawSum += ww[i];
        }
        if (sum <= 0) continue;
        const float fw = jmin(1.0f, std::log10(1.0f + rawSum) / 2.0f);
        float* half = (s + size / 2 < len / 2) ? half1 : half2;
        for (int i = 0; i < 12; ++i) { const float v = fc[i] / sum * fw; total[i] += v; half[i] += v; }
    }
}

// Bass-root chroma: top-3 peaks per frame, 28-170 Hz, on the mid signal.
// 808 roots usually state the tonic the melody avoids.
static void bassChroma(const AudioBuffer<float>& in, double sr,
                       float total[12], float half1[12], float half2[12])
{
    const int size = 16384, hop = 8192, len = in.getNumSamples();
    const int right = in.getNumChannels() > 1 ? 1 : 0;
    dsp::FFT fft(14);
    std::vector<float> d((size_t) 2 * size);
    for (int s = 0; s + size <= len; s += hop)
    {
        std::fill(d.begin(), d.end(), 0.0f);
        for (int i = 0; i < size; ++i)
            d[(size_t) i] = 0.5f * (in.getSample(0, s + i) + in.getSample(right, s + i))
                          * (0.5f - 0.5f * std::cos(MathConstants<float>::twoPi * i / size));
        fft.performFrequencyOnlyForwardTransform(d.data());
        std::vector<std::pair<float, int>> pk;
        for (int k = jmax(2, int(28 * size / sr)); k < int(170 * size / sr); ++k)
            if (d[(size_t) k] > d[(size_t) (k - 1)] && d[(size_t) k] >= d[(size_t) (k + 1)])
                pk.push_back({ d[(size_t) k], k });
        if (pk.empty()) continue;
        std::partial_sort(pk.begin(), pk.begin() + jmin(3, (int) pk.size()), pk.end(),
                          [](const auto& x, const auto& y) { return x.first > y.first; });
        float wsum = 0;
        for (int i = 0; i < jmin(3, (int) pk.size()); ++i) wsum += std::sqrt(pk[(size_t) i].first);
        if (wsum <= 0) continue;
        float* half = (s + size / 2 < len / 2) ? half1 : half2;
        for (int i = 0; i < jmin(3, (int) pk.size()); ++i)
        {
            const float midi = float(69 + 12 * std::log2(pk[(size_t) i].second * sr / size / 440.0));
            const float v = std::sqrt(pk[(size_t) i].first) / wsum;
            const int pc = ((roundToInt(midi) % 12) + 12) % 12;
            total[pc] += v; half[pc] += v;
        }
    }
}

// Tuning offset + hardness from the analysis isolate: hard-tuned vocals cluster
// on semitones (small deviation), natural vocals wander. Estimated character only.
static void tuningCharacter(const std::vector<float>& x, double sr, float& centsOut, float& hardnessOut)
{
    const int size = 8192;
    dsp::FFT fft(13);
    std::vector<float> d((size_t) 2 * size);
    std::vector<std::pair<float, float>> peaks;
    for (int s = 0; s + size <= (int) x.size(); s += size / 2)
    {
        std::fill(d.begin(), d.end(), 0.0f);
        for (int i = 0; i < size; ++i)
            d[(size_t) i] = x[(size_t) (s + i)] * (0.5f - 0.5f * std::cos(MathConstants<float>::twoPi * i / size));
        fft.performFrequencyOnlyForwardTransform(d.data());
        for (int k = jmax(2, int(80 * size / sr)); k < int(1760 * size / sr) && k < size / 2; ++k)
            if (d[(size_t) k] > 1.0f && d[(size_t) k] > d[(size_t) (k - 1)] && d[(size_t) k] >= d[(size_t) (k + 1)])
            {
                const float a = std::log(d[(size_t) (k - 1)] + 1.0e-9f), b = std::log(d[(size_t) k]),
                            c = std::log(d[(size_t) (k + 1)] + 1.0e-9f), den = a - 2 * b + c;
                const double bin = k + (den < 0 ? 0.5 * (a - c) / den : 0.0);
                peaks.push_back({ float(69 + 12 * std::log2(bin * sr / size / 440.0)), std::sqrt(d[(size_t) k]) });
            }
    }
    if (peaks.empty()) { centsOut = 0; hardnessOut = 0.5f; return; }
    float sx = 0, sy = 0;
    for (auto& p : peaks) { const float a = MathConstants<float>::twoPi * p.first; sx += p.second * std::cos(a); sy += p.second * std::sin(a); }
    const float offset = std::atan2(sy, sx) / MathConstants<float>::twoPi;
    double devSum = 0, devWeight = 0;
    for (auto& p : peaks)
    {
        const float w = p.second * (p.first < 72.0f ? 1.0f : p.first < 84.0f ? 0.6f : 0.35f);
        devSum += w * std::abs(p.first - offset - std::round(p.first - offset));
        devWeight += w;
    }
    const float meanDev = devWeight > 0 ? float(devSum / devWeight) : 0.25f;
    centsOut = offset * 100.0f;
    hardnessOut = jlimit(0.0f, 1.0f, 1.0f - meanDev / 0.25f);
}

// Key from the full mix: 0.9 x L/R-averaged harmonic chroma + 0.1 x bass roots
// (validated on 6 known-key references: 6/6 correct note set, 6/6 gate-pass at
// bass 0.1 vs 5/6 at 0.2 -- the bass vote camps on IV and drags confidence down).
// Confidence = margin vs best non-relative key / 0.15. The guess may only
// override the manual/beat key when conf >= 0.35 AND both song halves agree
// (relative major/minor counts as agreement: same notes for Auto-Tune).
static KeyGuess findKey(const AudioBuffer<float>& in, double sr, const std::vector<float>& vocalAnalysis)
{
    float lt[12] {}, l1[12] {}, l2[12] {}, rt[12] {}, r1[12] {}, r2[12] {}, bt[12] {}, b1[12] {}, b2[12] {};
    channelChroma(in, 0, sr, lt, l1, l2);
    if (in.getNumChannels() > 1) channelChroma(in, 1, sr, rt, r1, r2);
    else { for (int i = 0; i < 12; ++i) { rt[i] = lt[i]; r1[i] = l1[i]; r2[i] = l2[i]; } }
    bassChroma(in, sr, bt, b1, b2);
    auto sum12 = [](const float a[12]) { float s = 0; for (int i = 0; i < 12; ++i) s += a[i]; return s; };
    const float lsRaw = sum12(lt), rsRaw = sum12(rt), bsRaw = sum12(bt);
    if (lsRaw < 1.0e-6f && rsRaw < 1.0e-6f) // silent/too short: no guess at all, not "C Major 0%"
    {
        KeyGuess g; g.key = -1; g.second = -1; g.conf = 0; g.halvesAgree = false;
        tuningCharacter(vocalAnalysis, sr, g.cents, g.hardness);
        g.cents = finiteClamp(g.cents, -50.0f, 50.0f, 0.0f);
        g.hardness = finiteClamp(g.hardness, 0.0f, 1.0f, 0.5f);
        return g;
    }
    const float ls = jmax(1.0e-9f, lsRaw), rs = jmax(1.0e-9f, rsRaw), bs = jmax(1.0e-9f, bsRaw);
    float chroma[12], h1[12], h2[12];
    for (int i = 0; i < 12; ++i)
    {
        chroma[i] = 0.9f * 0.5f * (lt[i] / ls + rt[i] / rs) + 0.1f * bt[i] / bs;
        h1[i] = 0.9f * 0.5f * (l1[i] / ls + r1[i] / rs) + 0.1f * b1[i] / bs;
        h2[i] = 0.9f * 0.5f * (l2[i] / ls + r2[i] / rs) + 0.1f * b2[i] / bs;
    }
    float score[24], s1[24], s2[24];
    scoreChroma(chroma, score); scoreChroma(h1, s1); scoreChroma(h2, s2);
    const int best = bestKey(chroma, score);
    const int rel = relativeKey(best);
    float secondScore = -1; int second = -1;
    for (int i = 0; i < 24; ++i)
        if (i != best && i != rel && score[i] > secondScore) { secondScore = score[i]; second = i; }
    const int b1k = bestKey(h1, s1), b2k = bestKey(h2, s2);
    auto sameNotes = [](int x, int y) { return x == y || relativeKey(x) == y; };
    KeyGuess g;
    g.key = best; g.second = second;
    g.conf = jlimit(0.0f, 1.0f, (score[best] - secondScore) / 0.15f);
    g.halvesAgree = sameNotes(b1k, best) && sameNotes(b2k, best);
    tuningCharacter(vocalAnalysis, sr, g.cents, g.hardness);
    g.cents = finiteClamp(g.cents, -50.0f, 50.0f, 0.0f);
    g.hardness = finiteClamp(g.hardness, 0.0f, 1.0f, 0.5f);
    return g;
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
    std::atomic<float> conf { 0 }, cents { 0 }, hardness { 0.5f }, widthEst { 0.2f }, spaceEst { 0.5f }, delayEst { 0.25f }, brightGap { 0 };
    std::atomic<int> saved { 0 };
    std::atomic<int> fitKey2 { -1 };
    std::atomic<bool> halvesAgree { false }, fftOk { true };
    int fitKeyPublic = -1; // guarded by lock, for UI display
    bool keyGate() const { return conf.load() >= 0.35f && halvesAgree.load(); }
    static String keyName(int k) { static const char* n[] = { "C","C#","D","D#","E","F","F#","G","G#","A","A#","B" }; return k < 0 ? String("?") : String(n[k % 12]) + (k < 12 ? " Major" : " Minor"); }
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
        knob(amount, "amount", "Amount", 0, 1, 0.50f); // v8: on-top-of-usual-chain default (see README)
        knob(reverbAmt, "reverb", "Reverb", 0, 1, 0.12f);
        knob(delayAmt, "delay", "Delay", 0, 1, 0.05f);
        knob(driveAmt, "drive", "Distortion", 0, 1, 0.08f);
        knob(width, "width", "Width", 0, 1, 0.15f);
        knob(gainDb, "gain", "Vocal Volume", -12, 12, 0); // dB, primary vocal level control
        addParameter(tuneOn = new AudioParameterBool({ "tune", 1 }, "Tuning", true));
        addParameter(bypass = new AudioParameterBool({ "bypass", 1 }, "Bypass", false));
        addParameter(key = new AudioParameterChoice({ "key", 1 }, "Beat key", { "C","C#","D","D#","E","F","F#","G","G#","A","A#","B" }, 0));
        addParameter(scale = new AudioParameterChoice({ "scale", 1 }, "Beat scale", { "Major", "Minor", "Chromatic" }, 0));
        knob(strength, "strength", "Tune strength", 0, 1, 1.0f);
        knob(deess, "deess", "De-ess", 0, 1, 0.35f);
        knob(air, "air", "Air", 0, 1, 0.20f); // fit/reset sets this from the brightness gap
        addParameter(mode = new AudioParameterChoice({ "mode", 1 }, "Mode", { "Lead", "Double", "Adlib" }, 0));
        addParameter(tuneMode = new AudioParameterChoice({ "tuneMode", 1 }, "Tuning mode", { "Built-in", "Auto-Tune Pro 11", "Off" }, 1)); // Pro 11 is the recommended/default mode
        MemoryBlock m;
        if (folder().getChildFile("voice.bin").loadFileAsData(m) && m.getSize() == sizeof(Profile))
        { m.copyTo(&mine, 0, sizeof(Profile)); sanitizeProfile(mine); }
        startTimerHz(10);
    }
    ~VoiceFit() override { stopTimer(); pool.removeAllJobs(true, 60000); } // a 240 s fit can outlive 20 s; never free under a running job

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
        haas.assign(size_t(rate * 0.007) + 1, 0.0f); // 7 ms Haas: width without the 12 ms echo/comb
        take.assign(size_t(rate * 30), 0.0f);
        pitch.assign(2048, 0.0f);
        acBuf.assign(8192, 0.0f);
        inPos = 0; nextFrame = 0; anaMark = synMark = 2048.0; markCount = 0;
        for (int i = 0; i < 128; ++i) { framePeriod[i] = 0; frameConf[i] = 0; frameTimes[i] = -1; }
        prevPeriod = 0;
        lim.prepare(rate); dryE = wetE = outE = 0; autoGain = matchGain = 1; levelAcquired = false;
        pos = ePos = hPos = pFill = count = 0;
        phase = mix = sib = half = 0; ratio = target = 1; lowState[0] = lowState[1] = 0; airLow[0] = airLow[1] = 0; prevTune = false;
        pitchLow = voiceConf = 0; noteCount = candCount = 0; lastSnapped = candSnapped = -999; smoothNote = -1.0f;
        // v8: do NOT seed auto-gain from the learned DRY voice level. On top of the usual
        // chain the input is already loud; a dry-based seed slammed the limiter and pumped.
        // Start at unity (never quieter than the input you already hear) and acquire fast
        // (60 ms slew) only until the first sounding level estimate lands, then go slow.
        // Latency is constant across tuning modes: PSOLA delay + centred EQ FIR (N/2)
        // + limiter lookahead. De-ess/comp/drive/reverb/delay/width/air add none.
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
        if (tune && ! prevTune)
        {
            // Pitch detection only runs in Built-in mode (Pro 11 default pays no PSOLA
            // CPU), so on switch-on backfill the frame ring around synMark from the
            // 8192-sample history and clear stale OLA grains. Without the backfill
            // periodAt() would look forever at frames that were never detected.
            nextFrame = jmax<int64> (0, (int64 (synMark) - 768) / 256 * 256);
            markCount = 0; lastSnapped = -999; prevPeriod = 0;
            olaBuf.clear(); std::fill(wsum.begin(), wsum.end(), 0.0f);
        }
        prevTune = tune;
        // Built-in tuner: streaming PSOLA. Offline test on Shayan's Slow Talk vocal section:
        // granular delay-modulation median pitch deviation 39-44 cents, PSOLA 9 cents.
        int p = pos;
        for (int i = 0; i < n; ++i, p = (p + 1) & 8191)
        {
            for (int c = 0; c < chans; ++c)
            {
                const float x = finiteClamp(buf.getSample(c, i), -4.0f, 4.0f, 0.0f); // one NaN must not poison conv/reverb forever
                tuneBuf.setSample(c, p, x); dryBuf.setSample(c, p, x);
            }
            if (chans == 1) { const float x = tuneBuf.getSample(0, p); tuneBuf.setSample(1, p, x); dryBuf.setSample(1, p, x); }
            const int64 cur = inPos++;
            while (nextFrame + 1024 <= cur) { if (tune) detectFrame(nextFrame, chans); nextFrame += 256; }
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
                while (synMark <= double(outPos + 704))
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
                        double am = synMark, bd = 1.5 * period; // stale marks from before a gap must not win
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
                if (synMark < double(outPos + 704)) synMark = double(outPos + 704);
            }
            for (int c = 0; c < chans; ++c)
            {
                float y;
                if (outPos < 0) y = 0.0f;
                else if (tune)
                {
                    const float ws = wsum[(size_t) (outPos & 8191)];
                    y = (olaBuf.getSample(c, int(outPos & 8191))
                         + dryBuf.getSample(c, int(outPos & 8191)) * jmax(0.0f, 0.6f - ws)) / jmax(ws, 0.6f);
                }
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
        // De-esser / harshness guard: turns down the highs only when they dominate.
        // v9: stereo detector and stereo high band (v8 subtracted channel 0's highs
        // from both channels), asymmetric detector smoothing (fast attack, slower
        // release so sibilance tails stay controlled), and Air brings a minimum
        // de-ess with it -- fitted Air must not be able to make the vocal harsh
        // with the de-esser dialled to zero. Threshold also drops as Air rises.
        const float airEff = air->get() * (0.35f + 0.65f * amt); // v8 bug: Air ignored Amount entirely
        const float coef = 1.0f - std::exp(-MathConstants<float>::twoPi * 5500.0f / float(sr));
        const float deessFloor = 0.30f * jlimit(0.0f, 1.0f, (airEff - 0.20f) / 0.30f);
        const float deessAmt = jmax(deess->get(), deessFloor) * (0.35f + 0.65f * amt);
        const float sibThr = 0.62f - 0.14f * jlimit(0.0f, 1.0f, airEff);
        for (int i = 0; i < n; ++i)
        {
            float high[2] {}, target = 0;
            for (int c = 0; c < chans; ++c)
            {
                const float x = buf.getSample(c, i);
                lowState[c] += coef * (x - lowState[c]);
                high[c] = x - lowState[c];
                target = jmax(target, std::abs(high[c]) / (std::abs(x) + 0.001f));
            }
            sib += (target > sib ? 0.02f : 0.002f) * (target - sib);
            const float cap = 0.55f + 0.10f * jlimit(0.0f, 1.0f, (sib - 0.75f) / 0.20f); // extreme sibilance may cut deeper
            const float cut = jlimit(0.0f, cap, jlimit(0.0f, 0.6f, (sib - sibThr) * 2.0f) * deessAmt * 1.6f);
            for (int c = 0; c < chans; ++c) buf.setSample(c, i, buf.getSample(c, i) - cut * high[c]);
        }
        comp.setThreshold(threshold); comp.setRatio(compRatio);
        comp.process(ctx);
        const int md = mode->getIndex();
        const float space = md == 1 ? 0.4f : md == 2 ? 1.5f : 1.0f, echoes = md == 1 ? 0.3f : md == 2 ? 1.8f : 1.0f;
        const float drive = 1.0f + 5.0f * driveAmt->get() * amt; // tanh harmonics are a harshness source; gentler than v8's 6x
        const float dl = jmin(0.35f, delayAmt->get() * amt * 0.6f * echoes);
        const float wd = width->get() * amt * (md == 1 ? 0.0f : md == 2 ? 0.6f : 0.35f); // Lead narrower, Double centred, Adlib widest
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
        rp.roomSize = jlimit(0.2f, 0.9f, 0.35f + 0.45f * spaceEst.load()); rp.damping = 0.35f; rp.dryLevel = 0.5f; rp.width = 1.0f;
        rp.wetLevel = jmin(0.30f, reverbAmt->get() * amt * 0.4f * space); // capped: wet tail must not bury/darken the lead
        verb.setParameters(rp);
        if (chans == 2) verb.processStereo(buf.getWritePointer(0), buf.getWritePointer(1), n);
        else verb.processMono(buf.getWritePointer(0), n);
        const float out = Decibels::decibelsToGain(gainDb->get()), airG = airEff; // Amount-scaled, see de-esser above
        const int latency = PSOLA_LAT + N / 2;
        auto dryAt = [&](int c, int i) { return dryBuf.getSample(c, (pos + i - latency + 16384) & 8191); };
        double d2 = 0, w2 = 0;
        for (int i = 0; i < n; ++i) { float a = dryAt(0, i), b = buf.getSample(0, i); d2 += a * a; w2 += b * b; }
        d2 /= n; w2 /= n;
        const float k = 1.0f - std::exp(-float(n / (sr * 1.2)));
        const bool sounding = d2 > 3.0e-5 && w2 > 1.0e-7; // hold dry/wet estimates through silence
        if (sounding)
        {
            dryE = dryE > 0 ? dryE + k * (d2 - dryE) : d2;
            wetE = wetE > 0 ? wetE + k * (w2 - wetE) : w2;
        }
        // v8 auto-level, referenced to the dry input ACTUALLY heard (on top of the usual
        // chain that is the already-processed vocal, not the learned dry take):
        //   fitted target = dry + 5*Amount dB  (Amount 0.3 -> +1.5, 0.5 -> +2.5, 1 -> +5)
        // so at Amount >= 0.3 the fitted vocal is never quieter than its input, without
        // the old +9*Amount demand that just crushed into the -1.5 dB limiter and pumped.
        // A quiet standalone dry take also gets an absolute floor (sounding RMS -18 dBFS)
        // so "fitted" never means quiet in absolute terms either. Unfitted, target = dry
        // + 2*Amount so the fx chain alone cannot make the voice quieter.
        const bool fitted = fitReady;
        float wanted = 1.0f;
        if (wetE > 0 && dryE > 0)
        {
            const double targetDb = fitted ? 5.0 * amt : 2.0 * amt;
            double targetPower = dryE * std::pow(10.0, targetDb / 10.0);
            if (fitted) targetPower = jmax(targetPower, 0.01585); // -18 dBFS RMS floor
            wanted = jlimit(0.2f, 6.0f, float(std::sqrt(targetPower / wetE))); // +15.6 dB max makeup, not +18 into the limiter
        }
        // Slew: fast only for first acquisition, then slow (up 1.2 s, down 0.35 s) and
        // frozen in silence once acquired -- no pumping between phrases. Coefficients are
        // per-sample from sr (the old fixed 0.00035/sample was a ~65 ms time constant).
        const float slewTau = ! levelAcquired ? 0.06f : (wanted > autoGain ? 1.2f : 0.35f);
        const float slew = 1.0f - std::exp(-1.0f / float(sr * slewTau));
        if (sounding && ! levelAcquired && std::abs(Decibels::gainToDecibels(wanted / jmax(0.001f, autoGain))) < 1.0f)
            levelAcquired = true;
        const float airCoef = 1.0f - std::exp(-MathConstants<float>::twoPi * 6000.0f / float(sr)); // 6 kHz: lifts 4-7k presence-air, not only fizz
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
            if (sounding || ! levelAcquired) autoGain += slew * (wanted - autoGain); // hold through silence
            for (int c = 0; c < chans; ++c)
            {
                float v = buf.getSample(c, i) + (c == 0 ? side : -side);
                airLow[c] += airCoef * (v - airLow[c]);
                w[c] = (v + airG * (v - airLow[c])) * autoGain * out;
                x[c] = off ? dryAt(c, i) * matchGain : w[c];
            }
            for (int c = 0; c < chans; ++c) x[c] = finiteClamp(x[c], -2.0f, 2.0f, 0.0f);
            lim.process(x, chans);
            o2 += x[0] * x[0];
            for (int c = 0; c < chans; ++c) buf.setSample(c, i, x[c]);
        }
        if (sounding && ! off)
        {
            outE = outE > 0 ? outE + k * (o2 / n - outE) : o2 / n;
            if (dryE > 0) // matched bypass, smoothed so A/B level does not jump block to block
            {
                const float targetMatch = jlimit(0.125f, 8.0f, float(std::sqrt(outE / dryE)));
                matchGain += (1.0f - std::exp(-float(n / (sr * 0.5)))) * (targetMatch - matchGain);
            }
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
            if (r != nullptr && r->sampleRate >= 8000 && r->sampleRate <= 192000
                && r->numChannels >= 1 && r->lengthInSamples > 8192)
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
                else widthEst = 0.0f; // mono reference: do not keep the previous song's width
                fftOk = fftPackingOk();
                auto vocal = isolate(b, r->sampleRate);
                auto vocalAnalysis = isolate(b, r->sampleRate, true);
                p = analyse(vocal.data(), len, r->sampleRate, &delaySec);
                k = findKey(b, r->sampleRate, vocalAnalysis);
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
                    fitKey = k.key; newKey = -1; fitKeyPublic = k.key; // song key display-only until Use song key is pressed
                    fitKey2 = k.second; halvesAgree = k.halvesAgree; conf = k.conf; cents = k.cents; hardness = k.hardness; spaceEst = p.space; delayEst = delaySec; suggest = true; dirty = true;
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
    // Brightness gap in dB: mean (ref-mine) over 2-12 kHz minus mean over 120-1000 Hz,
    // from the mean-normalised profiles. Positive = reference brighter / less muddy than
    // your learned voice. Caller must hold lock (reads ref/mine).
    float brightnessGapLocked() const
    {
        if (! ref.valid || ! mine.valid) return 0.0f;
        double hi = 0, lo = 0; int hn = 0, ln = 0;
        for (int b = 0; b < bands; ++b)
        {
            const float hz = bandHz(b), d = ref.db[b] - mine.db[b];
            if (hz >= 2000.0f && hz <= 12000.0f) { hi += d; ++hn; }
            else if (hz >= 120.0f && hz < 1000.0f) { lo += d; ++ln; }
        }
        return (hn > 0 && ln > 0) ? float(hi / hn - lo / ln) : 0.0f;
    }
    // v9 harshness budget: EQ match already lifts 2-12 kHz toward the reference, so
    // Air is only the remainder, capped 0.45 (v8: 0.70 unscaled by Amount, which
    // overshot presence 15.4% vs the 12.3% reference share in the v8 test).
    float fitAirLocked() const { const float g = brightnessGapLocked(); return g <= 0.0f ? 0.0f : jlimit(0.0f, 0.45f, 0.07f * g); }
    // One coherent set of fit defaults, used by BOTH a fresh fit and Reset to fit so they
    // can never diverge again (v7 reset Air to 0 / De-ess 0.5 regardless of the song).
    // Estimates are capped gentler than v7: VoiceFit now sits on top of the intact usual
    // chain, so reverb/delay/drive/width must season, not replace, that chain.
    // Caller must hold lock. Does not touch Amount, Vocal Volume or the beat key.
    void applyFitDefaultsLocked()
    {
        const float gap = brightnessGapLocked();
        brightGap = gap;
        const float airFit = fitAirLocked();
        set(air, airFit);
        set(deess, jlimit(0.30f, 0.50f, 0.50f - 0.25f * airFit)); // fitted Air keeps a real de-ess floor (harshness guard)
        set(strength, suggestedStrength());
        set(delayAmt, jlimit(0.02f, 0.08f, 0.02f + 0.04f * spaceEst.load()));
        set(width, jlimit(0.05f, 0.32f, 0.05f + 0.22f * widthEst.load())); // widthEst is full-mix width, not vocal width: cap it
        if (ref.valid)
        {
            set(reverbAmt, jlimit(0.05f, 0.25f, 0.05f + 0.20f * ref.space));
            // Crest is a weak distortion proxy (a loud mastered beat leaks in and
            // lowers it), so the drive estimate is bounded tighter than v8.
            set(driveAmt, jlimit(0.0f, 0.30f, (13.0f - ref.crest) / 16.0f));
        }
    }
    // The fitted SONG key is a reference estimate and NEVER writes the beat key --
    // not in Pro 11, not in Built-in, not past the confidence gate, not on Reset.
    // The beat key is manual and always wins (Slow Talk is F Minor whatever song
    // was fitted). The only path from song key to beat key is this explicit button
    // press, which is the user choosing it with the confidence on the button.
    void useSongKey()
    {
        const ScopedLock sl(lock);
        if (fitKey < 0 || fitKey > 23) return;
        key->setValueNotifyingHost(key->convertTo0to1(float(fitKey % 12)));
        scale->setValueNotifyingHost(scale->convertTo0to1(float(fitKey / 12)));
    }
    void resetToFit()
    {
        const ScopedLock sl(lock);
        // Amount 0.50, not 0.76: EQ already applies at sqrt(Amount)=71% there, fx at 50%,
        // auto-level targets dry+2.5 dB -- right for on-top use. Raise it for standalone.
        set(amount, 0.50f);
        set(gainDb, 0);
        applyFitDefaultsLocked(); // Reset never touches the beat key either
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
        o.writeInt(0x56460009); // v9: identical layout to v8; v2-v8 still load
        for (auto* p : getParameters()) o.writeFloat(p->getValue());
        o.write(&ref, sizeof(Profile)); o.write(&mine, sizeof(Profile));
        o.writeString(songName);
        o.writeInt(fitKey); o.writeFloat(conf); o.writeFloat(cents); o.writeFloat(hardness); o.writeFloat(widthEst); o.writeFloat(spaceEst); o.writeFloat(delayEst); o.writeInt(fitKey2.load()); o.writeBool(halvesAgree.load()); o.writeFloat(brightnessGapLocked());
    }
    void setStateInformation(const void* data, int size) override
    {
        MemoryInputStream in(data, (size_t) size, false);
        const int magic = size >= 4 ? in.readInt() : 0;
        const int count_ = (magic >= 0x56460004 && magic <= 0x56460009) ? 15 : magic == 0x56460003 ? 14 : magic == 0x56460002 ? 10 : 0;
        if (count_ == 0 || size < int(4 + count_ * 4 + 2 * sizeof(Profile)) || size > 1024 * 1024) return;
        for (int i = 0; i < count_; ++i)
        {
            const float v = in.readFloat();
            getParameters()[i]->setValueNotifyingHost(std::isfinite(v) ? jlimit(0.0f, 1.0f, v)
                                                                       : getParameters()[i]->getDefaultValue());
        }
        const ScopedLock sl(lock);
        Profile r, v;
        in.read(&r, sizeof(Profile)); in.read(&v, sizeof(Profile));
        sanitizeProfile(r); sanitizeProfile(v);
        ref = r;
        if (v.valid) mine = v;
        songName = in.readString();
        if (magic >= 0x56460003) { fitKey = jlimit(-1, 23, in.readInt()); conf = finiteClamp(in.readFloat(), 0.0f, 1.0f, 0.0f); cents = finiteClamp(in.readFloat(), -50.0f, 50.0f, 0.0f); }
        else fitKey = -1;
        if (magic >= 0x56460004 && in.getNumBytesRemaining() >= 12) { hardness = finiteClamp(in.readFloat(), 0.0f, 1.0f, 0.5f); widthEst = finiteClamp(in.readFloat(), 0.0f, 1.0f, 0.2f); spaceEst = finiteClamp(in.readFloat(), 0.0f, 1.0f, 0.5f); }
        if (magic >= 0x56460006 && in.getNumBytesRemaining() >= 4) delayEst = finiteClamp(in.readFloat(), 0.12f, 0.45f, 0.25f);
        fitKeyPublic = fitKey;
        if (magic >= 0x56460007 && in.getNumBytesRemaining() >= 5) { fitKey2 = jlimit(-1, 23, in.readInt()); halvesAgree = in.readBool(); }
        else { fitKey2 = -1; halvesAgree = false; } // old states: gate stays closed, manual key wins
        // v8 trailing field; older states recompute it from the profiles. Loading a state
        // never rewrites Amount/Air/De-ess to the new defaults -- presets stay as saved
        // until the user presses Reset to fit.
        if (magic >= 0x56460008 && in.getNumBytesRemaining() >= 4) brightGap = finiteClamp(in.readFloat(), -20.0f, 20.0f, 0.0f);
        else brightGap = brightnessGapLocked();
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
        // Exact linear autocorrelation via FFT (zero-padded 4096): same values as the
        // direct O(n^2) sum, a fraction of the CPU. No allocation: acBuf is prepared.
        const int lo = jmax(2, int(sr / 700)), hi = jmin(1024, int(sr / 70));
        float acv[1024] {};
        float best = 0; int lag = 0;
        if ((int) acBuf.size() >= 8192)
        {
            std::fill(acBuf.begin(), acBuf.end(), 0.0f);
            for (int i = 0; i < 2048; ++i) acBuf[(size_t) i] = f[i] - float(mean);
            pitchFft.performRealOnlyForwardTransform(acBuf.data());
            for (int k = 0; k <= 2048; ++k)
            {
                const float re = acBuf[2 * k], im = acBuf[2 * k + 1];
                acBuf[2 * k] = re * re + im * im;
                acBuf[2 * k + 1] = 0.0f;
            }
            pitchFft.performRealOnlyInverseTransform(acBuf.data());
            const float ac0 = acBuf[0];
            if (ac0 > 0)
                for (int t = lo; t < hi; ++t)
                {
                    acv[t] = acBuf[(size_t) t] / ac0;
                    if (acv[t] > best) { best = acv[t]; lag = t; }
                }
        }
        if (lag > 0)
            for (int t = lo; t < lag; ++t)
                if (acv[t] > best * 0.92f) { lag = t; best = acv[t]; break; } // octave guard
        const int idx = int((frameTime / 256) & 127);
        frameTimes[idx] = frameTime;
        frameConf[idx] = best;
        // Confidence hysteresis: enter voiced strict (protects onsets/consonants),
        // stay voiced through confidence dips when the period agrees. Replica:
        // voiced continuity +3pp, deviation unchanged. (Parabolic period
        // interpolation measured worse offline; integer period stays.)
        const bool enter = best >= 0.68f;
        const bool stay = prevPeriod > 0 && best >= 0.55f
                       && std::abs(float(lag) - prevPeriod) <= 0.08f * prevPeriod;
        framePeriod[idx] = ((enter || stay) && lag > 0 && rms >= 0.0025f) ? float(lag) : 0.0f;
        prevPeriod = framePeriod[idx];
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
        (void) centre;
        if (count < 2) // unvoiced: bypass tuning (dry grain), forget the last note
        {
            if (ratioOut != nullptr) { lastSnapped = -999; *ratioOut = 1.0f; }
            return 0.0f;
        }
        std::sort(vals, vals + count);
        if (count == 2 && vals[1] > vals[0] * 1.06f) // two stray frames must not invent a pitch
        {
            if (ratioOut != nullptr) *ratioOut = 1.0f;
            return 0.0f;
        }
        const float period = (count % 2 == 1) ? vals[count / 2]
                                              : 0.5f * (vals[count / 2 - 1] + vals[count / 2]);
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
            // Note hysteresis: keep the previous scale note unless the new one is
            // clearly closer (>7 cents better) or a real jump (>2 semitones). Stops
            // grain-to-grain note flipping/warble around a scale boundary.
            if (lastSnapped > -900 && snapped != lastSnapped && std::abs(snapped - lastSnapped) <= 2
                && std::abs(note - float(lastSnapped)) < dist + 0.07f)
            {
                snapped = lastSnapped;
                dist = std::abs(note - float(snapped));
            }
            lastSnapped = snapped;
            // Fade correction in from 4 cents (v8 stepped from none at 10 cents to
            // full, which warbles around the deadband edge) and clamp the correction
            // to 1.5 semitones so a stray period estimate cannot yank the grain.
            const float corr = jlimit(-1.5f, 1.5f, float(snapped) - note);
            const float fade = jlimit(0.0f, 1.0f, (dist - 0.04f) / 0.08f);
            *ratioOut = std::pow(2.0f, strength->get() * corr * fade / 12.0f);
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
            newKey = -1; // a fit never writes the beat key; see useSongKey()
            if (ref.valid)
            {
                applyFitDefaultsLocked(); // same defaults as Reset to fit, incl. Air/De-ess
                fresh = mine.valid;
            }
        }
        if (dirty || std::abs(lastAmount - amount->get()) > 0.01f) rebuild(); // knob drags: fewer IR reloads
        if (fresh) savePreset();
    }

    void rebuild()
    {
        const ScopedLock sl(lock);
        dirty = false; lastAmount = amount->get();
        const bool ready = ref.valid && mine.valid;
        // v8 EQ guardrails (the v7 fit came out muddier/darker than the usual chain):
        //  - no boost at all in 200-500 Hz mud, at most +1.5 dB below 200 Hz, plus a
        //    mud-cut bias, so matching can never add mud -- only remove it;
        //  - if the reference is brighter than your voice, 2-12 kHz gains have a floor
        //    at/above 0 dB, so the fitted output can never be darker than the dry input;
        //  - presence/air cuts are capped shallow even if the reference is darker;
        //  - EQ Amount follows sqrt(Amount): 0.3 -> 55%, 0.5 -> 71% of the match, so a
        //    gentle on-top Amount still actually moves the tone (fx stay linear).
        const float eqAmt = std::sqrt(jlimit(0.0f, 1.0f, lastAmount));
        bool refBrighter = false;
        // Harshness guard: presence/air boost may not overshoot the reference. The
        // cap is the measured presence gap (2-7 kHz vs 400 Hz-2 kHz, ref minus
        // your voice) + 1 dB, hard-capped at 4.5 dB pre-Amount (v8 allowed 7-9 dB
        // plus an unscaled Air shelf, and overshot presence in the v8 test).
        // Floors still stop a brighter reference being fitted darker than dry.
        float presCap = 4.5f, airCap = 5.0f;
        if (ready)
        {
            double hi = 0, pres = 0, airB = 0, mid = 0; int hn = 0, pn = 0, an = 0, mn = 0;
            for (int b = 0; b < bands; ++b)
            {
                const float hz = bandHz(b), d = ref.db[b] - mine.db[b];
                if (hz >= 2000.0f && hz <= 12000.0f) { hi += d; ++hn; }
                if (hz >= 2000.0f && hz < 7000.0f) { pres += d; ++pn; }
                else if (hz >= 7000.0f && hz <= 14000.0f) { airB += d; ++an; }
                else if (hz >= 400.0f && hz < 2000.0f) { mid += d; ++mn; }
            }
            refBrighter = hn > 0 && hi / hn > 0.5;
            brightGap = brightnessGapLocked();
            if (pn > 0 && mn > 0) presCap = jlimit(1.0f, 4.5f, float(pres / pn - mid / mn) + 1.0f);
            if (an > 0 && mn > 0) airCap = jlimit(1.5f, 5.0f, float(airB / an - mid / mn) + 1.5f);
        }
        auto clampGainDb = [refBrighter, presCap, airCap](float hz, float g) // pre-Amount dB
        {
            if (hz < 120.0f)  return jlimit(-5.0f, 1.0f, g);
            if (hz < 200.0f)  return jlimit(-6.0f, 1.5f, g);
            if (hz < 500.0f)  return jlimit(-7.0f, 0.0f, g);   // mud: cut only
            if (hz < 1000.0f) return jlimit(-6.0f, 2.5f, g);
            if (hz < 2000.0f) return jlimit(-4.0f, 3.5f, g);
            if (hz < 4000.0f) return refBrighter ? jlimit(0.5f, presCap, g) : jlimit(-3.0f, presCap, g);
            if (hz < 7000.0f) return refBrighter ? jlimit(1.0f, presCap, g) : jlimit(-3.0f, presCap, g);
            return refBrighter ? jlimit(1.0f, airCap, g) : jlimit(-3.0f, airCap, g); // 7k+: air, capped vs reference
        };
        float gain[bands] {};
        if (ready)
        {
            float raw[bands] {};
            for (int b = 0; b < bands; ++b)
            {
                const float hz = bandHz(b);
                float sum = 0, wsum2 = 0;
                for (int j = jmax(0, b - 1); j <= jmin(bands - 1, b + 1); ++j)
                {
                    const float w = j == b ? 2.0f : 1.0f; // 1-2-1 smoothing of the match
                    sum += w * (ref.db[j] - mine.db[j]); wsum2 += w;
                }
                float g = sum / wsum2;
                if (hz >= 200.0f && hz < 500.0f) g -= 1.0f;       // mud-cut bias
                else if (hz >= 120.0f && hz < 800.0f) g -= 0.5f;  // shoulders of the mud
                raw[b] = clampGainDb(hz, g);
            }
            for (int b = 0; b < bands; ++b) // smooth final gains, then re-clamp: caps/floors are invariants
            {
                const float lo = raw[jmax(0, b - 1)], hi2 = raw[jmin(bands - 1, b + 1)];
                gain[b] = clampGainDb(bandHz(b), 0.25f * lo + 0.5f * raw[b] + 0.25f * hi2) * eqAmt;
            }
        }
        std::vector<float> d(2 * N);
        for (int k = 0; k <= N / 2; ++k)
        {
            float hz = jmax(60.0f, float(k * sr / N));
            float at = jlimit(0.0f, bands - 1.0f, std::log(hz / 60.0f) / std::log(16000.0f / 60.0f) * (bands - 1));
            int b = jmin(bands - 2, int(at));
            // Clamp again after interpolation so no frequency below 500 Hz can exceed
            // the mud cap by blending toward a higher band, and the air floor holds
            // at every bin, not only at band centres.
            const float gdb = clampGainDb(hz, jmap(at - b, gain[b], gain[b + 1]) / jmax(0.001f, eqAmt)) * eqAmt;
            d[(size_t) (2 * k)] = Decibels::decibelsToGain(ready ? gdb : 0.0f);
        }
        dsp::FFT fft(order);
        fft.performRealOnlyInverseTransform(d.data());
        AudioBuffer<float> ir(1, N);
        for (int i = 0; i < N; ++i)
            ir.setSample(0, i, d[(size_t) ((i + N / 2) % N)] * (0.5f - 0.5f * std::cos(MathConstants<float>::twoPi * i / N)));
        conv.loadImpulseResponse(std::move(ir), sr, dsp::Convolution::Stereo::no, dsp::Convolution::Trim::no, dsp::Convolution::Normalise::no);
        // Gentler, higher threshold than v7 (mine.level-2 crushed an already-loud usual
        // chain into mud); ratio capped and scaled by Amount. Auto-level makes up level.
        threshold = ready ? jlimit(-18.0f, -8.0f, mine.level + 6.0f) : 0.0f;
        compRatio = ready ? 1.0f + lastAmount * jlimit(0.3f, 2.2f, (mine.range - ref.range) / 2.0f + 1.2f) : 1.0f;
        fitReady = ready;
    }

    dsp::Convolution conv;
    dsp::FFT pitchFft { 12 };
    std::vector<float> acBuf;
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
    bool prevTune = false; // audio thread only: Built-in switch-on backfill
    bool levelAcquired = false; // audio thread only
    int fitKey = -1;
    std::atomic<bool> suggest { false };
    double sr = 44100, songRate = 44100, playPos = 0;
    float lastAmount = 0, phase = 0, ratio = 1, target = 1, mix = 0, sib = 0, lowState[2] {}, half = 0, smoothNote = -1.0f;
    float pitchLow = 0, voiceConf = 0, noteHist[5] {};
    int pos = 0, ePos = 0, hPos = 0, pFill = 0, newKey = -1, noteCount = 0, lastSnapped = -999, candSnapped = -999, candCount = 0;
    int64 inPos = 0, nextFrame = 0;
    double anaMark = 2048.0, synMark = 2048.0, marks[512] {};
    int markCount = 0;
    float framePeriod[128] {}, frameConf[128] {}, prevPeriod = 0;
    int64 frameTimes[128] {};
    ThreadPool pool { 1 };
};

class Editor : public AudioProcessorEditor, public FileDragAndDropTarget, private Timer
{
public:
    explicit Editor(VoiceFit& v) : AudioProcessorEditor(v), p(v)
    {
        for (Component* c : std::initializer_list<Component*> { &tabs[0], &tabs[1], &tabs[2], &open, &play, &learn, &save, &load,
                                                               &tune, &bypass, &keyDown, &keyVal, &keyUp, &scaleVal, &useSongKeyBtn, &status, &info, &source, &flip, &reset, &modeBox, &tuneModeBox, &list, &vocalVol, &vocalVolLabel, &beatKeyLabel })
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
        // Beat key / scale / mode / tuning mode are steppers and cycle buttons, NOT
        // ComboBox popups. A popup is a separate OS window: under remote/PC control
        // it can fail to open, open off-screen, or be dismissed by a focus change
        // before a choice lands -- and a half-landed popup choice silently changes
        // the key. A stepper click is one deterministic step, the current value is
        // always on the button, and nothing here can be changed by a glitch.
        // The parameters themselves are unchanged (same ids/order for state/host).
        auto stepKey = [this](int delta)
        {
            const int k = (p.key->getIndex() + delta + 12) % 12;
            p.key->setValueNotifyingHost(p.key->convertTo0to1(float(k)));
        };
        keyDown.setButtonText("<"); keyUp.setButtonText(">");
        keyDown.onClick = [stepKey] { stepKey(-1); };
        keyUp.onClick = [stepKey] { stepKey(1); };
        keyVal.onClick = [stepKey] { stepKey(1); };
        scaleVal.onClick = [this]
        { p.scale->setValueNotifyingHost(p.scale->convertTo0to1(float((p.scale->getIndex() + 1) % 3))); };
        modeBox.onClick = [this]
        { p.mode->setValueNotifyingHost(p.mode->convertTo0to1(float((p.mode->getIndex() + 1) % 3))); };
        tuneModeBox.onClick = [this]
        { p.tuneMode->setValueNotifyingHost(p.tuneMode->convertTo0to1(float((p.tuneMode->getIndex() + 1) % 3))); };
        useSongKeyBtn.onClick = [this] { p.useSongKey(); };
        beatKeyLabel.setText("BEAT KEY (manual - always wins)", dontSendNotification);
        beatKeyLabel.setJustificationType(Justification::centredLeft);
        beatKeyLabel.setFont(FontOptions(13.0f).withStyle("Bold"));
        keyVal.setTooltip("Beat key: set this to your beat with < >. The fitted song key never overwrites this.");
        scaleVal.setTooltip("Beat scale: click to cycle Major / Minor / Chromatic (relative major/minor share notes).");
        tuneModeBox.setTooltip("Click to cycle tuning mode. Auto-Tune Pro 11: put Pro 11 in the slot before VoiceFit. Built-in: VoiceFit tunes to the beat key.");
        modeBox.setTooltip("Click to cycle Lead, Double (centred, drier) or Adlib (wider, wetter).");
        useSongKeyBtn.setTooltip("Copy the fitted song key into the beat key. Only this button can do that; a fit never does it by itself.");
        list.setTooltip("Saved fit presets, named by song.");
        int focusOrder = 1;
        for (Component* c : std::initializer_list<Component*> { &tabs[0], &tabs[1], &tabs[2], &open, &play, &source, &learn, &bypass,
                                                               &vocalVol, &tuneModeBox, &keyDown, &keyVal, &keyUp, &scaleVal, &useSongKeyBtn, &flip, &modeBox, &reset, &list, &save, &load })
        {
            c->setWantsKeyboardFocus(true);
            c->setMouseClickGrabsKeyboardFocus(true);
            c->setExplicitFocusOrder(focusOrder++);
        }
        list.setTitle(list.getTooltip());
        for (int i = 0; i < 9; ++i) if (i != 5) { knobs[i].setWantsKeyboardFocus(true); knobs[i].setExplicitFocusOrder(focusOrder++); }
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
        tune.setBounds(0, 0, 0, 0); beatKeyLabel.setBounds(170, 288, 204, 18);
        useSongKeyBtn.setBounds(380, 286, 204, 20);
        tuneModeBox.setBounds(16, 308, 150, 26);
        keyDown.setBounds(170, 308, 28, 26); keyVal.setBounds(200, 308, 52, 26); keyUp.setBounds(254, 308, 28, 26);
        scaleVal.setBounds(286, 308, 76, 26);
        flip.setBounds(366, 308, 76, 26); modeBox.setBounds(446, 308, 62, 26); reset.setBounds(512, 308, 72, 26);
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
                           : ! p.mine.valid ? "Waiting for your voice: press Learn"
                           : "Fitted  |  song key (reference) " + VoiceFit::keyName(p.fitKeyPublic)
                              + (p.fitKeyPublic >= 0 ? " / " + VoiceFit::keyName(relativeKey(p.fitKeyPublic)) : "")
                              + " " + String(roundToInt(p.conf * 100)) + "%"
                              + (p.fitKey2.load() >= 0 ? " (next " + VoiceFit::keyName(p.fitKey2.load()) + ")" : "")
                              + (p.halvesAgree.load() ? ", halves agree" : ", halves disagree")
                              + (p.keyGate() ? "" : ", weak guess") + " - beat key kept unless you press Use song key"
                              + ", tuning " + String(roundToInt(p.cents.load())) + " cents"
                              + (p.fftOk.load() ? "" : "  |  FFT CHECK FAILED"), dontSendNotification);
            const int tmIdx = p.tuneMode->getIndex();
            const String beatKey = p.key->choices[p.key->getIndex()] + " " + p.scale->choices[p.scale->getIndex()];
            info.setText(tmIdx == 1 ? "BEAT KEY: " + beatKey + " (manual)  |  set Pro 11 to this, suggested Retune " + String(p.suggestedRetune()) + " (estimated)"
                         : tmIdx == 2 ? "BEAT KEY: " + beatKey + " (manual)  |  tuning off"
                         : "BEAT KEY: " + beatKey + " (manual)  |  Built-in tuning, character " + String(roundToInt(p.hardness * 100)) + "% hard, strength " + String(p.strength->get(), 2), dontSendNotification);
            auto setBtn = [](TextButton& b, const String& t) { if (b.getButtonText() != t) b.setButtonText(t); };
            setBtn(keyVal, p.key->choices[p.key->getIndex()]);
            setBtn(scaleVal, p.scale->choices[p.scale->getIndex()]);
            setBtn(modeBox, p.mode->choices[p.mode->getIndex()]);
            setBtn(tuneModeBox, p.tuneMode->choices[p.tuneMode->getIndex()]);
            setBtn(useSongKeyBtn, p.fitKeyPublic >= 0
                       ? "Use song key " + VoiceFit::keyName(p.fitKeyPublic) + " (" + String(roundToInt(p.conf.load() * 100)) + "%)"
                       : "Use song key (fit a song first)");
            useSongKeyBtn.setEnabled(p.fitKeyPublic >= 0);
            learn.setButtonText(p.learning ? "Stop" : p.mine.valid ? "Relearn" : "Learn my voice");
        }
        play.setButtonText(p.playing ? "Stop song" : "Play");
        tune.setButtonText("Tuning"); tune.setVisible(false);
        repaint();
    }
    VoiceFit& p;
    int tab = 0;
    TextButton tabs[3], open { "Open" }, play, learn, source, flip { "Relative key" }, reset { "Reset to fit" }, save { "Save" }, load { "Load" }, tune, bypass { "Bypass" };
    TextButton keyDown, keyVal, keyUp, scaleVal, modeBox, tuneModeBox, useSongKeyBtn; // steppers/cycles, no popups
    ComboBox list;
    Array<File> files;
    int seen = 0;
    Label status, info, labels[9], beatKeyLabel;
    Slider knobs[9], vocalVol;
    Label vocalVolLabel;
    std::unique_ptr<SliderParameterAttachment> vv;
    OwnedArray<SliderParameterAttachment> sa;
    std::unique_ptr<ButtonParameterAttachment> ta, ba;
    std::unique_ptr<FileChooser> chooser;
};

AudioProcessorEditor* VoiceFit::createEditor() { return new Editor(*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new VoiceFit(); }
