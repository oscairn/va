# Models and hidden settings

A **model** is what makes an engine with this wiring and this parameter list behave like one particular
instrument: how each stored parameter value becomes a physical quantity (its laws, plain data), and how
things act over time (its behavior, code). The parameters are in [parameters.md](parameters.md).

## What exists today

- There are **two models**, and both are **compiled in**: model 0 **Neutral** (id `neutral`, the default for a new sound and for
  every sound saved without a model id) and model 1 **Yamaha AN-X** (id `yamaha-an-x`). They share every law: the knot tables
  (`core/laws.inc`, `core/filters.inc`, `core/curves.inc`) and formulas (`core/laws.cpp`), which the engine applies once per
  sound at load time (`Core::compile`).
- **Neutral** is the engine as it was before models: the laws below and no more. It renders exactly as 0.12.1 did.
- **Yamaha AN-X** is Neutral's sound with two behaviors of the reference (`core/core.cpp`, `modelIn` and `modelOut`): a
  first-order high-pass at 17 Hz on the oscillators of every sound (the engine had it only on sounds with sync, noise or oscillator
  3 as a modulator; the corner is the one measured there, `hpK` in `core/laws.cpp`), and the output inverted (the engine's
  oscillators are the reference's inverted), applied after the saturators, before the amplitude. Nothing else differs.
- The selector is the CLAP parameter **Model** (id 67, stepped, 0 Neutral and 1 Yamaha AN-X, `docs/parameters.md`), saved with the
  sound after its output bus only when it is not Neutral. It is not on `Layouts/va.json`'s pages: the player does not see it.
  A value change reaches the engine as `Core::setModel`, a byte, and a **note takes the model its sound has when it starts**: a
  note already sounding keeps its own (switching the polarity under it would click), and the next note plays the new one. The
  per-sample cost for a lane of Neutral voices is a test of four floats once a step.
- There is **no model file format**; nothing loads a model from a file.
- **No model sets a parameter default.** Every parameter default is the `def` of `kParams`
  (`src/engine.h`), which `Patch` copies (`src/engine.h:110`); see `docs/parameters.md`.
- The model's **hidden settings** are the raw patch parameters: 671 values in `core/params.inc`. CLAP
  parameters show 59 of them (51 controller box destinations, `docs/parameters.md`, and the 8 knobs'
  values); the other 612 are hidden. A sound's raw values are saved with the patch text and the CLAP
  state.
- The plan for a model that is data, with a file format, is not built: see [plan.md](plan.md) and the sections at the end of
  this file.

## The law tables

Every named law table of `core/laws.inc` and `core/filters.inc` has a row. `tests/docs_tests.cpp`
fails if a table is added to or removed from either file without a row here. `core/laws.cpp` holds
further tables and formulas (the LFO laws, the drift, the saturator, the pan, the velocity
sensitivities); they are not listed one by one, and their sources and fit errors are in
[coverage.md](coverage.md).

"Measured range" is the raw range the table was measured over (`lo..hi` of the `Law`, or the first and
last x of the table). "Effect" is what the engine uses the table for.

| table | file | type | measured range | source | effect |
|---|---|---|---|---|---|
| `kOscLevel` | `core/laws.inc` | `Law` (knots) | 80..511 | the file's comment: our own recordings of the reference's audio output, measurement runs conv-laws (2026-11-13) and va-core (2026-11-14), outside this repository | oscillator out level (raw) to linear amplitude |
| `kAmpLevel` | `core/laws.inc` | `Law` (knots) | 56..511 | the same | amplitude level (raw) to dB |
| `kAmpAttack` | `core/laws.inc` | `Law` (knots) | 100..255 | the same | amplitude EG attack to a time constant (s), charging toward 1.5 and stopping at 1 |
| `kAmpDecay` | `core/laws.inc` | `Law` (knots) | 100..255 | the same | amplitude EG decay to a time constant (s) |
| `kAmpRelease` | `core/laws.inc` | `Law` (knots) | 112..255 | the same | amplitude EG release (above the low-release threshold) to a time constant (s) |
| `kFegDecay` | `core/laws.inc` | `Law` (knots) | 144..208 | the same | filter EG decay to a time constant (s) |
| `kFegRelease` | `core/laws.inc` | `Law` (knots) | 128..208 | the same | filter EG release to a time constant (s) |
| `kShortAttack` | `core/laws.inc` | `Law` (knots) | 0..96 | the file's comment: onset-to-90 % times averaged over 5 or more renders per knot | EG attack under the attack table to a time constant (s) |
| `kPitchCents` | `core/laws.inc` | `Law` (knots) | 0..504 | the file's comment: fit within 0.04 cents | oscillator pitch, distance from 504, to cents (symmetric) |
| `kSyncOct` | `core/laws.inc` | `Law` (knots) | 0..192 | the file's comment: measurement run va-units-2026-12-14 (sines and saws at keys 24-108, the slave's ratio fitted per period through the window and the high-pass, or from harmonics 1-16) | sync pitch (raw) to the slave's octaves over its oscillator (2^(S / 48)) |
| `kSyncKey` | `core/laws.inc` | `Law` (knots) | 0..3 | the same | the oscillator's octaves over key 72 at octave 3 (523.25 Hz) to the factor the whole sync pitch is scaled by (1 below) |
| `kSyncEg` | `core/laws.inc` | `Law` (knots) | 192..448 | the same | sync EG depth (raw) to sync pitch steps at the oscillator EG's top |
| `kSyncLfo` | `core/laws.inc` | `Law` (knots) | 224..448 | the same | sync LFO depth (raw) to sync pitch steps at the oscillator LFO's peak |
| `kFmIndex` | `core/laws.inc` | `Law` (knots) | 8..255 | the file's comment: measurement run va-units-2026-12-14 (a sine carrier at key 60, a sine modulator at 622 Hz, the index from the sidebands) | FM level (raw) to log2 of the phase modulation index (radians, a full-scale sine modulator) |
| `kNoiseLevel` | `core/laws.inc` | `Law` (knots) | 8..511 | the file's comment: measurement run va-units-2026-12-14 (oscillators off, filters thru; Welch spectra and RMS) | noise out level (raw) to dB re 511 |
| `kNoiseLow` | `core/laws.inc` | `Law` (knots) | 0..127 | the same | noise tone (raw) to the shelf's gain under its corner (dB) |
| `kNoiseHigh` | `core/laws.inc` | `Law` (knots) | 0..127 | the same | noise tone (raw) to the shelf's gain over its corner (dB) |
| `kNoiseCorner` | `core/laws.inc` | `Law` (knots) | 0..127 | the same | noise tone (raw) to the shelf's corner (Hz) |
| `kRing` | `core/laws.inc` | `Law` (knots) | 16..255 | the file's comment: measurement run va-units-2026-12-14 (a sine carrier at key 60, a sine on oscillator 3 at 622 Hz: the carrier and the two product lines) | ring level (raw) to the product's share of the output |
| `kWaveShaper` | `core/laws.inc` | `Law` (knots) | -1..1 | the file's comment: measurement run va-units-2026-12-14 (a sine at key 48 at 19 shaper values 4-255, harmonics 1-100 with the 16.7 Hz high-pass undone) | wave shaper curve H(u) on [-1, 1] for a sine oscillator |
| `kShaperEg` | `core/laws.inc` | `Law` (knots) | 1..255 | the same (8 EG depth takes at sustain 511 and 256) | wave shaper EG depth (raw) to shaper steps at the oscillator EG's top |
| `kShaperLfo` | `core/laws.inc` | `Law` (knots) | 160..255 | the same (3 LFO depth takes at speed 150) | wave shaper LFO depth (raw) to shaper steps at the oscillator LFO's peak |
| `kFc` | `core/filters.inc` | `float kFcX[]` / `kFcY[]` | 0..1023 | the file's comment: measurement run va-round5, batches F1-F3 (a held saw through each filter against the same saw through thru) | filter cutoff (raw) to Hz, log-frequency between knots |
| `kResGain` | `core/filters.inc` | `float kResGainX[]` / `kResGainY[]` | 0..255 | the same | resonance to the pass-band gain (dB) |
| `kHp24` | `core/filters.inc` | `float kHp24X[]` / `kHp24Y[]` | 16.542..159.788 | the same | HPF24's output gain (dB) by log2 fc x 12 |
| `kHp18` | `core/filters.inc` | `float kHp18X[]` / `kHp18Y[]` | 69.155..159.788 | the same | HPF18's output gain (dB) by log2 fc x 12 |
| `kHp12` | `core/filters.inc` | `float kHp12X[]` / `kHp12Y[]` | 16.542..165.645 | the same | HPF12's output gain (dB) by log2 fc x 12 |
| `kHp6` | `core/filters.inc` | `float kHp6X[]` / `kHp6Y[]` | 69.155..159.788 | the same | HPF6's output gain (dB) by log2 fc x 12 |
| `kKeyFollowSemis` | `core/filters.inc` | `float[6]` | 6 entries | the file's comment: F2, 1/3, 1/2, 2/3, 1 and 2 octaves an octave, keys 36-96, within 0.03 semitone | semitones the cutoff moves for each key away from key 60, by the key-follow setting 0-5 (`core/laws.cpp`) |
| `kVel` | `core/filters.inc` | `float kVelX[]` | 1..127 | the file's comment: F2, key 60, sensitivities -255..+255 at velocities 1/32/64/96/127, within 1.1 semitone | the velocity values the cutoff velocity law is measured at |
| `kVelCut` | `core/filters.inc` | `float[5]` | 5 entries | the same | the cutoff's velocity sensitivity (semitones) at those velocities |
| `kVelFeg` | `core/filters.inc` | `float kVelFegX[]` / `kVelFeg[]` | 1..127 | the same: +-128 and +255 at velocities 1/64/127, within 0.012 | the filter EG depth's velocity multiplier at those velocities |

## Hidden settings: the raw patch parameters

The engine's input is a `vcore::Patch`: one `int16_t` per raw parameter. Every one is listed in
`core/params.inc` as `X(id, "name", lo, hi, def)`, and that file is the source of every range and
default; they are not repeated here. The file's own comment names the source: the reference analog
model's published parameter interface (names, raw ranges and defaults, as its MIDI parameter tables
document them), reproduced so that a patch carries the reference's raw values.

| file | entries | type | range and default | source | effect |
|---|---|---|---|---|---|
| `core/params.inc` | 671 | `int16_t` | one `lo..hi` and one `def` a line, in the file | the reference's published parameter interface (the file's comment) | the sound the engine plays: the core applies its measured laws to these values, and `vcore::notCovered` reports every value the engine does not reproduce by a measured law |

The shell exposes 51 of them as controller box destinations (57 destinations, ids 14-37, 40-43, 45-66, 68-74 of
`docs/parameters.md`; ids 35-37, 45, 46 and 51 have no raw parameter) and saves the rest with the patch text (`vcore-patch/1`) and the CLAP state
(`oscairn-va-state 5`); the knobs (ids 3-10) are the raw `PartAssignableKnobNValue` over 1023.

## How to make your own

A model here is a source change and a rebuild; the two models are numbered in `vcore::kModelCount` (`core/vcore.h`), selected by
the Model parameter, and behave differently in `modelIn` and `modelOut` (`core/core.cpp`).

1. **Change a law**: edit its table in `core/laws.inc` or `core/filters.inc`, or its formula in
   `core/laws.cpp`. Take the values from a source you can name and say which in a comment next to
   them, as the tables do; a measured law keeps its measured points and is not replaced by a fit.
2. **Add a raw parameter**: add its `X(...)` line to `core/params.inc` (the id, name, range and
   default), give it a use in `core/laws.cpp` or report it from `vcore::notCovered`
   (`core/patch.cpp`), and record it in [coverage.md](coverage.md). The parameter count in this file
   and the table above are checked by `tests/docs_tests.cpp`.
3. **Expose it to the host** (optional): add a `ParamInfo` to `kParams` (`src/engine.h`) and, if it is
   a controller box destination, to `kDestRaw`/`destOf`; then add its row to
   [parameters.md](parameters.md). `tests/docs_tests.cpp` checks that table against `kParams`.
4. **Build and test**: `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build && ctest
   --test-dir build --output-on-failure`. The core's own tests (`vcore_tests`) and the ABI tests
   (`va_tests`) run; `tests/docs_tests.cpp` fails if a table above is stale.

## The plan (not built)

The rest of this file is the design for the port to Rust ([plan.md](plan.md), sections 4 and 5). It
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

### 7. Before the port

New laws added to the C++ engine are written as knot tables with their thresholds beside them, not as
formulas or numbers in code, so the law set does not gain new special cases to untangle later.