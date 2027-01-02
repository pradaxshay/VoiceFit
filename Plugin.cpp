#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include <cstdio> // v20: snprintf in region-drag label helper
using namespace juce;

// v23 SPLEETER BEAT-REMOVER (Shayan rejected basic isolation: beat still
// there). Offline separation proven first (separate.py, same STFT/mask/
// gate recipe ported below): gap reduction 45.0 dB, sub 20-120 Hz
// -71.7 dB, loud retention -2.8 dB on the Nettspend reference.
// Integration per v20/SPLEETER-INTEGRATION-DESIGN.md: Deezer Spleeter
// 2-stem ONNX (code+weights MIT per JOSS own-use notices; sherpa-onnx
// conversion Apache-2.0), ONNX Runtime MIT DYNAMICALLY loaded by full
// path (never a static import: missing DLL/models can never stop the
// plugin loading in FL), model sha256 pinned and checked at load,
// graceful fallback to the v22 basic coherence isolation labelled
// "iso basic" vs "iso Spleeter", hybrid profile (bands 26-27 above
// Spleeter's ~11 kHz ceiling come from the basic isolate, level-matched
// in the 7-10 kHz overlap), in-memory only (separated vocal is never
// written to disk by the fit; only his explicit Export button writes),
// progress % + Cancel while pulling the vocal out, region refits reuse
// the in-memory separation. Ref solo/dry-ish preview + export and the
// fit isolation all use the Spleeter vocal when it ran. No new params,
// state magic 0x56460012 unchanged, old states load exactly, top text
// exact, manual beat key never overwritten, both tuning modes kept,
// audio thread untouched (separation is pool-thread fit work only).
// Build note: CI copies onnxruntime_c_api.h (pinned ORT release) next
// to Plugin.cpp; without it __has_include compiles the fallback only,
// so the build stays green and the plugin honestly reports iso basic.
#if defined(_WIN32) && defined(__has_include) && __has_include("onnxruntime_c_api.h")
 #define VF_SPLEETER 1
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOGDI
  #define NOGDI
 #endif
 #include <windows.h>
 #ifdef Rectangle
  #undef Rectangle
 #endif
 #include "onnxruntime_c_api.h"
#else
 #define VF_SPLEETER 0
#endif

// v22 (offline, NOT built/installed/heard): Shayan on v21: getting better,
// keep working. Honest v21 fails: Nettspend/Function knobs barely diverged
// (only Distortion/Width; space pinned 1.23 both, Air capped 0.55 both),
// gap band shares high, spread mostly under target, fitted stem TP +0.58,
// no reference-solo export route, formant/drive estimators distrusted.
// Sim first (v22-sim.py/sim2, real refs through a numpy port of the isolate;
// space_old reproduced 1.231 both): (1) Space = median tail LEVEL at
// +12/+24 frames after phrase offsets (Nett -5.7/-6.0 dB, Func -4.2/-4.0),
// not saturated time-to--12dB: space ~0.94 vs ~1.14, so Reverb/Delay/room/
// predelay/comp-release/doubler finally diverge. Density can contaminate
// tail level (next phrase reads as tail) -- median over offsets, labelled
// estimate. (2) Air fit slope 0.048->0.034 cap 0.52 (brightGap ~14 capped
// both at 0.55 in v21; now ~0.49 vs ~0.47) with DSP air gain x1.13 so the
// fitted operating point (loud air PASS 1.01-1.27%) does not move.
// (3) Formant centroid detrended (log-power vs log-freq line removed):
// synthetic tilt +-3 dB/oct moved old centroid 782<->922, detrended
// 855<->862; exponent 1.20, clamp 88-112 (was 0.80, 78-122 tone-chasing).
// (4) Drive: flatness weight 0.80->0.35 (follows tone, Claude), crest
// slope /20->/13 so crest difference separates Distortion more.
// (5) Gaps/spread: expander coeff/cap up, close smoothing 130->70 ms
// (Claude lever), gap presence duck 0.70->0.95, gap HF cut coeff up.
// Delta sim on v21 stems: p10 -1.8 dB, spread +1.8, loud presence held;
// gap band SHARES barely move (level paradox) -- absolute gap level is
// the win, shares may still fail provisional targets. (6) Stem TP:
// limiter ceiling -2.0->-2.9 dBFS + loud-only rider makeup, so stem TP
// ~+0.58 -> ~-0.3 after downstream fader without burying loud phrases
// (sim ceil-3.0/makeup0.5: p95 -0.42, peak stem -0.42). (7) Export ref
// vocal: two real buttons in More panel write the isolated reference
// vocal (preset-on, as printed) and dry-ish WAVs. No new params: state
// magic 0x56460012 unchanged, v21 states/presets load exactly, top text
// exact, manual beat key never overwritten, both tuning modes kept.
//
// v21 (offline, NOT built/installed/heard): Shayan on v20: getting better,
// keep improving, add more functions/buttons that help. (1) Presence/air
// pulled back partway: v20 loud presence 8.38-9.34% / air 1.98-2.06% vs
// targets 3.5-5.5 / 0.8-1.6, v19 was 2.85-3.28 / 0.48-0.59, so the dynamic
// lift increment is roughly halved (soft brightScale, pres coeff
// 0.72->0.48, Air fit slope/cap and loud air mult down, static pres/air
// caps and air shelf down, de-ess/guard/brake thresholds a touch lower) --
// aim midway, not back to dark; the v20 de-esser envelope detector stays.
// (2) Gaps tightened (v20 p10 +3.6..+4.3 dB washed): expander coeff/cap
// up, wet-gate floor/hold/close down, duck floors down + release slower,
// gap presence duck + HF tail cut deeper, air gap knee later. Smoothing,
// hold and 35 ms lookahead unchanged in kind so tails fade, not chop.
// (3) Nettspend-vs-Function divergence: mappings that saturated both fits
// to identical knobs (Air 0.68 cap, Reverb 0.17 cap, Delay 0.07, De-ess
// 0.78) are rescaled so measured estimator differences pass through; the
// space decay window extends 24->36 frames and space unclamps to 1.25 so
// two wet references no longer both pin at space=1. Delay now weights echo
// confidence more (measured conf 0.31 vs 0.16), Width/Formant/comp slopes
// widen. No estimator values invented: if two references truly measure the
// same, their knobs still match. Refit required to land new fit defaults.
// (4) New real controls, appended params only (24 -> 29, old IDs/order
// kept), state magic 0x56460012; v20 state (0x56460011, 24 params) loads
// with neutral trim defaults, older states as before. More-controls panel
// (button in the empty flip/mode/reset row slot): Brightness, Gap Cleanup,
// Width Trim, Echo/Space Trim, Punch -- all wired to DSP and saved in
// state/presets. A/B Bypass button relabelled (existing level-matched
// bypass param, crossfaded). Save-fit button in the panel calls the
// existing preset save; load stays on the Presets tab. Fresh fit preserves
// trims (user taste); Reset to fit restores neutral trims. Manual beat key
// never overwritten; both tuning modes and big Vocal Volume unchanged.
// v21 compare (Shayan 03:37): Ref button cycles Song / Vocal solo / Vocal
// dry-ish, Play ref previews it level-matched to his fitted vocal output
// (stop = back to his fitted vocal: sequential A/B), A/B Bypass = his dry
// vocal. Vocal solo uses the existing basic coherence isolation (beat
// leaks; Spleeter bundle ~95-110 MB is still his pending decision, no
// weights downloaded). Dry-ish is approximate de-processing only (tail
// gate + HF tame + level match): baked reverb/comp/tune in the reference
// cannot truly be removed, and the UI tooltip says so. Extras (03:38
// latitude, More panel only): Undo fit knobs (param snapshot before a
// fresh fit/Reset; beat key/scale excluded from restore), Export preset
// to a .voicefit file, fit-confidence readout. No new params.

// v20 (offline, NOT built/installed/heard): region drag UI on the Song-tab
// waveform, on top of the exact v19 source (217,639 bytes, sha256
// 3dc822d6400567769bae6c154de98cd98f7d1389a4db9576f5aff7541a382f29,
// BUILD-INFO in ../v19/artifact/). Drag = refit tone/dynamics/space from
// that stretch only (v19 refitRegion plumbing; key/tempo/echo/width/clip
// stay full-song); a plain click clears an active region back to the whole
// song and does nothing when no region is active (no surprise refit);
// drags under 8 s expand symmetrically to 8 s, clamped inside the song;
// songs under 8 s refuse with a message. No new parameters (24 IDs/order
// unchanged), state magic 0x56460011 and trailing region fields unchanged,
// top text exact, no audio-thread change (drag work is message-thread UI
// plus the existing fit pool job). Spleeter isolation is design-only in
// SPLEETER-INTEGRATION-DESIGN.md -- no model/runtime code in this file.
// v20 DSP pass (2027-01-02, Shayan on v19 demos: "getting better but keep
// working"): gap wash / loud presence-air / Nettspend-vs-Function divergence,
// delta-simmed on the v19 stems (dsp-sim.py + dsp-sim-results.json; sim is
// post-hoc delta processing, not a re-render, and claims no likeness).
// (1) Expander eff. coeff 8->12.5 cap -7.5->-11 dB Lead, static auto-level
// -0.45 dB traded for loud rider +0.45 dB, wet gate floor/hold/close
// tightened, duck release slower + floors lower, gap presence duck +
// deeper gap HF cut, air gate shifted loud-only. (2) Presence/shoulder
// bands 1-pole -> 2-pole (old band was 43% clarity leak, 34% presence),
// coefficients recalibrated by transfer magnitude, brightScale widened
// past its old saturation, Air fit cap 0.52->0.68 with loud multiplier
// fitted by brightScale, static presCap ceiling 1.2->1.6 dB. (3) Fitted
// mappings that saturated both references to identical knobs (v19 UI:
// Reverb 0.15, De-ess 0.72, Air 0.52 at caps for both) widened: space
// estimate unclamped (decay /14 -> /20, consumers recalibrated), reverb/
// delay/width/de-ess/drive/formant ranges widened, wet caps + doubler
// fitted by space, EQ mud/shoulder/clarity caps + biases fitted by
// brightness gap, comp ratio range widened. Refit required to land the
// new fit defaults; old states load (24 params, magic unchanged) but
// their saved spaceEst reads on the new scale until refit.

// v19: COPY-FIDELITY pass (supersedes building v18 as-is; v18 gap/level
// correctives kept). Audit found Nettspend vs Function fits nearly identical:
// presence EQ capped +0.13..0.32 dB at Amount 0.40, profile not loud-phrase,
// no doubler, drive proxy could read zero, formant reset neutral, de-ess
// fixed, space generic, Built-in residual. v19: loud-weighted fit profile,
// loud-gated dynamic presence/shoulder/air (sim on v16 stem: loud presence
// 2.3->3.7%, shoulder 31.8->26.9%, air 0.47->0.94%, gap presence ~unchanged),
// micro-doubler (loud side/mid -23.2->-17.8 dB sim, corr 0.95), saturation/
// formant/sibilance estimates fitted (drive cap 0.35, de-ess 0.35-0.72,
// formant 85-115), space character fitted wider, presCap ceiling 1.2 dB,
// comp ratio cap 1.6, Built-in fade residual halved + octave fold guard.
// No new params; state magic/ids unchanged, v19 estimates appended as
// trailing state fields (old states load with neutral estimates, v18 ignores
// the trailing fields). Offline code only: not built/installed/heard.
// Echo fix (v20 design, sim v20-echo-fix-sim.py): delayConf gate fix
// (interior local peak only, conf 0 when rejected -- was prominence/0.20
// regardless, so a rejected edge peak still raised fitted Delay amount and
// the Lead wet cap), region-gated sparse-throw tail-bump measurement
// (>=6 phrase offsets, bump>=3.5dB, conf>=0.45; sparse synth 150-375ms
// recovered within 15ms, fb within 0.09; dry measured false-accept 0/15;
// continuous material abstains), and a labelled tempo-guess fallback
// (full-mix flux dotted-8th, conf capped 0.35, UI says "tempo guess";
// Nettspend 274ms/conf0.31, Function 261ms/conf0.16, Slow Talk stems
// abstain 250ms/conf0). Trailing state delayFb/tempoMs/delaySrc appended
// after the v19 estimates, neutral 0 on old states; no new params.
// v18: small corrective delta on v17 (v17 was never built; v16 installed, ear
// verdict pending -- build v18 directly, do not build v17 first). Offline
// delta-simulation of v17 predicted p95 pass (low side), p10/spread likely
// miss, side pass, air/fizz borderline high, so v18 attacks the p10 boundary
// frames (expander knee -8..-18, coeff 12.5, cap -7.5 dB; wet floor 0.04,
// hold 60 ms @0.30, close 90 ms, wet caps x0.85), lifts the loud-only rider
// (p95 was low), and trims air (mult 2.1, fitted cap 0.46, tail 5%).
// Code-review P0 fixes: limiter GR cap removed (honest GR/clamp meters),
// width one lever only (fitted Width back to v16 0.10-0.22, v17 side
// coefficients kept), EQ biases applied before a final-cap re-clamp with
// static 2k/4.2k cuts halved, dynamics Amount-proportional down to Amount 0
// (full boundary attack at Amount 0.40), Built-in ripe gate 13 ms with
// reduced correction while ripening, reset() full no-alloc DSP clear,
// state load clears stale preview + rebuilds synchronously, fresh fit
// preserves Amount/Vocal Volume and sets Pro 11 mode, UI warnings first /
// actual panel values / Auto Key labelled Built-in only, oversized-block
// curve reads clamp to the last value, preview auto-stops on tab/panel.
// No new params: state magic/ids unchanged (0x56460011, 24 params), v2-v17
// load; top text exact; no audio-thread alloc/IO added.
// v17: closeness pass on v16 renders (usual p95 -6.49 p10 -28.02 mud 21.4
// side/mid -29.2; v16 Nettspend Pro 11 p95 -5.59 p10 -19.33 mud 15.0
// shoulder 22.8 presence 6.65 air 1.74 fizz 0.81 side/mid -19.3; Function
// fit mud 11.2 presence 6.95 air 1.84). Loud phrases were already +0.9 dB
// over usual while gaps were still +8.7 dB washed and bright (gap presence
// 16%/fizz 5% of gap power vs 2%/0.1% loud), and width overshot narrow.
// So: deeper soft-knee dry-keyed expander + lower wet floor + gap-only HF
// tail cut, loud rider/auto-level trimmed back, stronger 195 Hz mud bias
// with shoulder protected, loud-gated air up / fizz guard deeper, wet+dry
// side gain up (target side/mid -18..-14), limiter ceiling -2.0 dBFS,
// harder suggested/Built-in tuning, UI label/panel spacing. No new params:
// state/ids unchanged, v2-v16 load. Processing changes hit loaded presets;
// fit-default changes (width/air/de-ess ranges) need a refit/Reset.
// Claude+measurement merge (same v17, offline): gap hold 90 ms, whole-vocal
// expander capped -7 dB (steeper -9..-20 knee inside the cap), wet duck
// floors delay 0.60 / reverb 0.40, wet HP 250 Hz / reverb LP 7 kHz (echo LP
// 5 kHz: literal 7 kHz repeats would refill the measured bright gap wash),
// 30 ms reverb predelay + auto-level freeze in gaps (already in), fixed
// -2.0 dBFS limiter last with gain reduction capped at 3 dB (hard clamp
// remains the true-peak backstop), Built-in held-note candidate ripe after
// 30 ms / 80 ms unvoiced reset / immediate seed on first or >2-semitone
// note / guarded centred median-3 (median-5 fallback when frames disagree).
// v16: Nettspend-closeness pass on v15 measurements (loud p95 -1.0 dB vs usual,
// gap p10 +12.8 dB washed, mud/shoulder/presence high, 7-10k air low, stem TP
// +0.9 = plugin ceiling + downstream Insert-10 fader). Dry-keyed lookahead
// rider/expander + wet-return gate (detector reads the dry ring ~35 ms ahead
// inside the existing PSOLA latency: no added latency), explicit 320 Hz /
// 4.2 kHz / 7-10 kHz EQ biases, gentler comp, less space, soft-clip crest
// shave, limiter ceiling -1.85 dBFS / 4 ms lookahead. Claude merge: rider,
// expander, wet fade, comp attack, EQ centres, TP aim -2 internal; deferred
// Tune-only appended param (state/routing risk) and 15-20c hysteresis
// (measured flat residue). No new params: state/ids unchanged, v2-v15 load.
// v15: UI no-overlap (opaque panels, header/beat-key spacing) + safe guards.
// v14: measured fit fixes (shoulder/body/air split, less space/width, loud-frame
// auto-level, harder Built-in) + safety (non-finite input, fresh-fit panel reset,
// status clipping, reset()). State/params unchanged from v13; v2-v13 load.
// v13: PSOLA/dry ring is 32768 (was 8192). At 8192 an oversized host block
// (>~5888 samples) overwrote dry samples before the final loop read them,
// and a long low-pitch grain could write into already-output slots, which
// then ghosted back one ring wrap later. Latency is unchanged.
static constexpr int order = 10, N = 1 << order, bands = 28, PSOLA_LAT = 2304, RING = 32768, RING_MASK = RING - 1;
static float bandHz(int b) { return 60.0f * std::pow(16000.0f / 60.0f, b / float(bands - 1)); }
struct Profile { float db[bands] {}; float level = -20, range = 0, space = 0, crest = 16; bool valid = false; };
// Corrupt/old state or voice.bin must never inject NaN/huge values into the EQ or
// compressor. Layout of Profile is unchanged, so v2-v8 states still load.
static float finiteClamp(float v, float lo, float hi, float fallback)
{ return std::isfinite(v) ? jlimit(lo, hi, v) : fallback; }

// REGION-DRAG-HELPERS-BEGIN (v20: pure geometry, no JUCE types, so the
// offline test can extract and compile these exact functions. Waveform
// geometry: x 20..620 px maps linearly onto 0..songDurSec, matching the
// 400 peaks drawn at x = 20 + i*1.50 in Editor::paint.)
static float regionClampF(float v, float lo, float hi)
{ return v < lo ? lo : (v > hi ? hi : v); }
static float regionXToSec(float x, float durSec)
{
    if (! (durSec > 0.0f)) return 0.0f;
    return regionClampF((x - 20.0f) / 600.0f, 0.0f, 1.0f) * durSec;
}
static float regionSecToX(float sec, float durSec)
{
    if (! (durSec > 0.0f)) return 20.0f;
    return 20.0f + regionClampF(sec / durSec, 0.0f, 1.0f) * 600.0f;
}
// Order + clamp a dragged pair into [0, durSec]. Non-finite reads as 0.
static void regionNormalize(float& startSec, float& endSec, float durSec)
{
    if (! (startSec == startSec)) startSec = 0.0f; // NaN guard without <cmath> games
    if (! (endSec == endSec)) endSec = 0.0f;
    if (endSec < startSec) { const float t = startSec; startSec = endSec; endSec = t; }
    startSec = regionClampF(startSec, 0.0f, durSec > 0.0f ? durSec : 0.0f);
    endSec = regionClampF(endSec, 0.0f, durSec > 0.0f ? durSec : 0.0f);
}
// Expand a region to at least minSec around its centre, shifting (never
// shrinking below minSec) to stay inside [0, durSec]. False = song itself
// is shorter than minSec, caller must refuse (plumbing would silently
// fall back to the full song, which is not what the drag asked for).
static bool regionExpandMin(float& startSec, float& endSec, float durSec, float minSec)
{
    regionNormalize(startSec, endSec, durSec);
    if (! (durSec >= minSec)) return false;
    if (endSec - startSec >= minSec) return true;
    const float centre = 0.5f * (startSec + endSec);
    startSec = centre - 0.5f * minSec;
    endSec = centre + 0.5f * minSec;
    if (startSec < 0.0f) { endSec -= startSec; startSec = 0.0f; }
    if (endSec > durSec) { startSec -= (endSec - durSec); endSec = durSec; }
    if (startSec < 0.0f) startSec = 0.0f; // durSec >= minSec, so length survives
    return endSec - startSec >= minSec - 0.001f;
}
// Gesture split: max travel under 4 px = plain click, else drag. Max (not
// final) travel, so dragging out and back is still a drag, not a clear.
static bool regionIsClick(float maxTravelPx) { return maxTravelPx < 4.0f; }
// "0:32" / "12:05" label; negative/NaN reads as 0:00. Returns chars written.
static int regionFormatSec(float sec, char* buf, int bufSize)
{
    if (buf == nullptr || bufSize < 8) return 0;
    int t = (sec == sec && sec > 0.0f) ? int(sec + 0.5f) : 0;
    return std::snprintf(buf, size_t(bufSize), "%d:%02d", t / 60, t % 60);
}
// REGION-DRAG-HELPERS-END
static void sanitizeProfile(Profile& p)
{
    for (auto& v : p.db) v = finiteClamp(v, -40.0f, 40.0f, 0.0f);
    p.level = finiteClamp(p.level, -60.0f, 0.0f, -20.0f);
    p.range = finiteClamp(p.range, 0.0f, 24.0f, 0.0f);
    p.space = finiteClamp(p.space, 0.0f, 1.25f, 0.0f); // v21: space unclamped past 1 so two wet refs can diverge
    p.crest = finiteClamp(p.crest, 3.0f, 30.0f, 16.0f);
    bool anyBand = false; for (auto v : p.db) anyBand = anyBand || std::abs(v) > 0.01f;
    p.valid = p.valid && anyBand; // v15: corrupt zero profile must not claim a fit
}

// v22 detrended formant centroid from a fitted profile: remove the
// best-fit line of profile dB vs log2(hz) over 300 Hz-3 kHz, then power
// centroid of the residual (floored -6 dB). Plain centroid mostly measures
// tone tilt (Claude: +-3 dB/oct tilt drove the old fit to both clamps; sim
// detrended moved <1%). Computed from the profile itself so a state saved
// by an older version recomputes like-for-like -- no relearn needed.
static float detrendedCentroid(const Profile& p)
{
    double sx = 0, sy = 0, sxx = 0, sxy = 0; int cn = 0;
    for (int b = 0; b < bands; ++b)
    {
        const float hz = bandHz(b);
        if (hz >= 300.0f && hz < 3000.0f)
        { const double x = std::log2(hz / 1000.0); sx += x; sy += p.db[b]; sxx += x * x; sxy += x * p.db[b]; ++cn; }
    }
    if (cn <= 2) return 0.0f;
    const double slope = (cn * sxy - sx * sy) / jmax(1.0e-9, cn * sxx - sx * sx);
    const double icept = (sy - slope * sx) / cn;
    double cw = 0, cs = 0;
    for (int b = 0; b < bands; ++b)
    {
        const float hz = bandHz(b);
        if (hz >= 300.0f && hz < 3000.0f)
        {
            const double resid = jmax(-6.0, double(p.db[b]) - (icept + slope * std::log2(hz / 1000.0)));
            const double rw = std::pow(10.0, resid / 10.0);
            cw += rw; cs += rw * hz;
        }
    }
    return cw > 0 ? float(cs / cw) : 0.0f;
}

// Percentile with linear interpolation (numpy default), for the tail-bump
// estimator below. Input is copied and sorted; analysis-thread only.
static float percentileOf(std::vector<float> v, float pct)
{
    if (v.empty()) return 0.0f;
    std::sort(v.begin(), v.end());
    const double pos = double(pct) / 100.0 * double(v.size() - 1);
    const size_t lo = (size_t) pos;
    const double frac = pos - double(lo);
    return lo + 1 < v.size() ? float(v[lo] * (1.0 - frac) + v[lo + 1] * frac) : v[lo];
}

// Sparse-throw tail-bump echo measurement (v20 design method C, sim-validated
// in v20-echo-fix-sim.py, which this mirrors). Median 5 ms envelope stack
// after strict phrase offsets; the first echo repeat is a plateau that steps
// down at the delay. Smallest lag with bump >= 60% of max (avoids reading
// the second repeat), refined to the bump peak within +60 ms (the
// smallest-strong point is the early edge of the bump rise, ~30 ms early
// with diluted prominence -- without refinement sparse 250/300 ms fail the
// conf gate). Guards, each from a sim failure: sdb floor capped -50 dB
// (silence floor made the final fall the biggest bump), step-down plateau
// guard (delay > phrase length reads the rise into the plateau; dry
// beat-leak spikes have no plateau), level guard -32 dB (quieter echo is
// below the fitted wet range -- abstain, never measure leak). Continuous
// material abstains: <6 offsets, or bump/conf under gate. Feedback from
// stack level ratio at 2x lag, clamped 0.10-0.55; 0 = no evidence, caller
// keeps the space-derived feedback. Returns true only on a gated accept.
static bool tailBumpEcho(const float* x, int len, double sr,
                         float& msOut, float& confOut, float& fbOut)
{
    msOut = 250.0f; confOut = 0.0f; fbOut = 0.0f;
    const int hop = int(sr * 0.005);
    if (hop < 1 || len < hop * 400) return false;
    const int n = len / hop;
    std::vector<float> env((size_t) n), db((size_t) n);
    {   // 2x one-pole HP 250 Hz + 2x one-pole LP 6500 Hz, then 5 ms RMS env
        const double aHp = 1.0 - std::exp(-2.0 * MathConstants<double>::pi * 250.0 / sr);
        const double aLp = 1.0 - std::exp(-2.0 * MathConstants<double>::pi * 6500.0 / sr);
        double hpLow1 = 0, hpLow2 = 0, lp1 = 0, lp2 = 0;
        for (int f = 0; f < n; ++f)
        {
            double sq = 0;
            for (int i = 0; i < hop; ++i)
            {
                double v = x[f * hop + i];
                hpLow1 += aHp * (v - hpLow1); v -= hpLow1;
                hpLow2 += aHp * (v - hpLow2); v -= hpLow2;
                lp1 += aLp * (v - lp1); lp2 += aLp * (lp1 - lp2);
                sq += lp2 * lp2;
            }
            env[(size_t) f] = float(std::sqrt(sq / hop + 1.0e-12));
            db[(size_t) f] = 20.0f * std::log10(env[(size_t) f] + 1.0e-9f);
        }
    }
    std::vector<float> sounding;
    for (float v : db) if (v > -50.0f) sounding.push_back(v);
    const float loud = sounding.empty() ? -20.0f : percentileOf(sounding, 85.0f);
    std::vector<float> tails; // flat, 180 frames (900 ms) per offset
    int nTails = 0;
    for (int i = 80; i < n - 200;)
    {
        // Phrase end: >=300 ms mostly-loud before, still loud at i, no
        // return to loud-6 for 350 ms, median of next 160 ms under loud-8.
        bool offset = db[(size_t) i] > loud - 6.0f;
        if (offset)
        {
            std::vector<float> before(db.begin() + (i - 60), db.begin() + i);
            offset = percentileOf(before, 25.0f) > loud - 7.0f;
        }
        if (offset)
            for (int j = i + 8; j < i + 78 && offset; ++j) offset = db[(size_t) j] < loud - 6.0f;
        if (offset)
        {
            std::vector<float> after(db.begin() + (i + 8), db.begin() + (i + 40));
            offset = percentileOf(after, 50.0f) < loud - 8.0f;
        }
        if (! offset) { i += 2; continue; }
        std::vector<float> phrase(env.begin() + (i - 40), env.begin() + i);
        const float norm = percentileOf(phrase, 50.0f) + 1.0e-9f;
        for (int j = 0; j < 180; ++j) tails.push_back(env[(size_t) (i + j)] / norm);
        ++nTails;
        i += 180;
    }
    if (nTails < 6) return false; // region gate: continuous flow abstains
    float sdb[180];
    std::vector<float> col((size_t) nTails);
    for (int k = 0; k < 180; ++k)
    {
        for (int t = 0; t < nTails; ++t) col[(size_t) t] = tails[(size_t) t * 180 + (size_t) k];
        sdb[k] = jmax(-50.0f, 20.0f * std::log10(percentileOf(col, 50.0f) + 1.0e-6f));
    }
    auto medianRange = [&sdb](int lo, int hi)
    {
        return percentileOf(std::vector<float>(sdb + lo, sdb + hi), 50.0f);
    };
    struct Cand { float prom; int k; };
    std::vector<Cand> cand;
    for (int k = 18; k < 120; ++k) // bump hunt 90-600 ms
    {
        if (sdb[k] < -32.0f) continue;                                // level guard
        if (medianRange(jmax(0, k - 14), k - 4) < sdb[k] - 3.5f) continue; // plateau before
        if (medianRange(k + 5, k + 15) > sdb[k] - 2.5f) continue;    // step down after
        float minBefore = sdb[jmax(0, k - 14)], minAfter = sdb[k + 5];
        for (int j = jmax(0, k - 14); j < k - 4; ++j) minBefore = jmin(minBefore, sdb[j]);
        for (int j = k + 5; j < k + 15; ++j) minAfter = jmin(minAfter, sdb[j]);
        cand.push_back({ sdb[k] - 0.5f * (minBefore + minAfter), k });
    }
    if (cand.empty()) return false;
    float promMax = cand[0].prom;
    for (const auto& c : cand) promMax = jmax(promMax, c.prom);
    int k0 = cand.back().k;
    for (const auto& c : cand)
        if (c.prom >= jmax(2.5f, 0.6f * promMax)) { k0 = c.k; break; } // smallest strong
    float prom = -1.0e9f; int k = k0;
    for (const auto& c : cand)
        if (c.k >= k0 && c.k <= k0 + 12 && c.prom > prom) { prom = c.prom; k = c.k; }
    const float conf = jlimit(0.0f, 1.0f, (prom - 1.5f) / 6.0f)
                     * jlimit(0.0f, 1.0f, float(nTails) / 12.0f);
    if (prom < 3.5f || conf < 0.45f || k * 5 > 450) return false; // plugin delay range
    msOut = float(k * 5);
    confOut = conf;
    const int k2 = 2 * k;
    if (k2 < 170)
    {
        float minBefore = sdb[k2 - 14], minAfter = sdb[k2 + 5];
        for (int j = k2 - 14; j < k2 - 4; ++j) minBefore = jmin(minBefore, sdb[j]);
        for (int j = k2 + 5; j < jmin(180, k2 + 15); ++j) minAfter = jmin(minAfter, sdb[j]);
        const float bump2 = sdb[k2] - 0.5f * (minBefore + minAfter);
        if (bump2 > 1.0f && prom > 0.0f)
            fbOut = jlimit(0.10f, 0.55f, std::pow(10.0f, (sdb[k2] - sdb[k]) / 20.0f));
    }
    return true;
}

// Full-mix tempo for the labelled dotted-8th delay guess (v20 design,
// sim-mirrored): onset-flux (300 Hz-6 kHz spectral flux, 2048/256) autocorr
// 300-750 ms. Interior local peak only -- an argmax at the 300 ms edge is
// phrase periodicity, not tempo (dry/no-beat synth peak 0.45-0.51 there).
// Subdivision guard: 16th-hat flux peaks at 3/4 beat (synth 150 BPM read
// 302 ms, value at 403 ms 96% of peak), so prefer the 4/3 lag when nearly
// as strong; real references unaffected. Halve >550 ms (UG tempo range).
// This is a guess generator, never a measurement: caller caps conf at 0.35
// and the UI labels it "tempo guess".
static bool estimateTempo(const AudioBuffer<float>& in, double sr,
                          float& beatMsOut, float& peakOut)
{
    beatMsOut = 0.0f; peakOut = 0.0f;
    const int size = 2048, hop = 256, len = in.getNumSamples();
    const int right = in.getNumChannels() > 1 ? 1 : 0;
    if (len < size + hop * 200) return false;
    dsp::FFT fft(11);
    std::vector<float> d((size_t) 2 * size), hann((size_t) size), prevMag((size_t) size / 2 + 1, 0.0f), flux;
    for (int i = 0; i < size; ++i) hann[(size_t) i] = 0.5f - 0.5f * std::cos(MathConstants<float>::twoPi * i / size);
    const int kLo = jmax(1, int(std::ceil(300.0 * size / sr)));
    const int kHi = jmin(size / 2, int(std::floor(6000.0 * size / sr)));
    bool havePrev = false;
    for (int s = 0; s + size <= len; s += hop)
    {
        std::fill(d.begin(), d.end(), 0.0f);
        for (int i = 0; i < size; ++i)
            d[(size_t) i] = 0.5f * (in.getSample(0, s + i) + in.getSample(right, s + i)) * hann[(size_t) i];
        fft.performFrequencyOnlyForwardTransform(d.data()); // d[k] = magnitude
        if (havePrev)
        {
            double f = 0;
            for (int k = kLo; k <= kHi; ++k) f += jmax(0.0f, d[(size_t) k] - prevMag[(size_t) k]);
            flux.push_back(float(f));
        }
        for (int k = kLo; k <= kHi; ++k) prevMag[(size_t) k] = d[(size_t) k];
        havePrev = true;
    }
    if (flux.size() < 200) return false;
    const float med = percentileOf(flux, 50.0f);
    double mean = 0;
    for (auto& v : flux) { v = std::log1p(v / (med + 1.0e-9f)); mean += v; }
    mean /= double(flux.size());
    const double hopSec = double(hop) / sr;
    const int lagLo = int(0.300 / hopSec), lagHi = int(0.750 / hopSec);
    if (int(flux.size()) <= lagHi + 50) return false; // too short for the lag range (high sr, short file)
    std::vector<float> vals;
    for (int lag = lagLo; lag <= lagHi; ++lag)
    {
        double ac = 0, ea = 1.0e-12, eb = 1.0e-12;
        for (size_t i = 0; i + (size_t) lag < flux.size(); ++i)
        {
            const double a = flux[i] - mean, b = flux[i + (size_t) lag] - mean;
            ac += a * b; ea += a * a; eb += b * b;
        }
        vals.push_back(float(ac / std::sqrt(ea * eb)));
    }
    int best = 0;
    for (size_t i = 1; i < vals.size(); ++i) if (vals[i] > vals[(size_t) best]) best = int(i);
    peakOut = vals[(size_t) best];
    if (best == 0 || best == int(vals.size()) - 1
        || vals[(size_t) best] <= vals[(size_t) best - 1]
        || vals[(size_t) best] <= vals[(size_t) best + 1])
        return false; // edge/monotonic peak: no tempo evidence
    double beatMs = double(lagLo + best) * hopSec * 1000.0;
    if (beatMs <= 412.0)
    {
        const double target = beatMs * 4.0 / 3.0;
        int j = 0;
        for (size_t i = 1; i < vals.size(); ++i)
            if (std::abs(double(lagLo + int(i)) * hopSec * 1000.0 - target)
                < std::abs(double(lagLo + j) * hopSec * 1000.0 - target)) j = int(i);
        if (vals[(size_t) j] >= 0.90f * peakOut)
        {
            beatMs = double(lagLo + j) * hopSec * 1000.0;
            peakOut = vals[(size_t) j];
        }
    }
    if (beatMs > 550.0) beatMs /= 2.0;
    beatMsOut = float(beatMs);
    return true;
}

static Profile analyse(const float* x, int len, double sr, float* delayOut = nullptr, float* delayConfOut = nullptr,
                       float* satOut = nullptr, float* centOut = nullptr, float* sibOut = nullptr,
                       float* delayFbOut = nullptr, int* delaySrcOut = nullptr)
{
    Profile p;
    if (satOut != nullptr) *satOut = 0.0f; // v19 hardening: neutral on the early return below too
    if (centOut != nullptr) *centOut = 0.0f;
    if (sibOut != nullptr) *sibOut = 0.0f;
    if (delayOut != nullptr) *delayOut = 0.25f; // echo: fallback, no evidence
    if (delayConfOut != nullptr) *delayConfOut = 0.0f;
    if (delayFbOut != nullptr) *delayFbOut = 0.0f; // 0 = space-derived feedback
    if (delaySrcOut != nullptr) *delaySrcOut = 0;  // 0 none, 1 envelope, 2 tail-bump, 3 tempo guess
    dsp::FFT fft(order);
    dsp::WindowingFunction<float> win(N, dsp::WindowingFunction<float>::hann);
    std::vector<float> d(2 * N), levels, seq, bandDb, frameDb, crests, frameW; // bandDb/frameW: per sounding frame, for a vocal-weighted median profile
    for (int s = 0; s + N <= len; s += N / 2)
    {
        double sq = 0; float peak = 0;
        for (int i = 0; i < N; ++i) { sq += x[s + i] * x[s + i]; peak = jmax(peak, std::abs(x[s + i])); }
        float db = Decibels::gainToDecibels((float) std::sqrt(sq / N));
        seq.push_back(db);
        if (db < -50) continue;
        levels.push_back(db);
        frameDb.push_back(db);
        crests.push_back(Decibels::gainToDecibels(peak) - db);
        std::fill(d.begin(), d.end(), 0.0f);
        std::copy(x + s, x + s + N, d.begin());
        win.multiplyWithWindowingTable(d.data(), N);
        fft.performFrequencyOnlyForwardTransform(d.data());
        double totPow = 0, vocPow = 0, mudPow = 0, subPow = 0;
        for (int b = 0; b < bands; ++b) // per-frame band level
        {
            int lo = jlimit(1, N / 2, int(bandHz(b) * 0.89f * N / sr)), hi = jlimit(lo, N / 2, int(bandHz(b) * 1.12f * N / sr));
            float sum = 0;
            for (int k = lo; k <= hi; ++k) sum += d[k] * d[k];
            const float bandPower = sum / float(hi - lo + 1);
            bandDb.push_back(10.0f * std::log10(bandPower + 1.0e-12f));
            const float hz = bandHz(b);
            totPow += bandPower;
            if (hz >= 300.0f && hz < 7000.0f) vocPow += bandPower;
            else if (hz >= 120.0f && hz < 300.0f) mudPow += bandPower;
            else if (hz < 120.0f) subPow += bandPower;
        }
        // Vocal-dominance weight (analysis s.4/s.9.1): the coherence isolate of a
        // full song is centred-beat leakage in the loud frames too (measured mud
        // 48.9% of profile power), so loudness gating alone still fits the beat.
        // Frames whose power sits in the vocal band and out of sub/mud shape the
        // profile; 808/kick frames are downweighted, not deleted, so a genuinely
        // dark vocal still registers. A dry learn take is vocal-dominant in
        // nearly every frame, so its weights stay near-uniform (like-for-like).
        const double invTot = totPow > 0 ? 1.0 / totPow : 0.0;
        frameW.push_back(jlimit(0.05f, 1.0f, float(vocPow * invTot
                            - 0.65 * mudPow * invTot - 0.5 * subPow * invTot))); // v17: mud-heavy frames shape the fit less
    }
    if (levels.size() < 20) return p;
    // v10 profile gate: only frames within 30 dB of the loud (p90) sounding level
    // shape the EQ profile. Quiet beat-only intros, reverb tails and gaps between
    // phrases are mostly leaked beat, and in v9 they dragged an arbitrary
    // reference profile muddy/dark. Level/range below still use every sounding
    // frame, so compressor behaviour is unchanged. A quiet dry learn take gates
    // at -50 dB, i.e. exactly as v9. Both ref and voice use analyse().
    std::vector<float> sortedDb = frameDb;
    std::sort(sortedDb.begin(), sortedDb.end());
    const float gateDb = jlimit(-50.0f, -20.0f, sortedDb[sortedDb.size() * 90 / 100] - 30.0f);
    std::vector<size_t> sel;
    for (size_t f = 0; f < frameDb.size(); ++f) if (frameDb[f] >= gateDb) sel.push_back(f);
    if (sel.size() < 20) { sel.clear(); for (size_t f = 0; f < frameDb.size(); ++f) sel.push_back(f); }
    // v11 beat-spectrum subtraction: frames the vocal-dominance weight already
    // distrusts (sub/mud-heavy, vocal-band-light) are a direct measurement of
    // the leaked beat spectrum inside the isolate. Their per-band median power
    // is subtracted from the vocal-frame median below, so the fit stops
    // learning centred 808/kick/snare as if it were vocal tone. A dry learn
    // take has few such frames, so the subtraction self-scales to ~nothing
    // there and the match stays like-for-like.
    std::vector<size_t> beatSel;
    for (size_t f = 0; f < frameDb.size(); ++f)
        if (frameW[f] < 0.22f && frameDb[f] >= gateDb - 6.0f) beatSel.push_back(f);
    const float beatScale = beatSel.size() >= 20
        ? jlimit(0.0f, 1.0f, float(beatSel.size()) / float(sel.size() + beatSel.size()) / 0.35f)
        : 0.0f;
    float bandConf[bands] {};
    float mean = 0;
    for (int b = 0; b < bands; ++b)
    {
        // Vocal-weighted median ONLY. The v9/v10-early 50/50 blend with the
        // mean-power profile let a few loud 808/drum frames dominate the mean
        // half and drag the fit muddy/hot (analysis s.4: isolate mud 48.9%);
        // the weighted median is the typical vocal-dominant frame.
        std::vector<std::pair<float, float>> col; // (band dB, frame weight)
        col.reserve(sel.size());
        double wSum = 0;
        // v19 loud-phrase profile: the preset character lives on loud phrases,
        // but the p90-30 gate let gap tails/quiet frames shape the target tone
        // (audit miss 2). Weight frames by loudness on top of vocal dominance:
        // frames at p90 count ~5x frames 20 dB under it. Like-for-like: ref
        // and learned voice use the same weighting.
        const float p90Db = sortedDb[sortedDb.size() * 90 / 100];
        for (size_t f : sel)
        {
            const float loudW = 0.2f + 0.8f * jlimit(0.0f, 1.0f, (frameDb[f] - (p90Db - 20.0f)) / 14.0f);
            const float w = frameW[f] * loudW;
            col.push_back({ bandDb[f * (size_t) bands + (size_t) b], w }); wSum += w;
        }
        std::sort(col.begin(), col.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
        double acc = 0;
        float med = col.empty() ? 0.0f : col.back().first, q25 = med, q75 = med;
        bool got25 = false, gotMed = false;
        for (const auto& e : col)
        {
            acc += e.second;
            if (! got25 && acc >= 0.25 * wSum) { q25 = e.first; got25 = true; }
            if (! gotMed && acc >= 0.5 * wSum) { med = e.first; gotMed = true; }
            if (acc >= 0.75 * wSum) { q75 = e.first; break; }
        }
        // v11 per-band confidence: a band whose level swings wildly across
        // vocal frames (hats, 808 harmonics, consonant bursts) is not a
        // trustworthy EQ target. Its profile deviation is shrunk toward
        // neutral after mean-normalisation, so the match asks less of it.
        // Stable body/presence bands keep full weight. No Profile layout
        // change: confidence is folded into the stored shape itself.
        bandConf[b] = jlimit(0.15f, 1.0f, 1.0f - (q75 - q25) / 24.0f);
        if (beatScale > 0.0f)
        {
            std::vector<float> bcol;
            bcol.reserve(beatSel.size());
            for (size_t f : beatSel) bcol.push_back(bandDb[f * (size_t) bands + (size_t) b]);
            std::sort(bcol.begin(), bcol.end());
            const float beatMed = bcol[bcol.size() / 2];
            const float hz = bandHz(b);
            // Subtract most where centred beat leaks most (sub/mud), least in
            // the air where the vocal estimate is already thin. Floor at 8%
            // of vocal power: subtraction can decontaminate, never invent a
            // hole the EQ then tries to fill with a huge boost.
            const float alpha = beatScale * (hz < 300.0f ? 0.80f : hz < 1000.0f ? 0.50f
                                             : hz < 3000.0f ? 0.30f : hz < 7000.0f ? 0.20f : 0.12f); // v17: subtract more leaked beat where it leaks (mud/body)
            const double pv = std::pow(10.0, med / 10.0), pb = std::pow(10.0, beatMed / 10.0);
            med = float(10.0 * std::log10(jmax(0.08 * pv, pv - alpha * pb) + 1.0e-12));
        }
        p.db[b] = med;
        mean += p.db[b] / bands;
    }
    for (int b = 0; b < bands; ++b) p.db[b] = (p.db[b] - mean) * (0.70f + 0.30f * bandConf[b]); // v17: match the reference shape a little closer (confidence still shrinks unstable bands)
    // Trimmed-mean crest over gated frames: drum transients in the loudest frames
    // and near-silent frames both distort the plain mean v9 used as the (weak)
    // distortion proxy; trimming 10% each end keeps it close to v9 on clean
    // material while ignoring the outliers.
    {
        std::vector<float> ws;
        ws.reserve(sel.size());
        for (size_t f : sel) ws.push_back(frameW[f]);
        std::sort(ws.begin(), ws.end());
        const float wMed = ws.empty() ? 0.0f : ws[ws.size() / 2];
        std::vector<float> cr;
        cr.reserve(sel.size());
        for (size_t f : sel) if (frameW[f] >= wMed) cr.push_back(crests[f]); // vocal frames, not drum transients
        if (cr.size() < 10) { cr.clear(); for (size_t f : sel) cr.push_back(crests[f]); }
        std::sort(cr.begin(), cr.end());
        const size_t lo = cr.size() / 10, hi = cr.size() - lo;
        double sum = 0;
        for (size_t i = lo; i < hi; ++i) sum += cr[i];
        p.crest = finiteClamp(hi > lo ? float(sum / double(hi - lo)) : 16.0f, 3.0f, 30.0f, 16.0f);
    }
    // "Space" from phrase-offset decay: after a loud frame, how many ~23ms frames until the
    // level has fallen 12 dB. Slow fall = wet/long tail. Median over offsets, robust to drums.
    {
        std::vector<float> decays, tail12, tail24;
        for (size_t i = 2; i + 36 < seq.size(); ++i) // v21: 36-frame window (~830 ms); 24 pinned both refs at the cap
        {
            if (seq[i] < -32 || seq[i] < seq[i - 1] || seq[i] < seq[i + 1]) continue; // local peak, loud
            if (seq[i + 6] > seq[i] - 4) continue;                                    // must actually end
            int t = 36;
            for (int j = 1; j <= 36; ++j) if (seq[i + (size_t) j] < seq[i] - 12) { t = j; break; }
            decays.push_back(float(t));
            tail12.push_back(seq[i + 12] - seq[i]); // v22: tail level ~280 ms after offset
            tail24.push_back(seq[i + 24] - seq[i]); // v22: tail level ~560 ms after offset
            i += 12;
        }
        if (decays.size() >= 3)
        {
            // v22: time-to--12dB saturated at the 36-frame cap for BOTH
            // references (space 1.23/1.23 in v21, zero divergence). Median
            // tail LEVEL at fixed lags does not saturate: sim on the real
            // isolates Nettspend -5.7/-6.0 dB, Function -4.2/-4.0 dB at
            // +12/+24 frames -> space ~0.94 vs ~1.14 on the same consumer
            // scale. Phrase density can contaminate (next phrase reads as
            // tail); median over hundreds of offsets is the guard, and it
            // stays a labelled estimate.
            std::sort(tail12.begin(), tail12.end());
            std::sort(tail24.begin(), tail24.end());
            const float t12 = tail12[tail12.size() / 2], t24 = tail24[tail24.size() / 2];
            p.space = jlimit(0.0f, 1.25f, 0.35f * jlimit(0.0f, 1.25f, (t12 + 16.0f) / 10.0f)
                                         + 0.65f * jlimit(0.0f, 1.25f, (t24 + 14.0f) / 9.0f));
        }
        else
        {
            float fall = 0; int falls = 0;
            for (size_t i = 1; i < seq.size(); ++i)
                if (seq[i - 1] > -40 && seq[i] < seq[i - 1] - 1) { fall += jmin(20.0f, seq[i - 1] - seq[i]); ++falls; }
            p.space = falls > 0 ? jlimit(0.0f, 1.25f, (8.0f - fall / falls) / 6.0f) : 0.0f; // v21: same unclamp on the fallback
        }
        // Echo time, method A: strongest envelope autocorrelation lag in
        // 120-450 ms, if it stands out. Gate fix (v20 design): accept only
        // an INTERIOR local peak -- on continuous material the autocorr
        // decays monotonically (phrase decay, not echo) with the argmax at
        // the 120 ms range edge and huge prominence, and the old code set
        // delayConf = prominence/0.20 regardless of acceptance, so a
        // rejected delay still raised the fitted Delay amount and the Lead
        // wet cap on false evidence (synth conf 1.0, Slow Talk stems
        // 0.63-0.75). Rejected now means conf exactly 0.
        if (delayOut != nullptr && seq.size() > 80)
        {
            double mean = 0;
            for (float v : seq) mean += v;
            mean /= double(seq.size());
            const double frameSec = double(N / 2) / sr;
            float bestV = -1.0e9f; int bestLag = 0, bestIdx = -1;
            std::vector<float> lagVals;
            for (int lag = int(0.12 / frameSec); lag <= int(0.45 / frameSec); ++lag)
            {
                // v10: normalise by BOTH energies (v9 divided by the first only,
                // which biases toward short lags) and record every lag so the
                // winner must stand out from the typical lag, not just clear a
                // fixed bar that a steady beat clears on its own.
                double ac = 0, ea = 1.0e-9, eb = 1.0e-9;
                for (size_t i = 0; i + (size_t) lag < seq.size(); ++i)
                {
                    double a = jmax(-50.0, double(seq[i])) - mean, b = jmax(-50.0, double(seq[i + (size_t) lag])) - mean;
                    ac += a * b; ea += a * a; eb += b * b;
                }
                float v = float(ac / std::sqrt(ea * eb));
                if (v > bestV) { bestV = v; bestLag = lag; bestIdx = int(lagVals.size()); }
                lagVals.push_back(v);
            }
            std::vector<float> sortedVals = lagVals;
            std::sort(sortedVals.begin(), sortedVals.end());
            const float medLag = sortedVals.empty() ? 0.0f : sortedVals[sortedVals.size() / 2];
            const float prominence = bestV - medLag;
            const bool localPeak = bestIdx > 0 && bestIdx < int(lagVals.size()) - 1
                                && lagVals[(size_t) bestIdx] > lagVals[(size_t) bestIdx - 1]
                                && lagVals[(size_t) bestIdx] > lagVals[(size_t) bestIdx + 1];
            const bool accepted = bestV > 0.18f && prominence > 0.06f && localPeak;
            *delayOut = accepted ? jlimit(0.12f, 0.45f, float(bestLag * frameSec)) : 0.25f;
            if (delayConfOut != nullptr)
                *delayConfOut = accepted ? jlimit(0.0f, 1.0f, prominence / 0.20f) : 0.0f;
            if (accepted && delaySrcOut != nullptr) *delaySrcOut = 1;
        }
        // Echo time, method C: sparse-throw tail-bump (see tailBumpEcho).
        // A gated accept overrides A -- it is the proven sparse measurement;
        // continuous material never reaches the gate, so nothing here can
        // fake a measurement on a continuous reference.
        if (delayOut != nullptr)
        {
            float bumpMs = 250.0f, bumpConf = 0.0f, bumpFb = 0.0f;
            if (tailBumpEcho(x, len, sr, bumpMs, bumpConf, bumpFb))
            {
                *delayOut = jlimit(0.09f, 0.45f, bumpMs / 1000.0f); // Claude: 0.12 min lengthened a measured 90-115 ms echo; tail-bump hunt starts at 90 ms (k=18), so 0.09 preserves every gated accept. Method A search/clamp and the tempo-guess clamp stay 0.12 (unvalidated below / guess, not measurement)
                if (delayConfOut != nullptr) *delayConfOut = bumpConf;
                if (delayFbOut != nullptr) *delayFbOut = bumpFb;
                if (delaySrcOut != nullptr) *delaySrcOut = 2;
            }
        }
    }
    // v19 copy estimates (labelled estimates, not recovered settings):
    // saturation = median 1-8 kHz spectral flatness on loud vocal frames
    // (saturated vocals fill harmonic valleys); formant centroid = power
    // centroid 300 Hz-3 kHz of the fitted profile; sibilance share = 5-10 kHz
    // power share of the profile. All from the isolate/profile, so beat
    // contamination is possible -- consumers clamp hard and default neutral.
    if (satOut != nullptr || centOut != nullptr || sibOut != nullptr)
    {
        if (centOut != nullptr || sibOut != nullptr)
        {
            double sibPow = 0, totPow = 0;
            for (int b = 0; b < bands; ++b)
            {
                const float hz = bandHz(b);
                const double pw = std::pow(10.0, p.db[b] / 10.0);
                totPow += pw;
                if (hz >= 5000.0f && hz < 10000.0f) sibPow += pw;
            }
            if (centOut != nullptr) *centOut = detrendedCentroid(p); // v22 tilt-removed envelope centroid
            if (sibOut != nullptr) *sibOut = totPow > 0 ? float(sibPow / totPow) : 0.0f;
        }
        if (satOut != nullptr)
        {
            const float p90Db = sortedDb[sortedDb.size() * 90 / 100];
            std::vector<float> flats;
            for (size_t f : sel)
            {
                if (frameDb[f] < p90Db - 12.0f || frameW[f] < 0.3f) continue; // loud vocal frames only
                double logSum = 0, powSum = 0; int cnt = 0;
                for (int b = 0; b < bands; ++b)
                {
                    const float hz = bandHz(b);
                    if (hz < 1000.0f || hz >= 8000.0f) continue;
                    const double pw = std::pow(10.0, bandDb[f * (size_t) bands + (size_t) b] / 10.0);
                    logSum += std::log(pw + 1.0e-12); powSum += pw; ++cnt;
                }
                if (cnt > 3 && powSum > 0)
                    flats.push_back(float(std::exp(logSum / cnt) / (powSum / cnt)));
            }
            if (flats.size() >= 8)
            {
                std::sort(flats.begin(), flats.end());
                *satOut = jlimit(0.0f, 1.0f, flats[flats.size() / 2]);
            }
            else *satOut = 0.0f; // no evidence: neutral, drive falls back to crest term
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
    std::vector<float> out((size_t) len, 0.0f), w(size); // v10: no per-sample wsum vector (see WOLA norm below)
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
            // v10 centre dominance: mid power / (mid+side) power, derivable from
            // the same smoothed spectra. A centred lead over a wide beat has
            // dom~1 at vocal bins and dom~0.5 at wide-beat bins, so a dom factor
            // rejects wide beat the coherence term alone lets through. The
            // exponent softens with mix width exactly like isoExp, so a wide/
            // doubled reference vocal is not eaten by it.
            const double tot = s[1] + s[2];
            const float dom = tot > 1.0e-20 ? jlimit(0.0f, 1.0f, float((tot + 2.0 * s[0]) / (2.0 * tot))) : 0.5f;
            const float hz = float(k * sr / size);
            if (analysis)
            {
                const float taper = smooth(120.0f, 240.0f, hz) * (1.0f - smooth(6000.0f, 10000.0f, hz));
                const float soft = jlimit(0.0f, 1.0f, (coh - 0.25f) / 0.75f);
                centre.mask[(size_t) k] = soft * soft * std::sqrt(dom) * taper;
            }
            else
            {
                // Air taper widened 7-11k -> 9-14k: v9 attenuated the reference
                // profile's own air bands, so the match compared a dulled
                // reference against the un-isolated learned voice. Coherence +
                // dominance still reject wide hats; centred hats leak either way.
                const float taper = smooth(70.0f, 140.0f, hz) * (1.0f - smooth(9000.0f, 14000.0f, hz));
                const float c2 = coh * coh;
                const float m = isoExp == 6 ? c2 * c2 * c2 : isoExp == 4 ? c2 * c2 : coh * c2;
                const float domF = isoExp == 6 ? std::sqrt(dom) : isoExp == 4 ? std::pow(dom, 0.3f) : std::pow(dom, 0.15f);
                centre.mask[(size_t) k] = m * domF * taper;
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
        // WOLA norm: Hann analysis+synthesis at hop=size/4 sums to exactly 1.5
        // in the interior; only the first/last frame need the explicit sum over
        // the emitted frame starts (-hop .. last). Saves a full-length
        // float vector on long/high-rate references.
        float norm = 1.5f;
        if (i < size || i >= len - size)
        {
            norm = 0.0f;
            for (int k = jmax(-1, int(std::ceil(double(i - size + 1) / hop))); k * hop <= i; ++k)
            {
                const int j = i - k * hop;
                if (j >= 0 && j < size) norm += w[(size_t) j] * w[(size_t) j];
            }
        }
        out[(size_t) i] = finiteClamp(out[(size_t) i] / jmax(0.1f, norm), -4.0f, 4.0f, 0.0f);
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


// ================= v23 Spleeter beat-remover (pool thread only) =================
// Port of the proven offline recipe (spleeter/separate.py): 44.1 kHz
// stereo, STFT 4096/1024 periodic Hann, magnitude segments T=512 hop 256
// (overlap-averaged estimates, exactly as proven; single-split inference
// verified identical to batched offline), Wiener mask^1.5, >11 kHz
// decaying top-band extension (keeps preset air, not full hats), gentle
// gap gate from 300 Hz-5 kHz vocal energy. Any failure at any step
// returns ok=false with a plain note and the caller falls back to the
// basic coherence isolation -- a fit must never fail because the model did.
struct SpleeterResult
{
    bool ok = false;
    bool cancelled = false;
    String note;
    AudioBuffer<float> stereo;      // at the reference sample rate, exact length
    std::vector<float> mono;        // mid of stereo, for analyse()
};

// Small self-contained SHA-256 (model hash pin; no extra JUCE module).
static String sha256OfFile(const File& f)
{
    static const uint32 K[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
    uint32 h[8] = { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 };
    auto rotr = [](uint32 x, int n) { return (x >> n) | (x << (32 - n)); };
    std::unique_ptr<FileInputStream> in(f.createInputStream());
    if (in == nullptr) return {};
    uint64 total = 0;
    uint8 block[64]; int blockLen = 0;
    auto process = [&](const uint8* b)
    {
        uint32 w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32(b[4*i]) << 24) | (uint32(b[4*i+1]) << 16) | (uint32(b[4*i+2]) << 8) | uint32(b[4*i+3]);
        for (int i = 16; i < 64; ++i)
        {
            const uint32 s0 = rotr(w[i-15],7) ^ rotr(w[i-15],18) ^ (w[i-15] >> 3);
            const uint32 s1 = rotr(w[i-2],17) ^ rotr(w[i-2],19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        uint32 a=h[0],bb=h[1],c=h[2],d=h[3],e=h[4],ff=h[5],g=h[6],hh=h[7];
        for (int i = 0; i < 64; ++i)
        {
            const uint32 S1 = rotr(e,6) ^ rotr(e,11) ^ rotr(e,25);
            const uint32 ch = (e & ff) ^ (~e & g);
            const uint32 t1 = hh + S1 + ch + K[i] + w[i];
            const uint32 S0 = rotr(a,2) ^ rotr(a,13) ^ rotr(a,22);
            const uint32 mj = (a & bb) ^ (a & c) ^ (bb & c);
            const uint32 t2 = S0 + mj;
            hh=g; g=ff; ff=e; e=d+t1; d=c; c=bb; bb=a; a=t1+t2;
        }
        h[0]+=a; h[1]+=bb; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=ff; h[6]+=g; h[7]+=hh;
    };
    uint8 buf[65536];
    while (! in->isExhausted())
    {
        const int got = in->read(buf, int(sizeof(buf)));
        if (got <= 0) break;
        total += uint64(got);
        int pos = 0;
        while (pos < got)
        {
            const int take = jmin(64 - blockLen, got - pos);
            std::memcpy(block + blockLen, buf + pos, size_t(take));
            blockLen += take; pos += take;
            if (blockLen == 64) { process(block); blockLen = 0; }
        }
    }
    const uint64 bits = total * 8;
    block[blockLen++] = 0x80;
    if (blockLen > 56) { while (blockLen < 64) block[blockLen++] = 0; process(block); blockLen = 0; }
    while (blockLen < 56) block[blockLen++] = 0;
    for (int i = 7; i >= 0; --i) block[blockLen++] = uint8(bits >> (8 * i));
    process(block);
    String out;
    for (int i = 0; i < 8; ++i) out += String::toHexString(int(h[i])).paddedLeft('0', 8);
    return out;
}

// Cubic (Catmull-Rom) resample of one channel; gentle one-pole pre-LP
// when downsampling hard so 96 kHz references do not alias into the nets.
static std::vector<float> resampleChannel(const float* in, int len, double srIn, double srOut, int outLen)
{
    std::vector<float> src(in, in + len);
    if (srIn > srOut * 1.2)
    {
        const double k = 1.0 - std::exp(-2.0 * MathConstants<double>::pi * (srOut * 0.45) / srIn);
        double lp = 0;
        for (auto& v : src) { lp += k * (v - lp); v = float(lp); }
    }
    std::vector<float> out((size_t) jmax(0, outLen), 0.0f);
    const double step = srIn / srOut;
    for (int i = 0; i < outLen; ++i)
    {
        const double pos = i * step;
        const int j = int(pos);
        const float t = float(pos - j);
        auto at = [&](int idx) { return src[(size_t) jlimit(0, len - 1, idx)]; };
        const float p0 = at(j - 1), p1 = at(j), p2 = at(j + 1), p3 = at(j + 2);
        out[(size_t) i] = finiteClamp(0.5f * ((2.0f * p1) + (-p0 + p2) * t
            + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t * t
            + (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t * t * t), -4.0f, 4.0f, 0.0f);
    }
    return out;
}

#if VF_SPLEETER
static File spleeterPluginDir()
{
    wchar_t path[32768] {};
    HMODULE hm = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                               | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&spleeterPluginDir), &hm)
        && GetModuleFileNameW(hm, path, DWORD(sizeof(path) / sizeof(path[0]))) > 0)
        return File(String(path)).getParentDirectory();
    return File::getSpecialLocation(File::currentExecutableFile).getParentDirectory();
}
#endif

static SpleeterResult spleeterSeparate(const AudioBuffer<float>& in, double sr,
                                       std::atomic<int>* progress,
                                       std::atomic<bool>* cancel)
{
    SpleeterResult res;
#if ! VF_SPLEETER
    (void) in; (void) sr; (void) progress; (void) cancel;
    res.note = "Spleeter not in this build (no ONNX Runtime header at build time)";
    return res;
#else
    const int len = in.getNumSamples();
    if (len < 8192 || ! (sr >= 8000.0 && sr <= 192000.0))
    { res.note = "reference too short for Spleeter"; return res; }
    // Model folder search: AppData first (survives binary swaps during
    // version iteration), then beside the plugin binary, then the VST3
    // bundle Resources layout. First folder holding both models wins.
    const File pluginDir = spleeterPluginDir();
    const File candidates[] = {
        File::getSpecialLocation(File::userApplicationDataDirectory)
            .getChildFile("VoiceFit").getChildFile("models"),
        pluginDir.getChildFile("VoiceFit-models"),
        pluginDir.getChildFile("voicefit-models"),
        pluginDir.getParentDirectory().getParentDirectory()
            .getChildFile("Resources").getChildFile("voicefit-models"),
        pluginDir.getParentDirectory()
            .getChildFile("Resources").getChildFile("voicefit-models"),
        pluginDir
    };
    File modelDir;
    for (const auto& d : candidates)
        if (d.getChildFile("vocals.onnx").existsAsFile()
            && d.getChildFile("accompaniment.onnx").existsAsFile())
        { modelDir = d; break; }
    if (modelDir == File())
    { res.note = "Spleeter models not found (expected in AppData/VoiceFit/models)"; return res; }
    const File vocalsFile = modelDir.getChildFile("vocals.onnx");
    const File accompFile = modelDir.getChildFile("accompaniment.onnx");
    if (sha256OfFile(vocalsFile) != "bdc16ab6bf6117ddd4842c19e80e40e2be188fc555295064d424616b0224ac97"
        || sha256OfFile(accompFile) != "671ace17acd3720674a2bc14de32ac6292453dec20d9eb0ba4255d4ad8e3d8c0")
    { res.note = "Spleeter model hash mismatch - not used"; return res; }
    File dllFile = modelDir.getChildFile("onnxruntime.dll");
    if (! dllFile.existsAsFile()) dllFile = pluginDir.getChildFile("onnxruntime.dll");
    if (! dllFile.existsAsFile())
        dllFile = pluginDir.getChildFile("VoiceFit-models").getChildFile("onnxruntime.dll");
    if (! dllFile.existsAsFile())
    { res.note = "onnxruntime.dll not found beside the Spleeter models"; return res; }
    // Dynamic load by full path only. The handle is deliberately never
    // freed: unloading a runtime FL may still reference is the crash we
    // are avoiding; the OS reclaims it at process exit.
    static HMODULE ortDll = nullptr;
    static const OrtApi* api = nullptr;
    if (api == nullptr)
    {
        ortDll = LoadLibraryExW(dllFile.getFullPathName().toWideCharPointer(), nullptr,
                                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (ortDll == nullptr)
        { res.note = "onnxruntime.dll failed to load"; return res; }
        using GetApiBaseFn = const OrtApiBase* (ORT_API_CALL*)();
        auto getBase = reinterpret_cast<GetApiBaseFn>(GetProcAddress(ortDll, "OrtGetApiBase"));
        if (getBase == nullptr || getBase() == nullptr)
        { res.note = "onnxruntime.dll has no OrtGetApiBase"; return res; }
        api = getBase()->GetApi(ORT_API_VERSION);
        if (api == nullptr)
        { res.note = "onnxruntime.dll is older than the build header"; return res; }
    }
    String ortError;
    auto check = [&](OrtStatus* st) -> bool
    {
        if (st == nullptr) return true;
        ortError = String(api->GetErrorMessage(st));
        api->ReleaseStatus(st);
        return false;
    };
    OrtEnv* env = nullptr;
    OrtSessionOptions* opts = nullptr;
    OrtSession* sessV = nullptr;
    OrtSession* sessA = nullptr;
    OrtMemoryInfo* memInfo = nullptr;
    auto cleanup = [&]
    {
        if (sessV != nullptr) { api->ReleaseSession(sessV); sessV = nullptr; }
        if (sessA != nullptr) { api->ReleaseSession(sessA); sessA = nullptr; }
        if (opts != nullptr) { api->ReleaseSessionOptions(opts); opts = nullptr; }
        if (memInfo != nullptr) { api->ReleaseMemoryInfo(memInfo); memInfo = nullptr; }
        if (env != nullptr) { api->ReleaseEnv(env); env = nullptr; }
    };
    if (! check(api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "VoiceFit", &env))
        || ! check(api->CreateSessionOptions(&opts)))
    { res.note = "Spleeter runtime init failed: " + ortError; cleanup(); return res; }
    api->SetIntraOpNumThreads(opts, 4);
    api->SetSessionGraphOptimizationLevel(opts, ORT_ENABLE_ALL);
    if (! check(api->CreateSession(env, vocalsFile.getFullPathName().toWideCharPointer(), opts, &sessV))
        || ! check(api->CreateSession(env, accompFile.getFullPathName().toWideCharPointer(), opts, &sessA))
        || ! check(api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &memInfo)))
    { res.note = "Spleeter model load failed: " + ortError; cleanup(); return res; }

    // --- resample to 44.1 kHz stereo (mono upmixed L=R) ---
    const double modelSr = 44100.0;
    const int mLen = int(std::llround(len * modelSr / sr));
    const int right = in.getNumChannels() > 1 ? 1 : 0;
    std::vector<float> audio[2];
    for (int c = 0; c < 2; ++c)
        audio[c] = (std::abs(sr - modelSr) < 0.5)
            ? std::vector<float>(in.getReadPointer(c == 0 ? 0 : right),
                                 in.getReadPointer(c == 0 ? 0 : right) + len)
            : resampleChannel(in.getReadPointer(c == 0 ? 0 : right), len, sr, modelSr, mLen);
    if (int(audio[0].size()) != mLen) { res.note = "Spleeter resample failed"; cleanup(); return res; }

    // --- STFT magnitude (bins 0..1023 of 4096, periodic Hann, centred) ---
    const int FFTN = 4096, HOP = 1024, BINS = 1024, T = 512, SEG_HOP = 256;
    const int frames = mLen / HOP + 1;
    if (frames < 16) { res.note = "reference too short for Spleeter"; cleanup(); return res; }
    std::vector<float> win((size_t) FFTN);
    for (int i = 0; i < FFTN; ++i)
        win[(size_t) i] = 0.5f - 0.5f * std::cos(MathConstants<float>::twoPi * i / FFTN);
    dsp::FFT fft(12);
    std::vector<float> spec((size_t) 2 * FFTN);
    auto stftFrame = [&](const std::vector<float>& x, int frame)
    {
        std::fill(spec.begin(), spec.end(), 0.0f);
        const int start = frame * HOP - FFTN / 2;
        for (int i = 0; i < FFTN; ++i)
        {
            const int t = start + i;
            if (t >= 0 && t < mLen) spec[(size_t) i] = x[(size_t) t] * win[(size_t) i];
        }
        fft.performRealOnlyForwardTransform(spec.data());
    };
    // mag[ch][bin][frame]
    std::vector<float> mag((size_t) 2 * BINS * frames);
    auto magAt = [&](int ch, int bin, int frame) -> float&
    { return mag[((size_t) ch * BINS + bin) * frames + frame]; };
    for (int ch = 0; ch < 2; ++ch)
        for (int f = 0; f < frames; ++f)
        {
            stftFrame(audio[ch], f);
            for (int b = 0; b < BINS; ++b)
            {
                const float re = spec[(size_t) 2 * b], im = spec[(size_t) 2 * b + 1];
                magAt(ch, b, f) = std::sqrt(re * re + im * im);
            }
        }
    // --- segment inference, overlap-averaged estimates (proven recipe) ---
    std::vector<int> starts;
    for (int s0 = 0; s0 < jmax(frames - T + 1, 1); s0 += SEG_HOP) starts.push_back(s0);
    if (frames > T && starts.back() != frames - T) starts.push_back(frames - T);
    std::vector<float> estV((size_t) 2 * BINS * frames, 0.0f);
    std::vector<float> estA((size_t) 2 * BINS * frames, 0.0f);
    std::vector<float> cnt((size_t) frames, 0.0f);
    std::vector<float> segIn((size_t) 2 * T * BINS);
    const int64_t shape[4] = { 2, 1, T, BINS };
    const char* inNames[1] = { "x" };
    const char* outNames[1] = { "y" };
    const int totalRuns = int(starts.size()) * 2;
    int runIdx = 0;
    for (int pass = 0; pass < 2; ++pass)
    {
        OrtSession* sess = pass == 0 ? sessV : sessA;
        std::vector<float>& est = pass == 0 ? estV : estA;
        for (int s0 : starts)
        {
            if (cancel != nullptr && cancel->load())
            { res.cancelled = true; res.note = "cancelled"; cleanup(); return res; }
            for (int ch = 0; ch < 2; ++ch)
                for (int t = 0; t < T; ++t)
                    for (int b = 0; b < BINS; ++b)
                    {
                        const int f = s0 + t;
                        segIn[((size_t) ch * T + t) * BINS + b] =
                            f < frames ? magAt(ch, b, f) : 0.0f;
                    }
            OrtValue* inTensor = nullptr;
            OrtValue* outTensor = nullptr;
            bool okRun = check(api->CreateTensorWithDataAsOrtValue(
                memInfo, segIn.data(), segIn.size() * sizeof(float),
                shape, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &inTensor));
            if (okRun)
                okRun = check(api->Run(sess, nullptr, inNames,
                                       const_cast<const OrtValue* const*>(&inTensor), 1,
                                       outNames, 1, &outTensor));
            float* outData = nullptr;
            if (okRun) okRun = check(api->GetTensorMutableData(outTensor, (void**) &outData));
            if (! okRun || outData == nullptr)
            {
                if (inTensor != nullptr) api->ReleaseValue(inTensor);
                if (outTensor != nullptr) api->ReleaseValue(outTensor);
                res.note = "Spleeter inference failed: " + ortError;
                cleanup(); return res;
            }
            for (int ch = 0; ch < 2; ++ch)
                for (int t = 0; t < T; ++t)
                {
                    const int f = s0 + t;
                    if (f >= frames) break;
                    for (int b = 0; b < BINS; ++b)
                    {
                        const float v = outData[((size_t) ch * T + t) * BINS + b];
                        est[((size_t) ch * BINS + b) * frames + f] +=
                            std::isfinite(v) ? jmax(0.0f, v) : 0.0f;
                    }
                }
            api->ReleaseValue(inTensor);
            api->ReleaseValue(outTensor);
            ++runIdx;
            if (progress != nullptr)
                *progress = jlimit(0, 100, runIdx * 100 / jmax(1, totalRuns));
        }
        if (pass == 0)
            for (int s0 : starts)
                for (int t = 0; t < T && s0 + t < frames; ++t) cnt[(size_t) s0 + t] += 1.0f;
    }
    cleanup(); // sessions/env done; mask + iSTFT are plain DSP
    // --- Wiener mask^1.5 in place into estV, gap gate from vocal energy ---
    std::vector<float>& mask = estV;
    for (size_t i = 0; i < mask.size(); ++i)
    {
        const float c = cnt[i % (size_t) frames];
        const float v = c > 0 ? estV[i] / c : 0.0f;
        const float a = c > 0 ? estA[i] / c : 0.0f;
        const float m = (v * v) / (v * v + a * a + 1.0e-12f);
        mask[i] = std::pow(jlimit(0.0f, 1.0f, m), 1.5f);
    }
    estA.clear(); estA.shrink_to_fit();
    auto maskAt = [&](int ch, int bin, int frame) -> float
    { return mask[((size_t) ch * BINS + bin) * frames + frame]; };
    std::vector<float> ve((size_t) frames, 0.0f);
    {
        const int bLo = int(300.0 * FFTN / modelSr), bHi = int(5000.0 * FFTN / modelSr);
        for (int f = 0; f < frames; ++f)
        {
            double sq = 0; int n = 0;
            for (int ch = 0; ch < 2; ++ch)
                for (int b = bLo; b <= jmin(bHi, BINS - 1); ++b)
                { const float v = magAt(ch, b, f) * maskAt(ch, b, f); sq += double(v) * v; ++n; }
            ve[(size_t) f] = float(std::sqrt(sq / jmax(1, n)));
        }
    }
    mag.clear(); mag.shrink_to_fit();
    auto uniformSmooth = [](std::vector<float>& x, int width)
    {
        if (x.empty() || width < 2) return;
        const int half = width / 2;
        std::vector<float> y(x.size());
        for (int i = 0; i < int(x.size()); ++i) // edge-clamped, matches scipy mode='nearest' in separate.py
        {
            double run = 0;
            for (int j = i - half; j <= i + half; ++j)
                run += x[(size_t) jlimit(0, int(x.size()) - 1, j)];
            y[(size_t) i] = float(run / width);
        }
        x.swap(y);
    };
    uniformSmooth(ve, 15);
    const float veLo = percentileOf(ve, 20.0f), veHi = percentileOf(ve, 70.0f);
    std::vector<float> gate((size_t) frames);
    for (int f = 0; f < frames; ++f)
        gate[(size_t) f] = 0.12f + 0.88f * jlimit(0.0f, 1.0f,
            (ve[(size_t) f] - veLo) / jmax(1.0e-12f, veHi - veLo));
    uniformSmooth(gate, 7);
    // --- iSTFT with mix phase; >11 kHz decaying top-band extension ---
    std::vector<float> outCh[2];
    std::vector<float> norm((size_t) mLen, 0.0f);
    for (int ch = 0; ch < 2; ++ch)
    {
        outCh[ch].assign((size_t) mLen, 0.0f);
        if (ch == 0) std::fill(norm.begin(), norm.end(), 0.0f);
        for (int f = 0; f < frames; ++f)
        {
            if ((f & 255) == 0 && cancel != nullptr && cancel->load())
            { res.cancelled = true; res.note = "cancelled"; return res; }
            float top = 0;
            for (int b = 1000; b < BINS; ++b) top += maskAt(ch, b, f) / 24.0f;
            stftFrame(audio[ch], f);
            const float g = gate[(size_t) f];
            for (int b = 0; b <= FFTN / 2; ++b)
            {
                float m;
                if (b < BINS) m = maskAt(ch, b, f);
                else
                {
                    const float hz = float(b * modelSr / FFTN);
                    const float decay = jlimit(0.15f, 1.0f, 1.0f - (hz - 11025.0f) / 9000.0f);
                    m = top * decay;
                }
                spec[(size_t) 2 * b] *= m * g;
                spec[(size_t) 2 * b + 1] *= m * g;
            }
            fft.performRealOnlyInverseTransform(spec.data());
            const int start = f * HOP - FFTN / 2;
            for (int i = 0; i < FFTN; ++i)
            {
                const int t = start + i;
                if (t < 0 || t >= mLen) continue;
                outCh[ch][(size_t) t] += spec[(size_t) i] * win[(size_t) i];
                if (ch == 0) norm[(size_t) t] += win[(size_t) i] * win[(size_t) i];
            }
        }
        for (int i = 0; i < mLen; ++i)
            outCh[ch][(size_t) i] = finiteClamp(
                outCh[ch][(size_t) i] / jmax(1.0e-9f, norm[(size_t) i]), -4.0f, 4.0f, 0.0f);
    }
    // --- back to the reference rate/length, validate before trusting ---
    res.stereo.setSize(2, len);
    double sq = 0; float peak = 0;
    for (int ch = 0; ch < 2; ++ch)
    {
        std::vector<float> back = (std::abs(sr - modelSr) < 0.5)
            ? outCh[ch]
            : resampleChannel(outCh[ch].data(), mLen, modelSr, sr, len);
        if (int(back.size()) != len) { res.note = "Spleeter resample-back failed"; return res; }
        for (int i = 0; i < len; ++i)
        {
            const float v = finiteClamp(back[(size_t) i], -4.0f, 4.0f, 0.0f);
            res.stereo.setSample(ch, i, v);
            sq += double(v) * v; peak = jmax(peak, std::abs(v));
        }
    }
    if (! (sq > 0) || peak <= 0.0f || ! std::isfinite(peak))
    { res.note = "Spleeter output was silent/invalid - not used"; return res; }
    res.mono.assign((size_t) len, 0.0f);
    for (int i = 0; i < len; ++i)
        res.mono[(size_t) i] = 0.5f * (res.stereo.getSample(0, i) + res.stereo.getSample(1, i));
    res.ok = true;
    res.note = "Spleeter";
    if (progress != nullptr) *progress = 100;
    return res;
#endif
}

// v23 hybrid profile: Spleeter has no separated energy above ~11 kHz,
// so bands 26-27 (13k/16k) from a Spleeter-only profile would read air
// as zero and fit Air/de-ess wrong. Take those two bands from the basic
// isolate profile, level-matched in the 7-10 kHz overlap (bands 22-25),
// shrunk 30% toward the Spleeter band-25 value (lower confidence), then
// re-centre the whole profile. Everything else (space/crest/level/
// range/echo/sat/cent/sib) stays Spleeter-measured.
static void hybridAirBands(Profile& spleeterProfile, const Profile& basicProfile)
{
    if (! spleeterProfile.valid || ! basicProfile.valid) return;
    double offset = 0; int n = 0;
    for (int b = 22; b <= 25; ++b) { offset += spleeterProfile.db[b] - basicProfile.db[b]; ++n; }
    offset /= jmax(1, n);
    for (int b = 26; b < bands; ++b)
    {
        const float matched = float(basicProfile.db[b] + offset);
        spleeterProfile.db[b] = 0.7f * matched + 0.3f * spleeterProfile.db[25];
    }
    double mean = 0;
    for (int b = 0; b < bands; ++b) mean += spleeterProfile.db[b] / bands;
    for (int b = 0; b < bands; ++b) spleeterProfile.db[b] -= float(mean);
}

// v21 reference compare helpers (pool thread only, never audio thread).
// Loud-phrase RMS: 90th percentile of 50 ms block RMS, so sparse vocals
// level-match on phrases, not on silence between them.
static float loudRmsOf(const float* x, int len, double sr)
{
    if (x == nullptr || len <= 0) return 0.0f;
    const int blk = jmax(64, int(sr * 0.05));
    std::vector<float> blocks;
    blocks.reserve(size_t(len / blk + 1));
    for (int i = 0; i < len; i += blk)
    {
        double sq = 0; const int m = jmin(blk, len - i);
        for (int j = 0; j < m; ++j) sq += double(x[i + j]) * x[i + j];
        blocks.push_back(float(std::sqrt(sq / jmax(1, m))));
    }
    if (blocks.empty()) return 0.0f;
    const size_t idx = size_t(0.90 * double(blocks.size() - 1));
    std::nth_element(blocks.begin(), blocks.begin() + (std::ptrdiff_t) idx, blocks.end());
    return blocks[idx];
}
// Approximate de-processing of the isolated reference vocal ("dry-ish"):
// tail gate (expander keyed on its own envelope, 30 ms lookahead offline),
// gentle presence/air tame and 120 Hz highpass, RMS-matched to the solo.
// This only reduces baked space/brightness; reverb, compression and tuning
// printed into the reference recording cannot truly be removed.
static std::vector<float> deprocessRef(const std::vector<float>& in, double sr)
{
    const int len = int(in.size());
    std::vector<float> out((size_t) len, 0.0f), gain((size_t) len, 1.0f);
    if (len == 0 || ! (sr > 0)) return out;
    const float envK = 1.0f - std::exp(-1.0f / float(sr * 0.025));
    const float refUpK = 1.0f - std::exp(-1.0f / float(sr * 0.40));
    const float refDnK = 1.0f - std::exp(-1.0f / float(sr * 4.0));
    float envPow = 0, loudRefPow = 0;
    for (int i = 0; i < len; ++i)
    {
        const float x = finiteClamp(in[(size_t) i], -4.0f, 4.0f, 0.0f);
        envPow += envK * (x * x - envPow);
        loudRefPow += (envPow > loudRefPow ? refUpK : refDnK) * (envPow - loudRefPow);
        const float relDb = loudRefPow > 1.0e-9f ? 10.0f * std::log10(jmax(1.0e-9f, envPow) / loudRefPow) : 0.0f;
        const float t = jlimit(0.0f, 1.0f, (relDb + 24.0f) / 14.0f); // phrases (rel > -10) untouched, deep tails gated
        gain[(size_t) i] = 0.22f + 0.78f * t * t * (3.0f - 2.0f * t); // floor 0.22: tails sink ~13 dB, never chopped to silence
    }
    const int look = jmax(0, int(sr * 0.03));
    const float hpK = 1.0f - std::exp(-MathConstants<float>::twoPi * 120.0f / float(sr));
    const float lpK = 1.0f - std::exp(-MathConstants<float>::twoPi * 6500.0f / float(sr));
    float hpLow = 0, lpLow = 0, gSm = 1.0f;
    const float gOpenK = 1.0f - std::exp(-1.0f / float(sr * 0.008));
    const float gCloseK = 1.0f - std::exp(-1.0f / float(sr * 0.045));
    double inSq = 0, outSq = 0;
    for (int i = 0; i < len; ++i)
    {
        const float x = finiteClamp(in[(size_t) i], -4.0f, 4.0f, 0.0f);
        hpLow += hpK * (x - hpLow);
        const float hp = x - hpLow;
        lpLow += lpK * (hp - lpLow);
        const float tamed = hp - 0.35f * (hp - lpLow); // gentle presence/air flatten, not a dull blanket
        const float gT = gain[(size_t) jmin(len - 1, i + look)];
        gSm += (gT > gSm ? gOpenK : gCloseK) * (gT - gSm);
        out[(size_t) i] = tamed * gSm;
        inSq += double(x) * x; outSq += double(out[(size_t) i]) * out[(size_t) i];
    }
    if (inSq > 0 && outSq > 0)
    {
        const float match = jlimit(0.5f, 2.0f, float(std::sqrt(inSq / outSq)));
        for (auto& v : out) v = finiteClamp(v * match, -1.5f, 1.5f, 0.0f);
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
    std::vector<float> d((size_t) 2 * size), hann((size_t) size);
    for (int i = 0; i < size; ++i) hann[(size_t) i] = 0.5f - 0.5f * std::cos(MathConstants<float>::twoPi * i / size);
    std::vector<std::pair<float, float>> peaks;
    std::vector<float> ww;
    std::vector<int> cand;
    for (int s = 0; s + size <= len; s += hop)
    {
        std::fill(d.begin(), d.end(), 0.0f);
        for (int i = 0; i < size; ++i)
            d[(size_t) i] = in.getSample(chan, s + i) * hann[(size_t) i]; // v13: window table, not cos() per sample per frame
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
        ww.resize(peaks.size()); // scratch reused across frames, no per-frame alloc
        for (size_t i = 0; i < peaks.size(); ++i) ww[i] = peaks[i].second;
        cand.resize(peaks.size());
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
    std::vector<float> d((size_t) 2 * size), hann((size_t) size);
    for (int i = 0; i < size; ++i) hann[(size_t) i] = 0.5f - 0.5f * std::cos(MathConstants<float>::twoPi * i / size);
    for (int s = 0; s + size <= len; s += hop)
    {
        std::fill(d.begin(), d.end(), 0.0f);
        for (int i = 0; i < size; ++i)
            d[(size_t) i] = 0.5f * (in.getSample(0, s + i) + in.getSample(right, s + i)) * hann[(size_t) i];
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

// Tuning offset + hardness, v11 calibrated estimator (offline calibration
// ~/workspace/voicefit-build/v11-hardness/REPORT.md). The v10 all-peaks
// statistic under-read hard tuning badly (Nettspend hardness 0.34, known
// Retune-4 stem 0.14) because thousands of noise/formant/beat peaks at
// uniform deviation swamped the F0 peaks. Four terms now: harmonic-sum F0
// concentration + spectral top-2 concentration (isolate), YIN F0
// concentration + plateau fraction (mid channel -- isolate mask artifacts
// destroy periodicity). Calibrated anchors: Nettspend hardness 0.95
// (Tune 0.98, suggested Retune 2), Retune-4 stems 0.83, raw vocal 0.05.
// Estimated character only, never exact Antares settings.
static void tuningCharacter(const std::vector<float>& x, const AudioBuffer<float>& in, double sr,
                            float& centsOut, float& hardnessOut)
{
    centsOut = 0; hardnessOut = 0.5f;
    const int size = 8192;
    // v13 cost cap: hop 1024 exactly as calibrated up to ~6M samples (the
    // 112 s Nettspend anchor is ~4.9M at 44.1 kHz, so its reading is
    // unchanged); longer references stride wider instead of taking minutes.
    // Per-frame maths is identical, only frame density drops.
    const int hop = (int) x.size() > 12000000 ? 4096 : (int) x.size() > 6000000 ? 2048 : 1024;
    if ((int) x.size() < size) return;
    auto circR = [](double sx, double sy, double w) { return w > 0 ? std::sqrt(sx * sx + sy * sy) / w : 0.0; };
    auto hLogistic = [](double r) { return 1.0 / (1.0 + std::exp(-(r - 0.48) / 0.14)); };

    // --- HPS F0 + spectral top-2, same FFT frames of the isolate ---
    dsp::FFT fft(13);
    std::vector<float> d((size_t) 2 * size), hann((size_t) size);
    for (int i = 0; i < size; ++i) hann[(size_t) i] = 0.5f - 0.5f * std::cos(MathConstants<float>::twoPi * i / size);
    struct HpsFrame { float midi, conf, rms; };
    std::vector<HpsFrame> hps;
    double specSx = 0, specSy = 0, specW = 0;
    std::vector<float> mags((size_t) size / 2 + 1);
    // v13: scratch hoisted out of the frame loop (was 3 allocations + 581
    // pow() calls per frame) and candidate harmonic bins precomputed once.
    std::vector<float> refBand, scores, sortedScores;
    double candBin[581][6];
    for (int ci = 0; ci <= 580; ++ci)
    {
        const double f0 = 440.0 * std::pow(2.0, ((45.0 + 0.05 * ci) - 69.0) / 12.0);
        for (int k = 1; k <= 6; ++k) candBin[ci][k - 1] = k * f0 * size / sr;
    }
    for (int s = 0; s + size <= (int) x.size(); s += hop)
    {
        double sq = 0;
        std::fill(d.begin(), d.end(), 0.0f);
        for (int i = 0; i < size; ++i)
        {
            const float v = x[(size_t) (s + i)];
            sq += v * v;
            d[(size_t) i] = v * hann[(size_t) i];
        }
        fft.performFrequencyOnlyForwardTransform(d.data());
        for (int k = 0; k <= size / 2; ++k) mags[(size_t) k] = d[(size_t) k];
        auto interpBin = [&](double bin) -> double
        {
            if (bin < 0 || bin >= size / 2) return 0.0;
            const int b = int(bin);
            const double f = bin - b;
            return mags[(size_t) b] * (1.0 - f) + mags[(size_t) b + 1] * f;
        };
        // median magnitude 100-4000 Hz as the scale reference
        const int refLo = jmax(1, int(100 * size / sr)), refHi = jmin(size / 2, int(4000 * size / sr));
        refBand.assign(mags.begin() + refLo, mags.begin() + refHi);
        std::nth_element(refBand.begin(), refBand.begin() + (int) refBand.size() / 2, refBand.end());
        const double ref = jmax(1.0e-9f, refBand[refBand.size() / 2]);
        float bestScore = -1, bestMidi = 60;
        scores.clear();
        for (int ci = 0; ci <= 580; ++ci)
        {
            double score = 0;
            for (int k = 1; k <= 6; ++k) score += std::log1p(interpBin(candBin[ci][k - 1]) / ref) / std::sqrt(double(k));
            scores.push_back(float(score));
            if (score > bestScore) { bestScore = float(score); bestMidi = 45.0f + 0.05f * ci; }
        }
        sortedScores = scores;
        std::nth_element(sortedScores.begin(), sortedScores.begin() + (int) sortedScores.size() / 2, sortedScores.end());
        const float medScore = jmax(1.0e-9f, sortedScores[sortedScores.size() / 2]);
        hps.push_back({ bestMidi, bestScore / medScore, float(std::sqrt(sq / size)) });
        // spectral top-2 peaks 120-600 Hz, mag^2 weight, every 2nd frame
        if (hop > 1024 || (s / hop) % 2 == 0) // keep spectral-top2 density when striding long files
        {
            std::pair<float, float> top[2] = { { 0, 0 }, { 0, 0 } }; // (mag, midi)
            for (int k = jmax(2, int(120 * size / sr)); k < int(600 * size / sr) && k < size / 2; ++k)
                if (mags[(size_t) k] > 0 && mags[(size_t) k] > mags[(size_t) k - 1] && mags[(size_t) k] >= mags[(size_t) k + 1])
                {
                    const float a = std::log(mags[(size_t) k - 1] + 1.0e-9f), b = std::log(mags[(size_t) k]),
                                c = std::log(mags[(size_t) k + 1] + 1.0e-9f), den = a - 2 * b + c;
                    const double bin = k + (den < 0 ? 0.5 * (a - c) / den : 0.0);
                    const float midi = float(69 + 12 * std::log2(bin * sr / size / 440.0));
                    if (mags[(size_t) k] > top[0].first) { top[1] = top[0]; top[0] = { mags[(size_t) k], midi }; }
                    else if (mags[(size_t) k] > top[1].first) top[1] = { mags[(size_t) k], midi };
                }
            for (auto& t : top)
                if (t.first > 0)
                {
                    const double w = double(t.first) * t.first;
                    const double ang = MathConstants<double>::twoPi * t.second;
                    specSx += w * std::cos(ang); specSy += w * std::sin(ang); specW += w;
                }
        }
    }
    if (hps.size() < 30) return;
    auto medianOf = [](std::vector<float> v)
    {
        std::nth_element(v.begin(), v.begin() + (int) v.size() / 2, v.end());
        return v[v.size() / 2];
    };
    std::vector<float> rmsVals, confVals;
    for (auto& f : hps) { rmsVals.push_back(f.rms); confVals.push_back(f.conf); }
    const float rmsMed = medianOf(rmsVals), confMed = medianOf(confVals);
    double hpsSx = 0, hpsSy = 0, hpsW = 0;
    int hpsGated = 0;
    for (auto& f : hps)
        if (f.rms >= rmsMed && f.conf >= confMed)
        {
            const double ang = MathConstants<double>::twoPi * f.midi;
            hpsSx += f.rms * std::cos(ang); hpsSy += f.rms * std::sin(ang); hpsW += f.rms; ++hpsGated;
        }
    if (hpsGated < 30) return;
    const double rHps = circR(hpsSx, hpsSy, hpsW);
    const double offHps = std::atan2(hpsSy, hpsSx) / MathConstants<double>::twoPi;
    const double rSpec = circR(specSx, specSy, specW);

    // --- YIN F0 + plateau on the mid channel, HP 120 Hz ---
    const int len = in.getNumSamples(), right = in.getNumChannels() > 1 ? 1 : 0;
    std::vector<float> mid((size_t) len);
    {
        float hp1 = 0, hp2 = 0;
        const float coef = 1.0f - std::exp(-MathConstants<float>::twoPi * 120.0f / float(sr));
        float lp1 = 0, lp2 = 0;
        for (int i = 0; i < len; ++i)
        {
            const float v = 0.5f * (in.getSample(0, i) + in.getSample(right, i));
            lp1 += coef * (v - lp1); hp1 = v - lp1;
            lp2 += coef * (hp1 - lp2); hp2 = hp1 - lp2;
            mid[(size_t) i] = hp2;
        }
    }
    struct YinFrame { float midi, clarity, rms; int idx; };
    std::vector<YinFrame> yin;
    {
        dsp::FFT yfft(12);
        std::vector<float> yd(8192), prefix(2049);
        std::vector<double> cmndStore; // v13: hoisted, was allocated per frame
        const int ySize = 2048, yHop = 512;
        const int lagLo = jmax(2, int(sr / 600)), lagHi = jmin(1024, int(sr / 120));
        int frameIdx = 0;
        for (int s = 0; s + ySize <= len; s += yHop, ++frameIdx)
        {
            double mean = 0, sq = 0;
            for (int i = 0; i < ySize; ++i) { mean += mid[(size_t) (s + i)]; }
            mean /= ySize;
            std::fill(yd.begin(), yd.end(), 0.0f);
            prefix[0] = 0;
            for (int i = 0; i < ySize; ++i)
            {
                const float v = mid[(size_t) (s + i)] - float(mean);
                yd[(size_t) i] = v; sq += v * v;
                prefix[(size_t) i + 1] = prefix[(size_t) i] + v * v;
            }
            if (sq < 1.0e-8 * ySize) // v13: digital silence cannot pass the RMS gate; keep the frame slot for plateau pairing
            {
                yin.push_back({ 60.0f, 0.0f, float(std::sqrt(sq / ySize)), frameIdx });
                continue;
            }
            yfft.performRealOnlyForwardTransform(yd.data());
            for (int k = 0; k <= 2048; ++k)
            {
                const float re = yd[2 * k], im = yd[2 * k + 1];
                yd[2 * k] = re * re + im * im; yd[2 * k + 1] = 0;
            }
            yfft.performRealOnlyInverseTransform(yd.data()); // autocorrelation in yd[0..]
            // Difference function + CMND, precomputed once per frame.
            cmndStore.assign((size_t) lagHi + 2, 1.0);
            std::vector<double>& cmndVals = cmndStore;
            {
                double runSum = 0;
                for (int lag = 1; lag <= lagHi + 1; ++lag)
                {
                    const double eL = prefix[(size_t) (ySize - lag)], eR = prefix[(size_t) ySize] - prefix[(size_t) lag];
                    const double dLag = jmax(0.0, eL + eR - 2.0 * yd[(size_t) lag]);
                    runSum += dLag;
                    cmndVals[(size_t) lag] = runSum > 0 ? dLag * lag / runSum : 1.0;
                }
            }
            int bestLag = lagLo; double bestCmnd = 1.0e9;
            for (int lag = lagLo; lag <= lagHi; ++lag)
                if (cmndVals[(size_t) lag] < bestCmnd) { bestCmnd = cmndVals[(size_t) lag]; bestLag = lag; }
            // first local minimum below 0.15 wins over the global minimum
            for (int lag = lagLo + 1; lag < lagHi; ++lag)
                if (cmndVals[(size_t) lag] < 0.15 && cmndVals[(size_t) lag] <= cmndVals[(size_t) lag - 1]
                    && cmndVals[(size_t) lag] <= cmndVals[(size_t) lag + 1])
                { bestLag = lag; bestCmnd = cmndVals[(size_t) lag]; break; }
            const double f0 = sr / jmax(1, bestLag);
            yin.push_back({ float(69 + 12 * std::log2(f0 / 440.0)),
                            float(jlimit(0.0, 1.0, 1.0 - bestCmnd)),
                            float(std::sqrt(sq / ySize)), frameIdx });
        }
    }
    double rYin = 0, offYin = 0, plateau = 0;
    bool yinOk = false;
    if (! yin.empty())
    {
        std::vector<float> yRms;
        for (auto& f : yin) yRms.push_back(f.rms);
        const float yRmsMed = medianOf(yRms);
        double sx = 0, sy = 0, w = 0;
        int gated = 0, pairs = 0, plateaus = 0, prevIdx = -10;
        float prevMidi = 0;
        for (auto& f : yin)
            if (f.clarity >= 0.70f && f.rms >= yRmsMed)
            {
                const double weight = double(f.clarity) * f.rms;
                const double ang = MathConstants<double>::twoPi * f.midi;
                sx += weight * std::cos(ang); sy += weight * std::sin(ang); w += weight; ++gated;
                if (f.idx == prevIdx + 1) { ++pairs; if (std::abs(f.midi - prevMidi) < 0.05f) ++plateaus; }
                prevIdx = f.idx; prevMidi = f.midi;
            }
        yinOk = gated >= 50 && double(gated) / double(yin.size()) >= 0.02;
        if (yinOk)
        {
            rYin = circR(sx, sy, w);
            offYin = std::atan2(sy, sx) / MathConstants<double>::twoPi;
            plateau = pairs > 0 ? double(plateaus) / pairs : 0.0;
        }
    }
    const double hPlateau = jlimit(0.0, 1.0, (plateau - 0.32) / 0.43);
    hardnessOut = float(yinOk
        ? 0.40 * hLogistic(rHps) + 0.20 * hLogistic(rSpec) + 0.25 * hLogistic(rYin) + 0.15 * hPlateau
        : (0.40 * hLogistic(rHps) + 0.20 * hLogistic(rSpec)) / 0.60);
    hardnessOut = jlimit(0.0f, 1.0f, hardnessOut);
    // Cents offset only from a concentrated track; a soft vocal's offset
    // estimate is noise that would flatten every note.
    centsOut = float(jlimit(-12.0, 12.0, (rHps >= 0.35 ? offHps : rYin >= 0.35 ? offYin : 0.0) * 100.0));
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
        tuningCharacter(vocalAnalysis, in, sr, g.cents, g.hardness);
        g.cents = finiteClamp(g.cents, -10.0f, 10.0f, 0.0f); // analysis s.6: an unclamped offset estimate can flatten every note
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
    tuningCharacter(vocalAnalysis, in, sr, g.cents, g.hardness);
    g.cents = finiteClamp(g.cents, -10.0f, 10.0f, 0.0f); // analysis s.6: an unclamped offset estimate can flatten every note
    g.hardness = finiteClamp(g.hardness, 0.0f, 1.0f, 0.5f);
    return g;
}

// ---LIMITER---
// Lookahead limiter with 4x inter-sample peak estimate
struct Limiter
{
    std::vector<float> line[2], req, held, hist[2];
    float taps[3][16] {};
    int A = 132, dp = 0, gp = 0;
    // v13: ceiling -1.74 dBFS (was -1.62) with a 16-tap inter-sample estimate
    // (was 8-tap, which under-reads HF true peaks) and 3 ms lookahead (was
    // 2 ms) so the gain ramp is spread wider instead of squashing. Only peaks
    // above the ceiling move; auto-level/Vocal Volume targets are untouched,
    // so the vocal does not get quieter. Gain AFTER VoiceFit (insert fader,
    // master, render normalise) can still push a stem over 0 dBTP -- no
    // in-plugin ceiling can fix downstream gain; keep VoiceFit last.
    float ceil = 0.716f, rel = 0.0003f, follow = 1, lastGain = 1; // v22: -2.9 dBFS (v21 stem TP +0.58 = -2.0 ceiling + ~+2.6 downstream fader; -2.9 lands stem ~-0.3, loud rider makeup below holds loud phrases so the voice is not buried)
    float clampPeak = 1.0f; // v18: max pre-clamp excess ratio since last meter read (audio thread only)
    void reset() // v18: no-alloc clear for transport restart (prepare() would realloc)
    {
        for (int c = 0; c < 2; ++c)
        { std::fill(line[c].begin(), line[c].end(), 0.0f); std::fill(hist[c].begin(), hist[c].end(), 0.0f); }
        std::fill(req.begin(), req.end(), 1.0f); std::fill(held.begin(), held.end(), 1.0f);
        sum = double(req.size()); follow = 1; lastGain = 1; clampPeak = 1.0f; dp = gp = 0;
    }
    double sum = 0;
    int latency() const { return A - 1 + 8; }
    void prepare(double sr)
    {
        A = std::max(8, int(sr * 0.004)); rel = 1.0f - std::exp(-1.0f / float(sr * 0.06)); // v16: 4 ms lookahead, 60 ms release
        for (int c = 0; c < 2; ++c) { line[c].assign((size_t) latency(), 0.0f); hist[c].assign(16, 0.0f); }
        req.assign((size_t) A, 1.0f); held.assign((size_t) A, 1.0f);
        sum = A; follow = 1; dp = gp = 0;
        for (int p = 0; p < 3; ++p)
            for (int k = 0; k < 16; ++k)
            {
                double t = 3.14159265358979 * (k - 7 - 0.25 * (p + 1));
                taps[p][k] = float(std::sin(t) / t * (0.5 + 0.5 * std::cos(t / 8.0)));
            }
    }
    void process(float* x, int chans)
    {
        float peak = 0;
        for (int c = 0; c < chans; ++c)
        {
            auto& h = hist[c];
            for (int k = 0; k < 15; ++k) h[(size_t) k] = h[(size_t) (k + 1)];
            h[15] = x[c];
            peak = std::max(peak, std::max(std::abs(h[7]), std::abs(h[8])));
            for (int p = 0; p < 3; ++p)
            {
                float v = 0;
                for (int k = 0; k < 16; ++k) v += taps[p][k] * h[(size_t) k];
                peak = std::max(peak, std::abs(v));
            }
        }
        // v18 P0: NO gain-reduction cap. The v17 3 dB floor (0.708) meant
        // peaks >3 dB over ceiling were hard-clamped instead of limited and
        // the GR meter could never report more than ~3 dB -- dishonest
        // metering and clip fizz. Required gain is now exactly ceil/peak;
        // the hard clamp below remains only as an inter-sample backstop and
        // any excess it catches is metered (clampPeak) and shown in the UI.
        req[(size_t) gp] = peak > ceil ? ceil / peak : 1.0f;
        float low = 1;
        for (float v : req) low = std::min(low, v);
        follow = std::min(low, follow + rel * (1.0f - follow));
        sum += follow - held[(size_t) gp];
        held[(size_t) gp] = follow;
        gp = (gp + 1) % A;
        const float g = float(sum / A);
        lastGain = g;
        for (int c = 0; c < chans; ++c)
        {
            const float out = line[c][(size_t) dp];
            line[c][(size_t) dp] = x[c];
            const float y = out * g;
            if (std::abs(y) > ceil) clampPeak = std::max(clampPeak, std::abs(y) / ceil); // honest clamp meter
            x[c] = std::max(-ceil, std::min(ceil, y));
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
    // v11 autotune-panel controls (appended params, state magic 0x56460011;
    // older states load with defaults). Built-in panel drives the engine
    // directly. Pro 11 panel shows/saves the exact settings to match in
    // Antares on Insert 6 Slot 1 -- VoiceFit on Insert 10 cannot move
    // Antares knobs, and the panel says so instead of faking it.
    AudioParameterFloat *retuneSpeed, *flexTune, *humanize, *vibrato, *formant, *tracking, *tuneMix;
    AudioParameterChoice *voiceType;
    AudioParameterBool *autoKey;
    // v21 More-controls trims (appended params 25-29, state magic
    // 0x56460012; v20/older states load with these neutral defaults).
    // Brightness/Width/Echo/Punch are -50..+50 trims around the fitted
    // sound (0 = fitted); Gap Cleanup 0..100, 50 = v21 baseline tightening,
    // 0 = looser (near v20), 100 = extra tight. All wired in processBlock.
    AudioParameterFloat *brightness, *gapCleanup, *widthTrim, *echoTrim, *punch;
    std::atomic<int> fitKeyAtomic { -1 };
    std::atomic<int> refHear { 0 }; // v21 compare: 0 reference song, 1 vocal solo (basic isolation), 2 vocal dry-ish (approx de-processed)
    std::atomic<float> refLoudRms[3] { { 0.0f }, { 0.0f }, { 0.0f } }; // v21 loud-phrase RMS per refHear mode, for level-matched preview
    std::atomic<float> conf { 0 }, cents { 0 }, hardness { 0.5f }, widthEst { 0.2f }, spaceEst { 0.5f }, delayEst { 0.25f }, brightGap { 0 }, delayConf { 0 };
    std::atomic<float> refSat { 0 }, mineSat { 0 }, refCent { 0 }, mineCent { 0 }, refSib { 0 }, mineSib { 0 }, refClip { 0 }; // v19 copy estimates
    std::atomic<float> delayFb { 0 }, tempoMs { 0 }; // echo fix: fitted feedback (0 = space-derived), tempo beat ms (0 = none)
    std::atomic<int> delaySrc { 0 }; // 0 none/fallback, 1 envelope measured, 2 tail-bump measured, 3 tempo guess
    std::atomic<int> saved { 0 };
    std::atomic<int> fitKey2 { -1 };
    std::atomic<bool> halvesAgree { false }, fftOk { true };
    std::atomic<float> inPeakDb { -60.0f }, outPeakDb { -60.0f }, limGrDb { 0.0f }, limClampDb { 0.0f }; // UI meters, audio thread writes (v18: GR uncapped + clamp excess)
    std::atomic<bool> eqFallback { false }; // min-phase EQ failed validation, flat EQ loaded (status line)
    int fitKeyPublic = -1; // guarded by lock, for UI display
    bool keyGate() const { return conf.load() >= 0.35f && halvesAgree.load(); }
    static String keyName(int k) { static const char* n[] = { "C","C#","D","D#","E","F","F#","G","G#","A","A#","B" }; return k < 0 ? String("?") : String(n[k % 12]) + (k < 12 ? " Major" : " Minor"); }
    CriticalSection lock;                  // never taken on the audio thread
    Profile ref, mine;
    std::vector<float> wave;
    String songName, error;
    File songFile; // guarded by lock; region refit re-reads this file in the pool job (never copies the preview buffer under playLock)
    std::atomic<float> regionStartSec { 0 }, regionEndSec { 0 }, songDurSec { 0 }; // region select: 0/0 = full song; v20 waveform drag UI in Editor, plumbing below
    std::atomic<int> busy { 0 };
    std::atomic<bool> learning { false }, playing { false }, dirty { true };
    std::atomic<int> isoMode { 0 };      // v23: 0 = basic isolation, 1 = Spleeter beat-remover (last successful fit)
    std::atomic<int> isoProgress { -1 }; // v23: 0-100 while Spleeter runs, -1 = not running
    std::atomic<bool> isoCancel { false }; // v23: Cancel button while busy==1
    String isoNote;                      // guarded by lock; fallback reason when isoMode==0
    // v23 in-memory separation cache (pool thread only; region refits of
    // the same file reuse it instead of re-running the nets). Keyed by
    // path+size+mtime, replaced by the next song, never written to disk.
    String spleeterCacheKey;
    AudioBuffer<float> spleeterCacheStereo;
    std::vector<float> spleeterCacheMono;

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
        knob(retuneSpeed, "retuneSpeed", "Retune Speed", 0, 50, 4);
        knob(flexTune, "flexTune", "Flex Tune", 0, 100, 0);
        knob(humanize, "humanize", "Humanize", 0, 100, 0);
        knob(vibrato, "vibrato", "Natural Vibrato", 0, 100, 0);
        knob(formant, "formant", "Formant", 0, 200, 100);
        knob(tracking, "tracking", "Tracking", 0, 100, 50);
        knob(tuneMix, "tuneMix", "Tune Mix", 0, 100, 100);
        addParameter(voiceType = new AudioParameterChoice({ "voiceType", 1 }, "Voice Type", { "Soprano", "Alto / Tenor", "Low Male", "Instrument" }, 1));
        addParameter(autoKey = new AudioParameterBool({ "autoKey", 1 }, "Auto Key", false));
        knob(brightness, "brightness", "Brightness", -50, 50, 0);
        knob(gapCleanup, "gapCleanup", "Gap Cleanup", 0, 100, 50);
        knob(widthTrim, "widthTrim", "Width Trim", -50, 50, 0);
        knob(echoTrim, "echoTrim", "Echo/Space Trim", -50, 50, 0);
        knob(punch, "punch", "Punch", -50, 50, 0);
        MemoryBlock m;
        if (folder().getChildFile("voice.bin").loadFileAsData(m) && m.getSize() == sizeof(Profile))
        { m.copyTo(&mine, 0, sizeof(Profile)); sanitizeProfile(mine); }
        startTimerHz(10);
    }
    ~VoiceFit() override { stopTimer(); pool.removeAllJobs(true, 60000); } // a 240 s fit can outlive 20 s; never free under a running job

    void prepareToPlay(double rate, int block) override
    {
        if (! std::isfinite(rate) || rate < 8000.0 || rate > 384000.0) rate = 44100.0; // v14: never size buffers from a bogus rate
        block = jlimit(1, 65536, block);
        while (busy == 2) Thread::sleep(5);   // let voice analysis finish before resizing its buffer
        const ScopedLock sl(lock);
        learning = false; playing = false;
        sr = rate;
        dsp::ProcessSpec spec { rate, (uint32) jmax(1, block), 2 };
        conv.prepare(spec); conv.reset();
        comp.prepare(spec); comp.setAttack(5.0f); comp.setRelease(90.0f);
        verb.setSampleRate(rate); verb.reset();
        for (auto* b : { &tuneBuf, &dryBuf, &olaBuf }) { b->setSize(2, RING); b->clear(); }
        wsum.assign(RING, 0.0f);
        echo.setSize(2, int(rate * 0.55) + 1); echo.clear();
        verbBuf.setSize(2, jmax(block, 8192)); verbBuf.clear();
        verbDelay.setSize(2, int(rate * 0.06) + 1); verbDelay.clear(); // v19 fitted predelay 10-50 ms
        wetMono.assign(size_t(jmax(block, 16384)), 0.0f);
        gateCurve.assign(size_t(jmax(block, 16384)), 1.0f); relCurve.assign(size_t(jmax(block, 16384)), 0.0f); // v16 detector curves, prepared here: no audio-thread alloc
        haas.assign(size_t(rate * 0.007) + 1, 0.0f);
        dblBuf.assign(8192, 0.0f); dblPos = 0; dblPhase = 0; toneGate = 0; // v19 micro-doubler ring (mono band, stereo modulated reads) // 7 ms Haas: width without the 12 ms echo/comb
        take.assign(size_t(rate * 30), 0.0f);
        pitch.assign(2048, 0.0f);
        acBuf.assign(8192, 0.0f);
        inPos = 0; nextFrame = 0; anaMark = synMark = 2048.0; markCount = 0;
        for (int i = 0; i < 128; ++i) { framePeriod[i] = 0; frameConf[i] = 0; frameTimes[i] = -1; }
        prevPeriod = 0;
        lim.prepare(rate); dryE = wetE = outE = 0; autoGain = matchGain = 1; levelAcquired = false;
        pos = ePos = hPos = pFill = count = 0;
        phase = mix = sib = half = 0; ratio = target = 1; lowState[0] = lowState[1] = 0; airLow[0] = airLow[1] = 0; prevTune = false;
        echoLow[0] = echoLow[1] = 0; echoHpLow[0] = echoHpLow[1] = 0;
        verbHpLow[0] = verbHpLow[1] = 0; verbLpLow[0] = verbLpLow[1] = 0;
        postLow[0] = postLow[1] = 0; airBand[0] = airBand[1] = 0; driveState[0] = driveState[1] = 0; driveHpLow[0] = driveHpLow[1] = 0;
        sideHpLow = sideLpLow = 0; sibPost = duckEnv = verbEnv = 0; verbPos = 0;
        std::fill(dblBuf.begin(), dblBuf.end(), 0.0f); dblPos = 0; dblPhase = 0; toneGate = 0;
        presLow[0] = presLow[1] = presLow2[0] = presLow2[1] = presLp[0] = presLp[1] = presLp2[0] = presLp2[1] = 0; shLow[0] = shLow[1] = shLow2[0] = shLow2[1] = shLp[0] = shLp[1] = shLp2[0] = shLp2[1] = 0; brakeHfEnv = brakeBroadEnv = 0; deessHfEnv = deessBroadEnv = guardHfEnv = guardBroadEnv = 0; // Claude merge: de-esser envelope state
        dblHpLow = dblLpLow = 0;
        envPow = loudRefPow = 0; wetGateGain = riderGain = 1.0f; gapHold = 0; airBand2[0] = airBand2[1] = 0; // v16
        inPeakEnv = outPeakEnv = grEnv = 0; inPeakDb = -60.0f; outPeakDb = -60.0f; limGrDb = 0.0f; limClampDb = 0.0f;
        bypassMix = bypass->get() ? 1.0f : 0.0f;
        // Parameter smoothing starts AT the current values: no glide on load,
        // no zipper when a knob/automation moves (see processBlock).
        smAmt = amount->get(); smAir = air->get(); smDeess = deess->get(); smDrive = driveAmt->get();
        smReverb = reverbAmt->get(); smDelay = delayAmt->get(); smWidth = width->get(); smGainDb = gainDb->get();
        smBright = brightness->get(); smGap = gapCleanup->get(); smWidthTrim = widthTrim->get(); smEchoTrim = echoTrim->get(); smPunch = punch->get(); // v21 trims start at saved values, no glide on load
        for (int i = 0; i <= 4096; ++i) // grain windows by table lookup, not cos() per sample per grain
            hannTable[(size_t) i] = 0.5f - 0.5f * std::cos(MathConstants<float>::twoPi * float(i) / 4096.0f);
        pitchLow = voiceConf = 0; noteCount = candCount = 0; lastSnapped = candSnapped = -999; candSincePos = -1.0; lastVoicedPos = -1.0e9; smoothNote = -1.0f;
        smoothLogRatio = 0; lastVoicedPeriod = 0; lastSynthPeriod = 0; unvoicedRun = 99; synSpacing = 0;
        // v8: do NOT seed auto-gain from the learned DRY voice level. On top of the usual
        // chain the input is already loud; a dry-based seed slammed the limiter and pumped.
        // Start at unity (never quieter than the input you already hear) and acquire fast
        // (60 ms slew) only until the first sounding level estimate lands, then go slow.
        // Latency is constant across tuning modes: PSOLA delay + limiter
        // lookahead. v11 minimum-phase EQ adds ~0 (was N/2 centred FIR);
        // de-ess/comp/drive/reverb/delay/width/air add none.
        setLatencySamples(PSOLA_LAT + lim.latency());
        rebuild();
    }
    void releaseResources() override {}
    void reset() override // v18: transport restart must not replay ANY old state; no allocation (lim.reset, not prepare)
    {
        conv.reset(); comp.reset();
        tuneBuf.clear(); dryBuf.clear(); olaBuf.clear();
        echo.clear(); verb.reset(); verbBuf.clear(); verbDelay.clear();
        std::fill(wsum.begin(), wsum.end(), 0.0f); std::fill(haas.begin(), haas.end(), 0.0f);
        std::fill(wetMono.begin(), wetMono.end(), 0.0f);
        std::fill(dblBuf.begin(), dblBuf.end(), 0.0f); dblPos = 0; dblPhase = 0; toneGate = 0;
        presLow[0] = presLow[1] = presLow2[0] = presLow2[1] = presLp[0] = presLp[1] = presLp2[0] = presLp2[1] = 0; shLow[0] = shLow[1] = shLow2[0] = shLow2[1] = shLp[0] = shLp[1] = shLp2[0] = shLp2[1] = 0; dblHpLow = dblLpLow = 0; brakeHfEnv = brakeBroadEnv = 0;
        std::fill(gateCurve.begin(), gateCurve.end(), 1.0f);
        std::fill(relCurve.begin(), relCurve.end(), 0.0f);
        lim.reset(); dryE = wetE = outE = 0; autoGain = matchGain = 1; levelAcquired = false;
        // Every one-pole / envelope state, not just tails: a stale detector,
        // duck, sibilance or side-filter state otherwise colours the first
        // phrase after restart exactly like a replayed tail would.
        sib = sibPost = duckEnv = verbEnv = 0; envPow = loudRefPow = 0; deessHfEnv = deessBroadEnv = guardHfEnv = guardBroadEnv = 0;
        wetGateGain = riderGain = 1.0f; gapHold = 0; verbPos = 0;
        lowState[0] = lowState[1] = 0; airLow[0] = airLow[1] = 0;
        airBand[0] = airBand[1] = 0; airBand2[0] = airBand2[1] = 0;
        echoLow[0] = echoLow[1] = 0; echoHpLow[0] = echoHpLow[1] = 0;
        verbHpLow[0] = verbHpLow[1] = 0; verbLpLow[0] = verbLpLow[1] = 0;
        postLow[0] = postLow[1] = 0; driveState[0] = driveState[1] = 0;
        driveHpLow[0] = driveHpLow[1] = 0; sideHpLow = sideLpLow = 0;
        markCount = 0; lastSnapped = candSnapped = -999; candSincePos = -1.0;
        lastVoicedPos = -1.0e9; smoothLogRatio = 0; synSpacing = 0;
        prevPeriod = 0; lastVoicedPeriod = 0; lastSynthPeriod = 0; unvoicedRun = 99; prevTune = false;
        for (int i = 0; i < 128; ++i) { framePeriod[i] = 0; frameConf[i] = 0; frameTimes[i] = -1; }
        inPeakEnv = outPeakEnv = grEnv = 0; inPeakDb = -60.0f; outPeakDb = -60.0f; limGrDb = 0.0f; limClampDb = 0.0f;
        bypassMix = bypass->get() ? 1.0f : 0.0f;
        smAmt = amount->get(); smAir = air->get(); smDeess = deess->get(); smDrive = driveAmt->get();
        smReverb = reverbAmt->get(); smDelay = delayAmt->get(); smWidth = width->get(); smGainDb = gainDb->get();
        smBright = brightness->get(); smGap = gapCleanup->get(); smWidthTrim = widthTrim->get(); smEchoTrim = echoTrim->get(); smPunch = punch->get(); // v21 trims start at saved values, no glide on load
    }
    void stopPreview() { const SpinLock::ScopedLockType s(playLock); playing = false; } // v18: tab/panel auto-stop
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
            for (int i = 0; i < n && c < (int) take.size(); ++i) { float v = buf.getSample(0, i); if (chans > 1) v = 0.5f * (v + buf.getSample(1, i)); take[(size_t) c++] = finiteClamp(v, -4.0f, 4.0f, 0.0f); } // v14: finite, both channels
            count = c;
        }
        // Block-rate parameter smoothing (~30 ms): knob drags and host automation
        // steps otherwise zipper through drive/air/de-ess/level. Amount itself is
        // smoothed for the fx chain; the EQ rebuild still reads the raw knob.
        const float smK = 1.0f - std::exp(-float(n) / float(sr * 0.03));
        smAmt += smK * (amount->get() - smAmt);     smAir += smK * (air->get() - smAir);
        smDeess += smK * (deess->get() - smDeess);  smDrive += smK * (driveAmt->get() - smDrive);
        smReverb += smK * (reverbAmt->get() - smReverb); smDelay += smK * (delayAmt->get() - smDelay);
        smWidth += smK * (width->get() - smWidth);  smGainDb += smK * (gainDb->get() - smGainDb);
        smBright += smK * (brightness->get() - smBright); smGap += smK * (gapCleanup->get() - smGap);
        smWidthTrim += smK * (widthTrim->get() - smWidthTrim); smEchoTrim += smK * (echoTrim->get() - smEchoTrim);
        smPunch += smK * (punch->get() - smPunch);
        // v21 trim factors (neutral at defaults): Brightness scales the
        // dynamic presence/air lift 0.4x..1.6x; Gap Cleanup scales gap
        // tightening 0.7x..1.3x around the v21 baseline at 50; Width/Echo
        // trims scale their wet/side amounts 0.5x..1.5x (caps scale too, so
        // +trim is never cap-blocked); Punch moves comp threshold/ratio.
        const float brightTrim = 1.0f + 0.012f * smBright;
        const float gapAmt = 0.7f + 0.006f * smGap;
        const float widthTrimF = 1.0f + 0.01f * smWidthTrim;
        const float echoTrimF = 1.0f + 0.01f * smEchoTrim;
        const float amt = smAmt;
        {   // Input peak meter: if this clips, nothing downstream can un-clip it.
            float pk = 0;
            for (int i = 0; i < n; ++i)
                for (int c = 0; c < chans; ++c) pk = jmax(pk, std::abs(buf.getSample(c, i)));
            inPeakEnv = jmax(pk, inPeakEnv * std::exp(-float(n) / float(sr * 1.5)));
            inPeakDb = Decibels::gainToDecibels(jmax(1.0e-4f, inPeakEnv));
        }
        const bool tune = tuneMode->getIndex() == 0 && tuneOn->get(), off = bypass->get(); // Pro 11 mode: Antares slot before VoiceFit, no double-tuning
        if (tune && ! prevTune)
        {
            // Pitch detection only runs in Built-in mode (Pro 11 default pays no PSOLA
            // CPU), so on switch-on backfill the frame ring around synMark from the
            // 8192-sample history and clear stale OLA grains. Without the backfill
            // periodAt() would look forever at frames that were never detected.
            nextFrame = jmax ((int64) 0, (int64 (synMark) - 768) / 256 * 256); // Claude merge: GCC rejected jmax<int64>
            markCount = 0; lastSnapped = -999; prevPeriod = 0;
            smoothLogRatio = 0; lastVoicedPeriod = 0; lastSynthPeriod = 0; unvoicedRun = 99; synSpacing = 0; candSnapped = -999; candSincePos = -1.0; lastVoicedPos = -1.0e9;
            olaBuf.clear(); std::fill(wsum.begin(), wsum.end(), 0.0f);
        }
        prevTune = tune;
        // Built-in tuner: streaming PSOLA. Offline test on Shayan's Slow Talk vocal section:
        // granular delay-modulation median pitch deviation 39-44 cents, PSOLA 9 cents.
        int p = pos;
        for (int i = 0; i < n; ++i, p = (p + 1) & RING_MASK)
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
                    // v10 epoch snap: centre each analysis grain on the strongest
                    // waveform peak within +-period/4 instead of an arbitrary
                    // phase. Pitch-synchronous grains overlap coherently; v9's
                    // free-running marks could comb/phase against each other,
                    // worst on big corrections. anaMark still advances by the
                    // unsnapped period, so marks cannot drift or duplicate.
                    double snappedMark = anaMark;
                    {
                        const int64 c0 = int64(std::round(anaMark));
                        const int search = jmax(1, int(period * 0.25f));
                        float bestAbs = -1.0f;
                        for (int64 t = c0 - search; t <= c0 + search; ++t)
                        {
                            if (t < 0) continue;
                            float v = tuneBuf.getSample(0, int(t & RING_MASK));
                            if (chans > 1) v = 0.5f * (v + tuneBuf.getSample(1, int(t & RING_MASK)));
                            if (std::abs(v) > bestAbs) { bestAbs = std::abs(v); snappedMark = double(t); }
                        }
                    }
                    // v13: prune marks far behind the synthesis horizon so
                    // the per-grain nearest-mark search stays short and no
                    // pre-gap mark can win; drop-half instead of shifting
                    // 511 doubles on every add once full.
                    while (markCount > 0 && marks[0] < synMark - 4096.0)
                    { std::memmove(marks, marks + 1, sizeof(double) * size_t(markCount - 1)); --markCount; }
                    if (markCount < 512) marks[markCount++] = snappedMark;
                    else { std::memmove(marks, marks + 256, sizeof(double) * 256); markCount = 256; marks[markCount++] = snappedMark; }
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
                            if (t < outPos) continue; // v13: never write into already-output slots (ghost one ring wrap later)
                            const float w = hannTable[(size_t) (j * 4096 / L)];
                            for (int c = 0; c < chans; ++c)
                                olaBuf.setSample(c, int(t & RING_MASK), olaBuf.getSample(c, int(t & RING_MASK)) + tuneBuf.getSample(c, int(t & RING_MASK)) * w);
                            wsum[(size_t) (t & RING_MASK)] += w;
                        }
                        synMark += 256; synSpacing = 0;
                    }
                    else
                    {
                        // Formant approx: shorter grains = brighter/higher
                        // formant character, longer = darker. 100 = neutral.
                        const float formScale = jlimit(0.7f, 1.4f, 100.0f / jmax(20.0f, formant->get()));
                        double am = synMark, bd = 0.75 * period; // v13: stale marks from before a gap must not win (was 1.5 periods)
                        for (int m = 0; m < markCount; ++m)
                        {
                            const double d = std::abs(marks[m] - synMark);
                            if (d < bd) { bd = d; am = marks[m]; }
                        }
                        // v13 ring guard: the grain source must not read past
                        // the newest written sample (cur). For very low pitch /
                        // low Formant the old 2-period grain read stale audio
                        // from one ring wrap ago. Cap the grain to the audio
                        // that actually exists; spacing/pitch are unchanged.
                        const int maxHalf = jmax(32, int(cur - int64(std::round(am))));
                        const int L = jlimit(64, 4096, jmin(int(std::round(2.0f * period * formScale)), 2 * maxHalf)), half = L / 2;
                        const int64 start = int64(std::round(synMark)) - half;
                        const int64 src = int64(std::round(am)) - half;
                        for (int j = 0; j < L; ++j)
                        {
                            const int64 t = start + j;
                            if (t < outPos) continue; // already output: writing there ghosts +RING samples later
                            const float w = hannTable[(size_t) (j * 4096 / L)];
                            for (int c = 0; c < chans; ++c)
                                olaBuf.setSample(c, int(t & RING_MASK), olaBuf.getSample(c, int(t & RING_MASK)) + tuneBuf.getSample(c, int((src + j) & RING_MASK)) * w);
                            wsum[(size_t) (t & RING_MASK)] += w;
                        }
                        // v11 grain spacing from the TARGET note: period/ratio
                        // is the target period only if the detected period is
                        // exact; frame-to-frame period jitter otherwise walks
                        // the synthesis marks and combs against the analysis
                        // grains. Smooth the spacing itself (snap on real note
                        // jumps >18%, glide otherwise) so marks land on a
                        // steady target grid while correction stays responsive.
                        const float desiredSpacing = period / ratio;
                        if (synSpacing <= 0.0f || std::abs(desiredSpacing - synSpacing) > 0.18f * synSpacing)
                            synSpacing = desiredSpacing;
                        else
                            synSpacing += 0.45f * (desiredSpacing - synSpacing);
                        synMark += synSpacing;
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
                    const float ws = wsum[(size_t) (outPos & RING_MASK)];
                    const float tuned = (olaBuf.getSample(c, int(outPos & RING_MASK))
                         + dryBuf.getSample(c, int(outPos & RING_MASK)) * jmax(0.0f, 0.6f - ws)) / jmax(ws, 0.6f);
                    const float mixAmt = tuneMix->get() / 100.0f; // Mix 100 = fully tuned
                    y = tuned * mixAmt + dryBuf.getSample(c, int(outPos & RING_MASK)) * (1.0f - mixAmt);
                }
                else
                    y = dryBuf.getSample(c, int(outPos & RING_MASK));
                buf.setSample(c, i, y);
            }
            if (outPos >= 0)
            {
                olaBuf.setSample(0, int(outPos & RING_MASK), 0.0f);
                olaBuf.setSample(1, int(outPos & RING_MASK), 0.0f);
                wsum[(size_t) (outPos & RING_MASK)] = 0.0f;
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
        // Space/width/de-ess are decoupled from Amount (0.4+0.6*Amount): v9
        // scaled already-tiny fitted values by Amount 0.5 again, so delay wet
        // was -32 dB, reverb wet/dry <= -20 dB and Haas side 0.016 -- three
        // knobs doing almost nothing at the default (analysis s.5).
        const float fxAmt = 0.4f + 0.6f * amt;
        const float airEff = smAir * (0.45f + 0.55f * amt) * 1.13f; // v22: x1.13 compensates the uncapped Air fit slope (fitted knob ~0.49 now vs 0.55 cap) so loud air stays at the v21 PASS operating point; Air stays Amount-coupled, it is tone not space
        const float coef = 1.0f - std::exp(-MathConstants<float>::twoPi * 5500.0f / float(sr));
        const float deessFloor = 0.35f * jlimit(0.0f, 1.0f, (airEff - 0.10f) / 0.20f);
        const float deessAmt = jmax(smDeess, deessFloor) * (0.6f + 0.4f * amt);
        const float sibThr = 0.19f - 0.08f * jlimit(0.0f, 1.0f, airEff) - 0.0006f * smBright; // v21: a touch more de-ess (v20 overshot bright); Brightness up relaxes it slightly, down tightens // Claude envelope detector, threshold recalibrated on Shayan's real stem (loud ratio median 0.11, sibilant median 0.17/p95 0.41; Claude synthetic sibilant 0.52 read far hotter, his 0.30 base cut only 5% of loud samples and let sibilant HF p95 rise +2.9 dB vs old in sim; 0.20 base: +1.6 dB, presence/air retained, cut duty 15% loud vs 99.5% old)
        const float envAtk = 1.0f - std::exp(-1.0f / float(sr * 0.001)), envRel = 1.0f - std::exp(-1.0f / float(sr * 0.015)), guardEnvRel = 1.0f - std::exp(-1.0f / float(sr * 0.012)); // Claude merge: de-esser/guard envelope taus
        const float sibAtk = 1.0f - std::exp(-1.0f / float(sr * 0.00113)), sibRel = 1.0f - std::exp(-1.0f / float(sr * 0.0113)); // v13: was fixed per-sample (rate-dependent)
        for (int i = 0; i < n; ++i)
        {
            float high[2] {}, hfAbs = 0, broadAbs = 0;
            for (int c = 0; c < chans; ++c)
            {
                const float x = buf.getSample(c, i);
                lowState[c] += coef * (x - lowState[c]);
                high[c] = x - lowState[c];
                hfAbs = jmax(hfAbs, std::abs(high[c])); broadAbs = jmax(broadAbs, std::abs(x));
            }
            // Claude merge: ratio of envelopes. Per-sample |HF|/|x| blew up at
            // every zero crossing and held the cut on almost always (vowels
            // lost 50-61% of highs in Claude's synthetic test; sibilants
            // unchanged after recalibration). This is the dull-loud-phrase bug.
            deessHfEnv += (hfAbs > deessHfEnv ? envAtk : envRel) * (hfAbs - deessHfEnv);
            deessBroadEnv += (broadAbs > deessBroadEnv ? envAtk : envRel) * (broadAbs - deessBroadEnv);
            const float target = deessHfEnv / (deessBroadEnv + 0.001f);
            sib += (target > sib ? sibAtk : sibRel) * (target - sib);
            const float cap = 0.60f + 0.15f * jlimit(0.0f, 1.0f, (sib - 0.75f) / 0.20f); // extreme sibilance may cut deeper
            const float cut = jlimit(0.0f, cap, jlimit(0.0f, 0.7f, (sib - sibThr) * 4.0f) * deessAmt * 1.9f);
            for (int c = 0; c < chans; ++c) buf.setSample(c, i, buf.getSample(c, i) - cut * high[c]);
        }
        comp.setThreshold(threshold - 0.05f * smPunch); comp.setRatio(jmax(1.0f, compRatio.load() * (1.0f + 0.005f * smPunch))); // v21 Punch: +50 = threshold -2.5 dB, ratio x1.25 (more squash/upfront); -50 = gentler
        comp.setAttack(compAttack.load()); comp.setRelease(compRelease.load()); // fitted in rebuild()
        comp.process(ctx);
        const int md = mode->getIndex();
        const float space = md == 1 ? 0.4f : md == 2 ? 1.5f : 1.0f, echoes = md == 1 ? 0.3f : md == 2 ? 1.8f : 1.0f;
        // Parallel, gentler drive (analysis s.8/s.9.3): 1+3.5*drive*Amount into
        // tanh, blended at <=32% and lowpassed, instead of near-full-path
        // saturation refilling mud and spraying 16k+ fizz. Drive 0 = clean.
        const float drive = 1.0f + 5.0f * smDrive * amt; // v19: wider usable range (audit miss 4), HP400/LP6k kept
        const float driveMix = 0.40f * // v19 mix cap 0.32 -> 0.40
             jlimit(0.0f, 1.0f, amt * 1.5f) * jlimit(0.0f, 1.0f, smDrive * 4.0f);
        const float driveCoef = 1.0f - std::exp(-MathConstants<float>::twoPi * 6000.0f / float(sr)); // v16: drive LP 7k->6k, less fizz refill
        const float driveHpCoef = 1.0f - std::exp(-MathConstants<float>::twoPi * 400.0f / float(sr)); // v16: drive delta HP 300->400 Hz, less mud/shoulder refill
        // Delay wet: audible but capped/filtered/ducked. Fitted knob ~0.12 at
        // Amount 0.5 now lands ~0.10 wet (-20 dB) instead of 0.024 (-32 dB).
        const float dlCap = (md == 1 ? 0.034f : md == 2 ? 0.136f : 0.042f + 0.034f * spaceEst.load() + 0.030f * delayConf.load()) * echoTrimF; // v21: cap fitted by space+echo evidence on the unclamped space scale, Echo Trim scales cap+amount
        const float dl = jmin(dlCap, smDelay * fxAmt * 1.2f * echoes * echoTrimF); // v21 Echo/Space Trim
        // Width: wet-side + presence-side only (see final loop); dry lead and
        // everything under ~1.8 kHz stay centred. Double near-centred, Adlib widest.
        const float wdWet = jmin(0.38f * widthTrimF, smWidth * fxAmt * (md == 1 ? 0.45f : md == 2 ? 1.70f : 1.05f) * widthTrimF); // v21 Width Trim scales amount+cap
        const float wdDry = smWidth * fxAmt * (md == 1 ? 0.14f : md == 2 ? 0.65f : 0.42f) * widthTrimF; // v21 Width Trim; lead body/low stays centred
        const int eLen = echo.getNumSamples(), dTime = jlimit(1, eLen - 1, int(sr * delayEst.load()));
        // Repeats are band-limited 250 Hz-5 kHz (Claude HP 250; LP kept under
        // his 7 kHz because v16 gap wash was already 16% presence / 5% fizz;
        // first repeat included: the
        // wet output is the filtered signal, not the raw stored sample),
        // feedback follows fitted space, crossfeed spreads without widening
        // the dry lead, and the wet ducks under the vocal envelope so repeats
        // fill gaps instead of smearing consonants. Feedback < 0.55 through
        // unity-gain one-poles is unconditionally stable.
        const float fbFit = delayFb.load();
        const float echoFb = fbFit > 0.0f ? jlimit(0.10f, 0.55f, fbFit) // tail-bump measured feedback; 0.55x1.15 crossfeed eigenvalue 0.63 < 1, stable
                                          : jlimit(0.10f, 0.50f, 0.08f + 0.36f * spaceEst.load()); // v21: fitted decay on unclamped space (0.54->0.27, 0.77->0.36, 1.23->0.50 cap; stability cap unchanged)
        const float echoCoef = 1.0f - std::exp(-MathConstants<float>::twoPi * 5000.0f / float(sr)); // merge: brighter repeats under loud phrases (loud presence/air measured dark), gap gate + HF cut keep tails down
        const float echoHpCoef = 1.0f - std::exp(-MathConstants<float>::twoPi * 250.0f / float(sr)); // Claude wet HP 250
        // v16 dry-keyed lookahead detector: envelope of the INPUT (usual-chain
        // vocal, pre-comp/pre-wet) read ~35 ms ahead in the dry ring, inside
        // the existing PSOLA latency. Keying on the wet output cannot tell a
        // gap tail from a quiet word (v15 gap env was only ~11 dB under loud;
        // the dry gap is ~25 dB under), so gates keyed on output either chop
        // words or never close. Symmetric 25 ms power envelope (asymmetric
        // peak followers bias ~4 dB high and never see the gap); loudRef is a
        // slow p75-ish reference (400 ms up / 4 s down). Curves are stored
        // per-sample for the reverb add and final rider/expander/air gate.
        const int lookAhead = jlimit(0, PSOLA_LAT - 256, int(sr * 0.035));
        const float envK = 1.0f - std::exp(-1.0f / float(sr * 0.025));
        const float refUpK = 1.0f - std::exp(-1.0f / float(sr * 0.40));
        const float refDnK = 1.0f - std::exp(-1.0f / float(sr * 4.0));
        const float gateOpenK = 1.0f - std::exp(-1.0f / float(sr * 0.008)); // v17: faster open (35 ms lookahead already protects the onset)
        const float gateCloseK = 1.0f - std::exp(-1.0f / float(sr * (0.055f - 0.00026f * smGap))); // v21: close 42 ms at Gap Cleanup 50 (55 ms at 0, 29 ms at 100); lookahead+hold still protect endings
        // v18 P0: dynamics are Amount-proportional, Amount 0 = no dynamics.
        // dynScale reaches 1 at the reference Amount 0.40 (full boundary-gap
        // attack there, as simulated) and saturates above it, so raising
        // Amount for more EQ/space cannot deepen the expander into chop.
        const float dynScale = jmin(1.0f, amt / 0.40f);
        const float wetFloorBase = md == 1 ? 0.035f : md == 2 ? 0.065f : 0.012f; // v21: Lead wet floor 0.02 -> 0.012 at Gap Cleanup 50
        const float wetFloorTarget = std::pow(wetFloorBase, gapAmt); // v21 Gap Cleanup: 0 -> floor^0.7 (looser), 100 -> floor^1.3 (tighter), log-domain so it never hits 0/chops
        const float wetFloor = 1.0f - (1.0f - wetFloorTarget) * dynScale; // Amount 0: gate fully open
        const float holdTarget = 1.0f - (1.0f - jlimit(0.04f, 0.30f, 0.28f - 0.0036f * smGap)) * dynScale; // v21: hold level 0.10 at cleanup 50 (0.28 at 0, 0.04 clamp at 100)
        const int holdSamples = int(sr * (0.042f - 0.00028f * smGap) * dynScale); // v21: hold 28 ms at cleanup 50 (42 at 0, 14 at 100)
        const float duckAtk = 1.0f - std::exp(-1.0f / float(sr * 0.01));
        const float duckRel = 1.0f - std::exp(-1.0f / float(sr * (0.40f + 0.0024f * smGap))); // v21: duck release 520 ms at cleanup 50 (400 at 0, 640 at 100) so wet does not bloom between phrases
        for (int i = 0; i < n; ++i)
        {
            float e[2] {}, wet[2] {}, x[2] {}, level = 0;
            for (int c = 0; c < chans; ++c) e[c] = echo.getSample(c, (ePos - dTime + eLen) % eLen);
            for (int c = 0; c < chans; ++c)
            {
                x[c] = buf.getSample(c, i);
                const float sat = std::tanh(x[c] * drive) / std::sqrt(drive);
                driveState[c] += driveCoef * ((sat - x[c]) - driveState[c]);
                driveHpLow[c] += driveHpCoef * (driveState[c] - driveHpLow[c]);
                x[c] += driveMix * (driveState[c] - driveHpLow[c]);
                level = jmax(level, std::abs(x[c]));
            }
            duckEnv += (level > duckEnv ? duckAtk : duckRel) * (level - duckEnv);
            const float duck = jmax(jlimit(0.35f, 0.70f, 0.65f - 0.003f * smGap), 1.0f / (1.0f + 2.4f * duckEnv)); // v21: delay duck floor 0.50 at cleanup 50 (0.65 at 0, 0.35 at 100)
            {   // v16 detector + wet-return gate (see coeffs above)
                float dp = 0;
                for (int c = 0; c < chans; ++c)
                {
                    const float d = dryBuf.getSample(c, (pos + i - PSOLA_LAT + lookAhead + RING) & RING_MASK);
                    dp += d * d / float(chans);
                }
                envPow += envK * (dp - envPow);
                loudRefPow += (envPow > loudRefPow ? refUpK : refDnK) * (envPow - loudRefPow);
                const float relDb = loudRefPow > 1.0e-9f ? 10.0f * std::log10(jmax(1.0e-9f, envPow) / loudRefPow) : 0.0f;
                if (relDb > -12.0f) gapHold = holdSamples; else if (gapHold > 0) --gapHold; // v18: 60 ms hold (sim: tails sink sooner; expander smoothing guards endings)
                const float gateT = jlimit(0.0f, 1.0f, (relDb + 20.0f) / 12.0f); // v21: wet opens even nearer phrase level (gap shoulder stays near floor longer)
                float wetTarget = wetFloor + (1.0f - wetFloor) * gateT * gateT * gateT; // v17 cubic: stays near floor through the whole gap shoulder, opens only near phrase level
                if (gapHold > 0) wetTarget = jmax(wetTarget, holdTarget);
                wetGateGain += (wetTarget > wetGateGain ? gateOpenK : gateCloseK) * (wetTarget - wetGateGain);
                if (! gateCurve.empty()) { const size_t ci = (size_t) jmin(i, (int) gateCurve.size() - 1); gateCurve[ci] = wetGateGain; relCurve[ci] = relDb; } // v18: oversized block clamps to last curve slot, never OOB/stale
            }
            float wetMonoSample = 0;
            for (int c = 0; c < chans; ++c)
            {
                echoLow[c] += echoCoef * (e[c] - echoLow[c]);
                echoHpLow[c] += echoHpCoef * (echoLow[c] - echoHpLow[c]);
                wet[c] = (echoLow[c] - echoHpLow[c]) * dl * duck * wetGateGain; // v16: repeats gated in gaps, not just ducked under phrases
                const float cross = chans == 2 ? 0.15f * e[1 - c] : 0.0f;
                echo.setSample(c, ePos, x[c] + echoLow[c] * echoFb + cross * echoFb);
                buf.setSample(c, i, x[c] + wet[c]);
                wetMonoSample += wet[c] / float(chans);
            }
            if (i < (int) wetMono.size()) wetMono[(size_t) i] = wetMonoSample;
            ePos = (ePos + 1) % eLen;
        }
        // Parallel reverb: dry stays 1.0 (v9 ran dryLevel 0.5 in series, halving
        // the lead and letting auto-level re-amplify tails). Send is predelayed
        // ~30 ms, band-limited 250 Hz-7 kHz and ducked under the vocal, so the
        // tail is audible space behind the voice, not mud on top of it.
        Reverb::Parameters rp;
        rp.roomSize = jlimit(0.30f, 0.72f, 0.28f + 0.38f * spaceEst.load()); // v21: fitted decay on unclamped space (0.54->0.49, 0.77->0.57, 1.23->0.72 cap)
        rp.damping = jlimit(0.42f, 0.75f, 0.70f - 0.045f * brightGap.load()); // v20: tail brightness fitted wider from brightness gap
        rp.dryLevel = 0.0f; rp.width = 1.0f; rp.wetLevel = 1.0f; // wet-only; gain applied on the parallel add
        verb.setParameters(rp);
        const float verbCap = (md == 1 ? 0.034f : md == 2 ? 0.153f : 0.040f + 0.052f * spaceEst.load()) * echoTrimF; // v21: Lead wet fitted by space (0.54->0.068, 0.77->0.080, 1.23->0.104), Echo Trim scales cap+amount
        const float verbGain = jmin(verbCap, smReverb * fxAmt * 1.15f * space * echoTrimF); // v21 Echo/Space Trim
        const float verbHpCoef = 1.0f - std::exp(-MathConstants<float>::twoPi * 250.0f / float(sr)); // Claude wet HP 250 (wet caps/gate contain tail mud)
        const float verbLpHz = jlimit(4000.0f, 8000.0f, 8000.0f - 4000.0f * rp.damping); // v19 fitted tail brightness
        const float verbLpCoef = 1.0f - std::exp(-MathConstants<float>::twoPi * verbLpHz / float(sr));
        const int vLen = verbDelay.getNumSamples(), preDelay = jlimit(1, vLen - 1, int(sr * (0.006f + 0.042f * spaceEst.load()))); // v21 fitted predelay on unclamped space (0.54->29 ms, 1.23->58 ms, ring-capped)
        for (int base = 0; base < n; base += verbBuf.getNumSamples())
        {
            const int chunk = jmin(verbBuf.getNumSamples(), n - base);
            for (int i = 0; i < chunk; ++i)
            {
                float level = 0;
                for (int c = 0; c < chans; ++c)
                {
                    const float dry = buf.getSample(c, base + i);
                    level = jmax(level, std::abs(dry));
                    const float delayed = verbDelay.getSample(c, (verbPos - preDelay + vLen) % vLen);
                    verbDelay.setSample(c, verbPos, dry);
                    verbHpLow[c] += verbHpCoef * (delayed - verbHpLow[c]);
                    verbLpLow[c] += verbLpCoef * ((delayed - verbHpLow[c]) - verbLpLow[c]);
                    verbBuf.setSample(c, i, verbLpLow[c]);
                }
                if (chans == 1) verbBuf.setSample(1, i, verbBuf.getSample(0, i));
                verbEnv += (level > verbEnv ? duckAtk : duckRel) * (level - verbEnv);
                verbPos = (verbPos + 1) % vLen;
            }
            if (chans == 2) verb.processStereo(verbBuf.getWritePointer(0), verbBuf.getWritePointer(1), chunk);
            else verb.processMono(verbBuf.getWritePointer(0), chunk);
            // Duck uses the envelope at chunk end (blocks are short); wet add is
            // parallel, dry untouched.
            const float vDuck = jmax(jlimit(0.18f, 0.55f, 0.45f - 0.003f * smGap), 1.0f / (1.0f + 2.1f * verbEnv)); // v21: reverb duck floor 0.30 at cleanup 50 (0.45 at 0, 0.18 clamp at 100)
            for (int i = 0; i < chunk; ++i)
            {
                float wetMonoSample = 0;
                for (int c = 0; c < chans; ++c)
                {
                    const float wet = finiteClamp(verbBuf.getSample(c, i), -2.0f, 2.0f, 0.0f) * verbGain * vDuck
                        * (gateCurve.empty() ? wetGateGain : gateCurve[(size_t) jmin(base + i, (int) gateCurve.size() - 1)]); // v18: clamp last on oversized blocks
                    buf.setSample(c, base + i, buf.getSample(c, base + i) + wet);
                    wetMonoSample += wet / float(chans);
                }
                if (base + i < (int) wetMono.size()) wetMono[(size_t) (base + i)] += wetMonoSample;
            }
        }
        // Vocal Volume soft-knees above +4 dB (slope 0.55): measured +6 dB bought
        // only +0.37 LUFS in the full mix and 6% clipped stem samples -- past
        // that point raw gain is limiter squash, not loudness. The slider still
        // always makes it louder; it just stops pretending +12 is +12.
        const float effGainDb = smGainDb <= 6.0f ? smGainDb : 6.0f + (smGainDb - 6.0f) * 0.55f; // v14: knee +4->+6 with tail cuts
        const float out = Decibels::decibelsToGain(effGainDb), airG = airEff;
        const int latency = PSOLA_LAT; // v11 min-phase EQ: no N/2 delay to align against
        auto dryAt = [&](int c, int i) { return dryBuf.getSample(c, (pos + i - latency + RING) & RING_MASK); };
        double d2 = 0, w2 = 0; // both channels: a panned/doubled vocal must not fool the level
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < chans; ++c)
            { const float a = dryAt(c, i), b = buf.getSample(c, i); d2 += a * a; w2 += b * b; }
        d2 /= double(n * chans); w2 /= double(n * chans);
        const float k = 1.0f - std::exp(-float(n / (sr * 0.8))); // v16: faster loud estimate (1.2 s lagged phrase level)
        const bool sounding = d2 > 1.0e-5 && w2 > 1.0e-7; // ~-50 dBFS RMS; hold estimates through silence
        // v14 loud-frame auto-level: wet energy in gaps is reverb/delay tails.
        // Measuring it traded loud phrases (-1.1 dB) for gap floor (+9.7 dB) --
        // integrated LUFS matched while the voice felt quiet/washed. Only
        // frames near the sounding level shape the estimate now.
        const bool loudFrame = sounding && (dryE <= 0 || d2 >= 0.5 * dryE); // v16: within 3 dB of loud only (was 4.6 dB, medium frames diluted it)
        if (loudFrame)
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
            const double targetDb = fitted ? 5.0 * amt - 0.05 : 2.0 * amt; // v20: static -0.45 dB traded for loud-only rider +0.45 dB (sim: p95 held, p10/spread gain); expander does the gap work
            double targetPower = dryE * std::pow(10.0, targetDb / 10.0);
            if (fitted) targetPower = jmax(targetPower, 0.01585); // -18 dBFS RMS floor
            wanted = jlimit(0.2f, 5.0f, float(std::sqrt(targetPower / wetE))); // v16: less makeup into limiter (was 6.0)
        }
        // Slew: fast only for first acquisition, then slow (up 0.7 s, down 0.35 s) and
        // frozen in silence once acquired -- no pumping between phrases. Coefficients are
        // per-sample from sr (the old fixed 0.00035/sample was a ~65 ms time constant).
        const float slewTau = ! levelAcquired ? 0.06f : (wanted > autoGain ? 0.45f : 0.30f); // v16 // up faster than v9's 1.2 s: a quiet phrase must not stay buried
        const float slew = 1.0f - std::exp(-1.0f / float(sr * slewTau));
        if (sounding && ! levelAcquired && std::abs(Decibels::gainToDecibels(wanted / jmax(0.001f, autoGain))) < 1.0f)
            levelAcquired = true;
        const float airCoef = 1.0f - std::exp(-MathConstants<float>::twoPi * 7000.0f / float(sr)); // v14: 7 kHz HP, air not presence
        const float airLpCoef = 1.0f - std::exp(-MathConstants<float>::twoPi * 10000.0f / float(sr)); // v14: 10 kHz LP
        const float airLp2Coef = 1.0f - std::exp(-MathConstants<float>::twoPi * 10500.0f / float(sr)); // v16: 2nd LP stage, air stays 7-10k not fizz
        const float postCoef = 1.0f - std::exp(-MathConstants<float>::twoPi * 6500.0f / float(sr));
        const float sideHpCoef = 1.0f - std::exp(-MathConstants<float>::twoPi * 1500.0f / float(sr)); // v17: a little more body in the side (width was -19.3)
        const float sideLpCoef = 1.0f - std::exp(-MathConstants<float>::twoPi * 7000.0f / float(sr));
        // Final HF guard strength follows the de-ess knob and Air: this is the
        // de-esser that runs AFTER drive and Air, which previously re-brightened
        // sibilance the first de-esser had already controlled (analysis s.5).
        const float guardAmt = jlimit(0.0f, 1.0f, 0.30f + 0.70f * jmax(smDeess, deessFloor));
        const float guardThr = 0.16f - 0.08f * jlimit(0.0f, 1.0f, airEff) - 0.0006f * smBright; // v21: guard a touch earlier; Brightness trim moves it with the lift // Claude envelope detector, recalibrated as sibThr (guard ratio loud median 0.089, sibilant median 0.141; Claude 0.26 base barely braked the v20 presence/air lift in sim)
        const float brakeThr = 0.33f - 0.10f * jlimit(0.0f, 1.0f, airEff) - 0.0008f * smBright; // v21: presence brake engages sooner (v20 overshot); Brightness up relaxes // Claude merge: presence brake keeps its old threshold (old guardThr-0.1) on the x2.6 brake tap
        const float guardAtk = 1.0f - std::exp(-1.0f / float(sr * 0.00075)), guardRel = 1.0f - std::exp(-1.0f / float(sr * 0.0075)); // v13: rate-correct, same taus at 44.1 kHz
        // v19 loud-gated copy tone + micro-doubler coefficients. Sim on the
        // v16 Nettspend-fitted stem (v19-sim2.py): presence bell equiv
        // +2.75 dB / shoulder -2 dB / air add on loud phrases only took loud
        // presence 2.32->3.69%, shoulder 31.8->26.9%, air 0.47->0.94%, gap
        // presence 11.9->12.5% (gate leak, watch), p10 unchanged. Doubler
        // -10.5 dB took loud side/mid -23.2->-17.8 dB, corrLR 0.95.
        const float presHpCoef = 1.0f - std::exp(-MathConstants<float>::twoPi * 3000.0f / float(sr));
        const float presLpCoef = 1.0f - std::exp(-MathConstants<float>::twoPi * 6500.0f / float(sr));
        const float shHpCoef = 1.0f - std::exp(-MathConstants<float>::twoPi * 300.0f / float(sr));
        const float shLpCoef = 1.0f - std::exp(-MathConstants<float>::twoPi * 500.0f / float(sr));
        const float dblHpCoef = 1.0f - std::exp(-MathConstants<float>::twoPi * 800.0f / float(sr));
        const float dblLpCoef = 1.0f - std::exp(-MathConstants<float>::twoPi * 6000.0f / float(sr));
        const float copyScale = fitReady ? jlimit(0.0f, 1.25f, amt / 0.40f) : 0.0f; // Amount 0 = no copy layer; full at the 0.40 operating point
        const float brightScale = (0.30f + 0.75f * (1.0f - std::exp(-jmax(0.0f, brightGap.load()) / 6.0f))) * brightTrim; // v21: soft scale, no hard cap (gap 6.5->0.80, 9.5->0.90, 12->0.95 vs v20 1.17/1.30/1.30) x Brightness trim; brighter refs still lift more, differences pass through
        const float dblBase = md == 1 ? 0.12f : md == 2 ? 0.38f : 0.30f;
        const float dblMix = jmin(dblBase * 1.4f * widthTrimF, dblBase // v19 hardening cap, v21 scaled by Width Trim (user-chosen width may pass the simmed mix; mono-safe side-only construction unchanged)
                             * jlimit(0.5f, 1.4f, smWidth / 0.16f) * (0.80f + 0.32f * spaceEst.load()) * copyScale * widthTrimF); // v21: fitted Width + unclamped space + Width Trim drive doubler amount
        double o2 = 0;
        float outPk = 0;
        const float bypassK = 1.0f - std::exp(-1.0f / float(sr * 0.01)); // ~10 ms at any rate
        for (int i = 0; i < n; ++i)
        {
            float side = 0, x[2] {}, w[2] {};
            if (chans == 2)
            {
                // Width from the wet tails + a 1.8-7 kHz presence band of the
                // lead, Haas-delayed 7 ms. The dry lead itself (and everything
                // low) stays centred: chasing the reference mix's -9.8 dB
                // side/mid on the lead would be wrong, that width is
                // doubles/adlibs/beat (analysis s.5). Target stem -16..-18 dB.
                const float mono = 0.5f * (buf.getSample(0, i) + buf.getSample(1, i));
                sideHpLow += sideHpCoef * (mono - sideHpLow);
                sideLpLow += sideLpCoef * ((mono - sideHpLow) - sideLpLow);
                const float wet = i < (int) wetMono.size() ? wetMono[(size_t) i] : 0.0f;
                side = haas[(size_t) hPos];
                haas[(size_t) hPos] = wet * wdWet + sideLpLow * wdDry;
                hPos = (hPos + 1) % (int) haas.size();
            }
            if (loudFrame || ! levelAcquired) autoGain += slew * (wanted - autoGain); // v16: freeze auto-level in gaps (Claude), not just silence
            bypassMix += bypassK * ((off ? 1.0f : 0.0f) - bypassMix); // A/B crossfade, no click
            // v18 loud rider + boundary-gap expander, dry-keyed (relCurve),
            // computed BEFORE the sample it gains. Offline sim of v17:
            // p95 pass but low side, p10/spread likely miss because the p10
            // boundary frames live at rel -13..-16, not in deep gaps. So the
            // knee moves to -8..-18 with coeff 12.5 (x0.64 reference-Amount
            // factor = 8.0 effective at Amount 0.40) and cap -7.5 dB Lead
            // (rel -14: ~-5.2 dB, rel -12: ~-2.8, rel -16: ~-7.2), and the
            // loud-only rider rises 0.9 -> 1.6 (x0.64: +1.02 dB loud only,
            // gaps untouched, so p95/spread gain without raising p10).
            // Amount-proportional via dynScale (0 at Amount 0, full at 0.40,
            // saturated above): Amount 0 is dynamics-free. Quiet words near
            // phrase level (rel > -8) are exempt; 40/130 ms smoothing +
            // 35 ms lookahead mean endings fade instead of chopping.
            // Double/Adlib expand less (their tails are the point).
            const float relDb = relCurve.empty() ? 0.0f : relCurve[(size_t) jmin(i, (int) relCurve.size() - 1)]; // v18: clamp last, oversized blocks
            const float gapT = jlimit(0.0f, 1.0f, (-8.0f - relDb) / 10.0f); // v18 knee -8..-18 (boundary frames, not deep gaps)
            const float gapSmooth = gapT * gapT * (3.0f - 2.0f * gapT);
            {
                const float modeDyn = md == 1 ? 0.7f : md == 2 ? 0.55f : 1.0f;
                const float riderDb = 2.9f * 0.64f * dynScale * jlimit(0.0f, 1.0f, (relDb + 9.0f) / 7.0f); // v22: loud-only rider up ~+0.4 dB to pay for the -2.9 ceiling (TP fix) without raising gaps; loud phrases held, p95 not buried
                const float expDb = jmax(-15.0f * modeDyn * dynScale * gapAmt, -26.0f * 0.64f * dynScale * modeDyn * gapAmt * gapSmooth); // v22: eff. coeff 14.1->16.6, cap -13->-15 Lead at cleanup 50 (delta sim p10 -1.8 dB, spread +1.8); knee -8..-18 and lookahead unchanged, Gap Cleanup trim still scales it
                const float targetGain = Decibels::decibelsToGain(riderDb + expDb);
                const float rk = 1.0f - std::exp(-1.0f / float(sr * (targetGain > riderGain ? 0.04 : 0.07))); // v22: close 130->70 ms (Claude lever; his synthetic gap p10 -1.9 dB, chop risk modest) -- lookahead+hold still protect endings, ear-check tails
                riderGain += rk * (targetGain - riderGain);
            }
            // v19 loud gate (sim: clamp((rel+7)/6), 20 ms smoothing so the
            // presence lift does not pump on consonants)
            {
                const float gateTarget = jlimit(0.0f, 1.0f, (relDb + 7.0f) / 6.0f);
                const float gk = 1.0f - std::exp(-1.0f / float(sr * 0.02));
                toneGate += gk * (gateTarget - toneGate);
            }
            float dblOut[2] { 0.0f, 0.0f };
            if (chans == 2 && ! dblBuf.empty()) // v19 hardening: ring always written, else turning Amount/fit on replays stale audio; dblMix scales the output
            {
                const float monoIn = 0.5f * (buf.getSample(0, i) + buf.getSample(1, i));
                dblHpLow += dblHpCoef * (monoIn - dblHpLow);
                dblLpLow += dblLpCoef * ((monoIn - dblHpLow) - dblLpLow); // 800 Hz-6 kHz band
                dblBuf[(size_t) dblPos] = dblLpLow;
                dblPhase += 1.0f / float(sr); if (dblPhase >= 100.0f) dblPhase -= 100.0f; // v19 hardening: unbounded float phase freezes modulation after ~5-10 min; 100 s = 19/23 whole LFO cycles, wrap is click-free
                const float dblGate = 0.4f + 0.6f * toneGate; // -8 dB in gaps: tails do not widen further
                for (int c = 0; c < 2; ++c)
                {
                    const float baseMs = c == 0 ? 9.0f : 14.0f;
                    const float depthMs = c == 0 ? 3.5f : 4.5f;
                    const float rateHz = c == 0 ? 0.19f : 0.23f;
                    const float delaySamp = (baseMs + depthMs * std::sin(MathConstants<float>::twoPi * rateHz * dblPhase + float(c) * 1.7f)) * 0.001f * float(sr);
                    const float readPos = float(dblPos) - delaySamp;
                    const int i0 = int(std::floor(readPos));
                    const float frac = readPos - float(i0);
                    const int mask = (int) dblBuf.size() - 1; // 8192 ring
                    dblOut[c] = dblMix * dblGate * (dblBuf[(size_t) (i0 & mask)] * (1.0f - frac)
                                                     + dblBuf[(size_t) ((i0 + 1) & mask)] * frac);
                }
                dblPos = (dblPos + 1) & ((int) dblBuf.size() - 1);
                const float dblSide = 0.5f * (dblOut[0] - dblOut[1]); // Claude merge: side-only doubler, cancels in mono (was +2.3/-3.1 dB comb at mix 0.30); L-R difference unchanged, centre level gone -- listen for thinner lead
                dblOut[0] = dblSide; dblOut[1] = -dblSide;
            }
            // Harshness brake (Claude v19 review, sim v19-harshness-brake-sim.py):
            // Claude's shape/threshold/slope -- lift *= 1-jlimit(0,1,
            // (ratio-(guardThr-0.1f))*5) -- but NOT on sibPost itself: sibPost
            // is an unbounded instantaneous |HF|/(|w|+0.001) envelope (loud
            // median 1.59, p10 0.93 on the v16 stems), so the literal formula
            // zeroed the presence lift on >99% of loud samples. ratio here is
            // the normalized presence-band envelope share (3-6.5 kHz env /
            // broadband env, same atk/rel as the post guard, previous sample),
            // loud p50 0.23-0.24 / p99 0.53 in sim: brake mean 0.93-0.94 on
            // loud samples, <0.9 on 9-11%, zero on <=0.6%, presence share
            // retained (3.14->3.13 / 3.38->3.35%), sibilant p95 was only
            // +0.0..+1.1 dB vs v16 (Claude's >2 dB trigger not met), so this
            // is a preventive brake. Bounded [0,1]: worst case it only
            // removes the lift on sibilants, it can never add harshness.
            const float brakeRatio = brakeHfEnv / (brakeBroadEnv + 0.001f);
            const float presBrake = 1.0f - jlimit(0.0f, 1.0f, (brakeRatio - brakeThr) * 5.0f);
            float guardHf = 0, guardBroad = 0, brakeHf = 0, brakeBroad = 0;
            for (int c = 0; c < chans; ++c)
            {
                float v = finiteClamp(buf.getSample(c, i) + (c == 0 ? side : -side), -4.0f, 4.0f, 0.0f);
                // v20 loud-gated presence/shoulder: 2-pole bands (the v19
                // 1-pole presence band was only 34% presence-band power,
                // 43% clarity leak, so the lift mostly boosted 1-3 kHz).
                // Coefficients recalibrated by transfer magnitude at
                // 4.5 kHz (1-pole 0.56, 2-pole 0.31): 0.72*brightScale
                // 2-pole = old lift + simmed delta at brightGap 6.5,
                // clarity leak held, body leak cut. Gap presence duck
                // subtracts the same band in dry-keyed gaps (tails are
                // bright, word bodies are not in this band).
                presLow[c] += presHpCoef * (v - presLow[c]);
                const float presHp1 = v - presLow[c];
                presLow2[c] += presHpCoef * (presHp1 - presLow2[c]);
                presLp[c] += presLpCoef * ((presHp1 - presLow2[c]) - presLp[c]);
                presLp2[c] += presLpCoef * (presLp[c] - presLp2[c]);
                shLow[c] += shHpCoef * (v - shLow[c]);
                const float shHp1 = v - shLow[c];
                shLow2[c] += shHpCoef * (shHp1 - shLow2[c]);
                shLp[c] += shLpCoef * ((shHp1 - shLow2[c]) - shLp[c]);
                shLp2[c] += shLpCoef * (shLp[c] - shLp2[c]);
                brakeHf += 2.6f * std::abs(presLp2[c]); brakeBroad += std::abs(v); // pre-lift taps; 2.6x restores the 1-pole brake ratio range (2-pole band RMS -18.6 vs -11.3 dB)
                const float modeDyn2 = md == 1 ? 0.7f : md == 2 ? 0.55f : 1.0f;
                v += toneGate * copyScale * brightScale * (0.48f * presBrake * presLp2[c] - 0.30f * shLp2[c])
                   - 0.95f * gapAmt * gapT * dynScale * modeDyn2 * copyScale * presLp2[c] + dblOut[c]; // v22: gap presence duck 0.70->0.95 (gap presence share 15.8-18.5% in v21; loud lift coeff 0.48 unchanged so loud presence PASS holds)
                airLow[c] += airCoef * (v - airLow[c]);
                airBand[c] += airLpCoef * ((v - airLow[c]) - airBand[c]);
                airBand2[c] += airLp2Coef * (airBand[c] - airBand2[c]); // v16 2-pole air band
                // v18: sim put v17 air/fizz borderline HIGH (air 2.5-3.3 vs
                // 2.2-3.0, fizz up to 0.80 vs <=0.7), so knob gain 2.4 ->
                // 2.1x and tails get 5% (was 15%); loud phrases keep the lift.
                const float airFactor = 0.03f + 0.97f * jlimit(0.0f, 1.0f, (relDb + 10.0f) / 7.0f); // v21: air opens nearer phrase level still, gap floor 5%->3%
                w[c] = (v + airG * (1.55f + 0.55f * toneGate * copyScale * brightScale) * airFactor * airBand2[c]) * autoGain * out * riderGain; // v21: loud air mult down (with smaller fitted Air knob ~0.42x v20 air increment, midway); brightScale carries Brightness trim
                postLow[c] += postCoef * (w[c] - postLow[c]);
                guardHf = jmax(guardHf, std::abs(w[c] - postLow[c])); guardBroad = jmax(guardBroad, std::abs(w[c]));
            }
            {   const float hfT = brakeHf / float(chans), brT = brakeBroad / float(chans);
                brakeHfEnv += (hfT > brakeHfEnv ? guardAtk : guardRel) * (hfT - brakeHfEnv);
                brakeBroadEnv += (brT > brakeBroadEnv ? guardAtk : guardRel) * (brT - brakeBroadEnv); }
            guardHfEnv += (guardHf > guardHfEnv ? envAtk : guardEnvRel) * (guardHf - guardHfEnv); // Claude merge: envelope ratio, not per-sample
            guardBroadEnv += (guardBroad > guardBroadEnv ? envAtk : guardEnvRel) * (guardBroad - guardBroadEnv);
            const float guardTarget = guardHfEnv / (guardBroadEnv + 0.001f);
            sibPost += (guardTarget > sibPost ? guardAtk : guardRel) * (guardTarget - sibPost);
            // Gap HF tail cut: v16 gap power was 16% presence / 6.9% air
            // / 5.4% fizz vs 2% / 0.3% / 0.1% on loud phrases -- the wash is
            // bright, the voice body is not. In dry-keyed gaps, pull the
            // >6.5 kHz component down on top of the sibilance guard, so
            // tails darken and sink without the expander having to chop
            // word bodies to get p10 down. v18: Amount-proportional via
            // dynScale (same 0.256 depth at Amount 0.40 as v17, 0 at 0).
            const float guardCut = jlimit(0.0f, 0.88f, // v22: cap up so Gap Cleanup 100 can actually reach deeper tail cut
                jlimit(0.0f, 0.60f, jlimit(0.0f, 0.7f, (sibPost - guardThr) * 6.0f) * guardAmt)
                + 0.85f * 0.64f * dynScale * gapAmt * gapSmooth); // v22: gap HF tail cut 0.435->0.544 effective at cleanup 50 (gap air/fizz shares high in v21; x Gap Cleanup)
            for (int c = 0; c < chans; ++c)
            {
                w[c] -= guardCut * (w[c] - postLow[c]); // post-Air HF guard, wet path only
                // v16 soft-clip crest shave before the limiter: rider/auto-level
                // raise loud RMS, this stops the limiter cancelling it on peaks
                // (and adds a little Nettspend-style saturation). Blend 0.35 at
                // Amount 0.4-ish scale; bypass path below is untouched.
                { const float clipBlend = 0.30f * (0.4f + 0.6f * amt); // v17: lower threshold, gentler blend -- peak shave for TP margin, less clip fizz
                  w[c] += clipBlend * (0.82f * std::tanh(w[c] / 0.82f) - w[c]); }
                x[c] = w[c] + bypassMix * (dryAt(c, i) * matchGain - w[c]);
                x[c] = finiteClamp(x[c], -2.0f, 2.0f, 0.0f);
            }
            lim.process(x, chans); // ceiling -2.0 dBFS at the plugin output, hard-clamped in Limiter
            for (int c = 0; c < chans; ++c) { o2 += x[c] * x[c]; outPk = jmax(outPk, std::abs(x[c])); }
            for (int c = 0; c < chans; ++c) buf.setSample(c, i, x[c]);
        }
        {   // Output peak + limiter GR meters: the v9 stems clipped AFTER the
            // plugin (render/fader gain), so the honest in-plugin signals are
            // "output peak is at the ceiling" and "limiter is eating X dB".
            outPeakEnv = jmax(outPk, outPeakEnv * std::exp(-float(n) / float(sr * 1.5)));
            outPeakDb = Decibels::gainToDecibels(jmax(1.0e-4f, outPeakEnv));
            const float gr = jmax(0.0f, -Decibels::gainToDecibels(jmax(0.01f, lim.lastGain))); // v18: uncapped, honest
            grEnv = jmax(gr, grEnv * std::exp(-float(n) / float(sr * 1.5)));
            limGrDb = grEnv;
            // Hold/decay like grEnv: overwriting per block would clear the
            // clamp warning long before the 10 Hz UI timer could read it.
            limClampDb = jmax(Decibels::gainToDecibels(lim.clampPeak),
                              limClampDb.load() * std::exp(-float(n) / float(sr * 1.5f)));
            lim.clampPeak = 1.0f; // excess the clamp caught this block
        }
        if (sounding && ! off)
        {
            outE = outE > 0 ? outE + k * (o2 / double(n * chans) - outE) : o2 / double(n * chans);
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
            // v21 A/B compare: preview replaces the output while playing;
            // stopping returns to his fitted vocal (sequential A/B).
            // Level-matched: reference loud-phrase RMS scaled to his fitted
            // output RMS (outE, still updating from his input above), or to
            // -12 dBFS loud RMS before he has sung. Approximate match.
            const int hear = jlimit(0, 2, refHear.load());
            const AudioBuffer<float>& srcBuf = hear == 1 && iso.getNumSamples() > 0 ? iso
                                             : hear == 2 && isoDry.getNumSamples() > 0 ? isoDry : song;
            const float refRms = refLoudRms[hear].load();
            const float hisRms = outE > 0 ? float(std::sqrt(outE)) : 0.25f;
            const float targetGain = refRms > 1.0e-4f ? jlimit(0.05f, 4.0f, hisRms / refRms) : 0.7f;
            const double step = songRate / sr;
            const float gK = 1.0f - std::exp(-1.0f / float(sr * 0.05));
            for (int i = 0; i < n; ++i)
            {
                int a = int(playPos);
                if (a >= song.getNumSamples() || a >= srcBuf.getNumSamples()) { playing = false; break; }
                previewGainSm += gK * (targetGain - previewGainSm);
                for (int c = 0; c < chans; ++c) buf.setSample(c, i, jlimit(-0.89f, 0.89f, srcBuf.getSample(jmin(c, srcBuf.getNumChannels() - 1), a) * previewGainSm)); // preview cannot clip host
                playPos += step;
            }
        }
    }

    // Region select (Claude plumbing, v20 drag UI): regionStart/regionEnd
    // in seconds, 0/0 = full song (plain file drop / click-clear path).
    // A valid region (>= 8 s after clamping to the loaded length) shapes
    // tone/dynamics/space/sat/cent/sib; key, tempo, echo, width and the
    // clip discount always use the full song. Invalid/short region = full.
    void loadSong(const File& file, float regionStart = 0.0f, float regionEnd = 0.0f)
    {
        if (busy != 0) return;
        busy = 1; isoCancel = false; isoProgress = -1; stopPreview(); // v18: preview stop under playLock
        pool.addJob([this, file, regionStart, regionEnd]
        {
            AudioFormatManager formats;
            formats.registerBasicFormats();
            std::unique_ptr<AudioFormatReader> r(formats.createReaderFor(file));
            Profile p; AudioBuffer<float> b, v, vd; KeyGuess k; float loudRms[3] { 0, 0, 0 }; // v21 compare buffers/levels
            float delaySec = 0.25f, delayConfFit = 0.0f, delayFbFit = 0.0f, tempoBeatMs = 0.0f, tempoPeak = 0.0f; int delaySrcFit = 0; bool tempoOk = false;
            float satFit = 0, centFit = 0, sibFit = 0, clipFit = 0;
            float appliedStart = 0, appliedEnd = 0, durSec = 0; bool regionActive = false;
            bool spleeterOk = false, spleeterCancelled = false; String spleeterNote;
            AudioBuffer<float> spleeterStereo; // v23: stereo solo for preview/export when Spleeter ran
            if (r != nullptr && r->sampleRate >= 8000 && r->sampleRate <= 192000
                && r->numChannels >= 1 && r->lengthInSamples > 8192)
            {
                // Cap by samples as well as seconds: 240 s at 192 kHz is 46M
                // samples and several hundred MB across isolate/song buffers.
                // 16M samples is ~5.5 min at 48 kHz, plenty to fit from.
                int len = (int) jmin(jmin((int64) r->lengthInSamples, (int64) (r->sampleRate * 240)), (int64) 16000000);
                b.setSize(jmin(2, (int) r->numChannels), len);
                r->read(&b, 0, len, 0, true, true);
                for (int c = 0; c < b.getNumChannels(); ++c) // v14: NaN file must not reach sorts/analysis
                    for (int i = 0; i < len; ++i) b.setSample(c, i, finiteClamp(b.getSample(c, i), -4.0f, 4.0f, 0.0f));
                if (b.getNumChannels() > 1)
                {
                    double ll = 0, rr = 0, lr = 0;
                    for (int i = 0; i < len; i += 4) { double a = b.getSample(0, i), c = b.getSample(1, i); ll += a * a; rr += c * c; lr += a * c; }
                    const double corr = (ll > 0 && rr > 0) ? lr / std::sqrt(ll * rr) : 1.0;
                    widthEst = jlimit(0.0f, 1.0f, float(1.0 - corr));
                }
                else widthEst = 0.0f; // mono reference: do not keep the previous song's width
                fftOk = fftPackingOk();
                if (! fftOk.load()) { const ScopedLock sl(lock); error = "FFT check failed - not fitted"; busy = 0; isoProgress = -1; return; } // v18: error under lock like every other write
                // v23: Spleeter beat-remover first (cache, else run the
                // nets); ANY failure falls back to the v22 basic isolate
                // and says so in the status. Basic isolate is computed
                // either way: fallback vocal, hybrid air bands 26-27,
                // and the key/hardness analysis path stays exactly v22.
                const String cacheKey = file.getFullPathName() + "|"
                    + String(file.getSize()) + "|"
                    + String(file.getLastModificationTime().toMilliseconds()) + "|"
                    + String(len) + "|" + String(r->sampleRate, 1);
                std::vector<float> spleeterMono;
                if (cacheKey == spleeterCacheKey && spleeterCacheStereo.getNumSamples() == len
                    && int(spleeterCacheMono.size()) == len)
                {
                    spleeterOk = true; spleeterNote = "Spleeter (cached)";
                    spleeterStereo.makeCopyOf(spleeterCacheStereo);
                    spleeterMono = spleeterCacheMono;
                }
                else
                {
                    isoProgress = 0;
                    auto sep = spleeterSeparate(b, r->sampleRate, &isoProgress, &isoCancel);
                    isoProgress = -1;
                    spleeterOk = sep.ok; spleeterCancelled = sep.cancelled; spleeterNote = sep.note;
                    if (sep.ok)
                    {
                        spleeterStereo = std::move(sep.stereo);
                        spleeterMono = std::move(sep.mono);
                        spleeterCacheKey = cacheKey;
                        spleeterCacheStereo.makeCopyOf(spleeterStereo);
                        spleeterCacheMono = spleeterMono;
                    }
                    else { spleeterCacheKey = {}; spleeterCacheStereo.setSize(0, 0); spleeterCacheMono.clear(); }
                }
                if (spleeterCancelled)
                {
                    const ScopedLock sl(lock);
                    error = "Cancelled - previous fit kept"; busy = 0; return;
                }
                auto vocalBasic = isolate(b, r->sampleRate);
                auto vocal = spleeterOk ? spleeterMono : vocalBasic;
                auto vocalAnalysis = isolate(b, r->sampleRate, true);
                durSec = float(len / r->sampleRate);
                const int64 regStartSamp = jmin((int64) len, (int64) (finiteClamp(regionStart, 0.0f, 240.0f, 0.0f) * r->sampleRate));
                const int64 regEndSamp = jmin((int64) len, (int64) (finiteClamp(regionEnd, 0.0f, 240.0f, 0.0f) * r->sampleRate));
                regionActive = regEndSamp - regStartSamp >= (int64) (8.0 * r->sampleRate); // min 8 s; UI will expand drags to this, plumbing just refuses shorter
                if (regionActive)
                {
                    appliedStart = float(regStartSamp / r->sampleRate);
                    appliedEnd = float(regEndSamp / r->sampleRate);
                    // Tone/dynamics/space from the region slice of the isolate;
                    // echo from the full song (more phrase offsets for the
                    // tail-bump gate), its profile discarded. Key/tempo/width/
                    // clip below already use the full song. Pool thread only.
                    p = analyse(vocal.data() + regStartSamp, int(regEndSamp - regStartSamp), r->sampleRate,
                                nullptr, nullptr, &satFit, &centFit, &sibFit);
                    if (spleeterOk) // v23 hybrid air bands from the basic isolate, same region
                        hybridAirBands(p, analyse(vocalBasic.data() + regStartSamp,
                                                  int(regEndSamp - regStartSamp), r->sampleRate));
                    Profile echoOnly = analyse(vocal.data(), len, r->sampleRate,
                                               &delaySec, &delayConfFit, nullptr, nullptr, nullptr, &delayFbFit, &delaySrcFit);
                    (void) echoOnly;
                }
                else
                {
                    p = analyse(vocal.data(), len, r->sampleRate, &delaySec, &delayConfFit, &satFit, &centFit, &sibFit, &delayFbFit, &delaySrcFit);
                    if (spleeterOk) // v23 hybrid air bands from the basic isolate
                        hybridAirBands(p, analyse(vocalBasic.data(), len, r->sampleRate));
                }
                tempoOk = estimateTempo(b, r->sampleRate, tempoBeatMs, tempoPeak); // full mix, not isolate
                if (delayConfFit == 0.0f && tempoOk && tempoPeak >= 0.35f)
                {
                    // No measured echo: dotted-8th tempo guess, conf capped
                    // 0.35 and scaled by peak strength, labelled in the UI.
                    // Peak < 0.35 keeps 250 ms / conf 0 (no fake evidence).
                    delaySec = jlimit(0.12f, 0.45f, 0.75f * tempoBeatMs / 1000.0f);
                    delayConfFit = 0.0f; // Claude merge: tempo guess sets the time only, adds NO delay level from its confidence (delaySrc==3 still labels it a guess in UI)
                    delaySrcFit = 3;
                }
                { long clipN = 0, totN = 0; // master-clipping discount for the drive estimate
                  for (int c = 0; c < b.getNumChannels(); ++c)
                      for (int i = 0; i < len; i += 2) { ++totN; if (std::abs(b.getSample(c, i)) >= 0.999f) ++clipN; }
                  clipFit = totN > 0 ? float(double(clipN) / double(totN)) : 0.0f; }
                k = findKey(b, r->sampleRate, vocalAnalysis);
                if (spleeterOk && spleeterStereo.getNumSamples() == len)
                    v.makeCopyOf(spleeterStereo); // v23: stereo Spleeter solo (preset width kept)
                else { v.setSize(1, len); v.copyFrom(0, 0, vocal.data(), len); }
                { // v21 compare: dry-ish reference + loud RMS per hear mode (pool thread)
                    std::vector<float> dryMono;
                    if (v.getNumChannels() > 1) // v23: dry-ish per channel from the Spleeter solo
                    {
                        vd.setSize(2, len);
                        dryMono.assign((size_t) len, 0.0f);
                        for (int c = 0; c < 2; ++c)
                        {
                            std::vector<float> ch((size_t) len);
                            for (int i = 0; i < len; ++i) ch[(size_t) i] = v.getSample(c, i);
                            auto dryCh = deprocessRef(ch, r->sampleRate);
                            vd.copyFrom(c, 0, dryCh.data(), len);
                            for (int i = 0; i < len; ++i) dryMono[(size_t) i] += 0.5f * dryCh[(size_t) i];
                        }
                    }
                    else
                    {
                        dryMono = deprocessRef(vocal, r->sampleRate);
                        vd.setSize(1, len); vd.copyFrom(0, 0, dryMono.data(), len);
                    }
                    std::vector<float> mid((size_t) len);
                    for (int i = 0; i < len; ++i)
                        mid[(size_t) i] = b.getNumChannels() > 1 ? 0.5f * (b.getSample(0, i) + b.getSample(1, i)) : b.getSample(0, i);
                    loudRms[0] = loudRmsOf(mid.data(), len, r->sampleRate);
                    loudRms[1] = loudRmsOf(vocal.data(), len, r->sampleRate);
                    loudRms[2] = loudRmsOf(dryMono.data(), len, r->sampleRate);
                }
            }
            {
                const ScopedLock sl(lock);
                if (p.valid)
                {
                    ref = p; songName = file.getFileNameWithoutExtension(); error = {};
                    wave.assign(400, 0.0f);
                    for (int i = 0; i < 400; ++i)
                        wave[(size_t) i] = b.getMagnitude(int((int64) i * b.getNumSamples() / 400), jmax(1, b.getNumSamples() / 400));
                    fitKey = k.key; newKey = -1; fitKeyPublic = k.key; fitKeyAtomic = k.key; // song key display-only until Use song key is pressed
                    fitKey2 = k.second; halvesAgree = k.halvesAgree; conf = k.conf; cents = k.cents; hardness = k.hardness; spaceEst = p.space; delayEst = delaySec; delayConf = delayConfFit; delayFb = delayFbFit; delaySrc = delaySrcFit; tempoMs = (tempoOk && tempoPeak >= 0.35f) ? tempoBeatMs : 0.0f;
                    refSat = satFit; refCent = centFit; refSib = sibFit; refClip = clipFit; suggest = true; dirty = true;
                    isoMode = spleeterOk ? 1 : 0; isoNote = spleeterNote; // v23 honest isolation label
                    songFile = file; regionStartSec = appliedStart; regionEndSec = appliedEnd; songDurSec = durSec;
                }
                else error = regionActive ? "Region too quiet or short - previous fit kept"
                                           : "Couldn't read enough vocal from that file";
            }
            if (p.valid) { const SpinLock::ScopedLockType s(playLock); std::swap(song, b); std::swap(iso, v); std::swap(isoDry, vd); for (int i = 0; i < 3; ++i) refLoudRms[i] = loudRms[i]; songRate = r->sampleRate; playPos = 0; previewGainSm = 0.7f; } // v21 compare buffers swap with the fit
            isoProgress = -1; busy = 0;
        });
    }
    // Region refit entry point for the v20 waveform drag:
    // re-reads the fitted file in the pool job; false = nothing fitted yet
    // or a fit is already running. 0/0 refits the full song.
    bool refitRegion(float startSec, float endSec)
    {
        File f;
        { const ScopedLock sl(lock); f = songFile; }
        if (f == File() || busy != 0) return false;
        loadSong(f, startSec, endSec);
        return true;
    }
    void togglePlay()
    {
        if (busy == 1) { isoCancel = true; return; } // v23: Play ref button is Cancel while pulling the vocal out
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
            float satMine = 0, centMine = 0, sibMine = 0;
            auto p = analyse(take.data(), count, sr, nullptr, nullptr, &satMine, &centMine, &sibMine);
            const ScopedLock sl(lock);
            if (p.valid) { mine = p; mineSat = satMine; mineCent = centMine; mineSib = sibMine; error = {}; suggest = true; dirty = true; folder().createDirectory(); folder().getChildFile("voice.bin").replaceWithData(&p, sizeof(Profile)); }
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
        Profile voice; float vSat = 0, vCent = 0, vSib = 0;
        { const ScopedLock sl(lock); voice = mine; vSat = mineSat.load(); vCent = mineCent.load(); vSib = mineSib.load(); }
        setStateInformation(m.getData(), (int) m.getSize()); // clears preview + rebuilds synchronously (v18)
        { const ScopedLock sl(lock);
          if (voice.valid) { mine = voice; mineSat = vSat; mineCent = vCent; mineSib = vSib; dirty = true; } } // your latest voice wins, estimates included (v19 hardening)
        rebuild(); // v18: EQ/comp must match the restored voice immediately, not at next timer tick
    }
    // v21 Undo fit knobs: snapshot of parameter values taken before a fresh
    // fit or Reset overwrites them. Restores knobs/trims/panel only -- the
    // fitted profile/estimates stay (label says knobs, not whole fit), and
    // beat key/scale are excluded so undo can never move his manual key.
    // Message thread only (timer/editor/reset), no audio-thread access.
    void snapshotParams(bool fromReset = false)
    {
        auto& ps = getParameters();
        for (int i = 0; i < jmin(29, ps.size()); ++i) undoParams[i] = ps[i]->getValue();
        undoRestoreLevel = fromReset; // Claude v21 review: a fresh fit preserves Amount/Vocal Volume, so undoing it must not roll them back; Reset changes them, so undoing Reset restores them
        undoValid = true;
    }
    bool hasUndo() const { return undoValid; }
    void undoFitKnobs()
    {
        if (! undoValid) return;
        auto& ps = getParameters();
        for (int i = 0; i < jmin(29, ps.size()); ++i)
        {
            if (i == 8 || i == 9) continue; // beat key/scale: manual, never restored over
            if (i == 7 || i == 13) continue; // bypass + instance mode: his live A/B state, undo never touches it (Claude v21 review)
            if (! undoRestoreLevel && (i == 0 || i == 5)) continue; // Amount/Vocal Volume: only restored when undoing Reset
            ps[i]->setValueNotifyingHost(jlimit(0.0f, 1.0f, undoParams[i]));
        }
        dirty = true; // EQ/comp rebuild on next timer tick
    }
    void exportPreset(const File& f) // v21: same state blob as Save, to a chosen file
    {
        MemoryBlock m;
        getStateInformation(m);
        f.replaceWithData(m.getData(), m.getSize());
    }
    // v22: export the isolated reference vocal to a WAV file. dry=false is
    // the vocal solo as printed in the reference (its preset ON; v23
    // Spleeter beat-remover stereo when it ran, else basic isolation with
    // some beat leak); dry=true is the approximate dry-ish
    // de-processed version (baked reverb/tune cannot truly be removed).
    // Copies under playLock, writes on the pool thread. False = no fit yet.
    bool exportRefVocal(const File& f, bool dry)
    {
        AudioBuffer<float> copy; double rate = 44100;
        { const SpinLock::ScopedLockType pl(playLock);
          const AudioBuffer<float>& src = dry ? isoDry : iso;
          if (src.getNumSamples() <= 0) return false;
          copy.makeCopyOf(src); rate = songRate; }
        pool.addJob([copy, rate, f]
        {
            WavAudioFormat wav;
            if (f.existsAsFile()) f.deleteFile(); // Claude v22: JUCE opens at file end, truncate() alone appends after old audio on overwrite
            std::unique_ptr<FileOutputStream> os(f.createOutputStream());
            if (os == nullptr) return;
            std::unique_ptr<AudioFormatWriter> w(wav.createWriterFor(os.get(), rate, (unsigned int) jmax(1, copy.getNumChannels()), 24, {}, 0));
            if (w != nullptr) { os.release(); w->writeFromAudioSampleBuffer(copy, 0, copy.getNumSamples()); } // writer owns stream; on failure os frees it (Claude v22 leak fix)
        });
        return true;
    }
    bool hasRefVocal() { const SpinLock::ScopedLockType pl(playLock); return iso.getNumSamples() > 0; }
    float suggestedStrength() const
    {
        // Analysis s.6: 0.55+0.45*hardness left 22% of every error uncorrected at
        // hardness 0.5 and Built-in measured ~29 cents flat. Hard-character
        // references now fit near-full strength; soft ones stay soft.
        // Calibrated mapping (v11-hardness): Nettspend h~0.95 -> Tune 0.98,
        // Retune-4 stems h~0.83 -> 0.92, raw h~0.05 -> 0.57.
        const float h = hardness.load(); return h >= 0.80f ? 1.0f : jlimit(0.60f, 1.0f, 0.60f + 0.45f * h); // v17: full-strength snap from h>=0.80 (Shayan: autotune not hard enough)
    }
    int suggestedRetune() const
    {
        // v11: 30-26h suggested Retune 21 for Nettspend, far softer than the
        // reference character. Hard underground tuning lives at Retune 0-8.
        return jlimit(0, 16, roundToInt(16.0f - 16.0f * hardness.load())); // v17: Nettspend h~0.95 -> 1 (Retune 0 measured closest), Retune-4 character h~0.83 -> 3, raw -> 15
    }
    // Brightness gap in dB: mean (ref-mine) over 2-12 kHz minus mean over 300-1000 Hz,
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
            else if (hz >= 300.0f && hz < 1000.0f) { lo += d; ++ln; } // body, not mud: 120-300 Hz in the isolate is mostly centred beat (analysis s.4)
        }
        return (hn > 0 && ln > 0) ? float(hi / hn - lo / ln) : 0.0f;
    }
    // Harshness budget (analysis s.2/s.8): v9 still measured 3-7 kHz hot and
    // 7-16 kHz hot vs the vocal estimate, so Air is a small remainder only:
    // cap 0.25, gentler formula. The post-Air HF guard is the other half.
    float fitAirLocked() const { const float g = brightnessGapLocked(); return g <= 0.0f ? 0.0f : jlimit(0.0f, 0.52f, 0.055f * g - 0.30f) /* v22+Claude steeper threshold map ~0.49 vs ~0.46 */; } // v22: brightGap measured ~14.3/13.9, so v21 slope still capped both fits at Air 0.55; 0.034 lands ~0.49 vs ~0.47 (divergence passes, DSP x1.13 holds loud air)
    // One coherent set of fit defaults, used by BOTH a fresh fit and Reset to fit so they
    // can never diverge again (v7 reset Air to 0 / De-ess 0.5 regardless of the song).
    // Estimates are capped for on-top use over the intact usual chain, but in
    // audible ranges: v9's fitted space/width scaled into inaudibility.
    // Caller must hold lock. Never touches the beat key. Fresh fit (v18 P0)
    // preserves the user's Amount and Vocal Volume and sets Pro 11 mode
    // (the default/no-double-tune mode); Reset to fit restores the reference
    // Amount 0.40 / Vocal Volume +1.5 and preserves the tuning mode.
    void applyFitDefaultsLocked(bool freshFit = false)
    {
        // v14 fresh-fit/Reset coherence: panel state from a previous preset
        // (Auto Key On, Mix 50, Formant...) must not contaminate a new fit and
        // then autosave into it. Mode (Lead/Double/Adlib instance role) and
        // beat key are deliberately preserved.
        if (freshFit) tuneMode->setValueNotifyingHost(tuneMode->convertTo0to1(1.0f)); // Pro 11 default; v21 trims preserved (user taste, like Amount/Vocal Volume)
        else { set(amount, 0.40f); set(gainDb, 1.5f);
               set(brightness, 0.0f); set(gapCleanup, 50.0f); set(widthTrim, 0.0f); set(echoTrim, 0.0f); set(punch, 0.0f); } // Reset to fit = neutral trims
        { // v19 fitted formant (audit miss 5): spectral-envelope centroid ratio,
          // clamped 85-115, neutral when either estimate is missing. Built-in
          // grain scale uses it; Pro 11 panel shows it as a suggestion only.
            float formFit = 100.0f;
            const float refC = ref.valid ? detrendedCentroid(ref) : 0.0f;   // v22: recompute from profiles so old states are like-for-like
            const float mineC = mine.valid ? detrendedCentroid(mine) : 0.0f;
            if (refC > 100.0f && mineC > 100.0f)
                formFit = jlimit(90.0f, 110.0f, 100.0f * std::pow(refC / mineC, 0.65f)) /* Claude v22: 1.20 clamps both if his centroid <=984Hz */; // v22: detrended centroid, steeper exponent on a cleaner estimate, tighter clamp so a contaminated envelope cannot chipmunk him
            set(formant, formFit);
        }
        set(flexTune, 0.0f); set(humanize, 0.0f); set(vibrato, 0.0f);
        set(tracking, 50.0f); set(tuneMix, 100.0f);
        voiceType->setValueNotifyingHost(voiceType->convertTo0to1(1.0f));
        autoKey->setValueNotifyingHost(0.0f); tuneOn->setValueNotifyingHost(1.0f); bypass->setValueNotifyingHost(0.0f);
        const float gap = brightnessGapLocked();
        brightGap = gap;
        const float airFit = fitAirLocked();
        set(air, airFit);
        // Brighter fit = more sibilance risk = more de-ess (v9 did the opposite).
        // Floor stays real so fitted Air can never run unguarded.
        { const float sibDelta = (refSib.load() > 0.0f && mineSib.load() > 0.0f) ? refSib.load() - mineSib.load() : 0.0f; // missing estimate = neutral, not a delta vs 0
          set(deess, jlimit(0.45f, 0.80f, 0.43f - 3.5f * sibDelta + 0.65f * airFit)); } // v22: base/air rebalanced for the uncapped Air knob (same ~0.75 operating point, air difference now separates De-ess a little); floor 0.45, cap 0.80
        set(strength, suggestedStrength());
        set(retuneSpeed, float(suggestedRetune())); // panel + Built-in retune follow the reference hardness
        // Delay amount follows echo evidence (delayConf) and space, in an
        // audible range now that repeats are filtered/ducked/capped.
        // v13: delay amount follows echo EVIDENCE. The old 0.08 floor invented
        // audible delay on references with no echo at all; with no evidence it
        // now fits near-dry, with strong evidence up to the same 0.22 cap.
        set(delayAmt, jlimit(0.01f, 0.16f, 0.005f + 0.055f * spaceEst.load() + 0.14f * delayConf.load())); // v22: space slope up on the unsaturated tail-level space (tempo-guess echo adds no level, per Claude; space difference separates Delay)
        set(width, jlimit(0.06f, 0.34f, 0.06f + 0.42f * widthEst.load())); // v22: Width slope up (widthEst 0.19 vs 0.27 -> Width ~0.14 vs ~0.17); side/mid target -18..-14 still the guard
        if (ref.valid)
        {
            set(reverbAmt, jlimit(0.03f, 0.17f, 0.03f + 0.115f * ref.space)); // v22: tail-level space ~0.94 vs ~1.14 -> Reverb ~0.14 vs ~0.16 (v21 both capped 0.17); parallel send, dry stays 1.0
            // Crest is a weak distortion proxy (a loud mastered beat leaks in and
            // lowers it), so the drive estimate is bounded tighter than v8.
            { // v19 drive estimate (audit miss 4): saturation flatness delta vs his
              // voice + crest term discounted by reference master clipping, so a
              // clipped master (Function) no longer maxes drive and a dynamic
              // saturated vocal (Nettspend) no longer reads zero.
                const float crestDrive = jlimit(0.0f, 0.28f, (13.0f - ref.crest) / 13.0f)
                                         * (1.0f - jlimit(0.0f, 0.7f, refClip.load() * 8.0f));
                const float satDrive = (refSat.load() > 0.0f && mineSat.load() > 0.0f) ? jmax(0.0f, refSat.load() - mineSat.load()) : 0.0f; // v19 hardening: missing voice estimate must not read as a clean voice
                set(driveAmt, jlimit(0.0f, 0.42f, 0.02f + 0.35f * satDrive + 0.55f * crestDrive)); // v22: flatness follows tone more than saturation (Claude), weight 0.80->0.35; crest slope /20->/13 carries divergence (sim crest 10.3 vs 9.3)
            }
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
        snapshotParams(true); // v21: Undo fit knobs can revert this Reset
        // Reset restores reference Amount 0.40 / Vocal Volume +1.5 (the
        // acceptance operating point); a fresh fit preserves both instead.
        applyFitDefaultsLocked(false); // never touches beat key or tuning mode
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
        o.writeInt(0x56460012); // v21: 29 params (24 + 5 appended trims); v20 (0x56460011) and older still load below
        for (auto* p : getParameters()) o.writeFloat(p->getValue());
        o.write(&ref, sizeof(Profile)); o.write(&mine, sizeof(Profile));
        o.writeString(songName);
        o.writeInt(fitKey); o.writeFloat(conf); o.writeFloat(cents); o.writeFloat(hardness); o.writeFloat(widthEst); o.writeFloat(spaceEst); o.writeFloat(delayEst); o.writeInt(fitKey2.load()); o.writeBool(halvesAgree.load()); o.writeFloat(brightnessGapLocked()); o.writeFloat(delayConf.load());
        o.writeFloat(refSat.load()); o.writeFloat(mineSat.load()); o.writeFloat(refCent.load()); o.writeFloat(mineCent.load()); o.writeFloat(refSib.load()); o.writeFloat(mineSib.load()); o.writeFloat(refClip.load()); // v19 trailing estimates
        o.writeFloat(delayFb.load()); o.writeFloat(tempoMs.load()); o.writeInt(delaySrc.load()); // echo-fix trailing fields, neutral 0; older builds ignore them
        o.writeFloat(regionStartSec.load()); o.writeFloat(regionEndSec.load()); // region trailing fields, 0/0 = full song; older builds ignore them
    }
    void setStateInformation(const void* data, int size) override
    {
        MemoryInputStream in(data, (size_t) size, false);
        const int magic = size >= 4 ? in.readInt() : 0;
        const int count_ = magic == 0x56460012 ? 29 : magic == 0x56460011 ? 24 : (magic >= 0x56460004 && magic <= 0x56460010) ? 15 : magic == 0x56460003 ? 14 : magic == 0x56460002 ? 10 : 0; // v21 appended trims reset to neutral defaults on old states (loop below)
        if (count_ == 0 || size < int(4 + count_ * 4 + 2 * sizeof(Profile)) || size > 1024 * 1024) return;
        for (int i = 0; i < count_; ++i)
        {
            const float v = in.readFloat();
            getParameters()[i]->setValueNotifyingHost(std::isfinite(v) ? jlimit(0.0f, 1.0f, v)
                                                                       : getParameters()[i]->getDefaultValue());
        }
        // v13 old-state panel defaults: parameters appended after the saved
        // state's version (panel controls in v2-v10 states; strength/de-ess/
        // air/mode/tuneMode in v2, tuneMode in v3) must reset to their
        // defaults, not inherit whatever the previous preset/project left in
        // this instance -- e.g. an old preset must never inherit Auto Key On
        // or Retune 0. State magic/format unchanged (0x56460011, 24 params),
        // so v12 and v13 load each other's states and v2-v12 still load.
        for (int i = count_; i < getParameters().size(); ++i)
            getParameters()[i]->setValueNotifyingHost(getParameters()[i]->getDefaultValue());
        { const ScopedLock sl(lock);
        Profile r, v;
        in.read(&r, sizeof(Profile)); in.read(&v, sizeof(Profile));
        sanitizeProfile(r); sanitizeProfile(v);
        ref = r;
        if (v.valid) mine = v;
        songName = in.readString();
        if (magic >= 0x56460003) { fitKey = jlimit(-1, 23, in.readInt()); conf = finiteClamp(in.readFloat(), 0.0f, 1.0f, 0.0f); cents = finiteClamp(in.readFloat(), -10.0f, 10.0f, 0.0f); } // v13: clamp at load, matching the applied +-10c limit
        else fitKey = -1;
        if (magic >= 0x56460004 && in.getNumBytesRemaining() >= 12) { hardness = finiteClamp(in.readFloat(), 0.0f, 1.0f, 0.5f); widthEst = finiteClamp(in.readFloat(), 0.0f, 1.0f, 0.2f); spaceEst = finiteClamp(in.readFloat(), 0.0f, 1.25f, 0.5f); } // v21 unclamped space
        if (magic >= 0x56460006 && in.getNumBytesRemaining() >= 4) delayEst = finiteClamp(in.readFloat(), 0.09f, 0.45f, 0.25f); // Claude: load clamp must not lengthen a saved measured 90-115 ms echo back to 120 ms
        fitKeyPublic = fitKey; fitKeyAtomic = fitKey;
        if (magic >= 0x56460007 && in.getNumBytesRemaining() >= 5) { fitKey2 = jlimit(-1, 23, in.readInt()); halvesAgree = in.readBool(); }
        else { fitKey2 = -1; halvesAgree = false; } // old states: gate stays closed, manual key wins
        // v8 trailing field; older states recompute it from the profiles. Loading a state
        // never rewrites Amount/Air/De-ess to the new defaults -- presets stay as saved
        // until the user presses Reset to fit.
        if (magic >= 0x56460008 && in.getNumBytesRemaining() >= 4) brightGap = finiteClamp(in.readFloat(), -20.0f, 20.0f, 0.0f);
        else brightGap = brightnessGapLocked();
        // v10 trailing field; older states have no echo evidence, so fitted delay
        // falls back to the space-only term until the song is refitted.
        if (magic >= 0x56460010 && in.getNumBytesRemaining() >= 4) delayConf = finiteClamp(in.readFloat(), 0.0f, 1.0f, 0.0f);
        else delayConf = 0.0f;
        const bool haveV19Estimates = magic >= 0x56460011 && in.getNumBytesRemaining() >= 28; // v21 magic included
        if (haveV19Estimates) // v19 trailing estimates
        { refSat = finiteClamp(in.readFloat(), 0.0f, 1.0f, 0.0f);
          const float ms = finiteClamp(in.readFloat(), 0.0f, 1.0f, 0.0f);
          refCent = finiteClamp(in.readFloat(), 0.0f, 8000.0f, 0.0f);
          const float mc = finiteClamp(in.readFloat(), 0.0f, 8000.0f, 0.0f);
          refSib = finiteClamp(in.readFloat(), 0.0f, 1.0f, 0.0f);
          const float mb = finiteClamp(in.readFloat(), 0.0f, 1.0f, 0.0f);
          refClip = finiteClamp(in.readFloat(), 0.0f, 1.0f, 0.0f);
          if (v.valid) { mineSat = ms; mineCent = mc; mineSib = mb; } } // else kept voice keeps its own estimates
        else { refSat = refCent = refSib = refClip = 0.0f; // v19 hardening: old state = neutral, never the previous song's estimates
               if (v.valid) mineSat = mineCent = mineSib = 0.0f; }
        // Echo-fix trailing fields, only after the v19 estimates they follow;
        // old states load neutral (space-derived feedback, no tempo guess).
        // Note: a pre-fix saved delayConf is preserved as saved -- refit the
        // song to clear any false echo evidence it may carry.
        const bool haveEchoFields = haveV19Estimates && in.getNumBytesRemaining() >= 12;
        if (haveEchoFields)
        { delayFb = finiteClamp(in.readFloat(), 0.0f, 0.55f, 0.0f);
          tempoMs = finiteClamp(in.readFloat(), 0.0f, 1000.0f, 0.0f);
          delaySrc = jlimit(0, 3, in.readInt()); }
        else { delayFb = 0.0f; tempoMs = 0.0f; delaySrc = 0; }
        // Region trailing fields, only after the echo fields they follow;
        // old states load 0/0 (full song). A loaded region is informational
        // only: state load clears the preview song below, and the region is
        // never auto-applied to a later file drop (different song, wrong
        // seconds) -- only an explicit refitRegion() applies one.
        if (haveEchoFields && in.getNumBytesRemaining() >= 8)
        { regionStartSec = finiteClamp(in.readFloat(), 0.0f, 240.0f, 0.0f);
          regionEndSec = finiteClamp(in.readFloat(), 0.0f, 240.0f, 0.0f);
          if (regionEndSec.load() - regionStartSec.load() < 8.0f) regionStartSec = regionEndSec = 0.0f; }
        else regionStartSec = regionEndSec = 0.0f;
        songDurSec = 0.0f; songFile = File();
        if (magic < 0x56460004 && ! tuneOn->get()) tuneMode->setValueNotifyingHost(tuneMode->convertTo0to1(2.0f)); // migrate old Tuning Off
        suggest = false; dirty = true; error = {};
        // v18 P0: a loaded state must not keep previewing the previous song
        // under the loaded song's name.
        { const SpinLock::ScopedLockType pl(playLock); playing = false; song.setSize(0, 0); iso.setSize(0, 0); isoDry.setSize(0, 0); wave.clear(); } // v21: dry-ish buffer clears with the preview
        isoMode = 0; isoNote = {}; // v23: loaded state has no live isolation; refit to run Spleeter
        if (busy == 0) { spleeterCacheKey = {}; spleeterCacheStereo.setSize(0, 0); spleeterCacheMono.clear(); }
        }
        rebuild(); // v18 P0: synchronous -- first block after load must not run the previous fit's EQ/comp
    }

    AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const String getName() const override { return "VoiceFit"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 4.0; }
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
                v = tuneBuf.getSample(0, int(t & RING_MASK));
                if (chans > 1) v = 0.5f * (v + tuneBuf.getSample(1, int(t & RING_MASK)));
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
        // Voice Type sets the pitch search range, Tracking the confidence
        // gates (panel controls, v11). Defaults Alto/Tenor + 50 reproduce v10.
        const int vt = voiceType->getIndex();
        const float fHi = vt == 0 ? 900.0f : vt == 2 ? 500.0f : vt == 3 ? 1200.0f : 700.0f;
        const float fLo = vt == 0 ? 150.0f : vt == 2 ? 50.0f : vt == 3 ? 40.0f : 70.0f;
        const int lo = jmax(2, int(sr / fHi)), hi = jmin(1024, int(sr / fLo));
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
            for (int t = lo + 1; t < lag; ++t) // Claude merge 2027-01-01: local peak only -- first point above 92% was often the side of the best peak, reading 41c (harmonic) to 117c (sine) sharp in Claude's replica; fixed 1-8c. Pro 11 mode untouched.
                if (acv[t] > best * 0.92f && acv[t] >= acv[t - 1] && acv[t] >= acv[t + 1]) { lag = t; best = acv[t]; break; } // octave guard
        const int idx = int((frameTime / 256) & 127);
        frameTimes[idx] = frameTime;
        frameConf[idx] = best;
        // Confidence hysteresis: enter voiced strict (protects onsets/consonants),
        // stay voiced through confidence dips when the period agrees. Replica:
        // voiced continuity +3pp, deviation unchanged. (Parabolic period
        // interpolation measured worse offline; integer period stays.)
        const bool enter = best >= 0.80f - 0.0024f * tracking->get(); // Tracking 50 -> 0.68 as v10
        // Stay-voiced may bridge a gap of up to 6 frames (~35 ms: a consonant
        // dip inside a held note) if the period still agrees with the last
        // voiced one; v9 forgot the period after a single unvoiced frame and
        // then demanded the strict enter threshold mid-note.
        const float refPeriod = prevPeriod > 0 ? prevPeriod : (unvoicedRun <= 8 ? lastVoicedPeriod : 0.0f); // v17: ~46 ms bridge
        const bool stay = refPeriod > 0 && best >= 0.64f - 0.0024f * tracking->get() // v17: stay voiced through deeper consonant dips (period agreement still required)
                       && std::abs(float(lag) - refPeriod) <= 0.08f * refPeriod;
        framePeriod[idx] = ((enter || stay) && lag > 0 && rms >= 0.0025f) ? float(lag) : 0.0f;
        prevPeriod = framePeriod[idx];
        if (framePeriod[idx] > 0) { lastVoicedPeriod = framePeriod[idx]; unvoicedRun = 0; }
        else if (unvoicedRun < 1000) ++unvoicedRun;
        voiceConf = best;
    }

    // Centred-median period at a timeline position, plus tuning ratio toward the scale.
    // Claude merge: guarded centred median-3 (less lag on real note moves,
    // which is where Built-in measured 14-16c / step jumps) with the proven
    // centred median-5 as fallback whenever the centre-3 frames disagree or
    // are incomplete -- median-5 alone measured 9c, causal median 32c, so a
    // blind median-3 swap was not taken. Held note: a new adjacent scale
    // note must stay ripe for 13 ms before it replaces the held note (v18:
    // 30 ms lagged fast runs; correction is reduced while ripening, below)
    // (spurious 1-2 semitone flips were 16-19% >50c steps vs Pro 11 9-10%);
    // first note and >2-semitone jumps seed immediately. Unvoiced grains
    // bypass tuning but only reset the held note after 80 ms, so a consonant
    // dip inside a held note no longer forgets it.
    float periodAt(double pos, float* ratioOut = nullptr)
    {
        const int64 frame = int64(pos) / 256;
        float vals[5], cvals[3]; int count = 0, ccount = 0;
        float centre = 0;
        for (int64 fr = frame - 2; fr <= frame + 2; ++fr)
        {
            if (fr < 0) continue;
            const int idx = int(fr & 127);
            if (frameTimes[idx] != fr * 256) continue;
            if (fr == frame) centre = framePeriod[idx];
            if (framePeriod[idx] > 0)
            {
                vals[count++] = framePeriod[idx];
                if (fr >= frame - 1 && fr <= frame + 1) cvals[ccount++] = framePeriod[idx];
            }
        }
        auto unvoiced = [&]() -> float
        {
            if (ratioOut != nullptr)
            {
                *ratioOut = 1.0f; // dry grain either way
                if (pos < lastVoicedPos || pos - lastVoicedPos > sr * 0.08) // 80 ms unvoiced reset (pos< = transport loop/restart)
                { lastSnapped = candSnapped = -999; candSincePos = -1.0; smoothLogRatio = 0; }
            }
            return 0.0f;
        };
        if (count < 2) return unvoiced();
        std::sort(vals, vals + count);
        if (count == 2 && vals[1] > vals[0] * 1.06f) return unvoiced(); // two stray frames must not invent a pitch
        float period = (count % 2 == 1) ? vals[count / 2]
                                        : 0.5f * (vals[count / 2 - 1] + vals[count / 2]);
        if (ccount == 3)
        {
            std::sort(cvals, cvals + 3);
            if (cvals[2] <= cvals[0] * 1.06f) period = cvals[1]; // median-3, frames agree within ~100c
        }
        if (ratioOut != nullptr) lastVoicedPos = pos;
        // v13 detector-lag trim: the centred 5-frame median lags note moves
        // by ~2 hops. When the centre frame is voiced and agrees with the
        // median within 3%, blend toward it (bounded: at most 1.5% period
        // shift, ~26 cents worst case, typically far less). The median still
        // rejects stray frames; PSOLA_LAT is unchanged because the centred
        // median is what measured 9c vs 32c causal offline.
        if (centre > 0 && std::abs(centre - period) <= 0.03f * period)
            period = 0.5f * (centre + period);
        // v19 octave/harmonic fold guard: a period ~2x or ~0.5x the last
        // voiced period (F0 p75 jumped to ~195 Hz on harmonic locks) folds
        // back when the centre frame does not independently support the jump.
        if (lastSynthPeriod > 0 && ratioOut != nullptr) // v19 hardening: was lastVoicedPeriod, which detectFrame (ahead of synthesis) also writes -- guard compared against the future and periodAt corrupted the detector bridge
        {
            if (std::abs(period - 2.0f * lastSynthPeriod) <= 0.06f * period
                && ! (centre > 0 && std::abs(centre - period) <= 0.03f * period))
                period *= 0.5f;
            else if (std::abs(period - 0.5f * lastSynthPeriod) <= 0.06f * lastSynthPeriod
                     && ! (centre > 0 && std::abs(centre - period) <= 0.03f * period))
                period *= 2.0f;
        }
        if (ratioOut != nullptr && period > 0) lastSynthPeriod = period;
        if (ratioOut != nullptr)
        {
            // Applied tuning offset clamped to +-10 cents whatever the fit/state
            // holds: the estimate comes from spectral peaks of a beat-contaminated
            // isolate, and a -30c estimate flattens every note by exactly the
            // measured -29c (analysis s.6). Real song tuning offsets are small.
            const float note = 69.0f + 12.0f * std::log2(float(sr / period) / 440.0f)
                             - jlimit(-10.0f, 10.0f, cents.load()) / 100.0f;
            // Auto Key (Built-in): only a gated song-key guess may stand in
            // for the beat key, and only while the toggle is on.
            const bool useAuto = autoKey->get() && keyGate() && fitKeyAtomic.load() >= 0;
            const int keyIdx = useAuto ? fitKeyAtomic.load() % 12 : key->getIndex();
            const int sc = useAuto ? fitKeyAtomic.load() / 12 : scale->getIndex();
            const int mask = sc == 0 ? 0xAB5 : sc == 1 ? 0x5AD : 0xFFF;
            int snapped = roundToInt(note); float dist = 100;
            for (int m = int(note) - 2; m <= int(note) + 3; ++m)
                if ((mask >> ((m - keyIdx + 120) % 12) & 1) != 0 && std::abs(m - note) < dist)
                {
                    dist = std::abs(m - note);
                    snapped = m;
                }
            // Note hysteresis: keep the previous scale note unless the new one is
            // clearly closer or a real jump (>2 semitones). 7 cents of hysteresis
            // left a permanent flat residue at hard strength; scale it down as
            // strength rises (3 cents at full strength).
            const float hyst = 0.006f + 0.014f * (1.0f - strength->get()) + 0.0006f * flexTune->get(); // v17: 0.6c at full strength, less flat residue; Flex loosens the snap
            if (lastSnapped > -900 && snapped != lastSnapped && std::abs(snapped - lastSnapped) <= 2
                && std::abs(note - float(lastSnapped)) < dist + hyst)
            {
                snapped = lastSnapped;
                dist = std::abs(note - float(snapped));
            }
            // Held-note ripe gate (see header): adjacent candidate must
            // persist 13 ms (v18, was 30); first/>2-semitone seeds
            // immediately. While a candidate ripens the held note stays the
            // nominal target but correction toward it is reduced (below),
            // so a real note move is not pulled fully back to the old note
            // for the whole ripe window.
            bool ripening = false;
            if (lastSnapped > -900 && snapped != lastSnapped && std::abs(snapped - lastSnapped) <= 2)
            {
                if (candSnapped != snapped) { candSnapped = snapped; candSincePos = pos; snapped = lastSnapped; ripening = true; }
                else if (pos < candSincePos) { candSincePos = pos; snapped = lastSnapped; ripening = true; } // transport loop: restart ripe timer
                else if (pos - candSincePos >= sr * 0.013) candSnapped = -999; // ripe: accept below
                else { snapped = lastSnapped; ripening = true; }
            }
            else candSnapped = -999;
            dist = std::abs(note - float(snapped));
            lastSnapped = snapped;
            // Correction fade: 4-12 cents at soft strength, 0-4 cents at hard
            // strength (the old fixed deadband left sustained notes flat).
            // Correction clamped to 1.5 semitones so a stray period estimate
            // cannot yank the grain.
            const float corr = jlimit(-1.5f, 1.5f, float(snapped) - note) * (ripening ? 0.35f : 1.0f); // v18: reduced pull to old note while candidate ripens
            const float fadeLo = 0.004f * (1.0f - strength->get()) + 0.0008f * flexTune->get(); // v19: residual deadband halved (audit miss 7)
            const float fade = jlimit(0.0f, 1.0f, (dist - fadeLo) / (0.006f + 0.014f * (1.0f - strength->get()))); // v19: full correction sooner, less flat residue
            // Smooth the correction in the log domain across synthesis grains:
            // grain spacing (period/ratio) otherwise jumps step-wise at note
            // transitions. Hard strength still lands in ~2-3 grains (~15 ms),
            // soft strength glides. Only synthesis calls (ratioOut) update it.
            // Humanize/Vibrato hold back correction (sustained-note character
            // survives); Retune Speed sets how fast correction lands:
            // 0 = instant snap, 4 = hard, 20+ = glide.
            const float holdBack = 1.0f - 0.003f * humanize->get() - 0.004f * vibrato->get();
            const float targetLog = strength->get() * jlimit(0.2f, 1.0f, holdBack) * corr * fade / 12.0f;
            const float k = jlimit(0.12f, 1.0f, (1.0f - retuneSpeed->get() / 48.0f) * (0.60f + 0.40f * strength->get())); // v17: faster landing at every Retune setting
            // Claude merge: at hardest settings land straight on the note,
            // no log-domain glide smearing the snap.
            if (strength->get() >= 0.92f && retuneSpeed->get() <= 6.0f && flexTune->get() <= 1.0f) // v17: straight-to-target across the hard range Shayan actually uses
                smoothLogRatio = targetLog;
            else
                smoothLogRatio += k * (targetLog - smoothLogRatio);
            *ratioOut = std::pow(2.0f, smoothLogRatio);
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
                snapshotParams(); // v21: Undo fit knobs can revert this fit's knob changes
                applyFitDefaultsLocked(true); // fresh fit: preserve Amount/Vocal Volume, set Pro 11 (v18 P0)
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
        // EQ guardrails, revised from the v9 measurements (analysis s.2/s.4/s.9.2):
        // mud is cut-only with the bias inside the cap, body is protected,
        // clarity may lift, presence/air are capped with NO floors (the old
        // floors forced brightness onto an already-bright chain), and the match
        // is re-centred on the vocal core so a beat-contaminated profile cannot
        // invert mud vs body. EQ Amount follows sqrt(Amount): 0.5 -> 71%.
        const float eqAmt = std::sqrt(jlimit(0.0f, 1.0f, lastAmount));
        // Harshness guard: presence/air boost may not overshoot the reference.
        // Caps are the measured gap (vs 400 Hz-2 kHz) + a small margin,
        // hard-capped 2.5/3 dB pre-Amount, with no floors.
        float presCap = 0.5f, airCap = 5.5f; // v19 fitted ceiling 1.2 (below); unfitted stays 0.5
        if (ready)
        {
            double pres = 0, airB = 0, mid = 0; int pn = 0, an = 0, mn = 0;
            for (int b = 0; b < bands; ++b)
            {
                const float hz = bandHz(b), d = ref.db[b] - mine.db[b];
                if (hz >= 2000.0f && hz < 7000.0f) { pres += d; ++pn; }
                else if (hz >= 7000.0f && hz <= 14000.0f) { airB += d; ++an; }
                else if (hz >= 400.0f && hz < 2000.0f) { mid += d; ++mn; }
            }
            brightGap = brightnessGapLocked();
            // Presence cap 2.5 dB / air cap 3 dB pre-Amount (analysis s.9.2):
            // v9 measured 3-7 kHz ~2.6 dB hot and 7-16 kHz ~2.1 dB hot vs the
            // vocal estimate even under the old 4.5/5 dB caps.
            if (pn > 0 && mn > 0) presCap = jlimit(0.2f, 1.15f, float(pres / pn - mid / mn) + 0.15f); // v21: static presence ceiling back down (v20 loud presence overshot); dynamic layer remains the main lever
            if (an > 0 && mn > 0) airCap = jlimit(0.5f, 4.2f, float(airB / an - mid / mn) + 1.6f); // v21: static air ceiling back down (v20 air overshot), still gap-fitted
        }
        // Caps are the guardrail invariants (pre-Amount dB). Mud upper bounds
        // are NEGATIVE on purpose: the old code subtracted a mud bias and then
        // clamped to 0, so a contaminated profile asking for +5 dB of mud got
        // exactly 0 -- no cut at all -- while presence floors forced +0.5/+1 dB
        // on an already-bright chain. That pair is the measured mud/body
        // inversion (analysis s.2/s.4). Now: mud is always cut a little, body
        // is protected, clarity may lift, presence/air have NO floors.
        const float bgFit = ready ? brightGap.load() : 0.0f; // v20: EQ caps fitted by brightness gap (fixed caps made both fits cap-bound identical)
        const float mudCap = jlimit(-6.2f, -4.4f, -5.2f - 0.18f * (bgFit - 6.5f)); // v21: EQ caps fitted steeper by brightness gap (divergence)
        const float shCap = jlimit(-4.2f, -2.4f, -3.2f - 0.18f * (bgFit - 6.5f));
        const float clarCap = jlimit(1.4f, 3.1f, 2.2f + 0.18f * (bgFit - 6.5f));
        auto clampGainDb = [presCap, airCap, mudCap, shCap, clarCap](float hz, float g)
        {
            // v13 mud regression trim: upper bounds 0.5 dB deeper (pre-Amount,
            // ~0.35 dB at Amount 0.5). v11 still measured muddier than the
            // usual chain; Amount down remains the escape for a thin voice.
            if (hz < 120.0f)  return jlimit(-8.0f, -1.5f, g);  // sub/leak: cut only
            if (hz < 300.0f)  return jlimit(-8.0f, mudCap, g); // v20 mud cap fitted by brightness gap (brighter ref = deeper forced cut); bias built into the cap
            if (hz < 500.0f)  return jlimit(-6.0f, shCap, g); // v20 shoulder cap fitted by brightness gap; body still protected above 500 Hz
            if (hz < 1000.0f) return jlimit(-0.5f, 3.0f, g); // v16 body floor raised (body was passing 25.3, keep it)   // body: protect it
            if (hz < 3000.0f) return jlimit(-3.0f, clarCap, g); // v20 clarity cap fitted by brightness gap; presence/air still need share room
            if (hz < 7000.0f) return jlimit(-3.0f, presCap, g);// presence: capped, no floor
            if (hz < 10000.0f) return jlimit(-3.0f, airCap, g); // 7-10k air may lift
            return jlimit(-8.0f, -1.5f, g);                      // v17: 10k+ cut at least 1.5 dB, fizz 0.81 vs <=0.7
        };
        float gain[bands] {};
        if (ready)
        {
            // Re-centre the match on the vocal core (300 Hz-3 kHz). Profiles are
            // mean-normalised over ALL bands, so a mud-contaminated reference
            // (mud 48.9%) depresses every other band and the match then reads
            // body/presence as needing less and mud as needing more. Shape
            // relative to the core is the trustworthy part; mud itself is
            // excluded from the target and handled by the cut-only caps above.
            double coreSum = 0; int coreN = 0;
            for (int b = 0; b < bands; ++b)
                if (bandHz(b) >= 400.0f && bandHz(b) < 3000.0f) { coreSum += ref.db[b] - mine.db[b]; ++coreN; } // v17: shoulder out of the core (beat-contaminated, dragged the match muddy)
            const float coreMean = coreN > 0 ? float(coreSum / coreN) : 0.0f;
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
                float g = sum / wsum2 - coreMean; // shape vs vocal core, see above
                // Shrink the match where the measurement is least trustworthy:
                // below 100 Hz the isolate taper/808 leak dominates, above
                // 12 kHz mic/hat leak does. Guardrail caps/floors still apply
                // after, so anti-mud/anti-dark invariants are unchanged.
                if (hz < 100.0f) g *= 0.6f;
                else if (hz > 12000.0f) g *= 0.75f;
                raw[b] = clampGainDb(hz, g);
            }
            for (int b = 0; b < bands; ++b) // smooth final gains, then re-clamp: caps/floors are invariants
            {
                const float lo = raw[jmax(0, b - 1)], hi2 = raw[jmin(bands - 1, b + 1)];
                gain[b] = clampGainDb(bandHz(b), 0.25f * lo + 0.5f * raw[b] + 0.25f * hi2) * eqAmt;
            }
        }
        // v11 minimum-phase EQ, designed oversampled at M=8192 and truncated
        // to 1024 taps (2048 above 60 kHz): offline prototype
        // (v11-proto-minphase) measured dense-grid magnitude error 0.42 dB
        // max / 0.010 rms in 80 Hz-16 kHz vs 1.92/0.068 for the v10 centred
        // Hann FIR, ~95% of IR energy at tap 0, and no 512-sample latency or
        // pre-ringing. Plain N=1024 cepstral design was worse between bins,
        // hence the oversampled design grid. No window/fade on the IR: a
        // Hann would zero h[0], which is now the whole filter.
        constexpr int M = 8192;
        auto gdbAt = [&](float hz)
        {
            float at = jlimit(0.0f, bands - 1.0f, std::log(hz / 60.0f) / std::log(16000.0f / 60.0f) * (bands - 1));
            int b = jmin(bands - 2, int(at));
            // Clamp again after interpolation so no frequency can exceed its
            // cap by blending toward a higher band.
            float gdb = clampGainDb(hz, jmap(at - b, gain[b], gain[b + 1]) / jmax(0.001f, eqAmt)) * eqAmt;
            if (ready)
            {
                // v16 explicit measured biases (pre-Amount, eqAmt-scaled; Claude
                // centres 320 Hz / 4 kHz / 8 kHz shelf, sized from v15 shares:
                // mud -0.9, shoulder loud-frame worst, presence -0.6 share-dB
                // but gap-driven, air +3.4 share-dB). Caps alone may not bind
                // if the fitted match asks for less, so these always apply
                // when fitted. Offline FFT sim: mud 15.9->~14, shoulder
                // 28.8->25.3, air 1.18->2.2, fizz 0.8->0.62 (pre tail-gate,
                // which further cuts gap presence/air/fizz shares).
                auto bump = [](float f, float centre, float widthOct)
                { const float t = std::log2(f / centre) / widthOct; return std::exp(-0.5f * t * t); };
                // v17 biases sized from v16 shares (FFT sim on the v16 stem:
                // mud 15.0->~13, presence 6.65->~6.1, air 1.74->~1.95 before
                // the loud-gated Air knob lift, fizz 0.81->~0.63). Mud bias
                // moves to 195 Hz and deepens; the 320 Hz shoulder bump
                // backs off (shoulder passes at 22.8, body must stay);
                // small 2 kHz clarity trim; air shelf up but tapering out
                // by 12.5 kHz so it cannot refill fizz.
                gdb -= eqAmt * (jlimit(2.6f, 4.6f, 2.6f + 0.16f * bgFit) * bump(hz, 195.0f, 0.8f) + jlimit(1.1f, 2.4f, 1.1f + 0.11f * bgFit) * bump(hz, 320.0f, 0.9f)); // v21 mud/shoulder biases fitted steeper by brightness gap
                gdb -= eqAmt * (0.3f * bump(hz, 2000.0f, 0.9f) + jlimit(0.85f, 1.9f, 1.9f - 0.11f * bgFit) * bump(hz, 4200.0f, 0.75f)); // v21: 4.2k static cut partly restored (v20 presence overshot), still fitted by brightness gap
                if (hz > 6500.0f)
                    gdb += eqAmt * jlimit(1.4f, 3.2f, 1.4f + 0.18f * bgFit) * jlimit(0.0f, 1.0f, std::log2(hz / 6500.0f) / 0.47f) // v21 air shelf pulled back, still fitted by brightness gap
                                       * jlimit(0.0f, 1.0f, std::log2(12500.0f / hz) / 0.35f);
                // v18 P0: biases/shelf go BEFORE the final caps, then the
                // result is re-clamped -- caps are invariants, so a bias can
                // no longer stack past the mud/presence/air/10k+ ceilings
                // (v17 mud bias stacked to ~-8.6 dB pre-Amount at 195 Hz,
                // over-cutting fits that were already clean, e.g. Function).
                gdb = clampGainDb(hz, gdb / jmax(0.001f, eqAmt)) * eqAmt;
                // Safety guards AFTER the caps (they must be able to exceed
                // them): lead HPF ~90 Hz and the >12 kHz fizz guard.
                if (hz < 90.0f) gdb -= eqAmt * jmin(18.0f, 12.0f * std::log2(90.0f / hz));
                if (hz > 12000.0f) gdb -= eqAmt * jmin(16.0f, 14.0f * std::log2(hz / 12000.0f));
                gdb = jlimit(-14.0f, 6.0f, gdb);
            }
            return ready ? gdb : 0.0f;
        };
        std::vector<float> d(2 * M, 0.0f), gainBin(M / 2 + 1);
        for (int k = 0; k <= M / 2; ++k)
        {
            const float hz = jmax(20.0f, float(k * sr / M)); // low floor so the lead HPF reaches DC
            gainBin[(size_t) k] = jmax(1.0e-4f, Decibels::decibelsToGain(gdbAt(hz)));
            d[(size_t) (2 * k)] = std::log(gainBin[(size_t) k]);
        }
        {
            // Cepstral minimum phase: log magnitude -> inverse FFT (real
            // cepstrum) -> lifter [1,2,...,2,1,0...] -> forward FFT
            // (log H = log gain + j*phi_min) -> H = gain*e^{j phi}, magnitude
            // pinned exactly -> inverse FFT = IR in d[0..M-1]. JUCE scaling:
            // forward unscaled, inverse 1/M, no extra factor (flat curve
            // gives an exact delta at tap 0).
            dsp::FFT fft(13);
            fft.performRealOnlyInverseTransform(d.data());
            for (int i = 1; i < M / 2; ++i) d[(size_t) i] *= 2.0f;
            for (int i = M / 2 + 1; i < M; ++i) d[(size_t) i] = 0.0f;
            fft.performRealOnlyForwardTransform(d.data());
            for (int k = 0; k <= M / 2; ++k)
            {
                const float phi = (k == 0 || k == M / 2) ? 0.0f : d[(size_t) (2 * k + 1)];
                d[(size_t) (2 * k)]     = gainBin[(size_t) k] * std::cos(phi);
                d[(size_t) (2 * k + 1)] = gainBin[(size_t) k] * std::sin(phi);
            }
            fft.performRealOnlyInverseTransform(d.data());
        }
        const int taps = sr > 60000.0 ? 2048 : N;
        AudioBuffer<float> ir(1, taps);
        // v13 fallback validation: check the WHOLE IR before writing any of
        // it. The old loop flipped irOk mid-write, so a NaN at tap 500 loaded
        // 500 real taps + zeros, and a tiny h[0] silently loaded flat EQ
        // while fitReady/comp still claimed a fit. Now: finite taps, sane
        // h[0]/energy/DC, else a clean delta + eqFallback flag for the UI.
        bool irOk = true;
        double irEnergy = 0, irSum = 0;
        for (int i = 0; i < taps; ++i)
        {
            if (! std::isfinite(d[(size_t) i]) || std::abs(d[(size_t) i]) > 4.0f) irOk = false;
            else { irEnergy += double(d[(size_t) i]) * d[(size_t) i]; irSum += d[(size_t) i]; }
        }
        if (ready && (d[0] < 0.1f || d[0] > 4.0f || irEnergy < 0.01 || irEnergy > 16.0 || irSum < -0.25 || irSum > 2.5))
            irOk = false;
        eqFallback = ready && ! irOk;
        for (int i = 0; i < taps; ++i)
            ir.setSample(0, i, irOk ? d[(size_t) i] : (i == 0 ? 1.0f : 0.0f));
        conv.loadImpulseResponse(std::move(ir), sr, dsp::Convolution::Stereo::no, dsp::Convolution::Trim::no, dsp::Convolution::Normalise::no);
        // Gentler, higher threshold than v7 (mine.level-2 crushed an already-loud usual
        // chain into mud); ratio capped and scaled by Amount. Auto-level makes up level.
        threshold = ready ? jlimit(-11.0f, -2.0f, mine.level + 14.0f) : 0.0f; // v16 gentler still: comp was raising tails/squashing loud // +3 dB vs v9: dynamics were squashed (crest 8.1, LRA 2.6)
        compRatio = ready ? 1.0f + lastAmount * jlimit(0.15f, 2.1f, (mine.range - ref.range) / 1.3f + 1.2f) : 1.0f; // v21: wider fitted ratio slope (range difference separates refs); Punch trim moves it live
        // Attack/release from the reference character: a punchy high-crest
        // reference keeps a slower attack (transients survive), a squashed
        // low-crest one gets a fast attack; a spacious reference gets a longer
        // release so gain does not pump against its own tail.
        compAttack = ready ? jlimit(7.0f, 20.0f, 7.0f + (ref.crest - 8.0f) * 1.0f) : 12.0f; // v21: attack fitted steeper by reference crest (divergence)
        compRelease = ready ? jlimit(42.0f, 90.0f, 40.0f + 42.0f * ref.space) : 70.0f; // v21: release fitted on unclamped space (0.54->63 ms, 0.77->72, 1.23->90 cap)
        fitReady = ready;
    }

    dsp::Convolution conv;
    dsp::FFT pitchFft { 12 };
    std::vector<float> acBuf;
    dsp::Compressor<float> comp;
    Reverb verb;
    AudioBuffer<float> tuneBuf, dryBuf, olaBuf, echo, song, verbBuf, verbDelay;
    std::vector<float> wsum;
    std::vector<float> take, haas, pitch, wetMono; // wetMono: delay+reverb wet sum, for wet-side width
    std::vector<float> gateCurve, relCurve; // v16 per-sample wet-gate / detector relDb (prepared, audio thread only writes)
    SpinLock playLock;
    std::atomic<int> count { 0 };
    std::atomic<float> threshold { 0.0f }, compRatio { 1.0f }, compAttack { 5.0f }, compRelease { 90.0f };
    Limiter lim;
    AudioBuffer<float> iso, isoDry; // v21: isoDry = approximate de-processed reference vocal for compare
    std::atomic<bool> fitReady { false };
    double dryE = 0, wetE = 0, outE = 0;
    float previewGainSm = 0.7f; // v21 level-matched preview gain (audio thread only)
    float autoGain = 1, matchGain = 1, airLow[2] {}, airBand[2] {}, echoLow[2] {}, echoHpLow[2] {}, bypassMix = 0;
    float verbHpLow[2] {}, verbLpLow[2] {}, postLow[2] {}, driveState[2] {}, driveHpLow[2] {}, sideHpLow = 0, sideLpLow = 0;
    float presLow[2] {}, presLow2[2] {}, presLp[2] {}, presLp2[2] {}, shLow[2] {}, shLow2[2] {}, shLp[2] {}, shLp2[2] {}, dblHpLow = 0, dblLpLow = 0, toneGate = 0, dblPhase = 0; int dblPos = 0; // v19 + v20 2-pole band stages
    float brakeHfEnv = 0, brakeBroadEnv = 0; // harshness-brake detector envelopes (audio thread only)
    float deessHfEnv = 0, deessBroadEnv = 0, guardHfEnv = 0, guardBroadEnv = 0; // Claude merge: de-esser/guard envelopes (audio thread only)
    std::vector<float> dblBuf; // v19 doubler ring, prepared in prepareToPlay
    float sibPost = 0, duckEnv = 0, verbEnv = 0;
    float envPow = 0, loudRefPow = 0, wetGateGain = 1.0f, riderGain = 1.0f, airBand2[2] {}; int gapHold = 0; // v16 detector/dynamics state
    int verbPos = 0;
    float inPeakEnv = 0, outPeakEnv = 0, grEnv = 0;
    float smAmt = 0.5f, smAir = 0, smDeess = 0, smDrive = 0, smReverb = 0, smDelay = 0, smWidth = 0, smGainDb = 0;
    float smBright = 0, smGap = 50, smWidthTrim = 0, smEchoTrim = 0, smPunch = 0; // v21 trim smoothing (audio thread only)
    float hannTable[4097] {};
    float smoothLogRatio = 0, lastVoicedPeriod = 0, lastSynthPeriod = 0, synSpacing = 0; // lastSynthPeriod: v19 hardening, synthesis-timeline period for the octave guard (detector runs ahead, its lastVoicedPeriod is the future)
    double candSincePos = -1.0, lastVoicedPos = -1.0e9; // merge: held-note ripe timer + unvoiced reset clock (synthesis timeline)
    int unvoicedRun = 99;
    bool prevTune = false; // audio thread only: Built-in switch-on backfill
    bool levelAcquired = false; // audio thread only
    int fitKey = -1;
    std::atomic<bool> suggest { false };
    float undoParams[29] {}; bool undoValid = false, undoRestoreLevel = false; // v21 undo snapshot, message thread only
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
                                                               &tune, &bypass, &keyDown, &keyVal, &keyUp, &scaleVal, &useSongKeyBtn, &status, &info, &source, &flip, &reset, &modeBox, &tuneModeBox, &list, &vocalVol, &vocalVolLabel, &beatKeyLabel,
                                                               &pro11Btn, &builtinBtn, &panelClose, &panelKey, &panelScale, &panelVoice, &panelAutoKey, &panelNote, &panelKeyLabel,
                                                               &moreBtn, &saveFitBtn, &exportBtn, &undoBtn, &exportSoloBtn, &exportDryBtn, &panelInfo }) // v21 More-controls panel + v22 ref vocal export
            addAndMakeVisible(c);
        const char* names[] = { "Song", "Presets", "Voice" };
        for (int i = 0; i < 3; ++i) { tabs[i].setButtonText(names[i]); tabs[i].onClick = [this, i] { if (i != 0) p.stopPreview(); tab = i; resized(); repaint(); }; } // v18: preview auto-stops off the Song tab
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
        vocalVol.setTooltip("Your vocal level. Above +6 dB it soft-knees: past there raw gain is mostly limiter squash, not loudness. Keep VoiceFit last on the insert with no gain after it (fader/master/render gain after it can still clip a stem over 0 dBTP).");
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
        beatKeyLabel.setText("BEAT KEY", dontSendNotification); // v17: fits its box (manual-wins is in the tooltip + info line)
        beatKeyLabel.setJustificationType(Justification::centredLeft);
        beatKeyLabel.setFont(FontOptions(13.0f).withStyle("Bold"));
        keyVal.setTooltip("Beat key: set this to your beat with < >. The fitted song key never overwrites this.");
        scaleVal.setTooltip("Beat scale: click to cycle Major / Minor / Chromatic (relative major/minor share notes).");
        tuneModeBox.setTooltip("Click to cycle tuning mode. This button does NOT open Auto-Tune. To edit Auto-Tune settings: press F9 for the Mixer, click Insert 6 (your vocal chain), then click Slot 1 Auto-Tune Pro. VoiceFit itself sits on Insert 10.");
        modeBox.setTooltip("Click to cycle Lead, Double (centred, drier) or Adlib (wider, wetter).");
        useSongKeyBtn.setTooltip("Copy the fitted song key into the beat key. Only this button can do that; a fit never does it by itself.");
        list.setTooltip("Saved fit presets, named by song.");
        int focusOrder = 1;
        for (Component* c : std::initializer_list<Component*> { &tabs[0], &tabs[1], &tabs[2], &open, &play, &source, &learn, &bypass,
                                                               &vocalVol, &tuneModeBox, &keyDown, &keyVal, &keyUp, &scaleVal, &useSongKeyBtn, &flip, &modeBox, &moreBtn, &reset, &list, &save, &load })
        {
            c->setWantsKeyboardFocus(true);
            c->setMouseClickGrabsKeyboardFocus(true);
            c->setExplicitFocusOrder(focusOrder++);
        }
        list.setTitle(list.getTooltip());
        for (int i = 0; i < 9; ++i) if (i != 5) { knobs[i].setWantsKeyboardFocus(true); knobs[i].setExplicitFocusOrder(focusOrder++); }
        source.onClick = [this] { p.refHear = (p.refHear.load() + 1) % 3; }; // v21 cycle Song / Vocal solo / Vocal dry-ish
        source.setTooltip("What Play ref plays: the reference Song, its Vocal solo (Spleeter beat-remover when the model is installed, else basic isolation - status line says which), or Vocal dry-ish (tails/brightness reduced - baked reverb/tune cannot truly be removed). Level-matched to your fitted vocal; stop Play ref to hear yours. A/B Bypass = your dry vocal.");
        flip.onClick = [this] { p.flipKey(); };
        reset.onClick = [this] { p.resetToFit(); };
        list.setTextWhenNothingSelected("Choose a preset");
        list.onChange = [this] { if (list.getSelectedId() > 0) p.loadPreset(files[list.getSelectedId() - 1]); };
        refresh();
        tune.setClickingTogglesState(true); bypass.setClickingTogglesState(true);
        ta = std::make_unique<ButtonParameterAttachment>(*p.tuneOn, tune);
        ba = std::make_unique<ButtonParameterAttachment>(*p.bypass, bypass);
        for (auto* b : { &tune, &bypass }) b->setColour(TextButton::buttonOnColourId, Colour(0xff2d7dd2));
        // Left-justified: status/info can exceed the 608 px row, and centred
        // overflow clips both ends -- defeating warnings-first. Overflow now
        // truncates the trailing meters, never the warning/beat key.
        status.setJustificationType(Justification::centredLeft); info.setJustificationType(Justification::centredLeft);
        open.onClick = [this] { choose("*.wav;*.mp3;*.flac;*.aif;*.m4a", false, [this](File f) { p.loadSong(f); }); };
        play.onClick = [this] { p.togglePlay(); };
        learn.onClick = [this] { p.toggleLearn(); };
        save.onClick = [this] { p.savePreset(); };
        load.onClick = [this] { choose("*.voicefit", false, [this](File f)
            { p.loadPreset(f); }); };
        // v11 autotune settings panels: two buttons, one overlay panel.
        // Built-in controls drive the engine. Pro 11 panel shows/saves the
        // exact settings to match in Antares (Insert 6 Slot 1) and says so.
        pro11Btn.setButtonText("Pro 11 settings"); // v15: fits button, panel title spells it out
        builtinBtn.setButtonText("Built-in settings");
        pro11Btn.onClick = [this] { setPanel(panelOpen == 1 ? 0 : 1); };
        builtinBtn.onClick = [this] { setPanel(panelOpen == 2 ? 0 : 2); };
        panelClose.setButtonText("Close");
        panelClose.onClick = [this] { setPanel(0); };
        panelKey.onClick = [stepKey] { stepKey(1); };
        panelScale.onClick = [this]
        { p.scale->setValueNotifyingHost(p.scale->convertTo0to1(float((p.scale->getIndex() + 1) % 3))); };
        panelVoice.onClick = [this]
        { p.voiceType->setValueNotifyingHost(p.voiceType->convertTo0to1(float((p.voiceType->getIndex() + 1) % 4))); };
        panelAutoKey.setClickingTogglesState(true);
        aka = std::make_unique<ButtonParameterAttachment>(*p.autoKey, panelAutoKey);
        panelKeyLabel.setText("Key / Scale / Voice Type / Auto Key", dontSendNotification);
        panelNote.setJustificationType(Justification::topLeft);
        {
            AudioParameterFloat* pp[] = { p.retuneSpeed, p.flexTune, p.humanize, p.vibrato, p.formant, p.tracking, p.tuneMix };
            const char* pl[] = { "Retune Speed", "Flex Tune", "Humanize", "Natural Vibrato", "Formant", "Tracking", "Mix" };
            for (int i = 0; i < 7; ++i)
            {
                addAndMakeVisible(panelSliders[i]); addAndMakeVisible(panelLabels[i]);
                panelSliders[i].setSliderStyle(Slider::LinearHorizontal);
                panelSliders[i].setTextBoxStyle(Slider::TextBoxRight, false, 64, 22);
                panelLabels[i].setText(pl[i], dontSendNotification);
                panelSa.add(new SliderParameterAttachment(*pp[i], panelSliders[i]));
            }
        }
        // v21 More-controls trims: same row geometry as the autotune panel
        // sliders (label 72..230, slider 238..568), 5 rows, no overlap.
        {
            AudioParameterFloat* tp[] = { p.brightness, p.gapCleanup, p.widthTrim, p.echoTrim, p.punch };
            const char* tl[] = { "Brightness", "Gap Cleanup", "Width Trim", "Echo/Space Trim", "Punch" };
            const char* tt[] = {
                "Brightness trim around the fitted sound. 0 = fitted, + = brighter/more presence+air, - = darker. Saved in presets.",
                "Gap Cleanup: 50 = fitted tightening, higher = tails sink more between phrases, lower = looser/wetter gaps. Saved in presets.",
                "Width Trim around the fitted width. 0 = fitted, + = wider doubles/side, - = narrower/more centred. Saved in presets.",
                "Echo/Space Trim around the fitted echo+reverb level. 0 = fitted, + = wetter, - = drier. Saved in presets.",
                "Punch: + = more compression, upfront/squashed; - = gentler, more natural dynamics. 0 = fitted. Saved in presets." };
            for (int i = 0; i < 5; ++i)
            {
                addAndMakeVisible(trimSliders[i]); addAndMakeVisible(trimLabels[i]);
                trimSliders[i].setSliderStyle(Slider::LinearHorizontal);
                trimSliders[i].setTextBoxStyle(Slider::TextBoxRight, false, 64, 22);
                trimSliders[i].setTooltip(tt[i]);
                trimLabels[i].setText(tl[i], dontSendNotification);
                trimSa.add(new SliderParameterAttachment(*tp[i], trimSliders[i]));
            }
        }
        moreBtn.setButtonText("More controls");
        moreBtn.setTooltip("Brightness, Gap Cleanup, Width, Echo/Space and Punch trims around the fitted sound, plus Save fit.");
        moreBtn.onClick = [this] { setPanel(panelOpen == 3 ? 0 : 3); };
        saveFitBtn.setButtonText("Save fit preset");
        saveFitBtn.setTooltip("Save the current fitted chain (knobs + trims + beat key) as a preset named by song. Load it from the Presets tab.");
        saveFitBtn.onClick = [this] { p.savePreset(); };
        exportBtn.setButtonText("Export preset");
        exportBtn.setTooltip("Export the current fitted chain (knobs + trims + beat key) to a .voicefit file you choose. Load it from the Presets tab.");
        exportBtn.onClick = [this] { choose("*.voicefit", true, [this](File f) { p.exportPreset(f); }); };
        undoBtn.setButtonText("Undo fit knobs");
        undoBtn.setTooltip("Put the knobs/trims back to before the last fit or Reset. Beat key is never touched; the fitted profile stays.");
        undoBtn.onClick = [this] { p.undoFitKnobs(); };
        exportSoloBtn.setButtonText("Export ref vocal solo");
        exportSoloBtn.setTooltip("Save the isolated reference vocal (its preset ON, as printed; Spleeter beat-remover when it ran, else basic isolation) as a WAV file.");
        exportSoloBtn.onClick = [this] { choose("*.wav", true, [this](File f) { p.exportRefVocal(f.withFileExtension("wav"), false); }); };
        exportDryBtn.setButtonText("Export ref vocal dry-ish");
        exportDryBtn.setTooltip("Save the approximate dry-ish reference vocal (tails/brightness reduced; baked reverb/tune cannot truly be removed) as a WAV file.");
        exportDryBtn.onClick = [this] { choose("*.wav", true, [this](File f) { p.exportRefVocal(f.withFileExtension("wav"), true); }); };
        panelInfo.setJustificationType(Justification::topLeft);
        panelInfo.setFont(FontOptions(12.0f)); panelInfo.setColour(Label::textColourId, Colour(0xffa9a9c0));
        bypass.setTooltip("A/B compare: level-matched bypass of VoiceFit (crossfaded, no click). On = your normal chain only.");
        setPanel(0);
        // v11 interface: Chainpull-dark panels, one accent colour, readable
        // knobs, Vocal Volume impossible to miss. Layout only: every control,
        // parameter and behaviour is unchanged from v10.
        for (auto* b : { &tabs[0], &tabs[1], &tabs[2], &open, &play, &learn, &save, &load, &source,
                         &flip, &reset, &keyDown, &keyVal, &keyUp, &scaleVal, &useSongKeyBtn, &modeBox, &tuneModeBox,
                         &pro11Btn, &builtinBtn, &panelClose, &panelKey, &panelScale, &panelVoice, &panelAutoKey, &moreBtn, &saveFitBtn, &exportBtn, &undoBtn, &exportSoloBtn, &exportDryBtn })
        {
            b->setColour(TextButton::buttonColourId, Colour(0xff1d1d28));
            b->setColour(TextButton::textColourOffId, Colour(0xffe8e8f0));
            b->setColour(TextButton::buttonOnColourId, Colour(0xff2d7dd2));
        }
        bypass.setColour(TextButton::buttonColourId, Colour(0xff1d1d28));
        bypass.setColour(TextButton::textColourOffId, Colour(0xffe8e8f0));
        for (int i = 0; i < 9; ++i)
        {
            knobs[i].setColour(Slider::rotarySliderFillColourId, Colour(0xff4aa8ff));
            knobs[i].setColour(Slider::rotarySliderOutlineColourId, Colour(0xff33334a));
            knobs[i].setColour(Slider::thumbColourId, Colours::white);
            knobs[i].setColour(Slider::textBoxTextColourId, Colour(0xffe8e8f0));
            knobs[i].setColour(Slider::textBoxBackgroundColourId, Colour(0xff17171f));
            knobs[i].setColour(Slider::textBoxOutlineColourId, Colour(0xff33334a));
            labels[i].setColour(Label::textColourId, Colour(0xffc9c9d8));
            labels[i].setFont(FontOptions(13.0f).withStyle("Bold"));
        }
        vocalVol.setColour(Slider::trackColourId, Colour(0xff4aa8ff));
        vocalVol.setColour(Slider::backgroundColourId, Colour(0xff26263a));
        vocalVol.setColour(Slider::textBoxTextColourId, Colours::white);
        vocalVol.setColour(Slider::textBoxBackgroundColourId, Colour(0xff17171f));
        vocalVol.setColour(Slider::textBoxOutlineColourId, Colour(0xff4aa8ff));
        vocalVolLabel.setColour(Label::textColourId, Colours::white);
        status.setColour(Label::textColourId, Colour(0xffe8e8f0));
        info.setColour(Label::textColourId, Colour(0xffa9a9c0));
        status.setFont(FontOptions(13.0f));
        info.setFont(FontOptions(12.5f));
        beatKeyLabel.setColour(Label::textColourId, Colour(0xffa9a9c0));
        list.setColour(ComboBox::backgroundColourId, Colour(0xff1d1d28));
        list.setColour(ComboBox::textColourId, Colour(0xffe8e8f0));
        list.setColour(ComboBox::outlineColourId, Colour(0xff33334a));
        pro11Btn.setColour(TextButton::buttonColourId, Colour(0xff14324f));
        builtinBtn.setColour(TextButton::buttonColourId, Colour(0xff14324f));
        panelNote.setColour(Label::textColourId, Colour(0xffc9c9d8));
        panelNote.setFont(FontOptions(12.5f));
        panelKeyLabel.setColour(Label::textColourId, Colour(0xffa9a9c0));
        panelKeyLabel.setFont(FontOptions(12.0f).withStyle("Bold"));
        moreBtn.setColour(TextButton::buttonColourId, Colour(0xff14324f));
        saveFitBtn.setColour(TextButton::buttonColourId, Colour(0xff14324f));
        for (int i = 0; i < 5; ++i)
        {
            trimSliders[i].setColour(Slider::trackColourId, Colour(0xff4aa8ff));
            trimSliders[i].setColour(Slider::backgroundColourId, Colour(0xff26263a));
            trimSliders[i].setColour(Slider::thumbColourId, Colours::white);
            trimSliders[i].setColour(Slider::textBoxTextColourId, Colours::white);
            trimSliders[i].setColour(Slider::textBoxBackgroundColourId, Colour(0xff17171f));
            trimSliders[i].setColour(Slider::textBoxOutlineColourId, Colour(0xff33334a));
            trimLabels[i].setColour(Label::textColourId, Colour(0xffe8e8f0));
            trimLabels[i].setFont(FontOptions(13.0f).withStyle("Bold"));
        }
        for (int i = 0; i < 7; ++i)
        {
            panelSliders[i].setColour(Slider::trackColourId, Colour(0xff4aa8ff));
            panelSliders[i].setColour(Slider::backgroundColourId, Colour(0xff26263a));
            panelSliders[i].setColour(Slider::thumbColourId, Colours::white);
            panelSliders[i].setColour(Slider::textBoxTextColourId, Colours::white);
            panelSliders[i].setColour(Slider::textBoxBackgroundColourId, Colour(0xff17171f));
            panelSliders[i].setColour(Slider::textBoxOutlineColourId, Colour(0xff33334a));
            panelLabels[i].setColour(Label::textColourId, Colour(0xffe8e8f0));
            panelLabels[i].setFont(FontOptions(13.0f).withStyle("Bold"));
        }
        setSize(640, 660);
        startTimerHz(10);
        timerCallback();
    }
    bool isInterestedInFileDrag(const StringArray&) override { return true; }
    void filesDropped(const StringArray& f, int, int) override { if (! f.isEmpty()) p.loadSong(File(f[0])); }
    // v20 region drag: Song tab only, no panel, fitted song only, waveform
    // rect x 20..620 / y 98..182 (below the song-name row, above the
    // Open/Play row at y 190; no child components live in this rect on the
    // Song tab -- list/save/load are Presets-tab and hidden here). JUCE
    // captures the mouse to this component after mouseDown, so dragging
    // outside the rect still tracks; x is clamped to the waveform.
    bool regionZone(Point<int> pos) const
    {
        return tab == 0 && panelOpen == 0 && p.songDurSec.load() > 0.0f
            && pos.x >= 20 && pos.x <= 620 && pos.y >= 98 && pos.y <= 182;
    }
    void mouseDown(const MouseEvent& e) override
    {
        if (! regionZone(e.getPosition()) || p.busy.load() != 0 || p.learning.load() // Claude review: no region drag while learning his voice
            || e.mods.isRightButtonDown() || e.mods.isMiddleButtonDown()) return;
        regionDragging = true;
        dragStartX = dragCurX = float(e.x);
        dragMaxTravel = 0.0f;
        regionMsgTicks = 0;
        repaint(12, 72, 616, 112);
    }
    void mouseDrag(const MouseEvent& e) override
    {
        if (! regionDragging) return;
        dragCurX = jlimit(20.0f, 620.0f, float(e.x));
        dragMaxTravel = jmax(dragMaxTravel, std::abs(dragCurX - dragStartX));
        repaint(12, 72, 616, 112);
    }
    void mouseUp(const MouseEvent&) override
    {
        if (! regionDragging) return;
        regionDragging = false;
        const float dur = p.songDurSec.load();
        if (! (dur > 0.0f)) { repaint(12, 72, 616, 112); return; }
        if (regionIsClick(dragMaxTravel))
        {
            // Plain click clears an active region; with none active it is
            // a no-op plus a hint, never a surprise full refit.
            if (p.regionEndSec.load() - p.regionStartSec.load() >= 8.0f)
                regionMsg = p.refitRegion(0.0f, 0.0f) ? "Whole song - refitting"
                                                      : "Busy - region kept";
            else
                regionMsg = dur >= 8.0f ? "Drag across the waveform to fit one part"
                                        : "Song under 8s - whole-song fit only";
        }
        else
        {
            float s = regionXToSec(jmin(dragStartX, dragCurX), dur);
            float en = regionXToSec(jmax(dragStartX, dragCurX), dur);
            if (! regionExpandMin(s, en, dur, 8.0f))
                regionMsg = "Song under 8s - whole-song fit only";
            else if (p.refitRegion(s, en))
            {
                char a[16], b[16];
                regionFormatSec(s, a, int(sizeof(a)));
                regionFormatSec(en, b, int(sizeof(b)));
                regionMsg = "Region " + String(a) + "-" + String(b) + " - refitting";
            }
            else
                regionMsg = "Busy - region not changed";
        }
        regionMsgTicks = 40; // ~4 s at the 10 Hz timer
        repaint(12, 72, 616, 112);
    }
    void mouseMove(const MouseEvent& e) override
    {
        setMouseCursor(regionZone(e.getPosition()) && p.busy.load() == 0
                           ? MouseCursor::CrosshairCursor : MouseCursor::NormalCursor);
    }
    void mouseExit(const MouseEvent&) override { setMouseCursor(MouseCursor::NormalCursor); }
    void paint(Graphics& g) override
    {
        g.fillAll(Colour(0xff0c0c12));
        // Header: title + Shayan's tagline at the very top.
        g.setColour(Colours::white); g.setFont(FontOptions(24.0f).withStyle("Bold"));
        g.drawText("VoiceFit", 16, 6, 160, 30, Justification::centredLeft);
        g.setColour(Colour(0xffa9a9c0)); g.setFont(FontOptions(12.0f).withStyle("Bold"));
        g.drawText("v23", 132, 14, 40, 18, Justification::centredLeft); // version visible so the installed build can be verified at a glance
        g.setColour(Colour(0xff4aa8ff)); g.setFont(FontOptions(12.0f).withStyle("Bold"));
        g.drawText("go listen to pradaxshay rn or else", 16, 36, 300, 16, Justification::centredLeft);
        // Panels behind waveform / status / vocal volume / knobs.
        auto panel = [&g](Rectangle<float> r, Colour fill, Colour edge)
        {
            g.setColour(fill); g.fillRoundedRectangle(r, 10.0f);
            g.setColour(edge); g.drawRoundedRectangle(r, 10.0f, 1.0f);
        };
        panel({ 12.0f, 72.0f, 616.0f, 112.0f }, Colour(0xff14141e), Colour(0xff26263a)); // v15: below settings buttons
        panel({ 12.0f, 222.0f, 616.0f, 52.0f }, Colour(0xff14141e), Colour(0xff26263a));
        panel({ 12.0f, 280.0f, 616.0f, 44.0f }, Colour(0xff101824), Colour(0xff2d7dd2));
        panel({ 12.0f, 390.0f, 616.0f, 258.0f }, Colour(0xff11111a), Colour(0xff22222f)); // v17: flip/mode/reset row sits above the knob panel, not on its edge
        g.setFont(14.0f);
        const ScopedLock sl(p.lock);
        if (tab == 0)
        {
            const float dur = p.songDurSec.load();
            const bool regionActive = dur > 0.0f
                && p.regionEndSec.load() - p.regionStartSec.load() >= 8.0f;
            const bool showHint = dur > 0.0f && ! regionActive && ! regionDragging && regionMsgTicks == 0;
            g.setColour(Colour(0xffe8e8f0));
            g.drawText(p.songName.isEmpty() ? "Drop a song here (vocal isolation is approximate)" : p.songName,
                       20, 78, showHint ? 272 : 600, 20, Justification::centredLeft);
            if (showHint)
            {
                g.setColour(Colour(0xffa9a9c0)); g.setFont(FontOptions(11.0f).withStyle("Bold"));
                g.drawText("drag waveform = fit one part | click = whole song", 292, 78, 328, 20, Justification::centredRight);
                g.setFont(14.0f);
            }
            g.setColour(Colour(0xff2a2a3f));
            g.fillRect(20.0f, 134.0f, 600.0f, 1.0f); // waveform centre line
            g.setColour(Colour(0xff4aa8ff));
            for (size_t i = 0; i < p.wave.size(); ++i)
                g.fillRect(20.0f + float(i) * 1.50f, 134.0f - p.wave[i] * 42.0f, 1.0f, p.wave[i] * 84.0f + 1.0f);
            // v20 region overlay: dim outside the span, accent edges, label
            // box inside the waveform. While dragging, the span shown is
            // the expanded >=8 s region that release will actually refit.
            if (dur > 0.0f && (regionDragging || regionActive || regionMsgTicks > 0))
            {
                float s = p.regionStartSec.load(), en = p.regionEndSec.load();
                String label;
                if (regionDragging)
                {
                    s = regionXToSec(jmin(dragStartX, dragCurX), dur);
                    en = regionXToSec(jmax(dragStartX, dragCurX), dur);
                    if (regionIsClick(dragMaxTravel))
                        label = regionActive ? "Release to clear region (whole song)"
                                             : "Drag to select a part to fit";
                    else if (regionExpandMin(s, en, dur, 8.0f))
                    {
                        char a[16], b[16];
                        regionFormatSec(s, a, int(sizeof(a)));
                        regionFormatSec(en, b, int(sizeof(b)));
                        label = "Region " + String(a) + "-" + String(b) + " ("
                              + String(roundToInt(en - s)) + "s) - release to refit";
                    }
                    else
                        label = "Song under 8s - whole-song fit only";
                }
                else if (regionMsgTicks > 0)
                    label = regionMsg;
                else
                {
                    char a[16], b[16];
                    regionFormatSec(s, a, int(sizeof(a)));
                    regionFormatSec(en, b, int(sizeof(b)));
                    label = "Region " + String(a) + "-" + String(b) + " ("
                          + String(roundToInt(en - s)) + "s) - click waveform for whole song";
                }
                if (regionDragging || regionActive)
                {
                    const float x0 = regionSecToX(s, dur), x1 = regionSecToX(en, dur);
                    g.setColour(Colour(0x990c0c12));
                    if (x0 > 20.0f) g.fillRect(20.0f, 98.0f, x0 - 20.0f, 84.0f);
                    if (x1 < 620.0f) g.fillRect(x1, 98.0f, 620.0f - x1, 84.0f);
                    g.setColour(Colour(0xff4aa8ff));
                    g.fillRect(x0 - 1.0f, 98.0f, 2.0f, 84.0f);
                    g.fillRect(x1 - 1.0f, 98.0f, 2.0f, 84.0f);
                }
                // Label box: fixed 340 px, kept inside x 20..620. Longest
                // label is ~52 chars; at 12 px bold that is an estimated
                // ~350 px, so the box may clip the tail on the longest
                // applied-region label -- check in FL, shorten if clipped.
                const float lx = jlimit(20.0f, 280.0f, regionSecToX(s, dur));
                g.setColour(Colour(0xe005050a));
                g.fillRoundedRectangle(lx, 100.0f, 340.0f, 20.0f, 4.0f);
                g.setColour(Colours::white); g.setFont(FontOptions(12.0f).withStyle("Bold"));
                g.drawText(label, int(lx) + 8, 100, 324, 20, Justification::centredLeft);
                g.setFont(14.0f);
            }
        }
        else if (tab == 1)
        {
            g.setColour(Colour(0xffe8e8f0));
            g.drawText("Presets save themselves by song name after a fit. Save updates this one.", 20, 72, 600, 30, Justification::centred);
        }
        else
        {
            g.setColour(Colour(0xffe8e8f0));
            g.drawText(p.mine.valid ? "Your voice, low to high. Level " + String(p.mine.level, 1) + " dB, range " + String(p.mine.range, 1) + " dB"
                                    : "Nothing learned yet", 20, 78, 600, 20, Justification::centredLeft); // v17: inside the panel like the Song tab
            g.setColour(Colour(0xff4aa8ff));
            if (p.mine.valid)
                for (int b = 0; b < bands; ++b)
                {
                    float h = jlimit(2.0f, 84.0f, 42.0f + p.mine.db[b] * 1.4f);
                    g.fillRect(24.0f + b * 21.5f, 176.0f - h, 15.0f, h);
                }
        }
        if (panelOpen != 0)
        {
            g.setColour(Colour(0xff05050a)); g.fillRect(getLocalBounds()); // v15: fully opaque, nothing draws through
            Rectangle<float> r { 48.0f, 56.0f, 544.0f, 552.0f };
            g.setColour(Colour(0xff14141e)); g.fillRoundedRectangle(r, 14.0f);
            g.setColour(Colour(0xff4aa8ff)); g.drawRoundedRectangle(r, 14.0f, 1.5f);
            g.setColour(Colours::white); g.setFont(FontOptions(20.0f).withStyle("Bold"));
            g.drawText(panelOpen == 1 ? "Auto-Tune Pro 11" : panelOpen == 2 ? "Built-in Auto-Tune" : "More controls", 72, 70, 380, 28, Justification::centredLeft); // v21 panel 3
            g.setColour(Colour(0xff4aa8ff)); g.setFont(FontOptions(11.0f).withStyle("Bold"));
            g.drawText("go listen to pradaxshay rn or else", 72, 100, 380, 14, Justification::centredLeft);
        }
    }
    void setPanel(int which)
    {
        if (which != 0) p.stopPreview(); // v18: no preview blaring under a settings panel
        panelOpen = which;
        const bool openPanel = which != 0;
        panelClose.setVisible(openPanel);
        panelKey.setVisible(which == 1 || which == 2); panelScale.setVisible(which == 1 || which == 2);
        panelVoice.setVisible(which == 1 || which == 2); panelAutoKey.setVisible(which == 2); // v18: Auto Key is Built-in only, hidden in Pro 11 panel
        panelNote.setVisible(openPanel); panelKeyLabel.setVisible(which == 1 || which == 2);
        for (int i = 0; i < 7; ++i) { panelSliders[i].setVisible(which == 1 || which == 2); panelLabels[i].setVisible(which == 1 || which == 2); }
        for (int i = 0; i < 5; ++i) { trimSliders[i].setVisible(which == 3); trimLabels[i].setVisible(which == 3); } // v21
        saveFitBtn.setVisible(which == 3); exportBtn.setVisible(which == 3); undoBtn.setVisible(which == 3); exportSoloBtn.setVisible(which == 3); exportDryBtn.setVisible(which == 3); panelInfo.setVisible(which == 3); // v21 extras + v22 ref export
        // v12: main controls must not draw through the settings panel.
        for (Component* c : std::initializer_list<Component*> { &tabs[0], &tabs[1], &tabs[2], &open, &play, &learn, &save, &load,
                                                               &bypass, &keyDown, &keyVal, &keyUp, &scaleVal, &useSongKeyBtn, &status, &info, &source, &flip, &reset, &modeBox, &tuneModeBox, &list, &vocalVol, &vocalVolLabel, &beatKeyLabel,
                                                               &pro11Btn, &builtinBtn, &tune, &moreBtn }) // v21: More button hides under any panel
            c->setVisible(! openPanel);
        for (int i = 0; i < 9; ++i) if (i != 5) { knobs[i].setVisible(! openPanel); labels[i].setVisible(! openPanel); }
        panelKeyLabel.setText(which == 1 ? "Beat Key / Scale / Voice Type (match in Antares)"
                                         : "Beat Key / Scale / Voice Type / Auto Key (Built-in only)", dontSendNotification);
        if (which == 1)
            panelNote.setText("Match these in Auto-Tune Pro 11: F9 (Mixer) > Insert 6 > Slot 1. VoiceFit cannot move Antares knobs "
                              "from Insert 10; this panel saves/shows the exact settings. Suggested Retune: "
                              + String(p.suggestedRetune()) + " (estimated). Key/Scale are your beat key.", dontSendNotification);
        else if (which == 2)
            panelNote.setText("These drive the Built-in tuner directly (Auto Key included, Built-in only). Tune Strength is the main-screen knob; "
                              "Retune 0-6 = hard snap, 20+ = glide. Best first on a dry vocal.", dontSendNotification);
        else if (which == 3)
            panelNote.setText("Trims around the fitted sound, saved in state and presets. 0 = fitted (Gap Cleanup 50 = fitted). "
                              "A fresh fit keeps your trims; Reset to fit puts them back to neutral.", dontSendNotification); // v21
        resized(); repaint();
    }
    void resized() override
    {
        for (int i = 0; i < 3; ++i) tabs[i].setBounds(356 + i * 90, 12, 86, 28);
        pro11Btn.setBounds(356, 44, 150, 24); builtinBtn.setBounds(512, 44, 112, 24); // v15: labels fit, no overlap
        panelClose.setBounds(504, 70, 64, 28);
        panelNote.setBounds(72, 118, 496, 56);
        panelKeyLabel.setBounds(72, 178, 496, 18);
        panelKey.setBounds(72, 198, 72, 30); panelScale.setBounds(152, 198, 104, 30);
        panelVoice.setBounds(264, 198, 148, 30); panelAutoKey.setBounds(420, 198, 148, 30);
        for (int i = 0; i < 7; ++i)
        {
            const int y = 240 + i * 48; // v17: last slider clears the panel bottom with margin
            panelLabels[i].setBounds(72, y, 158, 30);
            panelSliders[i].setBounds(238, y, 330, 30);
        }
        for (int i = 0; i < 5; ++i) // v21 trims: same rows, last ends y=462, panel bottom 608
        {
            const int y = 240 + i * 48;
            trimLabels[i].setBounds(72, y, 158, 30);
            trimSliders[i].setBounds(238, y, 330, 30);
        }
        saveFitBtn.setBounds(72, 478, 180, 30); exportBtn.setBounds(260, 478, 180, 30); undoBtn.setBounds(448, 478, 120, 30); // v22: rows tightened for the ref-export row, inside panel, no overlap
        exportSoloBtn.setBounds(72, 514, 244, 30); exportDryBtn.setBounds(324, 514, 244, 30); // v22 ref vocal export row
        panelInfo.setBounds(72, 550, 496, 46); // v22 fit-confidence readout, panel bottom 608
        open.setBounds(16, 190, 90, 28); play.setBounds(112, 190, 90, 28); learn.setBounds(208, 190, 140, 28);
        source.setBounds(354, 190, 140, 28); bypass.setBounds(500, 190, 124, 28);
        status.setBounds(16, 226, 608, 22); info.setBounds(16, 248, 608, 22);
        vocalVolLabel.setBounds(20, 286, 132, 32); vocalVol.setBounds(154, 286, 466, 32);
        tune.setBounds(0, 0, 0, 0); beatKeyLabel.setBounds(164, 328, 76, 30); // v17: no truncated label, wider song-key button
        keyDown.setBounds(244, 328, 30, 30); keyVal.setBounds(278, 328, 52, 30); keyUp.setBounds(334, 328, 30, 30);
        scaleVal.setBounds(368, 328, 84, 30); useSongKeyBtn.setBounds(456, 328, 168, 30);
        tuneModeBox.setBounds(16, 328, 140, 30);
        flip.setBounds(164, 362, 110, 24); modeBox.setBounds(282, 362, 90, 24); moreBtn.setBounds(380, 362, 110, 24); reset.setBounds(498, 362, 126, 24); // v21: More controls fills the empty 372..498 slot, no overlap
        list.setBounds(160, 104, 320, 28); save.setBounds(210, 142, 100, 30); load.setBounds(330, 142, 100, 30);
        for (int i = 0; i < 9; ++i)
        {
            if (i == 5) continue; // Vocal Volume is the big slider above
            const int slot = i < 5 ? i : i - 1;
            const int x = 42 + (slot % 4) * 148, y = 392 + (slot / 4) * 128;
            labels[i].setBounds(x, y, 120, 18); knobs[i].setBounds(x, y + 18, 120, 92);
        }
        if (panelOpen == 0)
        {
            open.setVisible(tab == 0); play.setVisible(tab == 0);
            source.setVisible(tab == 0); list.setVisible(tab == 1); learn.setVisible(tab != 1); save.setVisible(tab == 1); load.setVisible(tab == 1);
        }
    }
private:
    static String regionTime(float sec)
    {
        char buf[16];
        regionFormatSec(sec, buf, int(sizeof(buf)));
        return String(buf);
    }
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
        source.setButtonText(p.refHear.load() == 1 ? "Ref: Vocal solo" : p.refHear.load() == 2 ? "Ref: Vocal dry-ish" : "Ref: Song"); // v21 compare source
        {
            const ScopedLock sl(p.lock);
            // v18 P0: warnings FIRST (they were clipped off the end), info
            // line shortened and shows the ACTUAL panel values.
            const String warn = String(p.fftOk.load() ? "" : "FFT CHECK FAILED  |  ")
                              + (p.eqFallback.load() ? "EQ FALLBACK (flat) - refit  |  " : "");
            status.setText(warn + (p.busy == 1 ? (p.isoProgress.load() >= 0
                                        ? "Pulling out the vocal (Spleeter) " + String(p.isoProgress.load()) + "% - Play ref button cancels"
                                        : "Pulling out the vocal")
                           : p.busy == 2 ? "Fitting to your voice"
                           : p.learning ? "Waiting for your voice: sing dry, then press Stop"
                           : p.error.isNotEmpty() ? p.error : ! p.ref.valid ? "Open or drop a song"
                           : ! p.mine.valid ? "Waiting for your voice: press Learn"
                           : "Fitted"
                              + (p.songDurSec.load() > 0.0f && p.regionEndSec.load() - p.regionStartSec.load() >= 8.0f
                                     ? " region " + regionTime(p.regionStartSec.load()) + "-" + regionTime(p.regionEndSec.load())
                                     : String())
                              + " | key " + VoiceFit::keyName(p.fitKeyPublic)
                              + " " + String(roundToInt(p.conf * 100)) + "%"
                              + (p.halvesAgree.load() ? " agree" : " disagree")
                              + (p.keyGate() ? "" : " weak")
                              + " | hard " + String(roundToInt(p.hardness.load() * 100)) + "%"
                              + " | echo " + String(roundToInt(p.delayEst.load() * 1000.0f)) + "ms "
                              + (p.delaySrc.load() == 3 ? "tempo guess"
                                 : p.delaySrc.load() >= 1 ? "measured" : "no echo found")
                              + (p.isoMode.load() == 1 ? " | iso Spleeter" : " | iso basic")), dontSendNotification);
            // v20: fitted estimates on the status tooltip (no layout
            // change) so a fit can be logged for acceptance --knobs-json
            // and divergence between references can be checked, not guessed.
            status.setTooltip("Fitted estimates (refit to land v23 ranges): space "
                + String(p.spaceEst.load(), 2) + " widthEst " + String(p.widthEst.load(), 2)
                + " brightGap " + String(p.brightGap.load(), 1) + " dB"
                + " | knobs reverb " + String(p.reverbAmt->get(), 2)
                + " delay " + String(p.delayAmt->get(), 2)
                + " drive " + String(p.driveAmt->get(), 2)
                + " width " + String(p.width->get(), 2)
                + " deess " + String(p.deess->get(), 2)
                + " air " + String(p.air->get(), 2)
                + " formant " + String(roundToInt(p.formant->get()))
                + " | trims bright " + String(roundToInt(p.brightness->get()))
                + " gap " + String(roundToInt(p.gapCleanup->get()))
                + " width " + String(roundToInt(p.widthTrim->get()))
                + " echo " + String(roundToInt(p.echoTrim->get()))
                + " punch " + String(roundToInt(p.punch->get()))); // v21 loggable trims
            const int tmIdx = p.tuneMode->getIndex();
            const String beatKey = p.key->choices[p.key->getIndex()] + " " + p.scale->choices[p.scale->getIndex()];
            const String panelVals = "Retune " + String(roundToInt(p.retuneSpeed->get()))
                                   + " Flex " + String(roundToInt(p.flexTune->get()))
                                   + " Humanize " + String(roundToInt(p.humanize->get()))
                                   + " Mix " + String(roundToInt(p.tuneMix->get()));
            const String meters = "  |  pk " + String(p.inPeakDb.load(), 0) + "/" + String(p.outPeakDb.load(), 0)
                                + " lim -" + String(p.limGrDb.load(), 1);
            const String audioWarn = p.inPeakDb.load() > -0.3f ? "INPUT CLIPPING  |  "
                                   : p.limClampDb.load() > 0.1f ? "LIMITER CLAMP +" + String(p.limClampDb.load(), 1) + " dB  |  "
                                   : p.limGrDb.load() > 3.0f ? "SQUASHING lim -" + String(p.limGrDb.load(), 1) + "  |  " : "";
            info.setText(audioWarn + (tmIdx == 1 ? "BEAT KEY " + beatKey + "  |  Antares: " + panelVals + " (F9>Insert 6>Slot 1)"
                         : tmIdx == 2 ? "BEAT KEY " + beatKey + " (manual)  |  tuning off"
                         : "BEAT KEY " + beatKey + (p.autoKey->get() ? " (Auto Key Built-in ON)" : " (manual)")
                             + "  |  Str " + String(p.strength->get(), 2) + " " + panelVals) + meters, dontSendNotification);
            auto setBtn = [](TextButton& b, const String& t) { if (b.getButtonText() != t) b.setButtonText(t); };
            setBtn(keyVal, p.key->choices[p.key->getIndex()]);
            setBtn(scaleVal, p.scale->choices[p.scale->getIndex()]);
            setBtn(modeBox, p.mode->choices[p.mode->getIndex()]);
            setBtn(tuneModeBox, p.tuneMode->choices[p.tuneMode->getIndex()]);
            setBtn(panelKey, p.key->choices[p.key->getIndex()]);
            setBtn(panelScale, p.scale->choices[p.scale->getIndex()]);
            setBtn(panelVoice, p.voiceType->choices[p.voiceType->getIndex()]);
            setBtn(panelAutoKey, p.autoKey->get() ? "Auto Key: On" : "Auto Key: Off");
            setBtn(useSongKeyBtn, p.fitKeyPublic >= 0
                       ? "Use song key " + VoiceFit::keyName(p.fitKeyPublic) + " (" + String(roundToInt(p.conf.load() * 100)) + "%)"
                       : "Use song key (fit a song first)");
            useSongKeyBtn.setEnabled(p.fitKeyPublic >= 0);
            learn.setButtonText(p.learning ? "Stop" : p.mine.valid ? "Relearn" : "Learn my voice");
            undoBtn.setEnabled(p.hasUndo()); // v21
            exportSoloBtn.setEnabled(p.hasRefVocal()); exportDryBtn.setEnabled(p.hasRefVocal()); // v22: no fit, no export
            if (panelOpen == 3) // v21 fit-confidence readout, honest isolation stage
                panelInfo.setText(! p.ref.valid ? "No fit yet. Open or drop a reference song, then Play ref to compare."
                    : "Fit: key " + VoiceFit::keyName(p.fitKeyPublic) + " " + String(roundToInt(p.conf.load() * 100)) + "%"
                      + (p.halvesAgree.load() ? " agree" : " disagree") + " | hard " + String(roundToInt(p.hardness.load() * 100)) + "%"
                      + " | echo " + String(roundToInt(p.delayEst.load() * 1000.0f)) + "ms "
                      + (p.delaySrc.load() == 3 ? "tempo guess" : p.delaySrc.load() >= 1 ? "measured" : "no echo found")
                      + "\nEstimates: space " + String(p.spaceEst.load(), 2) + " width " + String(p.widthEst.load(), 2)
                      + " brightGap " + String(p.brightGap.load(), 1) + " dB"
                      + " formant " + String(roundToInt(p.formant->get())) + " drive " + String(p.driveAmt->get(), 2)
                      + (p.isoMode.load() == 1
                            ? "\nIsolation: Spleeter beat-remover. Dry-ish = approximate, baked fx cannot truly be removed."
                            : "\nIsolation: basic (some beat leaks)" + (p.isoNote.isNotEmpty() ? " - " + p.isoNote : String()) + ". Dry-ish = approximate, baked fx cannot truly be removed."),
                    dontSendNotification);
        }
        play.setButtonText(p.busy == 1 ? "Cancel" : p.playing ? "Stop ref" : "Play ref"); // v21 preview A/B; v23 Cancel while fitting
        tune.setButtonText("Tuning"); tune.setVisible(false);
        // paint() only draws static song/voice graphics: repaint on transitions
        // (busy/playing/tab), not 10x/sec forever.
        if (regionMsgTicks > 0 && --regionMsgTicks == 0) repaint(12, 72, 616, 112);
        const float durNow = p.songDurSec.load();
        const bool active = p.busy != 0 || p.playing;
        if (active || wasActive || tab != lastTab || panelOpen != 0 || durNow != lastSongDur) repaint();
        wasActive = active; lastTab = tab; lastSongDur = durNow;
    }
    VoiceFit& p;
    int tab = 0, lastTab = -1;
    bool wasActive = true;
    TextButton tabs[3], open { "Open" }, play, learn, source, flip { "Relative key" }, reset { "Reset to fit" }, save { "Save" }, load { "Load" }, tune, bypass { "A/B Bypass" }; // v21: existing level-matched bypass, labelled as the A/B compare it is
    TextButton keyDown, keyVal, keyUp, scaleVal, modeBox, tuneModeBox, useSongKeyBtn; // steppers/cycles, no popups
    TextButton pro11Btn, builtinBtn, panelClose, panelKey, panelScale, panelVoice, panelAutoKey;
    TextButton moreBtn, saveFitBtn, exportBtn, undoBtn, exportSoloBtn, exportDryBtn; // v21 + v22 ref vocal export
    Label panelInfo; // v21 fit-confidence readout (More panel)
    Label panelNote, panelKeyLabel, panelLabels[7], trimLabels[5];
    Slider panelSliders[7], trimSliders[5];
    OwnedArray<SliderParameterAttachment> panelSa, trimSa;
    std::unique_ptr<ButtonParameterAttachment> aka;
    int panelOpen = 0; // 0 none, 1 Pro 11 settings, 2 Built-in settings, 3 More controls (v21)
    // v20 region drag state (message thread only)
    bool regionDragging = false;
    float dragStartX = 0.0f, dragCurX = 0.0f, dragMaxTravel = 0.0f;
    String regionMsg;
    int regionMsgTicks = 0;
    float lastSongDur = -1.0f;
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
