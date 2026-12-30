// SPDX-License-Identifier: AGPL-3.0-or-later
//! A patch's laws applied for a sample rate and a model: the [`Sound`] the audio thread plays. Main thread
//! (the math library); no allocation.
use crate::data::filters::{HP_TAB, VEL_CUT, VEL_FEG, VEL_FEG_X, VEL_X};
use crate::data::laws::*;
use crate::kernel::kernel_for;
use crate::laws::*;
use crate::math::{db, F32, F64};
use crate::params::id::*;
use crate::patch::*;
use crate::sound::*;
use crate::tables::{wave_table, TAB_F};

/// Applies a patch's laws. Any thread but the audio thread; the first call in a process builds the tables.
pub fn compile(s: &mut Sound, q: &Patch, sr: f64, m: &ModelParams) {
    crate::tables::build();
    let sr = if sr.is_finite() && sr > 0.0 {
        sr.clamp(1.0, 1e7)
    } else {
        48000.0
    };
    *s = Sound {
        plan: describe(q),
        ..Sound::default()
    };
    s.stored = stored(q);
    let curve: [f64; 128] = core::array::from_fn(|v| {
        vel_curve(
            v,
            q.get(PartVelocitySensitivityDepth),
            q.get(PartVelocitySensitivityOffset),
        )
    });
    oscillators(s, q, sr, m, &curve);
    lfos(s, q, sr);
    unison(s, q);
    amplitude_and_part(s, q, sr, m, &curve);
    filters(s, q, sr, m, &curve);
    envelopes(s, q, sr, m);
    controller_boxes(s, q);
    levels(s, q, sr, m);
    pan_and_delay(s, q, sr);
    part_lfo(s, q, sr);
    if s.plan.folder {
        folder(s, q, sr, m, &curve);
    }
    s.kernel = Some(kernel_for(s));
    s.loaded = true;
}

/// A sensitivity's raw steps at each velocity: `sens` (from its neutral 256) x the velocity x `scale`, within +-`max`.
fn velocity_steps<T: Default + Copy>(
    curve: &[f64; 128],
    sens: i32,
    steps: impl Fn(f64) -> f64,
    max: f64,
    to: impl Fn(f64) -> T,
) -> [T; 128] {
    if sens == 0 {
        return [T::default(); 128];
    }
    curve.map(|ve| to(steps(f64::from(sens) * ve).clamp(-max, max)))
}
/// The filter EG depth's (and the pitch EG depth's) factor at each velocity, x 128.
fn depth_factors(curve: &[f64; 128], sens: i32) -> [u8; 128] {
    curve.map(|ve| {
        let x = if sens < 0 { 128.0 - ve } else { ve };
        let slope = f64::from(interpolate(&VEL_FEG_X, &VEL_FEG, x as f32));
        let factor = (1.0 + f64::from(sens.abs()) * slope).max(0.0);
        (factor * 128.0).round_().min(255.0) as u8
    })
}

fn sensitivity(q: &Patch, param: usize) -> i32 {
    q.get(param) - 256
}

fn lfo(q: &Patch, params: [usize; 6], sr: f64) -> Lfo {
    let [wave, speed, reset, phase, delay, fade] = params.map(|p| q.get(p));
    lfo_laws(
        &LfoRaw {
            wave,
            speed,
            reset,
            phase,
            delay,
            fade,
        },
        sr,
    )
}

fn oscillators(s: &mut Sound, q: &Patch, sr: f64, m: &ModelParams, curve: &[f64; 128]) {
    for n in 0..3 {
        let get = |first| q.get(osc(n, first));
        let sens = |first| sensitivity(q, osc(n, first));
        let wave = get(Osc1OscillatorWave);
        s.wave[n] = wave as u8;
        s.osc[n] = osc_level(get(Osc1OscillatorOutLevel));
        s.osc_sign[n] = if get(Osc1OscillatorOutInvertEnable) != 0 {
            -1.0
        } else {
            1.0
        };
        s.pw_raw[n] = get(Osc1OscillatorPulseWidth) as f32;
        s.pw[n] = pulse_width(s.pw_raw[n]);
        (s.tab[n], s.stride[n]) = wave_table(wave, wave != 2 || s.plan.osc[n] != Wave::Pulse);
        // the oscillator's EG has the filter EG's laws (va-units-2026-12-14 S, V: attack 128 / 192, decay 192, release 128 / 192 within
        // 1-2 % of the attack, filter decay and filter release laws)
        s.osc_eg[n] = envelope(
            attack_tau(get(Osc1OscillatorEGAttackTime)),
            feg_decay_tau(get(Osc1OscillatorEGDecayTime)),
            f64::from(get(Osc1OscillatorEGSustainLevel)) / 511.0,
            feg_release_tau(get(Osc1OscillatorEGReleaseTime)),
            sr,
            m,
        );
        s.pw_depth[n] = (get(Osc1OscillatorPulseWidthLFODepth) - 128) as f32;
        let first = [
            Osc1OscillatorLFOWave,
            Osc1OscillatorLFOSpeed,
            Osc1OscillatorLFOKeyOnReset,
            Osc1OscillatorLFOPhase,
            Osc1OscillatorLFODelayTime,
            Osc1OscillatorLFOFadeInTime,
        ];
        s.osc_lfo[n] = lfo(q, first.map(|p| osc(n, p)), sr);
        let d = get(Osc1OscillatorPitch) - 504;
        let cents = f64::from(PITCH_CENTS.at_raw(d.abs())).copysign(f64::from(d));
        // PartDetune (0-255, neutral 128; verified 2026-12-17): integer cents trunc((raw - 128) * 50 / 127) clamped to [-50, +50].
        let part_cents = (((q.get(PartDetune) - 128) * 50) / 127).clamp(-50, 50);
        let octaves = f64::from(get(Osc1OscillatorOctave) - 3);
        s.pitch[n] = ((440.0 / sr).log2_() - 69.0 / 12.0 + octaves + (cents + f64::from(part_cents)) / 1200.0) as f32;
        s.lfo_pitch[n] = pitch_depth_semi(get(Osc1OscillatorPitchLFODepth) - 247) as f32;
        // Oscillator pitch EG depth (va-osc-eg-2026-12-16): driven by the shared part Pitch EG; twice the pitch LFO depth's semitones
        // at EG level 1 (+-4800 cents at 0/494), identical on osc 1-3, symmetric to 0.01 cents across 17 depths and linear in sustain (511/256/128).
        s.pitch_eg[n] = (2.0 * pitch_depth_semi(get(Osc1OscillatorPitchEGDepth) - 247)) as f32;

        let level = sens(Osc1OscillatorOutLevelVelocitySensitivity);
        s.has_osc_vel |= level != 0;
        s.vel_osc[n] = level_velocity_law(level, curve);
        // The other velocity sensitivities (measured 2026-12-17 against reference): FM level, ring and wave shaper
        // round(s * v' / 128); pulse width trunc(s * v' / 256); self sync trunc(s * v' * 192 / 32768), all added to the raw value
        // before its stop; pitch EG depth: the same multiplicative ratio curve as the filter EG depth.
        let round = |x: f64| (x / 128.0).round_();
        let (pitch, sync, shaper, width) = (
            sens(Osc1OscillatorPitchEGDepthVelocitySensitivity),
            sens(Osc1OscillatorSelfSyncPitchVelocitySensitivity),
            sens(Osc1OscillatorWaveShaperVelocitySensitivity),
            sens(Osc1OscillatorPulseWidthVelocitySensitivity),
        );
        let mut mask = [pitch != 0, sync != 0, shaper != 0, width != 0, false];
        s.vel_peg[n] = depth_factors(curve, pitch);
        s.vel_sync[n] = velocity_steps(curve, sync, |x| x * 192.0 / 32768.0, 192.0, |x| x as i16);
        s.vel_shaper[n] = velocity_steps(curve, shaper, round, 255.0, |x| x as i16);
        s.vel_pw[n] = velocity_steps(curve, width, |x| x / 256.0, 127.0, |x| x as i8);
        if n < 2 {
            let ring = sens(Osc1OscillatorRingLevelVelocitySensitivity);
            mask[4] = ring != 0;
            s.vel_ring[n] = velocity_steps(curve, ring, round, 255.0, |x| x as i16);
            let fm = sens(Osc1OscillatorFMLevelVelocitySensitivity);
            s.has_fm_vel |= fm != 0;
            s.vel_fm[n] = velocity_steps(curve, fm, round, 255.0, |x| x as i16);
        }
        for (bit, &on) in mask.iter().enumerate() {
            s.osc_mod_vel_mask |= u8::from(on) << bit;
        }
    }
    s.osc_reset = q.get(OSCReset) as u8;
    s.tab_u = (4.0 * (TAB_F / sr).log2_()) as f32;
    // Self sync (va-units-2026-12-14 S, V: a sine and a saw at keys 24-108, sync 0-192): the slave's ratio 2^(S / 48); the EG depth adds
    // depth - 256 steps of S at EG level 1, the LFO depth (depth - 256) / 2 at LFO value 1; above the frequency of key 72 at octave 3
    // the whole S scales by 1 - octaves / 4 (keys 78-108 and two octave shifts within 0.4 S). The tables are straight lines.
    s.sync_lg0 = (440.0 * (3.0f64 / 12.0).exp2_() / sr).log2_() as f32; // key 72: 523.25 Hz
    s.sync_oct = SYNC_OCT.at(192.0) / 192.0;
    s.sync_key = (SYNC_KEY.at(0.0) - SYNC_KEY.at(4.0)) / 4.0;
    s.sync_eg_step = (SYNC_EG.at(448.0) - SYNC_EG.at(64.0)) / 384.0;
    s.sync_lfo_step = (SYNC_LFO.at(448.0) - SYNC_LFO.at(64.0)) / 384.0;
    // Voltage drift
    let d = q.get(VoltageDrift) as f32;
    let at = |y: &[f32; 6]| interpolate(&DRIFT_X, y, d);
    s.drift_mean = if s.osc_reset & 2 != 0 {
        0.0
    } else {
        at(&m.drift_mean) / 100.0
    };
    s.drift_static = at(&m.drift_static_sd) * 3f32.sqrt_() / 100.0;
    s.drift_amp = at(&m.drift_amp) / 100.0;
    s.drift_rate = (1.0 / (m.drift_period * sr)) as f32;
    s.drift_cut_spread = at(&m.drift_cut);
}

fn lfos(s: &mut Sound, q: &Patch, sr: f64) {
    let pitch = [
        PitchLFOWave,
        PitchLFOSpeed,
        PitchLFOKeyOnReset,
        PitchLFOPhase,
        PitchLFODelayTime,
        PitchLFOFadeInTime,
    ];
    let filter = [
        FilterCutoffLFOWave,
        FilterCutoffLFOSpeed,
        FilterCutoffLFOKeyOnReset,
        FilterCutoffLFOPhase,
        FilterCutoffLFODelayTime,
        FilterCutoffLFOFadeInTime,
    ];
    let amplitude = [
        AmplitudeLFOWave,
        AmplitudeLFOSpeed,
        AmplitudeLFOKeyOnReset,
        AmplitudeLFOPhase,
        AmplitudeLFODelayTime,
        AmplitudeLFOFadeInTime,
    ];
    s.lfo = [pitch, filter, amplitude].map(|p| lfo(q, p, sr));
    s.lfo_cut = [Filter1FilterCutoffLFODepth, Filter2FilterCutoffLFODepth]
        .map(|p| (f64::from(q.get(p) - 256) * LFO_CUT_CENTS_PER_STEP / 100.0) as f32);
    s.lfo_cut_per_step = (LFO_CUT_CENTS_PER_STEP / 100.0) as f32;
    s.lfo_amp = lfo_amp_law(q.get(AmplitudeLevelLFODepth) - 128);
    // Amplitude LFO waves start at peak (+1, 0 dB) at phase 0 (measured 2026-12-17): saw is falling 1 - 2 ph (shift +0.5 + invert
    // in kernel.rs), square is +1/-1 (no shift), triangle and sine shift +0.25, random (S&H) steps once per cycle (no shift).
    let o = &mut s.lfo[2];
    o.phase0 += match o.wave {
        0 => 0.5,
        2 | 3 => 0.25,
        _ => 0.0,
    };
    if o.phase0 >= 1.0 {
        o.phase0 -= 1.0;
    }
    s.lfo_speed = [
        FilterCutoffLFOSpeed,
        AmplitudeLFOSpeed,
        Osc1OscillatorLFOSpeed,
        Osc2OscillatorLFOSpeed,
        Osc3OscillatorLFOSpeed,
    ]
    .map(|p| q.get(p) as i16);
}

fn unison(s: &mut Sound, q: &Patch) {
    s.unison = q.unison_voices() as u8;
    s.uni_gain = [[[1.0; 4]; 2]; 16];
    let (g, detunes): (f32, &[f32]) = match s.unison {
        2 => (0.5f64.sqrt_() as f32, &[-1.0, 1.0]),
        4 => (0.5, &[-2.0, -2.0 / 3.0, 2.0 / 3.0, 2.0]),
        _ => return,
    };
    for (copy, &detune) in detunes.iter().enumerate() {
        s.uni_mul[copy] = detune / 100.0;
        let far_db = &UNI_FAR_DB[match s.unison {
            2 => 0,
            _ if detune.abs() > 1.0 => 2,
            _ => 1,
        }];
        for (sides, &far_db) in s.uni_gain.iter_mut().zip(far_db) {
            let far = g * gain(far_db) as f32;
            let (left, right) = if detune < 0.0 { (g, far) } else { (far, g) };
            sides[0][copy] = left;
            sides[1][copy] = right;
        }
    }
}

fn amplitude_and_part(s: &mut Sound, q: &Patch, sr: f64, m: &ModelParams, curve: &[f64; 128]) {
    s.vel_amp = level_velocity_law(sensitivity(q, AmplitudeLevelVelocitySensitivity), curve);
    s.key_amp = amp_key_law(q.get(AmplitudeLevelKeyFollow));
    s.amp_headroom = amp_headroom(q.get(AmplitudeLevel));
    // EG time velocity sensitivity (amplitude, filter, pitch; verified 2026-12-17 across v=1..127, s=+-128/+-255, and vel_curve):
    // affects attack, decay and release equally, adding -round(s * v' / 256) raw steps before clamping to [0, 255].
    let times = |param| {
        let sens = sensitivity(q, param);
        (
            velocity_steps(curve, sens, |x| -(x / 256.0).round_(), 127.0, |x| x as i8),
            sens != 0,
        )
    };
    (s.vel_amp_time, s.has_amp_time_vel) = times(AmplitudeEGTimeVelocitySensitivity);
    (s.vel_feg_time, s.has_feg_time_vel) = times(FilterCutoffEGTimeVelocitySensitivity);
    (s.vel_peg_time, s.has_peg_time_vel) = times(PitchEGTimeVelocitySensitivity);
    s.raw_peg_a = q.get(PitchEGAttackTime) as u8;
    s.raw_peg_d = q.get(PitchEGDecayTime) as u8;
    s.raw_peg_r = q.get(PitchEGReleaseTime) as u8;
    s.porta = q.get(PortamentoMaster) != 0 && q.get(PartPortamentoSwitch) != 0;
    s.porta_full = q.get(PartPortamentoMode) != 0;
    s.porta_time_mode = q.get(PartPortamentoTimeMode) as u8;
    s.porta_rate = (porta_rate(q.get(PartPortamentoTime)) / sr) as f32;
    s.mono = q.get(PartMonoPolyMode) == 0;
    s.single = q.get(PartKeyAssignMode) == 0;
    let octaves = q.get(ZoneZoneOctaveShift) - 64;
    s.key_offset = (12 * octaves + (q.get(ZoneZoneTranspose) - 64) + (q.get(PartNoteShift) - 64)) as f32;
    if q.get(PartReceivePitchBend) != 0 {
        s.bend_up = (q.get(PartPitchBendRangeUpper) - 64) as f32;
        s.bend_down = (q.get(PartPitchBendRangeLower) - 64) as f32;
    }
    s.inv_sr_ln2 = (1.0 / (sr * 2f64.ln_())) as f32;
    // noise: out select 1 skips the filters (va-units-2026-12-14 U: through LPF24 at 300, select 0 -54.5 dB, 1 as unfiltered); the white
    // source's gain puts tone 64 at level 511 at the reference's -2.68 dB under a full-scale sine (RMS, U N_l511 against CAL_a)
    s.noise_sel = q.get(NoiseGeneratorOutSelect) != 0;
    s.osc_amp = core::array::from_fn(|n| q.get(osc(n, Osc1OscillatorOutSelect)) != 0 && s.plan.sounds(n));
    s.noise_gain = m.noise_gain;
    s.vel_noise = level_velocity_law(sensitivity(q, NoiseGeneratorOutLevelVelocitySensitivity), curve);
}

fn filters(s: &mut Sound, q: &Patch, sr: f64, m: &ModelParams, curve: &[f64; 128]) {
    s.rate_ratio = (44100.0 / sr) as f32;
    s.filter_cutoff_offset = m.filter_cutoff_offset_semis;
    s.filter_res_scale = m.filter_res_scale;
    s.cut_offset = part_cutoff_offset(q.get(PartFilterCutoffFrequency));
    s.res_offset = part_res_offset(q.get(PartFilterResonanceWidth));
    s.feg_off_steps = part_feg_offset(q.get(PartFEGDepth)).into();
    s.base = [Filter1FilterCutoff, Filter1FilterResonance].map(|p| q.get(p) as i16);
    for f in 0..2 {
        let get = |first| q.get(flt(f, first));
        let kind = get(Filter1FilterType);
        let part_steps = if f == 0 { f64::from(s.feg_off_steps) } else { 0.0 };
        let depth = f64::from(get(Filter1FilterCutoffEGDepth) - 256) + part_steps;
        let raw_res: f32 = s.stored[dest::RESOS[f]].into();
        let res = if m.filter_res_scale != 1.0 {
            (raw_res * m.filter_res_scale).clamp(0.0, 255.0)
        } else {
            raw_res
        };
        s.flt[f] = Filter {
            kind: if kind < FILTER_TYPES { kind as u8 } else { 0 },
            cut: cut_semi(i32::from(s.stored[dest::CUTOFFS[f]])) + m.filter_cutoff_offset_semis,
            feg: (FEG_SEMIS_PER_STEP * depth.clamp(-192.0, 192.0)) as f32,
            res,
            key_follow: m.key_follow_semis[get(Filter1FilterCutoffKeyFollow).min(5) as usize],
        };
        let sens = |first| sensitivity(q, flt(f, first));
        let cut = sens(Filter1FilterCutoffVelocitySensitivity);
        s.vel_cut[f] = curve.map(|ve| {
            let x = if cut < 0 { 128.0 - ve } else { ve };
            let semis = f64::from(cut.abs() as f32 * interpolate(&VEL_X, &VEL_CUT, x as f32));
            (semis * 8.0).round_().clamp(-1000.0, 1000.0) as i16
        });
        s.vel_feg[f] = depth_factors(curve, sens(Filter1FilterCutoffEGDepthVelocitySensitivity));
        // resonance velocity sensitivity (verified 2026-12-17 across v=1,16,32,64,96,112,127, sens +-64/+-128/+-255, F1 & F2):
        // trunc(-res * (127 - ve) / 256) for res > 0; trunc(res * ve / 256) for res < 0.
        let res = sens(Filter1FilterResonanceVelocitySensitivity);
        s.vel_res[f] = curve.map(|ve| {
            let u = if res > 0 { 127.0 - ve } else { ve };
            ((f64::from(-res.abs()) * u / 256.0) as i32).max(-127) as i8
        });
        // saturator drive velocity sensitivity (verified 2026-12-17 across v=1..127, sens +-32/+-64/+-128/+-255, F1 & F2, and vel_curve):
        // trunc(sat * 80 * ve / 32768) added to the filter's saturator drive before clamping to [0, 80] (raises from 0 too).
        let sat = sens(Filter1FilterSaturatorDriveVelocitySensitivity);
        s.has_sat_vel |= kind != 0 && sat != 0;
        s.vel_sat[f] = curve.map(|ve| (f64::from(sat) * 80.0 * ve / 32768.0).clamp(-80.0, 80.0) as i8);
    }
}

fn envelopes(s: &mut Sound, q: &Patch, sr: f64, m: &ModelParams) {
    // One-pole segments; sustain = level / 511, linear.
    // Part AEG/FEG offsets (0-127, neutral 64; verified 2026-12-17): time adds round((raw-64)*255/64) (255 at 127),
    // sustain adds round((raw-64)*511/64) (511 at 127), clamped to [0, 255] / [0, 511].
    let offsets = [
        PartAEGAttackTime,
        PartAEGDecayTime,
        PartAEGReleaseTime,
        PartFEGAttackTime,
        PartFEGDecayTime,
        PartFEGReleaseTime,
    ];
    s.part_eg_off = offsets.map(|p| part_eg_offset(q.get(p), 255) as i16);
    let time = |p, off: usize| (q.get(p) + i32::from(s.part_eg_off[off])).clamp(0, 255);
    let sustain = |p, off| part_sustain(q.get(p), q.get(off));
    let amp_release = time(AmplitudeEGReleaseTime, 2);
    let feg_release = time(FilterCutoffEGReleaseTime, 5);
    let amp = envelope(
        attack_tau(time(AmplitudeEGAttackTime, 0)),
        amp_decay_tau(time(AmplitudeEGDecayTime, 1)),
        sustain(AmplitudeEGSustainLevel, PartAEGSustainLevel),
        amp_release_tau(amp_release),
        sr,
        m,
    );
    let feg = envelope(
        attack_tau(time(FilterCutoffEGAttackTime, 3)),
        feg_decay_tau(time(FilterCutoffEGDecayTime, 4)),
        sustain(FilterCutoffEGSustainLevel, PartFEGSustainLevel),
        feg_release_tau(feg_release),
        sr,
        m,
    );
    s.amp = amp;
    s.amp_sustain = q.get(AmplitudeEGSustainLevel) as i16;
    s.feg = feg;
    // Part pitch EG (va-osc-eg-2026-12-16): shares the filter EG's attack, decay and release laws (attack 128/160, decay 144/176, release 144/176).
    s.peg = envelope(
        attack_tau(q.get(PitchEGAttackTime)),
        feg_decay_tau(q.get(PitchEGDecayTime)),
        f64::from(q.get(PitchEGSustainLevel)) / 511.0,
        feg_release_tau(q.get(PitchEGReleaseTime)),
        sr,
        m,
    );
    s.ageing = q.get(Ageing) as u8;
    let mut spread = |raw, rates: fn(&mut Sound) -> &mut [f32; 16]| {
        let r = release_age_rates(raw, s.ageing, s.inv_sr_ln2);
        *rates(s) = r.unwrap_or_default();
        r.is_some()
    };
    let amp_age = spread(amp_release, |s| &mut s.amp_rel_age);
    let feg_age = spread(feg_release, |s| &mut s.feg_rel_age);
    (s.amp_age, s.feg_age) = (amp_age, feg_age);
}

/// Every box switched on whose source and destination the core has; an oscillator's or a filter's destination only where that
/// unit's switch for the box is on. The knobs are live (`Core::set_knob`), the other sources are the channel's controllers
/// (`Core::set_controller`); what was not measured is reported ([`not_covered`]).
fn controller_boxes(s: &mut Sound, q: &Patch) {
    let (porta, copies) = (s.porta, s.unison > 1);
    for b in boxes(q) {
        let Some((unit, dests)) = b.dest().and_then(box_dest) else {
            continue;
        };
        let source = if b.key { 0 } else { b.source() };
        if source >= SOURCES as i32 {
            continue;
        }
        let (list, n, from): (&mut [Target], _, _) = if b.key {
            (&mut s.ktargets, &mut s.nktargets, s.nkboxes)
        } else {
            (&mut s.targets, &mut s.ntargets, s.nboxes)
        };
        let before = *n;
        for (k, &d) in dests.iter().enumerate() {
            let reached = match unit {
                Unit::Osc => b.on_osc(k),
                Unit::Filter => b.on_filter(k),
                Unit::Sound => true,
                Unit::Porta => porta,
                Unit::Unison => copies,
            };
            if let (true, Some(t)) = (reached, list.get_mut(usize::from(*n))) {
                *t = Target { from, dest: d as u8 };
                *n += 1;
            }
        }
        if *n == before {
            continue;
        }
        let laws = CtlBox {
            src: source as u8,
            curve: b.curve().unwrap_or(0) as u16,
            ratio: b.ratio(),
            off: b.off(),
        };
        if b.key {
            s.kboxes[usize::from(from)] = laws;
            s.nkboxes += 1;
        } else {
            s.boxes[usize::from(from)] = laws;
            s.nboxes += 1;
        }
    }
    s.knob = core::array::from_fn(|k| q.get(PartAssignableKnob1Value + k) as f32 / 1023.0);
}

fn levels(s: &mut Sound, q: &Patch, sr: f64, m: &ModelParams) {
    // Level: amplitude level law (dB), the filters' out levels, calibration. An out level: 6.0206 / 16 dB a step about 64 (va-coverage-2026-11-22
    // I: a sine through LPF24 at 1023 at 32-96, LPF12 and thru at 32 / 64 / 96: 0.37626 dB a step within 0.002 dB at every value, every type
    // alike; 0.375 before, 0.04 dB under it at 32 and 96)
    let out_db = |p| f64::from(q.get(p) - 64) * (6.0206 / 16.0);
    let (f1_out_db, f2_out_db) = (out_db(Filter1FilterOutLevel), out_db(Filter2FilterOutLevel));
    let f1_out_gain = db(f1_out_db);
    s.f1_out_gain = f1_out_gain as f32;
    let mut level_db = f64::from(AMP_LEVEL.at_raw(q.get(AmplitudeLevel))) + f1_out_db + f2_out_db + m.calibration_db;
    if high_pass_as_gain(q) {
        let law = &HP_TAB[(q.get(Filter2FilterType) - 5) as usize];
        level_db += f64::from(law.at(cut_semi(q.get(Filter2FilterCutoff))));
    }
    // Signal chain (verified 2026-12-17): F1 -> F1Sat -> F1OutLevel -> F2 -> F2Sat -> F2OutLevel -> AmpEG -> AmpSat -> AmpLevel.
    // F1OutLevel scales F2Sat's and AmpSat's inputs; F2OutLevel scales AmpSat's input; small-signal gains multiply into s.level.
    let mut g = 1.0;
    let mut filter_in = [0f32; 2];
    for f in 0..2 {
        let active = q.get(flt(f, Filter1FilterType)) != 0;
        let base_drive = q.get(flt(f, Filter1FilterSaturatorDrive));
        let drive = if active && m.filter_drive_offset > 0.0 {
            let d = (base_drive + f64::from(m.filter_drive_offset).round_() as i32).clamp(0, SAT_DRIVES as i32 - 1);
            s.stored[if f == 0 { dest::SAT1 } else { dest::SAT2 }] = d as i16;
            d
        } else {
            base_drive.min(SAT_DRIVES as i32 - 1)
        };
        if active && drive > 0 {
            let (sat_in, sat_gain) = sat_filter(drive as usize);
            let before = if f == 1 { f1_out_gain } else { 1.0 };
            filter_in[f] = (f64::from(sat_in) * g * before) as f32;
            g *= f64::from(sat_gain);
        }
    }
    [s.sat_f1, s.sat_f2] = filter_in;
    let (amp_in, amp_gain) = sat_amp(q.get(AmplitudeSaturatorDrive).min(SAT_DRIVES as i32 - 1) as usize);
    let amp_in = amp_in * db(f1_out_db + f2_out_db) / SAT_UNIT;
    s.sat_ca = (amp_in * g) as f32;
    s.sat = s.sat_f1 != 0.0 || s.sat_f2 != 0.0 || s.sat_ca != 0.0 || s.has_sat_vel;
    s.sat_amp_in = amp_in as f32;
    s.sat_amp_gain = amp_gain as f32;
    s.sat_k = one_pole(5.0, sr); // shortcut: the 5 Hz corner of the DC removal is not measured (only that no DC remains)
    s.level_base = db(level_db) as f32;
    s.level = (db(level_db) * (g * amp_gain)) as f32;
    s.amp_route =
        (1.0 / (db(level_db - f64::from(AMP_LEVEL.at_raw(q.get(AmplitudeLevel))) - m.calibration_db) * g)) as f32;
    // the synced sound's high-pass (va-units-2026-12-14 S: the windowed slave's waveform at sync 4-64 fits within 1e-5 of its energy only
    // through a first-order high-pass at 17 Hz, 16.8-17.5 at sync 4-12 and 64)
    let hz = f64::from(m.osc_highpass_hz);
    s.hp_k = one_pole(if hz > 0.0 { hz } else { 17.0 }, sr);
    s.model_hp_k = m.high_pass_coefficient(sr);
    s.model_invert = if m.output_invert { 1.0 } else { 0.0 };
    if m.chorus_mix > 0.0 {
        let depth_ms = f64::from(m.chorus_depth_ms);
        let center_ms = 1.5 + depth_ms;
        s.chorus = crate::chorus::ChorusParams {
            mix: m.chorus_mix,
            rate: (f64::from(m.chorus_rate_hz) / sr) as f32,
            center: (center_ms * 1e-3 * sr) as f32,
            depth: (depth_ms * 1e-3 * sr) as f32,
            lp_k: one_pole(f64::from(m.chorus_tone_hz), sr),
        };
    }
}

fn pan_and_delay(s: &mut Sound, q: &Patch, sr: f64) {
    // Pan modulation (va-pan-mod-2026-12-16): random (0-127), alternate (-63..+63, -64 as -63), scaling (-64..+64, +63 as +64).
    s.pan_rand = q.get(RandomPanDepth) as u8;
    s.pan_alt = (q.get(AlternatePanDepth) - 64).max(-63) as i8;
    s.pan_scale = match q.get(ScalingPanDepth) - 64 {
        63 => 64,
        x => x as i8,
    };
    s.pan_mod = s.pan_rand != 0 || s.pan_alt != 0 || s.pan_scale != 0;
    s.delay_frames = (key_on_delay_seconds(q.get(KeyOnDelayTimeLength)) * sr).round_() as u32;
    s.delay_sync = q.get(KeyOnDelayTempoSyncSwitch) != 0;
    s.delay_note = q.get(KeyOnDelayNoteLength) as u8;
}

/// Verified 2026-12-17: shares the platform part LFO speed, phase, envelope and 13 wave laws.
fn part_lfo(s: &mut Sound, q: &Patch, sr: f64) {
    const START_PHASE: [f32; 6] = [0.0, 0.25, 1.0 / 3.0, 0.5, 2.0 / 3.0, 0.75];
    const CYCLES: [u8; 7] = [2, 3, 4, 6, 8, 12, 16];
    let seconds = |p| part_lfo_seconds(q.get(p));
    let pl = &mut s.part_lfo;
    *pl = PartLfo {
        slots: 0,
        wave: q.get(PartLfoLFOWave) as u8,
        reset: q.get(PartLfoLFOKeyOnReset) as u8,
        cycle: CYCLES[q.get(PartLfoUserLFOCycle).clamp(0, 6) as usize],
        slope: q.get(PartLfoUserLFOSlope) as u8,
        rate: (part_lfo_hz(q.get(PartLfoLFOSpeed)) / sr) as f32,
        random: q.get(PartLfoPartLFORandomSpeedDepth) as f32 / 128.0,
        phase0: START_PHASE[q.get(PartLfoLFOPhase).clamp(0, 5) as usize],
        delay: seconds(PartLfoLFODelayTime),
        fade_in: seconds(PartLfoLFOFadeInTime),
        hold: if q.get(PartLfoLFOHoldTime) >= 127 {
            -1.0
        } else {
            seconds(PartLfoLFOHoldTime)
        },
        fade_out: seconds(PartLfoLFOFadeOutTime),
        step: core::array::from_fn(|k| (q.get(PartLfoUserLFOStepValue1 + k) - 64) as i8),
        slot: Default::default(),
    };
    let ratio = |switch: usize, ratio: usize| {
        if q.get(switch) != 0 {
            q.get(ratio) as f32 / 127.0
        } else {
            0.0
        }
    };
    for (k, d) in part_lfo_dests(q).filter(|&(_, d)| matches!(d, 79..=88)) {
        pl.slot[usize::from(pl.slots)] = PartLfoSlot {
            dest: d as u8,
            from: k as u8,
            osc_ratio: core::array::from_fn(|n| {
                ratio(
                    osc(n, Osc1LFOBox1Switch) + k,
                    osc(n, Osc1PartLFODestination1DepthRatio) + k,
                )
            }),
            flt_ratio: core::array::from_fn(|f| {
                ratio(
                    flt(f, Filter1LFOBox1Switch) + k,
                    flt(f, Filter1PartLFODestination1DepthRatio) + k,
                )
            }),
        };
        pl.slots += 1;
    }
}

fn folder(s: &mut Sound, q: &Patch, sr: f64, m: &ModelParams, curve: &[f64; 128]) {
    let sens = sensitivity(q, ModifierWaveFolderVelocitySensitivity);
    s.folder = Folder {
        kind: u8::from(q.get(ModifierWaveFolderType) != 0),
        has_vel: sens != 0,
        vel: velocity_steps(curve, sens, |x| (x / 128.0).round_(), 255.0, |x| x as i16),
        ..Folder::default()
    };
    if s.plan.mod_eg {
        s.folder.eg = envelope(
            attack_tau(q.get(ModifierEGAttackTime)),
            feg_decay_tau(q.get(ModifierEGDecayTime)),
            f64::from(q.get(ModifierEGSustainLevel)) / 511.0,
            feg_release_tau(q.get(ModifierEGReleaseTime)),
            sr,
            m,
        );
    }
    if s.plan.mod_lfo {
        let params = [
            ModifierLFOWave,
            ModifierLFOSpeed,
            ModifierLFOKeyOnReset,
            ModifierLFOPhase,
            ModifierLFODelayTime,
            ModifierLFOFadeInTime,
        ];
        s.folder.lfo = lfo(q, params, sr);
    }
}

/// The destinations' raw values with the boxes at these source values (0..1023 a source; the knobs 0..1). `stored`: each
/// destination's value before the boxes; `modulation`: added to each destination's box sum before its stop; `pressure`: a voice's
/// polyphonic aftertouch (0..1024), which drives the key controller sets. Control rate.
pub fn box_raw(
    s: &Sound,
    src: &[f32; SOURCES],
    knob: &[f32; 8],
    stored: &[i16; DESTS],
    modulation: &[f32; DESTS],
    pressure: Option<f32>,
) -> [i16; DESTS] {
    let mut total = [0f32; DESTS];
    let mut out = [0f32; 16];
    let (boxes, targets) = (&s.boxes[..usize::from(s.nboxes)], &s.targets[..usize::from(s.ntargets)]);
    for (out, b) in out.iter_mut().zip(boxes) {
        let v = match b.src {
            k @ 8..=15 => (knob[usize::from(k) - 8] * 1023.0 + 0.5) as i32 as f32,
            k => src[usize::from(k)],
        };
        *out = box_output(curve_at(usize::from(b.curve), v), b.off, b.ratio);
    }
    for t in targets {
        total[usize::from(t.dest)] += out[usize::from(t.from)];
    }
    if let Some(v) = pressure {
        let out = s
            .kboxes
            .map(|b| box_output(curve_at(usize::from(b.curve), v), b.off, b.ratio));
        for t in &s.ktargets[..usize::from(s.nktargets)] {
            total[usize::from(t.dest)] += out[usize::from(t.from)];
        }
    }
    total.iter_mut().zip(modulation).for_each(|(t, m)| *t += m);
    dest_raws(stored, &total)
}
