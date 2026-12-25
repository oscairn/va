// SPDX-License-Identifier: AGPL-3.0-or-later
//! The process-wide tables: the band-limited waveforms (from `va-dsp`), and the laws at every raw value
//! (the controller boxes look them up at control rate). Built once, by the first [`build`] or
//! [`crate::engine::Core::compile`] (main thread); read only from then on.
use crate::data::filters::*;
use crate::data::laws::*;
use crate::laws::*;
use core::cell::UnsafeCell;
use core::sync::atomic::{AtomicU8, Ordering};

pub use va_dsp::osc::{band_tables, LEVELS, TAB_N};
pub(crate) use va_dsp::osc::{wave_table, TAB_F};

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
    pub part_lfo_hz: [f32; 64],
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
        fill(&mut self.part_lfo_hz, |i| part_lfo_hz(i) as f32);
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

/// The size of the process's tables: the waveforms and the laws.
pub const BYTES: usize = size_of::<va_dsp::osc::WaveTables>() + size_of::<LawTables>();

struct Shared(UnsafeCell<LawTables>);
// SAFETY: written by the one thread that moved STATE from EMPTY to BUILDING, read only once STATE is READY
unsafe impl Sync for Shared {}
// SAFETY: plain floats, for which all zeros is a value
static LAWS: Shared = Shared(UnsafeCell::new(unsafe { core::mem::zeroed() }));
const EMPTY: u8 = 0;
const BUILDING: u8 = 1;
const READY: u8 = 2;
static STATE: AtomicU8 = AtomicU8::new(EMPTY);

/// Builds the tables unless they are there; true if this call built them. Main thread (tens of milliseconds, once a process).
pub fn build() -> bool {
    let built_waves = va_dsp::osc::build_wave_tables();
    if STATE.load(Ordering::Acquire) == READY {
        return built_waves;
    }
    if STATE
        .compare_exchange(EMPTY, BUILDING, Ordering::Acquire, Ordering::Acquire)
        .is_err()
    {
        // another instance's main thread is at it
        while STATE.load(Ordering::Acquire) != READY {
            core::hint::spin_loop();
        }
        return built_waves;
    }
    // SAFETY: this thread alone moved STATE to BUILDING, and nobody reads before READY
    let t = unsafe { &mut *LAWS.0.get() };
    t.build();
    STATE.store(READY, Ordering::Release);
    true
}

pub fn law_tables() -> &'static LawTables {
    if STATE.load(Ordering::Acquire) != READY {
        build();
    }
    // SAFETY: READY: never written again
    unsafe { &*LAWS.0.get() }
}
