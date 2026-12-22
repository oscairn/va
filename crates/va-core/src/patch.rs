// SPDX-License-Identifier: AGPL-3.0-or-later
//! A patch: the reference analog model's own parameters in their raw units (docs/coverage.md). Its text form,
//! what of it the core does not cover (reported by [`not_covered`], never approximated in silence) and the
//! stages it needs ([`describe`]).
use crate::laws::*;
use crate::params::id::*;
use crate::params::{find, FILTER_STRIDE, OSC_STRIDE, PARAM_COUNT, PARAM_DEFS};
use crate::sound::{dest, refdest, DESTS, SOURCES};
use core::fmt;

const HEADER: &str = "vcore-patch/1";

#[derive(Clone, PartialEq, Debug)]
pub struct Patch([i16; PARAM_COUNT]);

impl Default for Patch {
    fn default() -> Patch {
        Patch(core::array::from_fn(|i| PARAM_DEFS[i].def))
    }
}

/// Why a patch text was refused, and the token at fault.
#[derive(Debug)]
pub struct PatchError<'a> {
    pub why: &'static str,
    pub token: &'a str,
}
impl fmt::Display for PatchError<'_> {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{} '{:.60}'", self.why, self.token)
    }
}

impl Patch {
    pub fn get(&self, param: usize) -> i32 {
        i32::from(self.0[param])
    }
    fn on(&self, param: usize) -> bool {
        self.0[param] != 0
    }
    /// False (and unchanged) for no parameter or outside its range.
    pub fn set(&mut self, param: usize, x: i32) -> bool {
        let ok = PARAM_DEFS
            .get(param)
            .is_some_and(|d| (i32::from(d.lo)..=i32::from(d.hi)).contains(&x));
        if ok {
            self.0[param] = x as i16;
        }
        ok
    }
    /// Reads the text form: "vcore-patch/1", then whitespace-separated `Id=value` tokens; a parameter not named keeps its default.
    pub fn parse(text: &str) -> Result<Patch, PatchError<'_>> {
        let mut tokens = text.split([' ', '\t', '\n', '\r']).filter(|t| !t.is_empty());
        let fail = |why, token| Err(PatchError { why, token });
        match tokens.next() {
            Some(HEADER) => {}
            Some(token) => return fail("not a vcore-patch/1 text:", token),
            None => return fail("empty patch text", ""),
        }
        let mut p = Patch::default();
        for token in tokens {
            let Some((id, value)) = token.split_once('=') else {
                return fail("malformed", token);
            };
            let Some(param) = find(id) else {
                return fail("unknown parameter in", token);
            };
            if !value.parse().is_ok_and(|x| p.set(param, x)) {
                return fail("bad value in", token);
            }
        }
        Ok(p)
    }
    /// The engine voices one note sounds with (its unison: 1, 2 or 4); the voice budget counts each.
    pub fn unison_voices(&self) -> u32 {
        1 << self.get(Unison).min(2)
    }
    /// Whether a key and velocity (0..127) sound at all: the zone's and the part's limits.
    pub fn key_sounds(&self, key: i32, velocity: i32) -> bool {
        let within = |x: i32, lo: usize, hi: usize| {
            let (lo, hi) = (self.get(lo), self.get(hi));
            if lo <= hi {
                (lo..=hi).contains(&x)
            } else {
                x >= lo || x <= hi
            }
        };
        within(key, ZoneZoneNoteLimitLow, ZoneZoneNoteLimitHigh)
            && within(key, PartNoteLimitLow, PartNoteLimitHigh)
            && within(velocity, ZoneZoneVelocityLimitLow, ZoneZoneVelocityLimitHigh)
            && within(velocity, PartVelocityLimitLow, PartVelocityLimitHigh)
    }
}

/// The text form: only the values that differ from the defaults.
impl fmt::Display for Patch {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(HEADER)?;
        for (d, &v) in PARAM_DEFS.iter().zip(&self.0) {
            if v != d.def {
                write!(f, " {}={v}", d.id)?;
            }
        }
        Ok(())
    }
}

/// Oscillator `n`'s parameter, from oscillator 1's; and filter `n`'s.
pub(crate) const fn osc(n: usize, first: usize) -> usize {
    first + n * OSC_STRIDE
}
pub(crate) const fn flt(n: usize, first: usize) -> usize {
    first + n * FILTER_STRIDE
}

/// A controller box that is switched on: one of the part's 16, or of its 4 key controller sets (`key`), which per-key
/// polyphonic aftertouch drives.
pub(crate) struct BoxRef<'a> {
    q: &'a Patch,
    pub key: bool,
    n: usize,
}
impl BoxRef<'_> {
    fn param(&self, of_box: usize, of_key: usize) -> usize {
        if self.key {
            of_key + self.n * (PartKeyControllerSet2Switch - PartKeyControllerSet1Switch)
        } else {
            of_box + self.n * (Box2ControllerSetSwitch - Box1ControllerSetSwitch)
        }
    }
    fn get(&self, of_box: usize, of_key: usize) -> i32 {
        self.q.get(self.param(of_box, of_key))
    }
    /// The part's boxes only.
    pub fn source(&self) -> i32 {
        self.q.get(self.param(Box1ControllerSetSource, 0))
    }
    fn dest_param(&self) -> usize {
        self.param(Box1ControllerSetDestination, PartKeyControllerSet1Destination)
    }
    /// The reference's number of the box destination.
    pub fn dest(&self) -> Option<i32> {
        let d = self.q.get(self.dest_param());
        if self.key {
            key_dest_to_box_dest(d)
        } else {
            Some(d)
        }
    }
    fn aims_at(&self, d: i32) -> bool {
        self.dest() == Some(d)
    }
    /// At ratio 0 its output, (c + o - 1024) x ratio / 8, is 0 whatever it drives.
    fn moves(&self) -> bool {
        self.get(Box1ControllerSetRatio, PartKeyControllerSet1Ratio) != 128
    }
    pub fn curve(&self) -> Option<usize> {
        find_curve(
            self.get(Box1ControllerSetCurveBank, PartKeyControllerSet1CurveBank),
            self.get(Box1ControllerSetCurveType, PartKeyControllerSet1CurveType),
            self.get(Box1ControllerSetCurveParameter1, PartKeyControllerSet1CurveParameter1),
            self.get(Box1ControllerSetCurveParameter2, PartKeyControllerSet1CurveParameter2),
        )
    }
    /// As in [`crate::sound::CtlBox`].
    pub fn ratio(&self) -> f32 {
        match self.get(Box1ControllerSetRatio, PartKeyControllerSet1Ratio) - 128 {
            127 => 128.0,
            r => r as f32,
        }
    }
    pub fn off(&self) -> f32 {
        if self.get(Box1ControllerSetPolarity, PartKeyControllerSet1Polarity) != 0 {
            512.0
        } else {
            1024.0
        }
    }
    /// Whether oscillator or filter `n`'s switch for this box is on.
    pub fn on_osc(&self, n: usize) -> bool {
        let first = if self.key {
            Osc1OscillatorKeyControllerSet1Switch
        } else {
            Osc1OscillatorControllerSet1Switch
        };
        self.q.on(osc(n, first) + self.n)
    }
    pub fn on_filter(&self, n: usize) -> bool {
        let first = if self.key {
            Filter1FilterKeyControllerBox1Switch
        } else {
            Filter1FilterControllerBox1Switch
        };
        self.q.on(flt(n, first) + self.n)
    }
}
/// The boxes switched on: the part's, then the key controller sets.
pub(crate) fn boxes(q: &Patch) -> impl Iterator<Item = BoxRef<'_>> {
    let part = (0..16).map(move |n| BoxRef { q, key: false, n });
    let key = (0..4).map(move |n| BoxRef { q, key: true, n });
    part.chain(key)
        .filter(|b| b.get(Box1ControllerSetSwitch, PartKeyControllerSet1Switch) != 0)
}
/// A box that moves something is on a destination, reaching oscillator `n` (`None`: any unit).
fn box_on(q: &Patch, d: i32, n: Option<usize>) -> bool {
    boxes(q).any(|b| b.moves() && b.aims_at(d) && n.is_none_or(|n| b.on_osc(n)))
}
fn box_on_filter(q: &Patch, d: i32, n: usize) -> bool {
    boxes(q).any(|b| b.moves() && b.aims_at(d) && b.on_filter(n))
}

/// The part LFO's destinations with a depth: (which of the three, the destination).
pub(crate) fn part_lfo_dests(q: &Patch) -> impl Iterator<Item = (usize, i32)> + '_ {
    (0..3)
        .filter(|k| q.on(PartLfoLFODepth1 + 2 * k))
        .map(|k| (k, q.get(PartLfoLFODestination1 + 2 * k)))
}
/// The part LFO is on destination `d` (`Some(n)`: reaching oscillator n).
fn part_lfo_on(q: &Patch, d: i32, n: Option<usize>) -> bool {
    let reaches = |k, n| q.on(osc(n, Osc1LFOBox1Switch) + k) && q.on(osc(n, Osc1PartLFODestination1DepthRatio) + k);
    part_lfo_dests(q).any(|(k, on)| on == d && n.is_none_or(|n| reaches(k, n)))
}

/// Every destination's raw value in the patch, before the boxes (filter 1's cutoff with the part's offset).
pub(crate) fn stored(q: &Patch) -> [i16; DESTS] {
    use dest::*;
    let mut s = [0; DESTS];
    let mut put = |d: usize, x: i32| s[d] = x as i16;
    for n in 0..3 {
        put(dest::PITCH_DEPTH[n], q.get(osc(n, Osc1OscillatorPitchLFODepth)));
        put(dest::OSC_LEVEL[n], q.get(osc(n, Osc1OscillatorOutLevel)));
        put(dest::PW[n], q.get(osc(n, Osc1OscillatorPulseWidth)));
        put(WAVE1 + n, q.get(osc(n, Osc1OscillatorWave)));
        put(SYNC1 + n, q.get(osc(n, Osc1OscillatorSelfSyncPitch)));
        put(SYNC_EG1 + n, q.get(osc(n, Osc1OscillatorSelfSyncEGDepth)));
        put(SYNC_LFO1 + n, q.get(osc(n, Osc1OscillatorSelfSyncLFODepth)));
        put(SHAPER1 + n, q.get(osc(n, Osc1OscillatorWaveShaper)));
    }
    for n in 0..2 {
        put(FM1 + n, q.get(osc(n, Osc1OscillatorFMLevel)));
        put(RING1 + n, q.get(osc(n, Osc1OscillatorRingLevel)));
        put(PW_LFO1 + n, q.get(osc(n, Osc1OscillatorPulseWidthLFODepth)));
        put(dest::CUTOFFS[n], q.get(flt(n, Filter1FilterCutoff)));
        put(dest::FEG_DEPTHS[n], q.get(flt(n, Filter1FilterCutoffEGDepth)) - 256);
        put(dest::RESOS[n], q.get(flt(n, Filter1FilterResonance)));
        put(SAT1 + n, q.get(flt(n, Filter1FilterSaturatorDrive)));
        put(dest::LFO_CUT_DEPTHS[n], q.get(flt(n, Filter1FilterCutoffLFODepth)));
    }
    put(
        CUTOFF,
        (q.get(Filter1FilterCutoff) + part_cutoff_offset(q)).clamp(0, 1023),
    );
    put(FEG_ATTACK, q.get(FilterCutoffEGAttackTime));
    put(FEG_DECAY, q.get(FilterCutoffEGDecayTime));
    put(FEG_RELEASE, q.get(FilterCutoffEGReleaseTime));
    put(AMP_ATTACK, q.get(AmplitudeEGAttackTime));
    put(AMP_DECAY, q.get(AmplitudeEGDecayTime));
    put(AMP_RELEASE, q.get(AmplitudeEGReleaseTime));
    put(LFO_SPEED, q.get(PitchLFOSpeed));
    put(PORTA, q.get(PartPortamentoTime));
    put(AMP_LFO, q.get(AmplitudeLevelLFODepth));
    put(NOISE, q.get(NoiseGeneratorOutLevel));
    put(NOISE_TONE, q.get(NoiseGeneratorTone));
    put(MONO, q.get(PartMonoPolyMode));
    put(UNI_DET, q.get(UnisonDetune));
    put(UNI_SPREAD, q.get(UnisonSpread));
    s
}
pub(crate) fn part_cutoff_offset(q: &Patch) -> i32 {
    PART_CUTOFF_PER_UNIT * (q.get(PartFilterCutoffFrequency) - 64)
}
/// In filter EG depth steps.
pub(crate) fn part_feg_offset(q: &Patch) -> i32 {
    PART_FEG_STEPS_PER_UNIT * (q.get(PartFEGDepth) - 64)
}

// ---- coverage -----------------------------------------------------------------------------------

/// Why a box destination the core does not move is not played, by the reference's destination numbers.
fn unbuilt_dest(d: i32) -> &'static str {
    match d {
        ..=51 | 151..=374 | 377..=400 => {
            "controller box on an effect, send, arpeggio, motion sequence or part mixing parameter: the host's, not the engine's"
        }
        132 | 133 | 403 | 406.. => "controller box on the wave shaper or the modifier: out of scope",
        120 | 121 | 126 => "controller box on the pitch or pulse width EG: not built",
        56..=59 => "controller box on the part LFO: not built",
        _ => "controller box destination: not built",
    }
}

/// The raw range each box destination reaches: a knob source at the patch's own knob value, any other source over its
/// whole range (a performance controller); the boxes' outputs summed as the reference does (compile.rs `box_raw`).
struct Reach {
    lo: [i32; DESTS],
    hi: [i32; DESTS],
    moved: [bool; DESTS],
}
fn reach(q: &Patch, gap: &mut dyn FnMut(usize, &'static str)) -> Reach {
    let (mut lo, mut hi, mut any) = ([0f32; DESTS], [0f32; DESTS], [false; DESTS]);
    let osc_can: [bool; 3] =
        core::array::from_fn(|n| q.on(osc(n, Osc1OscillatorOutLevel)) || box_on(q, refdest::OSC_LEVEL, Some(n)));
    for b in boxes(q).filter(BoxRef::moves) {
        let Some((d, (unit, list))) = b.dest().and_then(|d| Some((d, box_dest(d)?))) else {
            let raw = q.get(b.dest_param());
            gap(
                b.dest_param(),
                match raw {
                    _ if !b.key => unbuilt_dest(raw),
                    56..=58 => "key controller box on the modifier: out of scope",
                    _ => "key controller box destination: not built",
                },
            );
            continue;
        };
        let osc_on = |n: usize| b.on_osc(n) && (osc_can[n] || d == refdest::OSC_LEVEL);
        if d == refdest::PW_LFO && osc_on(2) {
            gap(
                b.dest_param(),
                if b.key {
                    "key controller box on oscillator 3's pulse width LFO depth: not built"
                } else {
                    "controller box on oscillator 3's pulse width LFO depth: not built"
                },
            );
        }
        let sounds = |k: usize| match unit {
            Unit::Osc => osc_on(k),
            Unit::Filter => q.on(flt(k, Filter1FilterType)) && b.on_filter(k),
            Unit::Porta => q.on(PortamentoMaster) && q.on(PartPortamentoSwitch),
            Unit::Unison => q.on(Unison),
            Unit::Sound => d != refdest::NOISE_TONE || q.on(NoiseGeneratorOutLevel),
        };
        if !(0..list.len()).any(sounds) {
            continue; // reaches no unit that sounds
        }
        let curve_param = b.param(Box1ControllerSetCurveType, PartKeyControllerSet1CurveType);
        let source = if b.key { None } else { Some(b.source()) };
        let source_param = b.param(Box1ControllerSetSource, 0);
        if matches!(source, Some(4 | 5)) {
            gap(source_param, "controller box source foot controller 2 / foot switch: their rest values measured (top / 0), their value map not");
            continue;
        }
        if source.is_some_and(|s| s >= SOURCES as i32) {
            gap(
                source_param,
                "controller box source: not built (sequenced and envelope-following sources)",
            );
            continue;
        }
        let Some(curve) = b.curve() else {
            gap(
                curve_param,
                if b.key {
                    "key controller box curve: not measured"
                } else {
                    "controller box curve: not measured"
                },
            );
            continue;
        };
        let (from, to) = if let Some(s @ 8..=15) = source {
            let s = q.get(PartAssignableKnob1Value + s as usize - 8) as f32;
            // a measured curve holds at its knots only
            let on_knot = (0..128).map(curve_knot).any(|k| s > k - 2.5 && s < k + 2.5);
            if curve > 0 && !on_knot {
                gap(
                    curve_param,
                    "controller box curve: measured at the mod wheel's 128 values, the knob is between them",
                );
            }
            (curve_at(curve, s), curve_at(curve, s))
        } else {
            // the 7-bit sources land on the knots; the bend (v / 16) between them
            if curve > 0 && source == Some(0) {
                gap(
                    curve_param,
                    "controller box curve: measured at the mod wheel's 128 values, the pitch bend moves between them",
                );
            }
            let values = (0..128).map(|v| curve_at(curve, curve_knot(v)));
            values.fold((1e9, -1e9), |(lo, hi): (f32, f32), c| (lo.min(c), hi.max(c)))
        };
        let (a, z) = (box_output(from, b.off(), b.ratio()), box_output(to, b.off(), b.ratio()));
        for (_, &d) in list.iter().enumerate().filter(|&(k, _)| sounds(k)) {
            lo[d] += a.min(z);
            hi[d] += a.max(z);
            any[d] = true;
        }
    }
    let mut st = stored(q);
    st[dest::FEG_DEPTH] += part_feg_offset(q) as i16;
    let at = |total: &[f32; DESTS]| {
        core::array::from_fn(|d| {
            let stored = i32::from(st[d]);
            if any[d] {
                i32::from(dest_raw(d, stored, total[d]))
            } else {
                stored
            }
        })
    };
    let (lo, hi): ([i32; DESTS], [i32; DESTS]) = (at(&lo), at(&hi));
    let moved = core::array::from_fn(|d| lo[d] != i32::from(st[d]) || hi[d] != i32::from(st[d]));
    Reach { lo, hi, moved }
}

struct Gaps<'a> {
    q: &'a Patch,
    gap: &'a mut dyn FnMut(usize, &'static str),
}
impl Gaps<'_> {
    fn add(&mut self, p: usize, why: &'static str) {
        (self.gap)(p, why);
    }
    /// The value must be within lo..=hi.
    fn need(&mut self, p: usize, lo: i32, hi: i32, why: &'static str) {
        if !(lo..=hi).contains(&self.q.get(p)) {
            self.add(p, why);
        }
    }
}

/// Calls `gap` with every parameter value the core does not reproduce by a measured law (docs/coverage.md) and why.
pub fn not_covered(q: &Patch, gap: &mut dyn FnMut(usize, &'static str)) {
    use dest::*;
    let r = reach(q, gap);
    let mut g = Gaps { q, gap };
    // ageing (va-round7 X1 / G2, va-round8 D / R2, va-aging-2026-12-16): no effect on voltage drift (0-200 at drift 0 and 100,
    // 100-200 at drift 64); its deterministic 16-voice release-time spread is built for both amplitude and filter EGs.
    if q.on(NoiseGeneratorOutLevel) || r.moved[NOISE] {
        let p = NoiseGeneratorOutLevelVelocitySensitivity;
        g.need(p, 256, 256, "noise velocity sensitivity: no measured law");
    }
    for n in 0..3 {
        if !q.on(osc(n, Osc1OscillatorOutLevel)) && r.hi[dest::OSC_LEVEL[n]] <= 0 {
            continue;
        }
        let pulse = q.get(osc(n, Osc1OscillatorWave)) == 2;
        let sh_eg = q.get(osc(n, Osc1OscillatorWaveShaperEGDepth)) != 128;
        let sh_lfo = q.get(osc(n, Osc1OscillatorWaveShaperLFODepth)) != 128;
        let sync_lfo = q.get(osc(n, Osc1OscillatorSelfSyncLFODepth)) != 256 || r.moved[SYNC_LFO1 + n];
        let pw_lfo = q.get(osc(n, Osc1OscillatorPulseWidthLFODepth)) != 128;
        if n == 2 {
            if pulse && pw_lfo {
                g.add(
                    osc(n, Osc1OscillatorPulseWidthLFODepth),
                    "oscillator 3's LFO: not built",
                );
            }
        } else if (pulse && (pw_lfo || r.moved[PW_LFO1 + n])) || sync_lfo || (!pulse && sh_lfo) {
            // the oscillator's LFO runs
            g.need(
                osc(n, Osc1OscillatorLFOSpeed),
                0,
                320,
                "oscillator LFO speed over 320: audio rate, not built",
            );
            g.need(
                osc(n, Osc1OscillatorLFODelayTime),
                0,
                0,
                "oscillator LFO delay: not measured",
            );
            g.need(
                osc(n, Osc1OscillatorLFOFadeInTime),
                0,
                0,
                "oscillator LFO fade-in: not measured",
            );
        }
        g.need(
            osc(n, Osc1OscillatorOutSelect),
            0,
            0,
            "output to the amplifier: not built",
        );
        g.need(osc(n, Osc1OscillatorOutInvertEnable), 0, 0, "invert: not built");
        // sync / pulse width / shaper EG (va-units-2026-12-14 S, W; va-osc-eg-2026-12-16): its EG has the filter EG's laws (their measured ranges)
        let sync_eg = q.get(osc(n, Osc1OscillatorSelfSyncEGDepth)) != 256 || r.moved[SYNC_EG1 + n];
        let pw_eg = pulse && q.get(osc(n, Osc1OscillatorPulseWidthEGDepth)) != 128;
        if sync_eg || (!pulse && sh_eg) || pw_eg {
            g.need(
                osc(n, Osc1OscillatorEGDecayTime),
                100,
                255,
                "oscillator EG decay: the filter EG's law, measured 100-255",
            );
            g.need(
                osc(n, Osc1OscillatorEGReleaseTime),
                55,
                255,
                "oscillator EG release: the filter EG's law, measured 55-255",
            );
        }
        if n == 2 {
            if sync_lfo {
                g.add(Osc3OscillatorSelfSyncLFODepth, "oscillator 3's LFO: not built");
            }
            // wave shaper (va-units-2026-12-14 U, W; all 5 waves built 2026-12-17): a pulse (any width) is unaffected (0.0001 dB)
            if sh_lfo && (r.moved[WAVE3] || !pulse) {
                g.add(Osc3OscillatorWaveShaperLFODepth, "oscillator 3's LFO: not built");
            }
            // (oscillator 3's FM level has no effect: measured at 128)
            g.need(Osc3OscillatorRingLevel, 0, 0, "oscillator 3's ring level: not measured");
        }
    }
    // filters (va-round5: the reference's sections and their laws)
    for f in 0..2 {
        let kind = q.get(flt(f, Filter1FilterType));
        if kind == 0 {
            continue;
        }
        if kind > 10 {
            g.add(flt(f, Filter1FilterType), "band-pass filters: not built");
            continue;
        }
        let (dc, dd) = (dest::CUTOFFS[f], dest::FEG_DEPTHS[f]);
        if (kind == 6 || kind == 8) && (r.lo[dc] < 340 || r.hi[dc] > 960) {
            g.add(flt(f, Filter1FilterCutoff), "HPF18 / HPF6: measured at cutoffs 340-960");
        }
        let offset = q.get(PartFilterCutoffFrequency);
        if f == 1 && !(q.get(Filter2FilterCutoff) == 0 && offset < 64) {
            g.need(
                PartFilterCutoffFrequency,
                64,
                64,
                "the part's cutoff offset on filter 2: not measured",
            );
        }
        if r.lo[dd] < -160 {
            let why = "EG depth (with its boxes) under 96: law measured 96-448 (it stops at 448)";
            g.add(flt(f, Filter1FilterCutoffEGDepth), why);
        }
    }
    g.need(AmplitudeLevel, 56, 511, "amplitude level: law measured 56-511");
    // LFOs: speeds above 320 (108 Hz) are audio rate, which the control-rate LFO does not reproduce
    let d = describe(q);
    if d.pitch_eg {
        g.need(
            PitchEGDecayTime,
            100,
            255,
            "pitch EG decay: the filter EG's law, measured 100-255",
        );
        g.need(
            PitchEGReleaseTime,
            55,
            255,
            "pitch EG release: the filter EG's law, measured 55-255",
        );
    }
    if d.lfo[0] {
        g.need(PitchLFOSpeed, 0, 320, "pitch LFO speed over 320: audio rate, not built");
        g.need(
            PitchLFODelayTime,
            0,
            96,
            "pitch LFO delay over 96: not measured (law extrapolated past 5.3 s)",
        );
    }
    if d.lfo[1] {
        g.need(
            FilterCutoffLFOSpeed,
            0,
            320,
            "filter LFO speed over 320: audio rate, not built",
        );
    }
    if d.lfo[0] && r.moved[LFO_SPEED] && r.hi[LFO_SPEED] > 320 {
        let why = "pitch LFO speed (with its boxes) over 320: audio rate, not built";
        g.add(PitchLFOSpeed, why);
    }
    if r.moved[LFO_ALL] {
        // every LFO's speed (119) adds to each one's own
        let speeds = [
            (d.lfo[0], PitchLFOSpeed, r.hi[LFO_SPEED]),
            (d.lfo[1], FilterCutoffLFOSpeed, q.get(FilterCutoffLFOSpeed)),
            (d.lfo[2], AmplitudeLFOSpeed, q.get(AmplitudeLFOSpeed)),
            (d.osc_lfo[0], Osc1OscillatorLFOSpeed, q.get(Osc1OscillatorLFOSpeed)),
            (d.osc_lfo[1], Osc2OscillatorLFOSpeed, q.get(Osc2OscillatorLFOSpeed)),
        ];
        for (on, p, speed) in speeds {
            if on && speed + r.hi[LFO_ALL] > 320 {
                g.add(p, "LFO speed (with its boxes) over 320: audio rate, not built");
            }
        }
    }
    if d.lfo[2] {
        g.need(
            AmplitudeLFOSpeed,
            0,
            320,
            "amplitude LFO speed over 320: audio rate, not built",
        );
        g.need(AmplitudeLFOPhase, 0, 0, "amplitude LFO phase: measured at 0 only");
    }
    // part
    if q.on(PortamentoMaster) && q.on(PartPortamentoSwitch) {
        if r.moved[PORTA] && q.get(PartPortamentoTimeMode) & 1 != 0 {
            let why = "controller box on the portamento time in time modes 1 and 3: not built";
            g.add(PartPortamentoTime, why);
        }
        g.need(PartLegatoSlope, 0, 0, "legato slope: measured at 0 only");
    }
    g.need(PartVolume, 100, 100, "part volume: measured only at 100");
    g.need(PartPan, 64, 64, "part pan: measured only at centre");
    g.need(PartFEGDepth, 56, 80, "part FEG depth offset: law measured 56-80");
    g.need(
        PartFilterCutoffFrequency,
        48,
        96,
        "part cutoff offset: law measured 48-96",
    );
    g.need(PartFilterResonanceWidth, 64, 64, "part offset: not built");
    g.need(PartMicroTuningScale, 0, 0, "micro tuning: not built");
    for (k, on) in part_lfo_dests(q) {
        let why = match on {
            56..=63 | 79..=85 | 87 | 88 => continue,
            ..=55 => "part LFO destination: the host's (effect parameter)",
            86 => "part LFO destination on the modifier: out of scope",
            _ => "part LFO destination: not built",
        };
        g.add(PartLfoLFODestination1 + 2 * k, why);
    }
    if part_lfo_dests(q).next().is_some() {
        g.need(PartLfoPartLFORandomSpeedDepth, 0, 0, "part LFO random speed: not built");
    }
}

/// Filter 2 a high-pass at cutoff 64 or under (fc at most 5.2 Hz) with no resonance, EG depth, key follow, velocity or box moving
/// it: the stage is left out and its pass-band gain applied to the level (va-round5 F3: HPF24 at 0 is -0.65 dB from 20 Hz up).
pub fn high_pass_as_gain(q: &Patch) -> bool {
    let still = [
        (Filter2FilterResonance, 0),
        (Filter2FilterCutoffEGDepth, 256),
        (Filter2FilterCutoffKeyFollow, 0),
        (Filter2FilterCutoffVelocitySensitivity, 256),
        (Filter2FilterCutoffEGDepthVelocitySensitivity, 256),
        (Filter2FilterResonanceVelocitySensitivity, 256),
        (Filter2FilterCutoffLFODepth, 256),
    ];
    let moves_it = |b: BoxRef| {
        use refdest::{CUTOFF, FEG_DEPTH, LFO_CUT_DEPTH, RESO};
        (b.moves() || !b.key) && b.on_filter(1) && matches!(b.dest(), Some(CUTOFF | FEG_DEPTH | RESO | LFO_CUT_DEPTH))
    };
    let lfo_moves_it = |(k, d): (usize, i32)| {
        matches!(d, 87 | 88) && q.on(Filter2LFOBox1Switch + k) && q.on(Filter2PartLFODestination1DepthRatio + k)
    };
    (5..=8).contains(&q.get(Filter2FilterType))
        && q.get(Filter2FilterCutoff) <= 64
        && still.iter().all(|&(p, neutral)| q.get(p) == neutral)
        && !boxes(q).any(moves_it)
        && !part_lfo_dests(q).any(lfo_moves_it)
}

// ---- the plan ----------------------------------------------------------------------------------

/// How an oscillator reads its table. Saw: one band-limited table read (any wave the tables hold: saw, saw 2, triangle, sine, the
/// square of width 0.5); Pulse: two reads of the saw tables (any other width, or a width something moves).
#[repr(u8)]
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default)]
pub enum Wave {
    #[default]
    Off,
    Saw,
    Pulse,
}

/// The stages a patch needs, as data.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct PlanDesc {
    pub osc: [Wave; 3],
    /// Oscillators 1-2: their own LFO runs (it moves the pulse width, the sync pitch or the wave shaper).
    pub osc_lfo: [bool; 2],
    /// The oscillator is synced (its sync pitch, EG or LFO depth, or a box on it): the sync kernels, as every flag to `folder`.
    pub sync: [bool; 3],
    /// The wave shaper runs (its value, EG / LFO depth, velocity, or a box on it, on a non-pulse or movable wave).
    pub shaper: [bool; 3],
    /// Its own EG runs (it moves the sync pitch, the pulse width or the wave shaper).
    pub osc_eg: [bool; 3],
    /// The part's pitch EG runs.
    pub pitch_eg: bool,
    /// Oscillators 1-2: phase modulated by oscillator 3; ring modulated by it.
    pub fm: [bool; 2],
    pub ring: [bool; 2],
    /// Oscillator 3 runs as a modulator (at any out level).
    pub mod3: bool,
    pub noise: bool,
    /// The modifier's wave folder, EG and LFO run.
    pub folder: bool,
    pub mod_eg: bool,
    pub mod_lfo: bool,
    /// A controller box moves an oscillator's wave (the sync kernels when its pulse width is not 128 or moves).
    pub wave_box: bool,
    /// Each filter's type (`Filter1FilterType`'s numbers 0-10; 0 thru: no stage).
    pub filter: [u8; 2],
    /// The pitch, filter and amplitude LFOs (control rate; absent: not computed).
    pub lfo: [bool; 3],
    /// Controller boxes switched on (control rate, once per sound).
    pub boxes: u8,
    /// A saturator acts (after the filters, per sample).
    pub sat: bool,
}

/// The filter types: thru, LPF24, LPF18, LPF12, LPF6, HPF24, HPF18, HPF12, HPF6, BPF12, BPF6.
pub(crate) const FILTER_TYPES: i32 = 11;

impl PlanDesc {
    pub(crate) fn any_sync(&self) -> bool {
        self.sync.contains(&true)
    }
    pub(crate) fn any_shaper(&self) -> bool {
        self.shaper.contains(&true)
    }
    /// A stage only the sync kernels have.
    pub(crate) fn sync_kernel(&self) -> bool {
        self.any_sync() || self.any_shaper() || self.mod3 || self.noise || self.folder || self.wave_box
    }
    pub(crate) fn sounds(&self, osc: usize) -> bool {
        self.osc[osc] != Wave::Off
    }
}

pub fn describe(q: &Patch) -> PlanDesc {
    let mut d = PlanDesc::default();
    for n in 0..3 {
        let get = |first| q.get(osc(n, first));
        let on = |to| box_on(q, to, Some(n));
        let level_on = get(Osc1OscillatorOutLevel) != 0 || on(refdest::OSC_LEVEL) || part_lfo_on(q, 83, Some(n));
        let (pw_box, wave_box) = (on(refdest::PW), on(refdest::WAVE));
        let pulse = get(Osc1OscillatorWave) == 2;
        let pw_lfo = n < 2 && (get(Osc1OscillatorPulseWidthLFODepth) != 128 || pw_box || on(refdest::PW_LFO));
        let pw_eg = (pulse || wave_box) && get(Osc1OscillatorPulseWidthEGDepth) != 128;
        let pw_vel = get(Osc1OscillatorPulseWidthVelocitySensitivity) != 256;
        let pw_active = get(Osc1OscillatorPulseWidth) != 128 || pw_lfo || pw_eg || pw_vel || (n == 2 && pw_box);
        d.osc[n] = match level_on {
            false => Wave::Off,
            true if (pulse || wave_box) && pw_active => Wave::Pulse,
            true => Wave::Saw,
        };
        if !level_on {
            continue;
        }
        d.wave_box |= wave_box && pw_active;
        // synced (va-units-2026-12-14 S); its EG runs for the EG depth
        let eg = get(Osc1OscillatorSelfSyncEGDepth) != 256 || on(refdest::SYNC_EG);
        let lfo = n < 2 && (get(Osc1OscillatorSelfSyncLFODepth) != 256 || on(refdest::SYNC_LFO));
        let sync_vel = get(Osc1OscillatorSelfSyncPitchVelocitySensitivity) != 256;
        d.sync[n] = get(Osc1OscillatorSelfSyncPitch) != 0 || sync_vel || eg || lfo || on(refdest::SYNC);
        let sh_eg = get(Osc1OscillatorWaveShaperEGDepth) != 128;
        let sh_lfo = n < 2 && get(Osc1OscillatorWaveShaperLFODepth) != 128;
        let sh_vel = get(Osc1OscillatorWaveShaperVelocitySensitivity) != 256;
        let sh = get(Osc1OscillatorWaveShaper) != 0 || sh_eg || sh_lfo || sh_vel || on(refdest::SHAPER);
        d.shaper[n] = (!pulse || wave_box) && sh;
        d.osc_eg[n] = (d.sync[n] && eg) || (d.shaper[n] && sh_eg) || (d.osc[n] == Wave::Pulse && pw_eg);
        if n < 2 {
            d.osc_lfo[n] = (d.osc[n] == Wave::Pulse && pw_lfo) || (d.sync[n] && lfo) || (d.shaper[n] && sh_lfo);
            // FM (va-units-2026-12-14 V): oscillator 3's waveform modulates the phase of oscillators 1 and 2, whatever its own out level
            let fm_vel = get(Osc1OscillatorFMLevelVelocitySensitivity) != 256;
            d.fm[n] = get(Osc1OscillatorFMLevel) != 0 || fm_vel || on(refdest::FM) || part_lfo_on(q, 81, Some(n));
            // ring (V): the oscillator's output crossfaded with its product with oscillator 3's waveform
            let ring_vel = get(Osc1OscillatorRingLevelVelocitySensitivity) != 256;
            let ring_level = get(Osc1OscillatorRingLevel) != 0;
            d.ring[n] = ring_level || ring_vel || on(refdest::RING) || part_lfo_on(q, 82, Some(n));
        }
    }
    d.mod3 = d.fm.contains(&true) || d.ring.contains(&true);
    d.pitch_eg =
        (0..3).any(|n| (d.sounds(n) || (n == 2 && d.mod3)) && q.get(osc(n, Osc1OscillatorPitchEGDepth)) != 247);
    d.noise = q.on(NoiseGeneratorOutLevel) || box_on(q, refdest::NOISE, None) || part_lfo_on(q, 85, None);
    d.mod_eg = q.get(ModifierWaveFolderEGDepth) != 128;
    d.mod_lfo = q.get(ModifierWaveFolderLFODepth) != 128;
    let fold_vel = q.get(ModifierWaveFolderVelocitySensitivity) != 256;
    d.folder = q.on(ModifierWaveFolder) || fold_vel || d.mod_eg || d.mod_lfo;
    d.filter = core::array::from_fn(|f| match q.get(flt(f, Filter1FilterType)) {
        t if t < FILTER_TYPES => t as u8,
        _ => 0,
    });
    if high_pass_as_gain(q) {
        d.filter[1] = 0;
    }
    d.lfo[0] = (0..3).any(|n| {
        let on_it = |b: BoxRef| b.aims_at(refdest::PITCH_DEPTH) && (b.moves() || !b.key) && b.on_osc(n);
        d.sounds(n) && (q.get(osc(n, Osc1OscillatorPitchLFODepth)) != 247 || boxes(q).any(on_it))
    });
    d.lfo[1] = (0..2).any(|f| {
        let depth = q.get(flt(f, Filter1FilterCutoffLFODepth)) != 256;
        d.filter[f] != 0 && (depth || box_on_filter(q, refdest::LFO_CUT_DEPTH, f))
    });
    d.lfo[2] = q.get(AmplitudeLevelLFODepth) != 128 || box_on(q, refdest::AMP_LFO, None);
    d.boxes = boxes(q).filter(|b| !b.key).count() as u8;
    d.sat = q.on(AmplitudeSaturatorDrive)
        || (0..2).any(|f| {
            q.on(flt(f, Filter1FilterType))
                && (q.on(flt(f, Filter1FilterSaturatorDrive))
                    || q.get(flt(f, Filter1FilterSaturatorDriveVelocitySensitivity)) != 256
                    || box_on_filter(q, refdest::SAT, f))
        });
    d
}

/// Estimated cost in instructions (aarch64): one voice for one 128-frame block, and the core's block with no voice sounding.
pub struct Cost {
    pub voice_block: f64,
    pub rest: f64,
}
/// By the plan. Instructions per 128-frame block, measured with callgrind on aarch64 (NEON, 8 voices held; docs/cost.md), a voice at
/// full lanes of 4; a partly filled lane costs as a full one. A table read (a saw, or a pulse of width 0.5) is measured; any other
/// pulse width is two reads, counted as such.
pub fn estimate_cost(d: &PlanDesc) -> Cost {
    const BASE: f64 = 3010.0; // the control step is one call a lane
    const READ: f64 = 1670.0;
    const OSC3: f64 = 2225.0; // its read, pitch and drift (plan 10: 2.2k a voice)
    const TWO_SECTIONS: f64 = 2810.0; // LPF24, HPF24 (round 5 plans 4 and 14, at 48 kHz, the poles mapped)
    const ONE_SECTION: f64 = 2175.0; // a section and a one-pole (LPF18, plan 12); the lighter types counted so
    const LFO: f64 = 130.0;
    const OSC_LFO: f64 = 416.0; // the LFO and the width's ramp (plan 11: with the second read, 2.1k)
    const BOX: f64 = 47.0; // the boxes run once per sound a step: their share at 8 voices
    const SAT: f64 = 228.0; // round 7 plan 15 against plan 10: 1.8k a block at 8 voices
    const SYNC_KERNEL: f64 = 900.0; // the per-oscillator loops, the high-pass (va-units-2026-12-14: plans 17 and 18 against probe A)
    const SYNC: f64 = 1050.0; // each synced oscillator with its EG
    const SHAPER: f64 = 500.0;
    const FM: f64 = 235.0; // the modulated read (FM and ring share it; plan 21 as plan 19)
    const NOISE: f64 = 1100.0; // plan 20: +2.0k a voice with the kernels
    const FOLDER: f64 = 1200.0;
    let count = |flags: &[bool]| flags.iter().filter(|&&on| on).count() as f64;
    let mut v = BASE + BOX * f64::from(d.boxes);
    for wave in &d.osc[..2] {
        v += READ * f64::from(*wave as u8);
    }
    v += OSC3 * count(&[d.sounds(2) || d.mod3]);
    for t in d.filter {
        v += match t {
            0 => 0.0,
            1 | 5 => TWO_SECTIONS,
            _ => ONE_SECTION,
        };
    }
    v += OSC_LFO * count(&d.osc_lfo) + LFO * count(&d.lfo) + SAT * count(&[d.sat]);
    v += SYNC_KERNEL * count(&[d.sync_kernel()]) + SYNC * count(&d.sync) + SHAPER * count(&d.shaper);
    v += FM * count(&[d.fm[0] || d.ring[0], d.fm[1] || d.ring[1]]);
    v += NOISE * count(&[d.noise]) + FOLDER * count(&[d.folder]);
    Cost {
        voice_block: v,
        rest: 216.0,
    }
}
