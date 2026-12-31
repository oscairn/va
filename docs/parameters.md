# CLAP parameters

Every CLAP parameter of every plugin in this repository (one plugin, `org.oscairn.va`), one row each:
id, name, patch-text key, range, default, stepped or not, unit or value labels, module, whether a model
sets the default, and what it does. The table is checked against the code's parameter list (`PARAMS`,
`crates/va-clap/src/params.rs`) by `crates/va-clap/tests/docs.rs`: the ids, names, patch-text keys,
minimums, maximums, defaults, stepped flags and modules must match, or the test fails. The "Unit /
value labels" column of a destination that has a raw patch parameter must name it, "Model default"
must say No, and "What it does" must be a whole sentence (ending in a full stop, brackets and code
spans closed); the rest of those two columns is free text and is not checked.

A parameter's id is its index in `PARAMS` and never moves: host automation and saved states point at
it. New parameters go at the end.

## How the host sees a parameter

- Every parameter is automatable (`CLAP_PARAM_IS_AUTOMATABLE`). A stepped parameter also carries
  `CLAP_PARAM_IS_STEPPED` and takes whole numbers (`params_info`, `crates/va-clap/src/ffi.rs`).
- A parameter with a `dest` also carries `CLAP_PARAM_IS_MODULATABLE` (ids 14-37, 40-43,
  45-66, 68-78, 90-109, 126): a `CLAP_EVENT_PARAM_MOD` adds raw steps to the destination together with its boxes.
- The CLAP `module` string of every parameter is empty (`params_info` leaves it zeroed). The grouping a
  user sees comes from the `oscairn.ui` hints (`ui_hint`), not from the parameter list.
- A value event is clamped to the range and rounded for a stepped parameter (`sound::clamp`); a value
  outside the range cannot reach the engine. `params_to_text` shows the oscillator waves (Saw, Saw 2, Square, Triangle, Sine), the switches (Off, On),
  Mono/Poly, the Output Bus (Main, Bus 1 to 8) and the Model (Oscairn, plus each loaded model's name) by name, any other stepped or destination parameter as
  an integer and the others with three decimals; `params_from_text` reads a name (any case), a model id, or a decimal.
- The shell's values (ids 0-13), the raw patch and the Output Bus are saved (`oscairn-va-state 5`,
  `oscairn-va-contexts/5`), then the Model's stable id string as one more token only when it is not Oscairn (a state with no token is Oscairn, as
  every state saved before models: the same bytes as before; legacy `yamaha-an-x` / `1` states still load, and an unknown or missing model id falls back to Oscairn); ids 38-39, the motion lanes 86-89 and the envelope followers 110-125 are performance controllers and are not saved. A state 4 (no
  Output Bus) still loads, on Main; older formats are not read (`STATE_4`, `crates/va-clap/src/shell.rs`).

## The table

"Model default" says whether a model sets the parameter's default. No model does: the engine is the
reference's model with its laws compiled in, and every default is the `def` of its `PARAMS`
entry (`crates/va-clap/src/params.rs`), which `Sound::default` copies into every value it holds (`crates/va-clap/src/sound.rs`). The knobs'
`512/1023` is the reference's default knob value, a constant in the code (`KNOB`), not a
model. See [models.md](models.md).

| id | name | patch-text key | min | max | default | stepped | unit / value labels | module | model default | what it does |
|---|---|---|---|---|---|---|---|---|---|---|
| 0 | Level | `level` | 0 | 1 | 1 | no | linear gain, 1 = the patch's own level | none | No | The sound's output level (`set_gain`, `crates/va-core/src/engine.rs`); 0 is silent. |
| 1 | Pan | `pan` | -1 | 1 | 0 | no | -1 left, 1 right | none | No | The sound's output pan (`set_gain`, `crates/va-core/src/engine.rs`). |
| 2 | Polyphony Limit | `polyphony` | 1 | 64 | 64 | yes | engine voices, 1 to 64 | none | No | The most engine voices the sound keeps; a unison note counts as its 2 or 4 voices (`soft_limit`, `crates/va-clap/src/audio.rs`). |
| 3 | Knob 1 | `knob1` | 0 | 1 | 512/1023 | no | 0..1, the raw knob value / 1023 | none | No | The part's knob 1 as a controller box source (`set_knob`); a sound starts at its patch's own knob value. |
| 4 | Knob 2 | `knob2` | 0 | 1 | 512/1023 | no | 0..1, the raw knob value / 1023 | none | No | The part's knob 2 as a controller box source (`set_knob`). |
| 5 | Knob 3 | `knob3` | 0 | 1 | 512/1023 | no | 0..1, the raw knob value / 1023 | none | No | The part's knob 3 as a controller box source (`set_knob`). |
| 6 | Knob 4 | `knob4` | 0 | 1 | 512/1023 | no | 0..1, the raw knob value / 1023 | none | No | The part's knob 4 as a controller box source (`set_knob`). |
| 7 | Knob 5 | `knob5` | 0 | 1 | 512/1023 | no | 0..1, the raw knob value / 1023 | none | No | The part's knob 5 as a controller box source (`set_knob`). |
| 8 | Knob 6 | `knob6` | 0 | 1 | 512/1023 | no | 0..1, the raw knob value / 1023 | none | No | The part's knob 6 as a controller box source (`set_knob`). |
| 9 | Knob 7 | `knob7` | 0 | 1 | 512/1023 | no | 0..1, the raw knob value / 1023 | none | No | The part's knob 7 as a controller box source (`set_knob`). |
| 10 | Knob 8 | `knob8` | 0 | 1 | 512/1023 | no | 0..1, the raw knob value / 1023 | none | No | The part's knob 8 as a controller box source (`set_knob`). |
| 11 | Ribbon | `ribbon` | 0 | 1 | 0 | no | 0..1, as a 7-bit controller (0..127) | none | No | The ribbon as controller box source 6 (`set_panel`, `crates/va-core/src/engine.rs`). |
| 12 | Switch 1 | `switch1` | 0 | 1 | 0 | yes | 0 off, 1 on | none | No | Switch 1 as controller box source 16 (`set_panel`). |
| 13 | Switch 2 | `switch2` | 0 | 1 | 0 | yes | 0 off, 1 on | none | No | Switch 2 as controller box source 17 (`set_panel`). |
| 14 | Osc 1 Pitch LFO Depth | none | 0 | 494 | 247 | no | raw steps of `Osc1OscillatorPitchLFODepth` | none | No | Controller box destination: oscillator 1's pitch LFO depth (`set_destination`; a modulation adds raw steps, `modulate_destination`). |
| 15 | Osc 2 Pitch LFO Depth | none | 0 | 494 | 247 | no | raw steps of `Osc2OscillatorPitchLFODepth` | none | No | Controller box destination: oscillator 2's pitch LFO depth. |
| 16 | Osc 1 Level | none | 0 | 511 | 511 | no | raw steps of `Osc1OscillatorOutLevel` | none | No | Controller box destination: oscillator 1's out level (an oscillator at level 0 in the patch stays off). |
| 17 | Osc 2 Level | none | 0 | 511 | 0 | no | raw steps of `Osc2OscillatorOutLevel` | none | No | Controller box destination: oscillator 2's out level (the raw parameter's own default is 511, this parameter's is 0). |
| 18 | Cutoff | none | 0 | 1023 | 1023 | no | raw steps of `Filter1FilterCutoff` | none | No | Controller box destination: filter 1's cutoff (the part's cutoff offset is added, as to the patch's value). |
| 19 | Filter EG Depth | none | 64 | 448 | 256 | no | raw steps of `Filter1FilterCutoffEGDepth` | none | No | Controller box destination: filter 1's envelope depth. |
| 20 | Resonance | none | 0 | 255 | 0 | no | raw steps of `Filter1FilterResonance` | none | No | Controller box destination: filter 1's resonance. |
| 21 | Filter EG Attack | none | 0 | 255 | 0 | no | raw steps of `FilterCutoffEGAttackTime` | none | No | Controller box destination: the filter envelope's attack time. |
| 22 | Filter EG Decay | none | 0 | 255 | 160 | no | raw steps of `FilterCutoffEGDecayTime` | none | No | Controller box destination: the filter envelope's decay time. |
| 23 | Filter EG Release | none | 0 | 255 | 160 | no | raw steps of `FilterCutoffEGReleaseTime` | none | No | Controller box destination: the filter envelope's release time. |
| 24 | Amp EG Attack | none | 0 | 255 | 0 | no | raw steps of `AmplitudeEGAttackTime` | none | No | Controller box destination: the amplitude envelope's attack time. |
| 25 | Amp EG Decay | none | 0 | 255 | 115 | no | raw steps of `AmplitudeEGDecayTime` | none | No | Controller box destination: the amplitude envelope's decay time. |
| 26 | Amp EG Release | none | 0 | 255 | 160 | no | raw steps of `AmplitudeEGReleaseTime` | none | No | Controller box destination: the amplitude envelope's release time. |
| 27 | Osc 3 Pitch LFO Depth | none | 0 | 494 | 247 | no | raw steps of `Osc3OscillatorPitchLFODepth` | none | No | Controller box destination: oscillator 3's pitch LFO depth. |
| 28 | Filter 2 Cutoff | none | 0 | 1023 | 0 | no | raw steps of `Filter2FilterCutoff` | none | No | Controller box destination: filter 2's cutoff (the part's cutoff offset is not added: on filter 2 it is not measured). |
| 29 | Filter 2 EG Depth | none | 64 | 448 | 256 | no | raw steps of `Filter2FilterCutoffEGDepth` | none | No | Controller box destination: filter 2's envelope depth. |
| 30 | Filter 2 Resonance | none | 0 | 255 | 0 | no | raw steps of `Filter2FilterResonance` | none | No | Controller box destination: filter 2's resonance. |
| 31 | Osc 1 Pulse Width | none | 0 | 255 | 128 | no | raw steps of `Osc1OscillatorPulseWidth` | none | No | Controller box destination: oscillator 1's pulse width (a moved width plays the pulse as two table reads). |
| 32 | Osc 2 Pulse Width | none | 0 | 255 | 128 | no | raw steps of `Osc2OscillatorPulseWidth` | none | No | Controller box destination: oscillator 2's pulse width. |
| 33 | Filter LFO Depth | none | 64 | 448 | 256 | no | raw steps of `Filter1FilterCutoffLFODepth` | none | No | Controller box destination: filter 1's cutoff LFO depth. |
| 34 | Pitch LFO Speed | none | 0 | 415 | 208 | no | raw steps of `PitchLFOSpeed` | none | No | Controller box destination: the pitch LFO's speed. |
| 35 | Osc 1 Frequency (cents) | none | -3600 | 3600 | 0 | no | cents, an offset from 0 | none | No | Controller box destination: oscillator 1's frequency offset (no raw patch parameter; not saved with the patch). |
| 36 | Osc 2 Frequency (cents) | none | -3600 | 3600 | 0 | no | cents, an offset from 0 | none | No | Controller box destination: oscillator 2's frequency offset. |
| 37 | Osc 3 Frequency (cents) | none | -3600 | 3600 | 0 | no | cents, an offset from 0 | none | No | Controller box destination: oscillator 3's frequency offset. |
| 38 | Foot Controller 2 | none | 0 | 1 | 1 | no | 0..1, as a 7-bit controller (0..127) | none | No | Foot controller 2 as controller box source 4 (`set_panel`); not saved (a performance controller, as the MIDI ones). |
| 39 | Foot Switch | none | 0 | 1 | 0 | yes | 0 off, 1 on | none | No | The foot switch as controller box source 5 (`set_panel`); not saved. |
| 40 | Osc 1 Wave | none | 0 | 4 | 0 | yes | `Osc1OscillatorWave`: 0 saw, 1 saw 2, 2 square or pulse, 3 triangle, 4 sine (`wave_table`, `crates/va-core/src/tables.rs`) | none | No | Controller box destination: oscillator 1's wave (`Osc1OscillatorWave`; the box sum's steps rounded half away from zero; the table changes at the next control step). |
| 41 | Osc 2 Wave | none | 0 | 4 | 0 | yes | `Osc2OscillatorWave`: 0 saw, 1 saw 2, 2 square or pulse, 3 triangle, 4 sine (`wave_table`, `crates/va-core/src/tables.rs`) | none | No | Controller box destination: oscillator 2's wave. |
| 42 | Osc 3 Wave | none | 0 | 4 | 0 | yes | `Osc3OscillatorWave`: 0 saw, 1 saw 2, 2 square or pulse, 3 triangle, 4 sine (`wave_table`, `crates/va-core/src/tables.rs`) | none | No | Controller box destination: oscillator 3's wave. |
| 43 | Portamento Time | none | 0 | 127 | 64 | no | raw steps of `PartPortamentoTime` | none | No | Controller box destination: the portamento time (a glide under way follows it; in time modes 1 and 3 a box on it is reported). |
| 44 | Output Bus | `bus` | 0 | 8 | 0 | yes | 0 main, n sound bus n | none | No | The output bus the sound plays on (see [Output ports](#output-ports)); the output bus role. |
| 45 | Pitch (cents) | none | -8192 | 8192 | 0 | no | cents, an offset from 0 | none | No | Controller box destination: the part's pitch, an offset from 0 in cents on every oscillator (no raw patch parameter; not saved with the patch). |
| 46 | LFO Speed (all) | none | -415 | 415 | 0 | no | raw speed steps, an offset from 0 | none | No | Controller box destination: raw speed steps added to every LFO's speed, the pitch LFO's after its own destination (id 34), each within 0-415 (not saved with the patch). |
| 47 | Amp LFO Depth | none | 1 | 255 | 128 | no | raw steps of `AmplitudeLevelLFODepth` | none | No | Controller box destination: the amplitude LFO's depth. |
| 48 | Unison Detune | none | 0 | 15 | 0 | yes | raw steps of `UnisonDetune` | none | No | Controller box destination: the unison detune (sounding notes follow; with unison off nothing moves). |
| 49 | Unison Spread | none | 0 | 15 | 0 | yes | raw steps of `UnisonSpread` | none | No | Controller box destination: the unison spread. |
| 50 | Mono/Poly | none | 0 | 1 | 1 | yes | 0 mono, 1 poly (`PartMonoPolyMode`) | none | No | Controller box destination: mono/poly (a box sum past half a full box either way switches it, not exactly half; read at each note-on). |
| 51 | Balance | none | -64 | 64 | 0 | no | the pan box's steps, -64 to 64 | none | No | Controller box destination: the pan box's steps, a balance (the near side at its level, the far side down by a measured table, silent from 63; with the sound's own pan; not saved with the patch). |
| 52 | Osc 1 Sync Pitch | none | 0 | 192 | 0 | no | raw steps of `Osc1OscillatorSelfSyncPitch` | none | No | Controller box destination: oscillator 1's sync pitch (0 no sync; the slave at 2^(raw / 48) times the oscillator's frequency). |
| 53 | Osc 2 Sync Pitch | none | 0 | 192 | 0 | no | raw steps of `Osc2OscillatorSelfSyncPitch` | none | No | Controller box destination: oscillator 2's sync pitch. |
| 54 | Osc 3 Sync Pitch | none | 0 | 192 | 0 | no | raw steps of `Osc3OscillatorSelfSyncPitch` | none | No | Controller box destination: oscillator 3's sync pitch. |
| 55 | Osc 1 Sync EG Depth | none | 64 | 448 | 256 | no | raw steps of `Osc1OscillatorSelfSyncEGDepth` | none | No | Controller box destination: oscillator 1's sync EG depth (depth - 256 steps of the sync pitch at the oscillator EG's top). |
| 56 | Osc 2 Sync EG Depth | none | 64 | 448 | 256 | no | raw steps of `Osc2OscillatorSelfSyncEGDepth` | none | No | Controller box destination: oscillator 2's sync EG depth. |
| 57 | Osc 3 Sync EG Depth | none | 64 | 448 | 256 | no | raw steps of `Osc3OscillatorSelfSyncEGDepth` | none | No | Controller box destination: oscillator 3's sync EG depth. |
| 58 | Osc 1 Sync LFO Depth | none | 64 | 448 | 256 | no | raw steps of `Osc1OscillatorSelfSyncLFODepth` | none | No | Controller box destination: oscillator 1's sync LFO depth ((depth - 256) / 2 steps of the sync pitch at the LFO's peak). |
| 59 | Osc 2 Sync LFO Depth | none | 64 | 448 | 256 | no | raw steps of `Osc2OscillatorSelfSyncLFODepth` | none | No | Controller box destination: oscillator 2's sync LFO depth. |
| 60 | Osc 3 Sync LFO Depth | none | 64 | 448 | 256 | no | raw steps of `Osc3OscillatorSelfSyncLFODepth` | none | No | Controller box destination: oscillator 3's sync LFO depth. |
| 61 | Osc 1 FM Level | none | 0 | 255 | 0 | no | raw steps of `Osc1OscillatorFMLevel` | none | No | Controller box destination: oscillator 1's FM level (oscillator 3's waveform modulates its phase, an index by the measured table). |
| 62 | Osc 2 FM Level | none | 0 | 255 | 0 | no | raw steps of `Osc2OscillatorFMLevel` | none | No | Controller box destination: oscillator 2's FM level. |
| 63 | Noise Level | none | 0 | 511 | 0 | no | raw steps of `NoiseGeneratorOutLevel` | none | No | Controller box destination: the noise generator's out level (a sound whose patch has no noise and no box on it plays without it). |
| 64 | Noise Tone | none | 0 | 127 | 64 | no | raw steps of `NoiseGeneratorTone` | none | No | Controller box destination: the noise generator's tone (a first-order shelf, darker under 64, brighter over it). |
| 65 | Osc 1 Ring Level | none | 0 | 255 | 0 | no | raw steps of `Osc1OscillatorRingLevel` | none | No | Controller box destination: oscillator 1's ring level (its output crossfaded with its product with oscillator 3's waveform). |
| 66 | Osc 2 Ring Level | none | 0 | 255 | 0 | no | raw steps of `Osc2OscillatorRingLevel` | none | No | Controller box destination: oscillator 2's ring level. |
| 67 | Model | `model` | 0 | 63 | 0 | yes | 0 Oscairn, 1..N-1 loaded model items (hidden, read-only legacy parameter; host selection uses `oscairn.item-choice/draft-1`) | none | No | Legacy read-only mirror of the sound's model (docs/models.md): index 0 is built-in Oscairn, followed by loaded `org.oscairn.va.model` items; live selection uses `oscairn.item-choice/draft-1` through the `model` item-picker in `Layouts/va.json`. |
| 68 | Osc 1 Wave Shaper | none | 0 | 255 | 0 | no | raw steps of `Osc1OscillatorWaveShaper` | none | No | Controller box destination: oscillator 1's wave shaper (measured on sine and square; acts before the out level). |
| 69 | Osc 2 Wave Shaper | none | 0 | 255 | 0 | no | raw steps of `Osc2OscillatorWaveShaper` | none | No | Controller box destination: oscillator 2's wave shaper. |
| 70 | Osc 3 Wave Shaper | none | 0 | 255 | 0 | no | raw steps of `Osc3OscillatorWaveShaper` | none | No | Controller box destination: oscillator 3's wave shaper. |
| 71 | Filter 1 Saturator Drive | none | 0 | 80 | 0 | no | raw steps of `Filter1FilterSaturatorDrive` | none | No | Controller box destination: filter 1's saturator drive (modeled 0-80; acts where filter 1 is not thru). |
| 72 | Filter 2 Saturator Drive | none | 0 | 80 | 0 | no | raw steps of `Filter2FilterSaturatorDrive` | none | No | Controller box destination: filter 2's saturator drive (modeled 0-80; acts where filter 2 is not thru). |
| 73 | Osc 1 Pulse Width LFO Depth | none | 1 | 255 | 128 | no | raw steps of `Osc1OscillatorPulseWidthLFODepth` | none | No | Controller box destination: oscillator 1's pulse width LFO depth (depth - 128 raw width steps at the oscillator LFO's peak). |
| 74 | Osc 2 Pulse Width LFO Depth | none | 1 | 255 | 128 | no | raw steps of `Osc2OscillatorPulseWidthLFODepth` | none | No | Controller box destination: oscillator 2's pulse width LFO depth. |
| 75 | Osc 3 Level | none | 0 | 511 | 511 | no | raw steps of `Osc3OscillatorOutLevel` | none | No | Controller box destination: oscillator 3's out level (matches the raw parameter's default of 511 so saved states from before 0.15.0 open with the new parameter at its default; an oscillator at level 0 with a box on its level enters the plan). |
| 76 | Osc 3 Pulse Width | none | 0 | 255 | 128 | no | raw steps of `Osc3OscillatorPulseWidth` | none | No | Controller box destination: oscillator 3's pulse width (a moved width plays the pulse as two table reads). |
| 77 | Filter 2 LFO Depth | none | 64 | 448 | 256 | no | raw steps of `Filter2FilterCutoffLFODepth` | none | No | Controller box destination: filter 2's cutoff LFO depth. |
| 78 | Osc 3 Pulse Width LFO Depth | none | 1 | 255 | 128 | no | raw steps of `Osc3OscillatorPulseWidthLFODepth` | none | No | Controller box destination: oscillator 3's pulse width LFO depth. |
| 79 | Part Cutoff | none | -64 | 63 | 0 | yes | `PartFilterCutoffFrequency` - 64 | none | No | The part's offset of filter 1's cutoff, 16 raw steps a unit down and 1024 / 63 up; filter 2 stays (`set_part_offset`, `crates/va-core/src/engine.rs`). |
| 80 | Part Resonance | none | -64 | 63 | 0 | yes | `PartFilterResonanceWidth` - 64 | none | No | The part's offset of filter 1's resonance, 4 raw steps a unit. |
| 81 | Part Filter EG Depth | none | -64 | 63 | 0 | yes | `PartFEGDepth` - 64 | none | No | The part's offset of filter 1's envelope depth, 3 raw steps a unit. |
| 82 | Part Amp EG Attack | none | -64 | 63 | 0 | yes | `PartAEGAttackTime` - 64 | none | No | The part's offset of the amplitude envelope's attack time, 255 / 64 raw steps a unit (rounded; the top is the whole range). |
| 83 | Part Amp EG Decay | none | -64 | 63 | 0 | yes | `PartAEGDecayTime` - 64 | none | No | The part's offset of the amplitude envelope's decay time, as the attack's. |
| 84 | Part Amp EG Sustain | none | -64 | 63 | 0 | yes | `PartAEGSustainLevel` - 64 | none | No | The part's offset of the amplitude envelope's sustain level, 511 / 64 raw steps a unit (rounded; the top is the whole range). |
| 85 | Part Amp EG Release | none | -64 | 63 | 0 | yes | `PartAEGReleaseTime` - 64 | none | No | The part's offset of the amplitude envelope's release time, as the attack's. |
| 86 | Motion Lane 1 | none | 0 | 1 | 0 | no | 0..1, the lane's value / 1023 | none | No | The part's motion sequence lane 1 as controller box source 18, as the host computes it (`set_panel`); 0 is a lane that is off, and it is not saved. |
| 87 | Motion Lane 2 | none | 0 | 1 | 0 | no | 0..1, the lane's value / 1023 | none | No | The part's motion sequence lane 2 as controller box source 19, as the host computes it (`set_panel`); 0 is a lane that is off, and it is not saved. |
| 88 | Motion Lane 3 | none | 0 | 1 | 0 | no | 0..1, the lane's value / 1023 | none | No | The part's motion sequence lane 3 as controller box source 20, as the host computes it (`set_panel`); 0 is a lane that is off, and it is not saved. |
| 89 | Motion Lane 4 | none | 0 | 1 | 0 | no | 0..1, the lane's value / 1023 | none | No | The part's motion sequence lane 4 as controller box source 21, as the host computes it (`set_panel`); 0 is a lane that is off, and it is not saved. |
| 90 | Pitch EG Attack | none | 0 | 255 | 0 | no | raw steps of `PitchEGAttackTime` | none | No | Controller box destination: the pitch EG's attack time. |
| 91 | Pitch EG Release | none | 0 | 255 | 115 | no | raw steps of `PitchEGReleaseTime` | none | No | Controller box destination: the pitch EG's release time. |
| 92 | Osc 1 Pulse Width EG Depth | none | 1 | 255 | 128 | no | raw steps of `Osc1OscillatorPulseWidthEGDepth` | none | No | Controller box destination: oscillator 1's pulse width EG depth (2 (depth - 128) raw width steps at the oscillator EG's top). |
| 93 | Osc 2 Pulse Width EG Depth | none | 1 | 255 | 128 | no | raw steps of `Osc2OscillatorPulseWidthEGDepth` | none | No | Controller box destination: oscillator 2's pulse width EG depth (2 (depth - 128) raw width steps at the oscillator EG's top). |
| 94 | Osc 3 Pulse Width EG Depth | none | 1 | 255 | 128 | no | raw steps of `Osc3OscillatorPulseWidthEGDepth` | none | No | Controller box destination: oscillator 3's pulse width EG depth (2 (depth - 128) raw width steps at the oscillator EG's top). |
| 95 | Osc 1 Wave Shaper EG Depth | none | 1 | 255 | 128 | no | raw steps of `Osc1OscillatorWaveShaperEGDepth` | none | No | Controller box destination: oscillator 1's wave shaper EG depth (2 (depth - 128) shaper steps at the oscillator EG's top). |
| 96 | Osc 2 Wave Shaper EG Depth | none | 1 | 255 | 128 | no | raw steps of `Osc2OscillatorWaveShaperEGDepth` | none | No | Controller box destination: oscillator 2's wave shaper EG depth (2 (depth - 128) shaper steps at the oscillator EG's top). |
| 97 | Osc 3 Wave Shaper EG Depth | none | 1 | 255 | 128 | no | raw steps of `Osc3OscillatorWaveShaperEGDepth` | none | No | Controller box destination: oscillator 3's wave shaper EG depth (2 (depth - 128) shaper steps at the oscillator EG's top). |
| 98 | Osc 1 Wave Shaper LFO Depth | none | 1 | 255 | 128 | no | raw steps of `Osc1OscillatorWaveShaperLFODepth` | none | No | Controller box destination: oscillator 1's wave shaper LFO depth (depth - 128 shaper steps at the oscillator LFO's peak). |
| 99 | Osc 2 Wave Shaper LFO Depth | none | 1 | 255 | 128 | no | raw steps of `Osc2OscillatorWaveShaperLFODepth` | none | No | Controller box destination: oscillator 2's wave shaper LFO depth (depth - 128 shaper steps at the oscillator LFO's peak). |
| 100 | Osc 3 Wave Shaper LFO Depth | none | 1 | 255 | 128 | no | raw steps of `Osc3OscillatorWaveShaperLFODepth` | none | No | Controller box destination: oscillator 3's wave shaper LFO depth (depth - 128 shaper steps at the oscillator LFO's peak). |
| 101 | Wave Folder | none | 0 | 255 | 0 | no | raw steps of `ModifierWaveFolder` | none | No | Controller box destination: the modifier's wave folder depth (a sound whose patch has no folder and no box on it plays without it: the plan is chosen at load). |
| 102 | Wave Folder EG Depth | none | 1 | 255 | 128 | no | raw steps of `ModifierWaveFolderEGDepth` | none | No | Controller box destination: the wave folder's EG depth. |
| 103 | Wave Folder LFO Depth | none | 1 | 255 | 128 | no | raw steps of `ModifierWaveFolderLFODepth` | none | No | Controller box destination: the wave folder's LFO depth. |
| 104 | Wave Folder Texture | none | 0 | 255 | 128 | no | raw steps of `ModifierWaveFolderTexture` | none | No | Controller box destination: the wave folder's texture. |
| 105 | Modifier LFO Speed | none | 0 | 415 | 208 | no | raw steps of `ModifierLFOSpeed` | none | No | Controller box destination: the modifier LFO's speed. |
| 106 | Part LFO Speed | none | 0 | 63 | 32 | no | raw steps of `PartLfoLFOSpeed` | none | No | Controller box destination: the part LFO's speed. |
| 107 | Part LFO Depth 1 | none | 0 | 127 | 0 | no | raw steps of `PartLfoLFODepth1` | none | No | Controller box destination: the part LFO's depth on its destination 1 (a slot whose depth is 0 in the patch, with no box on it, stays off). |
| 108 | Part LFO Depth 2 | none | 0 | 127 | 0 | no | raw steps of `PartLfoLFODepth2` | none | No | Controller box destination: the part LFO's depth on its destination 2 (a slot whose depth is 0 in the patch, with no box on it, stays off). |
| 109 | Part LFO Depth 3 | none | 0 | 127 | 0 | no | raw steps of `PartLfoLFODepth3` | none | No | Controller box destination: the part LFO's depth on its destination 3 (a slot whose depth is 0 in the patch, with no box on it, stays off). |
| 110 | Envelope Follower 1 | none | 0 | 1 | 0 | no | 0..1, the follower's value | none | No | Part 1's envelope follower as controller box source 22, as the host computes it (`set_panel`); 0 is silence, and it is not saved. |
| 111 | Envelope Follower 2 | none | 0 | 1 | 0 | no | 0..1, the follower's value | none | No | Part 2's envelope follower as controller box source 23, as the host computes it (`set_panel`); 0 is silence, and it is not saved. |
| 112 | Envelope Follower 3 | none | 0 | 1 | 0 | no | 0..1, the follower's value | none | No | Part 3's envelope follower as controller box source 24, as the host computes it (`set_panel`); 0 is silence, and it is not saved. |
| 113 | Envelope Follower 4 | none | 0 | 1 | 0 | no | 0..1, the follower's value | none | No | Part 4's envelope follower as controller box source 25, as the host computes it (`set_panel`); 0 is silence, and it is not saved. |
| 114 | Envelope Follower 5 | none | 0 | 1 | 0 | no | 0..1, the follower's value | none | No | Part 5's envelope follower as controller box source 26, as the host computes it (`set_panel`); 0 is silence, and it is not saved. |
| 115 | Envelope Follower 6 | none | 0 | 1 | 0 | no | 0..1, the follower's value | none | No | Part 6's envelope follower as controller box source 27, as the host computes it (`set_panel`); 0 is silence, and it is not saved. |
| 116 | Envelope Follower 7 | none | 0 | 1 | 0 | no | 0..1, the follower's value | none | No | Part 7's envelope follower as controller box source 28, as the host computes it (`set_panel`); 0 is silence, and it is not saved. |
| 117 | Envelope Follower 8 | none | 0 | 1 | 0 | no | 0..1, the follower's value | none | No | Part 8's envelope follower as controller box source 29, as the host computes it (`set_panel`); 0 is silence, and it is not saved. |
| 118 | Envelope Follower 9 | none | 0 | 1 | 0 | no | 0..1, the follower's value | none | No | Part 9's envelope follower as controller box source 30, as the host computes it (`set_panel`); 0 is silence, and it is not saved. |
| 119 | Envelope Follower 10 | none | 0 | 1 | 0 | no | 0..1, the follower's value | none | No | Part 10's envelope follower as controller box source 31, as the host computes it (`set_panel`); 0 is silence, and it is not saved. |
| 120 | Envelope Follower 11 | none | 0 | 1 | 0 | no | 0..1, the follower's value | none | No | Part 11's envelope follower as controller box source 32, as the host computes it (`set_panel`); 0 is silence, and it is not saved. |
| 121 | Envelope Follower 12 | none | 0 | 1 | 0 | no | 0..1, the follower's value | none | No | Part 12's envelope follower as controller box source 33, as the host computes it (`set_panel`); 0 is silence, and it is not saved. |
| 122 | Envelope Follower 13 | none | 0 | 1 | 0 | no | 0..1, the follower's value | none | No | Part 13's envelope follower as controller box source 34, as the host computes it (`set_panel`); 0 is silence, and it is not saved. |
| 123 | Envelope Follower 14 | none | 0 | 1 | 0 | no | 0..1, the follower's value | none | No | Part 14's envelope follower as controller box source 35, as the host computes it (`set_panel`); 0 is silence, and it is not saved. |
| 124 | Envelope Follower 15 | none | 0 | 1 | 0 | no | 0..1, the follower's value | none | No | Part 15's envelope follower as controller box source 36, as the host computes it (`set_panel`); 0 is silence, and it is not saved. |
| 125 | Envelope Follower 16 | none | 0 | 1 | 0 | no | 0..1, the follower's value | none | No | Part 16's envelope follower as controller box source 37, as the host computes it (`set_panel`); 0 is silence, and it is not saved. |
| 126 | Modifier EG Release | none | 0 | 255 | 160 | no | raw steps of `ModifierEGReleaseTime` | none | No | Controller box destination: the modifier EG's release time. |

The knobs, the ribbon and the switches are what the reference's controller boxes read (box sources 8-15 = knobs 1-8). A change takes
effect at the next control step of the core (at most 16 frames). Whatever the boxes add, the cutoff stops at the
filter's top (22.05 kHz) and the filter EG's depth at its range (raw 64-448: a box driving it past 448 sounds as the static
448 in the reference). Nothing is recompiled and nothing is allocated on the audio thread: the boxes are compiled
with the sound, the knob value is applied in the control step. A sound starts at its patch's own knob
values (`prepare` text or the raw patch); the CLAP state and the sound-contexts snapshot save the knob
parameters, the ribbon and the switches with the other values (`oscairn-va-state 5`, `oscairn-va-contexts/5`: the shell's
values are ids 0-13, then the raw patch, then the Output Bus; a state 4 still loads, on Main; the formats before them are
not read). A host never passes the ribbon's or the switches' MIDI controllers
(CC 16, 86, 87) to a plugin, so they are parameters, as the knobs.

## The part's offsets (ids 79-85)

What a scene stores of a part besides its mix: each adds to the patch's own value, before the boxes, and stops with it at the
parameter's range. They stand for the raw `Part...` parameters named in the table (raw = value + 64) and are saved in them, so a
patch text or a state saved before they were parameters shows them as they are. A value event moves sounding voices at the next
control step, as the reference's scene recall does; nothing is recompiled. They are not box destinations and take no modulation.

## Controller box destinations (ids 14-37, 40-43, 45-66, 68-78, 90-109, 126)

Every destination the core's boxes move is also a parameter, flagged `CLAP_PARAM_IS_MODULATABLE`, so that a converter can map a
plain source-to-destination box onto the host's control tree with a host-side curve instead of an in-engine box. Its value is
the raw patch parameter itself (saved with the patch, as the patch text holds it; a value event sets it live, nothing is
recompiled). A modulation (`CLAP_EVENT_PARAM_MOD`, the amount in the parameter's own unit: raw steps) adds to the destination
together with its boxes: an amount a is a box sum of a x 8192 / span, added to the boxes' outputs before their +-8192 clamp,
so a modulation of a = m x span (m normalised, 1 a full box) moves the destination by the same raw steps a box output of
m x 8192 would, toward zero, within the destination's range. A modulation is not saved, not shown as the value, and stays with
the sound slot until the host changes it; a modulation for one note (a note id or key) is not applied.

| id | name | raw parameter | range | span (raw steps of a full box) |
|---|---|---|---|---|
| 14, 15 | Osc 1 / Osc 2 Pitch LFO Depth | `Osc1OscillatorPitchLFODepth`, `Osc2...` | 0-494 | 247 |
| 16, 17 | Osc 1 / Osc 2 Level | `Osc1OscillatorOutLevel`, `Osc2...` (an oscillator at level 0 in the patch stays off) | 0-511 | 511 |
| 18 | Cutoff | `Filter1FilterCutoff` (the part's cutoff offset is added, as to the patch's value) | 0-1023 | 1023 |
| 19 | Filter EG Depth | `Filter1FilterCutoffEGDepth` | 64-448 | 192 |
| 20 | Resonance | `Filter1FilterResonance` | 0-255 | 255 |
| 21-23 | Filter EG Attack / Decay / Release | `FilterCutoffEGAttackTime`, `...DecayTime`, `...ReleaseTime` | 0-255 | 255 |
| 24-26 | Amp EG Attack / Decay / Release | `AmplitudeEGAttackTime`, `...DecayTime`, `...ReleaseTime` | 0-255 | 255 |
| 27 | Osc 3 Pitch LFO Depth | `Osc3OscillatorPitchLFODepth` | 0-494 | 247 |
| 28 | Filter 2 Cutoff | `Filter2FilterCutoff` (the part's cutoff offset is not added: on filter 2 it is not measured) | 0-1023 | 1023 |
| 29 | Filter 2 EG Depth | `Filter2FilterCutoffEGDepth` | 64-448 | 192 |
| 30 | Filter 2 Resonance | `Filter2FilterResonance` | 0-255 | 255 |
| 31, 32 | Osc 1 / Osc 2 Pulse Width | `Osc1OscillatorPulseWidth`, `Osc2...` (a moved width plays the pulse as two table reads) | 0-255 | 255 |
| 33 | Filter LFO Depth | `Filter1FilterCutoffLFODepth` | 64-448 | 192 |
| 34 | Pitch LFO Speed | `PitchLFOSpeed` | 0-415 | 415 |
| 35-37 | Osc 1-3 Frequency (cents) | none: an offset from 0 in cents, not saved with the patch (a value event holds until the next sound load) | -3600..3600 | 3600 |
| 40-42 | Osc 1-3 Wave | `Osc1OscillatorWave`, `Osc2...`, `Osc3...` (the box sum's steps rounded half away from zero, not toward it; the table changes at the next control step; a wave moved where a pulse of a width other than 128 is involved is reported) | 0-4 | 4 |
| 43 | Portamento Time | `PartPortamentoTime` (a glide under way follows it; in time modes 1 and 3, where the glide's rate is set by its interval at its start, a box on it is reported) | 0-127 | 128 |
| 45 | Pitch (cents) | none: the part's pitch, an offset from 0 in cents on every oscillator, added to each one's frequency offset; not saved with the patch | -8192..8192 | 8192 |
| 46 | LFO Speed (all) | none: raw speed steps added to every LFO's speed (the pitch, filter and amplitude LFOs and the oscillators' own), the pitch LFO's after its own destination (id 34), each within 0-415; not saved with the patch | -415..415 | 415 |
| 47 | Amp LFO Depth | `AmplitudeLevelLFODepth` | 1-255 | 127 |
| 48, 49 | Unison Detune, Unison Spread | `UnisonDetune`, `UnisonSpread` (sounding notes follow; with unison off nothing moves) | 0-15 | 16 |
| 50 | Mono/Poly | `PartMonoPolyMode` (0 mono, 1 poly; a box sum past half a full box either way switches it, not exactly half; read at each note-on, so sounding notes keep the mode they started in) | 0-1 | 1 |
| 51 | Balance | none: the pan box's steps, a balance: the near side at its level, the far side (left for a positive value) down by a measured table, silent from 63; with the sound's own pan; not saved with the patch | -64..64 | 128 |
| 52-54 | Osc 1-3 Sync Pitch | `Osc1OscillatorSelfSyncPitch`, `Osc2...`, `Osc3...` (0 no sync; a sound whose patch has no sync on that oscillator and no box on its sync pitch plays without it: the plan is chosen at load) | 0-192 | 192 |
| 55-57 | Osc 1-3 Sync EG Depth | `Osc1OscillatorSelfSyncEGDepth`, `Osc2...`, `Osc3...` (depth - 256 steps of the sync pitch at the oscillator EG's top) | 64-448 | 192 |
| 58-60 | Osc 1-3 Sync LFO Depth | `Osc1OscillatorSelfSyncLFODepth`, `Osc2...`, `Osc3...` ((depth - 256) / 2 steps of the sync pitch at the LFO's peak) | 64-448 | 192 |
| 61, 62 | Osc 1 / Osc 2 FM Level | `Osc1OscillatorFMLevel`, `Osc2...` (oscillator 3's waveform modulates the oscillator's phase; a sound with no FM on either oscillator and no box on it plays without it: the plan is chosen at load) | 0-255 | 255 |
| 63 | Noise Level | `NoiseGeneratorOutLevel` (a sound with no noise and no box on its level plays without it: the plan is chosen at load) | 0-511 | 511 |
| 64 | Noise Tone | `NoiseGeneratorTone` | 0-127 | 127 |
| 65, 66 | Osc 1 / Osc 2 Ring Level | `Osc1OscillatorRingLevel`, `Osc2...` (the output crossfaded with its product with oscillator 3's waveform; a sound with no ring and no box on it plays without it) | 0-255 | 255 |
| 68-70 | Osc 1-3 Wave Shaper | `Osc1OscillatorWaveShaper`, `Osc2...`, `Osc3...` | 0-255 | 255 |
| 71, 72 | Filter 1 / Filter 2 Saturator Drive | `Filter1FilterSaturatorDrive`, `Filter2...` | 0-80 | 80 |
| 73, 74 | Osc 1 / Osc 2 Pulse Width LFO Depth | `Osc1OscillatorPulseWidthLFODepth`, `Osc2...` | 1-255 | 127 |
| 75 | Osc 3 Level | `Osc3OscillatorOutLevel` | 0-511 | 511 |
| 76 | Osc 3 Pulse Width | `Osc3OscillatorPulseWidth` | 0-255 | 255 |
| 77 | Filter 2 LFO Depth | `Filter2FilterCutoffLFODepth` | 64-448 | 192 |
| 78 | Osc 3 Pulse Width LFO Depth | `Osc3OscillatorPulseWidthLFODepth` | 1-255 | 127 |
| 90, 91 | Pitch EG Attack / Release | `PitchEGAttackTime`, `PitchEGReleaseTime` | 0-255 | 255 |
| 92-94 | Osc 1-3 Pulse Width EG Depth | `Osc1OscillatorPulseWidthEGDepth`, `Osc2...`, `Osc3...` (moved in half steps) | 1-255 | 127 |
| 95-97 | Osc 1-3 Wave Shaper EG Depth | `Osc1OscillatorWaveShaperEGDepth`, `Osc2...`, `Osc3...` (moved in half steps) | 1-255 | 127 |
| 98-100 | Osc 1-3 Wave Shaper LFO Depth | `Osc1OscillatorWaveShaperLFODepth`, `Osc2...`, `Osc3...` | 1-255 | 127 |
| 101 | Wave Folder | `ModifierWaveFolder` (a sound with no folder and no box on it plays without it: the plan is chosen at load) | 0-255 | 255 |
| 102 | Wave Folder EG Depth | `ModifierWaveFolderEGDepth` (moved in half steps) | 1-255 | 127 |
| 103 | Wave Folder LFO Depth | `ModifierWaveFolderLFODepth` | 1-255 | 127 |
| 104 | Wave Folder Texture | `ModifierWaveFolderTexture` | 0-255 | 255 |
| 105 | Modifier LFO Speed | `ModifierLFOSpeed` | 0-415 | 415 |
| 106 | Part LFO Speed | `PartLfoLFOSpeed` | 0-63 | 64 |
| 107-109 | Part LFO Depth 1-3 | `PartLfoLFODepth1`, `...2`, `...3` (a slot at depth 0 with no box on it stays off: the plan is chosen at load) | 0-127 | 128 |
| 126 | Modifier EG Release | `ModifierEGReleaseTime` | 0-255 | 255 |

For a linear box (curve Standard 5) both paths give the same result: the ABI test plays the mod wheel at 127 through a box of
ratio +8 on the cutoff and a modulation of 127.875 steps, bit for bit the same. In-engine boxes stay for what a host curve does
not express: the reference's curve shapes, several boxes summed and clamped, the bipolar offset. Coverage
(`not_covered`) judges the patch with its boxes; a value or modulation set from outside can take a destination beyond
what was measured, as a knob can.

## Output ports

One stereo CLAP audio output port (`Main`, id 0). Shared context output buses 1-8 are passed outside CLAP audio ports via
`oscairn.sound-snapshots/draft-5` (`context_bus_count` returns 8; `context_outputs` provides up to 8 zeroed stereo buffers
for the immediately following `process()` call). A sound whose Output Bus is `n` (`1..=count`) plays all of its voices into
`context_outputs[n - 1]`, from the next block after a change; when `context_outputs` is not provided (`null`, 0) or
`n > count`, it falls back to `Main`. The extension table is also advertised under `oscairn.sound-snapshots/draft-4` for
backward compatibility.

Parts sharing one instance (`oscairn.sound-snapshots/draft-5`): each part's sound has its own channel and Output Bus, and
each sound renders on its own, split only at the events of its own channel (or of every channel), so another part's
events never move its control steps: it plays sample for sample as it would alone in an instance of its own. `save_sound`
writes one sound alone, as the Default of a whole snapshot, on every channel and on Main (Output Bus 0); `sound_values`
gives ids 0-126 of a sound no channel selects. A loaded state or snapshot selects its sound on every channel (a CLAP state:
from the next block). While a sound retires (no channel selects it) and the host gives a ring-out buffer, what it plays on
Main goes into the buffer's channels 0 and 1, or 2 and 3 once `choke_retiring` fades it out over the choke time; a retiring
sound on another bus stays there. Each sound draws its own random phases and drift, so its notes start the same whatever
plays beside it.

## Editor hints (`oscairn.ui`)

Every parameter has a hint: Level (role level, priority 1), Pan (pan), Cutoff (cutoff, 2), Resonance (resonance, 3), Filter EG
Depth (filter envelope, 4), the filter EG's and the amplitude EG's attack, decay and release (their roles, and an envelope view
each: views 2 and 1, fields attack / decay / release), Osc 1 / 2 Level (levels 1 and 2); the knobs, and the ribbon with the
switches, filter 2's cutoff, EG depth and resonance (ids 28-30), the part's offsets (79-85) and the motion lanes (86-89) are a
group each (the switches as switches); Output Bus
has the output bus role (`OSCAIRN_ROLE_OUTPUT_BUS`).

## MIDI controllers (controller box sources)

The other box sources are the channel's MIDI controllers, at the reference's default numbers (a sound's boxes read the
channel of its latest note; the core keeps them per channel):

| reference source | MIDI | value the box sees (0..1023) |
|---|---|---|
| 0 pitch bend | pitch bend | the 14-bit value / 16 |
| 1 mod wheel | CC 1 | 8 v up to v = 64, then 512 + (v - 64) x 512 / 63 (127: 1024) |
| 2 aftertouch | channel pressure, or the pressure note expression (the channel's latest) | as a CC (va-round7 A3P: channel pressure through a +32 cutoff box sounds as the wheel at 0, 16, 32, 48, 64, 96 and 127 within 0.000 dB on harmonics 1-8, and follows a change within a 50 ms frame) |
| 3 foot controller 1 | CC 11 | as CC 1 |
| 7 breath | CC 2 | as CC 1 |

The ribbon (6) and switches 1-2 (16, 17) are parameters 11-13 (a host does not pass their CCs). CC 4 has no default meaning
in the reference (its foot controllers are CC 11 and, for the second, a control number a host does not pass) and does nothing.

CC 121 (reset all controllers) puts the channel's sources at their rest values: the foot controllers and breath at the
top, the others at 0, the bend centred (the reference's reset; the rest values themselves are taken from its documentation,
not measured). Foot controller 2 and the foot switch are parameters 38 and 39 (a host passes neither's MIDI controller; va-round6 A1: the reference
rests at the top and at 0 for them, as a box on the cutoff showed, and took neither CC 95 / 96 nor CC 88 in that probe; va-round7 A3: no controller number from 2 to 119 moved either through a cutoff box, CC 0, 1, 6, 7,
10, 11, 32, 38, 64-67 and 96-101 left out, and 72-75 not told apart from their own effect on the sound; so their value
map is not measured and a box reading them is reported). The motion sequence lanes 1-4 (sources 18-21) are parameters 86-89 on the knobs' scale: the host computes a running lane, and one it does not send rests at 0, as a lane that is off. The envelope followers 1-16 (sources 22-37) are parameters 110-125 on the same scale: the host follows the parts' outputs, and one it does not send rests at 0, silence, which a bipolar box reads as its lowest output. The followers of the audio input (38) and the master (39) are not built. In the reference CC 11 is also expression (the part's volume); the shell does not
apply expression.

The 7-bit map (va-round5 C1): the mod wheel through a +32 box on the cutoff (LPF12, the section's F read exactly) lands on the
static cutoff this map predicts at 11 values from 16 to 96 within 1e-5 of F, where round(v x 1023 / 127) predicts 1-2 raw steps
more and misses by 0.4-1.9 % (the earlier "within 0.3 cent" check through the pitch LFO's depth could not tell the two apart). The
14-bit bend / 16 is not re-measured.

The box law (va-round3 R1, `docs/coverage.md`): a box's output is (c + o - 1024) x ratio / 8 within +-8192, c its curve at the
source's value, o 1024 unipolar or 512 bipolar, ratio the raw value - 128 (raw 255: +128); a destination's outputs are
summed and the sum clamped to +-8192; the destination's raw value moves by the sum x span / 8192 steps, toward zero, and
stays within its range. The truncation comes once, after the sum (va-round5 C1: three +1 boxes from the wheel at 127 on cutoff 600,
15.98 steps each, sound as the static 647 within 1e-5 of F; truncating each box first would give 645). This differs from what the
sample engine's round measured on the reference's sample-based parts (each box truncated before the sum): on the analog model it is
the sum. A box reaches an oscillator's or filter 1's destination only where that unit's switch for the box
is on (destinations 142, 143 and 145 move filter 1 and filter 2, each where its switch for the box is on; filter 2's are ids
28-30).

Coverage (`not_covered`, `vcbench coverage`) is judged at the patch's own knob values. A knob moved
live can take a box outside what was measured; the other sources (performance controllers) are judged over their whole
range.
