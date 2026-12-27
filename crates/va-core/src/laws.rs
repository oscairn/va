// SPDX-License-Identifier: AGPL-3.0-or-later
//! The reference's measured laws, each a function of a raw parameter value. The main thread applies them
//! once per sound (compile.rs) and builds the tables the control rate reads (tables.rs); what runs at
//! control rate itself says so. Sources and fit errors: docs/coverage.md.
pub use crate::data::curves::CURVES;
use crate::data::filters::*;
use crate::data::folder::*;
use crate::data::laws::{self, *};
use crate::math::{db, F32, F64};
use crate::sound::dest::{AMP_ATTACK, AMP_DECAY, AMP_RELEASE, FEG_DECAY, FEG_RELEASE};
use crate::sound::{dest, dest::*, refdest, Env, Lfo, DESTS, LFO_MAX_RATE};
use crate::tables::law_tables;
use core::f64::consts::PI;

pub(crate) use va_dsp::math::{gain_db as gain, interpolate};

/// A measured table: y at the knots x.
pub(crate) struct Law {
    pub x: &'static [f32],
    pub y: &'static [f32],
}

impl Law {
    pub(crate) fn at(&self, x: f32) -> f32 {
        interpolate(self.x, self.y, x)
    }
    pub(crate) fn at_raw(&self, raw: i32) -> f32 {
        self.at(raw as f32)
    }
}
/// The knots around `raw` (from the segment `first`) and the place between them, for a table read on a log scale.
fn log_between(law: &Law, first: usize, raw: i32) -> f64 {
    let raw = raw as f32;
    let i = (first..law.x.len() - 1)
        .find(|&i| raw <= law.x[i])
        .unwrap_or(law.x.len() - 1);
    let u = f64::from(raw - law.x[i - 1]) / f64::from(law.x[i] - law.x[i - 1]);
    let u = u.clamp(0.0, 1.0);
    ((1.0 - u) * f64::from(law.y[i - 1]).ln_() + u * f64::from(law.y[i]).ln_()).exp_()
}

/// A part's EG time or sustain offset (raw 0-127, neutral 64) in raw steps, rounded half away from zero; the top value is the whole
/// range.
pub(crate) fn part_eg_offset(raw: i32, range: i32) -> i32 {
    if raw == 127 {
        return range;
    }
    let x = (raw - 64) * range;
    (x + 32 * x.signum()) / 64
}
/// The amplitude EG's sustain (0..1) at raw `level` with the part's offset `raw`.
pub(crate) fn part_sustain(level: i32, raw: i32) -> f64 {
    f64::from((level + part_eg_offset(raw, 511)).clamp(0, 511)) / 511.0
}
/// The [`dest::OFFSET`] destination `d` at `base` with the part's cutoff and resonance offsets (steps).
pub(crate) fn offset_dest(d: usize, base: i16, cutoff: i16, resonance: i16) -> i16 {
    let steps = if d == dest::CUTOFF { cutoff } else { resonance };
    (base + steps).clamp(DEST_DEFS[d].lo, DEST_DEFS[d].hi)
}
/// The part's filter offsets (raw 0-127, neutral 64) in raw cutoff, resonance and filter EG depth steps.
pub(crate) const fn part_cutoff_offset(raw: i32) -> i16 {
    // the controllers' 7-bit map (`curve_knot`) about its centre, x 2
    let units = raw - 64;
    (if units > 0 { units * 1024 / 63 } else { units * 16 }) as i16
}
pub(crate) const fn part_res_offset(raw: i32) -> i16 {
    (PART_RES_PER_UNIT * (raw - 64)) as i16
}
pub(crate) const fn part_feg_offset(raw: i32) -> i16 {
    (PART_FEG_STEPS_PER_UNIT * (raw - 64)) as i16
}

// Release laws (measured on sine probes at release 160 with sustain 140-511, on probe A, and at
// release 145 on 78 notes of 0.005-1 s at sustains 140-511, decays 120-180 and attack 80): the law is
// chosen by the level at the note-off alone, also during the attack or the decay. From a level at or
// above the threshold (ModelParams::release_threshold = 0.443) the release follows its table and ends
// where a straight line in dB is 53 dB down; under it the release runs ModelParams::low_release_rate (0.912)
// times as fast and ends 87 dB down.
const END_HIGH_DB: f64 = -53.0;
const END_LOW_DB: f64 = -87.0;

// Filter EG depth: 0.5 semitone of fc a step from 256 (va-round5 F2: depth 300 at cutoff 540 sounds 22.05 semitones over the static
// cutoff; on the earlier cutoff scale 0.5025, depths 96-446 within 0.08-0.11 semitone RMS, conv-cutoff), 256 a true zero (sustain
// 0 and 511 sound the same there). The depth stops at +-192 steps
// (va-round3 R1 G_*: a box driving it past 448 sounds as the static 448 within 0.01 dB).
// The part's filter offsets (0-127, 64 none; va-round4 K3: a saw at key 60 through LPF24, the EG at full sustain and released at
// once). FEG Depth adds 3 depth steps a unit to the EG's depth (1.60 semitones a unit on the earlier cutoff scale, 56-72 within 0.04; it scales with the EG
// level: none at sustain 0, K0), as depth steps before the depth's stop; Filter Cutoff Frequency adds 16 raw cutoff steps a unit
// under 64 and 1024 / 63 over it (va-gaps-2026-12-23 D: 40-96 at cutoff 500 sound as the static 116-1018 within 0.01 dB); the
// resonance 4 a unit (0-127 at resonance 128 as the static ones within 0.002 dB). Both stop at the parameter's range, and filter
// 2 takes none of the three (within 0.002 dB). The performance's own
// offsets add to the part's unit for unit (K3: 72 + 72 sounds as 80): the converter folds them into these.
pub(crate) const FEG_SEMIS_PER_STEP: f64 = 0.5;
pub(crate) const PART_FEG_STEPS_PER_UNIT: i32 = 3; // 1.5 semitones a unit (round 5, the semitone scale of fc: K3's PartFEGDepth=72 within 0.05 dB RMS)
pub(crate) const PART_RES_PER_UNIT: i32 = 4;

// Voltage drift (sines held 8 and 30 s, 4 voices a take; 16 short notes; noise through LPF24 at 636):
// pitch = mean + static (uniform, sd as given) + amplitude x r(t), r linear between uniform knots in [-1, 1]
// every 2.85 s (knot spacing fitted on drift 127: 2.8-2.9 s). Cents, at drift 0 / 32 / 64 / 80 / 100 / 127; linear between.
// 64: mean +0.85 (12 voices over 30 s +0.75, 16 note starts +1.03), static sd 1.0, amplitude 3.6 (within-voice
// sd 1.8 less the tracker's 0.6). Over 64 (va-round8 D: four sines held 30 s, three takes, 12 voices; 16 note starts): the voices'
// mean offset (the held and the note starts' means averaged), the movement's amplitude from the within-voice sd (less the tracker's 0.6,
// over the 0.43 sd of r about a 29 s mean), the static sd from the voices' means less the movement's share of them (0.178 amplitude).
// The cutoff: a static offset per voice, uniform within +-the half-width (semitones; va-round8 DC: a saw at key 36 through LPF24 at 600,
// each of 16 notes' cutoff fitted on harmonics 1-14 with the filter's own response, within 0.01 dB: sd 0.30 / 0.77 / 1.67 / 3.99 at
// 64 / 80 / 100 / 127, means within their standard errors of 0; 32: half of 64's, not measured).
pub(crate) const DRIFT_X: [f32; 6] = [0.0, 32.0, 64.0, 80.0, 100.0, 127.0]; // the knots of ModelParams::drift_*

// Oscillator out level (probe A, one oscillator at a time, key 84; both oscillators, saw and pulse alike within
// 0.05 dB): dB re 511 at 511/420/330/250/160. Under 160 (not covered) the converter's table cubed, which
// fits the measured knots within 0.6 dB, joined at 160; under 80 linear to 0.
// va-round4 W1 (a sine on oscillators 1 and 3 alike, every wave alike): 300 / 164 / 90 -> -9.25 / -19.75 / -30.17 dB. Under 90
// (not covered) the converter's table cubed, joined at 90; under 80 linear to 0.
const OSC_LEVEL_DB_X: [f32; 8] = [90.0, 160.0, 164.0, 250.0, 300.0, 330.0, 420.0, 511.0];
const OSC_LEVEL_DB_Y: [f32; 8] = [-30.17, -20.15, -19.75, -12.42, -9.25, -7.59, -3.39, 0.0];
const OSC_LEVEL_LOW_X: [f32; 7] = [8.0, 16.0, 32.0, 48.0, 64.0, 80.0, 90.0];
const OSC_LEVEL_LOW_Y: [f32; 7] = [-72.22, -61.41, -49.17, -41.79, -36.26, -32.23, -30.17];
pub(crate) fn osc_level(level: i32) -> f32 {
    let g = if level <= 1 {
        0.0
    } else if level >= 90 {
        gain(interpolate(&OSC_LEVEL_DB_X, &OSC_LEVEL_DB_Y, level as f32))
    } else if level >= 8 {
        gain(interpolate(&OSC_LEVEL_LOW_X, &OSC_LEVEL_LOW_Y, level as f32))
    } else {
        gain(OSC_LEVEL_LOW_Y[0]) * f64::from(level - 1) / 7.0
    };
    g as f32
}

// Pulse width (W1 PW_*: harmonic n of a square at width w is |sin(pi n w)| / n, fitted within 0.03 dB): w = 0.01 + 0.98 raw / 256
// (0-240 within 0.0005; 255 reads 0.99, here 0.986), 1 % to 99 %; the oscillator's LFO moves it by its depth - 128 raw steps at
// LFO value 1 (W1 PM_*: 8.02 / 32.05 / 64.06 at depths 136 / 160 / 192).
pub(crate) use va_dsp::tuning::pulse_width;

// LFOs (pitch, filter cutoff and amplitude share them; sine on oscillator 1 at key 60, pitch tracked; va-round2 L1/L2).
// Speed, raw -> Hz: linear up to 64 (0.0042709 Hz a step, 0 at 0), log-frequency between knots above (every 8 from 80
// to 320; at 16-step spacing the knots between were predicted within 4 %). Knots up to 320 from the pitch track (sine
// fits, 2-20 s); above, a table (`LFO_FAST_UNITS`).
const LFO_SPEED_X: [f32; 39] = [
    0.0, 16.0, 32.0, 48.0, 64.0, 80.0, 88.0, 96.0, 104.0, 112.0, 120.0, 128.0, 136.0, 139.0, 144.0, 150.0, 152.0,
    160.0, 168.0, 176.0, 184.0, 192.0, 200.0, 208.0, 216.0, 224.0, 225.0, 232.0, 240.0, 248.0, 256.0, 264.0, 272.0,
    280.0, 288.0, 296.0, 304.0, 312.0, 320.0,
];
const LFO_SPEED_Y: [f32; 39] = [
    0.0, 0.068341, 0.13669, 0.20503, 0.27337, 0.34697, 0.41532, 0.48366, 0.55199, 0.62034, 0.70446, 0.84114, 0.97782,
    1.0304, 1.1461, 1.2828, 1.3247, 1.6613, 2.0398, 2.3973, 2.8178, 3.5328, 4.2898, 5.0048, 6.3086, 7.9908, 8.2432,
    9.6731, 11.944, 15.309, 18.673, 22.543, 29.272, 36.337, 43.066, 56.525, 69.983, 83.441, 107.67,
];
static LFO_SPEED: Law = Law {
    x: &LFO_SPEED_X,
    y: &LFO_SPEED_Y,
};
// Speeds 321-415 (va-anx-gaps-2026-12-24 SP: a sine's pitch LFO at every speed, the rate from its FM): whole units of 44100 / 32768
// Hz (every rate within 0.005 unit of one); the log-frequency line between the 16-step knots was 1-4 % off between them.
const LFO_FAST_UNITS: [u16; 95] = [
    82, 85, 87, 90, 92, 95, 97, 100, 102, 105, 107, 110, 112, 115, 117, 120, 122, 125, 127, 132, 136, 142, 146, 152,
    156, 162, 168, 172, 178, 182, 188, 192, 198, 202, 208, 212, 218, 222, 228, 232, 238, 242, 248, 252, 260, 268, 280,
    288, 300, 308, 320, 328, 340, 348, 360, 368, 380, 388, 400, 408, 420, 428, 440, 448, 460, 468, 480, 488, 500, 508,
    528, 544, 568, 584, 608, 624, 648, 664, 688, 704, 728, 744, 768, 784, 808, 824, 848, 864, 888, 904, 928, 944, 968,
    984, 1008,
];
pub(crate) fn lfo_hz(raw: i32) -> f64 {
    if raw > 320 {
        return f64::from(LFO_FAST_UNITS[(raw.min(415) - 321) as usize]) * (44100.0 / 32768.0);
    }
    if raw <= 64 {
        f64::from(LFO_SPEED.at_raw(raw))
    } else {
        log_between(&LFO_SPEED, 5, raw)
    }
}

// Oscillator pitch LFO depth: steps from 247 -> cents at the LFO's peak (symmetric, the sign inverts); the reference
// moves in 1/2048 octave (0.586 cent); linear between the measured steps (28-123: ten knots from va-round3 R1's box steps,
// C_mw and S_clamp; the line between 80 and 96 was 12.6 and 3.5 cents high at 86 and 92) (the 19 knots added in L2 were predicted within
// 0.1 % by the others, except at 168-184: 9-24 %, now measured).
const LFO_DEPTH_X: [f32; 55] = [
    0.0, 1.0, 2.0, 3.0, 4.0, 6.0, 8.0, 12.0, 15.0, 16.0, 20.0, 24.0, 25.0, 28.0, 30.0, 31.0, 32.0, 35.0, 36.0, 38.0,
    40.0, 48.0, 50.0, 52.0, 53.0, 58.0, 61.0, 64.0, 80.0, 86.0, 92.0, 96.0, 100.0, 104.0, 108.0, 116.0, 120.0, 123.0,
    124.0, 128.0, 136.0, 144.0, 152.0, 160.0, 168.0, 176.0, 184.0, 192.0, 200.0, 208.0, 216.0, 224.0, 232.0, 240.0,
    247.0,
];
const LFO_DEPTH_Y: [f32; 55] = [
    0.0, 0.59, 0.58, 1.17, 1.76, 2.93, 4.10, 5.86, 7.62, 7.62, 9.96, 14.07, 14.65, 17.58, 21.09, 21.09, 21.68, 24.61,
    27.54, 32.23, 37.49, 57.42, 62.11, 67.38, 69.73, 82.62, 92.58, 97.26, 137.11, 150.00, 184.57, 205.08, 225.00,
    244.92, 264.85, 304.69, 324.61, 345.12, 345.12, 365.04, 404.88, 444.73, 484.57, 525.00, 564.84, 624.61, 825.00,
    1024.80, 1224.61, 1424.99, 1624.80, 1824.60, 2024.99, 2224.82, 2400.00,
];
/// Semitones at the LFO's peak for a depth of `d` steps from the neutral 247.
pub(crate) fn pitch_depth_semi(d: i32) -> f64 {
    f64::from(interpolate(&LFO_DEPTH_X, &LFO_DEPTH_Y, d.abs() as f32)).copysign(f64::from(d)) / 100.0
}

// Filter cutoff LFO depth: 25.17 cents of cutoff a step from 256 at the LFO's peak (va-round8 F and round 7 A3: a saw at key 36 through
// LPF24 at 500, a square LFO; each static's swing of harmonics 3-6 matched to the engine's at a fractional depth through the same
// analysis: 24 depths from -128 to +128 steps (8-128 either way) within 0.83 %; the earlier 26.6, fitted through a filter model at
// 8-40 steps, read the swings 4-5 % large). All five waves (0 saw, 1 square, 2 triangle, 3 sine, 4 random/S&H) share the pitch LFO's
// block (va-flfo-waves-2026-12-16: key 84 sine through LPF24 at cutoff 600, depth +-48 steps; waves 0-3 match in shape, phase and
// amplitude within 0.06 % and 0.9-2.2 cents RMS; wave 4 steps once per cycle across +-depth with flat plateaus; phase 90 deg, negative
// depth inversion, speed 100/150/208 and key-on reset on/off all match). Amplitude LFO depth: the gain in dB is -A (1 - value),
// the top at the level (within 0.01 dB), A by steps from 128 (dB, sine in dB within 0.01 dB; linear between knots); the
// amplitude LFO runs a quarter cycle ahead of the pitch LFO (sine, reset on: at the top at the note-on, 80-87 degrees).
pub(crate) const LFO_CUT_CENTS_PER_STEP: f64 = 25.17;
const LFO_AMP_X: [f32; 17] = [
    0.0, 4.0, 8.0, 12.0, 16.0, 24.0, 32.0, 40.0, 48.0, 64.0, 80.0, 96.0, 104.0, 112.0, 120.0, 124.0, 127.0,
];
const LFO_AMP_Y: [f32; 17] = [
    0.0, 0.188, 0.378, 0.753, 1.13, 1.693, 2.45, 3.198, 3.951, 6.02, 8.466, 12.04, 14.487, 18.062, 24.271, 30.479,
    48.164,
];
/// The amplitude LFO's depth (steps from 128) as `Sound::lfo_amp` (log2 gain at the LFO's value 1; the sign inverts).
pub(crate) fn lfo_amp_law(a: i32) -> f32 {
    (f64::from(interpolate(&LFO_AMP_X, &LFO_AMP_Y, a.abs() as f32)) / 6.0206).copysign(f64::from(a)) as f32
}

// Delay: 0.00563 d^1.5 s (8-96, within 0.5 %); the LFO runs from the note-on and the delay gates it. Fade-in: the level
// rises as 1 - (1 - u)^2 over 2^((x - 154.5) / 15.7) s (96-214; 128-214 within 1 %).
const LFO_PHASE_DEG: [f32; 16] = [
    0.0, 30.0, 45.0, 60.0, 90.0, 120.0, 135.0, 150.0, 180.0, 210.0, 225.0, 240.0, 270.0, 300.0, 315.0, 330.0,
];
pub(crate) struct LfoRaw {
    pub wave: i32,
    pub speed: i32,
    pub reset: i32,
    pub phase: i32,
    pub delay: i32,
    pub fade: i32,
}
pub(crate) fn lfo_laws(q: &LfoRaw, sr: f64) -> Lfo {
    Lfo {
        rate: (lfo_hz(q.speed) / sr).min(f64::from(LFO_MAX_RATE)) as f32,
        wave: q.wave as u8,
        reset: q.reset != 0,
        phase0: LFO_PHASE_DEG[(q.phase & 15) as usize] / 360.0,
        delay: (0.00563 * f64::from(q.delay).pow_(1.5) * sr) as f32,
        fade_rate: if q.fade != 0 {
            (1.0 / (((f64::from(q.fade) - 154.5) / 15.7).exp2_() * sr)) as f32
        } else {
            1e30
        },
    }
}

// Portamento (va-round4 P1: a sine glides 60 -> 72, the pitch by zero crossings): linear in semitones, rate by the time
// (semitones a second: a line through 20-80 % of the way, residual 0.02-0.04 semitone from 49, 0.1-0.2 at 8-34); 0 is no glide;
// log-rate between the knots. Time mode 1 (and 3) takes the octave's time whatever the interval (7 / 12 / 24 semitones in
// 0.172 / 0.186 / 0.175 s at 49); modes 2 and 3 start at most 12 semitones away (60 -> 84 from 72). Times 1-7 glide as 8 (va-round7
// A3: an octave at 72 -> 84 5-95 % of the way in 27-44 ms, time 8 in 35-42 ms by the same tracking).
const PORTA_X: [f32; 11] = [8.0, 12.0, 18.0, 24.0, 34.0, 49.0, 64.0, 80.0, 96.0, 112.0, 127.0];
const PORTA_Y: [f32; 11] = [
    332.9, 267.6, 219.8, 172.5, 123.0, 68.16, 36.52, 17.76, 7.516, 2.415, 0.1219,
];
static PORTA_RATE: Law = Law {
    x: &PORTA_X,
    y: &PORTA_Y,
};
/// Semitones a second.
pub(crate) fn porta_rate(t: i32) -> f64 {
    if t <= 0 {
        1e9
    } else {
        log_between(&PORTA_RATE, 1, t)
    }
}

// The saturators (va-round7 X1, va-coverage-2026-11-22 S, va-sat-drive-2026-12-16):
// Filter 1 and filter 2 share one memoryless waveshaper over the full drive range 0-80 (a filter's acts only where the filter does;
// thru: none): z = g_in(d) x, s = z / sqrt(1 + z^2), y = (g_small(d) / g_in(d)) (s + 0.25 s^2 - dc), x the filter's output over a single
// sine at oscillator level 511 (1.1663 in engine units). For small z (drive 1-32), this reduces to g_small(d) (x + a2 x^2 - dc) with
// a2 = 0.25 g_in(d). Above 32, g_in(d) = 0.104285 * 2^((d - 32) / 8) (exact 6.0206 dB per 8 steps, verified across drives 33-80 and
// oscillator levels 64, 128, 256, 511 and 2-osc in phase: compression within 0.05 dB and harmonics h2-h6 within ~0.1 dB; filter 2 and
// F1+F2 in series match within 0.03 dB on gain and 0.3 dB on h2-h4). g_small(d) is not monotonic in the drive, so every drive 0-80 has
// its own measured small-signal gain (0-31 from X1 / S; 32-80 measured at low amplitude with the tiny compression backed out).
// The amplitude saturator (after the amplitude EG and filter out levels, before the amplitude level; verified 2026-12-17 across
// drives 32-80, oscillator levels 64/160/300/511, amplitude level 300, sustain 128/256, filter 1 out level 80, and series F1=48+A=64)
// shares the same waveshaper shape with its own input scale, asymmetry and input clamp: z = clamp(g_in(d) x, -16/3, 16/3),
// s = z / sqrt(1 + z^2), y = (g_small(d) / g_in(d)) (s + 0.116133 s^2 - dc), with g_in(32) = 0.145096 doubling every 8 drive steps
// (0.0139 dB RMS, max 0.068 dB across 191 harmonic readings on h2-h6; small-signal gains match osc level 160 and 511 within 0.009 dB).
pub(crate) const SAT_DRIVES: usize = 81; // 0-80
const SAT_LOW_DRIVES: usize = 33; // 0-32: quadratic a2 knots
const SAT_FILT_DB: [f32; 81] = [
    0.0, 0.07, 0.166, 0.309, 0.537, 0.785, 0.984, 1.07, 1.165, 1.247, 1.281, 1.316, 1.131, 0.926, 0.839, 1.072, 1.298,
    1.378, 1.288, 1.198, 0.908, 0.603, 0.53, 0.727, 0.906, 1.09, 1.231, 1.369, 1.509, 1.589, 1.581, 1.573, 1.594,
    1.727, 1.908, 2.089, 2.268, 2.447, 2.612, 2.546, 2.483, 2.414, 2.347, 2.281, 2.334, 2.529, 2.722, 2.912, 3.105,
    3.297, 3.449, 3.581, 3.713, 3.846, 3.976, 4.111, 4.243, 4.382, 4.514, 4.649, 4.782, 5.060, 5.497, 5.931, 6.368,
    6.805, 7.349, 7.981, 8.615, 9.247, 9.881, 10.446, 10.980, 11.517, 12.145, 12.806, 13.467, 14.128, 14.780, 15.432,
    16.085,
];
const SAT_FILT_A2: [f32; 33] = [
    0.0, 0.00181, 0.00188, 0.00216, 0.00224, 0.00257, 0.0028, 0.00291, 0.00318, 0.00363, 0.00396, 0.00431, 0.00448,
    0.00513, 0.0056, 0.00581, 0.00633, 0.00726, 0.00791, 0.00862, 0.0094, 0.01025, 0.01117, 0.01159, 0.01328, 0.01448,
    0.01578, 0.01721, 0.01876, 0.02044, 0.02228, 0.02427, 0.02644,
];
const SAT_FILT_IN32: f64 = 0.104285; // g_in(32) in reference sine units (a2 = 0.25 * g_in); doubles every 8 drive steps
const SAT_AMP_DB: [f32; 81] = [
    0.0, 0.050, 0.148, 0.272, 0.363, 0.481, 0.544, 0.579, 0.609, 0.644, 0.675, 0.714, 0.768, 0.807, 0.827, 0.859,
    0.878, 0.889, 0.909, 1.103, 1.291, 1.484, 1.617, 1.716, 1.787, 1.588, 1.291, 0.995, 1.026, 1.080, 1.133, 1.189,
    1.311, 1.437, 1.610, 1.786, 1.959, 2.134, 2.305, 2.521, 2.739, 2.952, 3.166, 3.382, 3.595, 3.823, 4.058, 4.292,
    4.529, 4.764, 4.971, 5.180, 5.388, 5.596, 5.802, 6.101, 6.459, 6.813, 7.170, 7.528, 7.896, 8.345, 8.794, 9.244,
    9.691, 10.139, 10.666, 11.201, 11.737, 12.274, 12.863, 13.457, 14.044, 14.639, 15.279, 15.917, 16.561, 17.231,
    17.899, 18.571, 19.238,
];
const SAT_AMP_A2: [f32; 33] = [
    0.0, 0.00115, 0.00124, 0.00137, 0.00148, 0.00162, 0.00177, 0.00191, 0.00209, 0.00229, 0.0025, 0.00273, 0.00295,
    0.00324, 0.00354, 0.00383, 0.00417, 0.00458, 0.00499, 0.00545, 0.00594, 0.00647, 0.00705, 0.00763, 0.00838,
    0.00914, 0.00996, 0.01085, 0.01182, 0.01287, 0.01401, 0.01526, 0.01661,
];
const SAT_AMP_IN32: f64 = 0.145096; // g_in(32) in reference sine units; doubles every 8 drive steps
const SAT_AMP_ALPHA: f64 = 0.116133; // quadratic asymmetry weight on s^2 (a2 = alpha * g_in at small signal)
pub(crate) const SAT_UNIT: f64 = 1.1663; // the engine's single sine at oscillator level 511, filter open
fn sat_in(drive: usize, low: f64, in32: f64) -> f64 {
    match drive {
        0 => 0.0,
        d if d < SAT_LOW_DRIVES => low,
        d => in32 * ((d as f64 - 32.0) / 8.0).exp2_(),
    }
}
/// A filter saturator's input scale (engine units) and small-signal gain.
pub(crate) fn sat_filter(drive: usize) -> (f32, f32) {
    let low = 4.0 * f64::from(SAT_FILT_A2[drive.min(SAT_LOW_DRIVES - 1)]);
    let g_in = sat_in(drive, low, SAT_FILT_IN32);
    ((g_in / SAT_UNIT) as f32, db(f64::from(SAT_FILT_DB[drive])) as f32)
}
/// The amplitude saturator's input scale (reference sine units) and small-signal gain.
pub(crate) fn sat_amp(drive: usize) -> (f64, f64) {
    let low = f64::from(SAT_AMP_A2[drive.min(SAT_LOW_DRIVES - 1)]) / SAT_AMP_ALPHA;
    let g = if drive > 0 { gain(SAT_AMP_DB[drive]) } else { 1.0 };
    (sat_in(drive, low, SAT_AMP_IN32), g)
}

// Unison (va-round8 U: a sine at keys 60, 84 and 96, each copy's partial read in the left and right channels; va-round7 X1 for the values
// the parts use): mode 1 is two copies at -/+ the detune in cents (0-15: within 0.07 cent), each 3.01 dB down (1 / sqrt 2); mode 2 four at
// -2, -2/3, +2/3 and +2 times it (within 0.06 cent), each 6.02 dB down. The flat copies sit left, the sharp right: the near channel at the
// copy's level, the far one attenuated by the spread (dB at spread 0-15, read within 0.01 dB; mode 2's inner copies as mode 1's at 2/3 of the
// spread, its outer ones at twice it; past -60 dB, under the method's floor, silent). The same at every key; a glide moves the copies together.
#[rustfmt::skip]
pub(crate) const UNI_FAR_DB: [[f32; 16]; 3] = [
    [0.0, 0.0, -0.38, -0.38, -0.75, -1.50, -1.88, -2.63, -3.39, -4.51, -5.64, -6.77, -8.66, -10.16, -12.42, -14.68], // mode 1
    [0.0, 0.0, 0.0, -0.38, -0.38, -0.75, -0.75, -1.13, -1.51, -1.88, -2.26, -3.01, -3.39, -4.14, -4.89, -5.65], // mode 2 inner
    [0.0, -0.38, -0.75, -1.88, -3.39, -5.65, -8.65, -12.42, -17.66, -26.28, -44.97, -200.0, -200.0, -200.0, -200.0, -200.0], // mode 2 outer
];

// The pan box (118; va-coverage-2026-11-22 P: a sine at key 60, the wheel stepping through a +32 and a -32 box): a balance, 128 steps at
// a full box within +-64 (trunc(sum x 128 / 8192)); the near side at its level, the far side (left for a positive sum) down by this table
// of the steps (dB; 63 and 64 silent). Each step's reading is the stepped level's plateau (the still takes at the wheel's 48 and 96 equal
// it within 0.001 dB; the negative sweep's mirror equals the positive's at every step)
const PAN_DB: [f32; 65] = [
    0.0, 0.0, 0.0, 0.0, 0.0, -0.376, -0.376, -0.376, -0.376, -0.376, -0.753, -0.753, -0.753, -1.129, -1.129, -1.505,
    -1.505, -1.881, -1.881, -2.258, -2.258, -2.634, -3.01, -3.387, -3.387, -3.763, -4.139, -4.515, -4.892, -5.268,
    -5.644, -6.021, -6.397, -6.773, -7.526, -7.902, -8.655, -9.031, -9.783, -10.16, -10.912, -11.665, -12.417, -13.17,
    -13.923, -14.675, -15.804, -16.557, -17.685, -18.814, -20.319, -21.448, -22.953, -24.835, -26.34, -28.598, -30.856,
    -33.49, -36.5, -40.639, -45.531, -52.68, -64.721, -200.0, -200.0,
];
pub(crate) fn pan_far(steps: usize) -> f32 {
    let far = PAN_DB[steps];
    if far <= -200.0 {
        0.0
    } else {
        db(f64::from(far)) as f32
    }
}

// va-round5 F1: every type is a cascade of the reference's sections (kernel.rs filter_run, filter_control), read within 0.001 dB on a
// 32.7 Hz saw's harmonics against thru. The cutoff law gives the reference's fc (Hz) at each raw value (F3: LPF12 every 8 raw
// steps, its F and q fitted within 0.001 dB); a section's undamped coefficient is Ft = 2 sin(pi fc / 44100), its damping
// q = 2^(1 - r / 32) at resonance r (r 64 / 128 / 192 / 255: 0.5 / 0.125 / 0.031 / 0.0079, within 1 %), F = Ft (1 - min(q, 1) Ft / 4)
// (within 0.4 % over every cutoff and resonance), q at most max(1, 3 - 2F) (864-1023 at r < 32), and the resonant low-pass section
// carries a one-zero (1 - k) lp[n] + k lp[n - 1] with k = max(0, fc / 44100 - 0.5 q^2); a one-pole's c = 1 - e^(-2 pi fc / 44100)
// (LPF6 and LPF18 at 540-960 within 0.3 %). The filter EG adds 0.5 semitone of fc a depth step (F2: depth 300 at 540 sounds at
// 22.0 semitones over the static cutoff).
static FC: Law = Law { x: &FC_X, y: &FC_Y };
pub(crate) fn filter_fc(raw: i32) -> f64 {
    log_between(&FC, 1, raw)
}
/// The cutoff as semitones re 1 Hz.
pub(crate) fn cut_semi(raw: i32) -> f32 {
    (12.0 * filter_fc(raw).log2_()) as f32
}

// Part velocity curve (va-vkm-2026-12-16: 16 depth/offset combinations x 9 velocities, 0.026 dB RMS, max 0.092 dB;
// verified on both amplitude and filter cutoff velocity sensitivities): transforms incoming MIDI velocity v (0..127)
// before all velocity sensitivities: v' = clamp(v * depth / 64 + (offset - 64) * 2, 0, 127).
pub(crate) fn vel_curve(v: usize, depth: i32, offset: i32) -> f64 {
    (v as f64 * (f64::from(depth) / 64.0) + f64::from(offset - 64) * 2.0).clamp(0.0, 127.0)
}

// Level velocity sensitivity (va-coverage-2026-11-22 G; extended to 1..511 in va-vkm-2026-12-16; confirmed identical on
// Osc1/2/3 out level in 2026-12-17 across -255..+255 and levels 300/511, 0.105 dB RMS; on the noise's out
// level across 11 sensitivities 1..511 x 9 velocities, within 0.6 dB down to -24 dB): the gain is the amplitude level
// law's at x = 511 - c u against its value at 511, where u = 127 - v' for a positive sensitivity s (raw - 256), or v'
// for a negative one (v' after PartVelocitySensitivityDepth/Offset). Slope c by |s|: for |s| <= 128,
// c = (|s| / 32) * scale; for |s| > 128, c = (512 / (256 - |s|)) * scale, with scale = 128/127 for s > 0 and 1 for s < 0
// (288 readings across +128..+255 and -144..-255 down to -40 dB: 0.097 dB RMS; under the level law's 56, (x / 511)^2).
pub(crate) fn level_velocity_law(sens: i32, curve: &[f64; 128]) -> [f32; 128] {
    let top = f64::from(AMP_LEVEL.at(511.0));
    let a = f64::from(sens.abs());
    let scale = if sens > 0 { 128.0 / 127.0 } else { 1.0 };
    let k = if a <= 128.0 { a / 32.0 } else { 512.0 / (256.0 - a) } * scale;
    curve.map(|ve| {
        let u = match sens {
            0 => 0.0,
            s if s > 0 => 127.0 - ve,
            _ => ve,
        };
        let x = 511.0 - k * u;
        let g = if x >= 56.0 {
            db(f64::from(AMP_LEVEL.at(x as f32)) - top)
        } else if x > 0.0 {
            (x / 511.0) * (x / 511.0)
        } else {
            0.0
        };
        g as f32
    })
}

// Amplitude level key follow (va-coverage-2026-11-22 H; ceiling verified across amplitude levels 128-511 and with
// velocity sensitivity in va-vkm-2026-12-16): dB = -slope (key - 60), linear in the key (within 0.02 dB); the combined
// velocity + key-follow gain stops at the amplitude level's top (511: amp_headroom = level(511) / level(AmplitudeLevel)).
const KEY_AMP_X: [f32; 7] = [0.0, 8.0, 16.0, 32.0, 64.0, 96.0, 127.0];
const KEY_AMP_SLOPE: [f32; 7] = [0.0, 0.03129, 0.06263, 0.12538, 0.2508, 0.37617, 0.5019];
pub(crate) fn amp_key_law(follow: i32) -> [f32; 128] {
    let slope = f64::from(interpolate(&KEY_AMP_X, &KEY_AMP_SLOPE, follow as f32));
    core::array::from_fn(|k| db(-slope * (k as f64 - 60.0)) as f32)
}
pub(crate) fn amp_headroom(level: i32) -> f32 {
    db(f64::from(AMP_LEVEL.at(511.0) - AMP_LEVEL.at_raw(level))) as f32
}

/// An envelope time's (seconds) one-pole coefficient: log2, per frame.
fn log2_coef(tau: f64, sr: f64) -> f64 {
    -1.0 / (tau * sr * 2f64.ln_())
}

/// An envelope of these times (seconds) and sustain (0..1).
pub(crate) fn envelope(
    attack: f64,
    decay: f64,
    sustain: f64,
    release: f64,
    sr: f64,
    m: &crate::sound::ModelParams,
) -> Env {
    Env {
        la: log2_coef(attack * m.env_attack_scale, sr) as f32,
        ld: log2_coef(decay * m.env_decay_scale, sr) as f32,
        lr: log2_coef(release, sr) as f32,
        lr_low: log2_coef(release / m.low_release_rate, sr) as f32,
        sustain: sustain as f32,
        end_high: db(END_HIGH_DB) as f32,
        end_low: db(END_LOW_DB) as f32,
        threshold: m.release_threshold as f32,
    }
}

pub(crate) fn attack_tau(raw: i32) -> f64 {
    f64::from(if raw >= 100 {
        laws::AMP_ATTACK.at_raw(raw)
    } else {
        SHORT_ATTACK.at_raw(raw.min(96))
    })
}
// Filter EG decay and release share one law (va-round3 R2 FD_/FR_: equal within 1 % at 176, 208, 232 and 255): the
// generated tables to 208, then 220-255 fitted on the first 15-70 % of the segment (a saw through LPF24 read against a static
// depth bank, reference against reference; the method reads the engine's own law back within 1 % at 176-208). Under 144 the
// amplitude decay's table stands in (not covered). Past 70 % of the way the reference runs slower than one exponential
// (at 144: 0.13 of the way left at 0.3 s against 0.02): not modelled (docs/acceptance.md).
const FEG_TIME_X: [f32; 21] = [
    144.0, 148.0, 152.0, 156.0, 160.0, 164.0, 168.0, 172.0, 176.0, 180.0, 184.0, 188.0, 192.0, 196.0, 200.0, 204.0,
    208.0, 220.0, 232.0, 244.0, 255.0,
];
const FEG_TIME_Y: [f32; 21] = [
    0.09438556, 0.1122494, 0.1335085, 0.1620045, 0.1965986, 0.2289998, 0.2667505, 0.3229769, 0.3910709, 0.4566108,
    0.5331451, 0.6455899, 0.7817613, 0.9128375, 1.065898, 1.292156, 1.566451, 2.614, 4.278, 7.237, 12.153,
];
static FEG_TIME: Law = Law {
    x: &FEG_TIME_X,
    y: &FEG_TIME_Y,
};
// Under 144 (va-round7 E1: a saw at key 84 through LPF24 at 650 read against a static depth bank at the same key, 2.5 ms frames, the
// first 15-70 % of the segment from its peak, two takes each within 3 %): 100 / 104 / 110 / 117 / 120 / 126 / 133 / 138 -> 14.6 / 16.7 /
// 23.6 / 29.4 / 34.0 / 46.1 / 59.4 / 73.6 ms; the knots are the amplitude decay's table scaled by the reference's reading over the engine's
// through the same analysis (which reads the engine's law within 1 %).
const FEG_DECAY_LOW_X: [f32; 9] = [100.0, 104.0, 110.0, 117.0, 120.0, 126.0, 133.0, 138.0, 144.0];
const FEG_DECAY_LOW_Y: [f32; 9] = [
    0.01440, 0.01669, 0.02399, 0.02991, 0.03414, 0.04691, 0.05998, 0.07421, 0.09438556,
];
static FEG_DECAY_LOW: Law = Law {
    x: &FEG_DECAY_LOW_X,
    y: &FEG_DECAY_LOW_Y,
};
const AMP_REL_LOW_X: [f32; 9] = [0.0, 16.0, 32.0, 48.0, 64.0, 80.0, 96.0, 104.0, 112.0];
const AMP_REL_LOW_Y: [f32; 9] = [
    0.000652, 0.000992, 0.001509, 0.002294, 0.00377, 0.00629, 0.01212, 0.01736, 0.02432072,
];
static AMP_REL_LOW: Law = Law {
    x: &AMP_REL_LOW_X,
    y: &AMP_REL_LOW_Y,
};
pub(crate) fn amp_release_tau(raw: i32) -> f64 {
    f64::from(if raw < 112 {
        AMP_REL_LOW.at_raw(raw)
    } else {
        laws::AMP_RELEASE.at_raw(raw)
    })
}
// Amplitude EG decay under 100 (measured 2026-12-17, 2093 Hz sine, 0..112): shares AMP_REL_LOW (0..96, Ageing=100 mean; 64: 3.75 vs
// 3.77 ms, 80: 6.28 vs 6.29 ms, 96: 12.45 vs 12.12 ms, 100: 14.15 vs 14.05 ms), spliced smoothly to AMP_DECAY at 100.
const AMP_DECAY_LOW_X: [f32; 8] = [0.0, 16.0, 32.0, 48.0, 64.0, 80.0, 96.0, 100.0];
const AMP_DECAY_LOW_Y: [f32; 8] = [
    0.000652, 0.000992, 0.001509, 0.002294, 0.00377, 0.00629, 0.01212, 0.01405376,
];
static AMP_DECAY_LOW: Law = Law {
    x: &AMP_DECAY_LOW_X,
    y: &AMP_DECAY_LOW_Y,
};
pub(crate) fn amp_decay_tau(raw: i32) -> f64 {
    f64::from(if raw < 100 {
        AMP_DECAY_LOW.at_raw(raw)
    } else {
        laws::AMP_DECAY.at_raw(raw)
    })
}
pub(crate) fn feg_decay_tau(raw: i32) -> f64 {
    match raw {
        144.. => f64::from(FEG_TIME.at_raw(raw)),
        100.. => f64::from(FEG_DECAY_LOW.at_raw(raw)),
        _ => amp_release_tau(raw),
    }
}
// The filter EG's release under 128 is the amplitude's (va-round8 R2 and R: a 2093 Hz sine through LPF24 at 500 with depth 352, its level
// read as the EG's level through a static depth bank; 55 / 60 / 64 / 70 / 80 (12 notes) / 100 / 128 (4) -> 2.77 / 3.27 / 3.90 / 4.85 /
// 6.72 / 13.98 / 47.4 ms against the amplitude's law 2.94 / 3.40 / 3.77 / 4.72 / 6.29 / 14.74 / 46.1; under 55 the filter's own response
// hides the EG, not resolved).
pub(crate) fn feg_release_tau(raw: i32) -> f64 {
    match raw {
        144.. => f64::from(FEG_TIME.at_raw(raw)),
        128.. => f64::from(laws::FEG_RELEASE.at_raw(raw)),
        _ => amp_release_tau(raw),
    }
}
// Minimum-voice release time (fastest of the 16 voices, independent of Ageing; va-aging-2026-12-16): piecewise-linear in
// rate (1 / tau) per 16-step octave anchored at raw 64 -> 2.900 ms (raw 0 / 32 / 55 / 64 / 80 / 96 / 100 / 112 ->
// 0.181 / 0.725 / 1.856 / 2.900 / 5.800 / 11.60 / 13.26 / 23.20 ms, matching the reference's minimum voice within 1.8 %).
pub(crate) fn release_base_tau(raw: i32) -> f64 {
    if raw >= 128 {
        return amp_release_tau(raw);
    }
    let octave = raw / 16;
    let frac = f64::from(raw - 16 * octave) / 16.0;
    let rate_hi = (1000.0 / 2.900) * f64::from(1 << (8 - octave)) / 16.0;
    1.0 / (rate_hi * (1.0 - 0.5 * frac))
}

// Ageing (va-aging-2026-12-16): deterministic 16-voice release-time spread for amp and filter EGs. The fastest voice keeps
// the base release time tau0(raw); the slowest adds dtMax = 0.905 ms x (3 - ageing / 100) (2.715 / 1.810 / 0.905 ms at
// ageing 0 / 100 / 200, 3:2:1). Across ranks k = 0..15, each voice's release index is raw + floor((k / 15) x (rawMax - raw)),
// quantized to integer raw steps (so the spread vanishes once a single raw step exceeds dtMax: raw >= 128 at ageing >= 100,
// raw >= 144 at all ageing). No libm calls (safe at control rate).
/// The release coefficients of the 16 ranks; none when the spread is under a raw step.
pub(crate) fn release_age_rates(raw: i32, ageing: u8, inv_sr_ln2: f32) -> Option<[f32; 16]> {
    let raw = raw.max(0) as usize;
    if raw >= 144 {
        return None;
    }
    let inv = &law_tables().inv_tau_rel_base;
    let dt_max = 0.000905 * (3.0 - f32::from(ageing.min(200)) * 0.01);
    let target = 1.0 / inv[raw] + dt_max;
    let mut hi = raw + 1;
    while hi < 255 && 1.0 / inv[hi] < target {
        hi += 1;
    }
    let (t_lo, t_hi) = (1.0 / inv[hi - 1], 1.0 / inv[hi]);
    let frac = if t_hi > t_lo {
        (target - t_lo) / (t_hi - t_lo)
    } else {
        0.0
    };
    let span = (hi - 1 - raw) as f32 + frac.clamp(0.0, 1.0);
    (span >= 1.0).then(|| {
        core::array::from_fn(|k| {
            let step = ((k as f32 * span) * (1.0 / 15.0) + 1e-6) as usize;
            -inv_sr_ln2 * inv[(raw + step).min(255)]
        })
    })
}

// Curves (the box's curve bank 0): 0 the linear one (Standard, parameter 5: c = s, 1024 at 1023); the others measured at the
// mod wheel's 128 values (data/curves.rs: each wheel value v at curve_knot(v)), straight between. They replace six 17-point tables
// (va-round3 R1 V_*: the wheel at 0, 8, ..., 120, 127 through a box on the pitch LFO's depth, c read back to +-5 of 1024), which
// the 128-point readings match at those points within 6 of 1024; between them the old straight lines were off by up to 197.
pub struct CurveDef {
    pub kind: u8,
    pub p1: u8,
    pub p2: u8,
    pub y: [i16; 128],
}
/// The mod wheel's value v (0-127) as a box source, the 7-bit map (va-round5 C1): 8 v up to 64, then 512 + (v - 64) 512 / 63.
pub fn curve_knot(v: usize) -> f32 {
    if v <= 64 {
        (8 * v) as f32
    } else {
        512.0 + (v - 64) as f32 * (512.0 / 63.0)
    }
}
/// The user curves' (bank 1) kinds in `CURVES`: this and their type, past the preset bank's 0-31.
pub(crate) const USER_CURVES: u8 = 32;
/// The curve of these box parameters; none if it was not measured. Parameter 2 shapes every type but 0, 10, 16 and 17, which
/// read the same whatever it is (measured).
pub fn find_curve(bank: i32, kind: i32, p1: i32, p2: i32) -> Option<usize> {
    let kind = match bank {
        0 => kind,
        1 => i32::from(USER_CURVES) + kind,
        _ => return None,
    };
    if (kind, p1) == (0, 5) {
        return Some(0);
    }
    let p2 = if matches!(kind, 0 | 10 | 16 | 17) { 0 } else { p2 };
    let place = CURVES[1..].binary_search_by_key(&(kind, p1, p2), |c| (c.kind.into(), c.p1.into(), c.p2.into()));
    place.ok().map(|k| k + 1)
}
/// Curve `id` at a source's value (0..1023). Control rate.
pub fn curve_at(id: usize, s: f32) -> f32 {
    if id == 0 {
        return if s >= 1023.0 { 1024.0 } else { s };
    }
    let y = &CURVES[id].y;
    // the wheel value at or below s (the 7-bit map's inverse), then straight to the next
    let t = if s <= 512.0 {
        s * 0.125
    } else {
        64.0 + (s - 512.0) * (63.0 / 512.0)
    };
    let mut v = (t as usize).min(126);
    if v < 126 && s >= curve_knot(v + 1) {
        v += 1;
    }
    let x0 = curve_knot(v);
    let u = (s - x0) / (curve_knot(v + 1) - x0);
    f32::from(y[v]) + f32::from(y[v + 1] - y[v]) * u.clamp(0.0, 1.0)
}

/// A box destination's span (raw steps at a full box) and raw range.
pub struct DestDef {
    pub span: i16,
    pub lo: i16,
    pub hi: i16,
}
impl DestDef {
    /// The raw steps of a box sum, toward zero, as the reference.
    #[inline(always)]
    fn steps(&self, total: f32) -> i32 {
        (total.clamp(-8192.0, 8192.0) * f32::from(self.span) * (1.0 / 8192.0)) as i32
    }
    #[inline(always)]
    fn limit(&self, raw: i32) -> i16 {
        // (not `clamp`: its check of the bounds keeps the loop over every destination from vectors)
        raw.max(self.lo.into()).min(self.hi.into()) as i16
    }
}
// Each destination's span (raw steps at a full box) and raw range (va-round3 R1: the box law; the spans are the
// reference's, read back from the boxes' effect on the pitch LFO's depth (247), the cutoff (1023), the filter EG's depth (192)
// and decay (255)).
pub static DEST_DEFS: [DestDef; DESTS] = {
    const fn def(span: i16, lo: i16, hi: i16) -> DestDef {
        DestDef { span, lo, hi }
    }
    let mut d = [const { def(0, 0, 0) }; DESTS];
    d[PITCH_DEPTH1] = def(247, 0, 494);
    d[PITCH_DEPTH2] = def(247, 0, 494);
    d[PITCH_DEPTH3] = def(247, 0, 494);
    d[OSC_LEVEL1] = def(511, 0, 511);
    d[OSC_LEVEL2] = def(511, 0, 511);
    d[OSC_LEVEL3] = def(511, 0, 511);
    // both filters' cutoff, EG depth and resonance
    d[CUTOFF] = def(1023, 0, 1023);
    d[CUTOFF2] = def(1023, 0, 1023);
    d[FEG_DEPTH] = def(192, -192, 192);
    d[FEG_DEPTH2] = def(192, -192, 192);
    d[RESO] = def(255, 0, 255);
    d[RESO2] = def(255, 0, 255);
    d[FEG_ATTACK] = def(255, 0, 255);
    d[FEG_DECAY] = def(255, 0, 255);
    d[FEG_RELEASE] = def(255, 0, 255);
    // the pitch EG's: half a box (ratio 32) +128 as the filter EG's (va-anx-gaps-2026-12-24 B: attack 100 +32 sounds as 227-228,
    // 228 -32 as 100-101, release 100 +32 as 228)
    d[PEG_ATTACK] = def(255, 0, 255);
    d[PEG_RELEASE] = def(255, 0, 255);
    d[AMP_ATTACK] = def(255, 0, 255);
    d[AMP_DECAY] = def(255, 0, 255);
    d[AMP_RELEASE] = def(255, 0, 255);
    // va-round6 A1: the pulse width (255), the filter LFO's depth (192), the pitch LFO's speed (415), the oscillators' frequency
    // (3600 cents: 36 semitones at a full box)
    d[PW1] = def(255, 0, 255);
    d[PW2] = def(255, 0, 255);
    d[PW3] = def(255, 0, 255);
    d[LFO_CUT_DEPTH] = def(192, 64, 448);
    d[LFO_CUT_DEPTH2] = def(192, 64, 448);
    d[dest::LFO_SPEED] = def(415, 0, 415);
    d[FREQ1] = def(3600, -3600, 3600);
    d[FREQ2] = def(3600, -3600, 3600);
    d[FREQ3] = def(3600, -3600, 3600);
    // the portamento time: 128 at a full box (va-anx-last16-2026-12-25 P: +8 from 33 glides as 49, +24 from 49 as 97, +64 bipolar from 6 as
    // 70; 127 was one step short); a glide follows it (kernel.rs)
    d[PORTA] = def(128, 0, 127);
    // va-coverage-2026-11-22 A: the part's pitch, a cent an output unit (+-8192 cents at the box sum's limit)
    d[PITCH] = def(8192, -8192, 8192);
    // va-coverage-2026-11-22 B: every LFO's speed (119), 415 at a full box, added to each LFO's own (401's after its steps)
    d[LFO_ALL] = def(415, -415, 415);
    // va-coverage-2026-11-22 C: the amplitude LFO's depth (150), 127 at a full box within its range
    d[AMP_LFO] = def(127, 1, 255);
    // va-coverage-2026-11-22 D: the unison detune and spread (375, 376), 16 at a full box within 0-15
    d[UNI_DET] = def(16, 0, 15);
    d[UNI_SPREAD] = def(16, 0, 15);
    // va-coverage-2026-11-22 P: the pan (118), 128 steps at a full box within +-64
    d[PAN] = def(128, -64, 64);
    // va-round7 A2: the oscillators' wave (4 steps at a full box, rounded half away from zero: box_raw)
    d[WAVE1] = def(4, 0, 4);
    d[WAVE2] = def(4, 0, 4);
    d[WAVE3] = def(4, 0, 4);
    // va-coverage-2026-11-22 F: mono/poly (53, 0 mono, 1 poly), moved by a box sum past half a full box (box_raw), read at a note-on
    d[MONO] = def(1, 0, 1);
    // va-units-2026-12-14 S: each oscillator's sync pitch (128), 192 at a full box within 0-192
    d[SYNC1] = def(192, 0, 192);
    d[SYNC2] = def(192, 0, 192);
    d[SYNC3] = def(192, 0, 192);
    // V: its EG and LFO depths (129, 130)
    d[SYNC_EG1] = def(192, 64, 448);
    d[SYNC_EG2] = def(192, 64, 448);
    d[SYNC_EG3] = def(192, 64, 448);
    d[SYNC_LFO1] = def(192, 64, 448);
    d[SYNC_LFO2] = def(192, 64, 448);
    d[SYNC_LFO3] = def(192, 64, 448);
    // V: oscillators 1-2's FM level (134), 255 at a full box within 0-255 (+16 / +32 / +16 at half the wheel / -32 within a step)
    d[FM1] = def(255, 0, 255);
    d[FM2] = def(255, 0, 255);
    // U: the noise level (138, +16 / +32 / -32 from 256 -> 383 / 511 / silent) and tone (137, +16 from 64 sounds as 96)
    d[NOISE] = def(511, 0, 511);
    d[NOISE_TONE] = def(127, 0, 127);
    // V: oscillators 1-2's ring level (135), 255 at a full box (+16 / +32 from 64 -> 127 / 191)
    d[RING1] = def(255, 0, 255);
    d[RING2] = def(255, 0, 255);
    // W: each oscillator's wave shaper (131), 255 at a full box (+16 / +32 / -16 -> 127 / 191 / 65)
    d[SHAPER1] = def(255, 0, 255);
    d[SHAPER2] = def(255, 0, 255);
    d[SHAPER3] = def(255, 0, 255);
    // filter 1-2 saturator drive (146), 80 at a full box within 0-80 (+8 / +12 / -8 / -16 from 16 -> 26 / 31 / 6 / 0, +8 / +16 from 0 -> 10 / 20)
    d[SAT1] = def(80, 0, 80);
    d[SAT2] = def(80, 0, 80);
    // the oscillators' pulse width LFO depth (127), 127 at a full box within 1-255 (+16 / +32 / +64 / -32 from 128, -16 from 160)
    d[PW_LFO1] = def(127, 1, 255);
    d[PW_LFO2] = def(127, 1, 255);
    d[PW_LFO3] = def(127, 1, 255);
    // va-anx-gaps-2026-12-24 B, W: the oscillators' pulse width EG depth (126) and wave shaper EG depth (132), in half steps
    // (`half_steps`): half a box sounds between the statics +63 and +64; the wave shaper LFO depth (133), 127 at a full box
    let mut n = 0;
    while n < 3 {
        d[PW_EG1 + n] = def(254, -254, 254);
        d[SHAPER_EG1 + n] = def(254, -254, 254);
        d[SHAPER_LFO1 + n] = def(127, 1, 255);
        d[PLFO_DEPTH1 + n] = def(128, 0, 127);
        n += 1;
    }
    // M: the wave folder (406: +8 / +16 / +32 from 64 sound as 95 / 127 / 191, -8 as 33), its EG depth (407, in half steps: +-8, +16, +32
    // between two statics each), LFO depth (408) and texture (409, as 406), the modifier LFO's speed (403: +8 / +16 from 176 run at
    // 227's and 279's)
    d[FOLD] = def(255, 0, 255);
    d[FOLD_EG] = def(254, -254, 254);
    d[FOLD_LFO] = def(127, 1, 255);
    d[FOLD_TEXTURE] = def(255, 0, 255);
    d[MOD_LFO_SPEED] = def(415, 0, 415);
    // the modifier EG's release (413), as the pitch EG's
    d[MEG_RELEASE] = def(255, 0, 255);
    // P: the part LFO's speed (56), 64 at a full box, and depths (57-59, above), 128
    d[PLFO_SPEED] = def(64, 0, 63);
    d
};
/// The destinations held in half raw steps about 128: the EG depths of the pulse width, the wave shaper and the wave folder.
fn half_steps(d: usize) -> bool {
    matches!(d, PW_EG1..=SHAPER_EG3 | FOLD_EG)
}
/// A destination's value held for a patch's raw value.
pub(crate) fn dest_of_raw(d: usize, raw: i32) -> i32 {
    match d {
        FEG_DEPTH | FEG_DEPTH2 => raw - 256,
        d if half_steps(d) => 2 * (raw - 128),
        _ => raw,
    }
}
/// A destination's span in the patch's raw steps.
pub(crate) fn raw_span(d: usize) -> f32 {
    f32::from(DEST_DEFS[d].span) * if half_steps(d) { 0.5 } else { 1.0 }
}

/// What a box destination belongs to: its list's entries are oscillators 1-3's or filters 1-2's, or one of the whole sound's.
#[derive(Clone, Copy, PartialEq)]
pub(crate) enum Unit {
    Osc,
    Filter,
    Sound,
    /// Only with portamento on.
    Porta,
    /// Only with more than one unison copy.
    Unison,
}
/// The core's destinations of the reference's destination number `d`; none if the core does not move it.
pub(crate) fn box_dest(d: i32) -> Option<(Unit, &'static [usize])> {
    use refdest as r;
    Some(match d {
        r::PITCH_DEPTH => (Unit::Osc, &dest::PITCH_DEPTH),
        r::OSC_LEVEL => (Unit::Osc, &dest::OSC_LEVEL),
        r::PW => (Unit::Osc, &dest::PW),
        r::PW_LFO => (Unit::Osc, &dest::PW_LFO),
        r::FREQ => (Unit::Osc, &[FREQ1, FREQ2, FREQ3]),
        r::WAVE => (Unit::Osc, &[WAVE1, WAVE2, WAVE3]),
        r::SYNC => (Unit::Osc, &[SYNC1, SYNC2, SYNC3]),
        r::SYNC_EG => (Unit::Osc, &[SYNC_EG1, SYNC_EG2, SYNC_EG3]),
        r::SYNC_LFO => (Unit::Osc, &[SYNC_LFO1, SYNC_LFO2, SYNC_LFO3]),
        r::SHAPER => (Unit::Osc, &[SHAPER1, SHAPER2, SHAPER3]),
        r::FM => (Unit::Osc, &[FM1, FM2]),
        r::RING => (Unit::Osc, &[RING1, RING2]),
        r::CUTOFF => (Unit::Filter, &dest::CUTOFFS),
        r::FEG_DEPTH => (Unit::Filter, &dest::FEG_DEPTHS),
        r::RESO => (Unit::Filter, &dest::RESOS),
        r::SAT => (Unit::Filter, &[SAT1, SAT2]),
        r::LFO_CUT_DEPTH => (Unit::Filter, &dest::LFO_CUT_DEPTHS),
        r::FEG_ATTACK => (Unit::Sound, &[FEG_ATTACK]),
        r::FEG_DECAY => (Unit::Sound, &[FEG_DECAY]),
        r::FEG_RELEASE => (Unit::Sound, &[FEG_RELEASE]),
        r::PW_EG => (Unit::Osc, &[PW_EG1, PW_EG2, PW_EG3]),
        r::SHAPER_EG => (Unit::Osc, &[SHAPER_EG1, SHAPER_EG2, SHAPER_EG3]),
        r::SHAPER_LFO => (Unit::Osc, &[SHAPER_LFO1, SHAPER_LFO2, SHAPER_LFO3]),
        r::FOLD => (Unit::Sound, &[FOLD]),
        r::FOLD_EG => (Unit::Sound, &[FOLD_EG]),
        r::FOLD_LFO => (Unit::Sound, &[FOLD_LFO]),
        r::FOLD_TEXTURE => (Unit::Sound, &[FOLD_TEXTURE]),
        r::MOD_LFO_SPEED => (Unit::Sound, &[MOD_LFO_SPEED]),
        r::MEG_RELEASE => (Unit::Sound, &[MEG_RELEASE]),
        r::PLFO_SPEED => (Unit::Sound, &[PLFO_SPEED]),
        57 => (Unit::Sound, &[PLFO_DEPTH1]),
        58 => (Unit::Sound, &[PLFO_DEPTH2]),
        59 => (Unit::Sound, &[PLFO_DEPTH3]),
        r::PEG_ATTACK => (Unit::Sound, &[PEG_ATTACK]),
        r::PEG_RELEASE => (Unit::Sound, &[PEG_RELEASE]),
        r::AMP_ATTACK => (Unit::Sound, &[AMP_ATTACK]),
        r::AMP_DECAY => (Unit::Sound, &[AMP_DECAY]),
        r::AMP_RELEASE => (Unit::Sound, &[AMP_RELEASE]),
        r::PITCH_LFO_SPEED => (Unit::Sound, &[dest::LFO_SPEED]),
        r::PITCH => (Unit::Sound, &[PITCH]),
        r::LFO_ALL => (Unit::Sound, &[LFO_ALL]),
        r::AMP_LFO => (Unit::Sound, &[AMP_LFO]),
        r::MONO => (Unit::Sound, &[MONO]),
        r::PAN => (Unit::Sound, &[PAN]),
        r::NOISE => (Unit::Sound, &[NOISE]),
        r::NOISE_TONE => (Unit::Sound, &[NOISE_TONE]),
        r::PORTA => (Unit::Porta, &[PORTA]),
        r::UNI_DET => (Unit::Unison, &[UNI_DET]),
        r::UNI_SPREAD => (Unit::Unison, &[UNI_SPREAD]),
        _ => return None,
    })
}

/// The controller box destination of a key controller set's destination (1..58); none if the core does not move it.
pub(crate) fn key_dest_to_box_dest(kd: i32) -> Option<i32> {
    use refdest::*;
    Some(match kd {
        1 => PITCH,
        27 => PAN,
        28 => LFO_ALL,
        29 => WAVE,
        30 => PITCH_DEPTH,
        31 => PW,
        32 => PW_LFO,
        33 => SYNC,
        34 => SYNC_LFO,
        35 => SHAPER,
        36 => SHAPER_LFO,
        37 => FM,
        38 => RING,
        39 => OSC_LEVEL,
        40 => NOISE_TONE,
        41 => NOISE,
        42 => CUTOFF,
        43 => FEG_DEPTH,
        44 => LFO_CUT_DEPTH,
        45 => RESO,
        46 => SAT,
        47 => AMP_LFO,
        48 => UNI_DET,
        49 => UNI_SPREAD,
        50 => PITCH_LFO_SPEED,
        52 => MOD_LFO_SPEED,
        55 => FREQ,
        56 => FOLD,
        57 => FOLD_LFO,
        58 => FOLD_TEXTURE,
        _ => return None,
    })
}

/// A box's output at its curve's value `c`: within +-8192. `off` and `ratio` as in [`crate::sound::CtlBox`].
pub(crate) fn box_output(c: f32, off: f32, ratio: f32) -> f32 {
    ((c + off - 1024.0) * ratio * 0.125).clamp(-8192.0, 8192.0)
}

/// Destination `d`'s raw value: `stored` moved by its boxes' summed output. Control rate.
pub(crate) fn dest_raw(d: usize, stored: i32, total: f32) -> i16 {
    let def = &DEST_DEFS[d];
    let steps = match d {
        // rounded half away from zero (va-round7 A2: +-1024 of a box moves the wave a step)
        WAVE1..=WAVE3 => {
            let x = total.clamp(-8192.0, 8192.0) * (4.0 / 8192.0);
            (x + if x < 0.0 { -0.5 } else { 0.5 }) as i32
        }
        // a sum past half a full box either way moves it (F: -4160 turns poly to mono, -4096 and -2048 do not; +4096 from mono not, +8192 does)
        MONO => i32::from(total > 4096.0) - i32::from(total < -4096.0),
        _ => def.steps(total),
    };
    def.limit(stored + steps)
}

/// [`dest_raw`] of every destination: the plain ones in one loop without a branch, then the waves and mono/poly.
pub(crate) fn dest_raws(stored: &[i16; DESTS], total: &[f32; DESTS]) -> [i16; DESTS] {
    let mut raw = [0; DESTS];
    for (((raw, def), &stored), &total) in raw.iter_mut().zip(&DEST_DEFS).zip(stored).zip(total) {
        *raw = def.limit(i32::from(stored) + def.steps(total));
    }
    for d in [WAVE1, WAVE1 + 1, WAVE3, MONO] {
        raw[d] = dest_raw(d, i32::from(stored[d]), total[d]);
    }
    raw
}

fn fold_mix(raw: i16) -> f32 {
    let w = raw as u16;
    if w & 0x8000 != 0 {
        return 0.0;
    }
    (1.0 + f32::from(w & 0x7ff) * (1.0 / 2048.0)) / (1u32 << (16 - (w >> 11))) as f32
}
/// The wave folder's coefficients that follow its depth.
#[derive(Clone, Copy, Default)]
pub(crate) struct FoldCoef {
    pub dpt: f32,
    pub mix: f32,
    pub slope: f32,
    pub gain: f32,
}
/// The wave folder's constants the boxes move: its depth, its texture's coefficients, and what its EG and LFO add at their value 1.
#[derive(Clone, Copy, Default)]
pub(crate) struct FoldCtl {
    pub depth: i32,
    pub tex: [f32; 4],
    pub eg_dpt: f32,
    pub lfo_dpt: f32,
    pub eg_mix: f32,
    pub lfo_mix: f32,
}
/// At the destinations' raw values. Control rate.
pub(crate) fn fold_ctl(kind: u8, raw: &[i16; DESTS]) -> FoldCtl {
    let (eg, lfo) = (f32::from(raw[FOLD_EG]) * 0.5, f32::from(raw[FOLD_LFO] - 128));
    let (eg_step, lfo_step) = if kind != 0 {
        (0.01337 / 127.0, 0.00668 / 127.0)
    } else {
        (1.0 / 512.0, 1.0 / 1024.0)
    };
    FoldCtl {
        depth: raw[FOLD].into(),
        tex: fold_texture(raw[FOLD_TEXTURE] as usize),
        eg_dpt: eg * eg_step,
        lfo_dpt: lfo * lfo_step,
        eg_mix: -eg * (1.0 / 256.0),
        lfo_mix: -lfo * (1.0 / 512.0),
    }
}
pub(crate) fn fold_texture(t: usize) -> [f32; 4] {
    const Q15: f32 = 1.0 / 32768.0;
    [
        f32::from(FOLD_TEX_A[t]) * Q15,
        f32::from(FOLD_TEX_B[t]) * Q15,
        f32::from(FOLD_TEX_C[t]) * Q15 * 16.0,
        f32::from(FOLD_TEX_D[t]) * Q15,
    ]
}
/// For a type (0 or 1) and a depth, held within 0..255. Control rate.
pub(crate) fn folder_coef(kind: u8, depth: i32) -> FoldCoef {
    let d = depth.clamp(0, 255) as usize;
    let (dpt, mix, slope, gain) = if kind != 0 {
        (FOLD_DPT1[d], FOLD_MIX1[d], FOLD_SLOPE1[d], FOLD_GAIN1[d])
    } else {
        (FOLD_DPT0[d], FOLD_MIX0[d], FOLD_SLOPE0[d], FOLD_GAIN0[d])
    };
    FoldCoef {
        dpt: f32::from(dpt) / 32768.0,
        mix: fold_mix(mix) * -2.0,
        slope: f32::from(slope),
        gain: f32::from(gain),
    }
}

// Key-on delay (0-127, verified 2026-12-17 within 0.3% of the 64-frame-at-44.1-HZ table; tempo sync 5-21 at 120 BPM).
#[rustfmt::skip]
const KEY_ON_DELAY_BLOCKS: [u32; 128] = [
    0, 10, 15, 20, 39, 46, 57, 75, 91, 108, 126, 148, 168, 186, 206, 227, 248, 280, 296, 325, 357, 371, 401, 430, 464,
    492, 515, 544, 582, 606, 643, 679, 703, 740, 775, 809, 844, 875, 916, 955, 986, 1027, 1065, 1100, 1137, 1182,
    1211, 1252, 1298, 1337, 1376, 1420, 1460, 1502, 1545, 1591, 1635, 1676, 1721, 1762, 1814, 1863, 1901, 1952, 1994,
    2041, 2089, 2133, 2181, 2234, 2276, 2329, 2380, 2433, 2476, 2523, 2580, 2626, 2684, 2731, 2790, 2836, 2887, 2947,
    3004, 3050, 3106, 3159, 3211, 3269, 3324, 3376, 3437, 3487, 3547, 3604, 3660, 3712, 3778, 3831, 3896, 3948, 4009,
    4069, 4125, 4192, 4245, 4308, 4367, 4432, 4494, 4554, 4614, 4679, 4740, 4803, 4862, 4923, 4987, 5047, 5119, 5178,
    5245, 5313, 5370, 5443, 5506, 5570,
];
pub(crate) fn key_on_delay_seconds(raw: i32) -> f64 {
    f64::from(KEY_ON_DELAY_BLOCKS[raw.clamp(0, 127) as usize]) * (64.0 / 44100.0)
}
/// The part LFO's speed (Hz) and times (seconds).
pub(crate) fn part_lfo_hz(raw: i32) -> f64 {
    match raw {
        ..=0 => 0.0,
        1 => 0.00177,
        _ => (-4.26258 + 0.124591 * f64::from(raw)).exp2_(),
    }
}
pub(crate) fn part_lfo_seconds(raw: i32) -> f32 {
    if raw <= 0 {
        0.0
    } else {
        (0.017476 * (f64::from(raw) / 13.635).exp2_()) as f32
    }
}

/// A one-pole high-pass's coefficient at `hz`, per frame.
pub(crate) fn one_pole(hz: f64, sr: f64) -> f32 {
    (1.0 - (-2.0 * PI * hz / sr).exp_()) as f32
}

/// The noise's level, linear (under 8 linear to 0).
pub(crate) fn noise_level(raw: i32) -> f32 {
    let g = if raw >= 8 {
        gain(NOISE_LEVEL.at_raw(raw))
    } else {
        gain(NOISE_LEVEL.at(8.0)) * f64::from(raw) / 8.0
    };
    g as f32
}
/// The FM level's index in table units: radians over 2 pi and the sine table's peak (the modulator is oscillator 3's table value).
pub(crate) fn fm_index(raw: i32) -> f32 {
    let i = if raw >= 8 {
        FM_INDEX.at_raw(raw).exp2_()
    } else {
        FM_INDEX.at(8.0).exp2_() * (raw - 4).max(0) as f32 / 4.0
    };
    (f64::from(i) / (2.0 * PI * 2.0 / PI * 1.832)) as f32
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A measured curve's values at the wheel's 0, 32, 64, 96 and 127.
    fn points(kind: i32, p1: i32, p2: i32) -> [f32; 5] {
        let id = find_curve(0, kind, p1, p2).expect("measured");
        [0, 32, 64, 96, 127].map(|v| curve_at(id, curve_knot(v)))
    }

    /// The curves that start at the top (type 4 with 2 at 617) come down to 0, not below it, some up again, and type 17 stays
    /// at the top: measured against a take without a box, at the wheel's 0, 32, 64, 96 and 127.
    #[test]
    fn falling_curves() {
        #[rustfmt::skip]
        let rows: [(i32, i32, i32, [i16; 5]); 19] = [
            (3, 1, 0, [1024, 1, 0, 0, 0]), (3, 2, 0, [1024, 43, 0, 0, 0]), (3, 4, 0, [1024, 377, 19, 0, 0]),
            (3, 5, 0, [1024, 540, 79, 3, 0]), (3, 6, 0, [1024, 549, 37, 1, 0]), (3, 7, 0, [1024, 567, 11, 0, 0]),
            (4, 0, 0, [1024, 918, 601, 296, 0]), (4, 2, 0, [617, 918, 601, 296, 0]),
            (10, 12, 0, [1024, 483, 0, 549, 1022]), (14, 0, 0, [1024, 763, 0, 763, 1024]),
            (16, 2, 0, [1024, 682, 707, 0, 0]), (16, 3, 0, [1024, 682, 707, 0, 0]),
            (16, 4, 0, [1024, 682, 707, 0, 0]), (16, 6, 0, [1024, 682, 707, 0, 0]),
            (16, 7, 0, [1024, 682, 707, 0, 0]), (16, 8, 0, [1024, 682, 707, 0, 0]),
            (16, 9, 0, [1024, 682, 707, 1024, 926]), (16, 10, 0, [1024, 682, 8, 1024, 926]),
            (17, 0, 0, [1024, 1024, 1024, 1024, 1024]),
        ];
        for (kind, p1, p2, want) in rows {
            assert_eq!(points(kind, p1, p2), want.map(f32::from), "({kind}, {p1}, {p2})");
        }
    }

    /// Parameter 2 above 0 on the types that use it (but type 2's older ones), at the same wheel values; types 0, 10, 16 and 17
    /// read the same whatever it is; one not measured is not found, so not played as parameter 2 at 0.
    #[test]
    fn parameter_2_curves() {
        #[rustfmt::skip]
        let rows: [(i32, i32, i32, [i16; 5]); 126] = [
            (1, 0, 1, [0, 61, 813, 982, 1024]), (1, 0, 2, [0, 49, 517, 977, 1024]),
            (1, 0, 3, [0, 43, 213, 965, 1024]), (1, 0, 4, [0, 40, 150, 925, 1024]),
            (1, 2, 1, [0, 125, 676, 929, 1024]), (1, 2, 2, [0, 107, 514, 920, 1024]),
            (1, 2, 3, [0, 97, 350, 903, 1024]), (1, 2, 4, [0, 92, 285, 858, 1024]),
            (1, 3, 2, [0, 151, 513, 877, 1024]), (1, 3, 4, [0, 135, 366, 824, 1024]),
            (1, 4, 1, [0, 212, 556, 834, 1024]), (1, 4, 2, [0, 201, 513, 828, 1024]),
            (1, 4, 4, [0, 189, 443, 796, 1024]), (1, 6, 1, [0, 296, 480, 706, 1024]),
            (1, 6, 2, [0, 311, 512, 717, 1024]), (1, 7, 2, [0, 362, 512, 667, 1024]),
            (1, 7, 4, [0, 410, 615, 743, 1024]), (1, 8, 2, [0, 405, 512, 622, 1024]),
            (1, 8, 4, [0, 487, 649, 734, 1024]), (1, 9, 3, [0, 497, 594, 654, 1024]),
            (1, 10, 1, [0, 385, 422, 491, 1024]), (1, 10, 2, [0, 463, 512, 562, 1024]),
            (2, 0, 1, [0, 1024, 1024, 1024, 1024]), (2, 1, 1, [0, 1024, 1024, 1024, 1024]),
            (2, 1, 3, [0, 528, 1024, 1024, 1024]), (2, 1, 4, [0, 416, 845, 1024, 1024]),
            (2, 2, 4, [0, 360, 723, 1024, 1024]), (2, 3, 2, [0, 408, 918, 1024, 1024]),
            (2, 3, 3, [0, 376, 755, 1024, 1024]), (2, 4, 2, [0, 208, 715, 1024, 1024]),
            (2, 5, 3, [0, 176, 512, 853, 1024]), (2, 7, 1, [0, 0, 0, 747, 1024]), (2, 7, 4, [0, 72, 392, 715, 1024]),
            (3, 1, 1, [1, 1024, 1, 0, 0]), (3, 1, 2, [0, 1, 1024, 1, 0]), (3, 1, 4, [0, 0, 0, 1, 1024]),
            (3, 2, 1, [43, 1024, 43, 0, 0]), (3, 2, 2, [0, 43, 1024, 39, 0]), (3, 2, 3, [0, 0, 43, 1023, 45]),
            (3, 2, 4, [0, 0, 0, 49, 1024]), (3, 3, 1, [173, 1024, 173, 1, 0]), (3, 3, 2, [0, 172, 1024, 163, 0]),
            (3, 4, 2, [0, 365, 1024, 353, 0]), (3, 4, 4, [0, 0, 19, 392, 1024]), (3, 5, 2, [0, 499, 1024, 488, 1]),
            (3, 5, 3, [0, 76, 538, 1024, 541]), (3, 5, 4, [0, 3, 80, 553, 1024]), (3, 6, 2, [0, 531, 1024, 515, 0]),
            (3, 6, 4, [0, 1, 38, 569, 1024]), (3, 7, 2, [0, 562, 1024, 537, 0]), (3, 7, 3, [0, 11, 566, 1024, 573]),
            (3, 7, 4, [0, 0, 12, 597, 1024]), (3, 8, 4, [0, 0, 3, 629, 1024]), (4, 0, 1, [1024, 1024, 755, 368, 0]),
            (4, 0, 2, [1024, 1024, 1024, 496, 0]), (4, 1, 2, [820, 926, 1024, 496, 0]),
            (4, 1, 4, [820, 885, 942, 1007, 0]), (4, 2, 2, [617, 820, 1024, 496, 0]),
            (4, 2, 3, [617, 772, 926, 755, 0]), (4, 3, 1, [408, 877, 755, 368, 0]),
            (4, 3, 3, [408, 642, 869, 755, 0]), (4, 5, 2, [0, 512, 1024, 496, 0]), (4, 5, 4, [0, 304, 617, 926, 0]),
            (4, 6, 2, [0, 512, 1024, 609, 208]), (4, 6, 4, [0, 304, 617, 926, 208]),
            (4, 7, 4, [0, 304, 617, 926, 408]), (4, 8, 1, [0, 780, 918, 763, 617]),
            (4, 8, 3, [0, 384, 772, 918, 617]), (4, 8, 4, [0, 304, 617, 926, 617]),
            (4, 9, 1, [0, 780, 975, 893, 820]), (4, 9, 2, [0, 512, 1024, 918, 820]),
            (4, 9, 3, [0, 384, 772, 967, 820]), (4, 10, 4, [0, 304, 617, 926, 1024]),
            (5, 0, 3, [512, 515, 518, 572, 512]), (5, 0, 4, [512, 1024, 504, 5, 512]),
            (5, 2, 2, [512, 187, 872, 572, 369]), (5, 8, 2, [512, 1020, 288, 1009, 518]),
            (5, 9, 2, [512, 761, 653, 455, 46]), (5, 10, 4, [512, 916, 739, 848, 612]),
            (6, 1, 4, [512, 690, 464, 16, 504]), (7, 2, 4, [0, 593, 280, 942, 536]),
            (7, 3, 4, [0, 601, 224, 967, 400]), (8, 0, 1, [0, 188, 541, 875, 1024]),
            (9, 0, 4, [1024, 758, 499, 242, 0]), (9, 1, 1, [0, 387, 761, 683, 144]),
            (11, 0, 4, [1024, 1024, 0, 0, 0]), (11, 3, 1, [0, 1024, 0, 0, 0]), (11, 4, 4, [0, 0, 1024, 0, 0]),
            (11, 8, 4, [0, 0, 0, 1024, 1024]), (11, 8, 5, [0, 0, 0, 1024, 1024]), (11, 11, 5, [0, 0, 0, 0, 1024]),
            (12, 1, 4, [0, 1024, 1024, 650, 0]), (13, 0, 4, [0, 280, 544, 796, 1024]),
            (13, 1, 2, [0, 232, 536, 845, 1024]), (13, 1, 3, [0, 280, 544, 804, 1024]),
            (13, 4, 2, [0, 136, 528, 934, 1024]), (13, 4, 4, [0, 416, 520, 642, 1015]),
            (13, 5, 1, [0, 272, 552, 780, 1024]), (14, 0, 3, [1024, 763, 0, 440, 400]),
            (14, 0, 4, [1024, 763, 0, 336, 192]), (14, 1, 4, [1024, 432, 328, 40, 24]),
            (14, 4, 2, [1024, 609, 56, 96, 0]), (15, 0, 1, [0, 509, 543, 550, 552]),
            (15, 0, 2, [0, 395, 508, 540, 549]), (15, 0, 3, [0, 273, 458, 531, 549]),
            (15, 0, 4, [0, 144, 395, 521, 549]), (15, 1, 2, [0, 511, 549, 552, 552]),
            (15, 1, 3, [0, 416, 538, 552, 552]), (15, 1, 4, [0, 248, 512, 551, 552]),
            (15, 3, 4, [0, 649, 568, 552, 552]), (15, 4, 1, [0, 632, 534, 537, 556]),
            (15, 5, 1, [0, 740, 471, 490, 596]), (15, 5, 4, [0, 928, 841, 686, 596]),
            (18, 0, 2, [0, 922, 992, 992, 992]), (18, 4, 1, [0, 451, 741, 922, 1024]),
            (18, 4, 2, [0, 451, 741, 922, 992]), (18, 7, 1, [0, 0, 341, 617, 1024]),
            (18, 7, 2, [0, 0, 200, 617, 992]), (18, 8, 1, [0, 0, 200, 451, 1024]),
            (19, 0, 1, [0, 256, 512, 784, 1024]), (19, 0, 2, [0, 256, 512, 776, 1024]),
            (19, 0, 3, [0, 256, 512, 773, 1024]), (19, 1, 1, [0, 256, 512, 768, 1024]),
            (19, 1, 3, [0, 256, 512, 768, 1024]), (19, 2, 1, [0, 258, 512, 786, 1024]),
            (19, 2, 4, [0, 256, 512, 772, 1024]),
        ];
        for (kind, p1, p2, want) in rows {
            assert_eq!(points(kind, p1, p2), want.map(f32::from), "({kind}, {p1}, {p2})");
        }
        for (kind, p1) in [(0, 5), (0, 8), (10, 0), (10, 12), (16, 3), (16, 9), (17, 0)] {
            for p2 in 1..=4 {
                assert_eq!(
                    find_curve(0, kind, p1, p2),
                    find_curve(0, kind, p1, 0),
                    "({kind}, {p1}, {p2})"
                );
            }
        }
        assert!(find_curve(0, 5, 0, 0).is_some());
        assert_eq!(find_curve(0, 5, 0, 1), None);
        assert_eq!(find_curve(1, 0, 8, 0), None);
    }

    /// The table after the linear curve is in order without a repeat (it is searched by halves), and each row is the one its own
    /// parameters find.
    #[test]
    fn curve_table_is_sound() {
        let key = |c: &CurveDef| (c.kind, c.p1, c.p2);
        assert!(CURVES[1..].windows(2).all(|w| key(&w[0]) < key(&w[1])));
        for (id, c) in CURVES.iter().enumerate() {
            assert!(c.y.iter().all(|y| (0..=1024).contains(y)), "{:?}", key(c));
            assert_eq!(
                find_curve(0, c.kind.into(), c.p1.into(), c.p2.into()),
                Some(id),
                "{:?}",
                key(c)
            );
        }
    }
}
