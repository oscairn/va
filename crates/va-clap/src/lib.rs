// SPDX-License-Identifier: AGPL-3.0-or-later
//! The CLAP shell of the virtual analog engine: the plugin `org.oscairn.va` (docs/design.md). `ffi` is the C side, `shell` the main
//! thread's work, `audio` the audio thread's, and `shared` what the two pass each other. The audio thread never allocates, locks,
//! logs or waits.
mod audio;
mod budget;
mod ffi;
mod json;
pub mod model;
pub mod params;
mod shared;
mod shell;
pub mod sound;

pub use ffi::{clap_entry, PLUGIN_ID, PLUGIN_NAME};
