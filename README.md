# VoiceFit v7

Use: last effect that changes level on the vocal insert. Open a song, Learn (once; your voice is
remembered), adjust, A/B with Bypass (level matched after a few seconds of singing).

**Vocal Volume** is the big slider under the status line: -12 to +12 dB, saved in state and presets,
works in Built-in, Auto-Tune Pro 11 and Off modes. It is the same control as the old small
"Output dB" knob (same parameter), just obvious now. The fitted default is louder than v5
(auto level aims about +6.8 dB over dry at Amount 0.76, was about +4.6 dB), and the limiter
ceiling (-1.5 dBFS) still protects the insert from clipping when you push Vocal Volume up.

Tuning modes: Built-in (VoiceFit's own autotune), Auto-Tune Pro 11 (put Antares Auto-Tune Pro 11
in the slot before VoiceFit; VoiceFit shows the key/scale and a suggested Retune from the song and
does not double-tune; this is the default/recommended mode), Off.

Internal hosting of Antares inside VoiceFit was evaluated for v6 and is deliberately NOT the
default: JUCE supports hosting another VST3, but a crash in the hosted plugin would take FL Studio
with it (no crash isolation), Antares' exact parameters/bus layout/latency/state behaviour nested
inside another plugin are unverified, and Graph Mode/ARA cannot work nested. The reliable
connection remains the external Pro 11 slot before VoiceFit (or both in one FL Patcher preset).
VoiceFit does not copy exact Antares settings; Retune is an estimated tuning character only.

New in v7:
- Key detection rebuilt: estimated from the FULL MIX (L/R harmonic-downweighted peak chroma
  + bass-root chroma), not the isolated vocal alone, which systematically voted the wrong
  key. Validated offline on 6 known-key references: 6/6 correct note set. The guess only
  overrides your manual/beat key at confidence >= 35% AND when both halves of the song
  agree; the status line shows the detected key, its relative (same notes), the runner-up,
  and whether your key was kept. Your beat key always wins over a weak guess.
- Vocal isolation rebuilt: coherence mask from spectra smoothed before the ratio, soft
  band taper, mask smoothing, WOLA resynthesis, makeup gain capped at +6 dB so the
  isolate never comes out quieter. A softer analysis isolate feeds tuning-hardness.
  Still approximate: centred beat elements leak, wide/adlib vocals can be eaten.
- Built-in autotune continuity: confidence hysteresis (strict entry, stay voiced through
  dips when period agrees), centred-median period from >= 2 agreeing frames, stale-mark
  guard, soft dry blend at low grain coverage, larger synthesis lookahead at the same
  reported latency. FFT autocorrelation replaces the direct sum (same values, less CPU).
- State format v7 (detected runner-up + halves-agree saved); v2-v6 states/presets load,
  and old states keep the key gate closed so your manual key wins.

New in v6:
- Big Vocal Volume slider (see above) and louder fitted default level, seeded from your learned
  voice so the first note is not quiet while auto level ramps up.
- Built-in autotune rebuilt as streaming PSOLA (pitch-synchronous overlap-add) with a centred
  period median. Offline on the Slow Talk vocal section, median pitch deviation from the F-minor
  scale measured 9 cents (88% of voiced frames within 25 cents), versus 39-44 cents for the old
  granular engine and 44 cents raw. That is a measurement on one section, not a claim it equals
  Auto-Tune Pro 11; judge it by ear against Pro 11 mode.
- Vocal isolation improved: centre-coherence mask with centre-dominance weighting, soft vocal-band
  taper (70-170 Hz in, 9-14 kHz out), per-frame soft noise gate, frequency and temporal mask
  smoothing. Centred beat elements still leak; this is analysis isolation, not a clean acapella.
- Space estimation from phrase-offset decay (how long tails ring after phrases end) and echo-time
  estimation from envelope autocorrelation (120-450 ms), saved in state. Estimates, not exact.
- EQ match FIR shortened (1024 taps) to offset PSOLA latency. Total reported latency about
  2907 samples (66 ms at 44.1 kHz); FL plugin delay compensation handles playback timing, but
  live monitoring through VoiceFit will feel delayed. Pro 11 mode has the same latency because
  the delay line is constant across modes.
- Old v2-v5 states and presets still load.

Real: EQ match, compression, auto level, Vocal Volume, limiter with inter-sample peak estimate,
matched bypass, remembered voice, auto-named presets, knobs, reset, Lead/Double/Adlib,
tuning-mode selector.
Approximate: vocal isolation (centred sound only, drums/bass/synths leak in), key and confidence
(a low-confidence key guess never overrides your manual/beat key), tuning offset and hardness,
Built-in autotune quality, reverb/delay/distortion/de-ess/width settings, space and echo-time
estimates, true-peak estimate, level targets.
Not matched from the song: exact reverb decay, vocal effects such as pitch or formant changes,
exact Antares settings. Song audio is not saved in presets or projects.
Relative key does not change which notes the tuner allows. Your manual/beat key always wins over a
low-confidence guess.
Presets and voice: user app data folder, VoiceFit. Refitting a song overwrites its preset.
Needs later: AI vocal separation, and an evaluated internal Antares hosting beta (probe first).
