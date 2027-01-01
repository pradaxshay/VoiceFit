# VoiceFit v8

## How to use it (read this first)

VoiceFit is meant to sit **gently on top of your intact usual vocal chain**, as the last
level-changing effect on the vocal insert — not to replace that chain. Keep your usual
preset exactly as it is, put Auto-Tune Pro 11 before VoiceFit (default mode), then:

1. Open/drop the reference song. It fits automatically if your voice is already learned.
2. **Amount 0.30–0.50** on top of your usual chain (0.50 is the Reset-to-fit default).
   Only go 0.6–0.8 if VoiceFit is the *only* chain on a dry vocal.
3. **Vocal Volume** (big slider, -12 to +12 dB) is your level control. Auto-level already
   targets louder than the input (see below); Vocal Volume is on top of that.
4. **Beat key / Beat scale are manual and always win.** Set them to your beat, and set
   Pro 11 to the same. The fitted **song key is only a reference estimate** shown in the
   status line; a fit never overwrites your beat key in Pro 11 or Off mode. In Built-in
   mode a confident song-key guess (confidence >= 35% *and* both halves of the song agree)
   may set the beat key — check it against your beat anyway. Your beat key is authoritative.
5. A/B with Bypass (level-matched after a few seconds of singing).

Reset to fit restores: Amount 0.50, Vocal Volume 0, and the fitted defaults below.
Loading an old preset/project does **not** rewrite its Amount/Air/De-ess to the new
defaults — press Reset to fit if you want the v8 defaults on an old fit.

## What changed in v8 (the muddy / dark / quiet / wide fix)

Verified v7 failure: fitted on top of the usual chain it came out quieter, muddier,
darker and wider than the chain alone (mud 41.8% vs usual 19%, air 0.7% vs the
reference full mix 7.7%). Causes fixed in code:

- **EQ match can no longer add mud or darkness.** No boost at all in 200–500 Hz
  (cut only, with a -1 dB mud-cut bias), at most +1.5 dB below 200 Hz, and if the
  reference is brighter than your learned voice the 2–12 kHz match gains have a floor
  at/above 0 dB (+0.75 dB at 2–4 kHz, +1.5 dB above 4 kHz, before Amount), so the
  fitted output cannot be darker than the dry input. Presence/air cuts are capped at
  -3 dB even if a reference is darker. Band gains are smoothed (1-2-1, then final-gain
  smoothing) and re-clamped after smoothing and after frequency interpolation, so the
  caps/floors hold at every frequency, not just band centres. This is a guardrail, not
  an exact copy: a genuinely muddy reference will not be copied into mud.
- **EQ Amount is sqrt(Amount)** (0.3 → 55% of the match, 0.5 → 71%, 1 → 100%), so a
  gentle on-top Amount still moves the tone. Reverb/delay/drive/width stay linear in
  Amount, so they stay gentle at low Amount. That is why the default Amount dropped
  from 0.76 to **0.50**: at 0.76 the fx and drive were re-processing an already-finished
  chain; at 0.50 you get most of the EQ, half the fx, and dry+2.5 dB of auto-level.
- **Auto-level is referenced to the input you actually hear** (your usual chain's
  output), not to your learned dry take. Fitted target = input + 5×Amount dB
  (0.3 → +1.5 dB, 0.5 → +2.5 dB, 1 → +5 dB), so at Amount >= 0.3 the fitted vocal is
  never quieter than its input — without v7's +9×Amount demand, which just crushed
  into the limiter. A quiet standalone dry take also gets an absolute floor
  (sounding RMS -18 dBFS). The dry-based auto-gain seed is gone (it slammed the
  limiter on an already-loud chain); gain starts at unity, acquires fast once
  (60 ms), then slews slowly (up 1.2 s, down 0.35 s) and **holds through silence** —
  no pumping between phrases. Limiter ceiling stays -1.5 dBFS with inter-sample peak
  estimate. Vocal Volume still works in every mode, before the limiter.
- **Air now comes from the fit.** Reset/fresh fit set Air from the brightness gap
  (reference-vs-your-voice, 2–12 kHz vs 120–1000 Hz; Air = clamp(0.11 × gap dB, 0, 0.70))
  instead of 0, and De-ess defaults lower as fitted Air rises
  (0.45 - 0.40×Air, floor 0.15) so the de-esser stops fighting the air. The de-esser
  itself is gentler (max cut 0.55 was 0.85, higher threshold, scaled by Amount), and
  the Air shelf moved from 8 kHz to 6 kHz so it lifts 4–7 kHz presence-air, not just fizz.
- **Drive / reverb / delay / width defaults are capped gentler** for on-top use, and a
  fresh fit and Reset to fit now share one defaults function so they cannot diverge:
  drive estimate capped 0.35 with half the tanh drive (6× was 12×), reverb capped
  0.27 with a brighter tail and capped wet level, delay capped 0.08, width capped 0.35
  with a narrower Lead Haas (7 ms, was 12 ms). Lead / Double / Adlib still differ:
  Double is centred and drier, Adlib wider and wetter (both bounded).
- **Compressor is gentler**: threshold `clamp(learned level + 4, -20, -10)` dB (was
  learned level - 2, which crushed an already-loud chain), ratio capped lower and
  scaled by Amount. Auto-level makes up the level afterwards.
- **Key display cannot mislead Pro 11 setup.** Parameters renamed Beat key / Beat
  scale, a "Beat key (manual - wins over song key)" label sits over the combos, the
  status line says "song key (reference)", and the info line tells you to set Pro 11
  to the manual beat key. Suggested Retune is an estimated tuning character, not a
  copied Antares setting. Internal hosting of Antares remains deliberately not done:
  a hosted-plugin crash would take FL down, and Graph/ARA cannot work nested; the
  external Pro 11 slot before VoiceFit (or one FL Patcher preset) is the connection.
- **Combo boxes / controls are keyboard-focusable** with a fixed tab order, mouse-click
  focus grab, tooltips and titles, for remote/accessibility control.
- **Built-in tuning**: note hysteresis (keeps the previous scale note unless the new
  one is >7 cents closer or a real >2-semitone jump) stops grain-to-grain note
  flipping; unvoiced frames still bypass tuning with a dry grain and clear the held
  note. Reported latency is unchanged and constant across modes: PSOLA delay + centred
  EQ FIR (512) + limiter lookahead ≈ 2907 samples (66 ms at 44.1 kHz). FL delay
  compensation handles playback; live monitoring through VoiceFit will feel delayed.
- **State format v8** (magic `0x56460008`, same 15 parameters in the same order, plus a
  trailing brightness-gap float). v2–v7 states and presets load; old states recompute
  the gap from the saved profiles and keep the key gate behaviour they had. Remembered
  voice (`voice.bin`) format is unchanged. No allocation or file I/O on the audio
  thread; short/silent/mono input is guarded (mono: width has no effect, rest works).

## Honest limits

Real: EQ match (with the anti-mud/anti-dark guardrails above), compression, auto-level
relative to the heard input, Vocal Volume, limiter, matched bypass, remembered voice,
auto-named presets, Lead/Double/Adlib, tuning-mode selector.
Approximate: vocal isolation (centred sound only; centred beat elements leak, wide/adlib
vocals can be eaten — analysis isolation, not a clean acapella), song key and confidence
(reference estimate only; beat key authoritative), tuning offset/hardness and suggested
Retune, Built-in autotune quality (judge by ear against Pro 11 mode), and the
reverb/delay/distortion/de-ess/width/space/echo-time estimates — these are inferred
from crest/space/width proxies, capped for on-top use, not measured copies of the
reference chain. Because the learned voice profile is your dry voice, the EQ match is
"reference vs dry you"; on top of your usual chain the guardrails and low Amount are
what keep that from double-processing you into mud.
Not matched from the song: exact reverb decay, exact delay throws, pitch/formant
changes, exact Antares settings. Song audio is not saved in presets or projects.
Relative major/minor share the same notes for tuning.

Presets and voice: user app data folder, VoiceFit. Refitting a song overwrites its preset.
Needs later: AI vocal separation, and an evaluated internal Antares hosting beta (probe first).
