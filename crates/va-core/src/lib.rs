// SPDX-License-Identifier: AGPL-3.0-or-later
//! The DSP core: no plugin API, OS, threads, files or heap (docs/design.md). The caller owns the
//! [`engine::Core`]'s memory.
//!
//! A sound is a [`patch::Patch`]: the reference analog model's own parameters in their raw units
//! (`core/params.inc`). [`compile::compile`] applies the reference's measured laws to them (laws.rs,
//! docs/coverage.md) on the main thread; [`patch::not_covered`] reports what they do not cover.
//! The [`engine::Core`] renders the compiled sounds on the audio thread.
#![no_std]
#![recursion_limit = "256"]
#[cfg(feature = "std")]
extern crate std;

pub mod chorus;
pub mod compile;
#[allow(dead_code)] // (every measured table is kept, also those the laws take in another form)
mod data {
    pub(crate) mod curves;
    pub(crate) mod filters;
    pub(crate) mod folder;
    pub(crate) mod laws;
}
pub mod engine;
mod kernel;
pub mod laws;
pub mod params;
pub mod patch;
pub mod sound;
pub mod tables;

pub(crate) use va_dsp::math;
pub(crate) use va_dsp::rng::{unit_rand, xorshift};
pub(crate) use va_dsp::simd;

/// The vector back end, and the voices it runs a lane.
pub use va_dsp::simd::{IMPL, W};
