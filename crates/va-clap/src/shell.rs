// SPDX-License-Identifier: AGPL-3.0-or-later
//! The instance, and the main thread's side of it: parameters, state, sound contexts, snapshots and models.
use crate::audio::{Audio, Caps};
use crate::ffi::{self, Item};
use crate::model::{self, Model};
use crate::params::*;
use crate::shared::{Shared, Slot, Staged, SLOTS};
use crate::sound::{self, quote, Reader, Sound};
use core::cell::UnsafeCell;
use core::sync::atomic::Ordering::*;
use oscairn_clap_sys::clap_sys::ext::log::*;
use oscairn_clap_sys::clap_sys::ext::state::clap_host_state;
use oscairn_clap_sys::clap_sys::host::clap_host;
use oscairn_clap_sys::clap_sys::id::CLAP_INVALID_ID;
use oscairn_clap_sys::oscairn_sound_parameter;
use std::ffi::CString;
use std::path::Path;
use va_core::patch::Patch;

/// The CLAP state: the default sound. A state 4 is from before the output bus.
const STATE: &[u8] = b"oscairn-va-state 5";
const STATE_4: &[u8] = b"oscairn-va-state 4";
const STATE_DIGITS: usize = 9;
/// The sound-contexts snapshot.
const SNAPSHOT: &[u8] = b"oscairn-va-contexts/5";
const SNAPSHOT_DIGITS: usize = 17;
/// The longest state read: eight sounds of every raw parameter, as text.
pub const MAX_STATE_BYTES: usize = 1 << 18;
const MAX_NAME_BYTES: usize = 63;

/// The main thread's part of a slot.
struct Prepared {
    name: Vec<u8>,
    raw: Patch,
    model: Option<sound::Chosen>,
    /// Its entry of the slot's `Staged`.
    back: usize,
}

struct Main {
    slots: [Prepared; SLOTS],
    /// Never reused.
    next_id: u32,
    models: Vec<Model>,
    rate: f64,
    max_frames: u32,
    log: *const clap_host_log,
    state: *const clap_host_state,
}

pub struct Plugin {
    host: *const clap_host,
    pub shared: Shared,
    main: UnsafeCell<Main>,
    audio: UnsafeCell<Audio>,
}
// SAFETY: `main` is reached only from CLAP's main-thread callbacks and `audio` only from its audio-thread ones, or from main-thread ones
// CLAP and the platform's extensions exclude from rendering (activate, the snapshot's save and load)
unsafe impl Sync for Plugin {}
// SAFETY: as above; the host's pointers are valid on any thread
unsafe impl Send for Plugin {}

/// A device's cap from the environment: a whole decimal number in 1..=`most`, else none (0).
fn env_cap(name: &str, most: u32) -> u32 {
    std::env::var(name)
        .ok()
        .and_then(|v| v.trim_start().parse().ok())
        .filter(|v| (1..=most).contains(v))
        .unwrap_or(0)
}

impl Plugin {
    pub fn new(host: *const clap_host) -> Box<Plugin> {
        let slot = |name: &str| Prepared {
            name: name.into(),
            raw: Patch::default(),
            model: None,
            back: Staged::BACK,
        };
        let caps = Caps {
            voices: env_cap("OSCAIRN_VA_MAX_VOICES", 128),
            per_sound: env_cap("OSCAIRN_VA_MAX_VOICES_PER_SOUND", 64),
        };
        let mut plugin = Box::<Plugin>::new_uninit();
        let p = plugin.as_mut_ptr();
        // SAFETY: every field of `Plugin` is written in place before `assume_init`, keeping `Plugin` off the stack.
        unsafe {
            core::ptr::addr_of_mut!((*p).host).write(host);
            core::ptr::addr_of_mut!((*p).shared).write(Shared::new());
            core::ptr::addr_of_mut!((*p).main).write(UnsafeCell::new(Main {
                slots: core::array::from_fn(|i| slot(if i == 0 { "Default" } else { "" })),
                next_id: 1,
                models: vec![Model::built_in()],
                rate: 48000.0,
                max_frames: 0,
                log: core::ptr::null(),
                state: core::ptr::null(),
            }));
            core::ptr::addr_of_mut!((*p).audio).write(UnsafeCell::new(Audio::new(caps)));
            plugin.assume_init()
        }
    }

    /// # Safety
    /// Main thread, and no other reference to it alive.
    #[allow(clippy::mut_from_ref)]
    unsafe fn main(&self) -> &mut Main {
        unsafe { &mut *self.main.get() }
    }
    /// # Safety
    /// Audio thread, or the main thread while nothing renders; no other reference to it alive.
    #[allow(clippy::mut_from_ref)]
    pub unsafe fn audio(&self) -> &mut Audio {
        unsafe { &mut *self.audio.get() }
    }
}

// Every method from here on is the main thread's: `unsafe { self.main() }` holds for each, one reference at a time.
impl Plugin {
    // ---- the host -------------------------------------------------------------------------------

    pub fn init(&self) {
        let m = unsafe { self.main() };
        m.log = ffi::host_extension(self.host, CLAP_EXT_LOG);
        m.state = ffi::host_extension(self.host, oscairn_clap_sys::clap_sys::ext::state::CLAP_EXT_STATE);
        let mut refused = Vec::new();
        m.models = ffi::host_models(self.host, &mut refused).unwrap_or_else(|| {
            let folders = ffi::folders_beside_the_plugin();
            model::list(&folders, &mut refused)
        });
        refused
            .iter()
            .for_each(|why| self.log(CLAP_LOG_WARNING, &format!("model refused: {why}")));
    }
    fn log(&self, severity: clap_log_severity, text: &str) {
        let log = unsafe { self.main().log.as_ref() }.and_then(|l| l.log);
        match (log, CString::new(text)) {
            (Some(log), Ok(text)) => unsafe { log(self.host, severity, text.as_ptr()) },
            _ => eprintln!("Oscairn VA: {text}"),
        }
    }
    fn mark_dirty(&self) {
        if let Some(mark) = unsafe { self.main().state.as_ref() }.and_then(|s| s.mark_dirty) {
            unsafe { mark(self.host) };
        }
    }
    /// The host processes again: work waits that no event announces.
    fn wake(&self) {
        if let Some(request) = unsafe { self.host.as_ref() }.and_then(|h| h.request_process) {
            unsafe { request(self.host) };
        }
    }

    /// While nothing renders.
    pub fn activate(&self, rate: f64, max_frames: u32) {
        let m = unsafe { self.main() };
        (m.rate, m.max_frames) = (rate, max_frames);
        for (slot, own) in self.shared.slots.iter().zip(&mut m.slots) {
            slot.staged.reset();
            own.back = Staged::BACK;
        }
        unsafe { self.audio() }.prepare(rate);
        self.stage_all();
    }
    pub fn rate(&self) -> f64 {
        unsafe { self.main() }.rate
    }

    // ---- sounds ---------------------------------------------------------------------------------

    /// A slot's sound as it is now.
    fn sound(&self, slot: usize) -> Sound {
        let own = &unsafe { self.main() }.slots[slot];
        Sound {
            values: self.shared.slots[slot].values.all(),
            raw: own.raw.clone(),
            model: own.model.clone(),
        }
    }
    /// Makes a slot's sound this one, for the audio thread too.
    fn put(&self, slot: usize, sound: Sound) {
        self.shared.slots[slot].values.set_all(&sound.values);
        self.stage(slot, &sound);
        let own = &mut unsafe { self.main() }.slots[slot];
        (own.raw, own.model) = (sound.raw, sound.model);
    }
    fn stage(&self, slot: usize, sound: &Sound) {
        let m = unsafe { self.main() };
        self.shared.slots[slot].stage(sound, &mut m.slots[slot].back, m.rate, m.max_frames);
    }
    fn stage_all(&self) {
        for i in (0..SLOTS).filter(|&i| self.shared.slots[i].prepared.load(Relaxed)) {
            self.stage(i, &self.sound(i));
        }
    }
    /// The slot of a prepared sound.
    fn slot_of(&self, id: u32) -> Option<usize> {
        self.shared
            .slots
            .iter()
            .position(|s| s.prepared.load(Relaxed) && s.id.load(Relaxed) == id)
    }
    fn free_slots(&self) -> impl Iterator<Item = usize> + '_ {
        (1..SLOTS).filter(|&i| !self.shared.slots[i].prepared.load(Relaxed))
    }
    /// A sound in a free slot, under a new id.
    fn add(&self, name: &[u8], sound: Sound) -> Option<u32> {
        let slot = self.free_slots().next()?;
        let m = unsafe { self.main() };
        let id = m.next_id;
        if id == CLAP_INVALID_ID {
            return None;
        }
        m.next_id += 1;
        m.slots[slot].name = name.into();
        self.put(slot, sound);
        self.shared.slots[slot].id.store(id, Relaxed);
        self.shared.slots[slot].prepared.store(true, Relaxed);
        Some(id)
    }

    /// `prepare`: a sound of a patch text and parameter values.
    pub fn prepare(&self, name: &[u8], values: &[oscairn_sound_parameter], text: Option<&str>) -> Result<u32, String> {
        if name.len() > MAX_NAME_BYTES {
            return Err("invalid sound name".into());
        }
        let models = &unsafe { self.main() }.models;
        let mut sound = text.map_or_else(|| Ok(Sound::default()), |t| Sound::parse(t, models))?;
        for v in values {
            let id = v.id as usize;
            if id >= COUNT || !sound::valid(id, v.value, models.len()) {
                return Err("invalid parameter".into());
            }
            sound.values[id] = sound::clamp(id, v.value);
        }
        sound.raw = sound.current_raw();
        self.add(name, sound).ok_or_else(|| "no free sound context".into())
    }
    pub fn select(&self, id: u32, channel: i16) -> bool {
        let Some(slot) = self.slot_of(id).filter(|_| (-1..=15).contains(&channel)) else {
            return false;
        };
        self.shared.request_select(slot, usize::try_from(channel).ok())
    }
    pub fn discard(&self, id: u32) -> bool {
        let slot = self
            .slot_of(id)
            .filter(|&slot| slot != 0)
            .map(|slot| &self.shared.slots[slot]);
        let unused = slot.filter(|s| s.users.load(Acquire) == 0);
        unused.inspect(|s| s.prepared.store(false, Relaxed)).is_some()
    }
    /// A prepared slot and its name.
    pub fn context(&self, slot: usize) -> Option<(&Slot, &[u8])> {
        let shared = self.shared.slots.get(slot).filter(|s| s.prepared.load(Relaxed))?;
        Some((shared, &unsafe { self.main() }.slots[slot].name))
    }
    /// A sound's values while no channel selects it (the audio thread writes only a selected sound's).
    pub fn values_of(&self, id: u32) -> Option<[f32; COUNT]> {
        let slot = &self.shared.slots[self.slot_of(id)?];
        (slot.channels.load(Acquire) == 0).then(|| slot.values.all())
    }

    // ---- state ----------------------------------------------------------------------------------

    pub fn save(&self) -> Vec<u8> {
        let mut out = [STATE, b"\n"].concat();
        self.sound(0).write(&mut out, STATE_DIGITS);
        out.push(b'\n');
        out
    }
    /// The default sound from a state, on every channel from the next block on. Also while the audio thread renders.
    pub fn load(&self, data: &[u8]) -> bool {
        let mut text = Reader(data);
        let header = text.line();
        if header != STATE && header != STATE_4 {
            return false;
        }
        let Some(sound) = self.read_sound(&mut text, header == STATE).filter(|_| text.at_end()) else {
            return false;
        };
        if self.shared.slots[0].channels.load(Relaxed) & 1 != 0 {
            self.shared.values.set_all(&sound.values);
        }
        self.put(0, sound);
        self.select(0, -1);
        self.wake(); // (the host knows nothing of this select)
        true
    }
    fn read_sound(&self, text: &mut Reader, bus: bool) -> Option<Sound> {
        let models = &unsafe { self.main() }.models;
        let mut missing = None;
        let sound = Sound::read(text, bus, models, &mut |id| missing = Some(String::from(id)));
        if let (Some(id), Some(_)) = (missing, &sound) {
            self.log(
                CLAP_LOG_WARNING,
                &format!("model '{id}' is not installed; falling back to Oscairn"),
            );
        }
        sound
    }

    /// Each slot's sound and each channel's slot. While nothing renders.
    pub fn save_snapshot(&self) -> Vec<u8> {
        let audio = unsafe { self.audio() };
        audio.take_requests(&self.shared);
        let sounds = core::array::from_fn(|i| Some((self.context(i)?.1.to_vec(), self.sound(i))));
        write_snapshot(&sounds, &audio.selected)
    }
    /// One sound as a whole snapshot of its own, selected on every channel and on the main output. While nothing renders.
    pub fn save_sound(&self, id: u32) -> Option<Vec<u8>> {
        unsafe { self.audio() }.take_requests(&self.shared);
        let slot = self.slot_of(id)?;
        let mut sound = self.sound(slot);
        sound.values[BUS] = 0.0;
        let mut sounds: Snapshot = Default::default();
        sounds[0] = Some((unsafe { self.main() }.slots[slot].name.clone(), sound));
        Some(write_snapshot(&sounds, &[0; 16]))
    }
    /// Reads and checks a whole snapshot; nothing changes.
    fn read_snapshot(&self, data: &[u8]) -> Option<(Snapshot, [usize; 16])> {
        let mut text = Reader(data);
        if text.token()? != SNAPSHOT {
            return None;
        }
        let mut sounds: Snapshot = Default::default();
        for sound in &mut sounds {
            match text.token()? {
                b"0" => {}
                b"1" => {
                    let name = text.quoted().filter(|n| n.len() <= MAX_NAME_BYTES && !n.contains(&0))?;
                    *sound = Some((name, self.read_sound(&mut text, true)?));
                }
                _ => return None,
            }
        }
        let mut selected = [0; 16];
        for slot in &mut selected {
            *slot = std::str::from_utf8(text.token()?).ok()?.parse().ok()?;
            sounds.get(*slot)?.as_ref()?;
        }
        (sounds[0].is_some() && text.at_end()).then_some((sounds, selected))
    }
    /// The instance's sounds become a snapshot's; every note ends. While nothing renders.
    pub fn load_snapshot(&self, data: &[u8]) -> bool {
        let Some((sounds, selected)) = self.read_snapshot(data) else {
            return false;
        };
        let added = sounds.iter().skip(1).flatten().count() as u32;
        if added > CLAP_INVALID_ID - unsafe { self.main() }.next_id {
            return false;
        }
        let audio = unsafe { self.audio() };
        audio.take_requests(&self.shared);
        audio.end_owed(&self.shared);
        for (i, (sound, slot)) in sounds.into_iter().zip(&self.shared.slots).enumerate() {
            let channels = (0..16).filter(|&ch| selected[ch] == i).fold(0, |m, ch| m | 1 << ch);
            slot.channels.store(channels, Relaxed);
            slot.users.store(channels.count_ones(), Relaxed);
            slot.notes.store(0, Relaxed);
            slot.prepared.store(sound.is_some(), Relaxed);
            let Some((name, sound)) = sound else { continue };
            let m = unsafe { self.main() };
            slot.id.store(if i == 0 { 0 } else { m.next_id }, Relaxed);
            m.next_id += u32::from(i != 0);
            m.slots[i].name = name;
            self.put(i, sound);
        }
        audio.selected = selected;
        self.shared.shown.store(selected[0] as u32, Relaxed);
        self.shared.values.set_all(&self.shared.slots[selected[0]].values.all());
        self.wake(); // the NOTE_ENDs a load owes go out at the next block
        true
    }
    /// Every sound of a snapshot in a slot of its own beside the ones that play, or none; each channel's sound's id. Also while the audio
    /// thread renders.
    pub fn prepare_snapshot(&self, data: &[u8]) -> Result<[u32; 16], &'static str> {
        let (sounds, selected) = self.read_snapshot(data).ok_or("invalid snapshot")?;
        let needed = sounds.iter().flatten().count();
        if self.free_slots().count() < needed || needed as u32 > CLAP_INVALID_ID - unsafe { self.main() }.next_id {
            return Err("no free sound contexts for the snapshot");
        }
        let ids = sounds.map(|s| {
            s.and_then(|(name, sound)| self.add(&name, sound))
                .unwrap_or(CLAP_INVALID_ID)
        });
        Ok(selected.map(|slot| ids[slot]))
    }

    // ---- models ---------------------------------------------------------------------------------

    pub fn models(&self) -> &[Model] {
        &unsafe { self.main() }.models
    }
    /// What the model list holds on the heap.
    pub fn model_list_bytes(&self) -> usize {
        let models = &unsafe { self.main() }.models;
        let texts = |m: &Model| m.id.capacity() + m.name.capacity() + m.sha256.capacity();
        models.capacity() * size_of::<Model>() + models.iter().map(texts).sum::<usize>()
    }
    fn shown(&self) -> usize {
        self.shared.shown.load(Relaxed) as usize
    }
    /// The model of the shown sound (its id and hash); none: the built-in one.
    pub fn chosen_model(&self) -> Option<(&str, &str)> {
        let model = unsafe { self.main() }.slots[self.shown()].model.as_ref()?;
        Some((&model.id, &model.sha256))
    }
    /// `set_item`: the shown sound's model, from a library item (none: the built-in one). Notes that sound keep theirs.
    pub fn choose_model(&self, item: Option<Item>) -> Result<(), String> {
        let slot = self.shown();
        let mut sound = self.sound(slot);
        let before = sound.model_params();
        match item {
            None => sound.set_model(&[], 0, ""),
            Some(item) => {
                let m = item
                    .read()
                    .inspect_err(|e| self.log(CLAP_LOG_ERROR, &format!("model refused: {e}")))?;
                let models = &mut unsafe { self.main() }.models;
                let index = match sound::find_model(models, &m.id, &m.sha256) {
                    Some(i) if i > 0 => {
                        models[i] = m.clone();
                        i
                    }
                    _ if models.len() < model::MAX_MODELS => {
                        models.push(m.clone());
                        models.len() - 1
                    }
                    _ => 0, // (the sound has the model; the read-only parameter cannot show it)
                };
                sound.values[MODEL] = index as f32;
                sound.model = Some(sound::Chosen {
                    id: m.id,
                    sha256: m.sha256,
                    params: m.params,
                });
            }
        }
        let index = sound.values[MODEL];
        self.shared.slots[slot].values.set(MODEL, index);
        self.shared.values.set(MODEL, index);
        let now = sound.model_params();
        if before.same_compile_laws(&now) {
            self.shared.slots[slot].staged.publish_model(&now, self.rate());
        } else {
            self.stage(slot, &sound);
        }
        unsafe { self.main() }.slots[slot].model = sound.model;
        self.mark_dirty();
        Ok(())
    }
}

/// A model item as the host names it.
impl Item {
    /// Its document, if it is the item's.
    pub fn read(&self) -> Result<Model, String> {
        let m = model::read(Path::new(&self.path))?;
        if m.id != self.id {
            return Err(format!("{}: its id is {}, expected {}", self.path, m.id, self.id));
        }
        Ok(Model {
            sha256: self.sha256.clone(),
            ..m
        })
    }
}

/// Each slot's name and sound.
type Snapshot = [Option<(Vec<u8>, Sound)>; SLOTS];

fn write_snapshot(sounds: &Snapshot, selected: &[usize; 16]) -> Vec<u8> {
    let mut out = [SNAPSHOT, b"\n"].concat();
    for sound in sounds {
        match sound {
            None => out.push(b'0'),
            Some((name, sound)) => {
                out.extend(b"1 ");
                quote(&mut out, name);
                sound.write(&mut out, SNAPSHOT_DIGITS);
            }
        }
        out.push(b'\n');
    }
    selected.iter().for_each(|slot| out.extend(format!("{slot} ").bytes()));
    out.push(b'\n');
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn stack_footprint_stays_small() {
        assert!(size_of::<Staged>() <= 64, "Staged is {} bytes", size_of::<Staged>());
        assert!(
            size_of::<Shared>() < 16 * 1024,
            "Shared is {} bytes",
            size_of::<Shared>()
        );
        assert!(
            size_of::<Plugin>() < 64 * 1024,
            "Plugin is {} bytes",
            size_of::<Plugin>()
        );
    }
}
