// SPDX-License-Identifier: AGPL-3.0-or-later
//! The audio thread: notes, controllers, selections and rendering around the core, and the voice budget. Nothing here allocates, locks
//! or waits.
use crate::budget::{victim, Candidate, Importance, Limits};
use crate::ffi::{self, Event, NoteEvent, Out, Outputs};
use crate::params::*;
use crate::shared::{Request, Shared, Slot, Staged, Traits, SLOTS};
use crate::sound;
use core::mem::MaybeUninit;
use core::sync::atomic::Ordering::*;
use oscairn_clap_sys::clap_sys::audio_buffer::clap_audio_buffer;
use oscairn_clap_sys::clap_sys::events::*;
use oscairn_clap_sys::clap_sys::process::*;
use oscairn_clap_sys::{oscairn_voice_budget_importance, oscairn_voice_budget_note};
use va_core::engine::{Core, MAX_VOICES};

const _: () = assert!(MAX_VOICES <= 64, "the active notes are one 64-bit mask");

/// A note's place in the pool; the core's voice slot of the same index sounds it.
#[derive(Clone, Copy, Default)]
struct Note {
    active: bool,
    /// Its key is down; or its key is up and a pedal holds it.
    held: bool,
    pedaled: bool,
    slot: usize,
    id: i32,
    channel: i16,
    key: i16,
    /// A choked note fades out over `choke` frames (0: it is not), `choke_left` to go; `choking`: the core was told.
    choke: u32,
    choke_left: u32,
    choking: bool,
    /// Its note-on's serial, and its steady time (-1: unknown).
    serial: u64,
    started_at: i64,
}
impl Note {
    /// Whether a CLAP address matches it (-1: any).
    fn matches(&self, id: i32, channel: i16, key: i16) -> bool {
        (id < 0 || self.id == id) && (channel < 0 || self.channel == channel) && (key < 0 || self.key == key)
    }
}

/// The device's caps on engine voices, from the environment (none: 0).
#[derive(Clone, Copy, Default)]
pub struct Caps {
    pub voices: u32,
    pub per_sound: u32,
}

pub struct Audio {
    core: Box<MaybeUninit<Core>>,
    notes: [Note; MAX_VOICES],
    serial: u64,
    /// The active notes, a bit each, and each slot's.
    live: u64,
    live_in: [u64; SLOTS],
    /// Each channel's slot, and whether its sustain pedal is down.
    pub selected: [usize; 16],
    sustain: [bool; 16],
    /// The slots a `choke_retiring` is fading out.
    fading: [bool; SLOTS],
    /// Each slot's entry of its `Staged`, and its level and pan.
    fronts: [usize; SLOTS],
    gain: [(f32, f32); SLOTS],
    /// The core's `changes` when each slot last looked at its notes.
    seen: [u32; SLOTS],
    /// Notes a snapshot load ended: their NOTE_ENDs go out at the next block's start.
    owed: [(i32, i16, i16); MAX_VOICES],
    owed_count: usize,
    pub limits: Limits,
    importance: Importance,
    caps: Caps,
    /// 3 ms.
    choke_frames: u32,
    rate: f64,
    /// During a block: its output events, the ring-out buffer, draft-5 context output buffers, the slots whose outputs are set.
    out: Option<Out>,
    pub ring: Option<[*mut f32; 4]>,
    pub context_outputs: (*const clap_audio_buffer, usize),
    outputs: Outputs,
    placed: u32,
    /// Each placed slot's two channels.
    buses: [[*mut f32; 2]; SLOTS],
    /// The frame of the block an event falls on; after it, the block's length.
    time: u32,
    /// The block's first frame (-1: unknown).
    steady_time: i64,
}

/// The places a mask names.
struct Bits(u64);
impl Iterator for Bits {
    type Item = usize;
    fn next(&mut self) -> Option<usize> {
        let i = self.0.trailing_zeros() as usize;
        self.0 &= self.0.wrapping_sub(1);
        (i < 64).then_some(i)
    }
}
/// The tighter of two limits; 0: none.
fn tighter(a: u32, b: u32) -> u32 {
    if a != 0 && (b == 0 || a < b) {
        a
    } else {
        b
    }
}

/// Every note but one as the budget's order sees it: one candidate a note, whatever engine voices it runs.
struct Described {
    pool: [Option<Candidate>; MAX_VOICES],
    width: [u32; MAX_VOICES],
}
impl Described {
    /// The notes kept (not fading out), of one sound or all; and their engine voices.
    fn keeping(&self, id: Option<u32>) -> (u32, u32) {
        let notes = self
            .pool
            .iter()
            .zip(&self.width)
            .filter_map(|(c, w)| Some((c.as_ref()?, w)));
        let kept = notes.filter(|(c, _)| !c.ending && id.is_none_or(|id| c.context == id));
        kept.fold((0, 0), |(n, engine), (_, w)| (n + 1, engine + w))
    }
}

impl Audio {
    pub fn new(caps: Caps) -> Audio {
        let mut core = Box::new_uninit();
        Core::new_in(&mut core);
        Audio {
            core,
            notes: [Note::default(); MAX_VOICES],
            serial: 0,
            live: 0,
            live_in: [0; SLOTS],
            selected: [0; 16],
            sustain: [false; 16],
            fading: [false; SLOTS],
            fronts: [Staged::FRONT; SLOTS],
            gain: [(0.0, 0.0); SLOTS],
            seen: [0; SLOTS],
            owed: [(0, 0, 0); MAX_VOICES],
            owed_count: 0,
            limits: Limits::default(),
            importance: Importance::default(),
            caps,
            choke_frames: 144,
            rate: 48000.0,
            out: None,
            ring: None,
            context_outputs: (core::ptr::null(), 0),
            outputs: Outputs::default(),
            placed: 0,
            buses: [[core::ptr::null_mut(); 2]; SLOTS],
            time: 0,
            steady_time: -1,
        }
    }
    fn core(&mut self) -> &mut Core {
        // SAFETY: `new` initialized it
        unsafe { self.core.assume_init_mut() }
    }
    fn core_ref(&self) -> &Core {
        // SAFETY: `new` initialized it
        unsafe { self.core.assume_init_ref() }
    }

    /// While not processing: the engine at `rate`, without sounds; what was staged is dropped.
    pub fn prepare(&mut self, rate: f64) {
        let rate = if rate.is_finite() && rate > 0.0 { rate } else { 48000.0 };
        self.core().prepare(rate);
        self.fronts = [Staged::FRONT; SLOTS];
        self.rate = rate;
        self.choke_frames = ((rate * 0.003 + 0.5) as u32).max(1);
    }

    /// Takes what the main thread staged since the last call: before a note starts, an event acts on a sound or anything renders.
    fn sync(&mut self, s: &Shared) {
        for (i, slot) in s.slots.iter().enumerate() {
            // SAFETY: `new` initialized it
            let core = unsafe { self.core.assume_init_mut() };
            if let Some(e) = slot.staged.take(&mut self.fronts[i]) {
                core.install(i, &e.sound);
                self.gain[i] = (e.level, e.pan);
                core.set_gain(i, e.level, e.pan);
            }
            slot.staged.take_model(core, i);
        }
    }

    // ---- notes ----------------------------------------------------------------------------------

    fn end_note(&self, id: i32, port: i16, channel: i16, key: i16) {
        if let Some(out) = &self.out {
            out.note_end(self.time, id, port, channel, key);
        }
    }
    /// The notes that are so now.
    fn find(&self, is: impl Fn(&Note) -> bool) -> Bits {
        Bits(
            Bits(self.live)
                .filter(|&i| is(&self.notes[i]))
                .fold(0, |m, i| m | 1 << i),
        )
    }
    /// A note's end, however it comes: released out, choked, given up or reset.
    fn finish(&mut self, s: &Shared, i: usize) {
        self.core().kill(i);
        let n = &mut self.notes[i];
        (n.active, n.choking) = (false, false);
        let n = *n;
        self.live &= !(1 << i);
        self.live_in[n.slot] &= !(1 << i);
        self.end_note(n.id, 0, n.channel, n.key);
        let slot = &s.slots[n.slot];
        if slot.notes.fetch_sub(1, Relaxed) == 1 {
            self.fading[n.slot] = false;
        }
        slot.users.fetch_sub(1, Release); // the last touch of the slot
    }
    /// Every note ends at once; controllers are at rest.
    fn finish_all(&mut self, s: &Shared) {
        self.core().reset();
        Bits(self.live).for_each(|i| self.finish(s, i));
        self.sustain = [false; 16];
    }
    /// CLAP reset: immediate, and the next block says nothing about the notes that sounded.
    pub fn silence(&mut self, s: &Shared) {
        self.sync(s);
        self.owed_count = 0;
        self.finish_all(s);
    }
    /// A snapshot load: sound stops at once, and each note still gets its NOTE_END at the start of the next block (there are no output
    /// events now).
    pub fn end_owed(&mut self, s: &Shared) {
        self.sync(s);
        for i in Bits(self.live) {
            let n = &self.notes[i];
            if let Some(owed) = self.owed.get_mut(self.owed_count) {
                *owed = (n.id, n.channel, n.key);
                self.owed_count += 1;
            }
        }
        self.finish_all(s);
    }

    fn note_on(&mut self, s: &Shared, n: &NoteEvent) {
        let velocity = if n.velocity.is_finite() {
            n.velocity.clamp(0.0, 1.0)
        } else {
            0.0
        };
        let channel = usize::try_from(n.channel).ok().filter(|&c| c < 16);
        let slot = channel
            .filter(|_| n.port == 0 && (0..=127).contains(&n.key))
            .map(|c| self.selected[c]);
        let slot = slot.filter(|&slot| s.slots[slot].traits().key_sounds(n.key, velocity));
        // a note that starts no voice still ends (the host holds a slot for it until then), with the fields it came with
        let Some(slot) = slot else {
            return self.end_note(n.id, n.port, n.channel, n.key);
        };
        let i = (!self.live).trailing_zeros() as usize;
        let i = if i < MAX_VOICES { i } else { self.cut(s, slot) };
        self.serial += 1;
        self.notes[i] = Note {
            active: true,
            held: true,
            slot,
            id: n.id,
            channel: n.channel,
            key: n.key,
            serial: self.serial,
            started_at: if self.steady_time < 0 {
                -1
            } else {
                self.steady_time + i64::from(self.time)
            },
            ..Note::default()
        };
        s.slots[slot].users.fetch_add(1, Relaxed);
        s.slots[slot].notes.fetch_add(1, Relaxed);
        self.live |= 1 << i;
        self.live_in[slot] |= 1 << i;
        self.make_room(s, slot, i);
        self.sync(s);
        self.core()
            .note_on(i, slot, n.channel.into(), n.key.into(), velocity as f32);
    }
    /// The pool is full: a note is cut and its place free. One already fading out goes first (the furthest gone), then the order's for a
    /// new note without the host's limits, then the oldest.
    fn cut(&mut self, s: &Shared, incoming: usize) -> usize {
        let fading = self
            .notes
            .iter()
            .enumerate()
            .filter(|(_, n)| n.choke != 0)
            .min_by_key(|(_, n)| n.choke_left);
        let i = fading.map(|(i, _)| i).unwrap_or_else(|| {
            let mut pool = [None; MAX_VOICES];
            for (i, c) in pool.iter_mut().enumerate() {
                let n = &self.notes[i];
                *c = Some(Candidate {
                    mono: s.slots[n.slot].traits().mono(),
                    loudness: self.core_ref().voice(i).level.into(),
                    weight: 1.0,
                    ..self.candidate(s, i)
                });
            }
            let oldest = || (0..MAX_VOICES).min_by_key(|&i| self.notes[i].serial).unwrap_or(0);
            let id = s.slots[incoming].id.load(Relaxed);
            victim(&pool, &Limits::default(), Some(id), None).unwrap_or_else(oldest)
        });
        self.finish(s, i);
        i
    }
    fn release(&mut self, i: usize) {
        self.notes[i].pedaled = false;
        self.core().note_off(i);
    }
    /// The key of a note comes up: it is released, or the sustain pedal holds it.
    fn key_up(&mut self, i: usize, pedal: bool) {
        self.notes[i].held = false;
        if pedal && self.sustain[self.notes[i].channel as usize] {
            self.notes[i].pedaled = true;
        } else {
            self.release(i);
        }
    }
    fn note_off(&mut self, n: &NoteEvent) {
        if n.port > 0 {
            return;
        }
        for i in self.find(|x| x.held && x.matches(n.id, n.channel, n.key)) {
            self.key_up(i, n.key >= 0);
        }
        if n.key < 0 {
            // an emergency wildcard release also releases the notes a pedal holds
            self.find(|x| x.matches(n.id, n.channel, n.key))
                .for_each(|i| self.release(i));
        }
    }
    fn choke(&mut self, n: &NoteEvent) {
        if n.port <= 0 {
            self.find(|x| x.matches(n.id, n.channel, n.key))
                .for_each(|i| self.fade_out(i));
            if n.key < 0 {
                self.find(|x| x.matches(n.id, n.channel, n.key))
                    .for_each(|i| self.release(i));
            }
        }
    }
    /// A note fades out over the choke time, then ends.
    fn fade_out(&mut self, i: usize) {
        let frames = self.choke_frames;
        let n = &mut self.notes[i];
        n.held = false;
        if n.choke == 0 {
            (n.choke, n.choke_left) = (frames, frames);
        }
    }

    // ---- expressions and MIDI -------------------------------------------------------------------

    fn expression(&mut self, e: &clap_event_note_expression) {
        if e.port_index > 0 || !e.value.is_finite() {
            return;
        }
        match e.expression_id {
            // for the whole channel: its aftertouch, box source 2; for a note or a key: polyphonic aftertouch
            CLAP_NOTE_EXPRESSION_PRESSURE if e.note_id < 0 && e.key < 0 => {
                if let Ok(channel @ 0..=15) = usize::try_from(e.channel) {
                    self.core().set_controller(channel, 2, e.value as f32);
                }
            }
            CLAP_NOTE_EXPRESSION_PRESSURE => {
                let notes = self.find(|x| x.matches(e.note_id, e.channel, e.key));
                notes.for_each(|i| self.core().set_voice_pressure(i, e.value as f32));
            }
            CLAP_NOTE_EXPRESSION_VOLUME => {
                let gain = e.value.clamp(0.0, 4.0) as f32;
                let notes = self.find(|x| x.matches(e.note_id, e.channel, e.key));
                notes.for_each(|i| self.core().set_volume(i, gain));
            }
            _ => {}
        }
    }
    /// The MIDI controllers the controller boxes take (docs/parameters.md) have the reference's default numbers, of those a host passes to a
    /// plugin (the ribbon, the switches and the knobs are parameters).
    fn midi(&mut self, s: &Shared, [status, a, b]: [u8; 3]) {
        let ch = usize::from(status & 15);
        let channel = ch as i16;
        let seven_bit = |x: u8| f32::from(x & 127) / 127.0;
        let all = NoteEvent {
            id: -1,
            port: 0,
            channel,
            key: -1,
            velocity: 0.0,
        };
        match (status & 0xf0, a) {
            (0x90 | 0x80, 128..) => {}
            (0x90, _) if b & 127 != 0 => self.note_on(
                s,
                &NoteEvent {
                    key: a.into(),
                    velocity: f64::from(b & 127) / 127.0,
                    ..all
                },
            ),
            (0x90 | 0x80, _) => {
                // raw MIDI has no note ids: the oldest note held on the key
                let held = self.find(|x| x.held && x.matches(-1, channel, a.into()));
                if let Some(oldest) = held.min_by_key(|&i| self.notes[i].serial) {
                    self.key_up(oldest, true);
                }
            }
            (0xe0, _) => {
                // 14 bits, centre 8192; full up is exactly +1
                let x = (i32::from(b & 127) << 7 | i32::from(a & 127)) - 8192;
                self.core()
                    .set_pitch_bend(ch, x as f32 / if x > 0 { 8191.0 } else { 8192.0 });
            }
            (0xd0, _) => self.core().set_controller(ch, 2, seven_bit(a)),
            (0xa0, _) => self
                .core()
                .set_key_pressure(channel.into(), (a & 127).into(), seven_bit(b)),
            (0xb0, 1) => self.core().set_controller(ch, 1, seven_bit(b)),
            (0xb0, 2) => self.core().set_controller(ch, 7, seven_bit(b)), // breath
            (0xb0, 11) => self.core().set_controller(ch, 3, seven_bit(b)), // foot controller 1
            (0xb0, 64) => {
                self.sustain[ch] = b >= 64;
                if b < 64 {
                    for i in self.find(|x| !x.held && x.channel == channel) {
                        self.release(i);
                    }
                }
            }
            (0xb0, 120) => self.choke(&all),
            (0xb0, 121) => self.core().reset_controllers(ch),
            (0xb0, 123) => self.note_off(&all),
            _ => {}
        }
    }

    // ---- parameters and selections --------------------------------------------------------------

    /// The slots a parameter event for a channel (-1: all) acts on, a bit each.
    fn targets(&self, channel: i16) -> u64 {
        match usize::try_from(channel).ok().and_then(|c| self.selected.get(c)) {
            Some(&slot) => 1 << slot,
            None => self.selected.iter().fold(0, |m, &slot| m | 1 << slot),
        }
    }
    pub fn param_value(&mut self, s: &Shared, e: &clap_event_param_value) {
        let id = e.param_id as usize;
        // (the model is read-only: `oscairn.item-choice` sets it)
        if id >= COUNT || id == MODEL || !e.value.is_finite() {
            return;
        }
        let x = sound::clamp(id, e.value);
        for slot in Bits(self.targets(e.channel)) {
            s.slots[slot].values.set(id, x);
            self.sync(s); // (a sound staged before this event does not undo it)
            self.set(slot, id, x);
            if slot == self.selected[0] {
                s.values.set(id, x);
            }
        }
    }
    fn set(&mut self, slot: usize, id: usize, x: f32) {
        if let Some(d) = PARAMS[id].dest {
            return self.core().set_destination(slot, d, x.round() as i32);
        }
        match id {
            KNOB1..RIBBON => self.core().set_knob(slot, id - KNOB1, x),
            RIBBON => self.core().set_panel(slot, 6, x),
            SWITCH1 => self.core().set_panel(slot, 16, x),
            SWITCH2 => self.core().set_panel(slot, 17, x),
            FOOT2 => self.core().set_panel(slot, 4, x),
            FOOT_SWITCH => self.core().set_panel(slot, 5, x),
            PART_CUTOFF..=PART_RELEASE => {
                if let Some(raw) = PARAMS[id].raw {
                    self.core().set_part_offset(slot, raw, x as i32 + PARAMS[id].raw_zero);
                }
            }
            MOTION1..=MOTION4 => self.core().set_panel(slot, 18 + id - MOTION1, x),
            FOLLOWER1..=FOLLOWER16 => self.core().set_panel(slot, 22 + id - FOLLOWER1, x),
            LEVEL | PAN => {
                let gain = &mut self.gain[slot];
                *(if id == LEVEL { &mut gain.0 } else { &mut gain.1 }) = x;
                let (level, pan) = *gain;
                self.core().set_gain(slot, level, pan);
            }
            _ => {}
        }
    }
    /// A destination's modulation, in raw steps, for a whole sound; not saved, not shown as its value.
    pub fn param_mod(&mut self, s: &Shared, e: &clap_event_param_mod) {
        let dest = PARAMS.get(e.param_id as usize).and_then(|p| p.dest);
        let Some(dest) = dest.filter(|_| e.amount.is_finite() && e.note_id < 0 && e.key < 0) else {
            return;
        };
        self.sync(s);
        for slot in Bits(self.targets(e.channel)) {
            self.core().modulate_destination(slot, dest, e.amount as f32);
        }
    }

    /// Carries out what the main thread asked for. Also with rendering excluded, before a snapshot is saved or loaded.
    pub fn take_requests(&mut self, s: &Shared) {
        while let Some(request) = s.next_request() {
            match request {
                Request::ChokeRetiring => {
                    for i in self.find(|x| !s.slots[x.slot].is_selected()) {
                        self.fading[self.notes[i].slot] = true;
                        self.fade_out(i);
                    }
                }
                Request::Select { slot, channel } => {
                    let next = &s.slots[slot];
                    for ch in channel.map_or(0..16, |c| c..c + 1) {
                        let old = core::mem::replace(&mut self.selected[ch], slot);
                        if old != slot {
                            next.users.fetch_add(1, Relaxed);
                            next.channels.fetch_or(1 << ch, Relaxed);
                            s.slots[old].channels.fetch_and(!(1 << ch), Relaxed);
                            s.slots[old].users.fetch_sub(1, Release);
                        }
                    }
                    if channel.is_none() {
                        self.show(s, slot);
                    }
                    next.users.fetch_sub(1, Release); // the queued request's pin
                }
            }
            s.done();
        }
    }
    /// The parameters show this slot's values; the host is told of each that differs.
    fn show(&self, s: &Shared, slot: usize) {
        s.shown.store(slot as u32, Relaxed);
        for id in 0..COUNT {
            let x = s.slots[slot].values.get(id);
            if x != s.values.get(id) {
                s.values.set(id, x);
                if let Some(out) = &self.out {
                    out.param_value(id as u32, x.into());
                }
            }
        }
    }

    // ---- the voice budget -----------------------------------------------------------------------
    // The host's limits count notes, the unit given up: a unison note's 2 or 4 engine voices never go apart. The sound's Polyphony Limit
    // and the device's caps count engine voices, and the sound's pool in the core holds them.

    fn soft_limit(&self, slot: &Slot) -> u32 {
        let polyphony = sound::clamp(POLYPHONY, slot.values.get(POLYPHONY).into()) as u32;
        let engine = tighter(self.caps.per_sound, polyphony);
        let own = self.limits.of(slot.id.load(Relaxed), slot.is_selected()).limit;
        tighter(own, (engine / slot.traits().width()).max(1))
    }
    fn traits(&self, s: &Shared, i: usize) -> Traits {
        s.slots[self.notes[i].slot].traits()
    }
    fn candidate(&self, s: &Shared, i: usize) -> Candidate {
        let (n, slot) = (&self.notes[i], &s.slots[self.notes[i].slot]);
        let age = self.steady_time + i64::from(self.time) - n.started_at;
        let known = self.steady_time >= 0 && n.started_at >= 0;
        let width = slot.traits().width();
        Candidate {
            context: slot.id.load(Relaxed),
            selected: slot.is_selected(),
            held: n.held,
            pedaled: n.pedaled,
            ending: n.choke != 0,
            mono: false,
            loudness: self.core_ref().output(i).into(),
            serial: n.serial,
            age_ms: if known { age as f64 * 1000.0 / self.rate } else { -1.0 },
            weight: width as f32,
        }
    }
    fn describe(&self, s: &Shared, except: Option<usize>) -> Described {
        let mut d = Described {
            pool: [None; MAX_VOICES],
            width: [0; MAX_VOICES],
        };
        for i in Bits(self.live).filter(|&i| Some(i) != except) {
            d.pool[i] = Some(self.candidate(s, i));
            d.width[i] = self.traits(s, i).width();
        }
        d
    }
    /// The next note of sound `only` (or any) to give up for a new one of sound `incoming`, or past a lowered limit: those the last
    /// importance report listed come first. It fades out; false: none may go.
    fn give_up(&mut self, d: &mut Described, incoming: Option<u32>, only: Option<u32>) -> bool {
        let listed = self.importance.next(&d.pool, &self.limits, only);
        let Some(i) = listed.or_else(|| victim(&d.pool, &self.limits, incoming, only)) else {
            return false;
        };
        self.fade_out(i);
        self.notes[i].choking = true;
        let frames = self.choke_frames;
        self.core().choke(i, frames);
        if let Some(c) = &mut d.pool[i] {
            c.ending = true;
        }
        true
    }
    /// Before a note starts in `slot` at place `i`: room within the limits and the device's cap (one under a single note's voices still lets
    /// that note sound), and for its engine voices in the sound's pool (the core then cuts the fading ones it needs). A mono sound's note
    /// takes its sounding voices over.
    fn make_room(&mut self, s: &Shared, slot: usize, i: usize) {
        let mut d = self.describe(s, Some(i));
        let slot = &s.slots[slot];
        let id = Some(slot.id.load(Relaxed));
        let (own, all, n) = (self.soft_limit(slot), self.limits.limit, slot.traits().width());
        while own != 0 && d.keeping(id).0 + 1 > own && self.give_up(&mut d, id, id) {}
        while !slot.traits().mono() && d.keeping(id).1 + n > MAX_VOICES as u32 && self.give_up(&mut d, id, id) {}
        while all != 0 && d.keeping(None).0 + 1 > all && self.give_up(&mut d, id, None) {}
        let device = self.caps.voices;
        while device != 0 && d.keeping(None).1 + n > device.max(n) && self.give_up(&mut d, id, None) {}
    }
    /// Whether every sound and the instance keep at most their limits; without describing every note.
    fn within_limits(&self, s: &Shared) -> bool {
        let (mut notes, mut all, mut engine, mut widest) = ([0u32; SLOTS], 0, 0, 1);
        for i in self.find(|x| x.choke == 0) {
            let width = self.traits(s, i).width();
            notes[self.notes[i].slot] += 1;
            all += 1;
            engine += width;
            widest = widest.max(width);
        }
        let device = self.caps.voices;
        if (self.limits.limit != 0 && all > self.limits.limit) || (device != 0 && engine > device.max(widest)) {
            return false;
        }
        s.slots.iter().zip(notes).all(|(slot, n)| {
            let own = if n == 0 { 0 } else { self.soft_limit(slot) };
            own == 0 || n <= own
        })
    }
    /// At a block's start: the notes past a limit the host lowered fade out.
    fn keep_within_limits(&mut self, s: &Shared) {
        if self.within_limits(s) {
            return;
        }
        let mut d = self.describe(s, None);
        for slot in s.slots.iter().filter(|slot| slot.users.load(Acquire) != 0) {
            let (own, id) = (self.soft_limit(slot), Some(slot.id.load(Relaxed)));
            while own != 0 && d.keeping(id).0 > own && self.give_up(&mut d, None, id) {}
        }
        let (all, device) = (self.limits.limit, self.caps.voices);
        while all != 0 && d.keeping(None).0 > all && self.give_up(&mut d, None, None) {}
        let kept = d.pool.iter().zip(d.width).filter(|(c, _)| c.is_some_and(|c| !c.ending));
        let widest = kept.map(|(_, w)| w).max().unwrap_or(1);
        while device != 0 && d.keeping(None).1 > device.max(widest) && self.give_up(&mut d, None, None) {}
    }
    /// The notes sounding, fading ones included.
    pub fn active_voices(&self) -> u32 {
        self.live.count_ones()
    }
    pub fn report_importance(&mut self, s: &Shared, out: &mut [oscairn_voice_budget_importance]) -> u32 {
        if self.live == 0 {
            self.importance.clear();
            return 0;
        }
        let d = self.describe(s, None);
        self.importance.list(&d.pool, &self.limits);
        self.importance.write(out)
    }
    /// Each note's voices (one) and its level; two notes of one address are one entry.
    pub fn report_notes(&self, out: &mut [oscairn_voice_budget_note]) -> u32 {
        let mut count = 0;
        for i in Bits(self.live) {
            let (n, loudness) = (&self.notes[i], self.core_ref().voice(i).level);
            let same = |e: &&mut oscairn_voice_budget_note| (e.note_id, e.channel, e.key) == (n.id, n.channel, n.key);
            if let Some(e) = out[..count].iter_mut().find(same) {
                e.voices += 1;
                e.loudness = e.loudness.max(loudness);
            } else if let Some(e) = out.get_mut(count) {
                let (note_id, channel, key) = (n.id, n.channel, n.key);
                *e = oscairn_voice_budget_note {
                    note_id,
                    port_index: 0,
                    channel,
                    key,
                    voices: 1,
                    loudness,
                };
                count += 1;
            }
        }
        count as u32
    }

    // ---- rendering ------------------------------------------------------------------------------
    // Each slot renders on its own, up to an event only when the event concerns it, so that one part's events never split another's control
    // steps: a sound sharing the instance plays as it would alone in an instance of its own.

    /// The slots an event acts on: those its channel selects or has notes of, or all.
    fn concerned(&self, channel: i16) -> u64 {
        let Some(&selected) = usize::try_from(channel).ok().and_then(|c| self.selected.get(c)) else {
            return (1 << SLOTS) - 1;
        };
        let notes = Bits(self.live).map(|i| &self.notes[i]).filter(|n| n.channel == channel);
        notes.fold(1 << selected, |m, n| m | 1 << n.slot)
    }
    /// The channels a slot plays into: its bus, or the ring-out buffer for a retiring sound's main output (one `choke_retiring` is fading
    /// takes the second pair).
    fn output_of(&self, s: &Shared, slot: usize) -> [*mut f32; 2] {
        let bus = sound::clamp(BUS, s.slots[slot].values.get(BUS).into()) as usize;
        match self.ring {
            Some([a, b, _, _]) if bus == 0 && !s.slots[slot].is_selected() && !self.fading[slot] => [a, b],
            Some([_, _, c, d]) if bus == 0 && !s.slots[slot].is_selected() => [c, d],
            _ => self.outputs.port(bus),
        }
    }
    /// A slot from frame `from` to `to`: its notes' chokes begin in the core, it renders, and the notes that are done end.
    // The engine's step loop is inlined here: with the rest of a step's code (`control` in va-core's kernel.rs, docs/cost.md).
    #[inline(never)]
    #[cfg_attr(target_os = "linux", link_section = ".text.hot.va")]
    fn render(&mut self, s: &Shared, slot: usize, from: u32, to: u32) {
        let mine = self.live_in[slot];
        if to <= from || mine == 0 {
            return;
        }
        if self.placed >> slot & 1 == 0 {
            self.placed |= 1 << slot;
            self.buses[slot] = self.output_of(s, slot);
        }
        let mut fading = false;
        for i in self.find(|x| x.slot == slot && x.choke != 0) {
            fading = true;
            if !core::mem::replace(&mut self.notes[i].choking, true) {
                let left = self.notes[i].choke_left.max(1);
                self.core().choke(i, left);
            }
        }
        self.sync(s);
        let (bus, from_frame) = (self.buses[slot], from as usize);
        self.core().render((to - from) as usize, 1 << slot, |_, at, l, r| {
            ffi::add(bus, from_frame + at, [l, r])
        });
        let changes = self.core_ref().changes();
        if !fading && changes == self.seen[slot] {
            return; // every note of it still sounds, none counts down
        }
        self.seen[slot] = changes;
        let time = core::mem::replace(&mut self.time, to - 1);
        for i in Bits(mine) {
            let sounding = self.core_ref().voice(i).sounding;
            let n = &mut self.notes[i];
            n.choke_left = n.choke_left.saturating_sub(to - from);
            if n.active && (!sounding || (n.choke != 0 && n.choke_left == 0)) {
                self.finish(s, i);
            }
        }
        self.time = time;
    }

    /// Nothing sounds, no NOTE_END is owed and nothing is queued.
    fn idle(&self, s: &Shared) -> bool {
        self.live == 0 && self.owed_count == 0 && !s.has_requests()
    }

    pub fn process(&mut self, s: &Shared, pr: &clap_process) -> clap_process_status {
        let frames = pr.frames_count;
        let context_outputs = core::mem::replace(&mut self.context_outputs, (core::ptr::null(), 0));
        let Some(outputs) = Outputs::new(pr, context_outputs) else {
            self.ring = None;
            return CLAP_PROCESS_ERROR;
        };
        self.outputs = outputs;
        self.placed = 0;
        if let Some(bpm) = ffi::tempo(pr) {
            self.core().set_tempo(bpm);
        }
        (self.time, self.steady_time) = (0, pr.steady_time);
        let events = ffi::Events::new(pr.in_events);
        let status = if events.is_empty() && self.idle(s) {
            CLAP_PROCESS_SLEEP
        } else {
            self.out = Out::new(pr);
            self.block(s, frames, events)
        };
        // after the block the time is its end: the ages the importance report gives are the next block's start
        (self.out, self.ring, self.time) = (None, None, frames);
        status
    }
    fn block(&mut self, s: &Shared, frames: u32, events: ffi::Events) -> clap_process_status {
        self.take_requests(s);
        for k in 0..core::mem::take(&mut self.owed_count) {
            let (id, channel, key) = self.owed[k];
            self.end_note(id, 0, channel, key);
        }
        if self.selected[0] as u32 != s.shown.load(Relaxed) {
            self.show(s, self.selected[0]); // channel 0 was given another sound
        }
        self.keep_within_limits(s);
        let mut done = [0; SLOTS];
        for (time, event) in events {
            let at = time.min(frames);
            for slot in Bits(event.channel().map_or(0, |ch| self.concerned(ch))) {
                self.render(s, slot, done[slot], at);
                done[slot] = done[slot].max(at);
            }
            self.time = at;
            match event {
                Event::NoteOn(n) => self.note_on(s, &n),
                Event::NoteOff(n) => self.note_off(&n),
                Event::NoteChoke(n) => self.choke(&n),
                Event::Expression(e) => self.expression(e),
                Event::Value(e) => self.param_value(s, e),
                Event::Mod(e) => self.param_mod(s, e),
                Event::Midi(data) => self.midi(s, data),
                Event::Other => {}
            }
        }
        for slot in 0..SLOTS {
            if self.live_in[slot] != 0 {
                self.render(s, slot, done[slot], frames);
            }
        }
        // Asleep once a block rendered nothing (its output is zeros) and nothing is left that moves: the host wakes the plugin at the next
        // event and after an accepted select or choke_retiring; a state load asks for the work it leaves.
        if self.placed != 0 || !self.idle(s) {
            CLAP_PROCESS_CONTINUE
        } else {
            CLAP_PROCESS_SLEEP
        }
    }
}
