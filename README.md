# Oscairn VA

A virtual analog instrument for [Oscairn](https://github.com/oscairn/oscairn), as a CLAP plugin
for macOS, Linux and Windows.

Licence: GNU Affero General Public License v3.0 or later (`LICENSE`); what `third_party/` holds keeps its own licences (MIT; `CREDITS.md`).

Status: version 0.13.0 (plugin id `org.oscairn.va`), not complete. "The reference" in these docs is
the analog-modelling synth engine this project is measured against. The DSP core (`crates/va-core`, a
`no_std` Rust crate) plays three oscillators, both filters with low-pass and high-pass types (the two
band-pass types are not built), key follow and velocity on the filters, the filter and amplitude
envelopes with their measured laws, the LFOs, portamento and controller boxes. A patch is the model's own raw parameter values (`core/params.inc`); what the core
does not cover is reported, not approximated (`docs/coverage.md`). How it compares with the
reference, measured so far on one test patch: `docs/acceptance.md`; cost: `docs/cost.md`; design: `docs/design.md`. The shell (`crates/va-clap`) does
CLAP, parameters and state, and the Oscairn instrument contract (`oscairn.sound-contexts`,
`oscairn.voice-budget`, `oscairn.memory`), on the Oscairn SDK's Rust bindings.

A sound's patch text (sound contexts' `prepare`): `level=`, `pan=`, `polyphony=`, `knob1=`..`knob8=` and
the core's parameters by id, e.g. `Filter1FilterCutoff=636 Filter1FilterResonance=50`. The CLAP
parameters and their ids: `docs/parameters.md`; the model's law tables and hidden settings (the raw patch
parameters): `docs/models.md`. `crates/va-clap/tests/docs.rs` fails when either file and the code disagree.

## Build and test

```
git submodule update --init
cargo test --release --workspace
cargo build --release -p va-clap -p vcbench -p vcore-capi
```

The plugin is `target/release/libva_clap.so` (`.dylib`, `va_clap.dll`); renamed to `oscairn-va.clap` it is what a host loads
(`tools/release/build.sh PLATFORM OUTDIR` does both). `target/release/vcbench` is the bench, render and coverage tool
(`tools/vcbench`). `crates/va-core` also builds without the standard library:
`cargo build -p va-core --no-default-features --features libm --target thumbv7em-none-eabihf`.

`crates/va-clap/tests/plugin.rs` plays every saved state of `tests/states/` and every patch of `tools/cost/plans/` and compares
them with stored renders of the last C++ version (`tests/goldens/`), and fails on a heap allocation inside `process()`. The C++
tests drive the built plugin only through the CLAP ABI and the Oscairn extension structs (`tests/host.h`), and the core through a
C interface (`tests/vcore-capi`):

```
cmake -S tests -B build -DVA_CLAP=$PWD/target/release/libva_clap.so -DVCORE_CAPI=$PWD/target/release/libvcore_capi.a
cmake --build build && ctest --test-dir build --output-on-failure
```

The instruction-cost gate is `tools/cost/cg.sh` (callgrind, aarch64; `docs/cost.md`).

Device voice caps, read when an instance is created: `OSCAIRN_VA_MAX_VOICES` (1 to 128, the
instance) and `OSCAIRN_VA_MAX_VOICES_PER_SOUND` (1 to 64, each sound), in engine voices (a unison
note counts as its 2 or 4; a cap under one note's voices still lets that note sound). Anything else is no cap.

Diagnostics: with `OSCAIRN_VA_TRACE=1` in the environment, the process writes one line to stderr when it builds
the oscillator tables (once, at the first instance): `oscairn-va: tables built in T ms`. Unset, nothing is read but the variable.

The Oscairn SDK is the submodule `third_party/oscairn-clap` (MIT).

This project is independent and is not affiliated with or endorsed by any instrument manufacturer.
It contains and distributes no manufacturer samples, presets, firmware or code. Product names, where
they appear at all, belong to their owners.

Release: `tools/release/` (see `release.conf`); a tag `oscairn-vX.Y.Z` triggers `.github/workflows/release.yml`.
