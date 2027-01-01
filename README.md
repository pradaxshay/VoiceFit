# VoiceFit v5

Use: last effect that changes level on the vocal insert. Open a song, Learn (once; your voice is remembered),
adjust, A/B with Bypass (level matched after a few seconds of singing).

Tuning modes: Built-in (VoiceFit's own autotune, created from the song you load), Auto-Tune Pro 11
(put Antares Auto-Tune Pro 11 in the slot before VoiceFit; VoiceFit shows the key/scale and a suggested
Retune from the song and does not double-tune), Off. Internal hosting of Antares inside VoiceFit is not
in v4: hosting another vendor's VST3 with its editor, licensing and state inside this plugin is fragile
and risks crashes/build failure, so v4 uses the reliable FL chain connection instead. VoiceFit does not
copy exact Antares settings; Retune is an estimated tuning character only.

New in v4/v5: tuning-mode selector saved in state/presets, tuning-hardness estimation from the reference
(how hard notes snap to semitones) mapped to Tune strength and suggested Pro 11 Retune, key-confidence
gating (a low-confidence key guess no longer overrides your manual/beat key), stereo-width and
reverb-room estimates from the song, delay suggestion from estimated space, limiter ceiling -1.5 dBFS,
de-esser safety clamp. Old v2/v3 states and presets still load.

Real: EQ match, compression, auto level aiming about +2 dB over dry at Amount 0.76, limiter with
inter-sample peak estimate, matched bypass, remembered voice, auto-named presets, knobs, reset,
Lead/Double/Adlib, tuning-mode selector.
Approximate: vocal isolation (centred sound only, drums/bass/synths leak in), key, confidence score,
tuning offset and hardness, autotune (may warble), reverb/delay/distortion/de-ess/width settings,
true-peak estimate, level targets.
Not matched from the song: delay time, exact reverb decay, vocal effects such as pitch or formant
changes, exact Antares settings. Song audio is not saved in presets or projects.
Relative key does not change which notes the tuner allows. Your manual/beat key always wins over a
low-confidence guess.
Presets and voice: user app data folder, VoiceFit. Refitting a song overwrites its preset.
Needs later: AI vocal separation, a better pitch engine, and evaluated internal Antares hosting.

v5: Auto-Tune Pro 11 mode is the default/recommended mode (Built-in and Off remain). Auto level is
materially louder (about +4.6 dB over dry at Amount 0.76, was about +1.7 dB) with a presence lift and
lower compressor threshold, because the v3 demo voice was heard as super quiet. Built-in pitch engine:
fractional-lag interpolation, note smoothing, near-in-tune deadband, slower ratio/mix slews and a
longer crossfade window to reduce warble. Built-in quality is still approximate and must be judged
against Pro 11; it is not claimed equal.
