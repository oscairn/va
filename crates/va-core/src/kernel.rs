// SPDX-License-Identifier: AGPL-3.0-or-later
//! The voices of one sound rendered for one control step of at most [`SUB`] frames: the control values once,
//! with linear ramps between, then each stage's loop over a lane of `W` voices. One kernel per plan
//! ([`kernel_for`]): a stage a plan lacks is not in its loops. No allocation, no locks, no libm.
use crate::laws::{folder_coef, SAT_DRIVES};
use crate::patch::Wave;
use crate::simd::*;
use crate::sound::{field::*, *};
use crate::tables::{law_tables, HP_N, LEVELS, TAB_N};
use crate::unit_rand;
use core::f32::consts::{FRAC_PI_2, LN_2, PI};

/// 22050 Hz in semitones re 1 Hz.
pub(crate) const TOP_SEMI: f32 = 173.2756;

/// An envelope's coefficients over a control step.
#[derive(Clone, Copy, Default)]
pub(crate) struct EnvStep {
    pub attack: f32,
    pub decay: f32,
    pub release: f32,
    pub release_low: f32,
}

/// One sound's constants for one control step: its laws with the boxes, the host's values and the part LFO applied.
#[derive(Clone, Copy, Default)]
pub(crate) struct Ctl {
    /// The step's frames, and 1 / n.
    pub n: usize,
    pub rn: f32,
    pub amp: EnvStep,
    pub feg: EnvStep,
    pub peg: EnvStep,
    pub osc_eg: [EnvStep; 3],
    pub mod_eg: EnvStep,
    /// The amplitude and filter envelopes' log2 coefficients a frame (attack, decay, release, low release).
    pub amp_lg: [f32; 4],
    pub feg_lg: [f32; 4],
    /// Each filter's cutoff, EG move at level 1 (semitones) and resonance.
    pub cut: [f32; 2],
    pub feg_semis: [f32; 2],
    pub res: [f32; 2],
    /// Pitch LFO depths (semitones), oscillator out levels (linear), frequency offsets (semitones).
    pub lfo_pitch: [f32; 3],
    pub osc: [f32; 3],
    pub freq: [f32; 3],
    /// Pulse widths and their LFO depths (raw), filter LFO depths (semitones).
    pub pw_raw: [f32; 3],
    pub pw_depth: [f32; 3],
    pub lfo_cut: [f32; 2],
    pub level: f32,
    /// The saturators' scales; `sat`: any acts.
    pub sat: bool,
    pub sat_f1: f32,
    pub sat_f2: f32,
    pub sat_ca: f32,
    pub sat_drive: [u8; 2],
    pub has_bend: bool,
    /// The envelopes with a time velocity sensitivity (bits: amplitude, filter, pitch), and their raw times (attack, decay, release).
    pub time_vel: u8,
    pub raw_amp: [u8; 3],
    pub raw_feg: [u8; 3],
    /// The pitch, filter, amplitude and oscillators 1-3's LFO speeds (cycles a frame).
    pub lfo_rate: [f32; 6],
    pub lfo_amp: f32,
    /// The pan box: its raw steps (-64..64) and balance (1 at the center).
    pub pan_box: i32,
    pub bal: [f32; 2],
    /// Each unison copy's detune (semitones) and level left and right, at the detune and spread now.
    pub uni_det: [f32; 4],
    pub uni_level: [[f32; 4]; 2],
    /// Each oscillator's wave, table set and level stride (a box may change them).
    pub wave: [u8; 3],
    pub tab: [Table; 3],
    pub stride: [f32; 3],
    /// The glide's rate (semitones a frame; time modes 0 and 2).
    pub porta_rate: f32,
    /// Each oscillator's sync pitch (S, 0-192), EG depth (S at EG 1) and LFO depth (S at LFO 1); its wave shaper value.
    pub sync: [f32; 3],
    pub sync_eg: [f32; 3],
    pub sync_lfo: [f32; 3],
    pub shaper: [f32; 3],
    /// Oscillators 1-2's phase modulation (cycles a unit of oscillator 3's table value) and ring level (0-1), and raw.
    pub fm: [f32; 2],
    pub ring: [f32; 2],
    pub fm_raw: [u8; 2],
    pub ring_raw: [u8; 2],
    /// The noise's level (with its gain), its shelf's one-pole coefficient and gains.
    pub noise_amp: f32,
    pub noise_c: f32,
    pub noise_low: f32,
    pub noise_high: f32,
    /// The ageing's release spread: each rank's log2 rate a frame, and coefficients over the step (release, low release).
    pub amp_age: Option<[f32; 16]>,
    pub feg_age: Option<[f32; 16]>,
    pub amp_age_step: [[f32; 16]; 2],
    pub feg_age_step: [[f32; 16]; 2],
    /// Raw values the part LFO moves.
    pub raw_osc: [i16; 3],
    pub raw_cut: [i16; 2],
    pub raw_res: [i16; 2],
    pub raw_ring: [i16; 2],
    pub raw_noise: i16,
    pub raw_noise_tone: i16,
    pub raw_lfo_speed: [i16; 6],
    /// Semitones per channel.
    pub bend: [f32; 16],
}

/// A band-limited table set (tables.rs), or none.
#[derive(Clone, Copy)]
pub(crate) struct Table(pub *const f32);
impl Default for Table {
    fn default() -> Table {
        Table(core::ptr::null())
    }
}
// SAFETY: the tables are process-wide and never written again once built
unsafe impl Send for Table {}
// SAFETY: as above
unsafe impl Sync for Table {}

/// A lane of a step's frames.
type Buf = [V; SUB];
/// The lanes that go through a kernel's stages together.
const BATCH: usize = 2;

/// The `W` voices of a pool from position `o`.
struct Lane<'a> {
    p: &'a mut Pool,
    o: usize,
}

impl Lane<'_> {
    fn new(p: &mut Pool, lane: usize) -> Lane<'_> {
        let o = lane * W;
        assert!(o + W <= crate::engine::MAX_VOICES);
        Lane { p, o }
    }
    #[inline(always)]
    fn get(&self, k: usize) -> V {
        debug_assert!(k < COUNT);
        // SAFETY: k is a field and o + W <= MAX_VOICES (`new`); the pool is aligned to 64 and o a multiple of W
        unsafe { load(self.p.f.get_unchecked(k).as_ptr().add(self.o)) }
    }
    #[inline(always)]
    fn set(&mut self, k: usize, x: V) {
        debug_assert!(k < COUNT);
        // SAFETY: as in `get`
        unsafe { store(self.p.f.get_unchecked_mut(k).as_mut_ptr().add(self.o), x) }
    }
    /// Voice `i` of the lane's field.
    #[inline(always)]
    fn at(&self, k: usize, i: usize) -> f32 {
        self.p.f[k][self.o + i]
    }
    /// A linear ramp of field `k` over the step toward `t`, its step in the field after it; a fresh voice starts at `t`.
    #[inline(always)]
    fn ramp(&mut self, k: usize, t: V, fresh: M, rn: V) {
        let s = sel(fresh, t, self.get(k));
        self.set(k, s);
        self.set(k + 1, (t - s) * rn);
    }
}

// ---- envelopes ----------------------------------------------------------------------------------
/// The envelope whose level, stage, release end and low release are the fields from `first`, over the step: the attack charges
/// toward 1.5 and stops at 1; the decay goes toward the sustain; the release toward a target below zero chosen at note-off, so
/// the level reaches exactly zero and stays.
#[inline(always)]
fn env_step(l: &mut Lane, first: usize, [ka, kd, kr, krl]: [V; 4], sustain: f32) {
    let (lvl, st) = (l.get(first), l.get(first + 1));
    let atk = lt(st, splat(0.5));
    let dec = lt(st, splat(1.5));
    let low = lt(splat(0.5), l.get(first + 3));
    let t = sel(atk, splat(1.5), sel(dec, splat(sustain), splat(0.0) - l.get(first + 2)));
    let k = sel(atk, ka, sel(dec, kd, sel(low, krl, kr)));
    let lvl = fma(lvl - t, k, t);
    let one = splat(1.0);
    let hit = and0(atk, and0(ge(lvl, one), one)); // 1 where an attack reached the top
    l.set(first, vmax(lvl - hit * (lvl - one), splat(0.0)));
    l.set(first + 1, st + hit);
}
impl EnvStep {
    #[inline(always)]
    fn lanes(&self) -> [V; 4] {
        [
            splat(self.attack),
            splat(self.decay),
            splat(self.release),
            splat(self.release_low),
        ]
    }
}
/// With each voice's own release, by its ageing rank.
#[inline(always)]
fn env_step_aged(l: &mut Lane, first: usize, k: &EnvStep, aged: &[[f32; 16]; 2], sustain: f32) {
    let rank = |i: usize| usize::from(l.p.age[l.o + i] & 15);
    let release = Lanes::from_fn(|i| aged[0][rank(i)]);
    let release_low = Lanes::from_fn(|i| aged[1][rank(i)]);
    env_step(
        l,
        first,
        [splat(k.attack), splat(k.decay), release, release_low],
        sustain,
    );
}

#[derive(Clone, Copy)]
enum Eg {
    Amp,
    Filter,
    Pitch,
}
/// With each voice's own times, moved by its velocity.
#[inline(never)]
fn env_step_time_vel(l: &mut Lane, s: &Sound, c: &Ctl, which: Eg) {
    let t = law_tables();
    let feg = (&t.inv_tau_feg_decay, &t.inv_tau_feg_release);
    let (e, first, vel, raw, (decay, release)) = match which {
        Eg::Amp => (
            &s.amp,
            AENV,
            VAMPT,
            c.raw_amp,
            (&t.inv_tau_amp_decay, &t.inv_tau_amp_release),
        ),
        Eg::Filter => (&s.feg, FENV, VFEGT, c.raw_feg, feg),
        Eg::Pitch => (&s.peg, PENV, VPEGT, [s.raw_peg_a, s.raw_peg_d, s.raw_peg_r], feg),
    };
    let k = -s.inv_sr_ln2 * c.n as f32;
    let low_ratio = e.lr_low / e.lr;
    let lg = |table: &[f32; 256], raw: u8, i: usize| {
        k * table[(i32::from(raw) + l.at(vel, i) as i32).clamp(0, 255) as usize]
    };
    let steps = [
        Lanes::from_fn(|i| step_coef(lg(&t.inv_tau_attack, raw[0], i))),
        Lanes::from_fn(|i| step_coef(lg(decay, raw[1], i))),
        Lanes::from_fn(|i| step_coef(lg(release, raw[2], i))),
        Lanes::from_fn(|i| step_coef(lg(release, raw[2], i) * low_ratio)),
    ];
    env_step(l, first, steps, e.sustain);
}

/// An envelope's coefficient over a control step, 2^x for x <= 0: exp2s's polynomial is 2e-4 off near x = 0, which made
/// every envelope segment about 0.3 per second fast (long times far too short); a series in double for small |x|.
pub(crate) fn step_coef(x: f32) -> f32 {
    if x < -0.5 {
        return exp2s(x);
    }
    let y = f64::from(x) * core::f64::consts::LN_2;
    (1.0 + y
        * (1.0 + y / 2.0 * (1.0 + y / 3.0 * (1.0 + y / 4.0 * (1.0 + y / 5.0 * (1.0 + y / 6.0 * (1.0 + y / 7.0)))))))
        as f32
}

// ---- oscillators: band-limited tables ---------------------------------------------------------
/// The two levels each voice of a lane reads over a step: its lower one's first sample, and the floats to the next level.
#[derive(Clone, Copy)]
struct Levels {
    low: [*const f32; W],
    stride: usize,
}
impl Levels {
    #[inline(always)]
    fn load(l: &Lane, c: &Ctl, o: usize) -> Levels {
        let t = c.tab[o].0;
        Levels {
            low: core::array::from_fn(|i| t.wrapping_add(l.at(TB1 + 3 * o, i) as usize)),
            stride: c.stride[o] as usize,
        }
    }
}
/// The levels `t` at `x` samples: linear between samples, and between the upper (by `w`) and the lower level.
///
/// # Safety
/// `t` is of a set of tables.rs, 0 <= x <= TAB_N (a level's guard sample and one more float follow it: `Tables`).
#[inline(always)]
unsafe fn tab_read(t: &Levels, x: V, w: V) -> V {
    let fl = vfloor(x);
    let fr = x - fl;
    // SAFETY: the caller's
    let ((a0, a1), (b0, b1)) = unsafe { gather2_pair(&t.low, t.stride, fl) };
    let ya = fma(fr, a1 - a0, a0);
    let yb = fma(fr, b1 - b0, b0);
    fma(w, ya - yb, yb)
}
#[inline(always)]
fn wrap(p: V) -> V {
    p - and0(ge(p, splat(1.0)), splat(1.0))
}

const OFF: u8 = Wave::Off as u8;
const SAW: u8 = Wave::Saw as u8;
const PULSE: u8 = Wave::Pulse as u8;

/// One oscillator's running state in the plain kernels.
struct Osc<const O: u8> {
    n: usize,
    t: Levels,
    p: V,
    inc: V,
    dinc: V,
    w: V,
    dw: V,
    a: V,
    pw: V,
    dpw: V,
}
impl<const O: u8> Osc<O> {
    #[inline(always)]
    fn load(l: &Lane, c: &Ctl, s: &Sound, n: usize) -> Self {
        let a = splat(c.osc[n]);
        Osc {
            n,
            t: Levels::load(l, c, n),
            p: l.get(PH1 + n),
            inc: l.get(INC1 + 2 * n),
            dinc: l.get(DINC1 + 2 * n),
            w: l.get(TW1 + 3 * n),
            dw: l.get(DTW1 + 3 * n),
            a: if s.has_osc_vel { a * l.get(VO1 + n) } else { a },
            pw: l.get(PW1 + 2 * n),
            dpw: l.get(DPW1 + 2 * n),
        }
    }
    /// The next frame.
    #[inline(always)]
    fn next(&mut self) -> V {
        let n = splat(TAB_N as f32);
        self.inc = self.inc + self.dinc;
        self.w = self.w + self.dw;
        self.p = wrap(self.p + self.inc);
        // SAFETY: `t` is a set's levels (`level`), and phases are in 0..1
        unsafe {
            let y = tab_read(&self.t, self.p * n, self.w);
            if O != PULSE {
                return y;
            }
            self.pw = self.pw + self.dpw;
            let q = self.p - self.pw;
            let q = q + and0(lt(q, splat(0.0)), splat(1.0));
            // zero mean, as the reference's (va-round4 W1: no DC at any width)
            y - tab_read(&self.t, q * n, self.w)
        }
    }
    #[inline(always)]
    fn save(&self, l: &mut Lane) {
        if O != OFF {
            l.set(PH1 + self.n, self.p);
            l.set(INC1 + 2 * self.n, self.inc);
            l.set(TW1 + 3 * self.n, self.w);
        }
        if O == PULSE {
            l.set(PW1 + 2 * self.n, self.pw);
        }
    }
}
#[inline(always)]
fn oscillators<const O1: u8, const O2: u8, const O3: u8>(l: &mut Lane, c: &Ctl, s: &Sound, buf: &mut [V]) {
    let mut o1 = Osc::<O1>::load(l, c, s, 0);
    let mut o2 = Osc::<O2>::load(l, c, s, 1);
    let mut o3 = Osc::<O3>::load(l, c, s, 2);
    for x in buf {
        let mut y = splat(0.0);
        if O1 != OFF {
            y = o1.a * o1.next();
        }
        if O2 != OFF {
            y = fma(o2.a, o2.next(), y);
        }
        if O3 != OFF {
            y = fma(o3.a, o3.next(), y);
        }
        *x = y;
    }
    o1.save(l);
    o2.save(l);
    o3.save(l);
}

// Shaper (va-units-2026-12-14 U, W; all 5 waves 2026-12-17): 5th-order polynomial + quadratic soft-clipper per wave, applied after
// the sync window (when synced) and before ring modulation. A pulse is unaffected (0.0001 dB across widths). Its input is scaled
// by -0.5 / SINE_PEAK to match the internal shaper scale.
const SHAPER_COEF: [[f32; 7]; 5] = [
    [1.814941, 0.048065, 0.000589, -0.060181, 97.125, 0.036316, 0.001068], // saw
    [2.027344, -0.255280, 0.000555, 0.018433, 68.921875, 0.034851, 0.006561], // saw 2
    [0.5, 0.0, 0.0, 0.0, 64.0, 0.0, 0.0625],                               // pulse (bypassed)
    [2.027344, -0.255280, 0.000555, 0.018433, 68.921875, 0.034851, 0.006561], // triangle
    [1.800781, 0.231689, 0.000160, 0.244507, 21.117188, 0.046539, 0.000702], // sine
];
/// `x` held within -1..1.
#[inline(always)]
fn unit(x: V) -> V {
    vmax(vmin(x, splat(1.0)), splat(-1.0))
}
#[inline(always)]
fn shape(v: V, mix: V, drive: V, k: &[f32; 7]) -> V {
    let zero = splat(0.0);
    let x = v * splat(-0.5 / SINE_PEAK);
    let tx = drive * x;
    let u = unit(splat(k[0]) * tx);
    let u2 = u * u;
    let p = fma(splat(k[1]), u2 - splat(0.0625), splat(1.0 / 256.0));
    let q = fma(splat(k[3]), u2 * u2 - p, p * splat(0.0625));
    let r = unit(fma(splat(k[2]), u2, u * q) * splat(256.0));
    let w = unit(splat(k[4]) * r);
    let aw = vmax(w, zero - w);
    let s = vmax(vmin(fma(splat(0.883423), aw, splat(-0.317383)), splat(1.0)), zero);
    let y = w - sel(lt(w, zero), zero - s * s, s * s);
    let z = unit(fma(splat(k[6]), tx, unit(splat(k[5]) * y)) * splat(16.0));
    unit(fma(mix, z - x, x)) * splat(-2.0 * SINE_PEAK)
}

/// The modulation of oscillators 1-2 by oscillator 3's table values `m`: the phase moved by fm x m, and the output crossfaded
/// with its product with m over the sine table's peak by `ring` (1 - r + r m, va-units-2026-12-14 V, W).
struct Modulation<'a> {
    m: &'a Buf,
    fm: V,
    ring: V,
}

/// One oscillator of the sync kernels, added into `buf` at the level `a`. Sync (va-units-2026-12-14 S): the slave phase runs at R
/// times the master's and restarts at each master period at the master's fraction past it (x R); the slave's output is windowed by
/// the master's phase p: 1 - d + d W, W 0 at the restart, rising as 2 x^2 then 1 - 2 (1 - x)^2 over the period's first and last
/// quarter (x = 4 min(p, 1 - p)), 1 between; d the same curve of S / 4 (sync 1 and 2 fit at depths 0.108 and 0.462: 0.125 and 0.5;
/// full from 4). The phase modulation comes before sync: the slave phase p R and the window both read the modulated master phase.
#[inline(always)]
fn osc_run<const SYNC: bool, const PULSED: bool, const MOD: bool, const SHAPER: bool>(
    l: &mut Lane,
    o: usize,
    c: &Ctl,
    a: V,
    buf: &mut [V],
    modulation: &Modulation,
) {
    let get = |on: bool, k: usize| if on { l.get(k) } else { splat(0.0) };
    let (one, zero, size) = (splat(1.0), splat(0.0), splat(TAB_N as f32));
    let t = Levels::load(l, c, o);
    let (mut p, mut inc, mut w) = (l.get(PH1 + o), l.get(INC1 + 2 * o), l.get(TW1 + 3 * o));
    let (dinc, dw) = (l.get(DINC1 + 2 * o), l.get(DTW1 + 3 * o));
    let (mut pw, dpw) = (get(PULSED, PW1 + 2 * o), get(PULSED, DPW1 + 2 * o));
    let (mut ps, depth) = (get(SYNC, PS1 + o), get(SYNC, SD1 + o));
    let (mut ratio, dratio) = (get(SYNC, SR1 + 2 * o), get(SYNC, DSR1 + 2 * o));
    let (mut mix, dmix) = (get(SHAPER, SHM1 + 2 * o), get(SHAPER, DSHM1 + 2 * o));
    let (mut drive, ddrive) = (get(SHAPER, SHK1 + 2 * o), get(SHAPER, DSHK1 + 2 * o));
    let k = &SHAPER_COEF[usize::from(c.wave[o].min(4))];
    for (x, &m) in buf.iter_mut().zip(modulation.m) {
        inc = inc + dinc;
        w = w + dw;
        p = p + inc;
        let wrapped = ge(p, one);
        p = p - and0(wrapped, one);
        let mut pm = p;
        if MOD {
            pm = fma(modulation.fm, m, pm);
            pm = pm - vfloor(pm);
        }
        let (mut q, mut g, mut window) = (pm, a, one);
        if SYNC {
            ratio = ratio + dratio;
            ps = if MOD {
                pm * ratio
            } else {
                sel(wrapped, p * ratio, fma(inc, ratio, ps))
            };
            ps = ps - vfloor(ps);
            q = ps;
            let rise = smooth_step(vmin(splat(4.0) * vmin(pm, one - pm), one));
            window = fma(depth, rise - one, one);
            if !SHAPER {
                g = a * window;
            }
        }
        // SAFETY: `t` is a set's levels (`level`), and phases are in 0..1
        let mut v = unsafe { tab_read(&t, q * size, w) };
        if PULSED {
            pw = pw + dpw;
            let q2 = q - pw;
            let q2 = q2 + and0(lt(q2, zero), one);
            // SAFETY: as above
            v = v - unsafe { tab_read(&t, q2 * size, w) };
        }
        if SHAPER {
            if SYNC {
                v = v * window;
            }
            mix = mix + dmix;
            drive = drive + ddrive;
            v = shape(v, mix, drive, k);
        }
        if MOD {
            v = v * fma(modulation.ring * splat(1.0 / SINE_PEAK), m, one - modulation.ring);
        }
        *x = fma(g, v, *x);
    }
    l.set(PH1 + o, p);
    l.set(INC1 + 2 * o, inc);
    l.set(TW1 + 3 * o, w);
    if PULSED {
        l.set(PW1 + 2 * o, pw);
    }
    if SYNC {
        l.set(PS1 + o, ps);
        l.set(SR1 + 2 * o, ratio);
    }
    if SHAPER {
        l.set(SHM1 + 2 * o, mix);
        l.set(SHK1 + 2 * o, drive);
    }
}
/// 2 x^2 to x = 0.5, then 1 - 2 (1 - x)^2, for x in 0..1.
#[inline(always)]
fn smooth_step(x: V) -> V {
    let y = splat(1.0) - x;
    sel(
        lt(x, splat(0.5)),
        splat(2.0) * x * x,
        fma(splat(-2.0) * y, y, splat(1.0)),
    )
}

/// Oscillator `o` of the sync kernels, its loop chosen once a step.
#[inline(always)]
fn osc_stage(l: &mut Lane, o: usize, s: &Sound, c: &Ctl, a: V, buf: &mut [V], modulation: Option<&Modulation>) {
    let not_pulse = s.plan.wave_box && c.wave[o] != 2;
    let shaped = s.plan.shaper[o] && c.wave[o] != 2; // (a pulse passes)
    let pulsed = s.plan.osc[o] == Wave::Pulse && !not_pulse && !shaped;
    let still = Modulation {
        m: &[splat(0.0); SUB],
        fm: splat(0.0),
        ring: splat(0.0),
    };
    let m = modulation.unwrap_or(&still);
    macro_rules! run {
        ($($sync:literal $pulse:literal $mod:literal $shaper:literal)*) => {
            match (s.plan.sync[o], pulsed, modulation.is_some(), shaped) {
                $(($sync, $pulse, $mod, $shaper) => osc_run::<$sync, $pulse, $mod, $shaper>(l, o, c, a, buf, m),)*
                (_, true, _, true) => {} // (never: a shaped oscillator is not a pulse here)
            }
        };
    }
    run!(false false false false  true false false false
         false true  false false  true true  false false
         false false true  false  true false true  false
         false true  true  false  true true  true  false
         false false false true   true false false true
         false false true  true   true false true  true);
}

/// The noise generator added into `buf` (va-units-2026-12-14 U, V): per voice a uniform white value a sample, through the tone's
/// first-order shelf: high x + (low - high) x its one-pole low-pass.
#[inline(never)]
fn noise_run(l: &mut Lane, c: &Ctl, buf: &mut [V]) {
    let mut lp = l.get(NLP);
    let k = splat(c.noise_c);
    let vel = l.get(VNOI);
    let hi = vel * splat(c.noise_amp * c.noise_high);
    let d = vel * splat(c.noise_amp * (c.noise_low - c.noise_high));
    let mut state = [0; W];
    state.copy_from_slice(&l.p.nrng[l.o..l.o + W]);
    for y in buf {
        let x = uniform_step(&mut state);
        lp = fma(k, x - lp, lp);
        *y = fma(hi, x, fma(d, lp, *y));
    }
    l.p.nrng[l.o..l.o + W].copy_from_slice(&state);
    l.set(NLP, lp);
}

/// The modifier's wave folder (verified 2026-12-17: 0.025-0.48 dB RMS across types 0-1 and texture, pre-filter after the
/// oscillators' high-pass).
#[inline(never)]
fn wave_folder_run(l: &mut Lane, s: &Sound, buf: &mut [V]) {
    const IN_SCALE: f32 = -0.0625 / SINE_PEAK;
    const OUT_SCALE: f32 = -16.0 * SINE_PEAK;
    const PRE_GAIN: f32 = 1.259_948_7;
    const ONE_24: f32 = 16777216.0;
    #[derive(Clone, Copy, Default)]
    struct Voice {
        s0: f32,
        s1: f32,
        mix: f32,
        slope: f32,
        gain: f32,
        wet: f32,
        q: f32,
        s: f32,
    }
    let fl = &s.folder;
    let (ty_a, ty_b) = if fl.kind != 0 {
        (0.905_365, 0.90625)
    } else {
        (0.010_559_082, 0.011_413_574)
    };
    let unit = |x: f32| x.clamp(-1.0, 1.0);
    let half = |x: f32| x.clamp(-1.0, 0.0);
    let mut voices: [Voice; W] = core::array::from_fn(|i| {
        let vel = if fl.has_vel { l.at(VFOLD, i) as i32 } else { 0 };
        let d = (i32::from(fl.depth) + vel).clamp(0, 255);
        let fc = folder_coef(fl.kind, d);
        let eg = if s.plan.mod_eg { l.at(MVO, i) } else { 0.0 };
        let lfo = if s.plan.mod_lfo { l.at(MLV, i) } else { 0.0 };
        let depth = half((half(fc.dpt + fl.eg_dpt * eg) + fl.lfo_dpt * lfo) * 2.0);
        let mix = if d == 255 {
            -0.5
        } else {
            -(((d << 6) & 0xffc0) as f32) * (1.0 / 32768.0)
        };
        let q = (ty_b * ONE_24 + ty_a * ONE_24 * depth).clamp(-ONE_24, ONE_24) as i32;
        Voice {
            s0: l.at(FS0, i),
            s1: l.at(FS1, i),
            mix: fc.mix,
            slope: fc.slope,
            gain: fc.gain,
            wet: half((half(mix + fl.eg_mix * eg) + fl.lfo_mix * lfo) * 4.0),
            q: q as f32,
            s: (q >> 9) as f32 * (1.0 / 128.0),
        }
    });
    for frame in buf {
        let mut smp = Lanes::of(*frame);
        for (v, out) in voices.iter_mut().zip(&mut smp.0) {
            if v.wet == 0.0 {
                continue;
            }
            let x = *out * IN_SCALE;
            v.s0 = unit(v.s0 + fl.tex_a * (v.s0 - x));
            let hp = unit(x - v.s0);
            v.s1 = unit(v.s1 + fl.tex_b * (v.s1 - hp));
            let t = unit(fl.tex_c * v.s1);
            let u = unit((x + fl.tex_d * (x - t)) * PRE_GAIN);
            let au = u.abs();
            let v15 = ((au * au - au) * -65536.0) as i32 as f32 * (1.0 / 32768.0);
            let wi = ((v15 * v.q) as i32 as u32) << 10 & 0x00ff_ff00;
            let v6 = wi as f32 * (1.0 / ONE_24);
            let v6 = (v6 * v6 - v6) * if u < 0.0 { -0.5 } else { 0.5 };
            let v6 = unit(v6 * -8.0);
            let b = unit(v.s * v.s * (u * 8.0));
            let b = b + b * (b.abs() * -0.5);
            let y = v6 + v.mix * b;
            let slope = (v.slope * au - v.slope).clamp(-32768.0, 32768.0);
            let gain = (v.gain + slope).clamp(-32768.0, 32768.0) as i32 as f32;
            let y = unit(y * (gain * (1.0 / 32768.0)));
            *out = (x + v.wet * (x - y)) * OUT_SCALE;
        }
        *frame = Lanes::from_fn(|i| smp.0[i]);
    }
    for (i, v) in voices.iter().enumerate() {
        l.p.f[FS0][l.o + i] = v.s0;
        l.p.f[FS1][l.o + i] = v.s1;
    }
}

/// `y - ` its one-pole low-pass (kept in HPL), in place.
#[inline(always)]
fn high_pass(l: &mut Lane, k: V, buf: &mut [V]) {
    let mut lp = l.get(HPL);
    for y in buf {
        lp = fma(k, *y - lp, lp);
        *y = *y - lp;
    }
    l.set(HPL, lp);
}

/// The sync kernels' sources: oscillator 3 first when it modulates (its table values in m, at any out level), then 1-2 reading it;
/// the noise; the sound's high-pass; the wave folder.
#[inline(never)]
fn oscillators_x(l: &mut Lane, s: &Sound, c: &Ctl, buf: &mut [V]) {
    let n = buf.len();
    buf.fill(splat(0.0));
    let level = |l: &Lane, o: usize| {
        let a = splat(c.osc[o]);
        if s.has_osc_vel {
            a * l.get(VO1 + o)
        } else {
            a
        }
    };
    let mut m = [splat(0.0); SUB];
    if s.plan.mod3 {
        osc_stage(l, 2, s, c, splat(1.0), &mut m[..n], None);
        if s.plan.sounds(2) {
            let a = level(l, 2);
            for (y, &m) in buf.iter_mut().zip(&m) {
                *y = fma(a, m, *y);
            }
        }
    }
    let t = law_tables();
    // a modulation depth: the sound's, or each voice's by its velocity
    let depth = |l: &Lane, on: bool, by_velocity: bool, depth: f32, raw: u8, vel: usize, table: &[f32; 256]| match on {
        false => splat(0.0),
        true if !by_velocity => splat(depth),
        true => Lanes::from_fn(|i| table[(i32::from(raw) + l.at(vel, i) as i32).clamp(0, 255) as usize]),
    };
    for o in 0..if s.plan.mod3 { 2 } else { 3 } {
        if !s.plan.sounds(o) {
            continue;
        }
        let a = level(l, o);
        let modulation = (o < 2 && (s.plan.fm[o] || s.plan.ring[o])).then(|| Modulation {
            m: &m,
            fm: depth(l, s.plan.fm[o], s.has_fm_vel, c.fm[o], c.fm_raw[o], VFM1 + o, &t.fm_idx),
            ring: depth(
                l,
                s.plan.ring[o],
                s.osc_mod_vel_mask & 16 != 0,
                c.ring[o],
                c.ring_raw[o],
                VRING1 + o,
                &t.ring_mix,
            ),
        });
        osc_stage(l, o, s, c, a, buf, modulation.as_ref());
    }
    if s.plan.noise && !s.noise_sel {
        noise_run(l, c, buf);
    }
    high_pass(l, splat(s.hp_k), buf);
    if s.plan.folder {
        wave_folder_run(l, s, buf);
    }
}

// ---- filters: the reference's sections (va-round5 F1: every type's response is these, within 0.001 dB) -------------------
/// The parts of a filter: none, a state-variable section (low, high or band output) with a unit delay in its loop (lp += F bp;
/// hp = x - lp - q bp; bp += F hp), or a one-pole (y += c (x - y); low or high output).
type Part = u8;
const NONE: Part = 0;
const LOW: Part = 1;
const HIGH: Part = 2;
const BAND: Part = 3;
const POLE_LOW: Part = 4;
const POLE_HIGH: Part = 5;
/// Each type's two parts (the first with the resonance's q, the second at q = 1): thru, LPF24, LPF18, LPF12, LPF6, HPF24, HPF18,
/// HPF12, HPF6, BPF12, BPF6.
const KINDS: [(Part, Part); 11] = [
    (NONE, NONE),
    (LOW, LOW),
    (LOW, POLE_LOW),
    (LOW, NONE),
    (POLE_LOW, NONE),
    (HIGH, HIGH),
    (HIGH, POLE_HIGH),
    (HIGH, NONE),
    (POLE_HIGH, NONE),
    (BAND, BAND),
    (BAND, NONE),
];
const fn is_section(p: Part) -> bool {
    matches!(p, LOW | HIGH | BAND)
}
const fn is_pole(p: Part) -> bool {
    matches!(p, POLE_LOW | POLE_HIGH)
}

/// Runs a filter whose fields start at `s` (L1 or H1): its coefficients ramped over the step.
#[inline(always)]
fn filter_run<const A: Part, const B: Part>(l: &mut Lane, s: usize, buf: &mut [V]) {
    let [mut s1, mut s2, mut s3, mut s4] = [l.get(s), l.get(s + 1), l.get(s + 2), l.get(s + 3)];
    let (mut f, df) = (l.get(s + 4), l.get(s + 5));
    let (mut qa, dqa) = (l.get(s + 6), l.get(s + 7));
    let (mut qb, dqb) = (l.get(s + 8), l.get(s + 9));
    let (mut fb, dfb) = (l.get(s + 10), l.get(s + 11));
    let zeros = A == LOW || A == HIGH;
    let (mut kz, dkz) = if zeros {
        (l.get(s + 12), l.get(s + 13))
    } else {
        (splat(0.0), splat(0.0))
    };
    let mut hpz = if A == HIGH { l.get(s + 14) } else { splat(0.0) };
    for y in buf {
        f = f + df;
        qa = qa + dqa;
        qb = qb + dqb;
        if is_section(B) {
            fb = fb + dfb;
        }
        if zeros {
            kz = kz + dkz;
        }
        let mut x = *y;
        if zeros {
            let prev = s1;
            s1 = fma(f, s2, s1);
            let hp = x - s1 - qa * s2;
            s2 = fma(f, hp, s2);
            if A == LOW {
                x = fma(kz, prev - s1, s1);
            } else {
                x = fma(kz, hpz - hp, hp);
                hpz = hp;
            }
        } else if A == BAND {
            // the band-pass section: hp -> bp -> lp update order (0.0003-0.03 dB RMS)
            let hp = x - s1 - qa * s2;
            s2 = fma(f, hp, s2);
            s1 = fma(f, s2, s1);
            x = s2;
        } else {
            // a one-pole; its c rides in qa
            s1 = fma(qa, x - s1, s1);
            x = if A == POLE_LOW { s1 } else { x - s1 };
        }
        if B == LOW || B == HIGH {
            s3 = fma(fb, s4, s3);
            let hp = x - s3 - qb * s4;
            s4 = fma(fb, hp, s4);
            x = if B == LOW { s3 } else { hp };
        } else if B == BAND {
            let hp = x - s3 - qb * s4;
            s4 = fma(fb, hp, s4);
            s3 = fma(fb, s4, s3);
            x = s4;
        } else if is_pole(B) {
            s3 = fma(qb, x - s3, s3);
            x = if B == POLE_LOW { s3 } else { x - s3 };
        }
        *y = x;
    }
    for (k, x) in [(0, s1), (1, s2), (2, s3), (3, s4), (4, f), (6, qa), (8, qb), (10, fb)] {
        l.set(s + k, x);
    }
    if zeros {
        l.set(s + 12, kz);
    }
    if A == HIGH {
        l.set(s + 14, hpz);
    }
}
/// Shared by every kernel (not inlined into each: the code stays small); the type is chosen once a step, the loops have no branch.
#[inline(never)]
#[cfg_attr(target_os = "linux", link_section = ".text.hot.va")]
fn filter_stage(kind: u8, l: &mut Lane, s: usize, buf: &mut [V]) {
    match kind {
        1 => filter_run::<LOW, LOW>(l, s, buf),
        2 => filter_run::<LOW, POLE_LOW>(l, s, buf),
        3 => filter_run::<LOW, NONE>(l, s, buf),
        4 => filter_run::<POLE_LOW, NONE>(l, s, buf),
        5 => filter_run::<HIGH, HIGH>(l, s, buf),
        6 => filter_run::<HIGH, POLE_HIGH>(l, s, buf),
        7 => filter_run::<HIGH, NONE>(l, s, buf),
        8 => filter_run::<POLE_HIGH, NONE>(l, s, buf),
        9 => filter_run::<BAND, BAND>(l, s, buf),
        10 => filter_run::<BAND, NONE>(l, s, buf),
        _ => {}
    }
}

/// asin(x), 0 <= x <= 1: its series under 0.5 (relative 1e-4 there), pi/2 - acos above.
#[inline(always)]
fn asinv(x: V) -> V {
    let x2 = x * x;
    let p = fma(x2, splat(35.0 / 1152.0), splat(15.0 / 336.0));
    let s = x * fma(x2, fma(x2, fma(x2, p, splat(3.0 / 40.0)), splat(1.0 / 6.0)), splat(1.0));
    let small = lt(x, splat(0.5));
    if all(small) {
        return s;
    }
    sel(small, s, splat(FRAC_PI_2) - acosv(x))
}
/// -ln(1 - u) for 0 <= u < 1: its series under 0.25 (1e-7 relative), log2 above.
#[inline(always)]
fn nlog1m(u: V) -> V {
    let p = (1..=8)
        .rev()
        .fold(splat(1.0 / 9.0), |p, k| fma(p, u, splat(1.0 / k as f32)));
    let small = lt(u, splat(0.25));
    if all(small) {
        return u * p;
    }
    sel(small, u * p, log2v(splat(1.0) - u) * splat(-LN_2))
}
/// 1 - e^-x for x >= 0: its series under 0.25, exp2 above.
#[inline(always)]
pub(crate) fn omexp(x: V) -> V {
    let one = splat(1.0);
    let p = (2..=7).rev().fold(one, |p, k| one - x * splat(1.0 / k as f32) * p);
    let small = lt(x, splat(0.25));
    if all(small) {
        return x * p;
    }
    sel(small, x * p, one - exp2v(x * splat(-core::f32::consts::LOG2_E)))
}
/// sinh(x) and sin(x) for small x >= 0 (series), asinh(x) (series under 0.5, log above).
#[inline(always)]
fn sinhv(x: V) -> V {
    let x2 = x * x;
    x * fma(
        x2,
        fma(x2, fma(x2, splat(1.0 / 5040.0), splat(1.0 / 120.0)), splat(1.0 / 6.0)),
        splat(1.0),
    )
}
#[inline(always)]
fn sinv(x: V) -> V {
    cosv(splat(FRAC_PI_2) - x)
}
#[inline(always)]
fn asinhv(x: V) -> V {
    let x2 = x * x;
    let s = x * fma(
        x2,
        fma(x2, fma(x2, splat(-5.0 / 112.0), splat(3.0 / 40.0)), splat(-1.0 / 6.0)),
        splat(1.0),
    );
    sel(lt(x, splat(0.5)), s, log2v(x + vsqrt(x2 + splat(1.0))) * splat(LN_2))
}
/// A section's F and q (at 44.1 kHz) -> the F and q at the prepared rate with the same poles in seconds (z' = z^a, a = 44100 / rate),
/// written in small quantities so that low cutoffs keep their precision: r = sqrt(1 - qF) the poles' radius, 1 - r, and
/// s2 = (F^2 - (1 - r)^2) / 4r = sin^2(theta / 2) of the pole angle (negative: real poles, -sinh^2).
#[inline(never)]
#[cfg_attr(target_os = "linux", link_section = ".text.hot.va")]
fn match_poles(f: V, q: V, a: f32) -> (V, V) {
    let (zero, one, a) = (splat(0.0), splat(1.0), splat(a));
    let u = vmin(q * f, splat(0.999));
    let r = vsqrt(one - u);
    let om = u / (one + r);
    let s2 = vmin((f * f - om * om) / (splat(4.0) * r), one);
    let sig = splat(0.5) * nlog1m(u) * a; // the poles' decay a sample at the new rate
    let complex = lt(zero, s2);
    let mut h = a * asinv(vsqrt(vmax(s2, zero)));
    let mut sh = sinv(vmin(h, splat(FRAC_PI_2)));
    if !all(complex) {
        // (only a damping well over 1 gives real poles)
        h = a * asinhv(vsqrt(vmax(zero - s2, zero)));
        sh = sel(complex, sh, sinhv(h));
    }
    let s2n = sh * sh;
    let omn = omexp(sig);
    let rn = one - omn;
    let f2 = vmax(
        fma(omn, omn, sel(complex, splat(4.0), splat(-4.0)) * rn * s2n),
        splat(1e-12),
    );
    let f = vsqrt(f2);
    (f, omn * (one + rn) / f)
}
/// The two table levels and their crossfade for log2(increment) `lg`: u = tab_u - 4 lg (u = 4 log2(F / f0));
/// level floor(u) + 1 weighs u - floor(u). The weight ramps over the step unless the pair changed.
#[inline(always)]
fn level(l: &mut Lane, o: usize, lg: V, tab_u: f32, stride: f32, fresh: M, rn: V) {
    let (b, wt) = (TB1 + 3 * o, TW1 + 3 * o);
    let u = vmax(
        vmin(fma(lg, splat(-4.0), splat(tab_u)), splat((LEVELS - 1) as f32)),
        splat(0.0),
    );
    let m = vmin(vfloor(u), splat((LEVELS - 2) as f32));
    let w = vmin(u - m, splat(1.0));
    let ob = m * splat(stride);
    let d = ob - l.get(b);
    let start = sel(fresh, w, sel(lt(d * d, splat(0.25)), l.get(wt), w));
    l.set(b, ob);
    l.set(wt, start);
    l.set(wt + 1, (w - start) * rn);
}

// ---- LFOs (control rate) ------------------------------------------------------------------------
/// One LFO of a lane advanced over the step (its phase in field `phase`, its random value in `random`): its value at the step's
/// end (-1..1) times its delay and fade-in level, and that level. `t`: the frames since the note-on.
#[inline(always)]
fn lfo_step(l: &mut Lane, o: &Lfo, rate: f32, n: usize, phase: usize, random: usize, t: V) -> (V, V) {
    let one = splat(1.0);
    let ph = l.get(phase) + splat(n as f32 * rate);
    let wrapped = ge(ph, one);
    let ph = ph - vfloor(ph);
    l.set(phase, ph);
    if o.wave == 4 {
        // a new uniform value each cycle
        for (i, w) in Lanes::of(and0(wrapped, one)).0.iter().enumerate() {
            if *w != 0.0 {
                l.p.f[random][l.o + i] = unit_rand(&mut l.p.rng[l.o + i]);
            }
        }
    }
    let quarter = ph + splat(0.25);
    let tri = one - splat(4.0) * vabs(quarter - vfloor(quarter) - splat(0.5));
    let v = match o.wave {
        0 => ph + ph - and0(ge(ph, splat(0.5)), splat(2.0)),
        1 => sel(lt(ph, splat(0.5)), one, splat(-1.0)),
        2 => tri,
        3 => {
            // sin(pi/2 x) on the triangle: odd polynomial, 2e-6
            let x2 = tri * tri;
            let p = fma(x2, fma(x2, splat(-4.6817e-3), splat(7.96926e-2)), splat(-0.645964));
            tri * fma(x2, p, splat(FRAC_PI_2))
        }
        _ => l.get(random),
    };
    let r = one - vmin(vmax((t - splat(o.delay)) * splat(o.fade_rate), splat(0.0)), one);
    (v, one - r * r)
}

/// A band-pass section's F and q held where it stays stable once mapped to the prepared rate.
#[inline(always)]
fn hold_band(f: V, q: V) -> (V, V) {
    let f = vmin(f, splat(1.98));
    (f, vmin(q, (splat(3.98) - f * f) / (splat(2.0) * vmax(f, splat(1e-6)))))
}
/// A table of the laws at `x` within 0..=top, linear between its entries.
#[inline(always)]
fn table_at(t: &[f32], x: V, floor: V) -> V {
    debug_assert!(t.len() > Lanes::of(floor).0.iter().fold(0.0, |a: f32, &b| a.max(b)) as usize + 1);
    // SAFETY: the callers hold `floor` two under the table's length
    let (a, b) = unsafe { gather2(t.as_ptr(), floor) };
    fma(x - floor, b - a, a)
}

/// A filter's control step. The cutoff as the log of the reference's frequency fc (semitones re 1 Hz: the patch's by the cutoff
/// law, with the boxes; the EG, key follow, velocity and the LFO add semitones), stopped at 22050 Hz; the reference's coefficients
/// there (laws.rs: Ft = 2 sin(pi fc / 44100), the damping q = 2^(1 - r / 32) of the resonance r, F = Ft (1 - min(q, 1) Ft / 4), q at
/// most 3 - 2F, the one-pole's c = 1 - e^(-2 pi fc / 44100)), mapped to the prepared rate, ramped over the step. Returns the
/// filter's output gain (the resonance's pass-band gain, the high-pass sections' gain), which the amplitude applies.
#[inline(never)]
#[cfg_attr(target_os = "linux", link_section = ".text.hot.va")]
fn filter_control(l: &mut Lane, s: &Sound, c: &Ctl, n: usize, lfo: V, fresh: M, rn: V) -> V {
    let first = if n == 0 { L1 } else { H1 };
    let kind = s.flt[n].kind;
    let (ka, kb) = KINDS[usize::from(kind)];
    let t = law_tables();
    let one = splat(1.0);
    let eg = fma(l.get(FENV), splat(c.feg_semis[n]) * l.get(VFEG + n), splat(c.cut[n]));
    let semi = vmin(eg + l.get(DCUT + n) + lfo, splat(TOP_SEMI));
    let fc_over_sr = exp2v(semi * splat(1.0 / 12.0)) * splat(1.0 / 44100.0); // fc / 44100, at most 0.5
    let x = fc_over_sr * splat(PI);
    let ft = vmin(splat(2.0) * cosv(splat(FRAC_PI_2) - x), splat(1.9999));
    let r = vmax(vmin(splat(c.res[n]) + l.get(VRES + n), splat(255.0)), splat(0.0));
    let mut q = exp2v(one - r * splat(1.0 / 32.0));
    // F = Ft (1 - min(q, 1) Ft / 4): stable (F^2 + 2qF <= 4 - q^2 < 4) for all q > 0 and Ft < 2.
    // The damping ceiling 3 - 2F applies only where q > 1 (r < 32), where F <= 1 so 3 - 2F >= 1.
    let mut f = ft * (one - vmin(q, one) * ft * splat(0.25));
    q = vmin(q, vmax(one, splat(3.0) - f - f));
    let kz = vmax(fc_over_sr - splat(0.5) * q * q, splat(0.0)); // resonant low-pass zero (1 - k) lp[n] + k lp[n - 1]
    let (mut fb, mut qb) = (ft * (one - ft * splat(0.25)), one); // the second section: its own F at its q of 1 (F1: LPF24 at 600-1023)
    let a = s.rate_ratio;
    if a != 1.0 {
        if is_section(ka) {
            (f, q) = match_poles(f, q, a);
            if ka == BAND {
                (f, q) = hold_band(f, q);
            }
        }
        if is_section(kb) {
            (fb, qb) = match_poles(fb, qb, a);
            if kb == BAND {
                (fb, qb) = hold_band(fb, qb);
            }
        }
    }
    let w = x * splat(2.0 * a); // the one-pole's pole e^-w at the prepared rate
    if is_pole(ka) {
        q = omexp(w);
    }
    if is_pole(kb) {
        qb = omexp(w);
    }
    l.ramp(first + 4, f, fresh, rn);
    l.ramp(first + 6, q, fresh, rn);
    l.ramp(first + 8, qb, fresh, rn);
    l.ramp(first + 10, fb, fresh, rn);
    if ka == LOW || ka == HIGH {
        l.ramp(first + 12, kz, fresh, rn);
    }
    let mut g = one;
    let ri = vmin(vfloor(r), splat(254.0));
    let u = vmax(vmin(semi, splat((HP_N - 2) as f32)), splat(0.0));
    let ui = vfloor(u);
    if is_section(ka) {
        g = table_at(&t.res_gain, r, ri);
    }
    match kind {
        5..=8 => {
            // the high-pass's gain by the log of fc (a semitone apart from 1 Hz)
            g = g * table_at(&t.hp_gain[usize::from(kind) - 5], u, ui);
            if ka == HIGH && c.res[n] > 16.0 {
                // a resonant section fades its cutoff-dependent attenuation from HPF12's (r <= 16) to 1 (r >= 112); the velocity only
                // lowers the resonance, so r <= c.res
                let w = table_at(&t.hp_res_w, r, ri);
                let g12 = table_at(&t.hp_gain[2], u, ui);
                g = g * fma(w, g12 - one, one) / g12;
            }
        }
        9.. => {
            // the band-passes: the first section fades from bp_gain(fc) at r <= 16 to 1 at r >= 112; the second holds r = 32's gain
            let w = table_at(&t.hp_res_w, r, ri);
            let band = table_at(&t.bp_gain, u, ui);
            g = g * fma(w, band - one, one);
            if kind == 9 {
                g = g * fma(splat(t.hp_res_w[32]), band - one, one);
            }
        }
        _ => {}
    }
    g
}

// ---- control step for one lane ------------------------------------------------------------------
/// The filter saturators' scales by each voice's own drive (its velocity's); returns the voices' level.
#[inline(never)]
fn control_sat_vel(l: &mut Lane, s: &Sound, c: &Ctl, fg1: V, fg: V) -> V {
    let t = law_tables();
    let drive = |l: &Lane, f: usize, i: usize| {
        if s.flt[f].kind == 0 {
            return 0;
        }
        let d = i32::from(c.sat_drive[f]) + l.at(VSAT1 + f, i) as i32;
        d.clamp(0, SAT_DRIVES as i32 - 1) as usize
    };
    // (the tables are 1 and 0 at drive 0)
    let g1 = |l: &Lane, i| t.sat_filt_gain[drive(l, 0, i)];
    let in1 = Lanes::from_fn(|i| t.sat_filt_in[drive(l, 0, i)]);
    let in2 = Lanes::from_fn(|i| t.sat_filt_in[drive(l, 1, i)] * g1(l, i) * s.f1_out_gain);
    let g = Lanes::from_fn(|i| g1(l, i) * t.sat_filt_gain[drive(l, 1, i)]);
    l.set(SAT1, in1 * fg1);
    l.set(SAT2, in2 * fg);
    if c.sat_ca != 0.0 {
        l.set(SATC, splat(s.sat_amp_in) * g * l.get(AENV) * fg);
    }
    splat(s.level_base * s.sat_amp_gain) * g
}
/// The output gains with each voice's own pan steps added to the pan box's.
#[inline(never)]
fn pan_mod(l: &Lane, s: &Sound, c: &Ctl, g: V) -> (V, V) {
    let far = &law_tables().pan_far;
    let steps = |i: usize| (l.at(PANM, i) as i32 + c.pan_box).clamp(-64, 64);
    let side = |far_side: bool, i| {
        if far_side {
            far[steps(i).unsigned_abs() as usize]
        } else {
            1.0
        }
    };
    let left = Lanes::from_fn(|i| side(steps(i) > 0, i));
    let right = Lanes::from_fn(|i| side(steps(i) < 0, i));
    (g * splat(s.pan_l) * left, g * splat(s.pan_r) * right)
}

/// One control step of a lane: the envelopes, LFOs, drift, pitch, filters and gains, and the ramps to their values at its end.
/// Of `units` (filter 1, filter 2, oscillator 3) the plan has the ones that are true.
// One copy for every kernel but the sync ones, next to the other code of a step (`.text.hot.va`): on a core with a 2-way
// instruction cache (Cortex-A53) their addresses decide how often they push each other out (docs/cost.md).
#[inline(never)]
#[cfg_attr(target_os = "linux", link_section = ".text.hot.va")]
fn control(l: &mut Lane, s: &Sound, c: &Ctl, units: [bool; 3]) {
    control_step::<false>(l, s, c, units);
}
#[inline(never)]
fn control_sync(l: &mut Lane, s: &Sound, c: &Ctl, units: [bool; 3]) {
    control_step::<true>(l, s, c, units);
}
/// `SYNC`: the sync kernels' (the others compile without the sync terms).
#[inline(always)]
fn control_step<const SYNC: bool>(l: &mut Lane, s: &Sound, c: &Ctl, [f1, f2, o3]: [bool; 3]) {
    let fresh = lt(splat(0.5), l.get(FRESH));
    let rn = splat(c.rn);
    let (zero, one, frames) = (splat(0.0), splat(1.0), splat(c.n as f32));
    if c.time_vel & 1 != 0 {
        env_step_time_vel(l, s, c, Eg::Amp);
    } else if c.amp_age.is_some() {
        env_step_aged(l, AENV, &c.amp, &c.amp_age_step, s.amp.sustain);
    } else {
        env_step(l, AENV, c.amp.lanes(), s.amp.sustain);
    }
    if f1 || f2 {
        if c.time_vel & 2 != 0 {
            env_step_time_vel(l, s, c, Eg::Filter);
        } else if c.feg_age.is_some() {
            env_step_aged(l, FENV, &c.feg, &c.feg_age_step, s.feg.sustain);
        } else {
            env_step(l, FENV, c.feg.lanes(), s.feg.sustain);
        }
    }
    // pitch: key (with the sound's offsets) + the channel's bend + the unison copy's detune + the glide
    let mut semis = l.get(KEY);
    if c.has_bend {
        semis = semis + Lanes::from_fn(|i| c.bend[usize::from(l.p.channel[l.o + i] & 15)]);
    }
    let copy = |l: &Lane, i| (l.at(UC, i) as usize) & 3;
    if s.unison > 1 {
        semis = semis + Lanes::from_fn(|i| c.uni_det[copy(l, i)]);
    }
    if s.porta {
        // the glide's offset toward 0, linearly; a box on the time moves a glide under way (va-round7 A2)
        let rate = if s.porta_time_mode & 1 != 0 {
            l.get(GRATE)
        } else {
            splat(c.porta_rate)
        };
        let g = l.get(GOFF);
        let a = vmax(vabs(g) - rate * frames, zero);
        let g = sel(lt(g, zero), zero - a, a);
        l.set(GOFF, g);
        semis = semis + g;
    }
    let mut lfo_pitch = [zero; 3];
    let mut lfo_cut = [zero; 2];
    let mut lfo_amp = zero;
    let mut osc_lfo = [zero; 3];
    if s.plan.lfo.contains(&true) || s.plan.osc_lfo.contains(&true) || (SYNC && s.plan.mod_lfo) {
        let t = l.get(LT) + frames;
        l.set(LT, t);
        if s.plan.lfo[0] {
            let (v, m) = lfo_step(l, &s.lfo[0], c.lfo_rate[0], c.n, LP0, LR0, t);
            lfo_pitch = c.lfo_pitch.map(|depth| v * m * splat(depth));
        }
        for o in 0..3 {
            if s.plan.osc_lfo[o] {
                let (v, m) = lfo_step(l, &s.osc_lfo[o], c.lfo_rate[3 + o], c.n, LO1 + o, LOR1 + o, t);
                osc_lfo[o] = v * m;
            }
        }
        if SYNC && s.plan.mod_lfo {
            let (v, m) = lfo_step(l, &s.folder.lfo, s.folder.lfo.rate, c.n, MLP, MLR, t);
            l.set(MLV, v * m);
        }
        if s.plan.lfo[1] {
            let (v, m) = lfo_step(l, &s.lfo[1], c.lfo_rate[1], c.n, LP1, LR1, t);
            lfo_cut = c.lfo_cut.map(|depth| v * m * splat(depth));
        }
        // amplitude: dB = -depth (1 - value): the top is the level; delay and fade-in reuse the pitch LFO's laws (verified 2026-12-17)
        if s.plan.lfo[2] {
            let (v, m) = lfo_step(l, &s.lfo[2], c.lfo_rate[2], c.n, LP2, LR2, t);
            let v = if s.lfo[2].wave == 0 { zero - v } else { v }; // falling sawtooth (1 - 2 ph)
            lfo_amp = (v * splat(c.lfo_amp) - splat(c.lfo_amp.abs())) * m;
        }
    }
    // drift: advance each oscillator's knot phase; a new uniform knot when it wraps
    let move_by = c.n as f32 * s.drift_rate;
    let oscillators = if o3 { 3 } else { 2 };
    for knots in 0..oscillators {
        let (a, b, phase) = (DA1 + 3 * knots, DB1 + 3 * knots, DP1 + 3 * knots);
        let at = l.get(phase) + splat(move_by);
        l.set(phase, wrap(at));
        if all(lt(at, one)) {
            continue;
        }
        for (i, &at) in Lanes::of(at).0.iter().enumerate() {
            if at >= 1.0 {
                let v = l.o + i;
                l.p.f[a][v] = l.p.f[b][v];
                l.p.f[b][v] = unit_rand(&mut l.p.rng[v]);
            }
        }
    }
    // the oscillators' EGs (sync, pulse width, wave shaper) and dynamic pulse width (LFO + EG + box)
    for o in 0..3 {
        if s.plan.osc_eg[o] {
            env_step(l, OE1 + 4 * o, c.osc_eg[o].lanes(), s.osc_eg[o].sustain);
        }
    }
    let osc_eg = |l: &Lane, o: usize| l.get(OE1 + 4 * o);
    let velocity = |bit: u8| SYNC && s.osc_mod_vel_mask & bit != 0;
    for o in 0..3 {
        let by_lfo = s.plan.osc_lfo[o];
        let moved = o == 2 || by_lfo || s.plan.osc_eg[o] || velocity(8);
        if s.plan.osc[o] != Wave::Pulse || !moved {
            continue;
        }
        let mut raw = splat(c.pw_raw[o]);
        if velocity(8) {
            raw = raw + l.get(VPW1 + o);
        }
        if by_lfo {
            raw = fma(osc_lfo[o], splat(c.pw_depth[o]), raw);
        }
        if s.plan.osc_eg[o] {
            raw = fma(osc_eg(l, o), splat(s.pw_eg[o]), raw);
        }
        let w = fma(raw, splat(0.98 / 256.0), splat(0.01));
        l.ramp(PW1 + 2 * o, vmax(vmin(w, splat(0.99)), splat(0.01)), fresh, rn);
    }
    if SYNC && s.plan.mod_eg {
        env_step(l, ME, c.mod_eg.lanes(), s.folder.eg.sustain);
        l.set(MVO, l.get(ME));
    }
    // each oscillator's sync pitch S (0-192), and its wave shaper's mix and drive
    let mut sync = [zero; 3];
    for o in 0..if SYNC { 3 } else { 0 } {
        let by_lfo = s.plan.osc_lfo[o];
        if s.plan.sync[o] {
            let mut x = splat(c.sync[o]);
            if velocity(2) {
                x = x + l.get(VSYNC1 + o);
            }
            if s.plan.osc_eg[o] {
                x = fma(osc_eg(l, o), splat(c.sync_eg[o]), x);
            }
            if by_lfo {
                x = fma(osc_lfo[o], splat(c.sync_lfo[o]), x);
            }
            sync[o] = vmax(vmin(x, splat(192.0)), zero);
        }
        if s.plan.shaper[o] {
            let mut x = splat(c.shaper[o]);
            if velocity(4) {
                x = x + l.get(VSH1 + o);
            }
            if s.plan.osc_eg[o] {
                x = fma(osc_eg(l, o), splat(s.shaper_eg[o]), x);
            }
            if by_lfo {
                x = fma(osc_lfo[o], splat(s.shaper_lfo[o]), x);
            }
            let x = vmax(vmin(x, splat(255.0)), zero);
            let m = sel(ge(x, splat(254.5)), one, x * splat(1.0 / 256.0));
            l.ramp(SHM1 + 2 * o, m, fresh, rn);
            l.ramp(SHK1 + 2 * o, m, fresh, rn);
        }
    }
    if s.plan.pitch_eg {
        if c.time_vel & 4 != 0 {
            env_step_time_vel(l, s, c, Eg::Pitch);
        } else {
            env_step(l, PENV, c.peg.lanes(), s.peg.sustain);
        }
    }
    for o in 0..oscillators {
        let knots = DA1 + 3 * o;
        let (a, b, phase) = (l.get(knots), l.get(knots + 1), l.get(knots + 2));
        let drift = fma(splat(s.drift_amp), fma(b - a, phase, a), l.get(DS1 + o));
        let mut p = semis + drift + lfo_pitch[o] + splat(c.freq[o]);
        if s.plan.pitch_eg {
            let eg = l.get(PENV);
            let eg = if velocity(1) { eg * l.get(VPEG1 + o) } else { eg };
            p = fma(eg, splat(s.pitch_eg[o]), p);
        }
        let mut lg = fma(p, splat(1.0 / 12.0), splat(s.pitch[o]));
        let inc = vmin(exp2v(lg), splat(0.45));
        l.ramp(INC1 + 2 * o, inc, fresh, rn);
        if SYNC && s.plan.sync[o] {
            // the slave's ratio (ramped), the window's depth, and the slave's log2 increment
            let scale = one - (lg - splat(s.sync_lg0)) * splat(s.sync_key);
            let x = sync[o] * vmax(vmin(scale, one), zero);
            l.set(SD1 + o, smooth_step(vmin(x * splat(0.25), one)));
            let octaves = x * splat(s.sync_oct);
            l.ramp(SR1 + 2 * o, vmin(exp2v(octaves), splat(0.45) / inc), fresh, rn);
            lg = lg + octaves;
        }
        level(l, o, lg, s.tab_u, c.stride[o], fresh, rn);
    }
    // the filters' output gains (filter 1's saturator runs between them, seeing filter 1's only)
    let fg1 = if f1 {
        filter_control(l, s, c, 0, lfo_cut[0], fresh, rn)
    } else {
        one
    };
    let fg2 = if f2 {
        filter_control(l, s, c, 1, lfo_cut[1], fresh, rn)
    } else {
        one
    };
    let fg = fg1 * fg2;
    // amplitude: EG x volume x fade x the sound's level and gain, equal-power pan
    let fade = vmax(l.get(FADE) - l.get(DFADE) * frames, zero);
    l.set(FADE, fade);
    let mut lvl = splat(c.level);
    if s.has_sat_vel {
        lvl = control_sat_vel(l, s, c, fg1, fg);
    } else if c.sat {
        // saturator input scales on the buffer (the filters' gain and the amplitude EG come later)
        if c.sat_f1 != 0.0 {
            l.set(SAT1, splat(c.sat_f1) * fg1);
        }
        if c.sat_f2 != 0.0 {
            l.set(SAT2, splat(c.sat_f2) * fg);
        }
        if c.sat_ca != 0.0 {
            l.set(SATC, splat(c.sat_ca) * l.get(AENV) * fg);
        }
    }
    let mut g = l.get(AENV) * l.get(VOL) * l.get(VELG) * fade * lvl * splat(s.gain) * fg;
    if s.plan.lfo[2] {
        g = g * exp2v(lfo_amp);
    }
    let (mut left, mut right) = if s.pan_mod {
        pan_mod(l, s, c, g)
    } else {
        (g * splat(s.pan_l * c.bal[0]), g * splat(s.pan_r * c.bal[1]))
    };
    if s.unison > 1 {
        // a unison copy's level and place in the spread
        left = left * Lanes::from_fn(|i| c.uni_level[0][copy(l, i)]);
        right = right * Lanes::from_fn(|i| c.uni_level[1][copy(l, i)]);
    }
    l.ramp(GL, left, none(), rn);
    l.ramp(GR, right, none(), rn);
    l.set(FRESH, zero);
}

/// One filter saturator stage: s = z / sqrt(1 + z^2), y = (s + 0.25 s^2 - m) / gi with z = gi * x and 5 Hz DC removal.
#[inline(never)]
fn saturate_filter(l: &mut Lane, scale: usize, dc: usize, k: f32, buf: &mut [V]) {
    let (k, one, quarter) = (splat(k), splat(1.0), splat(0.25));
    let gi = l.get(scale);
    let inv = one / vmax(gi, splat(1e-30));
    let active = lt(splat(0.0), gi);
    let mut m = l.get(dc);
    for y in buf {
        let x = *y;
        let z = gi * x;
        let s = z * vrsqrt(fma(z, z, one));
        let e = quarter * s * s;
        m = fma(k, e - m, m);
        *y = sel(active, (s + (e - m)) * inv, x);
    }
    l.set(dc, m);
}
/// After the filters: filter 2's saturator (when active), then the amplitude saturator (after the amplitude EG and the out levels).
#[inline(never)]
fn saturate(l: &mut Lane, s: &Sound, c: &Ctl, buf: &mut [V]) {
    if c.sat_f2 != 0.0 || s.has_sat_vel {
        saturate_filter(l, SAT2, SDC2, s.sat_k, buf);
    }
    if c.sat_ca == 0.0 {
        return;
    }
    // DC tracked in buffer units (sg = s / gi, q = alpha * s * sg) so a fast decay to 0 never divides m by a tiny gi.
    let (k, one) = (splat(s.sat_k), splat(1.0));
    let gi = l.get(SATC);
    let inv = one / vmax(gi, splat(1e-30));
    let (al, lim, nlim) = (splat(0.116133), splat(5.333333), splat(-5.333333));
    let mut m = l.get(SDCA);
    for y in buf {
        let x = *y;
        let z0 = gi * x;
        let z = vmin(vmax(z0, nlim), lim);
        let rs = vrsqrt(fma(z, z, one));
        let s = z * rs;
        let sg = sel(lt(vabs(z0), lim), x * rs, s * inv);
        let q = al * s * sg;
        m = fma(k, q - m, m);
        *y = sg + (q - m);
    }
    l.set(SDCA, m);
}

#[inline(always)]
fn amp(l: &mut Lane, buf: &[V], out: &mut [Buf; 2]) {
    let (mut gl, dgl) = (l.get(GL), l.get(DGL));
    let (mut gr, dgr) = (l.get(GR), l.get(DGR));
    let [left, right] = out;
    for ((&x, l), r) in buf.iter().zip(left).zip(right) {
        gl = gl + dgl;
        gr = gr + dgr;
        *l = fma(x, gl, *l);
        *r = fma(x, gr, *r);
    }
    l.set(GL, gl);
    l.set(GR, gr);
}

// The models (docs/models.md). A voice latches its model's oscillator high-pass coefficient (MHPK, 0 when off) and output
// polarity (MINV) at note-on. The pool knows whether any live voice has one, so a neutral pool skips both calls; the bodies stay
// out of line so they are not duplicated into every kernel.
#[inline(never)]
fn model_high_pass(l: &mut Lane, buf: &mut [V]) {
    if (0..W).any(|i| l.at(MHPK, i) != 0.0) {
        let k = l.get(MHPK);
        high_pass(l, k, buf);
    }
}
#[inline(never)]
fn model_invert(l: &mut Lane, buf: &mut [V]) {
    if (0..W).any(|i| l.at(MINV, i) != 0.0) {
        let sign = splat(1.0) - splat(2.0) * l.get(MINV);
        for y in buf {
            *y = *y * sign;
        }
    }
}

/// Renders a control step of every voice of a pool, added into `out` (left, right).
pub(crate) type Kernel = fn(p: &mut Pool, s: &Sound, c: &Ctl, out: &mut [Buf; 2]);

/// `SYNC`: the sync kernels (every oscillator chosen at run time; O1-O3 unused).
fn run<const O1: u8, const O2: u8, const O3: u8, const F1: bool, const F2: bool, const SYNC: bool>(
    p: &mut Pool,
    s: &Sound,
    c: &Ctl,
    out: &mut [Buf; 2],
) {
    let mut bufs = [[splat(0.0); SUB]; BATCH];
    let lanes = p.n.div_ceil(W);
    for first in (0..lanes).step_by(BATCH) {
        // each stage over a few lanes in turn: out-of-order cores overlap the lanes' recurrences
        macro_rules! each {
            (|$l:ident, $buf:ident| $stage:expr) => {
                for (lane, buf) in (first..lanes).zip(&mut bufs) {
                    let ($l, $buf) = (&mut Lane::new(p, lane), &mut buf[..c.n]);
                    $stage;
                }
            };
        }
        each!(|l, buf| if SYNC {
            control_sync(l, s, c, [F1, F2, true]);
            oscillators_x(l, s, c, buf);
        } else {
            control(l, s, c, [F1, F2, O3 != OFF]);
            oscillators::<O1, O2, O3>(l, c, s, buf);
        });
        if F1 {
            each!(|l, buf| filter_stage(s.flt[0].kind, l, L1, buf));
            if c.sat && (c.sat_f1 != 0.0 || s.has_sat_vel) {
                each!(|l, buf| saturate_filter(l, SAT1, SDC, s.sat_k, buf));
            }
        }
        if F2 {
            each!(|l, buf| filter_stage(s.flt[1].kind, l, H1, buf));
        }
        if !SYNC && p.model_hp {
            each!(|l, buf| model_high_pass(l, buf));
        }
        if SYNC && s.plan.noise && s.noise_sel {
            each!(|l, buf| noise_run(l, c, buf)); // to the amplifier
        }
        if c.sat {
            each!(|l, buf| saturate(l, s, c, buf));
        }
        if p.model_inv {
            each!(|l, buf| model_invert(l, buf));
        }
        each!(|l, buf| amp(l, buf, out));
    }
}

/// By filters 1 and 2 (present or not).
type ByFilters = [[Kernel; 2]; 2];
macro_rules! by_filters {
    ($a:ident $b:ident $c:ident $sync:literal) => {
        [
            [
                run::<$a, $b, $c, false, false, $sync>,
                run::<$a, $b, $c, false, true, $sync>,
            ],
            [
                run::<$a, $b, $c, true, false, $sync>,
                run::<$a, $b, $c, true, true, $sync>,
            ],
        ]
    };
}
macro_rules! by_oscillators {
    () => { [by_oscillators!(OFF), by_oscillators!(SAW), by_oscillators!(PULSE)] };
    ($a:ident) => { [by_oscillators!($a OFF), by_oscillators!($a SAW), by_oscillators!($a PULSE)] };
    ($a:ident $b:ident) => {
        [by_filters!($a $b OFF false), by_filters!($a $b SAW false), by_filters!($a $b PULSE false)]
    };
}
static KERNELS: [[[ByFilters; 3]; 3]; 3] = by_oscillators!();
static SYNC_KERNELS: ByFilters = by_filters!(SAW SAW SAW true);

/// Whether a sound runs in the sync kernels.
pub(crate) fn in_sync_kernel(s: &Sound) -> bool {
    s.plan.sync_kernel() || s.osc_mod_vel_mask != 0
}
pub(crate) fn kernel_for(s: &Sound) -> Kernel {
    let [a, b, c] = s.plan.osc.map(usize::from);
    let kernels = if in_sync_kernel(s) {
        &SYNC_KERNELS
    } else {
        &KERNELS[a][b][c]
    };
    kernels[usize::from(s.plan.filter[0] != 0)][usize::from(s.plan.filter[1] != 0)]
}
impl From<Wave> for usize {
    fn from(w: Wave) -> usize {
        w as usize
    }
}

/// Denormals flushed to zero while it lives (speed only: no result relies on denormals).
pub(crate) struct Ftz(#[allow(dead_code)] u64);
impl Ftz {
    pub(crate) fn new() -> Ftz {
        #[cfg(target_arch = "aarch64")]
        // SAFETY: sets FPCR's FZ bit; `drop` puts the register back
        unsafe {
            let old: u64;
            core::arch::asm!("mrs {}, fpcr", out(reg) old, options(nomem, nostack));
            core::arch::asm!("msr fpcr, {}", in(reg) old | 1 << 24, options(nomem, nostack));
            Ftz(old)
        }
        #[cfg(target_arch = "x86_64")]
        // SAFETY: sets MXCSR's FTZ and DAZ bits; `drop` puts the register back
        unsafe {
            let mut old = 0u32;
            core::arch::asm!("stmxcsr [{}]", in(reg) &mut old, options(nostack));
            let new = old | 0x8040;
            core::arch::asm!("ldmxcsr [{}]", in(reg) &new, options(nostack));
            Ftz(old.into())
        }
        #[cfg(not(any(target_arch = "aarch64", target_arch = "x86_64")))]
        Ftz(0)
    }
}
impl Drop for Ftz {
    fn drop(&mut self) {
        #[cfg(target_arch = "aarch64")]
        // SAFETY: the register as `new` found it
        unsafe {
            core::arch::asm!("msr fpcr, {}", in(reg) self.0, options(nomem, nostack))
        }
        #[cfg(target_arch = "x86_64")]
        // SAFETY: the register as `new` found it
        unsafe {
            let old = self.0 as u32;
            core::arch::asm!("ldmxcsr [{}]", in(reg) &old, options(nostack));
        }
    }
}

/// The damping's resonant peak: 1 / (q sqrt(1 - q^2 / 4)) under q = sqrt 2, else 1 (no peak); no damping: no bound.
fn peak(q: f32) -> f32 {
    if q >= core::f32::consts::SQRT_2 {
        1.0
    } else if q < 1e-4 {
        1e30
    } else {
        1.0 / (q * lane0(vsqrt(splat(1.0 - q * q * 0.25))))
    }
}

/// The quiet end (docs/design.md): each released note's QEND, the amplitude envelope level at which a bound of its output, its
/// oscillators at full scale, is at -96 dBFS. The bound takes every gain on the way out as it stands now (the boxes, the host's
/// values and the note's volume; a change marks the sound for this again), the oscillator levels 1-2 at their top (a box or the
/// host may take them there) and the filters' resonant peaks at the highest cutoff the voice can still reach (its filter EG only
/// falls in the release). The note ends as a whole: the sum over its voices. Once per render call after a change, never per step.
#[inline(never)]
pub(crate) fn quiet_ends(p: &mut Pool, s: &Sound, c: &Ctl) {
    if s.nkboxes != 0 || s.part_lfo.slots != 0 {
        // polyphonic aftertouch or the part LFO may raise the cutoff or the level during the release
        let n = p.n;
        p.f[QEND][..n].fill(0.0);
        return;
    }
    let t = law_tables();
    let mut osc = 0.0; // the oscillators' loudest sum: a pulse is two table reads
    for wave in s.plan.osc {
        if wave != Wave::Off {
            osc += t.osc_level[511] * if wave == Wave::Pulse { 2.0 } else { 1.0 } * TAB_PEAK;
        }
    }
    if s.plan.ring.contains(&true) {
        osc *= TAB_PEAK / SINE_PEAK; // a ring's factor 1 - r + r m is at most the modulator's peak over the sine's
    }
    if s.plan.noise {
        osc += c.noise_amp * c.noise_low.max(c.noise_high); // the white source within +-1, the shelf's larger gain
    }
    if in_sync_kernel(s) || s.model_hp_k > 0.0 {
        osc *= 2.0; // the sync kernels' high-pass: y - its mean, at most twice the peak
    }
    if s.plan.folder {
        osc = osc.max(SINE_PEAK * 16.0);
    }
    // a high-pass's output gain at its loudest cutoff
    let hp = s.flt.map(|f| match f.kind {
        5..=8 => {
            let resonant = KINDS[usize::from(f.kind)].0 == HIGH;
            let gains = t.hp_gain[usize::from(f.kind) - 5].iter().zip(&t.hp_gain[2]);
            gains
                .map(|(&g, &g12)| if resonant { g / g12 } else { g })
                .fold(0.0, f32::max)
        }
        _ => 1.0,
    });
    let mut gain = [0f32; crate::engine::MAX_VOICES];
    for (i, gain) in gain.iter_mut().enumerate().take(p.n) {
        if !p.released(i) {
            continue;
        }
        let (mut x, mut fg) = (osc, 1.0); // the filters' output (before their gains) and their gains
        for f in 0..2 {
            let kind = s.flt[f].kind;
            if kind == 0 {
                continue;
            }
            let (ka, kb) = KINDS[usize::from(kind)];
            let r = (c.res[f] + p.f[VRES + f][i]).clamp(0.0, 255.0);
            let eg = c.feg_semis[f] * p.f[VFEG + f][i] * p.f[FENV][i];
            let lfo = if s.plan.lfo[1] { c.lfo_cut[f].abs() } else { 0.0 };
            let semi = (c.cut[f] + eg.max(0.0) + p.f[DCUT + f][i] + lfo).min(TOP_SEMI);
            let x_fc = exp2s(semi * (1.0 / 12.0)) * (PI / 44100.0);
            let ft = (2.0 * lane0(cosv(splat(FRAC_PI_2 - x_fc)))).min(1.9999);
            let q = exp2s(1.0 - r * (1.0 / 32.0));
            let big_f = ft * (1.0 - q.min(1.0) * ft * 0.25);
            let ceiling = (3.0 - big_f - big_f).max(1.0); // applies only where q > 1 (filter_control)
            if is_section(ka) {
                x *= peak(q.min(ceiling));
                let ri = r.min(254.0) as usize;
                fg *= t.res_gain[ri] + (r - ri as f32) * (t.res_gain[ri + 1] - t.res_gain[ri]);
            }
            if is_section(kb) {
                x *= peak(1.0);
            }
            fg *= hp[f];
        }
        // filter saturator: |s + 0.25 s^2 - m| / |z| <= 1.25 for all z; amplitude saturator: at most x (1 + 2 |ca| e x)
        if s.has_sat_vel {
            for f in s.flt {
                if f.kind != 0 {
                    x *= 1.25 * t.sat_filt_gain[SAT_DRIVES - 1];
                }
            }
        } else if c.sat {
            for scale in [c.sat_f1, c.sat_f2] {
                if scale != 0.0 {
                    x *= 1.25;
                }
            }
        }
        if (s.has_sat_vel || c.sat) && c.sat_ca != 0.0 {
            x *= 1.12;
        }
        let near = s.uni_gain[0][0][p.f[UC][i] as usize & 3]; // the near side's level (spread 0: both)
        *gain = p.f[VOL][i] * p.f[VELG][i] * c.level * s.gain * fg * s.pan_l.max(s.pan_r) * near * x;
    }
    for i in 0..p.n {
        if !p.released(i) {
            continue;
        }
        let same_note = |&j: &usize| p.voice[j] == p.voice[i] && p.released(j);
        let sum: f32 = (0..p.n).filter(same_note).map(|j| gain[j]).sum();
        p.f[QEND][i] = if sum > 0.0 { 1.5848932e-5 / sum } else { 2.0 }; // 10^(-96 / 20); no gain at all: it ends now
    }
}
