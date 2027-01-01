# VoiceFit v16 (offline code, not built/installed yet — build + FL test next)

Shayan v15 verdict: "getting better not good yet still don't sound like
nettspend keep improving everything". v16 is a Nettspend-closeness pass sized
from the v15 renders. **No new parameters, state/ids unchanged (v2–v15 load),
UI unchanged** (top text exactly "go listen to pradaxshay rn or else", panels
as v15), usual chain intact, Pro 11 default/no double-tune, beat key manual.
Processing changes apply to loaded presets too; fit-default changes (space/
de-ess/air) need a refit/Reset to land.

## Measured v15 (Slow Talk 40–62s stems, acceptance.py + extended)

| stem | LUFS | TP | p95 loud | p50 | p10 gap | side/mid | mud | shoulder | body | presence | air7-10 | fizz |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| usual | -5.41 | +3.07 | -4.94 | -9.25 | -30.07 | -29.2 | 18.7 | 27.9 | 27.6 | 4.65 | 0.97 | 1.47 |
| v15 Pro11 | -5.12 | +0.90 | -5.95 | -8.43 | -17.27 | -16.9 ✓ | 15.9 | 28.8 | 25.3 ✓ | 6.88 | 1.18 | 0.80 |
| v15 Built-in | -5.21 | +0.83 | -6.08 | -8.57 | -17.63 | -16.6 ✓ | 16.7 | 26.6 | 25.6 ✓ | 6.98 | 1.23 | 0.90 |
| target | — | ≤-1.5* | -5.44..-4.44 | — | ≤-24.07 | -18..-14 | ≤13 | ≤26 | ≥25 | 5.5–6.5 | 2.2–3.0 | ≤0.7 |

Full mixes: usual -11.22/-2.83, v15 Pro11 -11.17/-2.84, Built-in -11.20/-2.84
(no master clipping). *Stem TP is downstream gain: plugin ceiling -1.74 +
Insert-10 fader ~+2.5 ≈ +0.76, measured +0.90 (TP margin ~0.14). Judged at
plugin output v15 TP ≈ -1.6. `acceptance.py --downstream-db 2.5` now scores
that correctly; a -6 dB ceiling diagnostic was NOT shipped (it would bury
the voice to fix a fader).

Extended findings that sized v16:
- Loud-frame (top quartile) bands: shoulder 38.4% (usual loud 29.1) is the
  real tone miss; loud presence only 2.15 / air 0.29 — the all-frame
  presence/air excess lives in **gap tails** (gap presence 17.5%, air 5.9%,
  fizz 5.2% of gap power; gap RMS -14.8 vs usual -20.0).
- Needed share-dB: mud -0.9, shoulder -0.45 all-frame (much more loud),
  presence -0.6, air +3.4, fizz -0.6. FFT-EQ sim (mud/shoulder/presence
  cuts + 8.5k lift): mud 15.9→14.4, shoulder 28.8→25.3, air 1.18→2.2,
  fizz 0.80→0.62, RMS -0.66 (auto-level makeup compensates in-plugin).
- Output-keyed expander sims barely move p10 (gap env only ~11 dB under
  loud in the wet output; asymmetric followers bias ~4 dB high). The **dry
  input** gap is ~25 dB under loud — gates must key on the dry input.
- Crest: usual stem 8.8 dB, v15 8.5; Nettspend full-song crest ~13–15.
  Loud RMS cannot rise 1 dB into the same ceiling without crest shaving.

## What changed in v16

1. **Dry-keyed lookahead detector** (new): symmetric 25 ms power envelope of
   the input read ~35 ms ahead in the dry ring, inside the existing PSOLA
   latency (no added latency); slow loud reference (400 ms up / 4 s down).
   Per-sample gate/relDb curves in buffers prepared in prepareToPlay — no
   audio-thread alloc/IO. (Claude: keyed pre-comp input ✓.)
2. **Loud rider + gap expander** (final loop, post auto-level measurement so
   auto-level can't fight it): loud phrases up to +1.5 dB·(0.4+0.6·Amount)
   (+0.96 dB at Amount 0.40), gaps down to -6 dB·scale (-3.8 dB at 0.40),
   60 ms up / 160 ms down smoothing + lookahead so onsets aren't chopped.
   Standalone maths test: loud gain 1.117, gap wet 0.160, gap gain 0.643.
3. **Wet-return gate**: delay+reverb returns gated by dry envelope (Lead
   floor 0.16 = -16 dB in gaps, Double 0.25, Adlib 0.35; 120 ms hold,
   12 ms open / 250 ms fade — Claude wet-fade ✓), on top of existing ducking
   (duck slightly deeper, release 180→260 ms). Less space overall: delay
   wet cap Lead 0.11→0.09, reverb cap 0.12→0.10, echo feedback cap
   0.42→0.36, room 0.45–0.65→0.42–0.58, damping up (darker tail), fitted
   Reverb 0.08–0.17 / Delay 0.025–0.14 on refit. Wet-side width +20% to
   offset gate side loss (side/mid was passing at -16.9).
4. **Auto-level**: loud-frame gate 0.35→0.5·dryE (within 3 dB), estimate
   tau 1.2→0.8 s, fitted target 5·Amount→5·Amount+0.8 dB, makeup cap
   6→5, slew up 0.7→0.45 s, **frozen in gaps** (Claude ✓, was only silence).
5. **EQ**: explicit fitted biases always applied (caps alone may not bind):
   -1.2·bump(200 Hz) -2.0·bump(320 Hz, 0.9 oct) -1.9·bump(4.2 kHz) +
   2.4 dB 6.5–14 kHz shelf-taper, all pre-Amount/eqAmt-scaled (Claude
   centres 320/4k/8k ✓, sized from shares — Claude's flat -3 at 4k would
   dull loud presence, which measured only 2.15%). Caps: mud upper
   -3.5→-4.5, shoulder -2.5→-3.8, body floor -1→-0.5, clarity 3.5→2.8,
   presence cap 1.5→0.8, air cap 4→5, 10k+ -6..0→-8..-1, fizz guard
   9→12 dB/oct. Air knob: fitted cap 0.35→0.45, final air 1.7×, 2-pole
   7–10k band, **loud-phrase gated** (tails get 30%), de-ess-after-air
   guard threshold 0.50→0.46 / cap 0.55→0.60, fitted De-ess 0.58–0.68.
6. **Comp gentler**: threshold +12→+14, ratio cap 1.3→1.15, attack
   2–12→8–18 ms (Claude ~15 ✓), release 55–110→45–85 ms.
7. **Soft-clip crest shave** before limiter (tanh blend 0.35·scale at
   0.9 threshold; bypass untouched) so rider/auto-level loudness isn't
   cancelled by limiter peaks; drive delta HP 300→400 Hz, drive LP
   7k→6k (less mud/fizz refill).
8. **Limiter**: ceiling -1.74→-1.85 dBFS (aim ~-2 dBTP internal, Claude ✓),
   lookahead 3→4 ms (reported latency +~44 samples at 44.1k, constant),
   release 80→60 ms. Expected stem TP with +2.5 fader ≈ +0.8 — that is
   the fader, not plugin clipping; render TP test with fader at 0 or
   score with `--downstream-db`.
9. **Harder tuning**: suggested Retune 26-25h→22-21h (Nettspend h~0.95→2),
   Built-in full-strength snap from hardness ≥0.85 (was 0.90). Already in
   v15 and kept: straight-to-target ratio at hard settings, centred
   median-5 F0 + centre blend (measured 9c), ~35 ms stay-voiced bridge.

## Claude ideas deferred / not taken (with reasons)

- **Tune-only appended param / tune-before-chain**: deferred. Appended
  param changes state layout (old-state default handling exists, but a
  routing mode that only makes sense with VoiceFit inserted *before* the
  usual chain invites the exact stripped-chain/quiet demo failure from
  v3–v6; Built-in already tunes first inside the plugin). Revisit as a
  separate instance-role preset, not a mode flag, after v16 ear verdict.
- **15–20c note hysteresis**: not taken — measured flat residue at 7c;
  current 1–3c at hard strength is the measured value. Median-3 F0 not
  taken over centred median-5 (9c measured).
- **Expander max 5 dB / threshold median-18**: taken in spirit, sized
  stronger on dry-keyed relDb (max -6·scale) because v15 p10 is +12.8 dB
  over usual; Claude's gentler version sims to p10 ≈ -19, still failing.
- **Closed-loop EQ/level/dynamics, isolation/key confidence**: existing
  confidence gates kept; closed-loop needs a render-measure-refit loop on
  the PC (next step after v16 render), not more blind constants.
- Formant/width/distortion character: drive band narrowed (above); no
  formant change (unmeasured, risk of chipmunk/mud on his voice).

## Risks / acceptance

- Not built or ear-tested. Syntax: brace/paren balance + standalone compile
  of the new detector/rider maths only (no JUCE locally) — GitHub build is
  the real check. Watch for: chopped phrase endings (expander+wet gate),
  pumping (rider vs limiter), dull loud presence (4.2k bias), harsh air
  (1.7× + shelf + soft clip), side/mid drifting out of -18..-14.
- Acceptance (same 40–62s section, refit Nettspend, Amount 0.40,
  Vocal Volume +1.5, beat F Minor, Retune 2 test copy, usual chain intact):
  p95 -5.44..-4.44, p10 ≤-24.07, side/mid -18..-14, mud ≤13,
  shoulder ≤26, body ≥25, presence 5.5–6.5, air 2.2–3.0, fizz ≤0.7,
  TP ≤-1.5 at plugin output (`--downstream-db 2.5` for fader renders).
  Predicted from sims: p95 ≈ -5.0±0.3, shoulder/air/fizz pass, mud ~13–14
  borderline, presence borderline (tail-gate dependent), p10 improved
  several dB but may still miss -24.07 — if so, next lever is expander
  floor/threshold, not more static gain. Score Nettspend-closeness
  (bands/gaps/space) and usual-closeness (p95) separately.
- Demo (simple): build → install (UAC) → test copy only, refit, render
  usual / Pro11 / Built-in full+stem 40–62s → acceptance.py → send
  Pro11 full + Built-in full vs usual. Original project untouched.
