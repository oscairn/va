# Acceptance: the "probe A" patch against the reference

The patch: "probe A", a two-oscillator arpeggiated probe part played on the reference alone (effects and arpeggio off), as `tools/vcbench` and
`tests/core/test_core.cpp` hold it. Reference recordings (44.1 kHz) and the analysis scripts are in
measurement run va-core (2026-11-14) and measurement run va-fidelity (2026-11-14) (outside this
repository): one note at keys 84, 88, 90, 91 and 96 (on 0.3 s, off 1.3 s; 9 / 3 / 5 / 3 / 5 takes). The
part's arpeggio plays an up/down phrase over the keys held in the zone 84-96; the keys used here
(84 88 91, the chord the cost bench plays) are an assumption, the phrase is not recorded with held keys.
Keys sound three octaves down (the zone's shift). The engine rendered the same events with
`vcbench render probeA 44100 ...`, 24 seeds a key; both went through the same analysis
(`analysis/accept2.py` on `accept.py`).

The two oscillators are 5 cents apart, free running (their relative phase at a note's start is uniform in
the reference: two equal saws with OSC Reset off sum to 0.04-1.0 of their peak over 10 notes; with
reset to Phase they start together), and they drift; so the fundamental and the odd harmonics beat, and a
single take's level depends on that phase (the engine's 12-seed means alone scatter 2.4 dB). Levels are
compared as mean power over takes and seeds; the spectrum on the even harmonics (the saw alone). Release
times are measured from the scheduled note-off (the recorder's jitter is a few ms) and from the 2nd
harmonic tracked over whole periods of the fundamental (the earlier analysis's 10 ms window took in the
fundamental: the "3 dB dip at 9 ms" and the "voice end at key 84" were that and the slope-estimated
note-off, not the reference).

Rerun at commit 343b748 (the filter sections' per-sample normalisers): every row of the table below came out as
before within its printed precision (measurement run va-round2 (2026-11-14), analysis accept-probeA-343b748.txt).

**Rerun in round 5** (the reference's filter structure and the dense cutoff law; measurement run va-round5, analysis
accept-probeA-round5; the same analysis and reference takes as round 4, 24 engine seeds a key). Changed rows, reference against engine:

| quantity | key | reference | engine | difference | tolerance | result |
|---|---|---|---|---|---|---|
| filter cutoff, hold | 84 / 88 / 90 / 91 / 96 | 652 / 652 / 658 / 635 / 657 Hz | 655 / 655 / 652 / 651 / 651 | +0.09 / +0.07 / -0.17 / +0.43 / -0.17 semitone | 0.5 semitone | pass (key 91 too) |
| filter cutoff, after release | 84 / 88 / 90 / 91 / 96 | 587 / 582 / 586 / 569 / 586 Hz | 589 / 581 / 579 / 578 / 574 | +0.05 / -0.00 / -0.19 / +0.28 / -0.35 | 0.5 semitone | pass |
| even harmonics h4-h12 re h2 | 84 / 88 / 90 / 96 | | 0.0 to +0.4 / +0.1 to +0.2 / -0.4 to -0.3 / -0.4 dB | | 2 dB | pass |
| | 91 | | +0.9 to +1.1 dB | | 2 dB | pass |
| level, mean power | 84 / 88 / 90 / 91 / 96 | | -0.8 / +0.8 / -0.5 / **+1.8** / -1.1 dB | | 1.5 dB | pass, FAIL at 91 |
| release rate (-20 to -60 dB) | all five | 84.2-85.6 dB/s | 82.9-83.1 | -1.8 to -3.1 % | 5 % | pass |

(These rows were taken before the calibration below.) Attack, decay, voice end and pitch rows are as in round 4 within their printed
precision.

**Level is referred to part volume 127** (round 5). The host applies the part's volume; the reference recordings of the earlier
rounds were made at part volume 100, 4.12 dB under 127 (va-round5 V1: one held saw at volumes 127 / 100 / 64 reads -20.150 /
-24.269 / -32.145 dB, three takes each within 0.01 dB; the host's law (volume / 127)^2 gives -4.125 and -11.90 dB). The calibration
constant is now fitted on that saw at volume 127 (the engine within 0.003 dB, tests/core): +3.91 dB over the round 4 constant, which
had been fitted on probe A at volume 100 (it includes the -0.65 dB of filter 2's HPF24 at cutoff 0, applied by the core since round 5).
Every level row in this document recorded at volume 100 is read with the reference raised by 4.12 dB: the engine-minus-reference level
differences of the tables above and below move by -0.21 dB (probe A, round 5 rerun: -1.0 / +0.6 / -0.7 / **+1.6** / -1.3 dB at keys
84 / 88 / 90 / 91 / 96, tolerance 1.5 dB: pass, FAIL at 91). Relative laws (oscillator levels re 511, the waves re the saw, the filters
re thru, the amplitude LFO) are unaffected. Cross-check: probe A at volume 127 (run va-diag-volume, 6 notes at key 84) reads -30.54 dB
mean power 0.1-0.6 s after the note-on against the engine's -33.71 (24 seeds): -3.2 dB, outside the per-note scatter (+-1.5 dB)
expected for 6 notes; the same batch's volume 100 notes read -36.21 (engine -37.62 at volume 100: -1.4 dB), a volume step of 5.67 dB
against the clean probe's 4.12. Not explained; the clean single-oscillator probe is taken as the calibration.

# Acceptance: the filters against the reference (round 5)

Probes: measurement run va-round5, batches F1-F3 (a saw at key 36, 16' (32.7 Hz) or 64' (8.2 Hz), drift 0, held 1.6 s through one
filter, the other thru; the same saw through thru; each harmonic's level against thru over 1 s is the response); F2 (key follow at
keys 36-96 and velocity at five velocities, key 60). The engine rendered the same patches (`vcbench render`, 44.1 kHz) through the
same analysis (`analysis/eng.py`).

| quantity | probes | engine against the reference | tolerance | result |
|---|---|---|---|---|
| LPF24 / LPF18 / LPF12 / LPF6 at their knots (540, 600, 660, 720, 840, 900) | 9 | 0.002-0.020 dB RMS, at most 0.03 dB | 0.3 dB | pass |
| the same between knots (780) | 3 | 0.04-0.07 dB RMS, at most 0.1 | 0.3 dB | pass |
| HPF24 (filters 1 and 2), HPF18, HPF12, HPF6 | 5 | within 0.03 dB | 0.3 dB | pass |
| resonance: LPF24 at 600 / 128 and 780 / 64, LPF12 at 600 / 128 | 3 | 0.02 / 0.10 / 0.01 dB RMS (at most 0.14) | 0.3 dB | pass |
| key follow 4 at key 84, 2 at key 36 | 2 | within 0.01 dB | 0.3 dB | pass |
| cutoff velocity sensitivity 384 / v32, 192 / v96 | 2 | within 0.75 / 1.34 dB | 1.5 dB | pass |
| EG depth velocity sensitivity 511 / v64, 384 / v1 | 2 | within 0.03 / 0.09 dB | 0.5 dB | pass |
| the same at 48 kHz (poles mapped) | 9 | within 0.3 dB to cutoff 840; LPF24 at 900 0.54 dB RMS, 0.81 max | | informative: a known difference |
| the same at 96 kHz | 9 | 0.2-0.8 dB RMS at cutoffs from 720 (2.2 dB max at LPF24 900) | | informative: a known difference |

The resonance law's misfits (resonance over 32 at cutoffs over 2.1 kHz, `docs/coverage.md`) are reported by `not_covered`.

**Rerun in round 4** (the saw-ladder cutoff law and the part's filter offsets; measurement run va-round4, analysis
accept-probeA-item0). The hold-to-release step was the performance's own offsets: its common block holds FEG Depth 65 and
Cutoff Frequency 63, which act as the part's offsets (va-round4 K2: a plain saw inside that performance steps from hold to
release, probe A's own blocks inside a plain performance do not; K3: +1.60 semitones of EG depth and +16 raw cutoff steps a
unit). Probe A now carries them as `PartFEGDepth=65 PartFilterCutoffFrequency=63`, the values the converter folds in.

| quantity | key | reference | engine | difference | tolerance | result |
|---|---|---|---|---|---|---|
| filter cutoff, hold | 84 / 88 / 90 / 91 / 96 | 652 / 652 / 658 / 635 / 657 Hz | 662 / 662 / 662 / 662 / 661 | +0.27 / +0.24 / +0.10 / **+0.72** / +0.10 semitone | 0.5 semitone | pass, FAIL at 91 |
| filter cutoff, after release | 84 / 88 / 90 / 91 / 96 | 587 / 582 / 586 / 569 / 586 Hz | 592 / 588 / 588 / 587 / 578 | +0.13 / +0.19 / +0.05 / **+0.54** / -0.24 | 0.5 semitone | pass, FAIL at 91 |
| even harmonics h4-h12 re h2 | 84 / 88 / 90 / 96 | | -0.6 to +0.6 / +0.3 to +0.8 / -0.1 to +0.4 / 0.0 to +0.6 dB | | 2 dB | pass |
| | 91 | | +1.4 to +1.9 dB | | 2 dB | pass |
| level, mean power | 84 / 88 / 90 / 91 / 96 | | -0.6 / +0.8 / -0.4 / **+1.9** / -1.1 dB | | 1.5 dB | pass, FAIL at 91 |

Key 91 stays the one-key anomaly (darker and quieter in the reference's three takes). The other rows are as in round 3.

**Rerun in round 3** (after the envelope coefficient fix, the true-zero filter EG depth law and the decay box as the decay
law; measurement run va-round3 (2026-11-14), analysis accept-probeA-round3.txt). Changed rows, reference against engine:

| quantity | key | reference | engine | difference | tolerance | result |
|---|---|---|---|---|---|---|
| filter cutoff, hold | 84 / 88 / 90 / 91 / 96 | 652 / 652 / 658 / 635 / 657 Hz | 613 / 612 / 612 / 612 / 612 | **-1.08 / -1.10 / -1.24 / -0.62 / -1.25** semitone | 0.5 semitone | FAIL |
| filter cutoff, after release | all five | 587 / 582 / 586 / 569 / 586 Hz | 595 / 592 / 591 / 591 / 583 | +0.23 / +0.30 / +0.16 / **+0.65** / -0.11 | 0.5 semitone | pass, FAIL at 91 |
| even harmonics h4-h12 re h2 | 84-96 | | -0.7 to -3.3 dB | | 2 dB | FAIL (follows the hold cutoff) |
| release rate (-20 to -60 dB) | all five | 84.2-85.6 dB/s | 82.9 | -1.5 to -3.1 % | 5 % | pass |
| voice end after the note-off | all five | 1.008-1.015 s | 1.056 s | +41 to +48 ms | 50 ms | pass |

The other rows (levels, pitch, attack, decay to -3 / -6 dB, release to -20 / -40 / -60 dB within 13 ms) are as before
within their tolerances. The release rows moved because the envelope coefficients were 0.3 per second fast before (the
release law had matched with that error in). The hold: the earlier depth law put 1.4 semitones at depth 256, fitted on this
very hold-to-release step; the reference's depth 256 is a true zero (the converter's three sets; va-round3 R1 G_*), yet its
hold is brighter than its sound after the release also at depth 256 (va-round3 R4 Z_*: probe A with its boxes off, depth
256 / 257 / 258 / 260 / 264, decay held: the even-harmonic metric steps 0.70 / 0.84 / 0.99 / 1.21 / 1.66 dB from hold to
after the release), so the step is not the EG depth's (round 4: it is the performance's FEG Depth offset, above). The performance's common boxes (common
knob 1 to the part's knob 1) are ruled out: probe A with them switched off sounds the same within 0.02 dB (R3).

Cross-build tolerance: the same render on every target within 2e-4 of the stored statistics (every
100 ms window's RMS; `tests/core`). Measured: Linux arm64 3.6e-8, macOS x86_64 SSE2 (Rosetta) 1.7e-5,
scalar 2.3e-9, against the macOS arm64 values. Round 5 (commit a13b424, the statistics re-baselined on macOS arm64): Linux arm64
8.1e-8, SSE2 (Rosetta) 1.9e-5, scalar 2.5e-9.

| quantity | key | reference (median or mean, range) | engine | difference | tolerance | result |
|---|---|---|---|---|---|---|
| level, mean power 0.4-0.9 s | 84 / 88 / 90 / 91 / 96 | -39.7 / -40.9 / -39.4 / -41.6 / -38.4 dB | -40.3 / -40.1 / -39.9 / -39.8 / -39.5 | -0.6 / +0.8 / -0.4 / **+1.8** / -1.1 dB | 1.5 dB | pass, FAIL at 91 (3 takes) |
| each oscillator alone (the other's level 0), mean power | 84 / 90 / 96 | osc 1: -41.3 / -41.1 / -40.7; osc 2: -44.4 / -44.1 / -44.1 dB | +0.54 / +0.44 / +0.15; +0.77 / +0.62 / +0.48 dB | | 1.5 dB | pass |
| level against velocity 40/80/127 | 84 / 90 / 96 | within 0.4 dB (no effect) | no effect | 0 | 0.5 dB | pass |
| even harmonics h4-h12 re h2 (median) | 84 / 88 / 90 / 96 | | worst +0.9 / +1.2 / +0.7 / +0.9 dB | | 2 dB | pass |
| | 91 | | +1.7 to +2.2 dB | | 2 dB | FAIL |
| filter cutoff, hold (fit on even harmonics) | 84 / 88 / 90 / 91 / 96 | 652 / 652 / 658 / 635 / 657 Hz | 668 / 667 / 667 / 667 / 667 | +0.41 / +0.39 / +0.25 / **+0.87** / +0.25 semitone | 0.5 semitone | pass, FAIL at 91 |
| filter cutoff, after release | 84 / 88 / 90 / 91 / 96 | 587 / 582 / 586 / 569 / 586 Hz | 596 / 593 / 592 / 592 / 584 | +0.27 / +0.33 / +0.19 / **+0.68** / -0.06 | 0.5 semitone | pass, FAIL at 91 |
| attack, onset to 90 % (broadband) | 84 / 88 / 90 / 91 / 96 | 4.8 / 5.7 / 4.4 / 2.2 / 2.9 ms | 8.5 / 6.9 / 6.2 / 5.9 / 4.6 | **+3.6** / +1.1 / +1.8 / **+3.6** / +1.7 ms | 3 ms | FAIL at 84 and 91 |
| decay to -3 / -6 dB (2nd harmonic) | 88 / 90 / 91 / 96 | 0.074/0.156, 0.070/0.150, 0.063/0.143, 0.073/0.156 s | 0.066/0.141, 0.065/0.140, 0.065/0.138, 0.067/0.143 | within 15 ms | 20 / 30 ms | pass |
| | 84 | 0.011 / 0.011 s | 0.011 / 0.011 | 0 | 20 / 30 ms | pass |
| release rate (-20 to -60 dB) | all five | 84.2-85.6 dB/s | 84.7-85.8 | within 1 % | 5 % | pass |
| release to -20 / -40 / -60 dB | all five | 0.234-0.238 / 0.468-0.475 / 0.701-0.713 s | within 8 ms | | 25 ms | pass |
| voice end (exact zero) after the note-off | all five | 1.008-1.015 s | 1.032 s | +17 to +24 ms | 50 ms | pass |
| pitch (2nd harmonic / 2) | all five | +0.3 to +2.0 cents (-1.5 to +5.2) | +0.4 to +0.5 cents | within 1.6 cents | 6 cents | pass |
| alias, saw alone at 1047 Hz (energy off the harmonics; drift 0) | | -95.9 dB | -94.0 dB | +1.9 dB | at most -80 dB | pass |
| alias, pulse alone at 1047 Hz (drift 0) | | -101.0 dB | -95.1 dB | +5.9 dB | at most -80 dB | pass |
| alias against key, saw / pulse alone, keys 36-108 | | -47 to -102 dB | within 4 dB of the reference from key 60 (below, the metric is window leakage on both) | | informative | |
| the pattern: last note's end after its note-off | 84 88 91 88 | 0.568-0.576 s | 0.575 s | within 7 ms | 25 ms | pass |
| the pattern: per-note level at the note-off re the first note's peak (median over 24 notes) | 3 takes + key 84 repeated | | +0.3 / +0.4 / +0.4 dB (one take: +5.7, normalised on a low first note) | | 1.5 dB | pass (3 of 4) |

What fails, with the evidence:

- **Key 91.** Its three takes are darker than the other keys (cutoff 635 Hz at hold against 652-658 at
  84, 88, 90 and 96) and 1.8 dB quieter; the engine is the same at every key. Not explained; three takes
  only, all from one batch.
- **Attack at keys 84 and 91** (broadband onset to 90 % of the first peak): the engine is 1.1-3.6 ms
  slower at every key. The filter EG's attack law (raw 30) is the amplitude EG's, not measured on the
  filter EG; a faster filter attack would bring the broadband peak earlier. Unverified.
- **Cutoff +0.25 to +0.41 semitone** at the other keys (within the tolerance): drift's mean cutoff offset is
  ruled out (noise through the filter at 636: 592.8/597.3 Hz with drift 64 against 597.3/597.5 with drift
  0). The law is not tuned to it.

Fixed in this round, with the evidence in `docs/coverage.md`: the alias (band-limited tables, measured),
the oscillator out level law (330 is 7.6 dB under 511 in the reference; the earlier table gave 2.6 dB, which
made the pulse 5.5-5.8 dB too loud: the old "+2.2 dB at key 84"), the release threshold (0.443), the
drift's movement. The earlier pulse alias "pass" (-89 dB) was a coincidence of its probe: the pulse sat 5.9
cents sharp, where 44100 / f0 is a whole number and the aliases land on harmonics; the earlier reference
alias figure (-85.9 dB) came from a probe with drift 64, whose movement smears the harmonics.

The pattern (keys 84 88 91 88, sixteenths at 84 BPM, gate 0.9, arpeggio off in the reference; 3 takes
and one of key 84 repeated), the engine driven by the reference's detected onsets and the nominal gate
(`analysis/arpcmp.py`, the key's 2nd harmonic over whole periods of the fundamental, 6 seeds): the notes
release by the fast law in both (the level at the note-off is about 0.45, just over the threshold at 0.443);
the last note ends 0.575 s after its note-off against 0.568-0.576 s; per-note peaks within 0.6 dB and the
level at the note-off within 0.4 dB (medians; one take is normalised on a low first note and reads +5.4 /
+5.7 dB).

# Acceptance: the LFOs against the reference

Probes (measurement run va-round2 (2026-11-14), batches L1 and L2, 44.1 kHz): a sine on oscillator 1 at key 60,
filters thru, drift 0, the pitch tracked (analytic signal of the fundamental band, 1 ms); the filter LFO on a saw through
LPF24 at 636, the amplitude LFO on the sine's envelope. The engine rendered the same patches and events
(`vcbench render`; `analysis/acceptL.py`), on a pulse of width 0.5 (it has no sine wave), its fundamental tracked the
same way.

| quantity | reference | engine | tolerance | result |
|---|---|---|---|---|
| pitch LFO speed at 16 / 100 / 139 / 150 / 208 / 225 / 288 / 320 | 0.06834 / 0.5152 / 1.0304 / 1.28275 / 5.00478 / 8.24319 / 43.066 / 107.67 Hz | within 0.3 % (100: +0.29 %, the others within 0.01 %) | 2 % | pass |
| pitch LFO depth at 250 / 259 / 272 / 283 / 300 / 343 / 375 / 407 / 151 | 1.17 / 5.86 / 14.65 / 27.54 / 69.73 / 205.08 / 365.04 / 525.0 / 205.08 cents | within 0.1 cent | 0.6 cent or 2 % | pass |
| wave shapes (saw, square, triangle, sine; 20 bins a cycle) | as measured | within 2 cents of the reference's profile | 3 cents | pass |
| key-on reset, phase 0 / 45 / 90 / 180 / 270 (start phase, 6 notes each) | 358-360 / 42-43 / 87-89 / 176-179 / 267-269 degrees | 356 / 41 / 86 / 176 / 266 | 5 degrees | pass |
| delay 16 / 32 / 96 | 0.3586 / 1.0180 / 5.3194 s | 0.3595 / 1.0182 / 5.2917 s | 2 % | pass |
| fade-in 128 / 160 / 214 | 0.312 / 1.274 / 13.93 s | 0.309 / 1.275 / 13.84 s | 3 % | pass |
| amplitude LFO depth 144 / 192 / 224 / 64 (dB amplitude of the sine in dB) | 1.13 / 6.02 / 12.04 / 6.02 | 1.13 / 6.02 / 12.05 / 6.02 | 0.2 dB | pass |
| amplitude LFO phase on reset (192 / 64) | 80 / 267 degrees | 86 / 268 | 10 degrees | pass |
| filter LFO swing 280 / 232 (frames matched against the engine's static cutoff bank: reads the engine back) | 51.0 / 50.7 raw steps (626 cents), centre raw 658 | 50.8 / 50.0 (640 cents), centre raw 639 | 3 % | pass (the centre: the static cutoff law, below) |

The filter LFO's law (26.6 cents a step) did not come back from the engine through the analysis it was taken with (a
fitted 4-pole model: 488 against 639 cents); matched frame by frame against the engine's own static cutoffs (va-round3
`analysis/lfoF.py`) the swings agree within 1.4 %. The centre does not: the reference at raw 636 sounds as the engine's
raw 658 (also without the LFO, L2 W_static_c636: 657; at 500 it reads 469, at 800 832), an S-shaped disagreement with the
cutoff law of noise through the filter, open with the converter's cutoff investigation.
With key-on reset off, each voice of the reference runs its own LFO and its phase at a note's start is not tied to the
note-on or to a running clock (18 note starts, two voices at once 25 degrees apart); the engine starts each note at a
uniform random phase. Speeds above 320 (110-1357 Hz): "the AN-X gaps of 2026-12-24" below.

# Acceptance: the controller boxes against the reference

Probes measurement run va-round3 (2026-11-14) batch R1 (a sine at key 60 whose pitch LFO depth the boxes move; the
engine on a pulse of width 0.5, both pitch-tracked; `analysis/boxR1.py`, `analysis/engR1.py`), cutoff and filter EG boxes
(saw through LPF24, reference against reference).

| quantity | reference | engine | tolerance | result |
|---|---|---|---|---|
| mod wheel at 20 values, breath, ribbon, foot controller 1, switches 1-2, pitch bend (as a source) | the box law within 0.3 cent | within 0.4 cent of the reference | 1 cent | pass |
| two boxes summed; +28 and -14; the sum's clamp (two +64 boxes from 0: no vibrato from the wheel's middle up) | as the law | within 0.4 cent | 1 cent | pass |
| bipolar box | as the law | within 0.6 cent | 1 cent | pass |
| curves: Standard 6, Threshold (10, 4) at 17 values | knots | within 3.7 / 1.5 cents (one knot each; elsewhere 0.8) | 1 % of the box | pass |
| a cutoff box landing on 755.75 | sounds as the static 755 (0.00 dB; 756: 0.11 dB) | 755 | exact | pass |
| a filter EG depth box past 448 | sounds as the static 448 (0.00 dB at three wheel values) | stops at 448 | exact | pass |
| a box on the filter EG decay | sounds as the static decay it lands on (within 0.26 dB, eight values) | the decay law at that value | | pass |
| switch 1 at CC 65 | as CC 64 (2.3 cents under the law's 65) | the law (65) | | unexplained, one point |
| round 5 (va-round5 C1): the wheel at 16-96 through a +32 box on cutoff 400 (LPF12) | the static cutoff of the 7-bit map 8 v / 512 + (v - 64) 512 / 63 within 1e-5 of F at 11 values (104-127: both maps agree) | the same map; wheel 64 and 96 against static 655 and 785: 0.0 relative difference (tests/core) | exact | pass |
| round 5 C1: three +1 boxes from the wheel at 127 on cutoff 600 | the static 647 (645 truncated per box, 646 neither) | 647 | exact | pass |
| round 6 (va-round6 A1): frequency box (123), knob 1 at 1023, ratios +8 / -32 | +450.00 / -1800.00 cents | +449.87 / -1800.04 cents (tests/core) | 1 cent | pass |
| round 6 A1: pulse width box (125), +16 from 128 on a square | h2/h1 0.6965 (width 190.8 / 256) | 0.6872 (the width law 0.01 + 0.98 raw / 256 at 191: 0.004 of the period wide) | 0.01 | pass |
| round 6 A1: pitch LFO speed box (401), +16 from 150 | 17.50 Hz (raw 253.4 by the speed law) | 17.34 Hz (253, truncated toward zero) | 2 % | pass |
| round 6 A1: filter LFO depth box (144), +16 / +32 | between the static depths 256-320 / 320-384 (swings 32.9 / 59.2 dB against 0 / 42.0 / 75.6) | the static 304 / 352 (span 192) | the bracket | pass (bracketed only) |
| round 7 (va-round7 A3): filter LFO depth box (144), +16 / +32 / -16 against statics a step apart (a saw at key 36, LPF24 at 500, a square LFO; the swing of harmonics 3-6) | swings 32.90 / 59.17 / 32.89 dB: the static 304 (32.90; 303: 32.35, 306: 34.08), 352 (59.27; 351: 58.37, 354: 60.10), between 207 and 209 (33.55, 32.34) | 304 / 352 / 208 (span 192: the box sums +-2048 and 4096 are whole steps) | one step | pass |
| round 7 A3: the filter LFO's depth law at 44-128 steps from 256 (statics 207-211, 300-306, 320, 348-354, 384; a square LFO, LPF24 at 500; the engine's renders of the same patches through the same analysis) | swings 30.8-75.6 dB | 4-5 % larger: +1.4 to +3.6 dB (at a cutoff of 490, where the static level matches the reference's, 9 % larger) | | known difference: coverage stays within 40 steps of 256 |
| round 7 A2: pitch LFO speed box (401) at 7 ratios, key 60 (its pitch track resolves 130 Hz; round 6's +32 at key 36 was aliased) | -8 / +4 / +8 / +12 / +16 / +20 / +24: 0.510 / 2.355 / 4.374 / 8.664 / 17.50 / 35.33 / 71.33 Hz, the speed law's raw 99.2 / 175.1 / 201.0 / 227.2 / 253.4 / 279.0 / 304.9 | raw 99 / 175 / 201 / 227 / 253 / 279 / 305 (span 415, toward zero): 0.508 / 2.349 / 4.373 / 8.629 / 17.33 / 35.37 / 71.54 Hz | 2 % | pass (worst -0.9 %) |
| round 7 (va-round7 A2): wave box (122), the wheel at 15 / 16 / 17 / 47 / 48 / 49 through +64 from the saw, at 16 through -64 / +64 from the square, at 15 / 16 / 17 / 48 through -64 from the sine (box sums 960 / 1024 / 1088 / 3008 / 3072 / 3136, -1024 / +1024, -960 / -1024 / -1088 / -3072) | saw, saw 2, saw 2, saw 2, square, square; saw 2, triangle; sine, triangle, triangle, square (each take matched one wave's harmonics 1-8 within 0.0 dB) | the same waves: the sum x 4 / 8192 rounded half away from zero; a box landing on a wave renders bit for bit as that wave set in the patch (tests/core, eight cases) | the wave | pass |
| round 7 A2: the wheel moved during a note through the wave box (saw to sine and back) | the wave changes within one 50 ms frame of the controller | at the next control step (16 frames) | 50 ms | pass |
| round 7 A2: portamento time box (52) moved during a glide 48 -> 60: time 96 taken to 0 by a -64 box 0.32 s into the glide; time 64 taken to 127 by a +64 box at its start | the pitch jumps from 51.1 to 60 within a 20 ms frame; the glide goes on at 0.12 semitone a second (50.93 -> 51.05 in 1 s) | at the next control step; time 127's 0.1219 semitone a second (tests/core: key 60.00 at once, 49.88 at 0.5 s against 49.88 predicted) | 0.05 / 0.15 semitone | pass |
| round 7 A3: portamento times 1-7 against 8 (an octave at 72 -> 84, two takes each) | 5-95 % of the way in 32 / 27, 31 / 32, 29 / 33, 34, 30 / 29, 44 / 39, 43 ms (one take each of 4 and 7 unreadable); time 8: 35 / 42 ms | time 8's rate, 333 semitones a second: 32 ms | the method's scatter (about 25 %) | pass (coarse) |

Round 6 changed no output of probe A: the bench's output hash for 8 held voices and for the pattern on aarch64 is the same at the
round's first commit and at its last (449f7161bb45b815, af2fb0e65523d1ac), so the tables above were not re-recorded or re-run.

# Acceptance: the filter EG's short decays (round 7)

Measurement run va-round7 (2026-11-14) batch E1: a saw at key 84 through LPF24 at 650, resonance 0, depth 352, decay from full to sustain 0;
the EG's level read against a static depth bank (256-352 every 8) at the same key, 2.5 ms frames, 1 ms hop, harmonics 1-20; the time
constant fitted on the first 15-70 % of the segment from its peak. The engine (vcbench render of the same events) through the same analysis.

| decay | reference (two takes) | engine | tolerance | result |
|---|---|---|---|---|
| 100 / 104 / 110 / 117 | 14.2, 14.9 / 16.9, 16.5 / 23.7, 23.4 / 29.4, 29.4 ms | 14.5 / 16.7 / 23.5 / 29.6 ms | 3 % | pass |
| 120 / 126 / 133 / 138 | 32.9, 35.0 / 46.2, 46.0 / 59.3, 59.4 / 73.5, 73.7 ms | 34.1 / 46.2 / 59.0 / 73.4 ms | 3 % | pass |
| 144 / 160 (the round 3 law) | 98.1, 97.5 / 195.7, 195.6 ms | 93.3 / 194.8 ms | 7 % (round 3's 144: 0.101 against 0.094 s) | pass |
| the filter EG's release 64 / 70 / 80 / 100 / 128 (not built under 128) | 4.2, 4.6 / 5.1 / 6.5, 7.0 / 14.4, 14.5 / 49.1, 49.0 ms; under 64 not resolved by 2.5 ms frames | 128: 48.2 ms; under 128 the engine holds 128's | | not built under 128 (reported) |
# Acceptance: the saturators against the reference (round 7)

Probes measurement run va-round7 (2026-11-14) batch X1: a sine at key 36 (65.4 Hz, oscillator level 511 unless named) through LPF24 at 1023,
resonance 0, filter 2 off (or a high-pass at 0 for its own saturator); the fundamental's level against drive 0 and the 2nd harmonic against
the fundamental. The engine renders the same patches (tests/core `testSaturators`).

| quantity | reference | engine | tolerance | result |
|---|---|---|---|---|
| filter 1 drive 7 / 15 / 23: h1 against drive 0, h2 against h1 | +1.070 / +1.072 / +0.727 dB; -56.7 / -50.8 / -44.7 dB | +1.070 / +1.072 / +0.727 dB; -56.7 / -50.7 / -44.7 dB | 0.1 dB; 1 dB | pass |
| filter 2 (a high-pass at 0) drive 15 | +0.41 dB against filter 1 alone at drive 0 (its pass-band -0.66 dB); h2 -51.0 dB | +0.42 dB; -50.7 dB | 0.1 dB; 1 dB | pass |
| amplitude drive 8 | +0.609 dB; -59.7 dB | +0.609 dB; -59.6 dB | 0.1 dB; 1 dB | pass |
| the law at oscillator levels 90 / 160 / 255 / 380 (drives 8 and 23, filter and amplitude) | g within 0.12 dB of level 511's, a2 within 13 % (the level law's own values for the input) | one g and a2 a drive | 0.2 dB; 15 % | pass |
| a saw, filter open, drive 23 | h1 +0.73 dB (against drive 0), harmonics 2-12 against h1 unchanged within 0.1 dB | h1 +0.727 dB, harmonics 2-12 against h1 unchanged within 0.01 dB (vcbench render) | 0.1 dB | pass |
| three sines in phase (amplitude 3), filter drives 7 / 8 / 15 / 23, amplitude 8 / 23 (va-round7 S2) | g +1.075 / +1.167 / +1.051 / +0.659 dB, +0.595 / +1.590 dB; a2 0.00290 / 0.00316 / 0.00579 / 0.01148, 0.00209 / 0.00748; h3 -68 to -64 dB, at 23 -52 (filter) and -46 dB (amplitude) | the single-amplitude g and a2 (the law has no x^3) | 0.15 dB; 2 % | pass (h3 at 23 a known difference) |
| the amplitude saturator over the amplitude EG's decay (drive 23) and at amplitude levels 300 / 431 | h2 against h1 falls 18.4 dB as the level falls 18.0 dB (0.3-2.5 s); -48.35 dB at both levels as at 511 | after the EG (tests/core: within 1 dB of the level's fall), before the level | 1 dB | pass |
| residual odd harmonics at drives 2-16 | h5, h7, h9 at -62 to -73 dB against h1 (none at drive 0) | none | | known difference |
| DC (round 8: the mean over whole periods of X1's takes, filter 1 at 0 / 7 / 15 / 23, filter 2 at 15, amplitude at 8 / 23, a saw at 23) | under 1e-5 of the fundamental at every drive (the x^2 term alone would leave 5.8e-3 at filter drive 23) | 2.3e-6 (the x^2 term's running mean taken out per voice, a one-pole at 5 Hz; tests/core) | 1e-4 | pass (the removal's corner is not measured) |

# Acceptance: unison (round 8)

Probes measurement run va-round8 (2026-11-14) batch U, with round 7's X1 for the values the parts use: a sine (oscillator 1, level 511,
filters thru, drift 0) at key 84 or 96, each copy's partial found by a 2^22-point spectrum of 1.5-3.8 s of the note (left and right
channels apart); the engine renders the same patches (tests/core `testUnison`: the same partials by a Hann-windowed transform of 2 s).

| quantity | points | reference | engine | tolerance | result |
|---|---|---|---|---|---|
| mode 1 detune 1-15 (key 96) | 15 | -/+ (d - 0.01 to 0.07) cents | -/+ d cents | 0.1 cent | pass (law within 0.07) |
| mode 2 detune 1-15 (key 96) | 15 | -/+ 2d/3 and -/+ 2d, within 0.06 cent | the same | 0.1 cent | pass |
| copy level, mode 1 / mode 2, against one voice (key 84) | 2 | -3.02 / -6.02 dB | -3.01 / -6.02 dB | 0.1 dB | pass |
| spread 0-15, the far channel against the near, mode 1 / mode 2 inner / mode 2 outer (key 84, detune 6) | 48 | the table (`docs/coverage.md`) | the same table | 0.1 dB | pass |
| the parts' settings and two more (mode, detune, spread: 1 6 0, 1 2 0, 1 6 14, 1 6 7, 1 15 15, 2 5 3, 2 6 15), every copy in both channels | 7 | X1 / U | within 0.08 cent and 0.011 dB (tests/core) | 0.1 cent, 0.1 dB | pass |
| key dependence: mode 1, detune 15, spread 15 at key 60 against key 84 | 1 | -/+ 14.94 cents, far side -14.68 dB at both | no key dependence | | pass |
| mono, portamento 72 -> 84 at time 64, mode 1 detune 15 spread 15 | 1 | the copies glide together, at -/+ 14.94 cents and -14.68 dB after it | every copy of the note glides; after a glide the copies at -/+ 15 cents and equal (tests/core) | | pass |
| the copies' relative phase at a note's start (detune 0, 12 notes of one key) | 12 / 12 | modes 1 and 2: deterministic cycles of 8 and 4 notes (the copies are voices of a pool that run on between notes: the same key struck again meets the same phase relations); mean cos^2 of half the relative phase 0.53 over mode 1's 8 | each copy at a random phase (mean 0.5) | | known difference: the same distribution, not the reference's sequence; heard only at detune 0, which no part uses |

Whole-note behaviour (tests/core `testUnisonNotes`, the voice budget's `unison_note_counts_as_one_and_goes_whole`): a unison note's
2 or 4 voices start, release, end, fade and are freed on the same control step (4,000 random notes, releases, chokes, kills and steals
on sounds of 2 and 4: the voice count is always a whole number of notes); a note stolen in its slot takes its copies with it; a full
pool cuts a note already fading for a new one, and a note with no room does not sound (its slot reports so and the shell ends it).

# Acceptance: voltage drift over 64 (round 8)

Probes measurement run va-round8 (2026-11-14) batch D: four sines held 30 s (keys 60 64 67 72, three takes: 12 voices) and 16 short
notes at key 72 at each drift, the pitch tracked as round 7's G2; 16 saw notes at key 36 through LPF24 at 600, each note's cutoff fitted
on harmonics 1-14 against the saw thru with the filter's own section response (residual under 0.02 dB). The engine renders the same
patches and events (`vcbench render`, seeds 1-3 for the takes, 4 for the notes) through the same analysis (`anD.py`).

| quantity | drift | reference | engine | result |
|---|---|---|---|---|
| the voices' mean offset (12 voices, standard error) | 80 / 100 / 127 | +1.80 (0.72) / +2.63 (1.54) / +16.75 (2.48) cents | +1.17 (0.92) / +1.80 (1.86) / +14.37 (2.91) | within one standard error of the difference |
| the voices' means' sd | 80 / 100 / 127 | 2.49 / 5.34 / 8.57 cents | 3.18 / 6.44 / 10.08 | within 12 voices' scatter (ratio 1.2-1.3) |
| the movement within a voice (sd) | 80 / 100 / 127 | 2.76 / 4.64 / 11.53 cents | 2.74 / 4.69 / 11.06 | within 4 % |
| note starts (16), mean and sd | 80 / 100 / 127 | +1.51, 3.32 / +2.77, 5.61 / +17.26, 14.20 cents | +1.41, 4.34 / +2.08, 8.57 / +16.33, 15.66 | means within a standard error; the sd at 100 1.5 times the reference's (16 notes) |
| each note's cutoff (16 notes), sd | 64 / 80 / 100 / 127 | 0.30 / 0.77 / 1.67 / 3.99 semitones | 0.34 / 0.88 / 1.90 / 4.53 (the same 16 uniform draws scaled; their sample sd 1.14 times the law's) | within 16 notes' scatter |
| each note's cutoff, mean | 64 / 80 / 100 / 127 | +0.01 / +0.31 / +0.34 / +0.16 semitones (standard errors 0.07-1.0) | 0 (the law) | within two standard errors |
| ageing 200 against 100 at drift 100 | 100 | no difference beyond the scatter (`docs/coverage.md`) | ignored | pass |

The cutoff's spread at drift 64 changed from +-0.07 to +-0.51 semitone (uniform; sd 0.30), so probe A's renders (drift 64) changed: its
stored cross-build statistics were taken again; the probe A acceptance rows above were not re-run with it (the cutoff's mean is
unchanged, each note's cutoff now scatters by sd 0.3 semitone).

# Acceptance: short releases (round 8)

Probes measurement run va-round8 (2026-11-14) batches R and R2: a sine at key 96 (2093 Hz) held at full level, 12 notes (R2; R: 4);
its level after each note-off from the full-band analytic signal (sample resolution). The amplitude EG: a line through the level in dB
from -3 to -40 dB under the hold. The filter EG: the sine through LPF24 at 500 with EG depth 352 and the amplitude EG holding, its level
mapped to the EG's level through a static bank of depths 256-352 (each side its own bank), a line through log(EG level) from 0.7 to
0.15. The engine renders the same patches and events (`vcbench render`) through the same analysis (`anR2.py`). The reference's time
constant varies from voice to voice (the same voices give the same values again after a reload); the tolerance is three standard errors
of its 12-voice mean.

| release | reference (12 voices: mean, sd) | engine | difference | result |
|---|---|---|---|---|
| amplitude 0 / 8 / 16 / 24 | 0.84, 0.57 / 0.64, 0.39 / 0.97, 0.59 / 1.34, 0.55 ms | 0.63 / 0.79 / 0.96 / 1.21 | -25 / +24 / -2 / -10 % | pass (within 1.4 standard errors) |
| amplitude 32 / 40 / 48 / 52 | 1.53, 0.58 / 1.53, 0.42 / 2.20, 0.65 / 2.61, 0.54 ms | 1.45 / 1.83 / 2.21 / 2.57 | -5 / +20 / +1 / -2 % | pass (40: 2.5 standard errors) |
| amplitude 55 / 56 / 60 / 64 | 2.82, 0.57 / 2.60, 0.43 / 3.19, 0.57 / 3.77, 0.52 ms | 2.83 / 2.92 / 3.28 / 3.63 | 0 / +12 / +3 / -4 % | pass (56: 2.6 standard errors) |
| filter EG 55 / 60 / 64 / 70 / 80 | 2.77, 0.45 / 3.27, 0.62 / 3.90, 0.56 / 4.85, 0.68 / 6.72, 0.41 ms | 2.88 / 3.33 / 3.71 / 4.68 / 6.27 | +4 / +2 / -5 / -4 / -7 % | pass |
| filter EG 100 / 128 (R, 4 voices) | 13.98 / 47.4 ms | the law: 14.74 / 48.2 | +5 / +2 % | pass |
| filter EG under 55 | not resolved (the filter's own response hides the EG; notes scatter 2-80 ms) | the amplitude's law | | reported |
| the voice-to-voice spread (sd 0.4-0.65 ms at ageing 100; 0.80 / 0.28 ms at ageing 0 / 200, release 55) | 16-voice spread built (`Ageing`) | matches within 0.05-0.12 ms (`testAgeing`) | | pass |

# Acceptance: the filter LFO's depth law (round 8)

Round 7's A3 statics and round 8's batch F (depths 264-296, 232, 192, 128): a saw at key 36 through LPF24 at 500, a square LFO at speed
120 with key-on reset, the swing of harmonics 3-6 (90th less 10th percentile of 0.1 s frames). Each reference swing was matched to an
engine sweep (26.6 cents a step) at a fractional depth, giving the cents a step the reference moves: 25.00-25.39 at every depth, the law
25.17 (24 depths, within 0.83 %). The engine with it renders the same patches through the same analysis (`engFL.py`):

| depths (steps from 256) | points | reference swings | engine | tolerance | result |
|---|---|---|---|---|---|
| +8 / +16 / +24 / +32 / +40 | 5 | 6.05 / 11.87 / 17.54 / 22.98 / 28.23 dB | -0.01 / +0.07 / +0.11 / +0.11 / +0.01 dB | 0.5 dB | pass |
| +44 to +64 (300-306, 320) | 6 | 30.83-41.96 dB | -0.12 to +0.20 dB | 0.5 dB | pass |
| +92 to +128 (348-354, 384) | 6 | 57.39-75.57 dB | -0.41 to +0.17 dB | 0.5 dB | pass |
| -24 / -45 to -49 / -64 / -128 (232, 207-211, 192, 128) | 7 | 17.54-75.56 dB | -0.02 to +0.20 dB | 0.5 dB | pass |

This replaces round 7's known difference (the swings 4-5 % large, +1.4 to +3.6 dB, with 26.6 cents a step).

# Acceptance: the quiet end of a release (0.11.0)

A released note ends once a bound of its output is below -96 dBFS (`docs/design.md`, the quiet end of a release); the reference
plays every release to the envelope's end.

| case | reference | engine | result |
|---|---|---|---|
| a released note whose bound falls below -96 dBFS before its envelope ends (tests/core quiet_end: a saw at level 0.001, release 200: the envelope's own end 6.12 s after the note-off) | plays to the envelope's end | ends at the bound's -96 dBFS (2.27 s there; with the level box moved to its top 0.1 s before, its output under -96 dBFS over the last 50 ms) | known difference (deliberate, approved by the owner) |

# Acceptance: the AN-X gaps of 2026-12-24 (after 0.18.2)

Probes measurement run va-anx-gaps-2026-12-24, one sound at a time at 44.1 kHz; the engine renders the same patches.

| quantity | reference | engine | tolerance | result |
|---|---|---|---|---|
| audio-rate pitch LFO (336, 400, 415: the sidebands of a sine) | -37.3, -55.2, -60.1 and -15.7 dB | within 0.1 dB | 0.5 dB | pass (tests/core) |
| edge of a slow square LFO (speeds 150, 208, 280; amplitude and pitch), 10 to 90 % | 363-366 us | 290-293 us (as before) | - | known difference (inaudible; the engine's ramp over a control step) |
| filter EG depth 64-128 and boxes past 64, filters 1 and 2 (harmonics 2-10) | - | within 0.2 dB | 0.25 dB | pass |
| part FEG depth 32, 64, 96, 110, 126 (harmonics over the takes' noise) | - | within 0.35 dB | 0.35 dB | pass |
| HPF18 / HPF6 pass-band gain at 0-300 and 980-1023 | -2.37 to +5.32 / -0.87 to +19.93 dB | within 0.05 dB | 0.08 dB | pass |
| amplitude LFO phases 0, 3, 4, 8 (the level along the note) | - | sine and triangle within 0.01 dB; saw and square within 0.5 dB on their edges | 0.5 dB | pass |
| boxes on 126, 132, 407 (EG depths) | between the statics half a step apart that the law names | the same place | the bracket | pass |
| boxes on 133, 406, 408, 409, 403, 56, 57 (58 and 59 taken as 57) | sound as the static value the law names | that value | exact | pass (133 and 408: whole or half steps not told apart) |
| part LFO on the wave folder's texture (depth 32, second harmonic) | swings 8.9 dB | 9.0 dB | 0.4 dB | pass |
| part LFO random speed (depths 34, 64, 127; 409 cycles) | one rate a cycle, over 1 +- depth / 128; the fastest rarer than uniform (Kolmogorov distance 0.122, 5 % limit 0.067), mean rate 0.93-1.00 | uniform over the same range | - | known difference (the distribution) |
| oscillator 3's ring level (0, 255); legato slope (0, 3, 7) | no effect | no effect | - | pass |

# Acceptance: the last 16 AN-X parts with an engine gap, 2026-12-25 (after 0.18.3)

Probes measurement run va-anx-last16-2026-12-25, one sound at a time at 44.1 kHz; the engine renders the same patches.

| quantity | reference | engine | tolerance | result |
|---|---|---|---|---|
| portamento time box (52) in time modes 0-3, +8 from 33 against the static 49 (glides of 24 semitones, 5 to 95 % of the way) | 145-316 ms, within 1 ms of the static 49's (mode 2: 1.5 ms) | the static 49's exactly (tests/core) and within 5 ms of the reference | 5 ms | pass (span 128; 127, used before, was a step short) |
| the same box moving a glide under way in modes 1 and 3 | the rest of the glide at the new time's rate | the same | - | pass (the takes' controller times scatter by up to 0.2 s, so the rates are compared, not the moments) |
| portamento time 0, stored or by a box (5 to 95 %) | 15 ms | 2-5 ms | - | known difference (as before) |
| box on the modifier EG's release (413), +8 / +16 from 100 (the folder's harmonics 20 dB down after the note-off) | 149 / 600 ms, 3 and 5 % under the statics 132 and 164 (154 / 634) | sounds as the static 131 / 163 (tests/core) | a step (4.5 %) | pass |
| the modifier EG's release itself, statics 100-164 (harmonics 12 / 20 dB down) | at 100, 116, 132, 164: 23, 58, 98, 412 / 39, 86, 154, 634 ms | 29, 55, 111, 443 / 34, 64, 130, 518 ms | - | known difference (the release law, not the box) |
| envelope follower 1 on the part's own output, through a pitch box | 1 / 96 of the box's range a dB; -12 dB of level as -12 dB of the follower's gain; a silent part's is 0, which a bipolar box plays as its lowest output | takes the value from the host (tests: as the mod wheel at the same value) | - | pass (the host computes it) |
| user curve 1 (bank 1, type 0), 128 wheel values, two takes | whole numbers, both takes alike | the table | exact | pass |
