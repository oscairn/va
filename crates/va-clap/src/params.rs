// SPDX-License-Identifier: AGPL-3.0-or-later
//! The parameters, per sound (docs/parameters.md). Their ids are their places in [`PARAMS`], and never change.
use va_core::engine::MAX_VOICES;
use va_core::params::id as raw;
use va_core::sound::dest;

/// The shell's own values come first (a state's value list), then the destinations, the foot controls and what was added since.
/// Level: linear, 1 = the patch's own level. Polyphony: the most engine voices the sound may keep.
pub const LEVEL: usize = 0;
pub const PAN: usize = 1;
pub const POLYPHONY: usize = 2;
/// The part's knobs 1-8 (raw 0..1023 as 0..1): the controller boxes they drive follow. A sound starts at its patch's own values.
pub const KNOB1: usize = 3;
pub const KNOBS: usize = 8;
/// The part's ribbon and switches 1-2 as controller box sources (0..1 as a 7-bit controller's 0..127).
pub const RIBBON: usize = 11;
pub const SWITCH1: usize = 12;
pub const SWITCH2: usize = 13;
/// The parameters before this one are saved in a state's value list.
pub const STATE_COUNT: usize = 14;
/// Foot controller 2 and the foot switch, as the ribbon (a host passes neither's MIDI controller); performance controllers, not saved.
pub const FOOT2: usize = 38;
pub const FOOT_SWITCH: usize = 39;
pub const WAVE1: usize = 40;
const WAVE3: usize = 42;
/// The output port the sound plays on (0 main, n sound bus n), saved after its raw patch.
pub const BUS: usize = 44;
pub const MONO: usize = 50;
/// The sound's model (docs/models.md), saved after its output bus.
pub const MODEL: usize = 67;
/// The part's offsets (what a scene stores of them), saved in the sound's raw parameters.
pub const PART_CUTOFF: usize = 79;
pub const PART_RELEASE: usize = 85;
/// The part's motion sequence lanes 1-4 as controller box sources, as the host computes them; not saved.
pub const MOTION1: usize = 86;
pub const MOTION4: usize = 89;
/// The envelope followers of the parts 1-16 as controller box sources, as the host computes them; not saved.
pub const FOLLOWER1: usize = 110;
pub const FOLLOWER16: usize = 125;
pub const COUNT: usize = 127;

pub struct Param {
    pub name: &'static str,
    /// Its name in a patch text, if it has one.
    pub key: &'static str,
    pub min: f64,
    pub max: f64,
    pub def: f64,
    pub stepped: bool,
    /// The controller box destination it is, in the patch's raw units: a value event sets it, a modulation adds raw steps with its boxes.
    pub dest: Option<usize>,
    /// The raw patch parameter it stands for, and is saved in; a destination without one starts at 0.
    pub raw: Option<usize>,
    /// The raw parameter's value at 0.
    pub raw_zero: i32,
}

const fn own(name: &'static str, key: &'static str, min: f64, max: f64, def: f64) -> Param {
    Param {
        name,
        key,
        min,
        max,
        def,
        stepped: false,
        dest: None,
        raw: None,
        raw_zero: 0,
    }
}
const fn dest(dest: usize, name: &'static str, min: i32, max: i32, def: i32, raw: usize) -> Param {
    let raw = if raw == NONE { None } else { Some(raw) };
    Param {
        name,
        key: "",
        min: min as f64,
        max: max as f64,
        def: def as f64,
        stepped: false,
        dest: Some(dest),
        raw,
        raw_zero: 0,
    }
}
/// A part offset: -64..63 about its raw parameter's neutral 64.
const fn offset(name: &'static str, raw: usize) -> Param {
    Param {
        raw: Some(raw),
        raw_zero: 64,
        ..stepped(own(name, "", -64.0, 63.0, 0.0))
    }
}
const fn stepped(p: Param) -> Param {
    Param { stepped: true, ..p }
}
/// No raw parameter.
const NONE: usize = usize::MAX;
/// The model's default knob value.
const KNOB: f64 = 512.0 / 1023.0;
const VOICES: f64 = MAX_VOICES as f64;

#[rustfmt::skip]
pub static PARAMS: [Param; COUNT] = [
    own("Level", "level", 0.0, 1.0, 1.0),
    own("Pan", "pan", -1.0, 1.0, 0.0),
    stepped(own("Polyphony Limit", "polyphony", 1.0, VOICES, VOICES)),
    own("Knob 1", "knob1", 0.0, 1.0, KNOB),
    own("Knob 2", "knob2", 0.0, 1.0, KNOB),
    own("Knob 3", "knob3", 0.0, 1.0, KNOB),
    own("Knob 4", "knob4", 0.0, 1.0, KNOB),
    own("Knob 5", "knob5", 0.0, 1.0, KNOB),
    own("Knob 6", "knob6", 0.0, 1.0, KNOB),
    own("Knob 7", "knob7", 0.0, 1.0, KNOB),
    own("Knob 8", "knob8", 0.0, 1.0, KNOB),
    own("Ribbon", "ribbon", 0.0, 1.0, 0.0),
    stepped(own("Switch 1", "switch1", 0.0, 1.0, 0.0)),
    stepped(own("Switch 2", "switch2", 0.0, 1.0, 0.0)),
    dest(dest::PITCH_DEPTH1, "Osc 1 Pitch LFO Depth", 0, 494, 247, raw::Osc1OscillatorPitchLFODepth),
    dest(dest::PITCH_DEPTH2, "Osc 2 Pitch LFO Depth", 0, 494, 247, raw::Osc2OscillatorPitchLFODepth),
    dest(dest::OSC_LEVEL1, "Osc 1 Level", 0, 511, 511, raw::Osc1OscillatorOutLevel),
    dest(dest::OSC_LEVEL2, "Osc 2 Level", 0, 511, 0, raw::Osc2OscillatorOutLevel),
    dest(dest::CUTOFF, "Cutoff", 0, 1023, 1023, raw::Filter1FilterCutoff),
    dest(dest::FEG_DEPTH, "Filter EG Depth", 64, 448, 256, raw::Filter1FilterCutoffEGDepth),
    dest(dest::RESO, "Resonance", 0, 255, 0, raw::Filter1FilterResonance),
    dest(dest::FEG_ATTACK, "Filter EG Attack", 0, 255, 0, raw::FilterCutoffEGAttackTime),
    dest(dest::FEG_DECAY, "Filter EG Decay", 0, 255, 160, raw::FilterCutoffEGDecayTime),
    dest(dest::FEG_RELEASE, "Filter EG Release", 0, 255, 160, raw::FilterCutoffEGReleaseTime),
    dest(dest::AMP_ATTACK, "Amp EG Attack", 0, 255, 0, raw::AmplitudeEGAttackTime),
    dest(dest::AMP_DECAY, "Amp EG Decay", 0, 255, 115, raw::AmplitudeEGDecayTime),
    dest(dest::AMP_RELEASE, "Amp EG Release", 0, 255, 160, raw::AmplitudeEGReleaseTime),
    dest(dest::PITCH_DEPTH3, "Osc 3 Pitch LFO Depth", 0, 494, 247, raw::Osc3OscillatorPitchLFODepth),
    dest(dest::CUTOFF2, "Filter 2 Cutoff", 0, 1023, 0, raw::Filter2FilterCutoff),
    dest(dest::FEG_DEPTH2, "Filter 2 EG Depth", 64, 448, 256, raw::Filter2FilterCutoffEGDepth),
    dest(dest::RESO2, "Filter 2 Resonance", 0, 255, 0, raw::Filter2FilterResonance),
    dest(dest::PW1, "Osc 1 Pulse Width", 0, 255, 128, raw::Osc1OscillatorPulseWidth),
    dest(dest::PW2, "Osc 2 Pulse Width", 0, 255, 128, raw::Osc2OscillatorPulseWidth),
    dest(dest::LFO_CUT_DEPTH, "Filter LFO Depth", 64, 448, 256, raw::Filter1FilterCutoffLFODepth),
    dest(dest::LFO_SPEED, "Pitch LFO Speed", 0, 415, 208, raw::PitchLFOSpeed),
    dest(dest::FREQ1, "Osc 1 Frequency (cents)", -3600, 3600, 0, NONE),
    dest(dest::FREQ2, "Osc 2 Frequency (cents)", -3600, 3600, 0, NONE),
    dest(dest::FREQ3, "Osc 3 Frequency (cents)", -3600, 3600, 0, NONE),
    own("Foot Controller 2", "", 0.0, 1.0, 1.0),
    stepped(own("Foot Switch", "", 0.0, 1.0, 0.0)),
    stepped(dest(dest::WAVE1, "Osc 1 Wave", 0, 4, 0, raw::Osc1OscillatorWave)),
    stepped(dest(dest::WAVE2, "Osc 2 Wave", 0, 4, 0, raw::Osc2OscillatorWave)),
    stepped(dest(dest::WAVE3, "Osc 3 Wave", 0, 4, 0, raw::Osc3OscillatorWave)),
    dest(dest::PORTA, "Portamento Time", 0, 127, 64, raw::PartPortamentoTime),
    stepped(own("Output Bus", "bus", 0.0, 8.0, 0.0)),
    dest(dest::PITCH, "Pitch (cents)", -8192, 8192, 0, NONE),
    dest(dest::LFO_ALL, "LFO Speed (all)", -415, 415, 0, NONE),
    dest(dest::AMP_LFO, "Amp LFO Depth", 1, 255, 128, raw::AmplitudeLevelLFODepth),
    stepped(dest(dest::UNI_DET, "Unison Detune", 0, 15, 0, raw::UnisonDetune)),
    stepped(dest(dest::UNI_SPREAD, "Unison Spread", 0, 15, 0, raw::UnisonSpread)),
    stepped(dest(dest::MONO, "Mono/Poly", 0, 1, 1, raw::PartMonoPolyMode)),
    dest(dest::PAN, "Balance", -64, 64, 0, NONE),
    dest(dest::SYNC1, "Osc 1 Sync Pitch", 0, 192, 0, raw::Osc1OscillatorSelfSyncPitch),
    dest(dest::SYNC2, "Osc 2 Sync Pitch", 0, 192, 0, raw::Osc2OscillatorSelfSyncPitch),
    dest(dest::SYNC3, "Osc 3 Sync Pitch", 0, 192, 0, raw::Osc3OscillatorSelfSyncPitch),
    dest(dest::SYNC_EG1, "Osc 1 Sync EG Depth", 64, 448, 256, raw::Osc1OscillatorSelfSyncEGDepth),
    dest(dest::SYNC_EG2, "Osc 2 Sync EG Depth", 64, 448, 256, raw::Osc2OscillatorSelfSyncEGDepth),
    dest(dest::SYNC_EG3, "Osc 3 Sync EG Depth", 64, 448, 256, raw::Osc3OscillatorSelfSyncEGDepth),
    dest(dest::SYNC_LFO1, "Osc 1 Sync LFO Depth", 64, 448, 256, raw::Osc1OscillatorSelfSyncLFODepth),
    dest(dest::SYNC_LFO2, "Osc 2 Sync LFO Depth", 64, 448, 256, raw::Osc2OscillatorSelfSyncLFODepth),
    dest(dest::SYNC_LFO3, "Osc 3 Sync LFO Depth", 64, 448, 256, raw::Osc3OscillatorSelfSyncLFODepth),
    dest(dest::FM1, "Osc 1 FM Level", 0, 255, 0, raw::Osc1OscillatorFMLevel),
    dest(dest::FM2, "Osc 2 FM Level", 0, 255, 0, raw::Osc2OscillatorFMLevel),
    dest(dest::NOISE, "Noise Level", 0, 511, 0, raw::NoiseGeneratorOutLevel),
    dest(dest::NOISE_TONE, "Noise Tone", 0, 127, 64, raw::NoiseGeneratorTone),
    dest(dest::RING1, "Osc 1 Ring Level", 0, 255, 0, raw::Osc1OscillatorRingLevel),
    dest(dest::RING2, "Osc 2 Ring Level", 0, 255, 0, raw::Osc2OscillatorRingLevel),
    stepped(own("Model", "model", 0.0, (crate::model::MAX_MODELS - 1) as f64, 0.0)),
    dest(dest::SHAPER1, "Osc 1 Wave Shaper", 0, 255, 0, raw::Osc1OscillatorWaveShaper),
    dest(dest::SHAPER2, "Osc 2 Wave Shaper", 0, 255, 0, raw::Osc2OscillatorWaveShaper),
    dest(dest::SHAPER3, "Osc 3 Wave Shaper", 0, 255, 0, raw::Osc3OscillatorWaveShaper),
    dest(dest::SAT1, "Filter 1 Saturator Drive", 0, 80, 0, raw::Filter1FilterSaturatorDrive),
    dest(dest::SAT2, "Filter 2 Saturator Drive", 0, 80, 0, raw::Filter2FilterSaturatorDrive),
    dest(dest::PW_LFO1, "Osc 1 Pulse Width LFO Depth", 1, 255, 128, raw::Osc1OscillatorPulseWidthLFODepth),
    dest(dest::PW_LFO2, "Osc 2 Pulse Width LFO Depth", 1, 255, 128, raw::Osc2OscillatorPulseWidthLFODepth),
    dest(dest::OSC_LEVEL3, "Osc 3 Level", 0, 511, 511, raw::Osc3OscillatorOutLevel),
    dest(dest::PW3, "Osc 3 Pulse Width", 0, 255, 128, raw::Osc3OscillatorPulseWidth),
    dest(dest::LFO_CUT_DEPTH2, "Filter 2 LFO Depth", 64, 448, 256, raw::Filter2FilterCutoffLFODepth),
    dest(dest::PW_LFO3, "Osc 3 Pulse Width LFO Depth", 1, 255, 128, raw::Osc3OscillatorPulseWidthLFODepth),
    offset("Part Cutoff", raw::PartFilterCutoffFrequency),
    offset("Part Resonance", raw::PartFilterResonanceWidth),
    offset("Part Filter EG Depth", raw::PartFEGDepth),
    offset("Part Amp EG Attack", raw::PartAEGAttackTime),
    offset("Part Amp EG Decay", raw::PartAEGDecayTime),
    offset("Part Amp EG Sustain", raw::PartAEGSustainLevel),
    offset("Part Amp EG Release", raw::PartAEGReleaseTime),
    own("Motion Lane 1", "", 0.0, 1.0, 0.0),
    own("Motion Lane 2", "", 0.0, 1.0, 0.0),
    own("Motion Lane 3", "", 0.0, 1.0, 0.0),
    own("Motion Lane 4", "", 0.0, 1.0, 0.0),
    dest(dest::PEG_ATTACK, "Pitch EG Attack", 0, 255, 0, raw::PitchEGAttackTime),
    dest(dest::PEG_RELEASE, "Pitch EG Release", 0, 255, 115, raw::PitchEGReleaseTime),
    dest(dest::PW_EG1, "Osc 1 Pulse Width EG Depth", 1, 255, 128, raw::Osc1OscillatorPulseWidthEGDepth),
    dest(dest::PW_EG2, "Osc 2 Pulse Width EG Depth", 1, 255, 128, raw::Osc2OscillatorPulseWidthEGDepth),
    dest(dest::PW_EG3, "Osc 3 Pulse Width EG Depth", 1, 255, 128, raw::Osc3OscillatorPulseWidthEGDepth),
    dest(dest::SHAPER_EG1, "Osc 1 Wave Shaper EG Depth", 1, 255, 128, raw::Osc1OscillatorWaveShaperEGDepth),
    dest(dest::SHAPER_EG2, "Osc 2 Wave Shaper EG Depth", 1, 255, 128, raw::Osc2OscillatorWaveShaperEGDepth),
    dest(dest::SHAPER_EG3, "Osc 3 Wave Shaper EG Depth", 1, 255, 128, raw::Osc3OscillatorWaveShaperEGDepth),
    dest(dest::SHAPER_LFO1, "Osc 1 Wave Shaper LFO Depth", 1, 255, 128, raw::Osc1OscillatorWaveShaperLFODepth),
    dest(dest::SHAPER_LFO2, "Osc 2 Wave Shaper LFO Depth", 1, 255, 128, raw::Osc2OscillatorWaveShaperLFODepth),
    dest(dest::SHAPER_LFO3, "Osc 3 Wave Shaper LFO Depth", 1, 255, 128, raw::Osc3OscillatorWaveShaperLFODepth),
    dest(dest::FOLD, "Wave Folder", 0, 255, 0, raw::ModifierWaveFolder),
    dest(dest::FOLD_EG, "Wave Folder EG Depth", 1, 255, 128, raw::ModifierWaveFolderEGDepth),
    dest(dest::FOLD_LFO, "Wave Folder LFO Depth", 1, 255, 128, raw::ModifierWaveFolderLFODepth),
    dest(dest::FOLD_TEXTURE, "Wave Folder Texture", 0, 255, 128, raw::ModifierWaveFolderTexture),
    dest(dest::MOD_LFO_SPEED, "Modifier LFO Speed", 0, 415, 208, raw::ModifierLFOSpeed),
    dest(dest::PLFO_SPEED, "Part LFO Speed", 0, 63, 32, raw::PartLfoLFOSpeed),
    dest(dest::PLFO_DEPTH1, "Part LFO Depth 1", 0, 127, 0, raw::PartLfoLFODepth1),
    dest(dest::PLFO_DEPTH2, "Part LFO Depth 2", 0, 127, 0, raw::PartLfoLFODepth2),
    dest(dest::PLFO_DEPTH3, "Part LFO Depth 3", 0, 127, 0, raw::PartLfoLFODepth3),
    own("Envelope Follower 1", "", 0.0, 1.0, 0.0),
    own("Envelope Follower 2", "", 0.0, 1.0, 0.0),
    own("Envelope Follower 3", "", 0.0, 1.0, 0.0),
    own("Envelope Follower 4", "", 0.0, 1.0, 0.0),
    own("Envelope Follower 5", "", 0.0, 1.0, 0.0),
    own("Envelope Follower 6", "", 0.0, 1.0, 0.0),
    own("Envelope Follower 7", "", 0.0, 1.0, 0.0),
    own("Envelope Follower 8", "", 0.0, 1.0, 0.0),
    own("Envelope Follower 9", "", 0.0, 1.0, 0.0),
    own("Envelope Follower 10", "", 0.0, 1.0, 0.0),
    own("Envelope Follower 11", "", 0.0, 1.0, 0.0),
    own("Envelope Follower 12", "", 0.0, 1.0, 0.0),
    own("Envelope Follower 13", "", 0.0, 1.0, 0.0),
    own("Envelope Follower 14", "", 0.0, 1.0, 0.0),
    own("Envelope Follower 15", "", 0.0, 1.0, 0.0),
    own("Envelope Follower 16", "", 0.0, 1.0, 0.0),
    dest(dest::MEG_RELEASE, "Modifier EG Release", 0, 255, 160, raw::ModifierEGReleaseTime),
];

/// The names of a stepped parameter's values, where they are choices: a host's list shows names, not 0..4.
pub fn choices(id: usize) -> &'static [&'static str] {
    match id {
        WAVE1..=WAVE3 => &["Saw", "Saw 2", "Square", "Triangle", "Sine"],
        SWITCH1 | SWITCH2 | FOOT_SWITCH => &["Off", "On"],
        MONO => &["Mono", "Poly"],
        BUS => &[
            "Main", "Bus 1", "Bus 2", "Bus 3", "Bus 4", "Bus 5", "Bus 6", "Bus 7", "Bus 8",
        ],
        _ => &[],
    }
}

/// A value's text (every parameter's but the model's).
pub fn text(id: usize, value: f64) -> String {
    let p = &PARAMS[id];
    let choice = usize::try_from(value.round() as i64).ok().filter(|_| value.is_finite());
    match choice.and_then(|k| choices(id).get(k)) {
        Some(name) => (*name).into(),
        None if p.stepped || p.dest.is_some() => format!("{value:.0}"),
        None => format!("{value:.3}"),
    }
}

/// A text's value: a choice's name, or the number it starts with ("440 Hz").
pub fn value(id: usize, text: &str) -> Option<f64> {
    if let Some(k) = choices(id).iter().position(|name| name.eq_ignore_ascii_case(text)) {
        return Some(k as f64);
    }
    let text = text.trim_start();
    let numeric = |c: char| c.is_ascii_digit() || matches!(c, '+' | '-' | '.' | 'e' | 'E');
    let end = text.find(|c| !numeric(c)).unwrap_or(text.len());
    // (the longest start that is a number: "3e" is 3, "5-7" is 5)
    (1..=end)
        .rev()
        .find_map(|end| text[..end].parse::<f64>().ok())
        .filter(|x| x.is_finite())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn every_destination_is_one_parameter() {
        for d in 0..va_core::sound::DESTS {
            assert_eq!(
                PARAMS.iter().filter(|p| p.dest == Some(d)).count(),
                1,
                "destination {d}"
            );
        }
    }

    #[test]
    fn the_named_ids_are_theirs() {
        let named = [
            (LEVEL, "Level"),
            (KNOB1 + KNOBS - 1, "Knob 8"),
            (RIBBON, "Ribbon"),
            (SWITCH2, "Switch 2"),
        ];
        let later = [
            (FOOT2, "Foot Controller 2"),
            (WAVE3, "Osc 3 Wave"),
            (BUS, "Output Bus"),
            (MONO, "Mono/Poly"),
            (PART_CUTOFF, "Part Cutoff"),
            (PART_RELEASE, "Part Amp EG Release"),
            (MOTION1, "Motion Lane 1"),
            (MOTION4, "Motion Lane 4"),
            (FOLLOWER1, "Envelope Follower 1"),
            (FOLLOWER16, "Envelope Follower 16"),
        ];
        for (id, name) in named
            .into_iter()
            .chain(later)
            .chain([(FOOT_SWITCH, "Foot Switch"), (MODEL, "Model")])
        {
            assert_eq!(PARAMS[id].name, name);
        }
    }

    #[test]
    fn texts_and_values() {
        assert_eq!(text(LEVEL, 0.5), "0.500");
        assert_eq!(text(18, 511.6), "512");
        assert_eq!(text(WAVE1, 2.0), "Square");
        assert_eq!(value(WAVE1, "square"), Some(2.0));
        assert_eq!(value(18, " 440 Hz"), Some(440.0));
        assert_eq!(value(18, "-1.5e1x"), Some(-15.0));
        assert_eq!(value(18, "3e"), Some(3.0));
        assert_eq!(value(18, "none"), None);
    }
}
