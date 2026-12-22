// SPDX-License-Identifier: AGPL-3.0-or-later
//! The reference analog model's parameters in their raw units, generated from `core/params.inc` (build.rs).

pub struct ParamDef {
    pub id: &'static str,
    pub name: &'static str,
    pub lo: i16,
    pub hi: i16,
    pub def: i16,
}

include!(concat!(env!("OUT_DIR"), "/param_defs.rs"));

/// Each parameter's index, by its id.
#[allow(non_upper_case_globals)]
pub mod id {
    include!(concat!(env!("OUT_DIR"), "/param_ids.rs"));
}

// An oscillator's, filter's, box's or key controller set's parameters are laid out alike: an offset from the first's.
pub(crate) const OSC_STRIDE: usize = id::Osc2OscillatorWave - id::Osc1OscillatorWave;
pub(crate) const FILTER_STRIDE: usize = id::Filter2FilterType - id::Filter1FilterType;

pub fn find(id: &str) -> Option<usize> {
    PARAM_DEFS.iter().position(|d| d.id == id)
}
