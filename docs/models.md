# Models and hidden settings

A **model** is what makes an engine with this wiring and this parameter list behave like one particular
instrument: how each stored parameter value becomes a physical quantity (its laws, plain data), and how
things act over time (its behavior, code). The parameters are in [parameters.md](parameters.md).

## What exists today

- **Library-item models (RFC 0052)** (`crates/va-clap/src/model.rs`): a model is a managed library item folder
  (`<Name>.ova-model/model.json`) of type and format `org.oscairn.va.model`, version 1 (`docs/model.schema.json`),
  declared by `Types/org.oscairn.va/model.json`. Every omitted model field falls back to the built-in **Oscairn**
  model's value; unknown fields and out-of-range values are strictly refused.
- **Built-in model (index 0)**: **Oscairn** (id `org.oscairn.va.oscairn`, name `Oscairn`; legacy aliases `neutral` and
  `org.oscairn.va.neutral`) is always available with zero files installed. It is the engine as it was before models
  (0.12.1) and the default for a new sound and for every sound saved without a model id.
- **Separate Yamaha model package (`org.oscairn.va.yamaha`)**: `Models-Yamaha/Yamaha AN-X.ova-model/model.json` (id
  `org.oscairn.va.yamaha-an-x`, name `Yamaha AN-X`) sets `osc_highpass_hz: 17` (a first-order high-pass at 17 Hz on the
  oscillators of every sound) and `output_invert: true` (output polarity inverted after the saturators, before
  amplitude). It ships as a separate model package (`tools/release/models/yamaha.conf`, `kind: models`, tag
  `yamaha-v*`), rather than inside `org.oscairn.va`.
- **Separate Roland model package (`org.oscairn.va.roland`)**: `Models-Roland/` ships four data-driven vintage analog
  models (`Roland JUNO-106`, `Roland JUPITER-8`, `Roland JX-8P`, and `Roland SH-101`) expressed purely as numeric JSON
  curves (`tools/release/models/roland.conf`, `kind: models`, tag `roland-v*`).
- **Dynamic discovery & host picker**: at `plugin.init`, the plugin queries the host's `oscairn.assets/draft-5`
  extension (`item_count`/`item_get`) for `org.oscairn.va.model` (max version 1). Under a host without draft 5, it falls
  back to scanning `<Name>.ova-model/model.json` under `Oscairn VA/Items/org.oscairn.va.model`,
  `Items/org.oscairn.va.model`, `Oscairn VA/Models`, and `Models` beside the `.clap` bundle.
  The host selects models through `oscairn.item-choice/draft-1` (`set_item`/`get_item`) for picker `"model"` (declared
  as an `"item-picker"` element in `Layouts/va.json`).
- **Legacy parameter & state**: the CLAP parameter **Model** (id 67, `docs/parameters.md`) is kept as a hidden,
  read-only stepped parameter (`CLAP_PARAM_IS_HIDDEN | CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_READONLY`) for backward
  compatibility with older saved states. Saved states write the stable model **id** (and optional **sha256**) after the
  output bus only when it is not Oscairn (omitted for Oscairn, preserving 0.12.1 bytes); legacy `yamaha-an-x` and `1`
  tokens still load as `org.oscairn.va.yamaha-an-x`, and an unknown or missing model id falls back safely to Oscairn.
- **Per-note latching**: a note latches its model's oscillator high-pass coefficient and output polarity when it starts
  (`MHPK` and `MINV` in `crates/va-core/src/kernel.rs`): a sounding note keeps its own (no click on model switch), and the next note
  plays the new one. The per-sample cost for a lane of Neutral voices is a test of four floats once a step.
- **No model sets a parameter default.** Every parameter default is the `def` of its `PARAMS` entry
  (`crates/va-clap/src/params.rs`), which `Sound::default` copies (`crates/va-clap/src/sound.rs`); see `docs/parameters.md`.
- The model's **hidden settings** are the raw patch parameters: 671 values in `core/params.inc`. CLAP
  parameters show 91 of them (76 controller box destinations and 7 part offsets, `docs/parameters.md`, and
  the 8 knobs' values); the other 580 are hidden. A sound's raw values are saved with the patch text and the CLAP
  state.

## The model file format

`docs/model.schema.json` is the JSON Schema 2020-12 definition. Files are at most 1 MiB (`MAX_FILE_BYTES`).

| Member | Type | Required | Range | Meaning |
|---|---|---|---|---|
| `format` | const | yes | `"org.oscairn.va.model"` | What the file is (matches `Types/org.oscairn.va/model.json`). |
| `version` | const | yes | `1` | The format version. |
| `info.id` | string | yes | 1 to 64 characters: `A-Z`, `a-z`, `0-9`, `.`, `-`, `_` | Stable reverse-DNS identity saved in states. |
| `info.name` | string | yes | 1 to 256 characters, no control characters | Display name shown by the host's model picker. |
| `info.description` | string | no | any string | Free text for provenance and notes; not read by the engine. |
| `osc_highpass_hz` | number | no | 0 to 500 | First-order high-pass corner (Hz) on the oscillators of every sound; 0 disables it (Neutral: 0; Yamaha AN-X: 17). |
| `output_invert` | boolean | no | true or false | Output polarity inversion after saturators, before amplitude (Neutral: false; Yamaha AN-X: true). |
| `calibration_db` | number | no | -24 to 12 | Output level calibration in dB (Neutral: -11.4). |
| `noise_gain` | number | no | 0 to 4 | Noise generator linear gain calibration (Neutral: 1.1375). |
| `drift_period_s` | number | no | 0.1 to 30 | Voltage drift random-walk knot spacing in seconds (Neutral: 2.85). |
| `release_threshold` | number | no | 0 to 1 | Envelope level at note-off separating high and low release laws (Neutral: 0.443). |
| `low_release_rate` | number | no | 0.1 to 2 | Release speed multiplier below `release_threshold` (Neutral: 0.912). |
| `key_follow_semis` | array | no | 6 numbers, 0 to 4 | Cutoff key-follow semitones per key for settings 0 to 5. |
| `drift_mean_cents` | array | no | 6 numbers, -100 to 100 | Voltage drift pitch mean (cents) at drift settings 0, 32, 64, 80, 100 and 127. |
| `drift_static_sd_cents` | array | no | 6 numbers, 0 to 100 | Voltage drift static pitch SD (cents) at drift settings 0, 32, 64, 80, 100 and 127. |
| `drift_amp_cents` | array | no | 6 numbers, 0 to 100 | Voltage drift random-walk amplitude (cents) at drift settings 0, 32, 64, 80, 100 and 127. |
| `drift_cut_semis` | array | no | 6 numbers, 0 to 24 | Voltage drift static cutoff half-width (semitones) at drift settings 0, 32, 64, 80, 100 and 127. |
| `filter_drive_offset` | number | no | 0 to 80 | Baseline analog filter saturator drive (raw steps) added to active filters at compile time (Neutral: 0). |
| `filter_res_scale` | number | no | 0.25 to 2 | Multiplier on filter resonance response (Neutral: 1.0). |
| `filter_cutoff_offset_semis` | number | no | -24 to 24 | Static filter cutoff offset in semitones (Neutral: 0). |
| `env_attack_scale` | number | no | 0.1 to 4 | Multiplier on envelope attack time constants (Neutral: 1.0). |
| `env_decay_scale` | number | no | 0.1 to 4 | Multiplier on envelope decay time constants (Neutral: 1.0). |
| `chorus_mix` | number | no | 0 to 1 | Stereo feed-forward BBD chorus wet mix; 0 disables it (Neutral: 0). |
| `chorus_rate_hz` | number | no | 0.05 to 10 | Stereo BBD chorus triangle LFO rate in Hz (Neutral: 0.5). |
| `chorus_depth_ms` | number | no | 0 to 8 | Stereo BBD chorus delay modulation depth in ms (Neutral: 0). |
| `chorus_tone_hz` | number | no | 500 to 20000 | Stereo BBD chorus wet-path one-pole low-pass corner in Hz (Neutral: 8000). |

## The law tables

Every named law table of `laws.rs` and `filters.rs` in `crates/va-core/src/data/` has a row. `crates/va-clap/tests/docs.rs`
fails if a table is added to or removed from either file without a row here. `crates/va-core/src/laws.rs` holds
further tables and formulas (the LFO laws, the drift, the saturator, the pan, the velocity
sensitivities); they are not listed one by one, and their sources and fit errors are in
[coverage.md](coverage.md).

"Measured range" is the raw range the table was measured over (`lo..hi` of the `Law`, or the first and
last x of the table). "Effect" is what the engine uses the table for.

| table | file | type | measured range | source | effect |
|---|---|---|---|---|---|
| `OSC_LEVEL` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | 80..511 | the file's comment: our own recordings of the reference's audio output, measurement runs conv-laws (2026-11-13) and va-core (2026-11-14), outside this repository | oscillator out level (raw) to linear amplitude |
| `AMP_LEVEL` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | 56..511 | the same | amplitude level (raw) to dB |
| `AMP_ATTACK` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | 100..255 | the same | amplitude EG attack to a time constant (s), charging toward 1.5 and stopping at 1 |
| `AMP_DECAY` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | 100..255 | the same | amplitude EG decay to a time constant (s) |
| `AMP_RELEASE` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | 112..255 | the same | amplitude EG release (above the low-release threshold) to a time constant (s) |
| `FEG_DECAY` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | 144..208 | the same | filter EG decay to a time constant (s) |
| `FEG_RELEASE` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | 128..208 | the same | filter EG release to a time constant (s) |
| `SHORT_ATTACK` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | 0..96 | the file's comment: onset-to-90 % times averaged over 5 or more renders per knot | EG attack under the attack table to a time constant (s) |
| `PITCH_CENTS` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | 0..504 | the file's comment: fit within 0.04 cents | oscillator pitch, distance from 504, to cents (symmetric) |
| `SYNC_OCT` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | 0..192 | the file's comment: measurement run va-units-2026-12-14 (sines and saws at keys 24-108, the slave's ratio fitted per period through the window and the high-pass, or from harmonics 1-16) | sync pitch (raw) to the slave's octaves over its oscillator (2^(S / 48)) |
| `SYNC_KEY` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | 0..3 | the same | the oscillator's octaves over key 72 at octave 3 (523.25 Hz) to the factor the whole sync pitch is scaled by (1 below) |
| `SYNC_EG` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | 192..448 | the same | sync EG depth (raw) to sync pitch steps at the oscillator EG's top |
| `SYNC_LFO` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | 224..448 | the same | sync LFO depth (raw) to sync pitch steps at the oscillator LFO's peak |
| `FM_INDEX` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | 8..255 | the file's comment: measurement run va-units-2026-12-14 (a sine carrier at key 60, a sine modulator at 622 Hz, the index from the sidebands) | FM level (raw) to log2 of the phase modulation index (radians, a full-scale sine modulator) |
| `NOISE_LEVEL` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | 8..511 | the file's comment: measurement run va-units-2026-12-14 (oscillators off, filters thru; Welch spectra and RMS) | noise out level (raw) to dB re 511 |
| `NOISE_LOW` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | 0..127 | the same | noise tone (raw) to the shelf's gain under its corner (dB) |
| `NOISE_HIGH` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | 0..127 | the same | noise tone (raw) to the shelf's gain over its corner (dB) |
| `NOISE_CORNER` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | 0..127 | the same | noise tone (raw) to the shelf's corner (Hz) |
| `RING` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | 16..255 | the file's comment: measurement run va-units-2026-12-14 (a sine carrier at key 60, a sine on oscillator 3 at 622 Hz: the carrier and the two product lines) | ring level (raw) to the product's share of the output |
| `WAVE_SHAPER` | `crates/va-core/src/data/laws.rs` | `Law` (knots) | -1..1 | the file's comment: measurement run va-units-2026-12-14 (a sine at key 48 at 19 shaper values 4-255, harmonics 1-100 with the 16.7 Hz high-pass undone) | wave shaper curve H(u) on [-1, 1] for a sine oscillator |
| `FC` | `crates/va-core/src/data/filters.rs` | `FC_X`, `FC_Y` | 0..1023 | the file's comment: measurement run va-round5, batches F1-F3 (a held saw through each filter against the same saw through thru) | filter cutoff (raw) to Hz, log-frequency between knots |
| `RES_GAIN` | `crates/va-core/src/data/filters.rs` | `RES_GAIN_X`, `RES_GAIN_Y` | 0..255 | the same | resonance to the pass-band gain (dB) |
| `HP24` | `crates/va-core/src/data/filters.rs` | `HP24_X`, `HP24_Y` | 16.542..159.788 | the same | HPF24's output gain (dB) by log2 fc x 12 |
| `HP18` | `crates/va-core/src/data/filters.rs` | `HP18_X`, `HP18_Y` | 16.341..173.000 | the same | HPF18's output gain (dB) by log2 fc x 12 |
| `HP12` | `crates/va-core/src/data/filters.rs` | `HP12_X`, `HP12_Y` | 16.542..165.645 | the same | HPF12's output gain (dB) by log2 fc x 12 |
| `HP6` | `crates/va-core/src/data/filters.rs` | `HP6_X`, `HP6_Y` | 16.341..173.000 | the same | HPF6's output gain (dB) by log2 fc x 12 |
| `BP6` | `crates/va-core/src/data/filters.rs` | `BP6_X`, `BP6_Y` | 16.341..172.461 | the same | BPF6's output gain (dB) at resonance 0 by log2 fc x 12 |
| `KEY_FOLLOW_SEMIS` | `crates/va-core/src/data/filters.rs` | `[f32; 6]` | 6 entries | the file's comment: F2, 1/3, 1/2, 2/3, 1 and 2 octaves an octave, keys 36-96, within 0.03 semitone | semitones the cutoff moves for each key away from key 60, by the key-follow setting 0-5 (`crates/va-core/src/laws.rs`) |
| `VEL` | `crates/va-core/src/data/filters.rs` | `VEL_X` | 1..127 | the file's comment: F2, key 60, sensitivities -255..+255 at velocities 1/32/64/96/127, within 1.1 semitone | the velocity values the cutoff velocity law is measured at |
| `VEL_CUT` | `crates/va-core/src/data/filters.rs` | `[f32; 5]` | 5 entries | the same | the cutoff's velocity sensitivity (semitones) at those velocities |
| `VEL_FEG` | `crates/va-core/src/data/filters.rs` | `VEL_FEG_X`, `VEL_FEG` | 1..127 | the same: +-128 and +255 at velocities 1/64/127, within 0.012 | the filter EG depth's velocity multiplier at those velocities |

## Hidden settings: the raw patch parameters

The engine's input is a `Patch` (`crates/va-core/src/patch.rs`): one `int16_t` per raw parameter. Every one is listed in
`core/params.inc` as `X(id, "name", lo, hi, def)`, and that file is the source of every range and
default; they are not repeated here. The file's own comment names the source: the reference analog
model's published parameter interface (names, raw ranges and defaults, as its MIDI parameter tables
document them), reproduced so that a patch carries the reference's raw values.

| file | entries | type | range and default | source | effect |
|---|---|---|---|---|---|
| `core/params.inc` | 671 | `int16_t` | one `lo..hi` and one `def` a line, in the file | the reference's published parameter interface (the file's comment) | the sound the engine plays: the core applies its measured laws to these values, and `not_covered` reports every value the engine does not reproduce by a measured law |

The shell exposes 83 of them besides the knobs: 76 as controller box destinations (82 destinations, ids 14-37, 40-43, 45-66, 68-78, 90-109, 126 of
`docs/parameters.md`; ids 35-37, 45, 46 and 51 have no raw parameter) and 7 as part offsets (ids 79-85). It saves the rest with the patch text (`vcore-patch/1`) and the CLAP state
(`oscairn-va-state 5`); the knobs (ids 3-10) are the raw `PartAssignableKnobNValue` over 1023.

## How to make your own

1. **Create a model item**: copy `Models-Yamaha/Yamaha AN-X.ova-model/model.json` into `<Name>.ova-model/model.json`,
   give it your own reverse-DNS `info.id` (e.g. `com.example.va.warm`) and `info.name`, and set any fields from the
   table above. Omitted fields keep Neutral's defaults.
2. **Install it**: under Oscairn, package `<Name>.ova-model/model.json` under `Items/org.oscairn.va.model/` in a model
   library. Under any other CLAP host, copy `<Name>.ova-model/model.json` into `Oscairn VA/Items/org.oscairn.va.model/`
   (or `Items/org.oscairn.va.model/`) beside the `.clap` bundle.
   No recompilation is required.
3. **Change a compiled law or add a raw parameter**: edit its table in `crates/va-core/src/data/`, its formula in
   `crates/va-core/src/laws.rs`, or the parameter list `core/params.inc`, and record it in [coverage.md](coverage.md).
   `crates/va-clap/tests/docs.rs` checks the tables above against the code.
4. **Build and test**: `cargo test --release --workspace`; the tests through the CLAP ABI: README.md, "Build and test".

## The plan (not built)

The rest of this file is the design for the shared building blocks ([plan.md](plan.md), section 5). It
describes a model that is data with a file format and a selector; none of it is built today.

In that design a sound stores its model's id and the player never sees it. An instrument with a different
wiring or a different parameter list is not a model: it is another plugin built from the same blocks.

### 1. The law set

One value of one type holds every law of a model. It is `const`, has no pointers into code, and can be
written out and read back as JSON or TOML unchanged, so a tool can check it, plot it or generate it from
measurements.

```rust
/// One law: a stored (raw) parameter value to a quantity.
pub struct Law {
    pub unit: Unit,                 // what y is: Hertz, Seconds (a time constant), Decibels, Gain, Cents, Semitones, Ratio
    pub pieces: &'static [Piece],   // in ascending raw order; they cover the parameter's whole range
}

/// A law's rule over one span of raw values. Most laws have one piece; some change rule at a threshold.
pub struct Piece {
    pub from: i32,                  // first raw value this piece answers
    pub rule: Rule,
}

pub enum Rule {
    /// Measured points, interpolated between; held or extended beyond the first and last.
    Knots { x: &'static [f32], y: &'static [f32], between: Between, beyond: Beyond },
    /// y = a * raw + b, clamped to lo..hi: for a law known to be exact arithmetic.
    Affine { a: f32, b: f32, lo: f32, hi: f32 },
    /// y = base * 2^((raw - zero) / per_octave): exact exponential laws.
    Octaves { base: f32, zero: f32, per_octave: f32 },
    /// Use another law of the set (a release time that follows the amplitude release below a threshold).
    Same(LawId),
    /// One value.
    Fixed(f32),
}

pub enum Between { Linear, LogY }          // LogY: straight in log(y), for frequencies and times
pub enum Beyond { Hold, Extend }

/// Every law of one model. A field per law: adding a law is adding a field, and every model must fill it.
pub struct LawSet {
    pub name: &'static str,
    pub osc: OscLaws,           // level, pitch offset, pulse width, the sync and shaper depths
    pub amp: AmpLaws,           // level; attack, decay, release time constants; the attack's target and stop
    pub filter: FilterLaws,     // cutoff; resonance's pass-band gain; each high-pass slope's gain; key follow; velocity
    pub filter_env: EnvLaws,    // attack, decay, release; depth
    pub pitch_env: EnvLaws,
    pub lfo: LfoLaws,           // rate; depth to pitch, filter and amplitude; delay and fade times
    pub glide: GlideLaws,       // rate, and what each time mode means
    pub unison: UnisonLaws,     // detune spread by voice count; level compensation
    pub drift: DriftLaws,       // the aging and drift amounts by setting
    pub drive: &'static [f32],  // the saturator's drive steps
    pub curves: CurveSet,       // the controller curves: one shared source grid, one row of outputs per curve
    pub control_period: u32,    // frames between control updates at the reference rate
}
```

Rules for the data:

- A measured law is `Knots` holding the measured points. It is not replaced by a fitted formula: the points
  are the evidence, and a fit adds its own error.
- A law known to be exact arithmetic is `Affine` or `Octaves`, never a table sampled from it.
- A threshold where the rule changes is a new `Piece`, not an `if` in code.
- Each law says in a comment what it was measured over. Outside that range it is `Hold` unless measured
  otherwise.

### Built tables

Laws are evaluated when a sound is prepared or a parameter changes, never per sample. At a model's first
use its law set is expanded once into flat tables indexed by raw value (one entry per raw step, as
`LawTables` is today), kept for the process. Evaluating a law afterwards is one array read. So laws being
data costs nothing in the audio loop, and the same numbers give the same result wherever they are stored.

### 2. The behavior

Behavior is a trait with one implementation per model. Its associated types pick the variant of each block,
so the choice is made when the plugin is compiled.

```rust
pub trait Model: 'static {
    const ID: ModelId;
    const LAWS: &'static LawSet;

    type Osc: Oscillator;        // band-limiting method, phase on a new note, sync and shaper behavior
    type Filter: FilterCore;     // topology, where it saturates, behavior near self-oscillation
    type AmpEnv: EnvShape;       // how segments curve, what a retrigger and a legato note do
    type FilterEnv: EnvShape;
    type Lfo: LfoCore;
    type Drift: DriftSource;
    type Stealing: StealPolicy;

    /// A sound's stored values to what a voice runs on: which law feeds which quantity, and how velocity,
    /// key follow and offsets combine. The part of the engine that is specific to an instrument.
    fn prepare(patch: &Patch, tables: &Built, rate: f64, out: &mut SoundParams);
    /// The controller matrix: sources and stored depths to this block's parameter offsets.
    fn modulate(sound: &SoundParams, sources: &Sources, out: &mut Offsets);
}
```

The engine is generic over the model:

```rust
pub struct Engine<M: Model> { voices: VoicePool<M>, /* ... */ }

impl<M: Model> Engine<M> {
    pub fn render(&mut self, sound: &SoundParams, out: &mut [f32]) { /* the kernels, with M's blocks inlined */ }
}
```

Each model gets its own compiled copy of the voice loop, with its blocks inlined and optimized together.
Nothing inside the loop asks which model is playing.

The plugin holds one engine per model and picks by the sound's model id once per sound per block:

```rust
match sound.model {
    ModelId::A => self.a.render(sound, out),
    ModelId::B => self.b.render(sound, out),
}
```

A model no sound uses allocates no voices.

### 3. Where things live

```
blocks/                  the shared library (its own repository once a second engine uses it)
  law.rs                 Law, Piece, Rule, the built tables, the checks
  osc/ filter/ env/ lfo/ matrix/ drift/     each block and its variants
engine/
  engine.rs              Engine<M>, the voice pool, the kernels
  model.rs               the Model trait
  models/
    mod.rs               the list of models: one line each
    a.rs                 model A: its LawSet as one const, its Model implementation
    a_laws.rs            (when a.rs gets long) the tables alone, generated or pasted from measurements
plugin/                  the plugin shell: parameters, state, the host's extensions
```

One file answers "what makes model A model A". The blocks know nothing about any model; the engine knows
only the trait.

### 4. Adding or changing a model

To change a law: edit its entry in the model's file. The checks below say what moved.

To add a model:

1. Copy a model file. Fill the `LawSet`: the compiler refuses a set with a law missing.
2. Choose each block variant in the `Model` implementation. If the instrument needs a variant that does not
   exist (another filter topology, another envelope shape), add it to the block library with its own tests.
3. Write `prepare` and `modulate`, starting from the nearest model's.
4. Add the line in `models/mod.rs`.
5. Add its test fixtures and its cost-gate cases.

To add a law to every model: add the field to `LawSet`. Each model then fails to compile until it supplies
the law, so none is forgotten.

### 5. Checks

- **The data is well formed** (a unit test over every model): knots ascending, pieces cover the parameter's
  whole raw range with no gap, every parameter in the parameter table is either read by a law or marked as
  used directly, units match what the consumer expects.
- **A model sounds as it did**: reference renders per model, compared sample for sample on the scalar path
  and within a stated tolerance on the vector path. For the first model the references are the C++
  engine's renders, so the port is proven against what ships today.
- **Cost**: the cost gate runs per model.
- **Saved sounds**: a sound with no model id loads as the first model, unchanged.

### 6. What this does not cover

- An instrument whose controls differ from this parameter list. That is another plugin on the same blocks.
- Loading a law set from a file at run time. The law set is plain data so that this stays a small step,
  but a file can never carry the behavior half, and a sound's result would then depend on more than the
  plugin's version. Not planned.
- Law values as plugin parameters. Parameters are what a player changes.

### 7. New laws

New laws are written as knot tables with their thresholds beside them, not as
formulas or numbers in code, so the law set does not gain new special cases to untangle later.