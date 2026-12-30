// SPDX-License-Identifier: AGPL-3.0-or-later
//! Plain data of the core: a sound with its laws applied ([`Sound`]), a model's numbers
//! ([`ModelParams`]) and one sound's voices as structure of arrays ([`Pool`]). `repr(C)` where the
//! core's C++ tests read the fields (tests/core).
use crate::chorus::ChorusParams;
use crate::engine::MAX_VOICES;
use crate::kernel::Kernel;
use crate::laws::one_pole;
use crate::patch::PlanDesc;

/// At most this many frames between two control steps.
pub const SUB: usize = 16;
/// The largest |sample| of any band-limited table (tests/core checks it).
pub const TAB_PEAK: f32 = 1.281;
/// The sine table's peak (2 / pi x 1.832, tables.rs): a ring modulator's unit.
pub const SINE_PEAK: f32 = 1.16628;

/// One envelope's laws, per frame at the prepared rate. A segment moves toward its target as
/// level = target + (level - target) * 2^(l * frames).
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Env {
    /// Attack, decay, release (log2 of the per-frame coefficient, negative).
    pub la: f32,
    pub ld: f32,
    pub lr: f32,
    /// Release from below the threshold (slower).
    pub lr_low: f32,
    /// Linear 0..1.
    pub sustain: f32,
    /// Release target below zero, as a fraction of the level at note-off.
    pub end_high: f32,
    pub end_low: f32,
    /// The level at note-off that separates the two release laws.
    pub threshold: f32,
}

/// The LFOs run at control rate, a step at most 1/`LFO_STEPS` cycle: a sound whose LFO is faster than that over 16 frames (172 Hz
/// at 44.1 kHz, about speed 340) takes shorter control steps (engine.rs `step_frames`), down to one frame, which bounds the rate.
/// Faster, the per-step values would alias and a resonant filter swept by them gain without bound.
pub const LFO_STEPS: f32 = 16.0;
pub const LFO_MAX_RATE: f32 = 1.0 / LFO_STEPS;
/// The corner of the one-pole smoother on the LFOs' output (Hz), run while an audio-rate LFO shortens the control steps (`Ctl::lfo_smooth`).
pub const LFO_SMOOTH_HZ: f64 = 1020.0;

/// One LFO's laws (pitch, filter cutoff or amplitude): per frame at the prepared rate.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Lfo {
    /// Cycles per frame.
    pub rate: f32,
    /// 0 saw (rising from 0), 1 square (+1 first), 2 triangle, 3 sine, 4 random (held a cycle).
    pub wave: u8,
    /// Key-on reset: the cycle starts at `phase0` on each note.
    pub reset: bool,
    pub phase0: f32,
    /// Frames from the note-on before the LFO sounds (it runs during the delay).
    pub delay: f32,
    /// 1 / fade-in frames; the fade-in level is 1 - (1 - u)^2, u = 0..1.
    pub fade_rate: f32,
}

impl Default for Lfo {
    fn default() -> Lfo {
        Lfo {
            rate: 0.0,
            wave: 0,
            reset: false,
            phase0: 0.0,
            delay: 0.0,
            fade_rate: 1e30,
        }
    }
}

/// Controller box destinations the core moves (an oscillator's own destination is one entry per oscillator),
/// indices of [`crate::laws::DEST_DEFS`]. `FREQ*`, `PITCH`: cents, no patch parameter.
pub mod dest {
    macro_rules! count_up {
        ($($n:ident)*) => { count_up!(@ 0usize; $($n)*); };
        (@ $i:expr; $n:ident $($r:ident)*) => { pub const $n: usize = $i; count_up!(@ $i + 1; $($r)*); };
        (@ $i:expr;) => {};
    }
    pub(crate) use count_up;
    count_up! {
        PITCH_DEPTH1 PITCH_DEPTH2 OSC_LEVEL1 OSC_LEVEL2 CUTOFF FEG_DEPTH RESO FEG_ATTACK FEG_DECAY
        FEG_RELEASE AMP_ATTACK AMP_DECAY AMP_RELEASE PITCH_DEPTH3 CUTOFF2 FEG_DEPTH2 RESO2
        PW1 PW2 LFO_CUT_DEPTH LFO_SPEED FREQ1 FREQ2 FREQ3 PORTA PITCH LFO_ALL AMP_LFO UNI_DET UNI_SPREAD PAN
        WAVE1 WAVE2 WAVE3 MONO SYNC1 SYNC2 SYNC3 SYNC_EG1 SYNC_EG2 SYNC_EG3 SYNC_LFO1 SYNC_LFO2 SYNC_LFO3
        FM1 FM2 NOISE NOISE_TONE RING1 RING2 SHAPER1 SHAPER2 SHAPER3 SAT1 SAT2 PW_LFO1 PW_LFO2 OSC_LEVEL3
        PW3 LFO_CUT_DEPTH2 PW_LFO3 PEG_ATTACK PEG_RELEASE PW_EG1 PW_EG2 PW_EG3 SHAPER_EG1 SHAPER_EG2 SHAPER_EG3
        SHAPER_LFO1 SHAPER_LFO2 SHAPER_LFO3 FOLD FOLD_EG FOLD_LFO FOLD_TEXTURE MOD_LFO_SPEED PLFO_SPEED PLFO_DEPTH1 PLFO_DEPTH2
        PLFO_DEPTH3 MEG_RELEASE COUNT
    }
    /// Oscillator `n`'s out level, pitch LFO depth and pulse width.
    pub const OSC_LEVEL: [usize; 3] = [OSC_LEVEL1, OSC_LEVEL2, OSC_LEVEL3];
    pub const PITCH_DEPTH: [usize; 3] = [PITCH_DEPTH1, PITCH_DEPTH2, PITCH_DEPTH3];
    pub const PW: [usize; 3] = [PW1, PW2, PW3];
    pub const PW_LFO: [usize; 3] = [PW_LFO1, PW_LFO2, PW_LFO3];
    /// Filter `f`'s.
    pub const CUTOFFS: [usize; 2] = [CUTOFF, CUTOFF2];
    pub const FEG_DEPTHS: [usize; 2] = [FEG_DEPTH, FEG_DEPTH2];
    pub const RESOS: [usize; 2] = [RESO, RESO2];
    pub const LFO_CUT_DEPTHS: [usize; 2] = [LFO_CUT_DEPTH, LFO_CUT_DEPTH2];
    /// Those the part's cutoff and resonance offsets move (filter 1's only: filter 2 stays, va-gaps-2026-12-23).
    pub const OFFSET: [usize; 2] = [CUTOFF, RESO];
}
pub const DESTS: usize = dest::COUNT;

/// Box sources: the reference's numbers 0-37 (0 pitch bend, 1 mod wheel, 2 aftertouch, 3-4 foot controllers, 5 foot switch,
/// 6 ribbon, 7 breath, 8-15 knobs 1-8, 16-17 switches 1-2, 18-21 motion sequence lanes 1-4,
/// 22-37 envelope followers 1-16); a channel keeps `SOURCES` values.
pub const SOURCES: usize = 38;

/// The reference's destination numbers the core takes.
pub mod refdest {
    pub const PORTA: i32 = 52;
    pub const MONO: i32 = 53;
    pub const PITCH: i32 = 54;
    pub const PLFO_SPEED: i32 = 56;
    /// The part LFO's depth 1 (57), 2 and 3.
    pub const PLFO_DEPTH: i32 = 57;
    pub const PAN: i32 = 118;
    pub const LFO_ALL: i32 = 119;
    pub const WAVE: i32 = 122;
    pub const FREQ: i32 = 123;
    pub const PITCH_DEPTH: i32 = 124;
    pub const PEG_ATTACK: i32 = 120;
    pub const PEG_RELEASE: i32 = 121;
    pub const PW: i32 = 125;
    pub const PW_EG: i32 = 126;
    pub const PW_LFO: i32 = 127;
    pub const SYNC: i32 = 128;
    pub const SYNC_EG: i32 = 129;
    pub const SYNC_LFO: i32 = 130;
    pub const SHAPER: i32 = 131;
    pub const SHAPER_EG: i32 = 132;
    pub const SHAPER_LFO: i32 = 133;
    pub const FM: i32 = 134;
    pub const RING: i32 = 135;
    pub const OSC_LEVEL: i32 = 136;
    pub const NOISE_TONE: i32 = 137;
    pub const NOISE: i32 = 138;
    pub const FEG_ATTACK: i32 = 139;
    pub const FEG_DECAY: i32 = 140;
    pub const FEG_RELEASE: i32 = 141;
    pub const CUTOFF: i32 = 142;
    pub const FEG_DEPTH: i32 = 143;
    pub const LFO_CUT_DEPTH: i32 = 144;
    pub const RESO: i32 = 145;
    pub const SAT: i32 = 146;
    pub const AMP_ATTACK: i32 = 147;
    pub const AMP_DECAY: i32 = 148;
    pub const AMP_RELEASE: i32 = 149;
    pub const AMP_LFO: i32 = 150;
    pub const UNI_DET: i32 = 375;
    pub const UNI_SPREAD: i32 = 376;
    pub const PITCH_LFO_SPEED: i32 = 401;
    pub const MOD_LFO_SPEED: i32 = 403;
    pub const FOLD: i32 = 406;
    pub const FOLD_EG: i32 = 407;
    pub const FOLD_LFO: i32 = 408;
    pub const FOLD_TEXTURE: i32 = 409;
    pub const MEG_RELEASE: i32 = 413;
}

/// A model's numbers (docs/models.md). The defaults are the built-in model's.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct ModelParams {
    /// 0..500 Hz (0: off, the built-in model).
    pub osc_highpass_hz: f32,
    pub output_invert: bool,
    /// -24..12 dB. The default: one held saw at key 60, out level 511, filters thru, amplitude level 511 (va-round5 V1).
    pub calibration_db: f64,
    /// 0..4 linear. The default: tone 64, level 511 -2.68 dB RMS under the sine at 511 (va-units-2026-12-14).
    pub noise_gain: f32,
    /// 0.1..30 s
    pub drift_period: f64,
    /// 0..1
    pub release_threshold: f64,
    /// 0.1..2
    pub low_release_rate: f64,
    pub key_follow_semis: [f32; 6],
    pub drift_mean: [f32; 6],
    pub drift_static_sd: [f32; 6],
    pub drift_amp: [f32; 6],
    pub drift_cut: [f32; 6],
    /// 0..80 raw saturator drive steps added to active filters at compile time (0: off).
    pub filter_drive_offset: f32,
    /// 0.25..2.0 multiplier on filter resonance response (1.0: neutral).
    pub filter_res_scale: f32,
    /// -24..24 semitones static filter cutoff offset (0.0: neutral).
    pub filter_cutoff_offset_semis: f32,
    /// 0.1..4.0 multiplier on envelope attack time constants (1.0: neutral).
    pub env_attack_scale: f64,
    /// 0.1..4.0 multiplier on envelope decay time constants (1.0: neutral).
    pub env_decay_scale: f64,
    /// 0..1 stereo BBD chorus wet mix (0.0: off).
    pub chorus_mix: f32,
    /// 0.05..10 Hz stereo BBD chorus triangle LFO rate.
    pub chorus_rate_hz: f32,
    /// 0..8 ms stereo BBD chorus modulation depth.
    pub chorus_depth_ms: f32,
    /// 500..20000 Hz stereo BBD chorus wet-path low-pass corner.
    pub chorus_tone_hz: f32,
}

impl Default for ModelParams {
    fn default() -> ModelParams {
        ModelParams {
            osc_highpass_hz: 0.0,
            output_invert: false,
            calibration_db: -11.40,
            noise_gain: 1.1375,
            drift_period: 2.85,
            release_threshold: 0.443,
            low_release_rate: 0.912,
            key_follow_semis: [0.0, 1.0 / 3.0, 0.5, 2.0 / 3.0, 1.0, 2.0],
            drift_mean: [0.0, 0.96, 0.85, 1.65, 2.70, 17.0],
            drift_static_sd: [0.0, 0.3, 1.0, 2.23, 4.99, 7.12],
            drift_amp: [0.0, 1.8, 3.6, 6.26, 10.7, 26.8],
            drift_cut: [0.0, 0.256, 0.513, 1.341, 2.884, 6.902],
            filter_drive_offset: 0.0,
            filter_res_scale: 1.0,
            filter_cutoff_offset_semis: 0.0,
            env_attack_scale: 1.0,
            env_decay_scale: 1.0,
            chorus_mix: 0.0,
            chorus_rate_hz: 0.5,
            chorus_depth_ms: 0.0,
            chorus_tone_hz: 8000.0,
        }
    }
}

impl ModelParams {
    /// Whether both compile a patch to the same laws (all but what a note latches: the high-pass and the polarity).
    pub fn same_compile_laws(&self, b: &ModelParams) -> bool {
        let latched = ModelParams {
            osc_highpass_hz: self.osc_highpass_hz,
            output_invert: self.output_invert,
            ..*b
        };
        *self == latched
    }
    /// The oscillators' high-pass as a one-pole coefficient (0: off).
    pub fn high_pass_coefficient(&self, sr: f64) -> f32 {
        if self.osc_highpass_hz > 0.0 {
            one_pole(self.osc_highpass_hz.into(), sr)
        } else {
            0.0
        }
    }
}

/// Filters 1 and 2 (laws.rs): the cutoff (semitones re 1 Hz of the reference's fc), the filter EG's move at EG level 1
/// (semitones), the resonance (raw) and key follow (semitones a key from key 60). The cutoff, EG depth and resonance are box
/// destinations.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Filter {
    pub kind: u8,
    pub cut: f32,
    pub feg: f32,
    pub res: f32,
    pub key_follow: f32,
}

/// A controller box (compile.rs `box_raw`), or a key controller set (driven by per-key polyphonic aftertouch, `src` unused): its output is (c + off - 1024) x ratio / 8 within +-8192, c its curve at the source's
/// value (0..1023); a destination moves by its boxes' sum (within +-8192) x span / 8192 raw steps.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct CtlBox {
    pub src: u8,
    pub curve: u16,
    pub ratio: f32,
    pub off: f32,
}

/// What a box moves: the box's index and a [`dest`].
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Target {
    pub from: u8,
    pub dest: u8,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct PartLfoSlot {
    pub dest: u8,
    /// Which of the three it is: its depth is `Ctl::plfo_depth`'s.
    pub from: u8,
    pub osc_ratio: [f32; 3],
    pub flt_ratio: [f32; 2],
}

/// Part LFO (measured 2026-12-17): one oscillator per sound with up to 3 destination slots (79-88).
#[repr(C)]
#[derive(Clone, Copy)]
pub struct PartLfo {
    pub slots: u8,
    pub wave: u8,
    pub reset: u8,
    pub cycle: u8,
    pub slope: u8,
    /// Cycles per frame.
    pub rate: f32,
    /// Each cycle runs at 1 + `random` x a new uniform value in [-1, 1) times the rate (0: steady).
    pub random: f32,
    pub phase0: f32,
    /// Seconds (hold < 0: infinite).
    pub delay: f32,
    pub fade_in: f32,
    pub hold: f32,
    pub fade_out: f32,
    pub step: [i8; 16],
    pub slot: [PartLfoSlot; 3],
}

impl Default for PartLfo {
    fn default() -> PartLfo {
        PartLfo {
            slots: 0,
            wave: 0,
            reset: 2,
            cycle: 16,
            slope: 0,
            rate: 0.0,
            random: 0.0,
            phase0: 0.0,
            delay: 0.0,
            fade_in: 0.0,
            hold: -1.0,
            fade_out: 0.0,
            step: [0; 16],
            slot: [PartLfoSlot::default(); 3],
        }
    }
}

/// Modifier wave folder (measured 2026-12-17): pre-filter after the oscillator mixer and its high-pass, types 0-1.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Folder {
    pub kind: u8,
    pub has_vel: bool,
    pub vel: [i16; 128],
    pub eg: Env,
    pub lfo: Lfo,
}

impl Default for Folder {
    fn default() -> Folder {
        Folder {
            kind: 1,
            has_vel: false,
            vel: [0; 128],
            eg: Env::default(),
            lfo: Lfo::default(),
        }
    }
}

/// A patch with its laws applied for one sample rate and model ([`crate::engine::Core::compile`]).
///
/// The hot fields come first; the tables read at a note-on are at the end, so that rendering touches few cache lines.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Sound {
    pub loaded: bool,
    pub plan: PlanDesc,
    pub(crate) kernel: Option<Kernel>,
    /// Linear output level of each oscillator (0 when off).
    pub osc: [f32; 3],
    /// Each oscillator's polarity (-1: inverted): its output in the mix and as the FM and ring modulator.
    pub osc_sign: [f32; 3],
    /// Pulse width 0..1.
    pub pw: [f32; 3],
    /// The pulse width's raw value (0..255), its LFO depth (raw steps at LFO 1) and EG depth (raw steps at EG 1).
    pub pw_raw: [f32; 3],
    pub pw_depth: [f32; 3],
    /// Each oscillator's band-limited table set.
    pub(crate) tab: [*const f32; 3],
    /// Floats from one level to the next (0: a one-level set, the sine).
    pub(crate) stride: [f32; 3],
    /// Log2 of the phase increment at key 0, at the prepared rate.
    pub pitch: [f32; 3],
    /// 4 log2(F / sample rate): the table level is `tab_u` - 4 log2(increment).
    pub tab_u: f32,
    /// Semitones added to the key (zone octave and transpose, note shift).
    pub key_offset: f32,
    /// Portamento: a new note's pitch starts at the previous note's and moves linearly to its own: `porta_rate` semitones a
    /// frame, or (time modes 1 and 3) the whole way in the time an octave takes at that rate; modes 2 and 3 start at most an
    /// octave away. `porta_full`: every note glides; else (fingered) only while another key of the sound is held.
    pub porta: bool,
    pub porta_full: bool,
    pub mono: bool,
    pub single: bool,
    pub porta_time_mode: u8,
    pub porta_rate: f32,
    /// Semitones at full bend.
    pub bend_up: f32,
    pub bend_down: f32,
    /// Voltage drift, per voice and oscillator (semitones): mean + a static deviation (uniform +-`drift_static`) + a random
    /// movement `drift_amp` x r(t), r linear between uniform values in [-1, 1] drawn every 1 / `drift_rate` frames.
    pub drift_mean: f32,
    pub drift_static: f32,
    pub drift_amp: f32,
    pub drift_rate: f32,
    /// Cutoff: static per voice (semitones).
    pub drift_cut_spread: f32,
    pub flt: [Filter; 2],
    /// Any oscillator has a non-neutral out level velocity sensitivity.
    pub has_osc_vel: bool,
    /// Bit 0 resets the oscillators' phase to 0 at note-on; bit 1 (Tune) clears `drift_mean`.
    pub osc_reset: u8,
    /// From the amplitude level to 511 (the linear gain ceiling for velocity and key follow).
    pub amp_headroom: f32,
    pub has_sat_vel: bool,
    pub has_fm_vel: bool,
    pub has_amp_time_vel: bool,
    pub has_feg_time_vel: bool,
    pub has_peg_time_vel: bool,
    /// Stored pitch EG raw times (for velocity time scaling).
    pub raw_peg_a: u8,
    pub raw_peg_d: u8,
    pub raw_peg_r: u8,
    /// 44100 / the prepared rate: the filters' poles are the reference's at 44.1 kHz (1: no mapping).
    pub rate_ratio: f32,
    /// The part's cutoff offset in raw steps (a destination value set from outside gets it too).
    pub cut_offset: i16,
    /// The part's resonance offset, in raw steps; the [`dest::OFFSET`] destinations without the offsets.
    pub res_offset: i16,
    pub base: [i16; 2],
    /// The amplitude EG's raw sustain, without the part's offset.
    pub amp_sustain: i16,
    /// The part's FEG Depth offset in depth steps (added before the depth's stop, also under the boxes).
    pub feg_off_steps: f32,
    pub boxes: [CtlBox; 16],
    pub targets: [Target; 32],
    pub nboxes: u8,
    pub ntargets: u8,
    pub nkboxes: u8,
    pub nktargets: u8,
    /// Each destination's raw value before the boxes.
    pub stored: [i16; DESTS],
    /// The patch's own knob values, 0..1.
    pub knob: [f32; 8],
    /// 1 / (sample rate x ln 2): an envelope time's per-frame log2 coefficient is -inv_tau x this.
    pub inv_sr_ln2: f32,
    pub amp: Env,
    pub feg: Env,
    pub peg: Env,
    /// Ageing (0-200; laws.rs `release_age_rates`): per-voice release-time spread across the 16 voice slots.
    pub ageing: u8,
    pub amp_age: bool,
    pub feg_age: bool,
    /// Semitones at pitch EG level 1, per oscillator.
    pub pitch_eg: [f32; 3],
    /// Pitch, filter cutoff, amplitude.
    pub lfo: [Lfo; 3],
    /// Oscillators 1-2's own LFOs.
    pub osc_lfo: [Lfo; 3],
    /// The filter, amplitude and oscillators 1-2's LFO speeds (raw): a box on every LFO's speed adds to them.
    pub lfo_speed: [i16; 5],
    /// Semitones at LFO value 1, per oscillator.
    pub lfo_pitch: [f32; 3],
    /// Filter LFO: semitones of cutoff at LFO value 1, and the same a step of its depth (a box moves the depth).
    pub lfo_cut: [f32; 2],
    pub lfo_cut_per_step: f32,
    /// Amplitude LFO: log2 gain = lfo_amp x value - |lfo_amp| (the top is the level; the sign inverts).
    pub lfo_amp: f32,
    /// Linear: amplitude level law, filter out levels, calibration (and the saturators' gain).
    pub level: f32,
    /// The same without the saturators' gains (for live filter saturator drive modulation).
    pub level_base: f32,
    /// The saturators (laws.rs): after the filters, each active filter saturator runs s = z / sqrt(1 + z^2),
    /// y = (s + 0.25 s^2 - dc) / k with z = k x (`sat_f1`, `sat_f2` in engine units; `sat_f2` includes filter 1's small-signal
    /// gain), followed by the amplitude saturator with z = clamp(k e x, +-16/3), s = z / sqrt(1 + z^2),
    /// y = (s + 0.116133 s^2) / (k e) - dc (e the amplitude EG); their small-signal gains sit in `level`; `sat`: any acts.
    pub sat: bool,
    pub sat_f1: f32,
    pub sat_f2: f32,
    pub sat_ca: f32,
    /// Linear gain of filter 1's out level (scales the inputs of filter 2's and the amplitude's saturators).
    pub f1_out_gain: f32,
    /// The amplitude saturator's own input scale and small-signal gain.
    pub sat_amp_in: f32,
    pub sat_amp_gain: f32,
    /// The DC removal's one-pole coefficient at 5 Hz (per frame).
    pub sat_k: f32,
    /// The caller's level and pan.
    pub gain: f32,
    pub pan_l: f32,
    pub pan_r: f32,
    /// Pan modulation: per-note random (raw 0..127, uniform within +-half of it), alternate (-63..63 steps, flips its sign every
    /// note-on) and key-scaling (-64..64 steps per 32 keys) steps, added to the pan box before one +-64 clamp.
    pub pan_rand: u8,
    pub pan_alt: i8,
    pub pan_scale: i8,
    pub pan_mod: bool,
    /// Unison: a note sounds as 1, 2 or 4 engine voices, each a whole voice with its own free-running phases and drift; copy c is
    /// detuned by uni_mul[c] semitones a step of the detune and weighed by uni_gain[spread][0 left, 1 right][c].
    pub unison: u8,
    /// The noise goes to the amplifier (not through the filters), and its calibration gain.
    pub noise_sel: bool,
    /// Each oscillator's output goes to the amplifier (past the filters, their saturator and out levels: the sync kernels), and that
    /// path's gain against the filtered one's static gains (the out levels, a high-pass taken as gain, the filter saturators').
    pub osc_amp: [bool; 3],
    pub amp_route: f32,
    pub noise_gain: f32,
    /// Self sync (`plan.sync[n]`): the slave runs at 2^(S / 48) times the oscillator's frequency and restarts at each of its
    /// periods, windowed by the master's phase (kernel.rs); S = (the sync pitch + (EG depth - 256) x the oscillator's EG + (LFO
    /// depth - 256) / 2 x its LFO, within 0-192) x the key scale (1 up to the frequency whose log2 increment is `sync_lg0`,
    /// falling by 1 / 4 an octave above it).
    pub sync_lg0: f32,
    pub sync_oct: f32,
    pub sync_key: f32,
    pub sync_eg_step: f32,
    pub sync_lfo_step: f32,
    pub osc_eg: [Env; 3],
    /// The sync kernels' one-pole high-pass (a frame).
    pub hp_k: f32,
    /// The model's oscillator high-pass coefficient (0: off) and polarity (1: inverted); a note latches both.
    pub model_hp_k: f32,
    pub model_invert: f32,
    /// Key-on delay: frames at the prepared rate, or a tempo-synced note length (5-21).
    pub delay_frames: u32,
    pub delay_sync: bool,
    pub delay_note: u8,
    /// Velocity acts on: bit 0 the pitch EG depth, 1 sync, 2 shaper, 3 pulse width, 4 ring.
    pub osc_mod_vel_mask: u8,
    /// Each oscillator's base wave (0-4).
    pub wave: [u8; 3],
    /// Part EG time offsets (amplitude attack, decay, release, filter attack, decay, release).
    pub part_eg_off: [i16; 6],
    pub part_lfo: PartLfo,
    // ---- cold from here
    /// Stereo BBD chorus parameters compiled from the model (mix == 0 disables it).
    pub chorus: ChorusParams,
    /// Model filter cutoff offset (semitones) and resonance multiplier, kept for live destination updates.
    pub filter_cutoff_offset: f32,
    pub filter_res_scale: f32,
    pub uni_mul: [f32; 4],
    pub uni_gain: [[[f32; 4]; 2]; 16],
    pub amp_rel_age: [f32; 16],
    pub feg_rel_age: [f32; 16],
    pub kboxes: [CtlBox; 4],
    pub ktargets: [Target; 16],
    /// Cutoff semitones x 8 at each velocity, per filter.
    pub vel_cut: [[i16; 128]; 2],
    /// The amplitude's gain at each velocity, each oscillator's, the noise's, and the amplitude's at each key (uncapped).
    pub vel_amp: [f32; 128],
    pub vel_osc: [[f32; 128]; 3],
    pub vel_noise: [f32; 128],
    pub key_amp: [f32; 128],
    /// Raw steps of resonance, saturator drive and FM level.
    pub vel_res: [[i8; 128]; 2],
    pub vel_sat: [[i8; 128]; 2],
    pub vel_fm: [[i16; 128]; 2],
    /// Raw steps of the EG times.
    pub vel_amp_time: [i8; 128],
    pub vel_feg_time: [i8; 128],
    pub vel_peg_time: [i8; 128],
    /// The EG depths' factors x 128.
    pub vel_feg: [[u8; 128]; 2],
    pub vel_peg: [[u8; 128]; 3],
    pub vel_sync: [[i16; 128]; 3],
    pub vel_shaper: [[i16; 128]; 3],
    pub vel_ring: [[i16; 128]; 2],
    pub vel_pw: [[i8; 128]; 3],
    pub folder: Folder,
}

// SAFETY: `tab` points into the process-wide tables, which are never written again once built (tables.rs).
unsafe impl Send for Sound {}
// SAFETY: as above.
unsafe impl Sync for Sound {}

impl Default for Sound {
    fn default() -> Sound {
        Sound {
            loaded: false,
            plan: PlanDesc::default(),
            kernel: None,
            osc: [0.0; 3],
            osc_sign: [1.0; 3],
            pw: [0.0; 3],
            pw_raw: [0.0; 3],
            pw_depth: [0.0; 3],
            tab: [core::ptr::null(); 3],
            stride: [0.0; 3],
            pitch: [0.0; 3],
            tab_u: 0.0,
            key_offset: 0.0,
            porta: false,
            porta_full: true,
            mono: false,
            single: false,
            porta_time_mode: 0,
            porta_rate: 0.0,
            bend_up: 0.0,
            bend_down: 0.0,
            drift_mean: 0.0,
            drift_static: 0.0,
            drift_amp: 0.0,
            drift_rate: 0.0,
            drift_cut_spread: 0.0,
            flt: [Filter::default(); 2],
            has_osc_vel: false,
            osc_reset: 0,
            amp_headroom: 1.0,
            has_sat_vel: false,
            has_fm_vel: false,
            has_amp_time_vel: false,
            has_feg_time_vel: false,
            has_peg_time_vel: false,
            raw_peg_a: 0,
            raw_peg_d: 255,
            raw_peg_r: 0,
            rate_ratio: 1.0,
            cut_offset: 0,
            res_offset: 0,
            base: [0; 2],
            amp_sustain: 511,
            feg_off_steps: 0.0,
            boxes: [CtlBox::default(); 16],
            targets: [Target::default(); 32],
            nboxes: 0,
            ntargets: 0,
            nkboxes: 0,
            nktargets: 0,
            stored: [0; DESTS],
            knob: [0.0; 8],
            inv_sr_ln2: 0.0,
            amp: Env::default(),
            feg: Env::default(),
            peg: Env::default(),
            ageing: 100,
            amp_age: false,
            feg_age: false,
            pitch_eg: [0.0; 3],
            lfo: [Lfo::default(); 3],
            osc_lfo: [Lfo::default(); 3],
            lfo_speed: [0; 5],
            lfo_pitch: [0.0; 3],
            lfo_cut: [0.0; 2],
            lfo_cut_per_step: 0.0,
            lfo_amp: 0.0,
            level: 0.0,
            level_base: 0.0,
            sat: false,
            sat_f1: 0.0,
            sat_f2: 0.0,
            sat_ca: 0.0,
            f1_out_gain: 1.0,
            sat_amp_in: 0.0,
            sat_amp_gain: 1.0,
            sat_k: 0.0,
            gain: 1.0,
            pan_l: core::f32::consts::FRAC_1_SQRT_2,
            pan_r: core::f32::consts::FRAC_1_SQRT_2,
            pan_rand: 0,
            pan_alt: 0,
            pan_scale: 0,
            pan_mod: false,
            unison: 1,
            noise_sel: false,
            osc_amp: [false; 3],
            amp_route: 1.0,
            noise_gain: 0.0,
            sync_lg0: 0.0,
            sync_oct: 0.0,
            sync_key: 0.0,
            sync_eg_step: 0.0,
            sync_lfo_step: 0.0,
            osc_eg: [Env::default(); 3],
            hp_k: 0.0,
            model_hp_k: 0.0,
            model_invert: 0.0,
            delay_frames: 0,
            delay_sync: false,
            delay_note: 14,
            osc_mod_vel_mask: 0,
            wave: [0; 3],
            part_eg_off: [0; 6],
            part_lfo: PartLfo::default(),
            chorus: ChorusParams::default(),
            filter_cutoff_offset: 0.0,
            filter_res_scale: 1.0,
            uni_mul: [0.0; 4],
            uni_gain: [[[0.0; 4]; 2]; 16],
            amp_rel_age: [0.0; 16],
            feg_rel_age: [0.0; 16],
            kboxes: [CtlBox::default(); 4],
            ktargets: [Target::default(); 16],
            vel_cut: [[0; 128]; 2],
            vel_amp: [0.0; 128],
            vel_osc: [[0.0; 128]; 3],
            vel_noise: [0.0; 128],
            key_amp: [0.0; 128],
            vel_res: [[0; 128]; 2],
            vel_sat: [[0; 128]; 2],
            vel_fm: [[0; 128]; 2],
            vel_amp_time: [0; 128],
            vel_feg_time: [0; 128],
            vel_peg_time: [0; 128],
            vel_feg: [[0; 128]; 2],
            vel_peg: [[0; 128]; 3],
            vel_sync: [[0; 128]; 3],
            vel_shaper: [[0; 128]; 3],
            vel_ring: [[0; 128]; 2],
            vel_pw: [[0; 128]; 3],
            folder: Folder::default(),
        }
    }
}

/// Per-voice fields of a [`Pool`]. A trailing number is an oscillator's, filter's or copy's; those that a loop
/// addresses by number are laid out at a fixed stride (`PH1 + o`, `INC1 + 2 * o`, `TB1 + 3 * o`...).
pub mod field {
    use super::dest::count_up;
    count_up! {
        // oscillators: phase, increment, the two table levels and their crossfade, pulse width, their own LFOs
        PH1 PH2 PH3 INC1 DINC1 INC2 DINC2 INC3 DINC3 TB1 TW1 DTW1 TB2 TW2 DTW2 TB3 TW3 DTW3
        PW1 DPW1 PW2 DPW2 PW3 DPW3 LO1 LO2 LO3 LOR1 LOR2 LOR3
        // filter 1, then filter 2: four states; F, q of section A, q or c of section B, F of section B, the zero's k (each with
        // its step); the zero's state
        L1 L2 L3 L4 LF DLF LQA DLQA LQB DLQB LFB DLFB LK DLK LPZ
        H1 H2 H3 H4 HF DHF HQA DHQA HQB DHQB HFB DHFB HK DHK HPZ
        // each filter's cutoff (semitones) and resonance at the last step (NaN: none yet), and what they gave: F, q, q or c of B, F of B,
        // k, gain
        CSEMI1 CRES1 CF1 CQA1 CQB1 CFB1 CK1 CG1 CSEMI2 CRES2 CF2 CQA2 CQB2 CFB2 CK2 CG2
        // output gains
        GL DGL GR DGR
        // the amplitude, filter and pitch envelopes: level, stage, release end, low release
        AENV ASTG AEND ALOW FENV FSTG FEND FLOW PENV PSTG PEND PLOW
        // the pitch, filter and amplitude LFOs' phase and random value; the frames since the note-on; each LFO's smoothed value
        // (pitch, filter, amplitude, the oscillators')
        LP0 LP1 LP2 LR0 LR1 LR2 LT LS0 LS1 LS2 LSO1 LSO2 LSO3
        // key; glide offset and rate; drift (static, knots A and B, knot phase); velocity's and the note's terms
        KEY GOFF GRATE DS1 DS2 DS3 DA1 DB1 DP1 DA2 DB2 DP2 DA3 DB3 DP3 DCUT DCUT2 VFEG VFEG2 VRES VRES2 VSAT1 VSAT2
        VFM1 VFM2 VAMPT VFEGT VPEGT VOL VELG VO1 VO2 VO3 VNOI FADE DFADE FRESH
        // saturators' input scales and DC states; the unison copy
        SAT1 SAT2 SATC SDC SDC2 SDCA UC
        // sync: the slave's phase, its ratio (ramped) and the window's depth
        PS1 PS2 PS3 SR1 DSR1 SR2 DSR2 SR3 DSR3 SD1 SD2 SD3
        // wave shaper: mix m and drive k (ramped)
        SHM1 DSHM1 SHM2 DSHM2 SHM3 DSHM3 SHK1 DSHK1 SHK2 DSHK2 SHK3 DSHK3
        // the oscillators' EGs; the high-pass's low-pass state; the noise shelf's
        OE1 OS1 OEND1 OLOW1 OE2 OS2 OEND2 OLOW2 OE3 OS3 OEND3 OLOW3 HPL NLP
        // pan modulation steps (alternate + scaling + random)
        PANM
        // the model's oscillator high-pass coefficient (0: off) and output inversion (0 or 1), latched at note-on
        MHPK MINV
        // the gain of the oscillators routed to the amplifier (ramped)
        AK DAK
        // released: the amplitude envelope level at or under which the note's output is below -96 dBFS (0: none)
        QEND
        VPEG1 VPEG2 VPEG3 VSYNC1 VSYNC2 VSYNC3 VSH1 VSH2 VSH3 VPW1 VPW2 VPW3 VRING1 VRING2
        // modifier wave folder: its two filter states, velocity, EG, LFO
        FS0 FS1 VFOLD ME MS MEND MLOW MLP MLR MVO MLV
        COUNT
    }
}

pub const STAGE_ATTACK: f32 = 0.0;
pub const STAGE_DECAY: f32 = 1.0;
pub const STAGE_RELEASE: f32 = 2.0;

/// One sound's voices: positions 0..n are live, and a lane is `W` neighbouring positions.
#[repr(C, align(64))]
pub struct Pool {
    pub(crate) f: [[f32; MAX_VOICES]; field::COUNT],
    /// Each voice's noise generator (xorshift, never 0).
    pub(crate) nrng: [u32; MAX_VOICES],
    /// Each voice's random source (drift knots).
    pub(crate) rng: [u32; MAX_VOICES],
    /// Per-voice polyphonic aftertouch (0..1024; reset at note-on).
    pub(crate) kpres: [f32; MAX_VOICES],
    /// The caller's voice slot of each position.
    pub(crate) voice: [u8; MAX_VOICES],
    pub(crate) channel: [u8; MAX_VOICES],
    /// The played key, for polyphonic aftertouch.
    pub(crate) midi_key: [u8; MAX_VOICES],
    /// Each voice's ageing rank (0..15).
    pub(crate) age: [u8; MAX_VOICES],
    pub(crate) n: usize,
    /// Any voice has MHPK != 0; any has MINV != 0.
    pub(crate) model_hp: bool,
    pub(crate) model_inv: bool,
}

impl Pool {
    /// Position `i` as a voice not yet started.
    pub(crate) fn clear(&mut self, i: usize) {
        use field::*;
        for f in &mut self.f {
            f[i] = 0.0;
        }
        for k in [INC1, INC2, INC3] {
            self.f[k][i] = 0.01;
        }
        for k in [ASTG, FSTG, PSTG] {
            self.f[k][i] = STAGE_RELEASE;
        }
        for k in [VOL, VELG, VO1, VO2, VO3, VNOI, FADE, FRESH, VFEG, VFEG2] {
            self.f[k][i] = 1.0;
        }
        for k in [CSEMI1, CSEMI2] {
            self.f[k][i] = f32::NAN;
        }
        self.voice[i] = 0xff;
        self.channel[i] = 0;
        self.midi_key[i] = 0;
        self.age[i] = 0;
        self.kpres[i] = 0.0;
        self.rng[i] = 1;
        self.nrng[i] = 1;
    }

    /// Position `from` copied over position `to`.
    pub(crate) fn copy(&mut self, from: usize, to: usize) {
        for f in &mut self.f {
            f[to] = f[from];
        }
        self.voice[to] = self.voice[from];
        self.channel[to] = self.channel[from];
        self.midi_key[to] = self.midi_key[from];
        self.age[to] = self.age[from];
        self.kpres[to] = self.kpres[from];
        self.rng[to] = self.rng[from];
        self.nrng[to] = self.nrng[from];
    }
    /// Position `from` of another pool copied over position `to`.
    pub(crate) fn copy_from(&mut self, other: &Pool, from: usize, to: usize) {
        for (f, other) in self.f.iter_mut().zip(&other.f) {
            f[to] = other[from];
        }
        self.voice[to] = other.voice[from];
        self.channel[to] = other.channel[from];
        self.midi_key[to] = other.midi_key[from];
        self.age[to] = other.age[from];
        self.kpres[to] = other.kpres[from];
        self.rng[to] = other.rng[from];
        self.nrng[to] = other.nrng[from];
    }

    pub(crate) fn released(&self, i: usize) -> bool {
        self.f[field::ASTG][i] >= STAGE_RELEASE
    }
    pub(crate) fn fading(&self, i: usize) -> bool {
        self.f[field::DFADE][i] > 0.0
    }
}
