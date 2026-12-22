// SPDX-License-Identifier: AGPL-3.0-or-later
//! The process-wide tables: the band-limited waveforms, and the laws at every raw value (the controller boxes
//! look them up at control rate). Built once, by the first [`build`] or [`crate::engine::Core::compile`] (main
//! thread); read only from then on.
use crate::data::filters::*;
use crate::data::laws::*;
use crate::laws::*;
use crate::math::{db, F64};
use core::cell::UnsafeCell;
use core::f64::consts::PI;
use core::sync::atomic::{AtomicU8, Ordering};

/// Samples a table level (plus one guard sample), and levels a waveform.
pub const TAB_N: usize = 2048;
pub const LEVELS: usize = 41;
/// The high-passes' and the band-pass's gain tables: whole semitones of fc from 1 Hz.
pub(crate) const HP_N: usize = 182;
pub(crate) const SHAPER_N: usize = 256;

/// The laws at every raw value.
#[repr(C)]
pub struct LawTables {
    /// Semitones re 1 Hz.
    pub cut_semi: [f32; 1024],
    /// The high-passes' (HPF24, 18, 12, 6) output gain at whole semitones of fc from 1 Hz.
    pub hp_gain: [[f32; HP_N]; 4],
    pub bp_gain: [f32; HP_N],
    pub hp_res_w: [f32; 256],
    pub pitch_semi: [f32; 495],
    pub osc_level: [f32; 512],
    /// The pass-band gain of each resonance value.
    pub res_gain: [f32; 256],
    /// 1 / time constant (seconds): attack, amplitude decay and release, filter EG decay and release.
    pub inv_tau_attack: [f32; 256],
    pub inv_tau_amp_decay: [f32; 256],
    pub inv_tau_amp_release: [f32; 256],
    pub inv_tau_feg_decay: [f32; 256],
    pub inv_tau_feg_release: [f32; 256],
    pub inv_tau_rel_base: [f32; 256],
    pub lfo_hz: [f32; 416],
    pub porta_rate: [f32; 128],
    pub lfo_amp: [f32; 256],
    pub pan_far: [f32; 65],
    pub fm_idx: [f32; 256],
    pub ring_mix: [f32; 256],
    pub noise_level: [f32; 512],
    pub noise_low: [f32; 128],
    pub noise_high: [f32; 128],
    pub noise_corner: [f32; 128],
    pub wave_shaper: [f32; SHAPER_N + 1],
    pub sat_filt_gain: [f32; SAT_DRIVES],
    pub sat_filt_in: [f32; SAT_DRIVES],
}

// High-pass resonant section (HPF24/18/12 section A) cutoff-gain fade weight w(r) (2026-12-17: 56 combos across
// HPF24/18/12, cutoffs 0-960, resonance 0-255: 0.054 dB RMS): linear in gain between hpGain[2](fc) at r <= 16
// (w = 1) and 1.0 at r >= 112 (w = 0), piecewise-linear on 16-step boundaries (checked at 24, 40, 104 within 0.001).
#[rustfmt::skip]
const HP_RES_W_X: [f32; 8] = [0.0, 16.0, 32.0, 48.0, 64.0, 96.0, 112.0, 255.0];
const HP_RES_W_Y: [f32; 8] = [1.0, 1.0, 0.95015, 0.80363, 0.60939, 0.21970, 0.0, 0.0];

impl LawTables {
    fn build(&mut self) {
        fn fill(table: &mut [f32], f: impl Fn(i32) -> f32) {
            for (raw, y) in table.iter_mut().enumerate() {
                *y = f(raw as i32);
            }
        }
        fill(&mut self.cut_semi, cut_semi);
        for (gains, law) in self.hp_gain.iter_mut().zip(&HP_TAB) {
            fill(gains, |i| gain(law.at_raw(i)) as f32);
        }
        fill(&mut self.bp_gain, |i| {
            gain(interpolate(&BP6_X, &BP6_Y, i as f32)) as f32
        });
        fill(&mut self.hp_res_w, |i| interpolate(&HP_RES_W_X, &HP_RES_W_Y, i as f32));
        fill(&mut self.pitch_semi, |i| pitch_depth_semi(i - 247) as f32);
        fill(&mut self.osc_level, osc_level);
        fill(&mut self.lfo_hz, |i| lfo_hz(i) as f32);
        fill(&mut self.porta_rate, |i| porta_rate(i) as f32);
        fill(&mut self.lfo_amp, |i| lfo_amp_law(i - 128));
        fill(&mut self.fm_idx, fm_index);
        fill(&mut self.ring_mix, |i| RING.at_raw(i));
        self.wave_shaper = WAVE_SHAPER_Y;
        fill(&mut self.noise_level, noise_level);
        fill(&mut self.noise_low, |i| gain(NOISE_LOW.at_raw(i)) as f32);
        fill(&mut self.noise_high, |i| gain(NOISE_HIGH.at_raw(i)) as f32);
        fill(&mut self.noise_corner, |i| NOISE_CORNER.at_raw(i));
        fill(&mut self.pan_far, |i| pan_far(i as usize));
        fill(&mut self.sat_filt_in, |i| sat_filter(i as usize).0);
        fill(&mut self.sat_filt_gain, |i| sat_filter(i as usize).1);
        fill(&mut self.res_gain, |i| {
            gain(interpolate(&RES_GAIN_X, &RES_GAIN_Y, i as f32)) as f32
        });
        fill(&mut self.inv_tau_attack, |i| (1.0 / attack_tau(i)) as f32);
        fill(&mut self.inv_tau_amp_decay, |i| (1.0 / amp_decay_tau(i)) as f32);
        fill(&mut self.inv_tau_amp_release, |i| (1.0 / amp_release_tau(i)) as f32);
        fill(&mut self.inv_tau_feg_decay, |i| (1.0 / feg_decay_tau(i)) as f32);
        fill(&mut self.inv_tau_feg_release, |i| (1.0 / feg_release_tau(i)) as f32);
        fill(&mut self.inv_tau_rel_base, |i| (1.0 / release_base_tau(i)) as f32);
    }
}

// Oscillator band-limiting (saw and pulse alone, filters thru, drift 0, every key 36-108): quarter-octave
// levels of floor(2^(n/4)) harmonics; with u = 4 log2(F / f0), level floor(u) + 1 weighs u - floor(u)
// (F = 18530 Hz, 75 keys within 0.1 %). The harmonics also roll off with frequency, the same for saw and
// pulse (dB at the centre of each HZ, 0.5 .. 17.5 HZ; extended at the last slope).
pub(crate) const TAB_F: f64 = 18530.0;
const ROLL_DB: [f32; 18] = [
    0.01, -0.03, -0.07, -0.14, -0.23, -0.33, -0.44, -0.56, -0.69, -0.83, -0.97, -1.09, -1.21, -1.32, -1.44, -1.54,
    -1.63, -1.69,
];
fn rolloff_db(f: f64) -> f64 {
    let x = f / 1000.0 - 0.5;
    if x <= 0.0 {
        return 0.0;
    }
    // (past the last knot, its last slope: the difference is taken in f32, as every table's)
    let i = (x as usize).min(16);
    let from = if x >= 17.0 { 17 } else { i };
    f64::from(ROLL_DB[from]) + f64::from(ROLL_DB[i + 1] - ROLL_DB[i]) * (x - from as f64)
}

type Level = [f32; TAB_N + 1];
/// The table sets' order.
#[derive(Clone, Copy)]
enum Set {
    Saw,
    Square,
    Triangle,
    Saw2,
}
#[repr(C)]
struct Waves {
    sets: [[Level; LEVELS]; 4],
    /// One level.
    sine: Level,
}

// Level n holds the saw (rising, -1..1) with its roll-off taken at the pitch where the level plays alone. The other waves against
// the saw (va-round4 W1, harmonics re the saw's at the same key and out level, keys 36-72): saw 2 is the saw's harmonics x 1.148
// (+1.2 dB) with the fundamental x 1.493 (+3.48 dB) (within 0.3 dB to the 9th harmonic, 0.8 dB at the 21st at key 72); the
// triangle (odd harmonics 1 / n^2, alternating) has its fundamental x 1.496 (+3.50; h3-h11 within 0.06 dB of 1 / n^2); the
// sine x 1.832 (+5.25 dB, 5.15-5.32 over the keys), nothing else (under -100 dB). All band-limited as the saw (the same
// harmonics at keys 84-108, saw 2 two more at 84).
impl Waves {
    fn build(&mut self) {
        const MASK: usize = TAB_N - 1;
        let sn: [f64; TAB_N] = core::array::from_fn(|k| (2.0 * PI * k as f64 / TAB_N as f64).sin_());
        let [saw, square, triangle, saw2] = &mut self.sets;
        for n in 0..LEVELS {
            let octaves = (n as f64 / 4.0).exp2_();
            let top = ((octaves + 1e-9) as usize).min(TAB_N / 2 - 1);
            let f0 = TAB_F / octaves;
            let r0 = rolloff_db(f0);
            let mut c = [0f64; TAB_N / 2];
            let mut g = [0f64; TAB_N / 2]; // the triangle's gain a harmonic
            for h in 1..=top {
                c[h] = -2.0 / (PI * h as f64) * db(rolloff_db(h as f64 * f0));
            }
            for h in (1..=top).step_by(2) {
                let sign = if (h >> 1) & 1 != 0 { -1.0 } else { 1.0 };
                let h2 = h as f64 * h as f64;
                g[h] = c[1] * 1.496 * sign / h2 * db(rolloff_db(h as f64 * f0) - r0);
            }
            let (t, tri, s2) = (&mut saw[n], &mut triangle[n], &mut saw2[n]);
            for k in 0..TAB_N {
                let mut y = 0.0;
                for (h, &c) in c.iter().enumerate().take(top + 1).skip(1) {
                    y += c * sn[(h * k) & MASK];
                }
                t[k] = y as f32;
                y = 0.0;
                for h in (1..=top).step_by(2) {
                    y += g[h] * sn[(h * k) & MASK];
                }
                tri[k] = y as f32;
                s2[k] = (1.148 * f64::from(t[k]) + (1.493 - 1.148) * c[1] * sn[k]) as f32;
            }
            for w in [&mut *t, tri, s2] {
                w[TAB_N] = w[0];
            }
            for (k, y) in square[n].iter_mut().enumerate() {
                *y = t[k] - t[(k + TAB_N / 2) & MASK];
            }
        }
        for (k, y) in self.sine.iter_mut().enumerate() {
            *y = (-2.0 / PI * 1.832 * sn[k & MASK]) as f32;
        }
    }
}

/// In this order: a read at the end of a level takes the float after its guard sample too (times 0), so one must follow the sine's.
#[repr(C)]
struct Tables {
    waves: Waves,
    laws: LawTables,
}
struct Shared(UnsafeCell<Tables>);
// SAFETY: written by the one thread that moved STATE from EMPTY to BUILDING, read only once STATE is READY
unsafe impl Sync for Shared {}
// SAFETY: plain floats, for which all zeros is a value
static TABLES: Shared = Shared(UnsafeCell::new(unsafe { core::mem::zeroed() }));
const EMPTY: u8 = 0;
const BUILDING: u8 = 1;
const READY: u8 = 2;
static STATE: AtomicU8 = AtomicU8::new(EMPTY);

/// Builds the tables unless they are there; true if this call built them. Main thread (tens of milliseconds, once a process).
pub fn build() -> bool {
    if STATE.load(Ordering::Acquire) == READY {
        return false;
    }
    if STATE
        .compare_exchange(EMPTY, BUILDING, Ordering::Acquire, Ordering::Acquire)
        .is_err()
    {
        // another instance's main thread is at it
        while STATE.load(Ordering::Acquire) != READY {
            core::hint::spin_loop();
        }
        return false;
    }
    // SAFETY: this thread alone moved STATE to BUILDING, and nobody reads before READY
    let t = unsafe { &mut *TABLES.0.get() };
    t.waves.build();
    t.laws.build();
    STATE.store(READY, Ordering::Release);
    true
}

fn tables() -> &'static Tables {
    if STATE.load(Ordering::Acquire) != READY {
        build();
    }
    // SAFETY: READY: never written again
    unsafe { &*TABLES.0.get() }
}

pub fn law_tables() -> &'static LawTables {
    &tables().laws
}

/// An oscillator's table for a wave (raw 0-4) and the floats from one level to the next (0: one level, the sine). The pulse reads
/// the square's set (width 0.5) or, at any other width, the saw's twice.
pub(crate) fn wave_table(wave: i32, square: bool) -> (*const f32, f32) {
    let w = &tables().waves;
    let set = match wave {
        1 => Set::Saw2,
        2 if square => Set::Square,
        3 => Set::Triangle,
        4 => return (w.sine.as_ptr(), 0.0),
        _ => Set::Saw,
    };
    (w.sets[set as usize].as_flattened().as_ptr(), (TAB_N + 1) as f32)
}

/// Every table's samples, in order (saw, square, triangle, saw 2, sine), for the tests.
pub fn band_tables() -> &'static [f32] {
    let w = &tables().waves;
    // SAFETY: `Waves` is repr(C) floats only
    unsafe { core::slice::from_raw_parts((w as *const Waves).cast(), size_of::<Waves>() / size_of::<f32>()) }
}
