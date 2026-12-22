# Oscairn VA

Oscairn VA (`org.oscairn.va`) is a virtual analog synthesizer for classic and modern analog-style leads, basses, pads, brass, and percussion.

## What it does

Oscairn VA is built for expressive subtractive synthesis on stage and in the studio:

- **Punchy basses and leads** — three oscillators with unison layering, hard sync, frequency modulation, and portamento glide.
- **Warm pads, strings, and brass** — dual resonant filters with smooth envelope and LFO movement.
- **Percussive and textured sounds** — built-in noise generator, wave shaping, and flexible modulation routing for plucks, risers, and effects.

## How it works

Every voice runs a dedicated analog-style signal path evaluated with sample-accurate note starts and smooth control-rate parameter ramping:

1. **Three oscillators + noise** — classic analog waveforms with pitch modulation, oscillator sync, FM, and unison voicing (up to 4 voices per note).
2. **Dual filters** — two resonant filter stages supporting low-pass and high-pass topologies, with key follow, velocity sensitivity, and a dedicated filter envelope.
3. **Envelopes** — shaped amplitude and filter envelopes for snappy percussive attacks or long, evolving swells.
4. **Modulation & real-time control** — voice and common LFOs, portamento, controller modulation boxes, and eight assignable performance knobs alongside standard MIDI expression controls.

## Models & customization

Oscairn VA ships with the built-in **Oscairn** model (`org.oscairn.va.oscairn`), ready to play immediately with no extra downloads.

Additional hardware-voicing models can be installed as RFC 0052 model packages (stored under `Items/org.oscairn.va.model/`), or authored as plain JSON files. A model adjusts instrument-level character such as oscillator high-pass filtering and output polarity without modifying your patches.

## Further reading

- [Parameters reference](parameters.md) — real-time CLAP parameters and assignable controls.
- [Models](models.md) — how VA models work and how to install or create custom models.
- [Repository README](../README.md) — building from source and developer documentation.
