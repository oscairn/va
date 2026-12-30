// SPDX-License-Identifier: AGPL-3.0-or-later
//! The engine: the sounds, their notes and controllers, and the control steps of at most [`SUB`] frames that
//! run each sound's kernel. Audio thread: no allocation, no locks, no libm.
use crate::chorus::Chorus;
use crate::compile::{box_raw, compile};
use crate::kernel::*;
use crate::laws::{
    curve_knot, dest_of_raw, fold_ctl, fold_texture, offset_dest, part_cutoff_offset, part_eg_offset, part_feg_offset,
    part_res_offset, part_sustain, raw_span, release_age_rates, DEST_DEFS, FEG_SEMIS_PER_STEP, SAT_DRIVES,
};
use crate::params::id;
use crate::patch::{Patch, Wave};
use crate::simd::*;
use crate::sound::dest::{SAT1, SAT2};
use crate::sound::field::{COUNT, PW1};
use crate::sound::{dest::*, field::*, *};
use crate::tables::{law_tables, wave_table};
use crate::{unit_rand, xorshift};
use core::mem::MaybeUninit;

/// Voice slots (the caller assigns them), and the voices of a sound's pool.
pub const MAX_VOICES: usize = 64;
/// Sound slots; each has its own voices' lanes.
pub const MAX_SOUNDS: usize = 8;

const SEED: u32 = 0x9e37_79b9;
/// The voices' ageing ranks in their order of use (va-aging-2026-12-16): fastest voice rank 0, slowest rank 15 (+7 slots later).
const AGE_RANK: [u8; 16] = [0, 6, 7, 13, 9, 14, 12, 15, 10, 3, 5, 11, 2, 1, 8, 4];

/// A voice slot's note.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct VoiceState {
    pub sounding: bool,
    pub releasing: bool,
    pub level: f32,
    /// Frames since its note-on.
    pub age: u64,
}

#[repr(u8)]
#[derive(Clone, Copy, PartialEq, Default)]
enum SlotState {
    #[default]
    Free,
    Sounding,
    /// A held key whose voice another note took over (a mono sound's, or single key assignment's): that note's slot is `owner`.
    Parked,
}
#[derive(Clone, Copy, Default)]
struct Slot {
    state: SlotState,
    sound: u8,
    /// The position in its sound's pool of a voice of the note.
    pos: u8,
    owner: u8,
    age: u64,
}
type Slots = [Slot; MAX_VOICES];

#[derive(Clone, Copy, Default)]
struct Held {
    voice: u8,
    key: f32,
}

/// A note waiting for its sound's key-on delay.
#[derive(Clone, Copy, Default)]
struct Pending {
    active: bool,
    sound: u8,
    channel: u8,
    key: i32,
    velocity: f32,
    /// Frames.
    left: u32,
}

/// A note's voices' place in its new life: what every one of them gets.
#[derive(Clone, Copy)]
struct Note {
    voice: u8,
    channel: u8,
    /// The played key, held within 0..127, and the pitch it sounds at (semitones, with the sound's offsets).
    key: usize,
    pitch: f32,
    /// 0..127.
    velocity: usize,
    pan_steps: f32,
}

/// A sound slot: the sound, its voices, and what moves it.
#[repr(C)]
struct Part {
    pool: Pool,
    /// A voice of the split render (`render_split`).
    solo: Pool,
    sound: Sound,
    ctl: Ctl,
    /// Its own random source, so that its notes draw the same whatever other sounds play beside it.
    rng: u32,
    knob: [f32; 8],
    /// Its own box sources by their numbers (4-6 and 16 up: foot controller 2, foot switch, ribbon, switches 1-2, motion sequence lanes
    /// 1-4, envelope followers 1-16): 0..1024.
    panel: [f32; SOURCES],
    /// Each destination's value before the boxes (the patch's, until set from outside), the part's offset in it.
    dest: [i16; DESTS],
    /// The [`dest::OFFSET`] destinations without the part's offset, which a later offset starts from.
    base: [i16; 2],
    /// Modulations, in box output units (+-8192 a full box).
    modulation: [f32; DESTS],
    /// A destination set or modulated from outside: the boxes' path runs.
    live: bool,
    /// A term of the quiet end may have changed: its released voices' QEND again at the next render.
    requiet: bool,
    /// A voice may be releasing or fading: `reap` runs at its control steps.
    ending: bool,
    /// Its voices hold distinct polyphonic aftertouch values: each is rendered with its own control values.
    split: bool,
    /// The channel, pitch and voice slot (-1: none) of its latest note.
    channel: u8,
    last_key: f32,
    last_voice: i16,
    /// Mono or poly now: its patch's, or its boxes' at the latest note-on (va-coverage F). A mono sound's keys held, oldest first
    /// (the newest owns the voice).
    mono: bool,
    nheld: u8,
    held: [Held; MAX_VOICES],
    /// The alternate pan's sign, flipped by every note-on.
    alt_pan: i8,
    /// Counts voices, for the 16-voice ageing cycle.
    age_idx: u8,
    lfo_phase: f64,
    lfo_time: f32,
    /// The part LFO's cycle now: its random speed's draw (-1..1).
    lfo_draw: f32,
    /// The frames of its control steps now: [`SUB`], fewer while one of its LFOs runs at audio rate (`step_frames`).
    sub: u8,
}

/// The engine. Zeroed memory is a valid (not yet reset) engine: see [`Core::new_in`].
#[repr(C)]
pub struct Core {
    parts: [Part; MAX_SOUNDS],
    slots: Slots,
    pending: [Pending; MAX_VOICES],
    npending: u32,
    changes: u32,
    sr: f64,
    tempo: f64,
    /// Each channel's pitch bend (-1..1) and box sources (0..1023).
    bend: [f32; 16],
    src: [[f32; SOURCES]; 16],
    /// Per-part stereo BBD chorus state (cold; untouched when a model's `chorus_mix == 0`).
    chorus: [Chorus; MAX_SOUNDS],
}

/// A 7-bit controller value x (0..1) as a box source: round(127 x) through the wheel's map (va-round5 C1: the mod wheel through a cutoff
/// box lands on the static cutoff of this map at 11 values within 1e-5 of F, where round(v x 1023 / 127) misses by 0.4-1.9 %).
fn seven_bit(x: f32) -> f32 {
    curve_knot((x.clamp(0.0, 1.0) * 127.0 + 0.5) as usize)
}

/// The note lengths of a tempo-synced key-on delay (raw 5-21), in quarter notes.
fn note_length_quarters(raw: u8) -> f64 {
    const QUARTERS: [f64; 17] = [
        0.25,
        1.0 / 3.0,
        0.375,
        0.5,
        2.0 / 3.0,
        0.75,
        1.0,
        4.0 / 3.0,
        1.5,
        2.0,
        8.0 / 3.0,
        3.0,
        4.0,
        5.0,
        6.0,
        7.0,
        8.0,
    ];
    QUARTERS[usize::from(raw.clamp(5, 21)) - 5]
}

impl Core {
    /// Puts an engine in `memory` (its size is too large for most stacks), at 48 kHz with no sound. The first one in a process
    /// builds the tables.
    pub fn new_in(memory: &mut MaybeUninit<Core>) -> &mut Core {
        crate::tables::build();
        // SAFETY: `Core` is numbers, bools, raw pointers, `Option<fn>` and enums whose 0 is a variant: all zeros is a value of it
        let core = unsafe {
            memory.as_mut_ptr().write_bytes(0, 1);
            memory.assume_init_mut()
        };
        core.sr = 48000.0;
        core.tempo = 120.0;
        for p in &mut core.parts {
            p.sound = Sound::default();
            p.panel[4] = 1024.0; // foot controller 2 rests at the top
        }
        core.reset();
        core
    }

    /// Drops every voice; the sounds must be loaded again.
    pub fn prepare(&mut self, sample_rate: f64) {
        self.sr = if sample_rate.is_finite() && sample_rate > 0.0 {
            sample_rate.clamp(1.0, 1e7)
        } else {
            48000.0
        };
        self.reset();
        for p in &mut self.parts {
            p.sound.loaded = false;
        }
    }

    pub fn sample_rate(&self) -> f64 {
        self.sr
    }

    /// Puts a compiled sound in a slot; the slot keeps its gain and pan. Audio thread, or whenever the slot's voices do not render.
    pub fn install(&mut self, sound: usize, new: &Sound) {
        let Some(p) = self.parts.get_mut(sound) else { return };
        let Sound { gain, pan_l, pan_r, .. } = p.sound;
        p.sound = *new;
        (p.sound.gain, p.sound.pan_l, p.sound.pan_r) = (gain, pan_l, pan_r);
        p.knob = new.knob;
        p.dest = new.stored;
        p.base = new.base;
        p.mono = new.mono;
        p.live = p.modulation.iter().any(|&x| x != 0.0);
        p.requiet = true;
        for k in [CSEMI1, CSEMI2] {
            p.pool.f[k].fill(f32::NAN); // (another filter type gives other coefficients)
        }
        p.rng = SEED; // a loaded sound draws as a fresh instance's does, whatever it played before
        p.age_idx = 0;
        p.alt_pan = 1;
        p.lfo_phase = f64::from(new.part_lfo.phase0);
        p.lfo_time = 0.0;
        self.chorus[sound].reset();
        for pe in &mut self.pending {
            if pe.active && usize::from(pe.sound) == sound {
                pe.active = false;
                self.npending -= 1;
            }
        }
    }

    /// Compiles and installs a patch. Main thread.
    pub fn load(&mut self, sound: usize, patch: &Patch, model: &ModelParams) {
        let mut s = Sound::default();
        compile(&mut s, patch, self.sr, model);
        self.install(sound, &s);
    }

    /// The model's behavior for the notes begun from now on (a sounding note keeps its own).
    pub fn set_model(&mut self, sound: usize, high_pass: f32, invert: bool) {
        if let Some(p) = self.parts.get_mut(sound) {
            p.sound.model_hp_k = high_pass;
            p.sound.model_invert = if invert { 1.0 } else { 0.0 };
        }
    }

    /// The caller's level (linear) and pan (-1..1).
    pub fn set_gain(&mut self, sound: usize, gain: f32, pan: f32) {
        if !gain.is_finite() || !pan.is_finite() {
            return;
        }
        // equal power without libm: a quarter sine by its odd polynomial on [0, pi/2]
        let sine = |x: f32| {
            let x2 = x * x;
            x * (1.0 - x2 / 6.0 * (1.0 - x2 / 20.0 * (1.0 - x2 / 42.0 * (1.0 - x2 / 72.0))))
        };
        let a = pan.clamp(-1.0, 1.0) * core::f32::consts::FRAC_PI_4 + core::f32::consts::FRAC_PI_4;
        if let Some(p) = self.parts.get_mut(sound) {
            p.sound.gain = gain;
            p.sound.pan_l = sine(core::f32::consts::FRAC_PI_2 - a);
            p.sound.pan_r = sine(a);
            p.requiet = true;
        }
    }

    /// The transport's tempo, for the tempo-synced key-on delay.
    pub fn set_tempo(&mut self, bpm: f64) {
        self.tempo = if bpm.is_finite() && bpm > 1.0 { bpm } else { 120.0 };
    }

    // ---- notes ----------------------------------------------------------------------------------

    /// Velocity 0..1.
    pub fn note_on(&mut self, voice: usize, sound: usize, channel: i32, key: i32, velocity: f32) {
        if voice >= MAX_VOICES || sound >= MAX_SOUNDS || !self.parts[sound].sound.loaded {
            return;
        }
        self.cancel(voice);
        let s = &self.parts[sound].sound;
        let delay = if s.delay_sync {
            (note_length_quarters(s.delay_note) * (60.0 / self.tempo) * self.sr + 0.5) as u32
        } else {
            s.delay_frames
        };
        let note = Pending {
            active: true,
            sound: sound as u8,
            channel: (channel & 15) as u8,
            key,
            velocity,
            left: delay,
        };
        if delay == 0 {
            return self.start(voice, note);
        }
        self.kill(voice);
        self.pending[voice] = note;
        self.npending += 1;
        self.changed();
    }

    fn changed(&mut self) {
        self.changes = self.changes.wrapping_add(1);
    }
    /// Drops a slot's waiting note; true if there was one.
    fn cancel(&mut self, voice: usize) -> bool {
        let waited = core::mem::take(&mut self.pending[voice].active);
        self.npending -= u32::from(waited);
        waited
    }

    fn start(&mut self, voice: usize, on: Pending) {
        self.changed();
        self.kill(voice);
        let ch = usize::from(on.channel);
        let (p, slots) = (&mut self.parts[usize::from(on.sound)], &mut self.slots);
        if p.sound.nboxes != 0 || p.live {
            // a box on mono/poly is read at the note-on (F: moved while two notes sound, both go on)
            let src = p.sources(&self.src[ch]);
            let raw = box_raw(&p.sound, &src, &p.knob, &p.dest, &p.modulation, None);
            let mono = raw[MONO] == 0;
            if mono != p.mono {
                // Switching mono <-> poly while keys are held takes effect on the next note-on (va-vkm-2026-12-16):
                // cut any sounding voices of this sound and clear the mono held-key stack so the new note starts cleanly.
                while p.pool.n > 0 {
                    p.free(slots, usize::from(p.pool.voice[0]));
                }
                p.nheld = 0;
                p.mono = mono;
            }
        }
        let pitch = on.key as f32 + p.sound.key_offset;
        // The sound's note that takes the new one over: a mono sound's (if one sounds and is not fading), or with single key
        // assignment one already on this key. Its earlier note ends (a mono sound keeps it held, to come back to); every voice of it
        // (a unison note's copies) goes over to the new note together.
        let n = p.pool.n;
        let plays = |i: usize| p.pool.f[DFADE][i] == 0.0;
        let take = (0..n).find(|&i| plays(i) && (p.mono || (p.sound.single && p.pool.f[KEY][i] == pitch)));
        let key_held = if p.mono {
            p.nheld > 0
        } else {
            (0..n).any(|i| !p.pool.released(i) && plays(i))
        };
        let lfo = &p.sound.part_lfo;
        if lfo.slots != 0 && (lfo.reset == 1 || (lfo.reset == 2 && !key_held)) {
            p.lfo_phase = f64::from(lfo.phase0);
            p.lfo_time = 0.0;
            p.draw_lfo_speed();
        }
        let from = p.pitch_now(slots);
        let note = Note {
            voice: voice as u8,
            channel: on.channel,
            key: on.key.clamp(0, 127) as usize,
            pitch,
            velocity: (on.velocity * 127.0 + 0.5).clamp(0.0, 127.0) as usize,
            pan_steps: p.pan_steps(pitch) as f32,
        };
        let first = match take {
            Some(at) => {
                p.take_over(slots, at, &note, key_held, from);
                at
            }
            None => match p.new_note(slots, &note, on.key, key_held, from) {
                Some(at) => at,
                None => return, // no room: the note does not sound (the caller ends it)
            },
        };
        slots[voice] = Slot {
            state: SlotState::Sounding,
            sound: on.sound,
            pos: first as u8,
            ..Slot::default()
        };
        if p.mono && usize::from(p.nheld) < MAX_VOICES {
            p.held[usize::from(p.nheld)] = Held {
                voice: note.voice,
                key: pitch,
            };
            p.nheld += 1;
        }
        p.last_key = pitch;
        p.last_voice = voice as i16;
        p.channel = on.channel;
    }

    pub fn note_off(&mut self, voice: usize) {
        self.changed();
        if voice >= MAX_VOICES || self.cancel(voice) {
            return;
        }
        let (p, slots) = (&mut self.parts[usize::from(self.slots[voice].sound)], &mut self.slots);
        match slots[voice].state {
            SlotState::Free => {}
            SlotState::Parked => {
                // a key whose voice another note took over
                p.unhold(voice);
                slots[voice] = Slot::default();
            }
            SlotState::Sounding => p.release(slots, voice),
        }
    }

    /// A linear fade over `frames`, then the slot is free.
    pub fn choke(&mut self, voice: usize, frames: u32) {
        self.changed();
        if voice >= MAX_VOICES || self.cancel(voice) {
            return;
        }
        let p = &mut self.parts[usize::from(self.slots[voice].sound)];
        match self.slots[voice].state {
            SlotState::Free => {}
            SlotState::Parked => {
                p.unhold(voice);
                self.slots[voice] = Slot::default();
            }
            SlotState::Sounding => {
                // every voice of the note fades together
                for i in 0..p.pool.n {
                    if usize::from(p.pool.voice[i]) == voice && !p.pool.fading(i) {
                        p.pool.f[DFADE][i] = 1.0 / frames.max(1) as f32;
                    }
                }
                p.ending = true;
            }
        }
    }

    /// Frees the slot now.
    pub fn kill(&mut self, voice: usize) {
        self.changed();
        if voice >= MAX_VOICES {
            return;
        }
        self.cancel(voice);
        let p = &mut self.parts[usize::from(self.slots[voice].sound)];
        match self.slots[voice].state {
            SlotState::Free => {}
            SlotState::Parked => {
                p.unhold(voice);
                self.slots[voice] = Slot::default();
            }
            SlotState::Sounding => {
                p.unhold(voice);
                p.free(&mut self.slots, voice);
            }
        }
    }

    /// The part and the positions of a sounding slot's voices.
    fn voices_of(&mut self, voice: usize) -> Option<(&mut Part, impl Iterator<Item = usize>)> {
        let slot = self.slots.get(voice).filter(|s| s.state == SlotState::Sounding)?;
        let p = &mut self.parts[usize::from(slot.sound)];
        let (owners, n) = (p.pool.voice, p.pool.n);
        Some((p, (0..n).filter(move |&i| usize::from(owners[i]) == voice)))
    }

    /// The note's volume expression, linear.
    pub fn set_volume(&mut self, voice: usize, gain: f32) {
        if !gain.is_finite() {
            return;
        }
        if let Some((p, at)) = self.voices_of(voice) {
            at.for_each(|i| p.pool.f[VOL][i] = gain);
            p.requiet = true;
        }
    }

    /// A note's own pressure (0..1; a CLAP note expression), as its polyphonic aftertouch.
    pub fn set_voice_pressure(&mut self, voice: usize, value: f32) {
        if !value.is_finite() {
            return;
        }
        if let Some((p, at)) = self.voices_of(voice) {
            if p.sound.nkboxes != 0 {
                at.for_each(|i| p.pool.kpres[i] = seven_bit(value));
                p.requiet = true;
            }
        }
    }

    // ---- controllers ----------------------------------------------------------------------------

    /// -1..1 of each patch's bend range (also the boxes' source 0).
    pub fn set_pitch_bend(&mut self, channel: usize, value: f32) {
        if channel < 16 && value.is_finite() {
            self.bend[channel] = value.clamp(-1.0, 1.0);
            self.src[channel][0] = bend_source(self.bend[channel]);
            self.requiet();
        }
    }
    fn requiet(&mut self) {
        // a box may move a resonance or a cutoff
        self.parts.iter_mut().for_each(|p| p.requiet = true);
    }
    /// A channel's controller as a controller box source (1 mod wheel, 2 aftertouch, 3 foot controller 1, 7 breath), 0..1 (a 7-bit
    /// controller is value / 127); other sources are ignored: they are the sound's own ([`Core::set_panel`], [`Core::set_knob`]). A
    /// sound's boxes read the channel of its latest note.
    pub fn set_controller(&mut self, channel: usize, source: usize, value: f32) {
        if channel < 16 && matches!(source, 1..=3 | 7) && value.is_finite() {
            self.src[channel][source] = seven_bit(value);
            self.requiet();
        }
    }
    /// Per-key polyphonic aftertouch, 0..1 (0 at a note-on): drives the key controller sets.
    pub fn set_key_pressure(&mut self, channel: i32, key: i32, value: f32) {
        if !value.is_finite() {
            return;
        }
        for p in self.parts.iter_mut().filter(|p| p.sound.nkboxes != 0) {
            for i in 0..p.pool.n {
                if i32::from(p.pool.channel[i]) == channel && i32::from(p.pool.midi_key[i]) == key {
                    p.pool.kpres[i] = seven_bit(value);
                }
            }
            p.requiet = true;
        }
    }
    /// The channel's box sources to their rest values: the foot controllers and breath at the top, the others at 0 (the reference's
    /// reset of all controllers).
    pub fn reset_controllers(&mut self, channel: usize) {
        if channel < 16 {
            let mut src = [0.0; SOURCES];
            src[0] = bend_source(self.bend[channel]);
            for source in [3, 4, 7] {
                src[source] = 1024.0;
            }
            self.src[channel] = src;
            self.requiet();
        }
    }
    /// A sound's knob `k` (0..7) now, 0..1: the boxes it drives follow at the next render. [`Core::install`] starts a sound at its
    /// patch's own knob values.
    pub fn set_knob(&mut self, sound: usize, k: usize, value: f32) {
        if !value.is_finite() {
            return;
        }
        if let Some(p) = self.parts.get_mut(sound).filter(|_| k < 8) {
            p.knob[k] = value.clamp(0.0, 1.0);
            p.requiet = true;
        }
    }
    /// A sound's ribbon (source 6), switch 1-2 (16-17), foot controller 2 (4) or foot switch (5) now, 0..1 (as a 7-bit controller), or
    /// a motion sequence lane (18-21) or an envelope follower (22-37), 0..1 (as a knob); other sources are ignored. They rest at 0 (foot controller 2 at the top); [`Core::install`] keeps them.
    pub fn set_panel(&mut self, sound: usize, source: usize, value: f32) {
        if !value.is_finite() {
            return;
        }
        if let (Some(p), 4..=6 | 16..SOURCES) = (self.parts.get_mut(sound), source) {
            p.panel[source] = match source {
                18.. => (value.clamp(0.0, 1.0) * 1023.0 + 0.5) as i32 as f32,
                _ => seven_bit(value),
            };
            p.requiet = true;
        }
    }
    /// Sets a controller box destination ([`dest`](crate::sound::dest)) of a sound to a patch's raw value (e.g. a cutoff 0-1023, a filter
    /// EG depth 64-448) until the next install; the boxes move it from there. It follows at the next render; nothing is recompiled.
    pub fn set_destination(&mut self, sound: usize, dest: usize, value: i32) {
        let (Some(p), Some(def)) = (self.parts.get_mut(sound), DEST_DEFS.get(dest)) else {
            return;
        };
        p.dest[dest] = dest_of_raw(dest, value).clamp(i32::from(def.lo), i32::from(def.hi)) as i16;
        if let Some(k) = dest::OFFSET.iter().position(|&d| d == dest) {
            p.base[k] = p.dest[dest];
            p.offset_destinations();
        }
        p.live = true;
        p.requiet = true;
    }
    /// Sets one of the part's offsets (its raw patch parameter, `PartFilterCutoffFrequency`, `PartFilterResonanceWidth`,
    /// `PartFEGDepth` or an amplitude EG one; others are ignored) to a patch's raw value (0-127, neutral 64) until the next install.
    /// Sounding voices follow at the next render, as a scene's change does; nothing is recompiled.
    pub fn set_part_offset(&mut self, sound: usize, param: usize, raw: i32) {
        let Some(p) = self.parts.get_mut(sound) else { return };
        let raw = raw.clamp(0, 127);
        let s = &mut p.sound;
        match param {
            id::PartFilterCutoffFrequency => s.cut_offset = part_cutoff_offset(raw),
            id::PartFilterResonanceWidth => s.res_offset = part_res_offset(raw),
            id::PartFEGDepth => s.feg_off_steps = f32::from(part_feg_offset(raw)),
            id::PartAEGAttackTime => s.offset_amp_time(0, raw),
            id::PartAEGDecayTime => s.offset_amp_time(1, raw),
            id::PartAEGReleaseTime => s.offset_amp_time(2, raw),
            id::PartAEGSustainLevel => s.amp.sustain = part_sustain(s.amp_sustain.into(), raw) as f32,
            _ => return,
        }
        p.offset_destinations();
        p.live = true;
        p.requiet = true;
    }
    /// Adds `steps` raw steps to a destination, summed with its boxes' outputs before their stop; kept across installs.
    pub fn modulate_destination(&mut self, sound: usize, dest: usize, steps: f32) {
        let Some(p) = self.parts.get_mut(sound).filter(|_| dest < DESTS) else {
            return;
        };
        if !steps.is_nan() {
            p.modulation[dest] = (steps * 8192.0 / raw_span(dest)).clamp(-16384.0, 16384.0);
            p.live = true;
            p.requiet = true;
        }
    }

    /// Every voice off, bends and controllers at rest, the random sources as a fresh instance's.
    pub fn reset(&mut self) {
        self.changed();
        for p in &mut self.parts {
            p.pool.n = 0;
            p.pool.model_hp = false;
            p.pool.model_inv = false;
            for i in 0..MAX_VOICES {
                p.pool.clear(i);
            }
            p.nheld = 0;
            p.last_voice = -1;
            p.last_key = 0.0;
            p.alt_pan = 1;
            p.lfo_phase = f64::from(p.sound.part_lfo.phase0);
            p.lfo_time = 0.0;
        }
        self.slots = [Slot::default(); MAX_VOICES];
        for ch in &mut self.chorus {
            ch.reset();
        }
        self.pending = [Pending::default(); MAX_VOICES];
        self.npending = 0;
        self.bend = [0.0; 16];
        for channel in 0..16 {
            self.reset_controllers(channel);
        }
        self.seed(SEED);
    }
    /// The random source of free-running phases and drift, for tests and measurements.
    pub fn seed(&mut self, seed: u32) {
        self.parts.iter_mut().for_each(|p| p.rng = seed.max(1));
    }

    // ---- state ----------------------------------------------------------------------------------

    pub fn voice_count(&self) -> u32 {
        self.npending + self.parts.iter().map(|p| p.pool.n as u32).sum::<u32>()
    }
    /// Moves on at every note-on, note-off, choke, kill and reset, and whenever a voice ends: while it stays, every voice that
    /// sounded still sounds.
    pub fn changes(&self) -> u32 {
        self.changes
    }
    pub fn voice(&self, voice: usize) -> VoiceState {
        let quiet = VoiceState {
            sounding: true,
            releasing: false,
            level: 0.0,
            age: 0,
        };
        let Some(slot) = self.slots.get(voice) else {
            return VoiceState {
                sounding: false,
                ..quiet
            };
        };
        if self.pending[voice].active {
            return quiet;
        }
        match slot.state {
            SlotState::Free => VoiceState {
                sounding: false,
                ..quiet
            },
            // a mono sound's held key: sounding through the newer note
            SlotState::Parked => VoiceState { age: slot.age, ..quiet },
            SlotState::Sounding => {
                let (p, i) = (&self.parts[usize::from(slot.sound)].pool, usize::from(slot.pos));
                VoiceState {
                    sounding: true,
                    releasing: p.released(i) || p.fading(i),
                    level: p.f[AENV][i] * p.f[VOL][i] * p.f[VELG][i] * p.f[FADE][i],
                    age: slot.age,
                }
            }
        }
    }
    /// A slot's gain at the output now, linear: its level times the sound's (its laws and calibration) and the caller's; 1 for an
    /// oscillator at full scale, no pass over samples. 0 when the slot is free.
    pub fn output(&self, voice: usize) -> f32 {
        let state = self.voice(voice);
        if !state.sounding || self.slots[voice].state == SlotState::Free {
            return 0.0;
        }
        let s = &self.parts[usize::from(self.slots[voice].sound)].sound;
        state.level * s.level * s.gain
    }

    // ---- rendering ------------------------------------------------------------------------------

    /// Adds every voice into `left` and `right` (up to the shorter length). Any frame count; a note starts on the frame its note-on falls
    /// between two render calls.
    pub fn render_mix(&mut self, left: &mut [f32], right: &mut [f32]) {
        let frames = left.len().min(right.len());
        self.render(frames, u32::MAX, |_, at, l, r| {
            for (out, x) in [(&mut *left, l), (&mut *right, r)] {
                out[at..].iter_mut().zip(x).for_each(|(out, x)| *out += x);
            }
        });
    }

    /// Renders the sounds in `only` (bit s: sound s): `out(sound, at, left, right)` takes the samples from frame `at` of the call on, at
    /// most [`SUB`] a time. A sound's control steps fall every SUB frames from the start of each call that renders it.
    pub fn render(&mut self, frames: usize, only: u32, mut out: impl FnMut(usize, usize, &[f32], &[f32])) {
        let mut pos = 0;
        while pos < frames {
            let mut step = frames - pos;
            if self.npending != 0 {
                for pe in self.pending.iter().filter(|pe| pe.active && only >> pe.sound & 1 != 0) {
                    step = step.min(pe.left as usize);
                }
            }
            self.render_slice(step, only, &mut |sound, at, l, r| out(sound, pos + at, l, r));
            pos += step;
            if self.npending == 0 {
                continue;
            }
            for v in 0..MAX_VOICES {
                let pe = &mut self.pending[v];
                if pe.active && only >> pe.sound & 1 != 0 {
                    pe.left -= step as u32;
                    if pe.left == 0 {
                        let on = *pe;
                        self.cancel(v);
                        self.start(v, on);
                    }
                }
            }
        }
    }

    /// A stretch in which no note starts.
    fn render_slice(&mut self, frames: usize, only: u32, out: &mut impl FnMut(usize, usize, &[f32], &[f32])) {
        // (no voice starts within a call, so the sounds with voices are known)
        let busy = |(i, p): &(usize, &mut Part)| p.pool.n != 0 && only >> i & 1 != 0;
        let mut any = false;
        let ftz = Ftz::new();
        for (_, p) in self.parts.iter_mut().enumerate().filter(busy) {
            p.begin(&self.src, &self.bend, self.sr);
            any = true;
        }
        let mut at = 0;
        while any && at < frames {
            let window = (frames - at).min(SUB);
            for (i, p) in self.parts.iter_mut().enumerate().filter(busy) {
                // (a sound with an audio-rate LFO takes the window in shorter steps)
                let mut done = 0;
                while done < window {
                    let n = (window - done).min(usize::from(p.sub));
                    let mut acc = [[splat(0.0); SUB]; 2];
                    p.step(n, i, self.sr, &self.src, &mut acc);
                    let mut sum = [[0f32; SUB]; 2];
                    for (sum, acc) in sum.iter_mut().zip(&acc) {
                        // (all of them, whatever `n`: a fixed count is cheaper)
                        for (sum, &x) in sum.iter_mut().zip(acc) {
                            *sum = hsum(x);
                        }
                    }
                    if p.sound.chorus.mix > 0.0 {
                        let (left, right) = sum.split_at_mut(1);
                        self.chorus[i].process(&p.sound.chorus, &mut left[0][..n], &mut right[0][..n]);
                    }
                    out(i, at + done, &sum[0][..n], &sum[1][..n]);
                    if p.ending && p.reap(&mut self.slots) {
                        self.changes = self.changes.wrapping_add(1);
                    }
                    done += n;
                }
            }
            at += window;
        }
        drop(ftz);
        for (_, p) in self.parts.iter_mut().enumerate().filter(busy) {
            for &v in &p.pool.voice[..p.pool.n] {
                self.slots[usize::from(v)].age += frames as u64;
            }
        }
    }
}

/// The 14-bit bend / 16, whole (va-round3 R1 C_pb).
fn bend_source(bend: f32) -> f32 {
    (((bend + 1.0) * 512.0) as i32 as f32).min(1023.0)
}

impl Sound {
    /// The part's offset (raw 0-127) of the amplitude EG's attack (0), decay (1) or release (2): the time's laws from the tables.
    fn offset_amp_time(&mut self, which: usize, raw: i32) {
        let t = law_tables();
        self.part_eg_off[which] = part_eg_offset(raw, 255) as i16;
        let time = eg_index(self.stored[AMP_TIMES[which]], self.part_eg_off[which]);
        let tables = [&t.inv_tau_attack, &t.inv_tau_amp_decay, &t.inv_tau_amp_release];
        let rate = -self.inv_sr_ln2 * tables[which][time];
        match which {
            0 => self.amp.la = rate,
            1 => self.amp.ld = rate,
            _ => {
                let ratio = if self.amp.lr != 0.0 {
                    self.amp.lr_low / self.amp.lr
                } else {
                    1.0
                };
                self.amp.lr_low = rate * ratio;
                self.amp.lr = rate;
                let age = release_age_rates(time as i32, self.ageing, self.inv_sr_ln2);
                self.amp_age = age.is_some();
                self.amp_rel_age = age.unwrap_or_default();
            }
        }
    }
}

impl Part {
    /// Filter 1's cutoff and resonance: their base with the part's offsets.
    fn offset_destinations(&mut self) {
        for (&d, &base) in dest::OFFSET.iter().zip(&self.base) {
            self.dest[d] = offset_dest(d, base, self.sound.cut_offset, self.sound.res_offset);
        }
    }

    /// The box sources now: the channel's controllers and the sound's own panel.
    fn sources(&self, channel: &[f32; SOURCES]) -> [f32; SOURCES] {
        let mut src = self.panel;
        src[..4].copy_from_slice(&channel[..4]);
        src[7..16].copy_from_slice(&channel[7..16]);
        src
    }

    /// The pitch a new note glides from.
    fn pitch_now(&self, slots: &Slots) -> f32 {
        let latest = usize::try_from(self.last_voice).ok().map(|v| slots[v]);
        match latest {
            // (a slot another sound took since is not this one's: its voice number would be another pool's)
            Some(s) if s.state == SlotState::Sounding && self.owns(slots, self.last_voice as usize) => {
                let i = usize::from(s.pos);
                self.pool.f[KEY][i] + self.pool.f[GOFF][i]
            }
            _ => self.last_key,
        }
    }
    /// Whether a sounding slot's note is in this pool.
    fn owns(&self, slots: &Slots, voice: usize) -> bool {
        let i = usize::from(slots[voice].pos);
        i < self.pool.n && usize::from(self.pool.voice[i]) == voice
    }

    /// Per-note pan modulation (va-pan-mod-2026-12-16), in steps: alternate (flips every note-on, mono legato included), key scaling
    /// (shifted key: k - 60 below 60, 0 at 60-61, ((k - 60) * 3 + 1) / 4 for 62-75, k - 64 from 76), and random (uniform within
    /// +-depth/2 steps, drawn only when depth > 0).
    fn pan_steps(&mut self, pitch: f32) -> i32 {
        let s = &self.sound;
        let round = |x: f32| (if x >= 0.0 { x + 0.5 } else { x - 0.5 }) as i32;
        let mut steps = 0;
        if s.pan_alt != 0 {
            steps += i32::from(self.alt_pan) * i32::from(s.pan_alt);
            self.alt_pan = -self.alt_pan;
        }
        if s.pan_scale != 0 {
            let n = match round(pitch) {
                k @ ..=60 => k - 60,
                61 => 0,
                k @ 76.. => k - 64,
                k => ((k - 60) * 3 + 1) / 4,
            };
            steps += (i32::from(s.pan_scale) * n) / 32;
        }
        if s.pan_rand != 0 {
            steps += round(unit_rand(&mut self.rng) * f32::from(s.pan_rand) * 0.5);
        }
        steps
    }

    /// A glide from the pitch `from` to the voice's key.
    fn glide(&mut self, i: usize, from: f32) {
        let s = &self.sound;
        let mut off = from - self.pool.f[KEY][i];
        if s.porta_time_mode >= 2 {
            off = off.clamp(-12.0, 12.0);
        }
        self.pool.f[GOFF][i] = off;
        self.pool.f[GRATE][i] = if s.porta_time_mode & 1 != 0 {
            off.abs() / 12.0
        } else {
            1.0
        };
    }

    /// The envelopes to their attack from where they are, and the LFOs and phases a key-on resets.
    fn retrigger(&mut self, i: usize) {
        let (s, f) = (&self.sound, &mut self.pool.f);
        f[ASTG][i] = STAGE_ATTACK;
        f[FSTG][i] = STAGE_ATTACK;
        if s.plan.pitch_eg {
            f[PSTG][i] = STAGE_ATTACK;
        }
        for o in 0..3 {
            if s.plan.osc_eg[o] {
                f[OS1 + 4 * o][i] = STAGE_ATTACK;
            }
            if s.plan.lfo[o] && s.lfo[o].reset {
                f[LP0 + o][i] = s.lfo[o].phase0;
            }
            if s.plan.osc_lfo[o] && s.osc_lfo[o].reset {
                f[LO1 + o][i] = s.osc_lfo[o].phase0;
            }
            if s.osc_reset & 1 != 0 {
                f[PH1 + o][i] = 0.0;
                f[PS1 + o][i] = 0.0;
            }
        }
        if s.plan.mod_eg {
            f[MS][i] = STAGE_ATTACK;
        }
        if s.plan.mod_lfo && s.folder.lfo.reset {
            f[MLP][i] = s.folder.lfo.phase0;
        }
    }

    /// The voice `i`'s owner, channel, key, ageing rank and pan of a new note.
    fn assign(&mut self, i: usize, note: &Note) {
        let p = &mut self.pool;
        p.voice[i] = note.voice;
        p.channel[i] = note.channel;
        p.midi_key[i] = note.key as u8;
        p.kpres[i] = 0.0;
        p.age[i] = AGE_RANK[usize::from(self.age_idx & 15)];
        self.age_idx = self.age_idx.wrapping_add(1);
        p.f[KEY][i] = note.pitch;
        p.f[GOFF][i] = 0.0;
        p.f[PANM][i] = note.pan_steps;
    }
    /// What a new note's velocity and key set, and the model's part of it.
    fn strike(&mut self, i: usize, note: &Note) {
        let (s, p, v) = (&self.sound, &mut self.pool, note.velocity);
        let f = &mut p.f;
        // the note's level, capped at level 511
        f[VELG][i] = (s.vel_amp[v] * s.key_amp[note.key]).min(s.amp_headroom);
        for n in 0..3 {
            f[VO1 + n][i] = s.vel_osc[n][v];
        }
        f[VNOI][i] = s.vel_noise[v];
        for n in 0..2 {
            f[VSAT1 + n][i] = f32::from(s.vel_sat[n][v]);
            f[VFM1 + n][i] = f32::from(s.vel_fm[n][v]);
        }
        f[VAMPT][i] = f32::from(s.vel_amp_time[v]);
        f[VFEGT][i] = f32::from(s.vel_feg_time[v]);
        f[VPEGT][i] = f32::from(s.vel_peg_time[v]);
        if s.osc_mod_vel_mask != 0 {
            for n in 0..3 {
                f[VPEG1 + n][i] = f32::from(s.vel_peg[n][v]) * (1.0 / 128.0);
                f[VSYNC1 + n][i] = f32::from(s.vel_sync[n][v]);
                f[VSH1 + n][i] = f32::from(s.vel_shaper[n][v]);
                f[VPW1 + n][i] = f32::from(s.vel_pw[n][v]);
            }
            for n in 0..2 {
                f[VRING1 + n][i] = f32::from(s.vel_ring[n][v]);
            }
        }
        if s.plan.folder {
            f[VFOLD][i] = f32::from(s.folder.vel[v]);
        }
        f[MHPK][i] = s.model_hp_k;
        f[MINV][i] = s.model_invert;
        p.model_hp |= s.model_hp_k != 0.0;
        p.model_inv |= s.model_invert != 0.0;
    }

    /// The note of the voice at `at` goes over to a new one.
    fn take_over(&mut self, slots: &mut Slots, at: usize, note: &Note, key_held: bool, from: f32) {
        let old = self.pool.voice[at];
        let old_held = if self.mono {
            self.newest_held().is_some_and(|h| h.voice == old)
        } else {
            !self.pool.released(at)
        };
        self.hand_over(slots, old, note.voice);
        // its key is still down: its note-off then only lets it go
        slots[usize::from(old)] = if old_held {
            Slot {
                state: SlotState::Parked,
                owner: note.voice,
                ..slots[usize::from(old)]
            }
        } else {
            Slot::default()
        };
        // legato only in mono with portamento, a key held (it keeps its level)
        let legato = self.mono && self.sound.porta && key_held;
        for i in 0..self.pool.n {
            if self.pool.voice[i] != old {
                continue;
            }
            self.assign(i, note);
            if !legato {
                self.retrigger(i);
                self.strike(i, note);
            }
            if self.sound.porta && (self.sound.porta_full || key_held) {
                self.glide(i, from);
            }
        }
    }

    /// New voices for a note; the first one's position, or none without room.
    fn new_note(&mut self, slots: &mut Slots, note: &Note, key: i32, key_held: bool, from: f32) -> Option<usize> {
        let copies = usize::from(self.sound.unison);
        // room for every voice of the note: a note already fading out (the furthest gone first) is cut, as a full pool does
        while self.pool.n + copies > MAX_VOICES {
            let fade = &self.pool.f[FADE];
            let cut = (0..self.pool.n)
                .filter(|&i| self.pool.fading(i))
                .min_by(|&a, &b| fade[a].total_cmp(&fade[b]))?;
            self.free(slots, usize::from(self.pool.voice[cut]));
        }
        for copy in 0..copies {
            let i = self.pool.n;
            self.pool.n += 1;
            self.pool.clear(i);
            self.assign(i, note);
            self.strike(i, note);
            self.pool.f[UC][i] = copy as f32;
            self.seed_voice(i, key, note.velocity);
            if self.sound.porta && (self.sound.porta_full || key_held) && self.last_voice >= 0 {
                self.glide(i, from);
            }
        }
        Some(self.pool.n - 1)
    }

    /// A new voice's own free-running phases, drift and LFO phases, its filters' note terms and its envelopes' start.
    fn seed_voice(&mut self, i: usize, key: i32, velocity: usize) {
        let (s, p) = (&self.sound, &mut self.pool);
        let f = &mut p.f;
        // 0..1, and -1..1
        fn draw(rng: &mut u32) -> f32 {
            (xorshift(rng) >> 8) as f32 * (1.0 / 16777216.0)
        }
        fn bipolar(rng: &mut u32) -> f32 {
            draw(rng) * 2.0 - 1.0
        }
        let rng = &mut self.rng;
        let phase = |rng: &mut u32| if s.osc_reset & 1 != 0 { 0.0 } else { draw(rng) };
        f[PH1][i] = phase(rng);
        f[PH2][i] = phase(rng);
        for o in 0..3 {
            f[PW1 + 2 * o][i] = s.pw[o];
        }
        // drift: the process runs on in the reference's voices between notes; a fresh voice starts anywhere in it
        p.rng[i] = xorshift(rng) | 1;
        let drift = |rng: &mut u32| s.drift_mean + bipolar(rng) * s.drift_static;
        f[DS1][i] = drift(rng);
        f[DS2][i] = drift(rng);
        let knots = |f: &mut [[f32; MAX_VOICES]; COUNT], o: usize, rng: &mut u32| {
            f[DA1 + 3 * o][i] = bipolar(rng);
            f[DB1 + 3 * o][i] = bipolar(rng);
            f[DP1 + 3 * o][i] = draw(rng);
        };
        knots(f, 0, rng);
        knots(f, 1, rng);
        if s.plan.sounds(2) || s.plan.mod3 {
            f[PH3][i] = phase(rng);
            f[DS3][i] = drift(rng);
            knots(f, 2, rng);
        }
        // its own noise: the voice's drift seed hashed, far along the xorshift cycle from every other voice's (seeds a few states
        // apart give one stream a few samples apart, a comb); the sound's random sequence is not advanced (other sounds unchanged)
        let mut z = p.rng[i].wrapping_mul(0x9e37_79b9);
        z = (z ^ z >> 16).wrapping_mul(0x85eb_ca6b);
        z = (z ^ z >> 13).wrapping_mul(0xc2b2_ae35);
        p.nrng[i] = (z ^ z >> 16) | 1;
        f[DCUT][i] = bipolar(rng) * s.drift_cut_spread;
        for n in 0..2 {
            // key follow from key 60 (the played key; with a zone or part shift not measured) and velocity, semitones
            f[DCUT + n][i] += s.flt[n].key_follow * (key - 60) as f32 + f32::from(s.vel_cut[n][velocity]) * 0.125;
            f[VFEG + n][i] = f32::from(s.vel_feg[n][velocity]) * (1.0 / 128.0);
            f[VRES + n][i] = f32::from(s.vel_res[n][velocity]);
        }
        // an LFO with key-on reset starts at its phase; else anywhere (not measured how it continues)
        let lfo_phase = |lfo: &Lfo, rng: &mut u32| if lfo.reset { lfo.phase0 } else { draw(rng) };
        if s.plan.folder {
            f[MS][i] = STAGE_ATTACK;
            if s.plan.mod_lfo {
                f[MLP][i] = lfo_phase(&s.folder.lfo, rng);
                f[MLR][i] = bipolar(rng);
            }
        }
        for n in 0..3 {
            if s.plan.lfo[n] {
                f[LP0 + n][i] = lfo_phase(&s.lfo[n], rng);
                f[LR0 + n][i] = bipolar(rng);
            }
        }
        // (oscillator 3's from the noise's seed: the sound's random sequence is not advanced)
        let mut own = p.nrng[i].rotate_left(16) | 1;
        for n in 0..3 {
            if s.plan.osc_lfo[n] {
                let rng = if n == 2 { &mut own } else { &mut *rng };
                f[LO1 + n][i] = lfo_phase(&s.osc_lfo[n], rng);
                f[LOR1 + n][i] = bipolar(rng);
            }
        }
        for stage in [ASTG, FSTG, PSTG] {
            f[stage][i] = STAGE_ATTACK;
        }
    }

    fn newest_held(&self) -> Option<Held> {
        self.held[..usize::from(self.nheld)].last().copied()
    }
    fn unhold(&mut self, voice: usize) {
        let n = usize::from(self.nheld);
        if let Some(k) = self.held[..n].iter().position(|h| usize::from(h.voice) == voice) {
            self.held.copy_within(k + 1..n, k);
            self.nheld -= 1;
        }
    }
    /// The keys parked under the note in slot `from` go under `to`.
    fn hand_over(&self, slots: &mut Slots, from: u8, to: u8) {
        let sound = slots[usize::from(from)].sound;
        for x in slots.iter_mut() {
            if x.state == SlotState::Parked && x.sound == sound && x.owner == from {
                x.owner = to;
            }
        }
    }

    /// The key of the note in slot `voice` comes up.
    fn release(&mut self, slots: &mut Slots, voice: usize) {
        if self.mono {
            // the key comes off the held list; the note's voices go back to the newest key still held, else release
            self.unhold(voice);
            if let Some(h) = self.newest_held() {
                let lead = usize::from(slots[voice].pos);
                let from = self.pool.f[KEY][lead] + self.pool.f[GOFF][lead];
                self.hand_over(slots, voice as u8, h.voice);
                let old = core::mem::take(&mut slots[voice]);
                for i in 0..self.pool.n {
                    if usize::from(self.pool.voice[i]) != voice {
                        continue;
                    }
                    self.pool.voice[i] = h.voice;
                    self.pool.f[KEY][i] = h.key;
                    self.pool.f[GOFF][i] = 0.0;
                    if self.sound.porta {
                        self.glide(i, from);
                    } else {
                        self.retrigger(i);
                    }
                }
                slots[usize::from(h.voice)] = Slot { age: 0, ..old };
                self.last_key = h.key;
                self.last_voice = h.voice.into();
                return;
            }
        }
        let (s, p) = (&self.sound, &mut self.pool);
        for i in (0..p.n).filter(|&i| usize::from(p.voice[i]) == voice) {
            // `first`: the envelope's level, then its stage, release end and low release
            let mut release = |first: usize, e: &Env| {
                if p.f[first + 1][i] >= STAGE_RELEASE {
                    return;
                }
                let level = p.f[first][i];
                let low = level < e.threshold;
                p.f[first + 1][i] = STAGE_RELEASE;
                p.f[first + 2][i] = level * if low { e.end_low } else { e.end_high };
                p.f[first + 3][i] = if low { 1.0 } else { 0.0 };
            };
            release(AENV, &s.amp);
            release(FENV, &s.feg);
            if s.plan.pitch_eg {
                release(PENV, &s.peg);
            }
            for o in 0..3 {
                if s.plan.osc_eg[o] {
                    release(OE1 + 4 * o, &s.osc_eg[o]);
                }
            }
            if s.plan.mod_eg {
                release(ME, &s.folder.eg);
            }
        }
        self.ending = true;
        self.requiet = true;
    }

    /// Frees every voice of the note in slot `owner` (all its unison copies) at once: a note never loses a part of itself.
    fn free(&mut self, slots: &mut Slots, owner: usize) {
        let sound = slots[owner].sound;
        slots[owner] = Slot::default();
        for x in slots.iter_mut() {
            // the keys it took over end with it
            if x.state == SlotState::Parked && x.sound == sound && usize::from(x.owner) == owner {
                *x = Slot::default();
            }
        }
        if self.mono {
            self.nheld = 0;
        }
        let p = &mut self.pool;
        for i in (0..p.n).rev() {
            if usize::from(p.voice[i]) == owner {
                // the positions above i are not the owner's: the one moved down is another note's
                p.n -= 1;
                if i != p.n {
                    p.copy(p.n, i);
                }
                p.clear(p.n);
            }
        }
        for (i, &v) in p.voice[..p.n].iter().enumerate() {
            slots[usize::from(v)].pos = i as u8;
        }
        p.model_hp &= p.f[MHPK][..p.n].iter().any(|&x| x != 0.0);
        p.model_inv &= p.f[MINV][..p.n].iter().any(|&x| x != 0.0);
    }

    /// Frees the notes that are done; true if there was one. A note is done when a voice of it reached exactly zero in its release or its
    /// quiet end (QEND), or its fade ended (its voices do so together).
    // (inlined, its addresses are worked out at every block's start, also when nothing sounds)
    #[inline(never)]
    fn reap(&mut self, slots: &mut Slots) -> bool {
        let mut freed = false;
        let mut i = 0;
        self.ending = false;
        while i < self.pool.n {
            let (p, f) = (&self.pool, &self.pool.f);
            let (released, fading) = (p.released(i), p.fading(i));
            if (released && f[AENV][i] <= f[QEND][i]) || (fading && f[FADE][i] <= 0.0) {
                self.free(slots, usize::from(p.voice[i]));
                freed = true;
                self.ending = false;
                i = 0;
            } else {
                self.ending |= released || fading;
                i += 1;
            }
        }
        freed
    }

    // ---- the control values ---------------------------------------------------------------------

    /// The sound's control constants for a render call: the bend, the boxes' and the host's destinations are fixed for it (they change
    /// only at events, between calls).
    fn begin(&mut self, src: &[[f32; SOURCES]; 16], bend: &[f32; 16], sr: f64) {
        let (s, p) = (&self.sound, &self.pool);
        let c = &mut self.ctl;
        c.of_sound(s, sr);
        c.bend = bend.map(|b| b * if b >= 0.0 { s.bend_up } else { -s.bend_down });
        c.has_bend = c.bend.iter().any(|&b| b != 0.0);
        let pressure = (s.nkboxes != 0).then_some(p.kpres[0]);
        self.split = pressure.is_some_and(|first| p.kpres[..p.n].iter().any(|&v| v != first));
        if s.nboxes != 0 || self.live || (pressure.is_some() && !self.split) {
            // the destinations the boxes (or the host) move, at the sources' values now (tables: no libm)
            let src = self.sources(&src[usize::from(self.channel)]);
            let (s, c) = (&self.sound, &mut self.ctl);
            let pressure = pressure.filter(|_| !self.split);
            let raw = box_raw(s, &src, &self.knob, &self.dest, &self.modulation, pressure);
            if !self.split {
                c.move_destinations(s, &raw, sr);
            }
            c.move_times(s, &raw, sr, self.split);
        }
        if core::mem::take(&mut self.requiet) {
            quiet_ends(&mut self.pool, &self.sound, &self.ctl);
        }
        self.sub = step_frames(&self.sound, &mut self.ctl);
    }

    /// One control step of `n` frames, added into `out`.
    #[inline(never)]
    #[cfg_attr(target_os = "linux", link_section = ".text.hot.va")]
    fn step(&mut self, n: usize, index: usize, sr: f64, src: &[[f32; SOURCES]; 16], out: &mut [[V; SUB]; 2]) {
        let (s, c) = (&self.sound, &mut self.ctl);
        c.set_length(s, n);
        if s.part_lfo.slots != 0 {
            let cycle = self.lfo_phase as i64;
            let speed = 1.0 + s.part_lfo.random * self.lfo_draw;
            c.part_lfo(s, &mut self.lfo_phase, &mut self.lfo_time, speed, index, sr);
            self.sub = step_frames(s, c); // (the part LFO may move the LFOs' speeds: the next step's length)
            if self.lfo_phase as i64 != cycle {
                self.draw_lfo_speed();
            }
        }
        let (s, c) = (&self.sound, &mut self.ctl);
        let Some(kernel) = s.kernel else { return };
        if self.split {
            self.render_split(kernel, sr, &src[usize::from(self.channel)], out);
        } else {
            kernel(&mut self.pool, s, c, out);
        }
    }

    /// The part LFO's next cycle's speed, if it is random (nothing is drawn otherwise).
    #[inline(never)]
    fn draw_lfo_speed(&mut self) {
        if self.sound.part_lfo.random != 0.0 {
            self.lfo_draw = unit_rand(&mut self.rng);
        }
    }

    /// The voices hold distinct polyphonic aftertouch values: each alone in a pool of its own, with its own control values.
    #[inline(never)]
    fn render_split(&mut self, kernel: Kernel, sr: f64, src: &[f32; SOURCES], out: &mut [[V; SUB]; 2]) {
        let src = self.sources(src);
        let (s, solo) = (&self.sound, &mut self.solo);
        solo.n = 1;
        solo.model_hp = self.pool.model_hp;
        solo.model_inv = self.pool.model_inv;
        for v in 0..self.pool.n {
            let mut c = self.ctl;
            let pressure = Some(self.pool.kpres[v]);
            c.move_destinations(
                s,
                &box_raw(s, &src, &self.knob, &self.dest, &self.modulation, pressure),
                sr,
            );
            for i in 1..W {
                solo.clear(i);
            }
            solo.copy_from(&self.pool, v, 0);
            kernel(solo, s, &c, out);
            self.pool.copy_from(solo, 0, v);
        }
    }
}

/// An LFO's speed in cycles a frame.
fn lfo_rate(raw: i32, sr: f64) -> f32 {
    let hz = law_tables().lfo_hz[raw.clamp(0, 415) as usize];
    (hz * (1.0 / sr) as f32).min(LFO_MAX_RATE)
}

/// The frames of a control step: [`SUB`], or as few as keep the sound's fastest running LFO within 1/[`LFO_STEPS`] cycle a step.
/// The LFOs are computed at the control steps with linear ramps between, so an audio-rate LFO (the reference's speeds above 320:
/// up to 1357 Hz) needs steps of a few frames, and the smoother on their output (`Ctl::lfo_smooth`); every other sound keeps its 16.
#[inline(never)]
fn step_frames(s: &Sound, c: &mut Ctl) -> u8 {
    let mut rate = if s.plan.mod_lfo { c.mod_lfo_rate } else { 0.0 };
    for k in 0..3 {
        if s.plan.lfo[k] {
            rate = rate.max(c.lfo_rate[k]);
        }
        if s.plan.osc_lfo[k] {
            rate = rate.max(c.lfo_rate[3 + k]);
        }
    }
    c.lfo_smooth = rate > 1.0 / (LFO_STEPS * SUB as f32);
    if !c.lfo_smooth {
        return SUB as u8;
    }
    ((1.0 / LFO_STEPS / rate) as u8).max(1)
}

/// An EG time's raw value with the part's offset, as an index of the tables.
fn eg_index(raw: i16, offset: i16) -> usize {
    (i32::from(raw) + i32::from(offset)).clamp(0, 255) as usize
}
const AMP_TIMES: [usize; 3] = [AMP_ATTACK, AMP_DECAY, AMP_RELEASE];
const FEG_TIMES: [usize; 3] = [FEG_ATTACK, FEG_DECAY, FEG_RELEASE];

/// The tone's corner as a one-pole coefficient at this rate.
fn noise_coef(corner: f32, sr: f64) -> f32 {
    lane0(omexp(splat((core::f64::consts::TAU / sr) as f32 * corner)))
}

impl Ctl {
    /// Every constant as the sound has it, before the boxes.
    fn of_sound(&mut self, s: &Sound, sr: f64) {
        let t = law_tables();
        let raw = |d: usize| s.stored[d];
        let uni = usize::from(s.stored[UNI_SPREAD] as u16);
        *self = Ctl {
            amp_lg: [s.amp.la, s.amp.ld, s.amp.lr, s.amp.lr_low],
            feg_lg: [s.feg.la, s.feg.ld, s.feg.lr, s.feg.lr_low],
            peg_lg: [s.peg.la, s.peg.ld, s.peg.lr, s.peg.lr_low],
            meg_lg: [s.folder.eg.la, s.folder.eg.ld, s.folder.eg.lr, s.folder.eg.lr_low],
            amp_age: s.amp_age.then_some(s.amp_rel_age),
            feg_age: s.feg_age.then_some(s.feg_rel_age),
            cut: s.flt.map(|f| f.cut),
            feg_semis: s.flt.map(|f| f.feg),
            res: s.flt.map(|f| f.res),
            osc: s.osc,
            wave: s.wave,
            tab: s.tab.map(Table),
            stride: s.stride,
            porta_rate: s.porta_rate,
            pw_raw: s.pw_raw,
            pw_depth: s.pw_depth,
            level: s.level,
            sat: s.sat,
            sat_drive: [raw(SAT1) as u8, raw(SAT2) as u8],
            sat_f1: s.sat_f1,
            sat_f2: s.sat_f2,
            sat_ca: s.sat_ca,
            time_vel: u8::from(s.has_amp_time_vel)
                | u8::from(s.has_feg_time_vel) << 1
                | u8::from(s.has_peg_time_vel) << 2,
            lfo_pitch: s.lfo_pitch,
            lfo_cut: s.lfo_cut,
            lfo_rate: [
                s.lfo[0].rate,
                s.lfo[1].rate,
                s.lfo[2].rate,
                s.osc_lfo[0].rate,
                s.osc_lfo[1].rate,
                s.osc_lfo[2].rate,
            ],
            lfo_amp: s.lfo_amp,
            mod_lfo_rate: s.folder.lfo.rate,
            plfo_rate: s.part_lfo.rate,
            plfo_depth: core::array::from_fn(|k| raw(PLFO_DEPTH1 + k) as u8),
            lfo_lg: (-core::f64::consts::TAU * LFO_SMOOTH_HZ / sr * core::f64::consts::LOG2_E) as f32,
            uni_det: s.uni_mul.map(|m| m * f32::from(raw(UNI_DET))),
            uni_level: s.uni_gain[uni],
            bal: [1.0; 2],
            fm_raw: [raw(FM1) as u8, raw(FM2) as u8],
            ring_raw: [raw(RING1) as u8, raw(RING2) as u8],
            ..Ctl::default()
        };
        self.set_raw_times(s, &s.stored);
        self.set_raw_values(&s.stored);
        self.raw_lfo_speed[0] = raw(LFO_SPEED);
        self.raw_lfo_speed[1..].copy_from_slice(&s.lfo_speed);
        self.set_sync(s, &s.stored);
        self.set_shapes(&s.stored);
        if s.plan.folder {
            self.fold = fold_ctl(s.folder.kind, &s.stored);
        }
        for o in 0..2 {
            self.fm[o] = t.fm_idx[raw(FM1 + o) as usize];
            self.ring[o] = t.ring_mix[raw(RING1 + o) as usize];
        }
        if s.plan.noise {
            self.set_noise(s, raw(NOISE), raw(NOISE_TONE), sr);
        }
    }
    /// The wave shapers, and what the oscillators' EGs and LFOs add to them and to the pulse widths.
    fn set_shapes(&mut self, raw: &[i16; DESTS]) {
        for o in 0..3 {
            self.shaper[o] = f32::from(raw[SHAPER1 + o]);
            self.pw_eg[o] = f32::from(raw[PW_EG1 + o]);
            self.shaper_eg[o] = f32::from(raw[SHAPER_EG1 + o]);
            self.shaper_lfo[o] = f32::from(raw[SHAPER_LFO1 + o] - 128);
        }
    }
    fn set_sync(&mut self, s: &Sound, raw: &[i16; DESTS]) {
        for o in 0..3 {
            self.sync[o] = f32::from(raw[SYNC1 + o]);
            self.sync_eg[o] = f32::from(raw[SYNC_EG1 + o] - 256) * s.sync_eg_step;
            self.sync_lfo[o] = f32::from(raw[SYNC_LFO1 + o] - 256) * s.sync_lfo_step;
        }
    }
    fn set_noise(&mut self, s: &Sound, level: i16, tone: i16, sr: f64) {
        self.noise_amp = law_tables().noise_level[level as usize] * s.noise_gain;
        self.set_noise_tone(tone as usize, sr);
    }
    fn set_noise_tone(&mut self, tone: usize, sr: f64) {
        let t = law_tables();
        self.noise_low = t.noise_low[tone];
        self.noise_high = t.noise_high[tone];
        self.noise_c = noise_coef(t.noise_corner[tone], sr);
    }
    /// The envelopes' raw times, which each voice's velocity moves.
    fn set_raw_times(&mut self, s: &Sound, raw: &[i16; DESTS]) {
        self.raw_amp = core::array::from_fn(|k| eg_index(raw[AMP_TIMES[k]], s.part_eg_off[k]) as u8);
        self.raw_feg = core::array::from_fn(|k| eg_index(raw[FEG_TIMES[k]], s.part_eg_off[3 + k]) as u8);
        self.raw_peg = [raw[PEG_ATTACK] as u8, s.raw_peg_d, raw[PEG_RELEASE] as u8];
    }
    /// The raw values the part LFO moves.
    fn set_raw_values(&mut self, raw: &[i16; DESTS]) {
        self.raw_osc = dest::OSC_LEVEL.map(|d| raw[d]);
        self.raw_cut = dest::CUTOFFS.map(|d| raw[d]);
        self.raw_res = dest::RESOS.map(|d| raw[d]);
        self.raw_ring = [raw[RING1], raw[RING2]];
        self.raw_noise = raw[NOISE];
        self.raw_noise_tone = raw[NOISE_TONE];
        self.raw_texture = raw[FOLD_TEXTURE];
    }
    fn set_pan(&mut self, steps: i32) {
        let far = law_tables().pan_far[steps.unsigned_abs() as usize];
        self.pan_box = steps;
        self.bal = match steps {
            1.. => [far, 1.0],
            0 => [1.0, 1.0],
            _ => [1.0, far],
        };
    }
    fn set_lfo_speed(&mut self, k: usize, raw: i32, sr: f64) {
        self.lfo_rate[k] = lfo_rate(raw, sr);
    }

    /// The constants at the destinations' raw values `raw` (tables: no libm).
    #[inline(never)]
    fn move_destinations(&mut self, s: &Sound, raw: &[i16; DESTS], sr: f64) {
        let t = law_tables();
        let moved = |d: usize| raw[d] != s.stored[d];
        for o in 0..3 {
            self.lfo_pitch[o] = t.pitch_semi[raw[dest::PITCH_DEPTH[o]] as usize];
            if s.plan.sounds(o) {
                self.osc[o] = t.osc_level[raw[dest::OSC_LEVEL[o]] as usize];
            }
            // each oscillator's offset and the part's pitch
            self.freq[o] = (i32::from(raw[FREQ1 + o]) + i32::from(raw[PITCH])) as f32 * 0.01;
            self.pw_raw[o] = f32::from(raw[dest::PW[o]]);
            self.pw_depth[o] = f32::from(raw[dest::PW_LFO[o]] - 128);
            if moved(WAVE1 + o) {
                let wave = raw[WAVE1 + o];
                self.wave[o] = wave as u8;
                let (tab, stride) = wave_table(wave.into(), wave != 2 || s.plan.osc[o] != Wave::Pulse);
                (self.tab[o], self.stride[o]) = (Table(tab), stride);
            }
        }
        self.set_shapes(raw);
        if s.plan.folder {
            self.fold = fold_ctl(s.folder.kind, raw);
        }
        for f in 0..2 {
            self.cut[f] = t.cut_semi[raw[dest::CUTOFFS[f]] as usize] + s.filter_cutoff_offset;
            // the part's offset (filter 1), then the depth's stop (+-192)
            let steps = f32::from(raw[dest::FEG_DEPTHS[f]]) + if f == 0 { s.feg_off_steps } else { 0.0 };
            self.feg_semis[f] = FEG_SEMIS_PER_STEP as f32 * steps.clamp(-192.0, 192.0);
            let raw_res = f32::from(raw[dest::RESOS[f]]);
            self.res[f] = if s.filter_res_scale != 1.0 {
                (raw_res * s.filter_res_scale).clamp(0.0, 255.0)
            } else {
                raw_res
            };
            if moved(dest::LFO_CUT_DEPTHS[f]) {
                self.lfo_cut[f] = f32::from(raw[dest::LFO_CUT_DEPTHS[f]] - 256) * s.lfo_cut_per_step;
            }
            self.fm_raw[f] = raw[FM1 + f] as u8;
            self.ring_raw[f] = raw[RING1 + f] as u8;
            self.fm[f] = t.fm_idx[raw[FM1 + f] as usize];
            self.ring[f] = t.ring_mix[raw[RING1 + f] as usize];
        }
        if moved(SAT1) || moved(SAT2) {
            let mut g = 1.0;
            let mut scale = [0.0; 2];
            for f in 0..2 {
                let d = (raw[SAT1 + f] as usize).min(SAT_DRIVES - 1);
                if s.flt[f].kind != 0 && d > 0 {
                    scale[f] = t.sat_filt_in[d] * g * if f == 1 { s.f1_out_gain } else { 1.0 };
                    g *= t.sat_filt_gain[d];
                }
            }
            self.sat_drive = [raw[SAT1] as u8, raw[SAT2] as u8];
            [self.sat_f1, self.sat_f2] = scale;
            self.sat_ca = s.sat_amp_in * g;
            self.sat = self.sat_f1 != 0.0 || self.sat_f2 != 0.0 || self.sat_ca != 0.0 || s.has_sat_vel;
            self.level = s.level_base * g * s.sat_amp_gain;
        }
        if moved(AMP_LFO) {
            self.lfo_amp = t.lfo_amp[raw[AMP_LFO] as usize];
        }
        if s.plan.any_sync() {
            self.set_sync(s, raw);
        }
        if s.part_lfo.slots != 0 {
            self.set_raw_values(raw);
            self.plfo_depth = core::array::from_fn(|k| raw[PLFO_DEPTH1 + k] as u8);
            if moved(PLFO_SPEED) {
                self.plfo_rate = t.part_lfo_hz[raw[PLFO_SPEED] as usize] * (1.0 / sr) as f32;
            }
        }
        if s.plan.mod_lfo && moved(MOD_LFO_SPEED) {
            self.mod_lfo_rate = lfo_rate(raw[MOD_LFO_SPEED].into(), sr);
        }
        if s.plan.noise && (moved(NOISE) || moved(NOISE_TONE)) {
            self.set_noise(s, raw[NOISE], raw[NOISE_TONE], sr);
        }
        self.set_pan(raw[PAN].into());
        if s.unison > 1 && (moved(UNI_DET) || moved(UNI_SPREAD)) {
            self.uni_det = s.uni_mul.map(|m| m * f32::from(raw[UNI_DET]));
            self.uni_level = s.uni_gain[raw[UNI_SPREAD] as usize];
        }
        let all = i32::from(raw[LFO_ALL]);
        if moved(LFO_SPEED) || all != 0 {
            let own = [
                raw[LFO_SPEED],
                s.lfo_speed[0],
                s.lfo_speed[1],
                s.lfo_speed[2],
                s.lfo_speed[3],
                s.lfo_speed[4],
            ];
            for (k, speed) in own.into_iter().enumerate().take(if all != 0 { 6 } else { 1 }) {
                let speed = (i32::from(speed) + all).clamp(0, 415);
                self.raw_lfo_speed[k] = speed as i16;
                self.set_lfo_speed(k, speed, sr);
            }
        }
    }

    /// The portamento's and the envelopes' times at the destinations' raw values: one for all the sound's voices, so with `split`
    /// voices only the part's boxes move them.
    fn move_times(&mut self, s: &Sound, raw: &[i16; DESTS], sr: f64, split: bool) {
        let t = law_tables();
        let moved = |d: usize| raw[d] != s.stored[d];
        if moved(PORTA) {
            self.porta_rate = t.porta_rate[raw[PORTA] as usize] * (1.0 / sr) as f32;
        }
        // (split voices have always read the times without the part's offsets, and kept the velocity's base)
        let offsets = if split { [0; 6] } else { s.part_eg_off };
        if self.time_vel != 0 && !split {
            self.set_raw_times(s, raw);
        }
        let k = -s.inv_sr_ln2;
        let envelope = |lg: &mut [f32; 4],
                        age: &mut Option<[f32; 16]>,
                        times: [usize; 3],
                        offsets: &[i16],
                        tables: [&[f32; 256]; 3],
                        e: &Env| {
            for n in 0..3 {
                if moved(times[n]) {
                    lg[n] = k * tables[n][eg_index(raw[times[n]], offsets[n])];
                }
            }
            if moved(times[2]) {
                let ratio = if e.lr != 0.0 { e.lr_low / e.lr } else { 1.0 };
                lg[3] = lg[2] * ratio;
                *age = release_age_rates(eg_index(raw[times[2]], offsets[2]) as i32, s.ageing, s.inv_sr_ln2);
            }
        };
        let amp = [&t.inv_tau_attack, &t.inv_tau_amp_decay, &t.inv_tau_amp_release];
        let feg = [&t.inv_tau_attack, &t.inv_tau_feg_decay, &t.inv_tau_feg_release];
        envelope(
            &mut self.amp_lg,
            &mut self.amp_age,
            AMP_TIMES,
            &offsets[..3],
            amp,
            &s.amp,
        );
        envelope(
            &mut self.feg_lg,
            &mut self.feg_age,
            FEG_TIMES,
            &offsets[3..],
            feg,
            &s.feg,
        );
        // the pitch and modifier EGs: the filter EG's laws, no part offsets and no ageing
        if moved(PEG_ATTACK) {
            self.peg_lg[0] = k * t.inv_tau_attack[raw[PEG_ATTACK] as usize];
        }
        if moved(PEG_RELEASE) {
            self.peg_lg[2] = k * t.inv_tau_feg_release[raw[PEG_RELEASE] as usize];
            let ratio = if s.peg.lr != 0.0 { s.peg.lr_low / s.peg.lr } else { 1.0 };
            self.peg_lg[3] = self.peg_lg[2] * ratio;
        }
        if moved(MEG_RELEASE) {
            self.meg_lg[2] = k * t.inv_tau_feg_release[raw[MEG_RELEASE] as usize];
            let ratio = if s.folder.eg.lr != 0.0 {
                s.folder.eg.lr_low / s.folder.eg.lr
            } else {
                1.0
            };
            self.meg_lg[3] = self.meg_lg[2] * ratio;
        }
    }

    /// The envelopes' coefficients over a step of `n` frames; computed again only when the length changes.
    fn set_length(&mut self, s: &Sound, n: usize) {
        if self.n == n {
            return;
        }
        let frames = n as f32;
        self.n = n;
        self.rn = 1.0 / frames;
        self.lfo_keep = step_coef(self.lfo_lg * frames);
        let step = |lg: [f32; 4]| {
            let [attack, decay, release, release_low] = lg.map(|x| step_coef(x * frames));
            EnvStep {
                attack,
                decay,
                release,
                release_low,
            }
        };
        let of = |e: &Env| step([e.la, e.ld, e.lr, e.lr_low]);
        self.amp = step(self.amp_lg);
        self.feg = step(self.feg_lg);
        let aged = |rates: &[f32; 16], e: &Env| {
            let low = if e.lr != 0.0 { e.lr_low / e.lr } else { 1.0 };
            [
                rates.map(|r| step_coef(r * frames)),
                rates.map(|r| step_coef(r * low * frames)),
            ]
        };
        if let Some(rates) = &self.amp_age {
            self.amp_age_step = aged(rates, &s.amp);
        }
        if let Some(rates) = &self.feg_age {
            self.feg_age_step = aged(rates, &s.feg);
        }
        for o in 0..3 {
            if s.plan.osc_eg[o] {
                self.osc_eg[o] = of(&s.osc_eg[o]);
            }
        }
        if s.plan.pitch_eg {
            self.peg = step(self.peg_lg);
        }
        if s.plan.mod_eg {
            self.mod_eg = step(self.meg_lg);
        }
    }

    /// The part LFO's destinations at its value now; then the LFO moves on by the step.
    #[inline(never)]
    fn part_lfo(&mut self, s: &Sound, phase: &mut f64, time: &mut f32, speed: f32, index: usize, sr: f64) {
        let t = law_tables();
        let seed = (index as u32).wrapping_mul(2654435761).wrapping_add(1);
        let w = part_lfo_value(&s.part_lfo, *phase, *time, seed);
        *phase += f64::from(self.plfo_rate * speed) * self.n as f64;
        *time += self.n as f32 * (1.0 / sr) as f32;
        let at = |raw: i16, steps: f32, top: i32| (i32::from(raw) + steps as i32).clamp(0, top) as usize;
        for slot in &s.part_lfo.slot[..usize::from(s.part_lfo.slots)] {
            let depth = self.plfo_depth[usize::from(slot.from)];
            let d = f32::from(depth) * w;
            let oscs = slot.osc_ratio.into_iter().enumerate().filter(|&(_, r)| r > 0.0);
            let filters = slot
                .flt_ratio
                .into_iter()
                .enumerate()
                .filter(|&(f, r)| s.flt[f].kind != 0 && r > 0.0);
            match slot.dest {
                79 => {
                    let steps = part_lfo_pan_steps(depth) * w + if w >= 0.0 { 0.5 } else { -0.5 };
                    self.set_pan((steps as i32).clamp(-64, 64));
                }
                80 => {
                    let steps = (d * (415.0 / 128.0)) as i32;
                    for k in 0..6 {
                        self.set_lfo_speed(k, i32::from(self.raw_lfo_speed[k]) + steps, sr);
                    }
                }
                81 => oscs.take_while(|&(o, _)| o < 2).for_each(|(o, r)| {
                    self.fm[o] = t.fm_idx[at(self.fm_raw[o].into(), d * 2.0 * r, 255)];
                }),
                82 => oscs.take_while(|&(o, _)| o < 2).for_each(|(o, r)| {
                    self.ring[o] = t.ring_mix[at(self.raw_ring[o], d * 2.0 * r, 255)];
                }),
                83 => oscs.filter(|&(o, _)| s.plan.sounds(o)).for_each(|(o, r)| {
                    self.osc[o] = t.osc_level[at(self.raw_osc[o], d * 4.0 * r, 511)];
                }),
                84 => self.set_noise_tone(at(self.raw_noise_tone, d, 127), sr),
                85 => self.noise_amp = t.noise_level[at(self.raw_noise, d * 4.0, 511)] * s.noise_gain,
                86 if s.plan.folder => {
                    self.fold.tex = fold_texture(at(self.raw_texture, d * 2.0, 255));
                }
                87 => filters.for_each(|(f, r)| {
                    self.cut[f] = t.cut_semi[at(self.raw_cut[f], d * 8.0 * r, 1023)] + s.filter_cutoff_offset;
                }),
                88 => filters.for_each(|(f, r)| {
                    let res = at(self.raw_res[f], d * 2.0 * r, 255) as f32;
                    self.res[f] = if s.filter_res_scale != 1.0 {
                        (res * s.filter_res_scale).clamp(0.0, 255.0)
                    } else {
                        res
                    };
                }),
                _ => {}
            }
        }
    }
}

/// The part LFO's value (-1..1, its envelope applied) at `phase` cycles and `t` seconds.
fn part_lfo_value(lfo: &PartLfo, phase: f64, t: f32, seed: u32) -> f32 {
    const FLOOR_DB: f32 = -26.0;
    let fade = |u: f32| exp2s(FLOOR_DB * u * (1.0 / 6.0206));
    if t < lfo.delay {
        return 0.0;
    }
    let u = t - lfo.delay;
    let past = u - lfo.fade_in - lfo.hold; // the hold
    let env = if u < lfo.fade_in {
        fade(1.0 - u / lfo.fade_in)
    } else if lfo.hold < 0.0 || u - lfo.fade_in < lfo.hold {
        1.0
    } else if past < lfo.fade_out {
        fade(past / lfo.fade_out)
    } else {
        return 0.0;
    };
    let cycle = (if phase >= 0.0 { phase } else { phase - 1.0 }) as i64;
    let p = (phase - cycle as f64) as f32;
    let triangle = match p {
        p if p < 0.25 => 4.0 * p,
        p if p < 0.75 => 2.0 - 4.0 * p,
        p => 4.0 * p - 4.0,
    };
    let w = match lfo.wave {
        0 => triangle,
        1 if p < 0.5 => 2.0 * p,
        1 => 2.0 - 2.0 * p,
        2 => p,
        3 => -p,
        4..=8 => {
            const DUTY: [f32; 5] = [0.25, 1.0 / 3.0, 0.5, 2.0 / 3.0, 0.75];
            if p < DUTY[usize::from(lfo.wave) - 4] {
                1.0
            } else {
                -1.0
            }
        }
        9 => (2.0 * triangle).clamp(-1.0, 1.0),
        10 | 11 => {
            let mut h = (cycle as u32).wrapping_mul(0x9e37_79b1) ^ seed;
            h = (h ^ h >> 15).wrapping_mul(0x2c1b_3c6d);
            h = (h ^ h >> 12).wrapping_mul(0x297a_2d39);
            h ^= h >> 15;
            if lfo.wave == 11 && h & 1 != 0 {
                0.0
            } else {
                (h >> 8) as f32 * (2.0 / 16777216.0) - 1.0
            }
        }
        _ => {
            // the user's steps, with a slope up, down or both
            let n = usize::from(lfo.cycle.max(1));
            let x = p * n as f32;
            let k = (x as usize).min(n - 1);
            let at = |k: usize| {
                if lfo.step[k] >= 63 {
                    1.0
                } else {
                    f32::from(lfo.step[k]) * (1.0 / 64.0)
                }
            };
            let (a, b) = (at(k), at((k + 1) % n));
            let ramp = lfo.slope == 3 || (lfo.slope == 1 && b > a) || (lfo.slope == 2 && b < a);
            if ramp {
                a + (b - a) * (x - k as f32)
            } else {
                a
            }
        }
    };
    env * w
}
fn part_lfo_pan_steps(depth: u8) -> f32 {
    const KNOTS: [f32; 8] = [0.0, 34.0, 51.0, 57.0, 61.0, 62.0, 63.0, 63.0];
    let k = usize::from(depth >> 4).min(7);
    let next = KNOTS[(k + 1).min(7)];
    KNOTS[k] + (next - KNOTS[k]) * f32::from(depth & 15) * (1.0 / 16.0)
}

#[cfg(test)]
mod tests {
    extern crate alloc;
    use super::Core;
    use crate::compile::compile;
    use crate::patch::Patch;
    use crate::sound::{dest, ModelParams, Sound};
    use alloc::boxed::Box;
    use alloc::vec;
    use core::mem::MaybeUninit;

    #[test]
    fn prepare_rejects_non_finite_and_non_positive_sample_rates() {
        let mut mem = Box::new(MaybeUninit::<Core>::uninit());
        let core = Core::new_in(&mut mem);
        for bad in [0.0, -48_000.0, f64::NAN, f64::INFINITY, f64::NEG_INFINITY] {
            core.prepare(bad);
            assert_eq!(core.sample_rate(), 48_000.0, "bad rate={bad}");
        }
        core.prepare(44_100.0);
        assert_eq!(core.sample_rate(), 44_100.0);
    }

    #[test]
    fn compile_sanitizes_invalid_sample_rates() {
        let patch = Patch::parse(
            "vcore-patch/1 Osc1OscillatorOutLevel=400 Filter1FilterType=1 Filter1FilterCutoff=600 Filter1FilterResonance=100",
        )
        .unwrap();
        for bad in [0.0, -48_000.0, f64::NAN, f64::INFINITY, f64::NEG_INFINITY] {
            let mut s = Sound::default();
            compile(&mut s, &patch, bad, &ModelParams::default());
            assert!(s.loaded);
            assert!(s.pitch.iter().all(|x| x.is_finite()), "bad rate={bad}");
            assert!(s.rate_ratio.is_finite() && s.inv_sr_ln2.is_finite(), "bad rate={bad}");
            assert!(s.amp.la.is_finite() && s.amp.ld.is_finite() && s.amp.lr.is_finite());
        }
    }

    #[test]
    fn non_finite_setters_do_not_poison_audio() {
        let mut mem = Box::new(MaybeUninit::<Core>::uninit());
        let core = Core::new_in(&mut mem);
        core.prepare(48_000.0);
        let patch = Patch::parse(
            "vcore-patch/1 Osc1OscillatorOutLevel=400 Filter1FilterType=1 Filter1FilterCutoff=600 Filter1FilterResonance=80",
        )
        .unwrap();
        core.load(0, &patch, &ModelParams::default());
        core.set_gain(0, 1.0, 0.0);
        core.note_on(0, 0, 0, 60, 0.8);

        for bad in [f32::NAN, f32::INFINITY, f32::NEG_INFINITY] {
            core.set_gain(0, bad, 0.0);
            core.set_gain(0, 1.0, bad);
            core.set_volume(0, bad);
            core.set_voice_pressure(0, bad);
            core.set_pitch_bend(0, bad);
            core.set_controller(0, 1, bad);
            core.set_key_pressure(0, 60, bad);
            core.set_knob(0, 0, bad);
            core.set_panel(0, 6, bad);
            core.set_tempo(f64::from(bad));
            assert_eq!(core.tempo, 120.0);
        }
        core.set_tempo(f64::INFINITY);
        assert_eq!(core.tempo, 120.0);

        let mut left = [0.0f32; 256];
        let mut right = [0.0f32; 256];
        core.render_mix(&mut left, &mut right);
        let peak = left.iter().chain(&right).fold(0.0f32, |m, &x| {
            assert!(x.is_finite(), "non-finite sample after bad setters");
            m.max(x.abs())
        });
        assert!(peak > 1e-3, "expected audible output, got peak {peak}");
    }

    #[test]
    fn render_mix_handles_mismatched_zero_and_large_buffers() {
        let mut mem = Box::new(MaybeUninit::<Core>::uninit());
        let core = Core::new_in(&mut mem);
        core.prepare(48_000.0);
        let patch = Patch::parse("vcore-patch/1 Osc1OscillatorOutLevel=400").unwrap();
        core.load(0, &patch, &ModelParams::default());
        core.set_gain(0, 1.0, 0.0);
        core.note_on(0, 0, 0, 60, 0.8);

        // Zero frames
        core.render_mix(&mut [], &mut []);
        // Single frame
        let (mut l1, mut r1) = ([0.0f32; 1], [0.0f32; 1]);
        core.render_mix(&mut l1, &mut r1);
        assert!(l1[0].is_finite() && r1[0].is_finite());
        // Mismatched lengths (right shorter than left) must not panic
        let (mut l_long, mut r_short) = ([0.0f32; 128], [0.0f32; 32]);
        core.render_mix(&mut l_long, &mut r_short);
        assert!(l_long[32..].iter().all(|&x| x == 0.0));
        // Large block (4096 frames)
        let (mut l_big, mut r_big) = (vec![0.0f32; 4096], vec![0.0f32; 4096]);
        core.render_mix(&mut l_big, &mut r_big);
        assert!(l_big.iter().chain(&r_big).all(|x| x.is_finite()));
    }

    #[test]
    fn extreme_sample_rates_and_chorus_stay_finite() {
        let patch = Patch::parse(
            "vcore-patch/1 Osc1OscillatorOutLevel=380 Filter1FilterType=1 Filter1FilterCutoff=680 Filter1FilterResonance=140 AmplitudeEGSustainLevel=400",
        )
        .unwrap();
        let model = ModelParams {
            chorus_mix: 0.5,
            chorus_rate_hz: 0.62,
            chorus_depth_ms: 8.0,
            chorus_tone_hz: 5200.0,
            ..ModelParams::default()
        };
        for sr in [44_100.0, 48_000.0, 88_200.0, 96_000.0, 192_000.0] {
            let mut mem = Box::new(MaybeUninit::<Core>::uninit());
            let core = Core::new_in(&mut mem);
            core.prepare(sr);
            core.load(0, &patch, &model);
            core.set_gain(0, 1.0, 0.0);
            core.note_on(0, 0, 0, 48, 0.9);
            let mut left = vec![0.0f32; 1024];
            let mut right = vec![0.0f32; 1024];
            core.render_mix(&mut left, &mut right);
            let peak = left.iter().chain(&right).fold(0.0f32, |m, &x| {
                assert!(x.is_finite(), "non-finite sample at {sr} Hz");
                m.max(x.abs())
            });
            assert!(peak > 1e-3, "silent at {sr} Hz");
        }
    }

    #[test]
    fn model_filter_offsets_survive_live_destination_updates() {
        let patch = Patch::parse(
            "vcore-patch/1 Osc1OscillatorOutLevel=400 Filter1FilterType=1 Filter1FilterCutoff=600 Filter1FilterResonance=100 AmplitudeEGSustainLevel=511",
        )
        .unwrap();
        let model = ModelParams {
            filter_cutoff_offset_semis: -6.0,
            filter_res_scale: 1.5,
            ..ModelParams::default()
        };
        let render = |touch_live: bool| {
            let mut mem = Box::new(MaybeUninit::<Core>::uninit());
            let core = Core::new_in(&mut mem);
            core.prepare(48_000.0);
            core.load(0, &patch, &model);
            core.set_gain(0, 1.0, 0.0);
            if touch_live {
                // Setting cutoff to the exact same stored value activates the live destination path.
                core.set_destination(0, dest::CUTOFF, 600);
            }
            core.note_on(0, 0, 0, 48, 0.9);
            let mut left = vec![0.0f32; 512];
            let mut right = vec![0.0f32; 512];
            core.render_mix(&mut left, &mut right);
            left
        };
        let a = render(false);
        let b = render(true);
        let diff = a.iter().zip(&b).fold(0.0f32, |m, (&x, &y)| m.max((x - y).abs()));
        assert!(
            diff < 1e-6,
            "live destination update dropped model filter offsets (max diff {diff})"
        );
    }

    #[test]
    fn low_sample_rate_filters_stay_stable_and_bounded() {
        for sr in [8_000.0, 22_050.0] {
            for ft in 1..=10 {
                let text = alloc::format!(
                    "vcore-patch/1 Osc1OscillatorOutLevel=511 Filter1FilterType={ft} Filter1FilterCutoff=600 Filter1FilterResonance=255 Filter2FilterType={ft} Filter2FilterCutoff=600 Filter2FilterResonance=255 AmplitudeEGSustainLevel=511"
                );
                let patch = Patch::parse(&text).unwrap();
                let mut mem = Box::new(MaybeUninit::<Core>::uninit());
                let core = Core::new_in(&mut mem);
                core.prepare(sr);
                core.load(0, &patch, &ModelParams::default());
                core.set_gain(0, 1.0, 0.0);
                core.note_on(0, 0, 0, 60, 1.0);
                let (mut left, mut right) = ([0.0f32; 128], [0.0f32; 128]);
                let mut peak = 0.0f32;
                for b in 0..80 {
                    let cut = if b & 1 == 0 { 1023 } else { 0 };
                    let res = if b & 2 == 0 { 255 } else { 0 };
                    core.set_destination(0, dest::CUTOFF, cut);
                    core.set_destination(0, dest::RESO, res);
                    core.set_destination(0, dest::CUTOFF2, cut);
                    core.set_destination(0, dest::RESO2, res);
                    left.fill(0.0);
                    right.fill(0.0);
                    core.render_mix(&mut left, &mut right);
                    for &x in left.iter().chain(&right) {
                        assert!(x.is_finite(), "non-finite sample at sr={sr} ft={ft} block={b}");
                        peak = peak.max(x.abs());
                    }
                }
                assert!(
                    peak < 50.0,
                    "filter unstable at sr={sr} ft={ft}: single-voice peak={peak}"
                );
            }
        }
    }

    #[test]
    fn extreme_sample_rates_are_clamped_and_stay_finite() {
        let patch = Patch::parse(
            "vcore-patch/1 Osc1OscillatorOutLevel=400 Filter1FilterType=1 Filter1FilterCutoff=600 Filter1FilterResonance=120",
        )
        .unwrap();
        for (raw_sr, want_sr) in [(1e-6, 1.0), (1e12, 1e7)] {
            let mut mem = Box::new(MaybeUninit::<Core>::uninit());
            let core = Core::new_in(&mut mem);
            core.prepare(raw_sr);
            assert_eq!(core.sample_rate(), want_sr);
            core.load(0, &patch, &ModelParams::default());
            core.set_gain(0, 1.0, 0.0);
            core.set_destination(0, dest::AMP_RELEASE, 255);
            core.note_on(0, 0, 0, 60, 0.9);
            let (mut left, mut right) = ([0.0f32; 128], [0.0f32; 128]);
            core.render_mix(&mut left, &mut right);
            core.note_off(0);
            core.render_mix(&mut left, &mut right);
            assert!(
                left.iter().chain(&right).all(|x| x.is_finite()),
                "non-finite sample at clamped sr={want_sr}"
            );
        }
    }
}
