// SPDX-License-Identifier: AGPL-3.0-or-later
//! C functions over the core, for `tests/core/vcore.h`: what the core's C++ tests call and read. Their pointers are the header's, which
//! passes objects of its own.
#![allow(clippy::missing_safety_doc)]
use core::ffi::{c_char, CStr};
use std::ffi::CString;
use va_core::compile::{box_raw, compile};
use va_core::engine::{Core, VoiceState};
use va_core::laws::{curve_at, curve_knot, find_curve, CURVES};
use va_core::params::{find, PARAM_COUNT};
use va_core::patch::{self, estimate_cost, Patch, PlanDesc};
use va_core::sound::{dest, CtlBox, Env, Filter, Lfo, PartLfo, Sound, DESTS, SOURCES};
use va_core::tables;

// the destinations the header names by number
const _: () = assert!(dest::RESO2 == 16 && dest::SAT1 == 53 && DESTS == 82);

/// The header's `Patch`: every raw value.
type Raw = [i16; PARAM_COUNT];
fn patch(raw: &Raw) -> Patch {
    let mut p = Patch::default();
    raw.iter()
        .enumerate()
        .for_each(|(i, &x)| assert!(p.set(i, x.into()), "parameter {i} is {x}"));
    p
}

/// The header's `Sound`: the laws the tests read, and the whole one (`boxRaw`).
#[repr(C)]
pub struct View {
    whole: *mut Sound,
    osc: [f32; 3],
    pw: [f32; 3],
    pitch: [f32; 3],
    drift_mean: f32,
    drift_cut_spread: f32,
    flt: [Filter; 2],
    has_sat_vel: bool,
    sat: bool,
    boxes: u8,
    kboxes: u8,
    boxed: [CtlBox; 16],
    kbox: [CtlBox; 4],
    amp: Env,
    feg: Env,
    lfo: [Lfo; 3],
    lfo_pitch: [f32; 3],
    lfo_cut: [f32; 2],
    level: f32,
    part_eg_off: [i16; 6],
    part_lfo: PartLfo,
    vel_res: [[i8; 128]; 2],
    vel_sat: [[i8; 128]; 2],
    vel_fm: [[i16; 128]; 2],
    vel_amp_time: [i8; 128],
    vel_feg_time: [i8; 128],
    vel_peg_time: [i8; 128],
    vel_peg: [[u8; 128]; 3],
}

#[no_mangle]
pub extern "C" fn vc_view_size() -> usize {
    size_of::<View>()
}
#[no_mangle]
pub unsafe extern "C" fn vc_compile(core: &Core, raw: &Raw, v: &mut View) {
    if v.whole.is_null() {
        v.whole = Box::into_raw(Box::default());
    }
    let s = unsafe { &mut *v.whole };
    compile(s, &patch(raw), core.sample_rate(), &Default::default());
    *v = View {
        whole: v.whole,
        osc: s.osc,
        pw: s.pw,
        pitch: s.pitch,
        drift_mean: s.drift_mean,
        drift_cut_spread: s.drift_cut_spread,
        flt: s.flt,
        has_sat_vel: s.has_sat_vel,
        sat: s.sat,
        boxes: s.nboxes,
        kboxes: s.nkboxes,
        boxed: s.boxes,
        kbox: s.kboxes,
        amp: s.amp,
        feg: s.feg,
        lfo: s.lfo,
        lfo_pitch: s.lfo_pitch,
        lfo_cut: s.lfo_cut,
        level: s.level,
        part_eg_off: s.part_eg_off,
        part_lfo: s.part_lfo,
        vel_res: s.vel_res,
        vel_sat: s.vel_sat,
        vel_fm: s.vel_fm,
        vel_amp_time: s.vel_amp_time,
        vel_feg_time: s.vel_feg_time,
        vel_peg_time: s.vel_peg_time,
        vel_peg: s.vel_peg,
    };
}
#[no_mangle]
pub unsafe extern "C" fn vc_sound_free(s: *mut Sound) {
    if !s.is_null() {
        drop(unsafe { Box::from_raw(s) });
    }
}
#[no_mangle]
pub extern "C" fn vc_box_raw(s: &Sound, src: &[f32; SOURCES], knob: &[f32; 8], out: &mut [i16; DESTS]) {
    *out = box_raw(s, src, knob, &s.stored, &[0.0; DESTS], None);
}

// ---- the patch ----------------------------------------------------------------------------------

#[no_mangle]
pub extern "C" fn vc_patch_default(out: &mut Raw) {
    *out = core::array::from_fn(|i| Patch::default().get(i) as i16);
}
#[no_mangle]
pub extern "C" fn vc_patch_set(raw: &mut Raw, param: u32, x: i32) -> bool {
    let ok = Patch::default().set(param as usize, x);
    if ok {
        raw[param as usize] = x as i16;
    }
    ok
}
unsafe fn write(text: &str, out: *mut c_char, cap: usize) {
    if !out.is_null() && cap > 0 {
        let mut n = text.len().min(cap - 1);
        while n > 0 && !text.is_char_boundary(n) {
            n -= 1;
        }
        let text = CString::new(&text[..n]).unwrap_or_default();
        unsafe { out.copy_from_nonoverlapping(text.as_ptr(), text.as_bytes_with_nul().len()) };
    }
}
#[no_mangle]
pub unsafe extern "C" fn vc_patch_read(text: *const c_char, out: &mut Raw, error: *mut c_char, cap: usize) -> bool {
    if text.is_null() {
        unsafe { write("null patch text", error, cap) };
        return false;
    }
    match unsafe { CStr::from_ptr(text) }.to_str().map(Patch::parse) {
        Ok(Ok(p)) => {
            *out = core::array::from_fn(|i| p.get(i) as i16);
            return true;
        }
        Ok(Err(why)) => unsafe { write(&why.to_string(), error, cap) },
        Err(why) => unsafe { write(&why.to_string(), error, cap) },
    }
    false
}
#[no_mangle]
pub unsafe extern "C" fn vc_patch_write(raw: &Raw, out: *mut c_char, cap: usize) -> usize {
    let text = patch(raw).to_string();
    unsafe { write(&text, out, cap) };
    text.len()
}
#[no_mangle]
pub unsafe extern "C" fn vc_find_param(id: *const c_char) -> i32 {
    if id.is_null() {
        return -1;
    }
    unsafe { CStr::from_ptr(id) }
        .to_str()
        .ok()
        .and_then(find)
        .map_or(-1, |i| i as i32)
}
#[repr(C)]
pub struct Gap {
    param: u32,
    why: [c_char; 200],
}
#[no_mangle]
pub unsafe extern "C" fn vc_not_covered(raw: &Raw, out: *mut Gap, cap: u32) -> u32 {
    let mut n = 0;
    patch::not_covered(&patch(raw), &mut |param, why| {
        if n < cap {
            // SAFETY: the caller's array has room for `cap`
            let gap = unsafe { &mut *out.add(n as usize) };
            gap.param = param as u32;
            unsafe { write(why, gap.why.as_mut_ptr(), gap.why.len()) };
        }
        n += 1;
    });
    n
}
#[no_mangle]
pub extern "C" fn vc_key_sounds(raw: &Raw, key: i32, velocity: i32) -> bool {
    patch(raw).key_sounds(key, velocity)
}
#[no_mangle]
pub extern "C" fn vc_describe(raw: &Raw, out: &mut PlanDesc) {
    *out = patch::describe(&patch(raw));
}
#[no_mangle]
pub extern "C" fn vc_cost(plan: &PlanDesc, out: &mut [f64; 2]) {
    let cost = estimate_cost(plan);
    *out = [cost.voice_block, cost.rest];
}

// ---- laws and tables ----------------------------------------------------------------------------

#[no_mangle]
pub extern "C" fn vc_band_tables() -> *const f32 {
    tables::band_tables().as_ptr()
}
#[no_mangle]
pub extern "C" fn vc_osc_level() -> *const f32 {
    tables::law_tables().osc_level.as_ptr()
}
#[no_mangle]
pub extern "C" fn vc_curve_y(id: usize) -> *const i16 {
    CURVES[id].y.as_ptr()
}
#[no_mangle]
pub extern "C" fn vc_curve_count() -> usize {
    CURVES.len()
}
#[no_mangle]
pub extern "C" fn vc_curve_knot(v: usize) -> f32 {
    curve_knot(v)
}
#[no_mangle]
pub extern "C" fn vc_find_curve(bank: i32, kind: i32, p1: i32, p2: i32) -> i32 {
    find_curve(bank, kind, p1, p2).map_or(-1, |i| i as i32)
}
#[no_mangle]
pub extern "C" fn vc_curve_at(id: usize, s: f32) -> f32 {
    curve_at(id, s)
}

// ---- the engine ---------------------------------------------------------------------------------

#[no_mangle]
pub extern "C" fn vc_new() -> *mut Core {
    let mut core = Box::new_uninit();
    Core::new_in(&mut core);
    // SAFETY: `new_in` initialized it
    Box::into_raw(unsafe { core.assume_init() })
}
#[no_mangle]
pub unsafe extern "C" fn vc_free(core: *mut Core) {
    if !core.is_null() {
        drop(unsafe { Box::from_raw(core) });
    }
}
macro_rules! forward {
    ($($name:ident = $method:ident($($arg:ident: $ty:ty as $to:ty),*) $(-> $out:ty)?;)*) => {$(
        #[no_mangle]
        pub extern "C" fn $name(core: &mut Core $(, $arg: $ty)*) $(-> $out)? {
            core.$method($($arg as $to),*)
        }
    )*};
}
forward! {
    vc_prepare = prepare(sr: f64 as f64);
    vc_set_gain = set_gain(sound: u32 as usize, gain: f32 as f32, pan: f32 as f32);
    vc_set_tempo = set_tempo(bpm: f64 as f64);
    vc_note_on = note_on(voice: u32 as usize, sound: u32 as usize, channel: i32 as i32, key: i32 as i32, velocity: f32 as f32);
    vc_note_off = note_off(voice: u32 as usize);
    vc_choke = choke(voice: u32 as usize, frames: u32 as u32);
    vc_kill = kill(voice: u32 as usize);
    vc_set_controller = set_controller(channel: i32 as usize, source: i32 as usize, value: f32 as f32);
    vc_reset_controllers = reset_controllers(channel: i32 as usize);
    vc_set_key_pressure = set_key_pressure(channel: i32 as i32, key: i32 as i32, value: f32 as f32);
    vc_set_destination = set_destination(sound: u32 as usize, dest: i32 as usize, value: i32 as i32);
    vc_reset = reset();
    vc_seed = seed(seed: u32 as u32);
    vc_voice_count = voice_count() -> u32;
    vc_changes = changes() -> u32;
}
#[no_mangle]
pub extern "C" fn vc_load(core: &mut Core, sound: u32, raw: &Raw) {
    core.load(sound as usize, &patch(raw), &Default::default());
}
#[repr(C)]
pub struct Voice {
    sounding: bool,
    releasing: bool,
    level: f32,
    age: u64,
}
#[no_mangle]
pub extern "C" fn vc_voice(core: &Core, voice: u32, out: &mut Voice) {
    let VoiceState {
        sounding,
        releasing,
        level,
        age,
    } = core.voice(voice as usize);
    *out = Voice {
        sounding,
        releasing,
        level,
        age,
    };
}
#[no_mangle]
pub unsafe extern "C" fn vc_render(core: &mut Core, left: *mut f32, right: *mut f32, frames: u32) {
    if frames == 0 || left.is_null() || right.is_null() {
        return;
    }
    let side = |p| unsafe { core::slice::from_raw_parts_mut(p, frames as usize) };
    core.render_mix(side(left), side(right));
}
