# Credits and source provenance

Oscairn VA is licensed under the GNU Affero General Public License v3.0 or later (`LICENSE`). It builds on
the work below; vendored source is listed with its licence and pinned provenance. Existing copyright and
license notices in individual files remain authoritative.

## Vendored source

- **Oscairn plugin SDK** (`third_party/oscairn-clap/`, a submodule; the plugin links its Rust bindings
  `rust/oscairn-clap-sys/`, the tests use its C headers): the Oscairn contributors (the copyright holders named in its
  licence). MIT license, `third_party/oscairn-clap/LICENSE`. `tests/include/oscairn-clap/assets.h` is a newer copy of one of
  its headers.
- **CLAP API headers** (`third_party/oscairn-clap/rust/clap-headers/`, in the same submodule; tests only): the CLAP
  contributors. MIT license, `LICENSE` beside them.

## Crates

- **clap-sys** 0.5.0 (CLAP's types in Rust): its authors. MIT or Apache-2.0; taken under the
  [MIT license](third_party/clap-sys/LICENSE-MIT).

## Laws and data

The DSP core's laws were fitted to our own recordings of a reference instrument's audio output, and its knot
tables were written by us from those fits (`docs/design.md`). `core/params.inc` reproduces the reference
model's published parameter interface (names, raw ranges, defaults) so that patches carry its raw values.
