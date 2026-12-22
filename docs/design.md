# Design of the DSP core

## Layers

- `crates/va-core` is a `no_std` Rust crate: no plugin API, OS, threads, files or heap. The caller owns the memory of the
  `engine::Core` (everything preallocated: 8 sounds, 64 voice slots; `Core::new_in`). With the feature `std` (the default) the
  laws take `sin`, `exp` and the rest from the standard library, with `libm` from that crate; `scalar` runs one voice a lane on any target, for the tests.
- `crates/va-clap` is the shell, the only part that knows CLAP: `ffi.rs` (the C callbacks, the only file with them), `shell.rs` (the
  main thread: sounds, states, models), `audio.rs` (the audio thread: events, notes, the budget), `shared.rs` (what the two
  share). A sound is compiled on the main thread (`compile`: the laws, libm allowed) into a triple buffer per sound context and
  installed by the audio thread (`Core::install`, a copy) before it renders, starts a note or applies a parameter: no lock, no
  data race.

## The patch and the laws

A patch is the reference model's own parameters in raw units, all 671 of them (`core/params.inc`: the
names, raw ranges and defaults of the reference model's published parameter interface, reproduced so that
a patch carries its raw values; text form `vcore-patch/1 Id=value ...`). The format does
not change when a feature is added: what the core does not reproduce is reported by
`not_covered()` (`docs/coverage.md`). The laws (`crates/va-core/src/laws.rs`, knot tables in
`crates/va-core/src/data/`) were fitted to our own recordings of the reference's audio output (probe patches, recorded
and analysed by us in the measurement runs va-core, va-fidelity, va-round2, va-round3 and later, from 2026-11-14; the
recordings and the analysis scripts are not published, and the docs name a run and its batch only to say where a figure came from); they turn raw values into physical ones once per sound: cutoff in Hz, section Qs and
pass-band gain, time constants in seconds, levels in dB, cents.

## Plans

A sound's voice plan is data: `PlanDesc` (which oscillator waves, each filter's type, and the
stage list in signal order). Each stage is a plain function over
structure-of-arrays state (`kernel.rs`: `oscillators`, `filter_stage`, `control`, `amp`); a plan's
kernel is those functions composed at compile time (one instance for each choice of the three oscillators' forms and of the
filters present, and four with sync, FM, noise and the other rarer stages; chosen per sound by table lookup). A stage a plan lacks is not in its loops. The same
description could drive another executor (a DSP or FPGA pipeline): the per-voice state layout is the
field list in `kernel.rs`.

## Voices and lanes

Each sound has its own pool of voices, `W` per SIMD lane (4 with NEON or SSE2, 1 scalar), its own outputs and its own
random source. Control steps run every 16 frames at most from the start of each render call (fewer when the host splits a
block at an event, so a note starts on its exact frame; the shell splits a sound only at the events of its own channels), with linear ramps of every coefficient and gain between steps. The filters are the
reference's own structure, found by measurement (round 5, `docs/coverage.md`): a state-variable section with a
unit delay in its loop (lp += F bp; hp = x - lp - q bp; bp += F hp) and a one-pole, cascaded per type; each
filter ramps F, q and the second section's F and q (or the one-pole's c), and its output gain (the resonance's
pass-band gain, a high-pass's gain) rides on the amplitude ramp. The type is chosen once a control step (a
switch outside the sample loop). F stays under 1.95 and q at least 0, so every section is stable (F^2 + 2qF < 4,
qF < 2) whatever the EG, the boxes and the host's modulations add; the cutoff stops at 22.05 kHz. At rates other
than 44.1 kHz each section's F and q are recomputed at control rate so its poles in seconds are the reference's at
44.1 kHz (z' = z^(44100 / rate), in small quantities so that low cutoffs keep their precision). A voice ends when its
amplitude envelope reaches exactly zero in its release, when its release reaches its quiet end (below), or when its fade
(`choke`) ends; its slot is freed in the same step.

### The quiet end of a release

A released note (after its note-off; a key the sustain pedal holds is not released: the shell sends the note-off only when the
pedal lets it go) also ends once a bound of its output is below -96 dBFS, whichever comes first with the envelope's own end
(exactly zero) and a fade's. A held note never ends by it, however quiet its sustain. It is a deliberate departure from the
envelope's full span, approved by the project's owner: a release stored long (raw 255: about 70 s to the envelope's own end)
would otherwise keep a voice's cost long after it is inaudible.

The bound is not a signal detector: it is the product of the gains on the voice's way out with its oscillators at full scale,
taken where they could be largest (`quiet_ends` in `kernel.rs`). The oscillators' sum: each oscillator in the plan at its
top level (oscillators 1-2 at raw 511, since a box or the host's modulation may take them there; oscillator 3 at its own) times
the tables' largest sample (`TAB_PEAK`, 1.281; a pulse of another width than 0.5 is two reads: twice that). Each filter's
resonant peak, 1 / (q sqrt(1 - q^2 / 4)) a section (1 at q of sqrt 2 and above, no bound at q under 1e-4), at the damping it
would have at the highest cutoff the voice can still reach: the cutoff as the boxes and the host set it now, the filter EG at
its level now if it raises the cutoff (it only falls in the release), the voice's key follow, velocity and drift, and the
filter LFO's whole depth; the damping is the resonance's (with the voice's velocity) under the ceiling 3 - 2F that high
cutoffs impose, and the second section of a 24 dB type at its own q of 1 under the same ceiling; a one-pole adds nothing. The
filters' output gains (the resonance's pass-band gain, a high-pass's gain at its loudest cutoff). The saturators: y = x + c x^2
less its mean is at most x (1 + 2 |c| x), c with the amplitude EG at its level now. Then the note's volume, the sound's level,
the caller's gain, the louder pan side and the louder of a unison copy's two channel gains. The amplitude LFO only lowers the
level (its top is the level) and a fade only falls: both count as 1. The engine applies no velocity or key scaling of level
(not covered), so there is none to bound. A unison note ends as a whole: its copies share one envelope, and the bound is the sum
of theirs. The bound uses the 44.1 kHz coefficients at every rate (the poles are mapped to the same places in seconds).

The envelope level at which that bound times the envelope is -96 dBFS is stored per voice (field `QEND`) when the release starts
and again whenever a term changes (the note's volume, the caller's gain or pan, a box source, a knob or panel control, a
destination set or modulated, a new sound installed): such a change marks the sound, and its released voices are recomputed
once at the start of the next render call. The end test that already runs after each control step of a sound with a voice
releasing compares the envelope with it in place of zero, so the rule costs nothing a frame or a control step. A change after a
note ended does not bring it back; the level terms a box or the host can move are taken at their top for that reason, the
filter's peak as the filter stands. A filter that rings after its input stops is not counted, as by the envelope's own end.

A unison note (`Unison` 1 or 2) is 2 or 4 whole voices in the pool, each with its own phases and drift, its detune and its two
channel gains as per-voice fields (0 and 1 for a note of one voice, so such a note renders bit for bit as before). The note's
voices are one note everywhere else: a note-off, a fade, a steal, a mono take-over and a glide move all of them, and the slot is
freed when they end, together; none is ever given up alone. The voice budget counts the note once (below).

### The voice budget

`oscairn.voice-budget`, drafts 1 and 2 (the same table for both IDs). The unit the shell gives up is a note, a unison note's
2 or 4 voices only together, so from 0.11.2 what the host sets and reads is in notes: its instance and per-sound limits,
the n a lowered limit drops by, `active_voices` (the notes sounding, fading ones included) and each entry of `notes` (one
voice a note). Before 0.11.2 each of these counted engine voices, a unison-4 note as 4. A host reads smaller numbers for a
unison sound: a draft-1 host as well, which sees the same counts as draft 2's report. What belongs to the sound and the
device stays in engine voices: the Polyphony Limit parameter p keeps floor(p / w) notes of the sound's width w (one at
least), and so does the per-sound cap `OSCAIRN_VA_MAX_VOICES_PER_SOUND`, the tighter of them and the host's per-sound limit
standing; the instance cap `OSCAIRN_VA_MAX_VOICES` bounds the sum of the kept notes' widths, whole notes given up until it
fits (a cap under one note's voices still lets that note sound). The cost `active_voices` gives is one note's: an engine voice's from the
sound's plan times the note's width, for the costliest sound prepared. Each sound's pool in the core still holds 64 engine
voices: before a note starts, while the sound's notes kept (not fading out) and the new one would need more, the sound's
least important notes are given up whole, in the order below, and the core then cuts the fading ones it needs. A mono sound's
note takes its sounding voices over and needs no room.

Draft 2's `importance` lists each sound's 16 least important notes through the SDK's `Importance` helper, from the same
description the give-ups use (`Plugin::describe`). Weight: the note's engine voices (its unison width). Level: its gain at
the output, the amplitude envelope times the volume expression and the fade, the sound's level laws and calibration and its
Level parameter (`Core::output`, no pass over samples; velocity does not scale this engine's level), 0 dB being an
oscillator at full scale; the unison copies' own gains are left out. State: held (key down), pedaled (key up, the sustain
pedal holding it) or released; a note below -60 dBFS counts as released unless struck in the last 50 ms. Age: the note-on
serial, and the time since the note-on from the host's `steady_time`. A new note makes room through the SDK's `victim()`;
at a block's start, past a limit the host lowered, `Importance::next()` gives up the notes the last report listed, in its
order, while they still sound in their slots, then `victim()`'s. Either way the note fades out over the choke time (3 ms)
and ends with its NOTE_END. At rest `importance` describes nothing.

### Sounds sharing lanes (a design for a later round; not built)

Each sound renders its own lanes of W voices, and a partly filled lane costs what a full one does: the hosted cost of 8 held
voices is 92,110 instructions a block in one sound (2 lanes), 226,057 over 5 sounds (5 lanes) and 359,607 over 8 (8 lanes)
(`docs/cost.md`, 0.11.0). The same voices in shared lanes would cost about what one sound's do. The design keeps the per-sound
pools (their slots, unison copies, random sources and end test untouched) and changes only how a render call runs them:

- **Groups.** Sounds whose voices take the same path through the lane code share lanes: the same kernel, filter types, LFOs
  present and their waves, portamento, saturators and pulse-width LFOs (every branch the stage functions take on the sound).
  Other sounds keep lanes of their own, as now.
- **Scratch lanes.** A render call that renders two or more sounds of a group (the shell already passes several sounds' outputs;
  it would have to render together the sounds whose next events fall at the same frame, never splitting a sound at another's
  event) copies their live positions, in order, into scratch lanes (each position's fields, its channel and random state), runs
  the kernel there and copies them back. About 400 instructions a voice a call and 1.6 KB more state touched a lane.
- **Per-element constants.** What a lane reads from its sound now (the control step's constants: cutoffs, EG moves,
  resonances, envelope coefficients, LFO depths and rates, oscillator levels, table strides, the sound's level, gain and pan,
  about 45 values) becomes a vector of the four positions' own values, gathered once a call (and the step coefficients once a
  step length). The oscillator tables all live in one array, so a per-element table set is a per-element offset. Every element
  then sees the same operations on the same operands as it does with a splatted constant: the result is bit for bit the same.
- **Outputs.** The amplitude stage accumulates `acc = fma(buf, g, acc)` lane by lane, then sums each frame's vector: a voice's
  contribution depends on the order of that chain. Each lane keeps its filtered buffer and gain ramp per element, and each sound
  replays its own chain in its own lane order from them (16 frames, 2 channels, one fma per original lane), so each sound's
  output, and the bus mix after it (each sound adds into its bus as now), stays bit for bit what it is with its own lanes.

Expected cost, 8 voices over 5 sounds of one group: the kernel work of 2 lanes (about 84k, from `held8-L1`), each sound's
constants once a call (5 x 0.4k), the gathers (2 lanes x 8 steps x about 300), the copies (8 x 400) and the replays (5 sounds x 8
steps x about 100): about 98k in the core, 100k hosted, against 226,057 now. Risks: the per-element constants touch every stage
function's inputs, so every plan's code changes and grows (the text all plans share matters on the device's one 512 KB L2); a
call with one sound must keep today's path (the hosted gate allows 3 % over the core); the shell's batching must keep each
sound's control steps on its own events' grid (the shared-versus-separate tests compare sample for sample); sounds of different
groups gain nothing (different filter types or LFO waves); the random sources stay each sound's own (they are drawn at note-on,
outside the lanes); the copies add bytes touched a block (about 1.6 KB a lane). Not built in 0.11.0: what remains is the
grouping key, the scratch lanes, the per-element constants in the stage functions, the output replay, the shell's batching of
sounds without events, and tests that render mixed plans shared and separate sample for sample.

## Control rate against the reference

Whether the reference updates its filter coefficients in pages of samples, or per sample, is not known here. By measurement: the
fastest filter sweep available (filter EG release over 17 semitones, `G_d288`) and the amplitude
attack and decay of probe A show no periodic artefact at lags 16, 32 or 64 samples above the high
band's own content (-55 dB re the signal); the reference either computes the control values per
sample or interpolates them. This core's 16-frame ramps leave a periodic residue at -68 dB on the
same probe and analysis, under the reference's own high-band content, so 16 frames with linear
ramps were kept. The LFOs are computed at the control steps (each voice its own phase; the pitch reaches the
oscillators through the increment ramps): up to speed 320 (108 Hz) that is 25 steps a cycle or more at 44.1 kHz, and
the engine's LFO frequency and depth match the reference's within 0.1 %; the reference's speeds above 320 reach
1357 Hz (audio rate) and are reported as not covered.

## Arithmetic and fixed point

Every per-sample value is bounded: phases in [0, 1), increments at most 0.45, envelope levels in
[0, 1.5], filter states bounded by the input and the stable filters (q down to 0.008 at resonance 255). No result relies
on denormals (flush-to-zero is set while rendering for speed only) or on NaN propagation. The audio
path uses no libm: 2^x, log2, sin, cos, acos and sqrt-based forms are polynomials or vector instructions at control rate, the pan law a polynomial.
What would need care in fixed point:

- the oscillators read band-limited tables (`phase x 2048`: an 11-bit index and its fraction; the level
  and crossfade weight come from log2 of the increment at control rate);
- the state-variable filter at high resonance (raw above 192, q 0.03-0.008): the integrator states need
  headroom of about 1/q above the input, and F near zero at low cutoffs needs fractional precision
  (F is 0.0004 at raw 0: the reference itself steps F by about 1.8e-4 there);
- the envelopes' per-step coefficients near 1 (long times: 1 - 2^-20 per frame) need 32-bit
  fractions; the release's exact-zero end is a clamp at zero, which is fixed-point friendly.

## SIMD and targets

The kernels use only the small vector type in `crates/va-core/src/simd/` (NEON, SSE2, scalar). AVX2 would be a
new branch there with `W = 8` and a second compilation of the kernels behind a runtime CPU check;
pools are 64 voices, a multiple of 8, so nothing else changes. Targets: macOS arm64, Linux arm64 and
x86_64, Windows x86_64, and any target without an operating system through the scalar back end or its own.

A Rust build never fuses a multiplication and an addition the source does not (`fma` in the kernels is explicit), so what the
scalar, the SSE2 and the NEON audio path compute does not depend on the compiler's version. The C++ version let the compiler choose: its released builds differ from
this core only by those choices.

## Sleeping

`process` returns `CLAP_PROCESS_SLEEP` when no voice is active (released and fading ones are), no `NOTE_END` is owed,
no selection is queued and the block rendered nothing; a block like that at its start, with no events, only clears
the outputs. The host calls `process` again at the next event and, by contract, after a `select` or `choke_retiring`
that was accepted; a state load asks for it with `request_process`. All time-dependent state lives in the voices (oscillator and LFO phases, drift, envelopes, glide)
and is set at each note-on, and the core has no clock, LFO or random source that runs between notes, so skipped
blocks change nothing a later note can hear: there is no known difference to a plugin that is always called.
Sounds produced after sleeping are bit-identical to those produced after calling the idle blocks.
