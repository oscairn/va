// SPDX-License-Identifier: AGPL-3.0-or-later
//! What the main thread and the audio thread share: the sound slots, the queue of selections and the sounds on their way to the core.
//! Atomics, and buffers that one thread at a time owns: no lock.
use crate::params::{COUNT, MONO, PARAMS};
use crate::sound::Sound;
use core::cell::UnsafeCell;
use core::sync::atomic::{AtomicBool, AtomicU32, AtomicU64, Ordering::*};
use va_core::compile::compile;
use va_core::engine::{Core, MAX_SOUNDS};
use va_core::params::id as raw;
use va_core::patch::{estimate_cost, Patch};
use va_core::sound::ModelParams;

/// Sound slots (0 is the default sound), and stereo output ports: main, then a sound bus for each.
pub const SLOTS: usize = MAX_SOUNDS;
pub const PORTS: usize = SLOTS + 1;
const SELECTIONS: u32 = 32;
/// The queue's entry for `choke_retiring`.
const CHOKE: u32 = u32::MAX;

/// Microseconds an instruction of the core takes on the device (Cortex-A53: 8 held voices, thread CPU time 62.0 us a block against
/// callgrind's 54.9k instructions: 1.13 ns; with a margin; docs/cost.md).
const MICROS_PER_INSTRUCTION: f64 = 1.15e-3;

/// Numbers one thread writes while another reads them.
pub struct Values([AtomicU32; COUNT]);
impl Values {
    fn new() -> Values {
        Values(core::array::from_fn(|i| {
            AtomicU32::new((PARAMS[i].def as f32).to_bits())
        }))
    }
    pub fn get(&self, id: usize) -> f32 {
        f32::from_bits(self.0[id].load(Relaxed))
    }
    pub fn set(&self, id: usize, x: f32) {
        self.0[id].store(x.to_bits(), Relaxed);
    }
    pub fn all(&self) -> [f32; COUNT] {
        core::array::from_fn(|id| self.get(id))
    }
    pub fn set_all(&self, values: &[f32; COUNT]) {
        for (id, &x) in values.iter().enumerate() {
            self.set(id, x);
        }
    }
}

/// What the audio thread reads of a raw patch, in one word: the zone's and the part's key and velocity limits (7 bits each), then log2
/// of the unison voices (2 bits) and mono (1 bit).
#[derive(Clone, Copy)]
pub struct Traits(u64);
impl Traits {
    const UNISON: u32 = 56;
    const MONO: u32 = 58;
    fn of(q: &Patch) -> Traits {
        let limits = [
            raw::ZoneZoneNoteLimitLow,
            raw::ZoneZoneNoteLimitHigh,
            raw::PartNoteLimitLow,
            raw::PartNoteLimitHigh,
            raw::ZoneZoneVelocityLimitLow,
            raw::ZoneZoneVelocityLimitHigh,
            raw::PartVelocityLimitLow,
            raw::PartVelocityLimitHigh,
        ];
        let limits = limits
            .iter()
            .rev()
            .fold(0, |word, &p| word << 7 | q.get(p) as u64 & 127);
        let mono = u64::from(q.get(raw::PartMonoPolyMode) == 0);
        Traits(limits | u64::from(q.unison_voices().ilog2()) << Traits::UNISON | mono << Traits::MONO)
    }
    /// Whether a note sounds at all ([`Patch::key_sounds`]); velocity 0..1.
    pub fn key_sounds(self, key: i16, velocity: f64) -> bool {
        let within = |x: i64, k: u32| {
            let [lo, hi] = [k, k + 1].map(|k| (self.0 >> (7 * k) & 127) as i64);
            if lo <= hi {
                (lo..=hi).contains(&x)
            } else {
                x >= lo || x <= hi
            }
        };
        let (key, velocity) = (key.into(), (velocity * 127.0).round() as i64);
        within(key, 0) && within(key, 2) && within(velocity, 4) && within(velocity, 6)
    }
    /// The engine voices one note takes (its unison copies: 1, 2 or 4).
    pub fn width(self) -> u32 {
        1 << (self.0 >> Traits::UNISON & 3)
    }
    /// Its notes share one voice.
    pub fn mono(self) -> bool {
        self.0 >> Traits::MONO & 1 != 0
    }
}

/// A sound slot.
pub struct Slot {
    /// The main thread keeps a sound in it.
    pub prepared: AtomicBool,
    pub id: AtomicU32,
    /// Selected channels, queued selections and sounding notes, each one: at 0 the audio thread does not touch the slot.
    pub users: AtomicU32,
    /// The channels that select it, a bit each.
    pub channels: AtomicU32,
    pub notes: AtomicU32,
    /// Its parameters: the audio thread writes a selected sound's.
    pub values: Values,
    traits: AtomicU64,
    pub staged: Staged,
    /// One engine voice's cost, microseconds a block (an f64's bits).
    voice_micros: AtomicU64,
}
impl Slot {
    fn new() -> Slot {
        Slot {
            prepared: AtomicBool::new(false),
            id: AtomicU32::new(0),
            users: AtomicU32::new(0),
            channels: AtomicU32::new(0),
            notes: AtomicU32::new(0),
            values: Values::new(),
            traits: AtomicU64::new(Traits::of(&Patch::default()).0),
            staged: Staged::new(),
            voice_micros: AtomicU64::new(0),
        }
    }
    pub fn traits(&self) -> Traits {
        Traits(self.traits.load(Relaxed))
    }
    /// A note's estimated cost, microseconds a block (0 for a free slot).
    pub fn note_micros(&self) -> f64 {
        let used = self.prepared.load(Relaxed);
        if used {
            f64::from_bits(self.voice_micros.load(Relaxed)) * f64::from(self.traits().width())
        } else {
            0.0
        }
    }
    pub fn is_selected(&self) -> bool {
        self.channels.load(Relaxed) != 0
    }
    /// Main thread: the slot's sound is `sound` from the audio thread's next look on.
    pub fn stage(&self, sound: &Sound, back: &mut usize, rate: f64, max_frames: u32) {
        let raw = sound.current_raw();
        self.traits.store(Traits::of(&sound.raw).0, Relaxed);
        let plan = self.staged.publish(back, |e| {
            compile(&mut e.sound, &raw, rate, &sound.model_params());
            (e.level, e.pan) = (sound.values[crate::params::LEVEL], sound.values[crate::params::PAN]);
            e.sound.plan
        });
        let frames = if max_frames == 0 { 128 } else { max_frames };
        let micros = estimate_cost(&plan).voice_block * MICROS_PER_INSTRUCTION * f64::from(frames) / 128.0;
        self.voice_micros.store(micros.to_bits(), Relaxed);
    }
}

pub struct Entry {
    pub sound: va_core::sound::Sound,
    pub level: f32,
    pub pan: f32,
}

/// Compiled sounds from the main thread to the audio thread: a triple buffer (each thread owns one entry, `middle` is exchanged), and the
/// per-note model values, which change without a new sound. Heap-allocated so `Shared` and `Plugin` stay small on the stack (Windows has a
/// 1 MB default main-thread stack).
pub struct Staged {
    entries: Box<[UnsafeCell<Entry>; 3]>,
    middle: AtomicU32,
    /// `ModelParams`' high-pass coefficient (an f32's bits), polarity and [`Staged::MODEL_NEW`].
    model: AtomicU64,
}
// SAFETY: an entry is reached only by the thread that owns its index (`publish`, `take`)
unsafe impl Sync for Staged {}

/// Heap bytes held by all slots' [`Staged`] triple buffers.
pub const STAGED_BYTES: usize = SLOTS * size_of::<[UnsafeCell<Entry>; 3]>();

impl Staged {
    const NEW: u32 = 4;
    const INVERT: u64 = 1 << 32;
    const MODEL_NEW: u64 = 1 << 33;
    /// The entry each thread owns at first.
    pub const BACK: usize = 0;
    pub const FRONT: usize = 2;

    fn new() -> Staged {
        let mut entries = Box::<[UnsafeCell<Entry>; 3]>::new_uninit();
        let base = entries.as_mut_ptr().cast::<UnsafeCell<Entry>>();
        for i in 0..3 {
            // SAFETY: `i < 3` is within the boxed `[UnsafeCell<Entry>; 3]`, and we initialize every field in place.
            unsafe {
                let entry = (*base.add(i)).get();
                core::ptr::addr_of_mut!((*entry).sound).write(va_core::sound::Sound::default());
                core::ptr::addr_of_mut!((*entry).level).write(1.0);
                core::ptr::addr_of_mut!((*entry).pan).write(0.0);
            }
        }
        // SAFETY: all 3 entries are initialized.
        let entries = unsafe { entries.assume_init() };
        Staged {
            entries,
            middle: AtomicU32::new(1),
            model: AtomicU64::new(0),
        }
    }
    /// With neither thread in it: nothing is staged.
    pub fn reset(&self) {
        self.middle.store(1, Relaxed);
        self.model.store(0, Relaxed);
    }
    /// Main thread, `back` its entry: writes the next sound.
    fn publish<R>(&self, back: &mut usize, write: impl FnOnce(&mut Entry) -> R) -> R {
        // SAFETY: `back` is the main thread's own entry
        let r = write(unsafe { &mut *self.entries[*back].get() });
        self.model.store(0, Release); // (the new sound has its model)
        *back = (self.middle.swap(*back as u32 | Staged::NEW, AcqRel) & 3) as usize;
        r
    }
    /// Main thread: what a model changes for the notes begun from now on, no new sound.
    pub fn publish_model(&self, m: &ModelParams, rate: f64) {
        let invert = if m.output_invert { Staged::INVERT } else { 0 };
        let word = u64::from(m.high_pass_coefficient(rate).to_bits()) | invert | Staged::MODEL_NEW;
        self.model.store(word, Release);
    }
    /// Audio thread, `front` its entry: the sound published since the last call.
    pub fn take(&self, front: &mut usize) -> Option<&Entry> {
        if self.middle.load(Acquire) & Staged::NEW == 0 {
            return None;
        }
        *front = (self.middle.swap(*front as u32, AcqRel) & 3) as usize;
        // SAFETY: `front` is the audio thread's own entry; it takes no other before it is done with this one
        Some(unsafe { &*self.entries[*front].get() })
    }
    /// Audio thread: the model values published since the last call, into the core.
    pub fn take_model(&self, core: &mut Core, slot: usize) {
        if self.model.load(Acquire) & Staged::MODEL_NEW == 0 {
            return;
        }
        let word = self.model.fetch_and(!Staged::MODEL_NEW, AcqRel);
        if word & Staged::MODEL_NEW != 0 {
            core.set_model(slot, f32::from_bits(word as u32), word & Staged::INVERT != 0);
        }
    }
}

/// A queued request of the main thread, taken at the next block's start.
pub enum Request {
    /// A slot for a channel, or for all.
    Select { slot: usize, channel: Option<usize> },
    /// Every retiring sound's notes fade out.
    ChokeRetiring,
}

pub struct Shared {
    pub slots: [Slot; SLOTS],
    /// What `get_value` shows: the values of the sound on channel 0, whose slot is `shown`.
    pub values: Values,
    pub shown: AtomicU32,
    /// The output ports the host activated.
    pub ports: [AtomicBool; PORTS],
    queue: [AtomicU32; SELECTIONS as usize],
    head: AtomicU32,
    tail: AtomicU32,
}

impl Shared {
    pub fn new() -> Shared {
        let slots = core::array::from_fn(|_| Slot::new());
        slots[0].prepared.store(true, Relaxed);
        slots[0].users.store(16, Relaxed);
        slots[0].channels.store(0xffff, Relaxed);
        Shared {
            slots,
            values: Values::new(),
            shown: AtomicU32::new(0),
            ports: core::array::from_fn(|_| AtomicBool::new(false)),
            queue: core::array::from_fn(|_| AtomicU32::new(0)),
            head: AtomicU32::new(0),
            tail: AtomicU32::new(0),
        }
    }
    /// Main thread; false: the queue is full.
    fn request(&self, entry: u32, pin: Option<usize>) -> bool {
        let head = self.head.load(Relaxed);
        if head.wrapping_sub(self.tail.load(Acquire)) == SELECTIONS {
            return false;
        }
        if let Some(slot) = pin {
            self.slots[slot].users.fetch_add(1, Release); // (the audio thread reads the slot once it sees the pin)
        }
        self.queue[(head % SELECTIONS) as usize].store(entry, Relaxed);
        self.head.store(head.wrapping_add(1), Release);
        true
    }
    pub fn request_select(&self, slot: usize, channel: Option<usize>) -> bool {
        self.request((slot as u32) << 8 | channel.map_or(0xff, |c| c as u32), Some(slot))
    }
    pub fn request_choke(&self) -> bool {
        self.request(CHOKE, None)
    }
    pub fn has_requests(&self) -> bool {
        self.head.load(Acquire) != self.tail.load(Acquire)
    }
    /// Audio thread: the next request; [`Shared::done`] once it is carried out.
    pub fn next_request(&self) -> Option<Request> {
        let tail = self.tail.load(Relaxed);
        if tail == self.head.load(Acquire) {
            return None;
        }
        let entry = self.queue[(tail % SELECTIONS) as usize].load(Relaxed);
        Some(match entry {
            CHOKE => Request::ChokeRetiring,
            _ => Request::Select {
                slot: (entry >> 8) as usize,
                channel: Some((entry & 0xff) as usize).filter(|&c| c < 16),
            },
        })
    }
    pub fn done(&self) {
        self.tail.store(self.tail.load(Relaxed).wrapping_add(1), Release);
    }
}

const _: () = assert!(PARAMS[MONO].raw.is_some());
