# VoiceFit v15 (offline prep; v14 build #16 staged in Downloads, awaiting UAC install + FL test)

## v15 changes (UI + safe guards, no sound-default change)
- Settings panels fully opaque; main controls hidden while panel open; header settings buttons no longer overlap waveform panel; beat-key row spaced out. Mock screenshots in your_files/voicefit/voicefit-v15-ui-*-mock.jpg (geometry proof only; real FL screenshot after install).
- Preview clamp, stale-song preview cleared on preset load, corrupt zero-profile rejected, Vocal Volume tooltip knee +6.
- acceptance.py: air 7-10k band + pass/fail targets. Do not change sound defaults until v14 FL render measured.

# VoiceFit v14 notes

## What changed in v14

Measured against Nettspend reference vs usual/v11/Retune stems: loud phrases were traded for reverb/delay tails, 300-500Hz shoulder was biggest tone miss, presence overshot while 7-10k air was light and 12-16k fizz was 3x, width/space over-applied, Retune0 closest to Nettspend hardness (suggested Retune 2).

- Loud-frame auto-level only; Reset/fresh fit Amount 0.40, Vocal Volume +1.5dB, knee +6dB.
- EQ: mud/shoulder cut deeper, body restored, presence cap 1.5dB, 7-10k air may lift, 10k+ cut-only, deeper fizz guard; Air band 7-10k, fitted Air cap 0.35 with De-ess 0.55-0.65.
- Less space/width: reverb/delay/width fits and Lead caps down, ducking stronger.
- Gentler comp (threshold +12, ratio cap 1.3, release 55-110ms). Hard references Built-in Tune strength 1.00.
- Safety/UI: non-finite reference/learn sanitised, FFT check failure no longer fits, fresh fit resets panel contamination, status warnings no longer clipped, Auto Key honesty, Antares checklist in info line, reset() clears tails, tail 4s, bogus sample-rate guard.
- State/parameter ids unchanged; v2-v13 states load. Installed v11 untouched; v13 staged binary still in Downloads. Build v14 green + FL test before installing; acceptance: loud p95 within 0.5dB usual, gap p10 <= usual+6, side/mid -16±2, shoulder <=26%, mud <=13%, body >=25%, presence 5.5-6.5%, air 2.2-3.0%, fizz <=0.7%, TP <=-1.5, tuning R>=0.82 plateau>=0.78.

# VoiceFit v13 notes

## How to use it (read this first)

VoiceFit sits **gently on top of your intact usual vocal chain**, as the last
level-changing effect on the vocal insert — not replacing that chain. Keep your usual
preset exactly as it is, put Auto-Tune Pro 11 before VoiceFit (default mode), then:

1. Open/drop the reference song. It fits automatically if your voice is already learned.
   **Refit (or press Reset to fit) after updating**: the new fitted defaults below only
   land on a fresh fit/Reset. Loading an old preset/project keeps its saved knob values,
   although the new processing (parallel space, post-Air guard, EQ caps) still applies.
2. **Amount 0.30–0.50** on top of your usual chain (0.50 is the Reset-to-fit default).
   Only go 0.6–0.8 if VoiceFit is the *only* chain on a dry vocal.
3. **Vocal Volume** (big slider, -12 to +12 dB) is your level control. Auto-level already
   targets louder than the input; Vocal Volume is on top of that. Above +4 dB it
   soft-knees (slope 0.55, so +6 ≈ +5.1 effective, +12 ≈ +8.4): measured on the v9
   renders, +6 dB of raw gain bought only +0.37 LUFS in the full mix and clipped 6% of
   stem samples — past that point gain is limiter squash, not loudness. It always still
   makes the voice louder; it just stops pretending +12 is +12.
4. **BEAT KEY is manual and always wins.** Set it with the `<` `>` steppers to your beat
   (click the scale button to cycle Major/Minor/Chromatic), and set Pro 11 to the same.
   A fit **never** changes the beat key — not in Pro 11, not in Built-in, not on Reset,
   whatever the song-key confidence. The fitted song key is a reference estimate in the
   status line; the only way it becomes the beat key is you pressing
   **Use song key … (confidence %)**.
5. **Watch the meters** in the info line: `pk in/out dB lim -X`. VoiceFit's own output
   ceiling is -1.74 dBFS and cannot clip at the plugin output. If a rendered stem still
   clips, gain **after** VoiceFit (insert fader, master, render normalise) added it —
   keep VoiceFit last with no gain after it. `INPUT CLIPPING` means the signal arriving
   at VoiceFit is already at 0 dBFS; `SQUASHING` means the limiter is eating >3 dB
   (lower Vocal Volume, or the beat/master is eating the headroom).
6. A/B with Bypass (level-matched after a few seconds of singing).
7. **Built-in tuning is best FIRST on a dry vocal**, before your usual chain. Inside
   VoiceFit it already runs first, but if VoiceFit sits after a wet usual chain it has
   to tune reverbed/processed audio, which smears it. Pro 11 mode (default) is the
   on-top-of-usual-chain mode and never double-tunes.
8. Honest limit: over a sub-heavy beat the voice cannot sit where a reference vocal
   sits by vocal gain alone. On the measured Slow Talk section the beat's sub was 64%
   of full-mix power vs 19% in the reference song; that gap is beat balance/master
   headroom, not a vocal-chain setting. Turning the beat/sub down a few dB does more
   than any knob here. (No beat-duck sidechain in this version — see Risks.)

Reset to fit restores Amount 0.50, Vocal Volume 0, and the fitted defaults below. It
does not touch the beat key.

## What changed in v13 (code-review fixes, no new controls)

Parameter ids/order/ranges and the state format are **unchanged** (magic
`0x56460011`, 24 parameters): v2–v12 states/presets load in v13, and v13
states load in v12. Pro 11 stays the default tuning mode, the beat key stays
manual, Vocal Volume and the auto-level target are untouched — the voice does
not get quieter. Refit/Reset after updating to land the new fitted
space/delay defaults; loading an old preset keeps its saved knobs.

- **PSOLA ring buffer**: ring 8192 → 32768 samples (latency unchanged). At
  8192, a host block over ~5888 samples overwrote dry audio before the final
  loop read it, a long low-pitch/Formant grain could read stale audio from
  one ring wrap ago and write into already-output slots (ghosting back one
  wrap later). Grains now never read past the newest sample or write into
  output slots, stale analysis marks are pruned, and the nearest-mark search
  is shorter. Detector lag trim: the period blends toward the centre frame
  when it agrees with the centred median within 3% (bounded shift);
  `PSOLA_LAT` is unchanged because the centred median is what measured
  9 cents vs 32 cents causal offline — live monitoring through the plugin
  still adds ~52 ms at 44.1 kHz, host delay compensation covers playback.
- **Old-state panel defaults**: loading a v2–v10 state/preset now resets
  parameters that did not exist in that version (panel controls; in v2 also
  strength/de-ess/air/mode/tuneMode) to their defaults instead of inheriting
  the previous preset's values — an old preset can no longer inherit
  Auto Key On or Retune 0. Stored tuning offset is clamped to ±10 cents at
  load, matching the applied limit.
- **Limiter / true peak**: ceiling -1.62 → **-1.74 dBFS**, inter-sample
  estimate 8 → 16 taps, lookahead 2 → 3 ms (reported latency +48 samples at
  44.1 kHz, constant across modes). Only peaks above the ceiling move;
  auto-level/Vocal Volume are not turned down. Standalone synthetic test
  (hot 997 Hz + 12.3 kHz, bursts): approx true peak -1.36 → -1.57 dBTP at
  44.1 kHz. Gain **after** VoiceFit (insert fader, master, render
  normalise) can still push a stem over 0 dBTP — keep VoiceFit last with no
  gain after it.
- **Mud / tone / dynamics**: mud EQ upper bounds 0.5 dB deeper pre-Amount
  (sub -1.5, 120–300 Hz -2.5, shoulder -1.0; ~0.35 dB at Amount 0.5),
  distortion delta high-passed at 300 Hz (no mud refill), reverb send
  high-pass 250 → 300 Hz, compressor ratio cap 1.8 → 1.5. De-ess/guard
  detector time constants are now sample-rate correct (identical at
  44.1 kHz).
- **Space estimation**: fitted Delay follows echo evidence
  (`0.04 + 0.05·space + 0.13·delayConf`, cap 0.22) instead of a 0.08 floor
  that invented delay on dry references; fitted Reverb floor 0.14 → 0.12
  with a wider space range; fitted Width floor 0.16 → 0.14.
- **Minimum-phase EQ fallback**: the whole IR is validated (finite taps,
  sane h[0]/energy/DC) before any of it loads. The old loop could load a
  partial IR, or flat EQ silently while still claiming a fit; now a failed
  design loads a clean delta and the status line shows
  `EQ FALLBACK (flat) - refit`.
- **Hardness estimator cost**: window tables instead of `cos()` per sample
  per frame (key/bass/hardness analysis), scratch buffers hoisted, candidate
  harmonic bins precomputed (was 581 `pow()` per frame), silent YIN frames
  skipped, and references over ~6M samples stride the HPS hop wider
  (per-frame maths identical; the ~4.9M-sample Nettspend anchor is
  unchanged). Analysis still runs on the background thread; no allocation
  or file I/O was added to the audio thread.

Not changed on purpose: PSOLA latency (see above), beat-key rules, Pro 11
panel honesty (it still cannot move Antares knobs), Amount/Vocal Volume
behaviour, and every parameter id.

## What changed in v12

Merge candidates from the Claude v4 comparison (its v4 was based on v3 and is
not installed; these ideas were re-implemented on v10):

- **Minimum-phase EQ**: cepstral conversion keeps the exact fitted bin
  magnitudes, puts ~95% of IR energy at sample 0, removes the 512-sample
  centred-FIR latency and its pre-ringing. Reported latency drops by 512
  samples (~11.6 ms at 44.1 kHz) in every mode; bypass alignment updated.
- **Beat-spectrum subtraction**: frames the vocal-dominance weight distrusts
  (sub/mud-heavy) measure the leaked beat spectrum inside the isolate; their
  per-band median power is subtracted from the vocal profile (most in
  sub/mud, least in air, floored at 8% of vocal power). A dry learn take has
  few such frames, so it self-scales to ~nothing there.
- **Per-band EQ confidence**: bands whose level swings wildly across vocal
  frames (hats, 808 harmonics) have their profile deviation shrunk toward
  neutral, so the match asks less of untrustworthy bands. Folded into the
  stored profile shape; state/preset format unchanged.
- **Harder autotune**: Shayan heard v10 as not hard enough. Root cause: the
  hardness estimator read Nettspend at 0.35 (Tune 0.71, suggested Retune 21).
  Replaced with a calibrated 4-term estimator (harmonic-sum F0 + spectral
  top-2 + YIN F0 + plateau): Nettspend now reads hardness ~0.95, Tune ~0.98,
  suggested Retune 2; a raw vocal reads ~0.05. Built-in retune smoothing is
  faster, note hysteresis 1-3 cents, correction deadband near zero at hard
  strength.
- **Auto-Tune settings panels**: "Auto-Tune Pro 11 settings" and "Built-in
  settings" buttons open a pro-autotune-style panel (Key, Scale, Retune
  Speed, Flex Tune, Humanize, Natural Vibrato, Formant, Tracking, Mix,
  Voice Type, Auto Key). Built-in controls drive the engine directly.
  Pro 11 panel saves/shows the exact settings to match in Antares
  (F9 Mixer > Insert 6 > Slot 1) and says plainly that VoiceFit cannot move
  Antares knobs from Insert 10. The old "Auto-Tune Pro 11" mode button only
  cycles tuning mode; it never opened Antares.
- **Interface**: cleaner Chainpull-dark panels, readable bold knob labels,
  highlighted Vocal Volume panel, bigger window (640x660), and at the top:
  "go listen to pradaxshay rn or else".
- **Target-note grain spacing**: Built-in PSOLA synthesis marks advance on a
  smoothed target-period grid (snap on real note jumps) instead of raw
  detected-period jitter, so grains stop combing at transitions.

Everything else from v10 is kept: intact usual chain, Pro 11 default with no
double-tuning, beat key manual/never overwritten, Vocal Volume -12..+12 dB,
parallel space, post-Air guard, EQ caps, parameter ids/order/ranges for existing controls unchanged; new panel
parameters are appended with a new state magic (v2-v10 states/presets
still load with panel defaults).

## What changed in v10 (from the v9 measurements, `v10-analysis.md`)

Everything from v9 is kept (beat key manual/never overwritten, stepper buttons,
Pro 11 default with no double-tuning, Vocal Volume, latency unchanged and constant
across modes, parameter ids/order/ranges unchanged, state format unchanged from the
earlier v10 draft — v2–v9 states/presets still load, `voice.bin` unchanged).
The v9 renders measured: mud-heavy and body-light vs the reference vocal estimate,
3–7 kHz hot with spiky sibilance, space/width knobs scaled into inaudibility while
tails were raised ~15 dB, Built-in tuning ~29 cents flat, and stems clipping after
the plugin. This revision targets those, in order:

### Fit profile decontamination (the mud inversion)

- **Vocal-dominance frame weighting**: analysis frames are weighted by how much of
  their power is in the vocal band (300 Hz–7 kHz) minus sub/mud share. The coherence
  isolate of a full song is centred-beat leakage even in loud frames (measured mud
  48.9% of profile power), so loudness gating alone was fitting the beat. 808/kick
  frames are downweighted, not deleted. A dry learn take is vocal-dominant in nearly
  every frame, so its weights stay near-uniform and the match stays like-for-like.
  Crest (the distortion proxy) is now read from the vocal-dominant half of frames.
- **Weighted median only**: the 50/50 blend with the mean-power profile is gone; a
  few loud drum frames dominated the mean half.
- **Match re-centred on the vocal core (300 Hz–3 kHz)**: profiles are mean-normalised
  over all bands, so a mud-contaminated reference depresses every other band and the
  match reads body/presence as needing less and mud as needing more. Shape relative
  to the core is the trustworthy part; 120–300 Hz is excluded from the fit target
  and handled by rule (below). The brightness gap's low reference is now body
  (300–1000 Hz), not mud.

### EQ caps/floors

- Mud upper bounds are **negative** (<120 Hz: -8…-1 dB, 120–300 Hz: -8…-2,
  300–500 Hz: -5…-0.5, pre-Amount). The old code subtracted a mud bias and then
  clamped to 0, so a contaminated profile asking for +5 dB of mud got exactly 0 —
  no cut at all. Now fitted mud is always cut a little.
- Body 500 Hz–1 kHz protected (-2…+2); clarity 1–3 kHz may lift to +3.5 (it measured
  light); presence 3–7 kHz capped at 2.5 dB and air 7 kHz+ at 3 dB (was 4.5/5),
  and the +0.5/+1 dB presence/air **floors are removed** — they forced brightness
  onto an already-bright chain.
- Lead HPF ~90 Hz (12 dB/oct, scaled with Amount, Amount 0 = off) and a >14 kHz
  fizz rolloff in the EQ curve (16 k+ share measured 25x the reference estimate).

### Air / de-ess

- Fitted Air cap 0.45 → **0.25**, formula 0.07·gap → 0.04·gap. Air is a remainder,
  not a second presence lift. The Air band is now band-limited (6 kHz HP + 12 kHz
  LP) so it lifts 6–12 kHz instead of spraying fizz.
- Fitted De-ess **0.45–0.55** (was 0.34–0.50), decoupled from Amount
  (0.6+0.4·Amount), lower threshold, deeper cap.
- **Post-Air HF guard**: a second de-esser after drive and Air (the old order let
  both re-brighten sibilance after it was controlled). Strength follows the De-ess
  knob/Air; wet path only, bypass untouched.

### Space audible but clean (parallel, decoupled from Amount)

Space/width/de-ess now scale by 0.4+0.6·Amount instead of Amount: v9 scaled
already-tiny fitted values by 0.5 again (delay wet -32 dB, reverb wet/dry ≤ -20 dB,
Haas side 0.016). Fitted defaults are in audible ranges: Reverb 0.14–0.28,
Delay 0.08–0.22, Width 0.16–0.30.

- **Reverb is parallel**: dry stays 1.0 (was dryLevel 0.5 in series, halving the
  lead while auto-level re-amplified tails). Send is predelayed ~30 ms,
  band-limited 250 Hz–6 kHz, ducked under the vocal envelope; wet capped
  (Lead 0.18 / Double 0.09 / Adlib 0.30); room 0.45–0.65, damping ~0.5.
- **Delay repeats are band-limited 300 Hz–3.5 kHz including the first repeat**
  (the wet output is the filtered signal now), feedback capped 0.42, wet capped
  (Lead 0.16 / Double 0.08 / Adlib 0.28) and ducked under the vocal.
- **Width is wet-side + presence-side**: the Haas side signal is the delay+reverb
  wet sum plus a 1.8–7 kHz band of the lead. The dry lead and everything low stay
  centred (the reference mix's width is doubles/adlibs/beat, not the lead).
  Double stays near-centred, Adlib widest.
- **Distortion is parallel and gentler**: 1+3.5·drive·Amount into tanh, blended
  at ≤32% and lowpassed at 7 kHz; fitted cap 0.22. Drive 0 is truly clean.
- Compressor gentler (threshold +3 dB vs v9 formula, ratio term capped 1.8,
  shorter release) so dynamics/tails are less squashed and gap contrast returns.

### Built-in tuning (was ~29 cents flat)

- Fitted strength for hard-character references (hardness ≥ 0.4) is now
  **0.88–1.0** (was ~0.78 at hardness 0.5, leaving 22% of every error).
  Soft references still fit soft.
- **Applied tuning offset clamped to ±10 cents** whatever the fit or an old
  preset/state holds (the estimate comes from a beat-contaminated isolate; a -30c
  estimate flattens every note by exactly the measured amount).
- Correction fade 0–4 cents and note hysteresis 3 cents at hard strength
  (was fixed 4–12c fade / 7c hysteresis leaving a flat residue), scaling back
  to the gentler values at soft strength.
- Epoch-snapped PSOLA marks, log-domain ratio smoothing and voiced-gap hysteresis
  from the earlier v10 draft are kept. Latency unchanged.

### Level / clipping honesty

- Limiter ceiling -1.5 → **-1.62 dBFS** (small margin for inter-sample estimate
  error), still hard-clamped at the plugin output. Stems clipping after that are
  downstream gain — see the meters note above.
- Input peak / output peak / limiter-GR meters with `INPUT CLIPPING` /
  `SQUASHING` warnings in the info line.
- Vocal Volume soft-knee above +4 dB (see How to use). Auto-level target is
  unchanged (fitted = input + 5·Amount dB, -18 dBFS RMS floor): the voice should
  never come out quieter than it went in, and with parallel reverb the wet level
  it measures is honest, so makeup gain no longer re-amplifies halved-dry tails.

### Kept from the earlier v10 draft

Profile loudness gate, isolation centre-dominance term, echo-evidence delay
confidence, fitted compressor attack/release, parameter smoothing (~30 ms) and
bypass crossfade, status line fitted values, reference length cap, no allocation
or file I/O on the audio thread (new buffers are prepared in `prepareToPlay`;
oversized host blocks chunk through the reverb buffer and simply get no wet-side
width past the prepared size).

## Risks / not done (read before claiming "better")

- **Not yet measured.** These changes are sized from the v9 analysis; the
  acceptance test is re-rendering the same section loudness-matched (±0.3 LUFS)
  against v9/usual: mud 19–22%, 1.5–7 kHz 12.5–14%, sibilance p95 ≤ 0 dB,
  stem side/mid -16…-18 dB, gap floor ≤ -52 dBFS, crest 10–12 dB, Built-in
  median |dev| ≤ 15c / ≥65% within 25c, unclipped stem TP ≤ -1.5. Until that
  render exists, none of those numbers are claimed.
- Parallel reverb wet gain is coefficient-sized, not ear-measured; if the tail
  washes, turn Reverb down — the dry lead level no longer moves with it.
- Stronger de-ess + post-Air guard can dull consonants on an already-dark take;
  De-ess knob down is the fix, Air up re-arms the guard floor.
- Mud is now always cut a little when fitted, even for a genuinely muddy
  reference or a thin voice; Amount down is the escape.
- No beat-duck sidechain (would change the bus layout), no drive oversampling
  (gentler parallel drive + lowpass instead), no tempo-synced delay, and
  auto-level is still full-band (not K-weighted vocal-band) with no peak-headroom
  cap — the GR meter shows the consequence instead.
- Built-in tuning quality is still judge-by-ear against Pro 11 mode; the
  strength/offset fixes remove the measured systematic flatness, they do not
  make it Antares.

## Honest limits

Real: EQ match (with anti-mud/anti-harsh guardrails), compression,
auto-level relative to the heard input, Vocal Volume, limiter, matched bypass,
remembered voice, auto-named presets, Lead/Double/Adlib, tuning-mode selector.
Approximate: vocal isolation (centred sound; centred beat elements leak, wide/adlib
vocals can still be eaten — analysis isolation, not a clean acapella), song key and
confidence (reference estimate only; beat key authoritative), tuning
offset/hardness and suggested Retune, Built-in autotune quality (judge by ear against
Pro 11 mode), and the reverb/delay/distortion/de-ess/width/space/echo-time estimates
— inferred from crest/space/width proxies, capped for on-top use, not measured copies
of the reference chain. Because the learned voice profile is your dry voice, the EQ
match is "reference vs dry you"; on top of your usual chain the guardrails and low
Amount keep that from double-processing you into mud or harshness. The guardrails
also mean a genuinely muddy or harsh reference will not be copied into mud/harshness.
Not matched from the song: exact reverb decay, exact delay throws, pitch/formant
changes, exact Antares settings. Song audio is not saved in presets or projects.
Relative major/minor share the same notes for tuning.

Presets and voice: user app data folder, VoiceFit. Refitting a song overwrites its preset.
Needs later: AI vocal separation, and an evaluated internal Antares hosting beta (probe first).
