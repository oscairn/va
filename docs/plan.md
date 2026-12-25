# Oscairn VA: plan

## 1. Status

Version 0.11.1 (the version measured below). Written in Rust since the port after 0.16.1 (section 4).
From 0.11.2 the voice budget counts notes and answers draft 2's importance report ([design.md](design.md#the-voice-budget)).

## 2. Supported

What the engine plays of the reference's analog engine today, in short. The parameter-by-parameter record, with the
ranges each law was checked over, is [coverage.md](coverage.md); plugin parameters: [parameters.md](parameters.md);
comparison with the reference: [acceptance.md](acceptance.md); cost: [cost.md](cost.md); design:
[design.md](design.md). A patch is the model's raw parameter values (`core/params.inc`).

| Area | Played today | Not yet (reported, not approximated) |
|---|---|---|
| Oscillators | three oscillators, all five waves; octave and pitch; pitch EG (shared part pitch EG) and pitch LFO depth; pulse width on all three with its EG (oscillator EG) and LFO; out level 90-511 and out level velocity sensitivity (1-511 on all three); oscillator reset modes (Off, Phase, Tune, Full); unison with detune and spread; voltage drift; self sync on all three with its EG depth (the oscillator EG) and its LFO depth; wave shaper on sine and square (width 128) with EG, LFO and box 131; FM and ring on oscillators 1-2 (oscillator 3 the modulator, silent or not, with all that shapes its wave); output invert and select on all three; the noise generator (level with its velocity sensitivity, tone, out select) | wave shaper on saw, saw 2, triangle and non-square pulse; the velocity sensitivities of pitch EG, FM, pulse width and self sync and oscillator 3's sync LFO; oscillator 3's pulse width other than 128 (and its pulse width EG); the noise generator's velocity sensitivity |
| Filters | two filters: low-pass 24/18/12/6, high-pass 24/18/12/6 and thru; cutoff 0-1023; key follow; cutoff velocity; envelope depth 64-448; LFO depth; low-pass and high-pass resonance 0-255 across all cutoffs (including high-pass resonant pass-band gain fade and output one-zero FIR); filter 1's out level; saturator drive 0-80 | band-pass types; filter 2's out level other than 64; saturator velocity sensitivity |
| Envelopes | pitch, filter, oscillator and amplitude envelopes (times over 0-255) | envelope time velocity sensitivity |
| LFOs | every LFO at speeds 0-415 (up to 1357 Hz); the pitch LFO; filter LFO (all five waves, phase and reset); amplitude LFO with the sine and its phase | filter LFO delay and fade-in; the amplitude LFO's other waves, delay and fade in; the part LFO with any depth |
| Level | amplitude level 56-511; amplitude LFO depth; level velocity sensitivity (full 1-511 range) and part velocity curve (depth and offset); level key follow (ceiling at 511 verified across levels 128-511 and with velocity) | part detune |
| Modulation | 16 controller boxes (sources 0-3 and 6-37, the motion sequence's lanes 18-21 and the envelope followers 22-37 as parameters the host sends; foot controller 2 and the foot switch as plugin parameters) plus 4 key controller sets (per-key polyphonic aftertouch `0xAn` and targeted CLAP pressure), the box destinations as modulatable parameters ([parameters.md](parameters.md)), among them the part's pitch, every LFO's speed, the amplitude LFO's depth, the unison detune and spread, mono/poly, the pan (a balance), the filter saturator drive (0-80), the pulse width LFO depth, the sync pitch with its EG and LFO depths, the FM and ring levels, the noise level and tone; knobs 1-8, ribbon and switches 1-2 as parameters | other box destinations (effect, send and arpeggio destinations are the host's; the oscillator, filter and amplitude LFOs' own speeds, the wave folder's type, the modifier EG's attack and decay); the audio input's and the master's envelope followers; unmeasured curves |
| Voices | mono and poly, key assign, portamento (switch, time, mode, time mode), pitch bend range, note shift, zone limits and transposes, polyphony limit, pan modulation (random, alternate, scaling); the part's filter and envelope offsets, seven of them parameters that move sounding notes | key-on delay; micro tuning |
| Modifier | wave folder only at its neutral depth | the wave folder |
| Outputs | an output bus per sound (main or sound bus 1-8) | - |

## 3. Coverage

Measured with VA 0.11.1 on 2026-11-17. Two sets of Performances of the reference were converted: its factory (stock) set of 3631 Performances and a personal library of 87 Performances. "Fully covered": the engine's own coverage report lists nothing for that part that the engine does not play; it says nothing about effects, controls, scenes or sequences. "Best effort": the part plays, with at least one item reported. Neither set has a Performance with no sound-affecting drop yet (0 of 3631, 0 of 87): every Performance still needs work somewhere, in this plugin or elsewhere.

Counted again on 2026-11-21 with the engine's own report on the stock set read through the converter (no conversion): 4 of 814 parts fully covered at 0.11.4, **9 at 0.11.5**. The personal library was not counted again.
On 2026-12-23, the same way: 137 of 814 at 0.17.0 and **209** after it; 429 and **649** with nothing reported but the host's items.
On 2026-12-24, the same way: 209 of 814 at 0.18.2 and **228** after it; 649 and **798** with nothing reported but the host's items. The 16 parts (13 Performances) left with an item of the engine's: envelope-following box sources (22-25), the portamento time box in time modes 1 and 3, a user curve and a box on the modifier EG's release (413).
On 2026-12-25, the same way: 228 of 814 at 0.18.3 and **232** after it; 798 and **814** with nothing reported but the host's items. The envelope followers count as covered because the engine takes their values; it plays them only where the host computes and sends them.

| Parts on this engine | Total | Fully covered | Best effort | Muted |
|---|---|---|---|---|
| Stock set | 814 | 3 | 811 | 0 |
| Personal library | 45 | 34 | 11 | 0 |

### Gaps

155 gaps of the stock set belong to this engine. "Changes the sound" is a classification of the gap, not a listening test: a stored value away from its default that is not carried counts as sound-affecting whether or not it is heard in a given Performance. Counts are Performances and parts of the stock set that carry the gap; parts switched off or muted are not counted against their other gaps. Where the engine's report gives a reason, it follows the
parameter id.

| Gap | Performances (stock) | Parts (stock) | Changes the sound | Status |
|---|---|---|---|---|
| `BoxN ControllerSetDestination`: controller box destination: not built | 474 | 683 | yes | partly done (0.11.5): the report names each destination's class: the host's (an effect's parameter, a send, the arpeggio, the motion sequence, the part's pan), out of scope (self sync, wave shaper, FM, ring, noise, the modifier; after 0.11.8 the wave shaper and the modifier), not built (the pitch and pulse width EGs, the part LFO); played since: 54 (the part's pitch), 119 (every LFO's speed), 150 (the amplitude LFO's depth), 375 and 376 (the unison detune and spread), 53 (mono/poly), 118 (the pan, a balance); after 0.11.8: 128-130 (the sync pitch and its EG and LFO depths), 134 (the FM level), 135 (the ring level), 137 and 138 (the noise tone and level); after 0.18.2: 56-59 (the part LFO's speed and depths), 120 and 121 (the pitch EG's attack and release), 126 (the pulse width's EG depth), 132 and 133 (the wave shaper's EG and LFO depths), 403 (the modifier LFO's speed), 406-409 (the wave folder's depth, EG and LFO depths and texture) |
| `AmplitudeLevelVelocitySensitivity`: velocity sensitivity: measured only at 0 (no effect) | 202 | 312 | yes | done: full 1-511 range measured (`c = 512 / (256 - \|s\|)` past 128) and played |
| `Filter1FilterSaturatorDrive`: saturator drive: measured at 0, 2, 4, 7, 8, 12, 15, 16 and 23 | 188 | 272 | yes | done: memoryless saturator `s = z / sqrt(1 + z^2)`, `y = (g_small / g_in) (s + 0.25 s^2 - dc)` across 0-80 with per-drive small-signal gain table |
| `PartKeyControllerSet1Switch`: key controller boxes: not built | 164 | 220 | yes | done: per-key polyphonic aftertouch (`0xAn` / targeted CLAP pressure), sets 1-4 played (measured 2026-12-17) |
| `Filter1FilterResonance`: resonance at high cutoffs: the fit misses by over 1 dB there (any value to 2.1 kHz, LPF24 0.7 kHz; to 64 up to 5.9 / 2.1 kHz; 32 anywhere) | 162 | 208 | yes | done: damping ceiling restricted to q > 1 (r < 32) and resonant low-pass output zero (1 - k) lp[n] + k lp[n - 1] with k = max(0, fc / 44100 - 0.5 q^2); fits LPF12/18/24 within 0.1 dB RMS up to cutoff 1023 and the 22.05 kHz ceiling |
| `BoxN ControllerSetCurveType`: controller box curve: not measured | 135 | 184 | yes | partly done (0.11.4): 35 preset curves measured at the mod wheel's 128 values; counted again with the engine's report on the stock set read through the converter, 60 parts (49 Performances) on curves still not measured (fully covered parts 3 to 4); 0.11.6: 46 more measured, not counted again; after 0.17.0 every curve the stock boxes use but one (a library bank's) |
| `AmplitudeSaturatorDrive`: saturator drive: measured at 0, 2, 4, 7, 8, 12, 15, 16 and 23 | 115 | 194 | yes | done: `z = clamp(g_in(d) x, +-16/3)`, `s = z / sqrt(1 + z^2)`, `y = (g_small / g_in) (s + 0.116133 s^2 - dc)` across 0-80 with per-drive small-signal gain table (0.0139 dB RMS across 191 harmonic points, measured 2026-12-17); sits after amp EG and filter out levels, before amp level |
| `Filter1FilterOutLevel`: filter out level: no measured law | 106 | 134 | yes | done (0.11.5): 6.0206 / 16 dB a step, every type alike (filter 2's still reported) |
| `Ageing`: aging: no effect on the drift (0-200 at drift 0, 100-200 at drift 64 and 100); with a release under 100 it moves the voices' spread of release times, not built | 105 | 157 | yes | done |
| `AmplitudeLevelKeyFollow`: amplitude key follow: no measured law | 105 | 152 | yes | done (0.11.5): measured at eight values over keys 24-108; played |
| `FilterCutoffLFOWave`: filter LFO wave: only the sine verified on the filter LFO | 101 | 127 | yes | done |
| `RandomPanDepth`: pan modulation: not built | 94 | 119 | yes | done |
| `NoiseGeneratorOutLevel`: noise: out of scope | 88 | 145 | yes | done (after 0.11.8): measured (va-units-2026-12-14) and played |
| `AlternatePanDepth`: pan modulation: not built | 83 | 104 | yes | done |
| `Osc1OscillatorFMLevel`: FM: out of scope | 79 | 133 | yes | done (after 0.11.8): measured (va-units-2026-12-14) and played |
| `Osc1OscillatorSelfSyncEGDepth`: sync: out of scope | 72 | 97 | yes | done (after 0.11.8): measured (va-units-2026-12-14) and played |
| `Osc1OscillatorPitchEGDepth`: pitch EG: not built | 68 | 103 | yes | done |
| `Osc1OscillatorSelfSyncPitch`: sync: out of scope | 67 | 94 | yes | done (after 0.11.8): measured (va-units-2026-12-14) and played |
| `PartKeyControllerSet2Switch`: key controller boxes: not built | 63 | 87 | yes | done: see `PartKeyControllerSet1Switch` |
| `BoxN ControllerSetSource`: controller box source: not built (sequenced and envelope-following sources) | 63 | 81 | yes | done: the motion sequence's lanes 1-4 and the envelope followers 1-16 are parameters the host sends; the audio input's and the master's followers (in no stock part) are reported |
| `Osc2OscillatorPitchEGDepth`: pitch EG: not built | 56 | 72 | yes | done |
| `Osc2OscillatorOutLevelVelocitySensitivity`: velocity sensitivity: no measured law | 55 | 80 | yes | done: same multiplicative gain law as `AmplitudeLevelVelocitySensitivity` (measured 2026-12-17) |
| `Osc2OscillatorSelfSyncPitch`: sync: out of scope | 52 | 75 | yes | done (after 0.11.8): measured (va-units-2026-12-14) and played |
| `Osc1OscillatorOutLevelVelocitySensitivity`: velocity sensitivity: no measured law | 51 | 77 | yes | done: same multiplicative gain law as `AmplitudeLevelVelocitySensitivity` (0.105 dB RMS, measured 2026-12-17) |
| `OSCReset`: oscillator reset modes: not built (free running only) | 50 | 65 | yes | done: Off/Phase/Tune/Full (bit 0 resets oscillator phases to 0 on note-on; bit 1 clears `drift_mean`, measured 2026-12-17) |
| `Osc1OscillatorRingLevel`: ring: out of scope | 49 | 71 | yes | done (after 0.11.8): measured (va-units-2026-12-14) and played |
| `Filter2FilterSaturatorDrive`: saturator drive: measured at 0, 2, 4, 7, 8, 12, 15, 16 and 23 | 46 | 58 | yes | done: built 0-80, filter 1's law in series |
| `Filter2FilterResonance`: high-pass resonance: its pass-band gain not measured | 45 | 56 | yes | done: HPF24/18/12 section A cutoff-gain fade `w(r)` (r 16->112) + output one-zero FIR (0.054 dB RMS across 56 combos, measured 2026-12-17); HPF6 invariant |
| `AmplitudeEGDecayTime`: decay (with its boxes): law measured 100-255 | 42 | 70 | yes | done: shares `AMP_REL_LOW` under 100 spliced to `AMP_DECAY` at 100 (measured 2026-12-17; `FilterCutoffEGDecayTime` also verified 48-96) |
| `Osc1OscillatorWaveShaper`: wave shaper: out of scope | 42 | 49 | yes | done: all 5 waves built (5th-order polynomial + quadratic soft-clipper; pulse bypassed, 0.0001 dB) |
| `Osc3OscillatorOutLevelVelocitySensitivity`: velocity sensitivity: no measured law | 38 | 59 | yes | done: same law as oscillator 1 (measured 2026-12-17) |
| `Osc2OscillatorOutLevel`: a box raising a silent oscillator: not built | 38 | 44 | yes | done: oscillators at level 0 with a box on destination 136 enter the plan and low-level knots 8-90 are measured (2026-12-17) |
| `Filter1FilterSaturatorDriveVelocitySensitivity`: saturator velocity sensitivity: not built | 38 | 43 | yes | done: adds `trunc(s * 80 * v' / 32768)` steps after `vel_curve`, clamped to 0-80 (raises from 0 too; F1 and F2 verified 2026-12-17) |
| `Osc2OscillatorFMLevel`: FM: out of scope | 36 | 48 | yes | done (after 0.11.8): measured (va-units-2026-12-14) and played |
| `AmplitudeLFOWave`: amplitude LFO wave: only the sine's phase is measured | 35 | 46 | yes | done: all 5 waves measured and implemented (falling saw `1 - 2 ph`, square unshifted, triangle/sine `+0.25` shifted, random/S&H; measured 2026-12-17) |
| `Osc3OscillatorPulseWidth`: oscillator 3's pulse: only width 128 is built | 33 | 45 | yes | done: shares oscillators 1-2's `0.01 + 0.98 raw / 256` PW law and PW EG (verified 2026-12-17) |
| `BoxN ControllerSetCurveType`: controller box curve: measured at 17 points, a live source moves between them | 32 | 36 | yes | done (0.11.4): the 7-bit sources land on the curves' 128 measured values; the bend, which moves between them, is reported (counted again: 0 parts) |
| `Osc1OscillatorSelfSyncLFODepth`: sync: out of scope | 31 | 46 | yes | done (after 0.11.8): measured (va-units-2026-12-14) and played |
| `BoxN ControllerSetDestination`: controller box on oscillator 3's level: not built | 31 | 40 | yes | done: `DOscLevel3` wired on destination 136 including raising from level 0 (verified 2026-12-17) |
| `Filter2FilterOutLevel`: filter out level: no measured law | 30 | 37 | yes | done: same `6.0206 / 16` dB/step law as filter 1 across 32-96, including thru (measured 2026-12-17) |
| `PitchLFOFadeInTime`: pitch LFO fade-in under 96: shorter than 76 ms, not resolved | 29 | 40 | yes | done: verified 0-214 (`2^((raw - 154.5) / 15.7)` s) |
| `Filter1FilterResonanceVelocitySensitivity`: resonance velocity sensitivity: measured at velocities 1 and 127 only | 29 | 38 | yes | done: `trunc(-s (127 - v') / 256)` for `s > 0`, `trunc(s v' / 256)` for `s < 0` verified across v=1..127 (F1 and F2, 2026-12-17) |
| `BoxN ControllerSetDestination`: controller box on oscillator 3's pulse width: not built | 28 | 30 | yes | done: `DPw3` wired on destination 125 (verified 2026-12-17) |
| `Osc3OscillatorPitchEGDepth`: pitch EG: not built | 27 | 43 | yes | done |
| `Osc2OscillatorRingLevel`: ring: out of scope | 27 | 40 | yes | done (after 0.11.8): measured (va-units-2026-12-14) and played |
| `PartKeyControllerSet3Switch`: key controller boxes: not built | 27 | 40 | yes | done: see `PartKeyControllerSet1Switch` |
| `BoxN ControllerSetDestination`: controller box on filter 2's cutoff LFO depth: not measured | 27 | 38 | yes | done: `DLfoCutDepth2` wired on destination 144, sharing filter 1's law (verified 2026-12-17) |
| `ScalingPanDepth`: pan modulation: not built | 27 | 30 | yes | done |
| `Osc1OscillatorPulseWidthEGDepth`: pulse width EG: not built | 26 | 39 | yes | done |
| `Filter1FilterSaturatorDrive`: filter 1's saturator with filter 2 a filter: the saturators run after both filters, so not built | 26 | 37 | yes | done: F1 saturator runs between F1 and F2 (before `Filter1FilterOutLevel`, which scales F2 and amp saturator inputs; verified 2026-12-17) |
| `FilterCutoffLFOFadeInTime`: filter LFO fade-in: not measured on the filter LFO | 26 | 32 | yes | done: verified `1 - (1 - u)^2` over `2^((x - 154.5) / 15.7)` s across 0-214 (measured 2026-12-17) |
| `Osc2OscillatorSelfSyncEGDepth`: sync: out of scope | 25 | 37 | yes | done (after 0.11.8): measured (va-units-2026-12-14) and played |
| `Osc2OscillatorWaveShaper`: wave shaper: out of scope | 25 | 36 | yes | done: see `Osc1OscillatorWaveShaper` |
| `FilterCutoffLFODelayTime`: filter LFO delay: not measured on the filter LFO | 25 | 31 | yes | done: verified `0.00563 d^1.5` s across 0-127 gating a running LFO (measured 2026-12-17) |
| `Osc1OscillatorPulseWidthLFODepth`: pulse width LFO depth: measured 128-192 | 23 | 31 | yes | done: measured across 1-255 (negative depths invert phase) and with box 127 |
| `Osc3OscillatorSelfSyncPitch`: sync: out of scope | 23 | 31 | yes | done (after 0.11.8): measured (va-units-2026-12-14) and played |
| `Filter2FilterResonance`: resonance at high cutoffs: the fit misses by over 1 dB there (any value to 2.1 kHz, LPF24 0.7 kHz; to 64 up to 5.9 / 2.1 kHz; 32 anywhere) | 23 | 26 | yes | done (same law as filter 1) |
| `PartLfoLFODepth1`: part LFO: not built | 22 | 37 | yes | done: Part LFO implemented (13 waves, speed 0-63, phase, delay/fade-in/hold/fade-out, reset, per-unit switch & depth ratio, destinations 79-85/87-88; 0-55 reported as host, 86 as out of scope; 2026-12-17) |
| `FilterCutoffEGReleaseTime`: release (with its boxes): law measured 55-255 | 22 | 30 | yes | done: shares `AMP_REL_LOW` down to 0 (verified 2026-12-17 at 0-64) |
| `AmplitudeEGTimeVelocitySensitivity`: EG time velocity sensitivity: no measured law | 21 | 33 | yes | done: adds `-round(s * v' / 256)` raw steps to attack, decay and release after `vel_curve`, clamped to 0-255 (verified 2026-12-17) |
| `Osc1OscillatorWaveShaperEGDepth`: wave shaper: out of scope | 21 | 31 | yes | done: see `Osc1OscillatorWaveShaper` |
| `Osc2OscillatorSelfSyncLFODepth`: sync: out of scope | 21 | 28 | yes | done (after 0.11.8): measured (va-units-2026-12-14) and played |
| `PartDetune`: part detune: not built | 20 | 31 | yes | done: `trunc((raw - 128) * 50 / 127)` integer cents clamped to `[-50, +50]` (verified 2026-12-17) |
| `AmplitudeLFOFadeInTime`: amplitude LFO fade-in: not measured | 19 | 26 | yes | done: verified `1 - (1 - u)^2` over `2^((x - 154.5) / 15.7)` s (2026-12-17) |
| `FilterCutoffEGDecayTime`: decay (with its boxes): law measured 100-255 | 19 | 24 | yes | done: shares `AMP_REL_LOW` down to 0 (verified 2026-12-17 at 0-64) |
| `Osc1OscillatorFMLevelVelocitySensitivity`: velocity sensitivity: no measured law | 19 | 23 | yes | done: adds `round(s * v' / 128)` raw steps to FM level after `vel_curve`, clamped to 0-255 (raises from 0 too; osc 1-2 verified 2026-12-17) |
| `ModifierWaveFolder`: wave folder: out of scope | 18 | 30 | yes | done: built pre-filter after osc HPF: types 0-1, texture, velocity sensitivity, modifier EG and LFO (0.025-0.48 dB RMS) |
| `PartKeyControllerSet4Switch`: key controller boxes: not built | 18 | 24 | yes | done: see `PartKeyControllerSet1Switch` |
| `FilterCutoffEGTimeVelocitySensitivity`: EG time velocity sensitivity: no measured law | 17 | 24 | yes | done: see `AmplitudeEGTimeVelocitySensitivity` |
| `Osc2OscillatorPulseWidthLFODepth`: pulse width LFO depth: measured 128-192 | 16 | 23 | yes | done: measured across 1-255 and with box 127 |
| `AmplitudeLFODelayTime`: amplitude LFO delay: not measured | 16 | 20 | yes | done: verified `0.00563 d^1.5` s (2026-12-17) |
| `FilterCutoffLFOSpeed`: filter LFO speed over 320: audio rate, not built | 15 | 20 | yes | done: see `PitchLFOSpeed` |
| `Osc2OscillatorOutLevel`: out level under 90 (with its boxes): no measured law | 15 | 19 | yes | done: low-level knots 8-90 measured in `va#55` (0/1 silent) |
| `Osc3OscillatorSelfSyncLFODepth`: sync: out of scope | 15 | 18 | yes | done: as oscillator 1's |
| `Osc2OscillatorPulseWidthEGDepth`: pulse width EG: not built | 14 | 27 | yes | done |
| `Osc1OscillatorWaveShaperLFODepth`: wave shaper: out of scope | 14 | 20 | yes | done: see `Osc1OscillatorWaveShaper` |
| `Osc3OscillatorSelfSyncEGDepth`: sync: out of scope | 14 | 19 | yes | done (after 0.11.8): measured (va-units-2026-12-14) and played |
| `Filter2FilterCutoffLFODepth`: filter 2 LFO depth: not measured | 14 | 16 | yes | done: shares filter 1's `25.17` cents/step law across 128-384 (verified 2026-12-17) |
| `Osc3OscillatorOutLevel`: out level under 90: no measured law | 14 | 16 | yes | done: knots 8-90 measured (0/1 silent; 2026-12-17) |
| `Filter2FilterSaturatorDriveVelocitySensitivity`: saturator velocity sensitivity: not built | 13 | 17 | yes | done: see `Filter1FilterSaturatorDriveVelocitySensitivity` |
| `KeyOnDelayTimeLength`: key-on delay: not built | 13 | 16 | yes | done: 128-entry 64-frame-at-44.1-kHz table + tempo-synced note lengths 5-21, sample-accurate pending queue (verified 2026-12-17) |
| `Filter1FilterType`: band-pass filters: not built | 11 | 16 | yes | done: BPF12 (9) and BPF6 (10) implemented using the `hp -> bp -> lp` SVF update order and `BP6` gain table with `hp_res_w` resonance fade (0.0003-0.027 dB RMS; 2026-12-17) |
| `Osc1OscillatorWave`: controller box on the wave with a pulse width other than 128 or moving: not built | 11 | 16 | yes | done: wave box with PW != 128 or moving routed to sync kernels with dynamic pulse switch |
| `Osc3OscillatorWaveShaper`: wave shaper: out of scope | 11 | 16 | yes | done: see `Osc1OscillatorWaveShaper` |
| `Osc1OscillatorPitchEGDepthVelocitySensitivity`: velocity sensitivity: no measured law | 11 | 12 | yes | done: multiplicative ratio curve (`VEL_FEG`, same as filter EG depth) after `vel_curve` |
| `BoxN ControllerSetCurveType`: controller box curve: measured at 17 points, the knob is between them | 10 | 18 | yes | done: straight between the wheel's values, as the reference |
| `Osc2OscillatorPulseWidthVelocitySensitivity`: velocity sensitivity: no measured law | 10 | 17 | yes | done: adds `trunc(s * v' / 256)` after `vel_curve`, clamped to 0-255 |
| `PartLfoLFODepth2`: part LFO: not built | 10 | 16 | yes | done: see `PartLfoLFODepth1` |
| `Osc1OscillatorRingLevelVelocitySensitivity`: velocity sensitivity: no measured law | 10 | 13 | yes | done: adds `round(s * v' / 128)` after `vel_curve`, clamped to 0-255 |
| `Osc1OscillatorSelfSyncPitchVelocitySensitivity`: velocity sensitivity: no measured law | 10 | 12 | yes | done: adds `trunc(s * v' * 192 / 32768)` after `vel_curve`, clamped to 0-192 |
| `Osc3OscillatorPulseWidthEGDepth`: pulse width EG: not built | 10 | 12 | yes | done: same `2 * (depth - 128)` law as oscillators 1-2 (verified 2026-12-17) |
| `Osc2OscillatorPitchEGDepthVelocitySensitivity`: velocity sensitivity: no measured law | 10 | 11 | yes | done: multiplicative ratio curve (`VEL_FEG`, same as filter EG depth) after `vel_curve` |
| `Filter1FilterCutoffLFODepth`: filter LFO depth (with its boxes): verified up to 128 steps from 256 | 9 | 11 | yes | done: verified linear across full 64-448 range (25.17 cents/step from 256) |
| `Filter1FilterCutoffLFODepth`: filter LFO depth: verified up to 128 steps from 256 | 9 | 11 | yes | done: verified linear across full 64-448 range (25.17 cents/step from 256) |
| `Osc1OscillatorOutLevel`: a box raising a silent oscillator: not built | 9 | 9 | yes | done: see `Osc2OscillatorOutLevel` |
| `Osc1OscillatorWaveShaperVelocitySensitivity`: velocity sensitivity: no measured law | 8 | 12 | yes | done: adds `round(s * v' / 128)` after `vel_curve`, clamped to 0-255 |
| `Osc2OscillatorFMLevelVelocitySensitivity`: velocity sensitivity: no measured law | 8 | 10 | yes | done: see `Osc1OscillatorFMLevelVelocitySensitivity` |
| `PartAEGAttackTime`: part offset: not built | 7 | 14 | yes | done: adds `round((raw - 64) * 255 / 64)` (`255` at 127) clamped to 0-255 |
| `PartAEGReleaseTime`: part offset: not built | 7 | 13 | yes | done: adds `round((raw - 64) * 255 / 64)` (`255` at 127) clamped to 0-255 |
| `Osc3OscillatorWaveShaperEGDepth`: wave shaper: out of scope | 7 | 10 | yes | done: see `Osc1OscillatorWaveShaper` |
| `Osc3OscillatorFMLevelVelocitySensitivity`: velocity sensitivity: no measured law | 7 | 7 | yes | done: oscillator 3 has no FM |
| `Osc3OscillatorRingLevelVelocitySensitivity`: velocity sensitivity: no measured law | 7 | 7 | yes | done: oscillator 3 has no ring modulation |
| `PartVelocitySensitivityDepth`: velocity curve: measured only at depth 64 | 6 | 10 | yes | done: `v' = clamp(v * depth / 64 + (offset - 64) * 2, 0, 127)` before all velocity sensitivities |
| `Osc2OscillatorWaveShaperLFODepth`: wave shaper: out of scope | 6 | 9 | yes | done: see `Osc1OscillatorWaveShaper` |
| `Filter2FilterType`: band-pass filters: not built | 6 | 7 | yes | done: see `Filter1FilterType` |
| `Filter2FilterCutoffEGDepth`: EG depth (with its boxes) under 96: law measured 96-448 (it stops at 448) | 6 | 6 | yes | done: 64-448, filter 1's law |
| `Osc2OscillatorSelfSyncPitchVelocitySensitivity`: velocity sensitivity: no measured law | 6 | 6 | yes | done: adds `trunc(s * v' * 192 / 32768)` after `vel_curve`, clamped to 0-192 |
| `PartFilterResonanceWidth`: part offset: not built | 5 | 11 | yes | done: 4 raw steps a unit on filter 1 |
| `PartLegatoSlope`: legato slope: measured at 0 only | 5 | 11 | yes | done: no effect |
| `PartLfoLFODepth3`: part LFO: not built | 5 | 9 | yes | done: see `PartLfoLFODepth1` |
| `PartLfoLFODestination1`: outside the engine's range 0-69 | 5 | 9 | yes | done: range extended to 0-88 (79-85, 87-88 implemented) |
| `Osc2OscillatorWave`: controller box on the wave with a pulse width other than 128 or moving: not built | 5 | 8 | yes | done: see `Osc1OscillatorWave` |
| `Osc1OscillatorOutSelect`: output to the amplifier: not built | 5 | 6 | yes | done: past the filters to the amplifier |
| `Osc3OscillatorWaveShaperLFODepth`: wave shaper: out of scope | 5 | 6 | yes | done: see `Osc1OscillatorWaveShaper` (osc 3 LFO itself remains separate) |
| `Osc2OscillatorWaveShaperEGDepth`: wave shaper: out of scope | 5 | 5 | yes | done: see `Osc1OscillatorWaveShaper` |
| `PitchLFOSpeed`: pitch LFO speed over 320: audio rate, not built | 5 | 5 | yes | done: 321-415 at shorter control steps |
| `PartAEGDecayTime`: part offset: not built | 4 | 7 | yes | done: adds `round((raw - 64) * 255 / 64)` (`255` at 127) clamped to 0-255 |
| `Filter2FilterCutoff`: HPF18 / HPF6: measured at cutoffs 340-960 | 4 | 6 | yes | done: 0-1023 |
| `Osc1OscillatorOutLevel`: out level under 90 (with its boxes): no measured law | 4 | 4 | yes | done: see `Osc2OscillatorOutLevel` |
| `Osc3OscillatorWaveShaperVelocitySensitivity`: velocity sensitivity: no measured law | 3 | 6 | yes | done: adds `round(s * v' / 128)` after `vel_curve`, clamped to 0-255 |
| `Filter1FilterCutoffEGDepth`: EG depth (with its boxes) under 96: law measured 96-448 (it stops at 448) | 3 | 5 | yes | done: 64-448 |
| `Filter2FilterResonanceVelocitySensitivity`: resonance velocity sensitivity: measured at velocities 1 and 127 only | 3 | 5 | yes | done: see `Filter1FilterResonanceVelocitySensitivity` |
| `Osc2OscillatorRingLevelVelocitySensitivity`: velocity sensitivity: no measured law | 3 | 5 | yes | done: adds `round(s * v' / 128)` after `vel_curve`, clamped to 0-255 |
| `Osc2OscillatorWaveShaperVelocitySensitivity`: velocity sensitivity: no measured law | 3 | 5 | yes | done: adds `round(s * v' / 128)` after `vel_curve`, clamped to 0-255 |
| `Osc3OscillatorPulseWidthVelocitySensitivity`: velocity sensitivity: no measured law | 3 | 5 | yes | done: adds `trunc(s * v' / 256)` after `vel_curve`, clamped to 0-255 |
| `AmplitudeLFOPhase`: amplitude LFO phase: measured at 0 only | 3 | 4 | yes | done: the pitch LFO's phase |
| `Filter1FilterResonance`: high-pass resonance: its pass-band gain not measured | 3 | 4 | yes | done: see `Filter2FilterResonance` |
| `Osc1OscillatorPulseWidthVelocitySensitivity`: velocity sensitivity: no measured law | 3 | 4 | yes | done: adds `trunc(s * v' / 256)` after `vel_curve`, clamped to 0-255 |
| `PartPortamentoTime`: controller box on the portamento time in time modes 1 and 3: not built | 3 | 4 | yes | open |
| `Osc2OscillatorOutSelect`: output to the amplifier: not built | 3 | 3 | yes | done: past the filters to the amplifier |
| `Osc3OscillatorOutSelect`: output to the amplifier: not built | 3 | 3 | yes | done: past the filters to the amplifier |
| `PartVelocitySensitivityOffset`: velocity curve: measured only at offset 64 | 3 | 3 | yes | done: see `PartVelocitySensitivityDepth` |
| `PitchLFODelayTime`: pitch LFO delay over 96: not measured (law extrapolated past 5.3 s) | 3 | 3 | yes | done: the law holds to 127 |
| `PartLfoLFODestination2`: outside the engine's range 0-69 | 2 | 6 | yes | done: see `PartLfoLFODestination1` |
| `PartLfoLFODestination3`: outside the engine's range 0-69 | 2 | 6 | yes | done: see `PartLfoLFODestination1` |
| `PartFilterCutoffFrequency`: the part's cutoff offset on filter 2: not measured | 2 | 5 | yes | done: the part's offsets leave filter 2 alone |
| `Osc3OscillatorPitchEGDepthVelocitySensitivity`: velocity sensitivity: no measured law | 2 | 4 | yes | done: multiplicative ratio curve (`VEL_FEG`, same as filter EG depth) after `vel_curve` |
| `PartFEGDepth`: part FEG depth offset: law measured 56-80 | 2 | 4 | yes | done: 32-96 |
| `Osc3OscillatorSelfSyncPitchVelocitySensitivity`: velocity sensitivity: no measured law | 2 | 3 | yes | done: adds `trunc(s * v' * 192 / 32768)` after `vel_curve`, clamped to 0-192 |
| `Osc3OscillatorWave`: controller box on the wave with a pulse width other than 128 or moving: not built | 2 | 3 | yes | done: see `Osc1OscillatorWave` |
| `PartAEGSustainLevel`: part offset: not built | 2 | 3 | yes | done: adds `round((raw - 64) * 511 / 64)` (`511` at 127) clamped to 0-511 |
| `Osc2OscillatorLFODelayTime`: oscillator LFO delay: not measured | 2 | 2 | yes | done: the pitch LFO's law |
| `Osc2OscillatorLFOFadeInTime`: oscillator LFO fade-in: not measured | 2 | 2 | yes | done: the pitch LFO's law |
| `Osc2OscillatorOutInvertEnable`: invert: not built | 2 | 2 | yes | done: the wave negated |
| `Osc3OscillatorOutInvertEnable`: invert: not built | 2 | 2 | yes | done: the wave negated |
| `Osc3OscillatorRingLevel`: ring: out of scope | 2 | 2 | yes | done: no effect |
| `PartFEGReleaseTime`: part offset: not built | 2 | 2 | yes | done: adds `round((raw - 64) * 255 / 64)` (`255` at 127) clamped to 0-255 |
| `PartFilterCutoffFrequency`: part cutoff offset: law measured 48-96 | 1 | 3 | yes | done: 16 raw steps a unit under 64, 1024 / 63 over it |
| `Osc1OscillatorLFODelayTime`: oscillator LFO delay: not measured | 1 | 2 | yes | done: the pitch LFO's law |
| `Filter1FilterCutoff`: HPF18 / HPF6: measured at cutoffs 340-960 | 1 | 1 | yes | done: 0-1023 |
| `KeyOnDelayTempoSyncSwitch`: key-on delay: not built | 1 | 1 | yes | done: see `KeyOnDelayTimeLength` |
| `Osc1OscillatorLFOSpeed`: oscillator LFO speed over 320: audio rate, not built | 1 | 1 | yes | done: see `PitchLFOSpeed` |
| `Osc2OscillatorLFOSpeed`: oscillator LFO speed over 320: audio rate, not built | 1 | 1 | yes | done: see `PitchLFOSpeed` |
| `PartFEGDecayTime`: part offset: not built | 1 | 1 | yes | done: adds `round((raw - 64) * 255 / 64)` (`255` at 127) clamped to 0-255 |
| `PartFEGSustainLevel`: part offset: not built | 1 | 1 | yes | done: adds `round((raw - 64) * 511 / 64)` (`511` at 127) clamped to 0-511 |

## 4. Port to Rust

Status: done after 0.16.1. The plugin id, the parameter ids, the state (`oscairn-va-state 5`, `oscairn-va-contexts/5`, and a
state 4) and the raw patch format (`core/params.inc`) are the C++ version's. Its tests run against the Rust plugin (`va_tests`,
through the binary interface only) and the Rust core (`vcore_tests`); its renders of every saved state are stored and compared
(`crates/va-clap/tests/plugin.rs`); the cost gate compares with a baseline ([cost.md](cost.md)).

## 5. Shared building blocks

The engine's parts are to become a library other analog-style engines are built from: oscillators,
filters, envelopes, LFOs, the controller matrix, and the aging and drift behavior. An engine is then a wiring of
those blocks plus its parameter laws, compiled together, so the audio loop makes no choice at run time. A variant
that shares this engine's wiring and parameters and differs only in its laws and shapes is a model stored in the
sound; a different wiring is a separate plugin on the same library. The library is a build-time dependency at a
pinned version: the shipped plugin stays self-contained. Its plan lives here until it has a repository of its own.
Until then, new work keeps those parts separable. The law set's schema and how a model is
structured in code are in [models.md](models.md).

## 6. Next

This engine's package is fifteenth of seventeen in the cross-engine order (495 stock Performances touched). It comes
late only because those Performances also need other packages; 811 of 814 stock parts are best effort today. In build
order:

1. Controller box destinations not built (474 Performances).
2. Amplitude level velocity sensitivity (202).
3. Filter saturator drive between the measured values (188).
4. Key controller sets (164 for set 1).
5. Resonance at high cutoffs (162).
