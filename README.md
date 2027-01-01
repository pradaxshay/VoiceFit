# VoiceFit v9

## How to use it (read this first)

VoiceFit sits **gently on top of your intact usual vocal chain**, as the last
level-changing effect on the vocal insert — not replacing that chain. Keep your usual
preset exactly as it is, put Auto-Tune Pro 11 before VoiceFit (default mode), then:

1. Open/drop the reference song. It fits automatically if your voice is already learned.
2. **Amount 0.30–0.50** on top of your usual chain (0.50 is the Reset-to-fit default).
   Only go 0.6–0.8 if VoiceFit is the *only* chain on a dry vocal.
3. **Vocal Volume** (big slider, -12 to +12 dB) is your level control. Auto-level already
   targets louder than the input; Vocal Volume is on top of that.
4. **BEAT KEY is manual and always wins.** Set it with the `<` `>` steppers to your beat
   (click the scale button to cycle Major/Minor/Chromatic), and set Pro 11 to the same.
   A fit **never** changes the beat key — not in Pro 11, not in Built-in, not on Reset,
   whatever the song-key confidence. The fitted song key is a reference estimate in the
   status line; the only way it becomes the beat key is you pressing
   **Use song key … (confidence %)**.
5. A/B with Bypass (level-matched after a few seconds of singing).

Reset to fit restores Amount 0.50, Vocal Volume 0, and the fitted defaults below. It
does not touch the beat key. Loading an old preset/project does not rewrite its
Amount/Air/De-ess to the new defaults — press Reset to fit if you want v9 defaults.

## What changed in v9

### Harshness guard (v8 overshot presence: 15.4% vs 12.3% reference share)

- **Found bug: Air ignored Amount.** Every other effect scaled with Amount, but the
  Air shelf ran full-strength at Amount 0.35. Air is now `Air × (0.35 + 0.65×Amount)`,
  like the de-esser.
- **Fitted Air is smaller**: `clamp(0.07 × brightness gap, 0, 0.45)`, was
  `clamp(0.11 × gap, 0, 0.70)`. The EQ match already lifts 2–12 kHz toward the
  reference; Air is only the remainder, not a second full lift on top.
- **Presence/air EQ boost is capped against the reference**: pre-Amount cap is the
  measured presence gap (2–7 kHz vs 400 Hz–2 kHz, reference minus your voice) + 1 dB,
  hard-capped 4.5 dB (air above 7 kHz: gap + 1.5 dB, hard cap 5 dB). v8 allowed
  7–9 dB. The anti-dark floors stay (a brighter reference still cannot be fitted
  darker than dry), lowered slightly to +0.5/+1.0 dB. 500 Hz–2 kHz boost caps also
  tightened (2.5/3.5 dB); mud rules unchanged (no boost 200–500 Hz, cut-only).
- **De-ess interacts with Air instead of fighting it**: fitted De-ess defaults
  0.30–0.50 (was down to 0.15), the de-esser threshold drops as effective Air rises,
  and Air brings a minimum de-ess with it, so Air cannot make the vocal harsh with
  De-ess at zero. Detector is now stereo with a stereo high band (v8 subtracted
  channel 0's highs from both channels), fast attack / slower release, and extreme
  sibilance may cut slightly deeper (cap 0.65 vs 0.55).
- Drive gentler (5× tanh, was 6×; fitted drive cap 0.30, was 0.35 — crest factor is
  a weak distortion proxy because leaked mastered beat lowers it), reverb wet cap
  0.30 and fitted reverb cap 0.25, width cap 0.32, compressor threshold
  `clamp(learned level + 6, -18, -8)` and ratio cap lower (2.2 term, was 3.0).

### Beat key: no popups, never overridden

- Beat key/scale, Mode and Tuning mode are **stepper/cycle buttons, not ComboBox
  popups**. A popup is a separate OS window that can fail to open, open off-screen,
  or be dismissed by a focus change under remote/PC control, and a half-landed popup
  choice silently changes the key. A stepper click is one deterministic step and the
  current value is always on the button. Parameters (ids, order, ranges) are
  unchanged, so host automation and saved projects are unaffected.
- **A fit never writes the beat key in any mode** (v8 could in Built-in past the
  confidence gate). Reset does not either. Only the explicit **Use song key** button
  copies the fitted key, with its confidence printed on the button. The info line
  always starts `BEAT KEY: F Minor (manual)`. Status now reports halves
  agree/disagree and weak-guess separately instead of conflating them.
- A silent/too-short reference now gives *no* song-key guess instead of "C Major 0%".

### Fit accuracy for an arbitrary reference

- **Profile is mean/median blended**: per-band median sounding frame blended 50/50
  with the mean-power profile, for both reference and learned voice. A few loud
  808/drum or beat-only intro frames dominate a pure mean and drag the fit
  muddy/dark; the median is the typical frame.
- **Isolation adapts to width**: coherence exponent softens coh⁶ → coh⁴ → coh³ when
  the mix itself is wide (low L/R correlation), so a wide/doubled/adlib reference
  vocal is not eaten; centred-lead songs keep coh⁶. Makeup gain targets 0.9× mid RMS
  capped +9 dB (was 0.8×/+6 dB) so a sparse/quiet vocal clears the analysis level
  gates, but never pushes the isolate peak past 0.99 (clipping would fake a low
  crest factor and read as distortion that is not there).
- Mono reference no longer inherits the previous song's width estimate. Reference
  sample rate/channels are validated. Level/range/crest/space estimates are clamped
  to sane bounds everywhere they are produced or loaded.
- Auto-level unchanged in target (input + 5×Amount dB fitted, -18 dBFS RMS floor,
  hold through silence) but makeup cap is +15.6 dB instead of +18 dB into the limiter.

### Built-in tuning, CPU, safety

- Correction fades in from 4 cents instead of stepping at 10 cents (deadband-edge
  warble), and is clamped to 1.5 semitones so a stray period estimate cannot yank a
  grain. Note hysteresis, unvoiced dry-grain bypass and PSOLA are otherwise v8.
- **Pitch detection only runs in Built-in mode** — Pro 11 (default) no longer pays
  PSOLA detector CPU. Switching to Built-in backfills the pitch-frame ring from the
  sample history and clears stale grains, so tuning starts immediately.
- NaN/inf input can no longer poison the convolution/reverb forever (input and
  pre-limiter samples are finite-clamped). State/preset/voice loading sanitises
  every value (NaN parameter → its default, profiles/keys/confidence clamped,
  oversized state rejected). Amount-drag IR reloads are less frequent. Closing the
  plugin waits up to 60 s for a running fit instead of freeing under it.
- **State format v9** (magic `0x56460009`, layout identical to v8). v2–v8 states and
  presets load; `voice.bin` format unchanged. Latency unchanged and constant across
  modes: PSOLA delay + centred EQ FIR (512) + limiter lookahead ≈ 2907 samples
  (66 ms at 44.1 kHz). No allocation or file I/O on the audio thread; mono guarded
  (width has no effect, rest works).

## Honest limits

Real: EQ match (with anti-mud/anti-dark/anti-harsh guardrails), compression,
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
