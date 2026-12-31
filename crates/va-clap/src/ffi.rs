// SPDX-License-Identifier: AGPL-3.0-or-later
//! The C side: the entry, the factory, the plugin's callbacks and every extension's table, each a thin call into `shell` or `audio`, and the
//! host's events, buffers and streams read and written. The CLAP types are clap-sys 0.5.0's, the platform's extensions those of its
//! pre-generated bindings (`oscairn-clap-sys`, built on the same clap-sys types: no casts between them).
use crate::model::{self, Model};
use crate::params::{text as text_of, value as value_of, *};
use crate::shared::{BUSES, SLOTS};
use crate::shell::{Plugin, MAX_STATE_BYTES};
use crate::sound;
use core::ffi::{c_char, c_void, CStr};
use core::mem::size_of;
use core::sync::atomic::Ordering::*;
use oscairn_clap_sys::clap_sys::{
    audio_buffer::clap_audio_buffer,
    entry::clap_plugin_entry,
    events::*,
    ext::{audio_ports::*, note_ports::*, params::*, state::*},
    factory::plugin_factory::*,
    host::clap_host,
    id::{clap_id, CLAP_INVALID_ID},
    plugin::{clap_plugin, clap_plugin_descriptor},
    plugin_features::*,
    process::*,
    stream::{clap_istream, clap_ostream},
    version::CLAP_VERSION,
};
use oscairn_clap_sys::*;
use std::path::PathBuf;
use std::sync::OnceLock;
use va_core::sound::dest;

pub const PLUGIN_ID: &CStr = c"org.oscairn.va";
pub const PLUGIN_NAME: &CStr = c"Oscairn VA";
const VERSION: &CStr = match CStr::from_bytes_with_nul(concat!(env!("CARGO_PKG_VERSION"), "\0").as_bytes()) {
    Ok(v) => v,
    Err(_) => panic!("a version without its NUL"),
};

struct Features([*const c_char; 4]);
// SAFETY: pointers to static strings
unsafe impl Sync for Features {}
static FEATURES: Features = Features([
    CLAP_PLUGIN_FEATURE_INSTRUMENT.as_ptr(),
    CLAP_PLUGIN_FEATURE_SYNTHESIZER.as_ptr(),
    CLAP_PLUGIN_FEATURE_STEREO.as_ptr(),
    core::ptr::null(),
]);

static DESCRIPTOR: clap_plugin_descriptor = clap_plugin_descriptor {
    clap_version: CLAP_VERSION,
    id: PLUGIN_ID.as_ptr(),
    name: PLUGIN_NAME.as_ptr(),
    vendor: c"Oscairn".as_ptr(),
    url: c"https://github.com/oscairn/va".as_ptr(),
    manual_url: c"".as_ptr(),
    support_url: c"".as_ptr(),
    version: VERSION.as_ptr(),
    description: c"Virtual analog instrument".as_ptr(),
    features: FEATURES.0.as_ptr(),
};

/// The instance behind a plugin pointer, with the plugin struct the host holds.
#[repr(C)]
struct Instance {
    clap: clap_plugin,
    plugin: Box<Plugin>,
}
/// # Safety
/// `p` is a plugin this factory made and not yet destroyed.
unsafe fn this<'a>(p: *const clap_plugin) -> &'a Plugin {
    unsafe { &(*p.cast::<Instance>()).plugin }
}

// ---- C strings and arrays -----------------------------------------------------------------------

/// Copies `s` into a C string field, cut to fit at a character's end.
fn copy(s: &[u8], to: &mut [c_char]) {
    let Some(room) = to.len().checked_sub(1) else { return };
    let mut n = s.len().min(room);
    while n > 0 && n < s.len() && s[n] & 0xc0 == 0x80 {
        n -= 1;
    }
    for (d, &b) in to.iter_mut().zip(&s[..n]) {
        *d = b as c_char;
    }
    to[n] = 0;
}
/// The host's array: `n` elements, or none if it is null.
///
/// # Safety
/// `p` is null or points to `n` elements that nothing else reaches meanwhile.
unsafe fn array<'a, T>(p: *mut T, n: usize) -> &'a mut [T] {
    if p.is_null() {
        &mut []
    } else {
        unsafe { core::slice::from_raw_parts_mut(p, n) }
    }
}
/// A C string argument, if valid UTF-8.
///
/// # Safety
/// `s` is null or a NUL-terminated string.
unsafe fn text<'a>(s: *const c_char) -> Option<&'a str> {
    (!s.is_null())
        .then(|| unsafe { CStr::from_ptr(s) }.to_str().ok())
        .flatten()
}
/// The host's message buffer.
struct Message(*mut c_char, u32);
impl Message {
    fn say(&self, why: &str) {
        // SAFETY: the host gave that many bytes
        copy(why.as_bytes(), unsafe { array(self.0, self.1 as usize) });
    }
}
pub fn host_extension<T>(host: *const clap_host, id: &CStr) -> *const T {
    let get = unsafe { host.as_ref() }.and_then(|h| h.get_extension);
    get.map_or(core::ptr::null(), |get| unsafe { get(host, id.as_ptr()) }.cast())
}

// ---- the host's events and buffers ---------------------------------------------------------------

pub struct NoteEvent {
    pub id: i32,
    pub port: i16,
    pub channel: i16,
    pub key: i16,
    pub velocity: f64,
}
pub enum Event<'a> {
    NoteOn(NoteEvent),
    NoteOff(NoteEvent),
    NoteChoke(NoteEvent),
    Expression(&'a clap_event_note_expression),
    Value(&'a clap_event_param_value),
    Mod(&'a clap_event_param_mod),
    Midi([u8; 3]),
    Other,
}
impl Event<'_> {
    fn of(h: &clap_event_header) -> Event<'_> {
        fn cast<T>(h: &clap_event_header) -> Option<&T> {
            // SAFETY: the host's event of that type, at least that long
            (h.size as usize >= size_of::<T>()).then(|| unsafe { &*(h as *const clap_event_header).cast::<T>() })
        }
        let note = |make: fn(NoteEvent) -> Event<'static>| {
            let n: &clap_event_note = cast(h)?;
            let (id, port, channel, key, velocity) = (n.note_id, n.port_index, n.channel, n.key, n.velocity);
            Some(make(NoteEvent {
                id,
                port,
                channel,
                key,
                velocity,
            }))
        };
        let event = match h.type_ {
            _ if h.space_id != CLAP_CORE_EVENT_SPACE_ID => None,
            CLAP_EVENT_NOTE_ON => note(Event::NoteOn),
            CLAP_EVENT_NOTE_OFF => note(Event::NoteOff),
            CLAP_EVENT_NOTE_CHOKE => note(Event::NoteChoke),
            CLAP_EVENT_NOTE_EXPRESSION => cast(h).map(Event::Expression),
            CLAP_EVENT_PARAM_VALUE => cast(h).map(Event::Value),
            CLAP_EVENT_PARAM_MOD => cast(h).map(Event::Mod),
            CLAP_EVENT_MIDI => cast(h)
                .filter(|m: &&clap_event_midi| m.port_index == 0)
                .map(|m| Event::Midi(m.data)),
            _ => None,
        };
        event.unwrap_or(Event::Other)
    }
    /// The channel it acts on (-1: all); none: it does nothing here.
    pub fn channel(&self) -> Option<i16> {
        match self {
            Event::NoteOn(n) | Event::NoteOff(n) | Event::NoteChoke(n) => Some(n.channel),
            Event::Expression(e) => Some(e.channel),
            Event::Value(e) => Some(e.channel),
            Event::Mod(e) => Some(e.channel),
            Event::Midi([status, ..]) => Some(i16::from(status & 15)),
            Event::Other => None,
        }
    }
}
/// The host's input events, each with its time.
pub struct Events<'a> {
    list: Option<&'a clap_input_events>,
    next: u32,
    count: u32,
}
impl<'a> Events<'a> {
    pub fn new(list: *const clap_input_events) -> Events<'a> {
        // SAFETY: the host's list, valid through this call
        let list = unsafe { list.as_ref() };
        let count = list.and_then(|l| Some(unsafe { l.size?(l) })).unwrap_or(0);
        Events { list, next: 0, count }
    }
    pub fn is_empty(&self) -> bool {
        self.count == 0
    }
}
impl<'a> Iterator for Events<'a> {
    type Item = (u32, Event<'a>);
    fn next(&mut self) -> Option<Self::Item> {
        let (list, i) = (self.list?, self.next);
        if i >= self.count {
            return None;
        }
        self.next += 1;
        // SAFETY: an index below its size
        let header = list.get.and_then(|get| unsafe { get(list, i).as_ref() });
        Some(header.map_or((0, Event::Other), |h| (h.time, Event::of(h))))
    }
}

/// The host's tempo for the block (quarter notes a minute), if its transport gives one.
pub fn tempo(pr: &clap_process) -> Option<f64> {
    let t = unsafe { pr.transport.as_ref() }?;
    (t.flags & CLAP_TRANSPORT_HAS_TEMPO != 0).then_some(t.tempo)
}

/// The output events of the block.
pub struct Out(*const clap_output_events);
impl Out {
    pub fn new(pr: &clap_process) -> Option<Out> {
        (!pr.out_events.is_null()).then_some(Out(pr.out_events))
    }
    /// # Safety
    /// `header` begins an event of the size it gives.
    unsafe fn push(&self, header: *const clap_event_header) {
        // SAFETY: the host's queue, valid through this process call
        if let Some(push) = unsafe { (*self.0).try_push } {
            unsafe { push(self.0, header) };
        }
    }
    fn header<T>(time: u32, kind: u16) -> clap_event_header {
        clap_event_header {
            size: size_of::<T>() as u32,
            time,
            space_id: CLAP_CORE_EVENT_SPACE_ID,
            type_: kind,
            flags: 0,
        }
    }
    pub fn note_end(&self, time: u32, note_id: i32, port_index: i16, channel: i16, key: i16) {
        let header = Self::header::<clap_event_note>(time, CLAP_EVENT_NOTE_END);
        let e = clap_event_note {
            header,
            note_id,
            port_index,
            channel,
            key,
            velocity: 0.0,
        };
        // SAFETY: a whole event
        unsafe { self.push((&raw const e).cast()) };
    }
    pub fn param_value(&self, param_id: u32, value: f64) {
        let e = clap_event_param_value {
            header: Self::header::<clap_event_param_value>(0, CLAP_EVENT_PARAM_VALUE),
            param_id,
            cookie: core::ptr::null_mut(),
            note_id: -1,
            port_index: -1,
            channel: -1,
            key: -1,
            value,
        };
        // SAFETY: a whole event
        unsafe { self.push((&raw const e).cast()) };
    }
}

/// The block's stereo outputs: 0 is Main, 1..=SLOTS are `oscairn.sound-snapshots/draft-5` context output buses (falling back to Main when
/// not provided).
pub struct Outputs([[*mut f32; 2]; BUSES]);
impl Default for Outputs {
    fn default() -> Outputs {
        Outputs([[core::ptr::null_mut(); 2]; BUSES])
    }
}
impl Outputs {
    /// Main zeroed and valid context output buses mapped (already zeroed by the host per draft 5); none without a stereo Main output.
    pub fn new(pr: &clap_process, context_outputs: (*const clap_audio_buffer, usize)) -> Option<Outputs> {
        let stereo = |b: &clap_audio_buffer| -> Option<[*mut f32; 2]> {
            if b.channel_count < 2 || b.data32.is_null() {
                return None;
            }
            // SAFETY: at least two channels
            let [l, r] = unsafe { [*b.data32, *b.data32.add(1)] };
            (!l.is_null() && !r.is_null() && l != r).then_some([l, r])
        };
        // SAFETY: the host's buffers, as many as it says
        let buffers: &[clap_audio_buffer] = unsafe { array(pr.audio_outputs, pr.audio_outputs_count as usize) };
        let main = buffers.first().and_then(stereo)?;
        for channel in main {
            // SAFETY: a channel holds the block's frames
            unsafe { array(channel, pr.frames_count as usize) }.fill(0.0);
        }
        let ctx = if !context_outputs.0.is_null() && context_outputs.1 != 0 {
            // SAFETY: `snapshots_context_outputs` stored a host buffer array of at least `count` entries valid for this process call
            unsafe { core::slice::from_raw_parts(context_outputs.0, context_outputs.1.min(SLOTS)) }
        } else {
            &[]
        };
        Some(Outputs(core::array::from_fn(|k| {
            if k == 0 {
                main
            } else {
                ctx.get(k - 1).and_then(stereo).unwrap_or(main)
            }
        })))
    }
    pub fn port(&self, k: usize) -> [*mut f32; 2] {
        self.0[k]
    }
}
/// Adds rendered frames to a stereo output from frame `at` on; only within a block, whose frames hold them.
pub fn add(to: [*mut f32; 2], at: usize, from: [&[f32]; 2]) {
    for (to, from) in to.into_iter().zip(from) {
        // SAFETY: the caller's block has the frames; the host's channels are not ours
        let to = unsafe { core::slice::from_raw_parts_mut(to.add(at), from.len()) };
        to.iter_mut().zip(from).for_each(|(to, x)| *to += x);
    }
}

// ---- streams ------------------------------------------------------------------------------------

fn write_all(stream: *const clap_ostream, mut data: &[u8]) -> bool {
    let Some(write) = unsafe { stream.as_ref() }.and_then(|s| s.write) else {
        return false;
    };
    while !data.is_empty() {
        let n = unsafe { write(stream, data.as_ptr().cast(), data.len() as u64) };
        match usize::try_from(n).ok().filter(|&n| n > 0).and_then(|n| data.get(n..)) {
            Some(rest) => data = rest,
            None => return false,
        }
    }
    true
}
fn read_all(stream: *const clap_istream) -> Option<Vec<u8>> {
    let read = unsafe { stream.as_ref() }?.read?;
    let (mut data, mut buffer) = (Vec::new(), [0u8; 4096]);
    loop {
        let n = unsafe { read(stream, buffer.as_mut_ptr().cast(), buffer.len() as u64) };
        data.extend_from_slice(buffer.get(..usize::try_from(n).ok()?)?);
        if n == 0 {
            return Some(data);
        }
        if data.len() > MAX_STATE_BYTES {
            return None;
        }
    }
}

// ---- library items (RFC 0052) -------------------------------------------------------------------

/// The plugin file's path, from `clap_entry.init`: models beside the bundle are searched under a host without `oscairn.assets` draft 5.
static PLUGIN_PATH: OnceLock<PathBuf> = OnceLock::new();

/// `oscairn_item_t` of `assets.h` (RFC 0052).
#[repr(C)]
pub struct OscairnItem {
    pub type_: [c_char; 129],
    pub id: [c_char; 65],
    pub name: [c_char; 257],
    pub sha256: [c_char; 65],
    pub library: [c_char; 65],
    pub path: [c_char; 1024],
    pub version: u32,
}

/// Oscairn's host assets extension, `oscairn.assets/draft-5` (RFC 0052).
/// Matches `oscairn_host_assets_t` of `assets.h`: drafts 1..=4 (`resolve`, `library_root`,
/// `create`, `resolve_sample`) followed by draft 5 (`item_count`, `item_get`).
#[repr(C)]
pub struct OscairnHostAssetsDraft5 {
    pub resolve: *const c_void,
    pub library_root:
        Option<unsafe extern "C" fn(*const c_void, *const c_char, *const c_char, *mut c_char, u32) -> bool>,
    pub create: *const c_void,
    pub resolve_sample: *const c_void,
    pub item_count: Option<unsafe extern "C" fn(*const clap_host, *const c_char, u32) -> u32>,
    pub item_get: Option<unsafe extern "C" fn(*const clap_host, u32, *mut OscairnItem) -> bool>,
}

/// Oscairn's plugin item-choice extension, `oscairn.item-choice/draft-1` (RFC 0052).
#[repr(C)]
pub struct OscairnPluginItemChoice {
    pub set_item: Option<
        unsafe extern "C" fn(
            plugin: *const clap_plugin,
            picker: *const c_char,
            type_: *const c_char,
            item: *const OscairnItem,
            message: *mut c_char,
            message_capacity: u32,
        ) -> bool,
    >,
    pub get_item: Option<
        unsafe extern "C" fn(
            plugin: *const clap_plugin,
            picker: *const c_char,
            id: *mut c_char,
            sha256: *mut c_char,
        ) -> bool,
    >,
}

const _: () = {
    // Verify `OscairnHostAssetsDraft5` matches `oscairn_host_assets` for drafts 1..=4 plus
    // draft 5's two trailing function pointers (`item_count`, `item_get`).
    const PTR: usize = core::mem::size_of::<*const c_void>();
    assert!(core::mem::size_of::<OscairnHostAssetsDraft5>() == 6 * PTR);
    assert!(
        core::mem::offset_of!(OscairnHostAssetsDraft5, resolve) == core::mem::offset_of!(oscairn_host_assets, resolve)
    );
    assert!(
        core::mem::offset_of!(OscairnHostAssetsDraft5, library_root)
            == core::mem::offset_of!(oscairn_host_assets, library_root)
    );
    assert!(
        core::mem::offset_of!(OscairnHostAssetsDraft5, create) == core::mem::offset_of!(oscairn_host_assets, create)
    );
    assert!(
        core::mem::offset_of!(OscairnHostAssetsDraft5, resolve_sample)
            == core::mem::offset_of!(oscairn_host_assets, resolve_sample)
    );
    assert!(core::mem::offset_of!(OscairnHostAssetsDraft5, item_count) == 4 * PTR);
    assert!(core::mem::offset_of!(OscairnHostAssetsDraft5, item_get) == 5 * PTR);

    // Verify `OscairnItem` field offsets match `oscairn_item_t` of `assets.h`.
    assert!(core::mem::offset_of!(OscairnItem, type_) == 0);
    assert!(core::mem::offset_of!(OscairnItem, id) == 129);
    assert!(core::mem::offset_of!(OscairnItem, name) == 129 + 65);
    assert!(core::mem::offset_of!(OscairnItem, sha256) == 129 + 65 + 257);
    assert!(core::mem::offset_of!(OscairnItem, library) == 129 + 65 + 257 + 65);
    assert!(core::mem::offset_of!(OscairnItem, path) == 129 + 65 + 257 + 65 + 65);
    assert!(core::mem::offset_of!(OscairnItem, version) == 1608);
    assert!(core::mem::size_of::<OscairnItem>() == 1612);
};

const EXT_ASSETS_DRAFT_5: &CStr = c"oscairn.assets/draft-5";
const EXT_ITEM_CHOICE: &CStr = c"oscairn.item-choice/draft-1";
const MODEL_TYPE: &CStr = c"org.oscairn.va.model";
const MODEL_PICKER: &str = "model";
/// The most items a host lists.
const MAX_ITEMS: u32 = 1024;

/// A model item as the host names it.
pub struct Item {
    pub id: String,
    pub sha256: String,
    pub path: String,
}
/// A fixed C string field.
fn field(chars: &[c_char]) -> Option<String> {
    let end = chars.iter().position(|&c| c == 0)?;
    String::from_utf8(chars[..end].iter().map(|&c| c as u8).collect()).ok()
}

/// The models the host's libraries hold, the built-in one first; none: the host does not list items.
pub fn host_models(host: *const clap_host, refused: &mut Vec<String>) -> Option<Vec<Model>> {
    let assets = unsafe { host_extension::<OscairnHostAssetsDraft5>(host, EXT_ASSETS_DRAFT_5).as_ref() }?;
    let (count, get) = (assets.item_count?, assets.item_get?);
    let count = unsafe { count(host, MODEL_TYPE.as_ptr(), model::VERSION) }.min(MAX_ITEMS);
    let mut models = vec![Model::built_in()];
    for i in 0..count {
        // SAFETY: plain C data, all zeros valid
        let mut item: OscairnItem = unsafe { core::mem::zeroed() };
        if models.len() == model::MAX_MODELS || !unsafe { get(host, i, &mut item) } {
            break;
        }
        let fields = (field(&item.id), field(&item.sha256), field(&item.path));
        let (Some(id), Some(sha256), Some(path)) = fields else {
            continue;
        };
        if id.is_empty() || model::is_built_in(&id) || path.is_empty() || item.version > model::VERSION {
            continue;
        }
        match (Item { id, sha256, path }).read() {
            Ok(m) if models.iter().any(|x| x.id == m.id && x.sha256 == m.sha256) => {}
            Ok(m) => models.push(m),
            Err(why) => refused.push(why),
        }
    }
    Some(models)
}
/// Where models are installed under a host that lists no items: beside the bundle.
pub fn folders_beside_the_plugin() -> Vec<PathBuf> {
    let beside = PLUGIN_PATH
        .get()
        .and_then(|p| p.parent())
        .filter(|d| !d.as_os_str().is_empty());
    let folders = [
        "Oscairn VA/Items/org.oscairn.va.model",
        "Items/org.oscairn.va.model",
        "Oscairn VA/Models",
        "Models",
    ];
    beside.map_or(Vec::new(), |dir| folders.iter().map(|f| dir.join(f)).collect())
}

fn choice_error(item: &OscairnItem) -> Result<Item, String> {
    if item.type_[0] != 0 && field(&item.type_).as_deref() != Some(model::FORMAT) {
        return Err("item type does not match org.oscairn.va.model".into());
    }
    if item.version > model::VERSION {
        let (version, reads) = (item.version, model::VERSION);
        return Err(format!(
            "unsupported model version {version}: this VA reads version {reads}"
        ));
    }
    let id = field(&item.id).filter(|id| !id.is_empty() && !model::is_built_in(id));
    let sha256 = field(&item.sha256).filter(|sha| sha.is_empty() || model::is_sha256(sha));
    Ok(Item {
        id: id.ok_or("invalid model item id")?,
        sha256: sha256.ok_or("invalid model item sha256")?,
        path: field(&item.path)
            .filter(|path| !path.is_empty())
            .ok_or("empty model item path")?,
    })
}
unsafe extern "C" fn item_choice_set(
    p: *const clap_plugin,
    picker: *const c_char,
    type_: *const c_char,
    item: *const OscairnItem,
    message: *mut c_char,
    capacity: u32,
) -> bool {
    let choose = || {
        if p.is_null() {
            return Err("null plugin".into());
        }
        match unsafe { text(picker) } {
            Some(MODEL_PICKER) => {}
            Some(other) => return Err(format!("unknown picker '{other}'")),
            None => return Err("missing picker id".into()),
        }
        match unsafe { text(type_) } {
            Some(model::FORMAT) => {}
            Some(other) => return Err(format!("unsupported item type '{other}'")),
            None => return Err("missing item type".into()),
        }
        let item = unsafe { item.as_ref() }.map(choice_error).transpose()?;
        unsafe { this(p) }.choose_model(item)
    };
    choose().inspect_err(|why| Message(message, capacity).say(why)).is_ok()
}
unsafe extern "C" fn item_choice_get(
    p: *const clap_plugin,
    picker: *const c_char,
    id: *mut c_char,
    sha: *mut c_char,
) -> bool {
    if p.is_null() || id.is_null() || sha.is_null() || unsafe { text(picker) } != Some(MODEL_PICKER) {
        return false;
    }
    let Some((chosen, sha256)) = (unsafe { this(p) }).chosen_model() else {
        return false;
    };
    // SAFETY: the host gives 65 bytes each
    copy(chosen.as_bytes(), unsafe { array(id, 65) });
    copy(sha256.as_bytes(), unsafe { array(sha, 65) });
    true
}
static ITEM_CHOICE: OscairnPluginItemChoice = OscairnPluginItemChoice {
    set_item: Some(item_choice_set),
    get_item: Some(item_choice_get),
};

// ---- the plugin ---------------------------------------------------------------------------------

unsafe extern "C" fn init(p: *const clap_plugin) -> bool {
    unsafe { this(p) }.init();
    true
}
unsafe extern "C" fn destroy(p: *const clap_plugin) {
    // SAFETY: `factory_create` boxed it; the host does not use it any more
    drop(unsafe { Box::from_raw(p.cast_mut().cast::<Instance>()) });
}
unsafe extern "C" fn activate(p: *const clap_plugin, rate: f64, _: u32, max_frames: u32) -> bool {
    if !rate.is_finite() || !(1.0..=1e7).contains(&rate) {
        return false;
    }
    unsafe { this(p) }.activate(rate, max_frames);
    true
}
unsafe extern "C" fn deactivate(_: *const clap_plugin) {}
unsafe extern "C" fn start_processing(_: *const clap_plugin) -> bool {
    true
}
unsafe extern "C" fn stop_processing(_: *const clap_plugin) {}
unsafe extern "C" fn reset(p: *const clap_plugin) {
    let p = unsafe { this(p) };
    unsafe { p.audio() }.silence(&p.shared);
}
unsafe extern "C" fn process(p: *const clap_plugin, pr: *const clap_process) -> clap_process_status {
    let p = unsafe { this(p) };
    let Some(pr) = (unsafe { pr.as_ref() }) else {
        return CLAP_PROCESS_ERROR;
    };
    unsafe { p.audio() }.process(&p.shared, pr)
}
unsafe extern "C" fn on_main_thread(_: *const clap_plugin) {}

unsafe extern "C" fn get_extension(_: *const clap_plugin, id: *const c_char) -> *const c_void {
    fn table<T>(t: &'static T) -> *const c_void {
        (t as *const T).cast()
    }
    if id.is_null() {
        return core::ptr::null();
    }
    let id = unsafe { CStr::from_ptr(id) };
    let tables: [(&[&CStr], *const c_void); 10] = [
        (&[CLAP_EXT_AUDIO_PORTS], table(&AUDIO_PORTS)),
        (&[CLAP_EXT_NOTE_PORTS], table(&NOTE_PORTS)),
        (&[CLAP_EXT_PARAMS], table(&PARAMS_EXT)),
        (&[CLAP_EXT_STATE], table(&STATE)),
        (&[ids::OSCAIRN_EXT_SOUND_CONTEXTS], table(&CONTEXTS.0)),
        // (one table for both: draft 5 appends context_bus_count and context_outputs after draft 4's last member)
        (
            &[
                ids::OSCAIRN_EXT_SOUND_SNAPSHOTS,
                ids::OSCAIRN_EXT_SOUND_SNAPSHOTS_DRAFT_4,
            ],
            table(&SNAPSHOTS),
        ),
        // (one table for both: draft 2's is draft 1's with importance after its last member)
        (
            &[ids::OSCAIRN_EXT_VOICE_BUDGET_DRAFT_2, ids::OSCAIRN_EXT_VOICE_BUDGET],
            table(&BUDGET),
        ),
        (&[ids::OSCAIRN_EXT_MEMORY], table(&MEMORY)),
        (
            &[
                ids::OSCAIRN_EXT_UI,
                ids::OSCAIRN_EXT_UI_DRAFT_5,
                ids::OSCAIRN_EXT_UI_DRAFT_4,
            ],
            table(&UI),
        ),
        (&[EXT_ITEM_CHOICE], table(&ITEM_CHOICE)),
    ];
    tables
        .iter()
        .find(|(names, _)| names.contains(&id))
        .map_or(core::ptr::null(), |t| t.1)
}

// ---- ports --------------------------------------------------------------------------------------
// One stereo main output port; shared context output buses 1-8 use oscairn.sound-snapshots/draft-5.

unsafe extern "C" fn audio_ports_count(_: *const clap_plugin, is_input: bool) -> u32 {
    if is_input {
        0
    } else {
        1
    }
}
unsafe extern "C" fn audio_ports_get(
    _: *const clap_plugin,
    i: u32,
    is_input: bool,
    info: *mut clap_audio_port_info,
) -> bool {
    let Some(info) = unsafe { info.as_mut() }.filter(|_| !is_input && i == 0) else {
        return false;
    };
    *info = clap_audio_port_info {
        id: 0,
        name: [0; _],
        flags: CLAP_AUDIO_PORT_IS_MAIN,
        channel_count: 2,
        port_type: CLAP_PORT_STEREO.as_ptr(),
        in_place_pair: CLAP_INVALID_ID,
    };
    copy(b"Main", &mut info.name);
    true
}
static AUDIO_PORTS: clap_plugin_audio_ports = clap_plugin_audio_ports {
    count: Some(audio_ports_count),
    get: Some(audio_ports_get),
};

unsafe extern "C" fn note_ports_count(_: *const clap_plugin, is_input: bool) -> u32 {
    is_input.into()
}
unsafe extern "C" fn note_ports_get(
    _: *const clap_plugin,
    i: u32,
    is_input: bool,
    info: *mut clap_note_port_info,
) -> bool {
    let Some(info) = unsafe { info.as_mut() }.filter(|_| is_input && i == 0) else {
        return false;
    };
    *info = clap_note_port_info {
        id: 0,
        supported_dialects: CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI,
        preferred_dialect: CLAP_NOTE_DIALECT_CLAP,
        name: [0; _],
    };
    copy(b"Notes", &mut info.name);
    true
}
static NOTE_PORTS: clap_plugin_note_ports = clap_plugin_note_ports {
    count: Some(note_ports_count),
    get: Some(note_ports_get),
};

// ---- parameters ---------------------------------------------------------------------------------

unsafe extern "C" fn params_count(_: *const clap_plugin) -> u32 {
    COUNT as u32
}
unsafe extern "C" fn params_info(p: *const clap_plugin, i: u32, info: *mut clap_param_info) -> bool {
    let (Some(info), Some(param)) = (unsafe { info.as_mut() }, PARAMS.get(i as usize)) else {
        return false;
    };
    let models = unsafe { this(p) }.models().len();
    let stepped = if param.stepped { CLAP_PARAM_IS_STEPPED } else { 0 };
    let modulatable = if param.dest.is_some() {
        CLAP_PARAM_IS_MODULATABLE
    } else {
        0
    };
    *info = clap_param_info {
        id: i,
        flags: match i as usize {
            MODEL => CLAP_PARAM_IS_HIDDEN | CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_READONLY,
            _ => CLAP_PARAM_IS_AUTOMATABLE | stepped | modulatable,
        },
        cookie: core::ptr::null_mut(),
        name: [0; _],
        module: [0; _],
        min_value: param.min,
        max_value: sound::max(i as usize, models),
        default_value: param.def,
    };
    copy(param.name.as_bytes(), &mut info.name);
    true
}
unsafe extern "C" fn params_value(p: *const clap_plugin, id: clap_id, value: *mut f64) -> bool {
    let Some(value) = unsafe { value.as_mut() }.filter(|_| id < COUNT as u32) else {
        return false;
    };
    *value = unsafe { this(p) }.shared.values.get(id as usize).into();
    true
}
unsafe extern "C" fn params_to_text(p: *const clap_plugin, id: clap_id, value: f64, out: *mut c_char, n: u32) -> bool {
    let id = id as usize;
    if id >= COUNT || out.is_null() || n == 0 || !value.is_finite() {
        return false;
    }
    let models = unsafe { this(p) }.models();
    let model = usize::try_from(value.round() as i64)
        .ok()
        .filter(|_| id == MODEL)
        .and_then(|k| models.get(k));
    Message(out, n).say(&model.map_or_else(|| text_of(id, value), |m| m.name.clone()));
    true
}
unsafe extern "C" fn params_from_text(p: *const clap_plugin, id: clap_id, t: *const c_char, value: *mut f64) -> bool {
    let id = id as usize;
    let (Some(t), Some(value)) = (unsafe { text(t) }, unsafe { value.as_mut() }) else {
        return false;
    };
    let x = match id {
        COUNT.. => None,
        MODEL => {
            let models = unsafe { this(p) }.models();
            let named = |name: &str| {
                models
                    .iter()
                    .position(|m| m.name.eq_ignore_ascii_case(name) || m.id.eq_ignore_ascii_case(name))
            };
            let k = named(t).or_else(|| named(model::canonical_id(t))).map(|k| k as f64);
            k.or_else(|| t.trim_start().parse().ok().filter(|x: &f64| x.is_finite()))
        }
        _ => value_of(id, t),
    };
    x.inspect(|&x| *value = x).is_some()
}
/// On the audio thread while the plugin is active, else on the main thread: never beside `process`.
unsafe extern "C" fn params_flush(p: *const clap_plugin, list: *const clap_input_events, _: *const clap_output_events) {
    let p = unsafe { this(p) };
    let audio = unsafe { p.audio() };
    for (_, event) in Events::new(list) {
        match event {
            Event::Value(e) => audio.param_value(&p.shared, e),
            Event::Mod(e) => audio.param_mod(&p.shared, e),
            _ => {}
        }
    }
}
static PARAMS_EXT: clap_plugin_params = clap_plugin_params {
    count: Some(params_count),
    get_info: Some(params_info),
    get_value: Some(params_value),
    value_to_text: Some(params_to_text),
    text_to_value: Some(params_from_text),
    flush: Some(params_flush),
};

// oscairn.ui: every parameter has a hint. Roles for the role banks; the filter and amplitude envelopes' times as two envelope views (attack,
// decay, release: their sustain levels are not parameters); the knobs, ribbon and switches, and filter 2's cutoff, EG depth and resonance,
// the part's offsets, the motion lanes and the envelope followers as one group each.
unsafe extern "C" fn ui_hint(_: *const clap_plugin, id: clap_id, hint: *mut oscairn_param_hint) -> bool {
    use oscairn_field::*;
    use oscairn_role::*;
    let (Some(h), Some(param)) = (unsafe { hint.as_mut() }, PARAMS.get(id as usize)) else {
        return false;
    };
    *h = oscairn_param_hint {
        range_high: CLAP_INVALID_ID,
        ..Default::default()
    };
    let role = |role, priority| (role, priority, 0, 0, 0);
    let group = |group| (0, 0, group, 0, 0);
    // role, priority, group, view, field
    let hint = match (id as usize, param.dest) {
        (LEVEL, _) => role(OSCAIRN_ROLE_LEVEL, 1),
        (PAN, _) => role(OSCAIRN_ROLE_PAN, 0),
        (BUS, _) => role(OSCAIRN_ROLE_OUTPUT_BUS, 0),
        (KNOB1..RIBBON, _) => group(1),
        (PART_CUTOFF..=PART_RELEASE, _) => group(6),
        (MOTION1..=MOTION4, _) => group(7),
        (FOLLOWER1..=FOLLOWER16, _) => group(8),
        (RIBBON | SWITCH1 | SWITCH2 | FOOT2 | FOOT_SWITCH, _) => group(2),
        (_, Some(dest::OSC_LEVEL1)) => role(OSCAIRN_ROLE_LEVEL_1, 0),
        (_, Some(dest::OSC_LEVEL2)) => role(OSCAIRN_ROLE_LEVEL_1 + 1, 0),
        (_, Some(dest::CUTOFF)) => role(OSCAIRN_ROLE_CUTOFF, 2),
        (_, Some(dest::RESO)) => role(OSCAIRN_ROLE_RESONANCE, 3),
        (_, Some(dest::FEG_DEPTH)) => role(OSCAIRN_ROLE_FILTER_ENVELOPE, 4),
        (_, Some(dest::FEG_ATTACK)) => (OSCAIRN_ROLE_FILTER_ATTACK, 0, 3, 2, OSCAIRN_FIELD_ATTACK),
        (_, Some(dest::FEG_DECAY)) => (OSCAIRN_ROLE_FILTER_DECAY, 0, 3, 2, OSCAIRN_FIELD_DECAY),
        (_, Some(dest::FEG_RELEASE)) => (OSCAIRN_ROLE_FILTER_RELEASE, 0, 3, 2, OSCAIRN_FIELD_RELEASE),
        (_, Some(dest::AMP_ATTACK)) => (OSCAIRN_ROLE_ATTACK, 0, 4, 1, OSCAIRN_FIELD_ATTACK),
        (_, Some(dest::AMP_DECAY)) => (OSCAIRN_ROLE_DECAY, 0, 4, 1, OSCAIRN_FIELD_DECAY),
        (_, Some(dest::AMP_RELEASE)) => (OSCAIRN_ROLE_RELEASE, 0, 4, 1, OSCAIRN_FIELD_RELEASE),
        (_, Some(dest::CUTOFF2 | dest::FEG_DEPTH2 | dest::RESO2)) => group(5), // filter 2 has no role of its own
        _ => role(0, 0),
    };
    // (the bindings' enums are i32 on some platforms)
    #[allow(clippy::unnecessary_cast)]
    {
        (h.role, h.priority, h.group, h.view, h.field) = (hint.0 as u32, hint.1, hint.2, hint.3, hint.4 as u32);
        if matches!(id as usize, SWITCH1 | SWITCH2 | FOOT_SWITCH) {
            h.widget = oscairn_widget::OSCAIRN_WIDGET_SWITCH as u32;
        }
    }
    true
}
static UI: oscairn_plugin_ui = oscairn_plugin_ui {
    param_hint: Some(ui_hint),
    algorithm: None,
    seconds: None,
    tab_count: None,
    tab: None,
    param_tab: None,
    value_icon: None,
};

// ---- state, sound contexts and snapshots --------------------------------------------------------

unsafe extern "C" fn state_save(p: *const clap_plugin, stream: *const clap_ostream) -> bool {
    write_all(stream, &unsafe { this(p) }.save())
}
unsafe extern "C" fn state_load(p: *const clap_plugin, stream: *const clap_istream) -> bool {
    read_all(stream).is_some_and(|data| unsafe { this(p) }.load(&data))
}
static STATE: clap_plugin_state = clap_plugin_state {
    save: Some(state_save),
    load: Some(state_load),
};

unsafe extern "C" fn snapshot_save(p: *const clap_plugin, stream: *const clap_ostream) -> bool {
    write_all(stream, &unsafe { this(p) }.save_snapshot())
}
unsafe extern "C" fn snapshot_load(p: *const clap_plugin, stream: *const clap_istream) -> bool {
    read_all(stream).is_some_and(|data| unsafe { this(p) }.load_snapshot(&data))
}
static SNAPSHOT: clap_plugin_state = clap_plugin_state {
    save: Some(snapshot_save),
    load: Some(snapshot_load),
};

unsafe extern "C" fn contexts_capacity(_: *const clap_plugin) -> u32 {
    SLOTS as u32
}
unsafe extern "C" fn contexts_get(p: *const clap_plugin, slot: u32, info: *mut oscairn_sound_context_info) -> bool {
    let context = unsafe { this(p) }.context(slot as usize);
    let (Some(info), Some((c, name))) = (unsafe { info.as_mut() }, context) else {
        return false;
    };
    info.id = c.id.load(Relaxed);
    info.name.fill(0);
    copy(name, &mut info.name);
    info.selected_channels = c.channels.load(Relaxed) as _;
    info.active_voices = c.notes.load(Relaxed);
    info.idle = c.users.load(Acquire) == 0;
    true
}
unsafe extern "C" fn contexts_prepare(
    p: *const clap_plugin,
    name: *const c_char,
    values: *const oscairn_sound_parameter,
    count: u32,
    patch: *const c_char,
    _: *const oscairn_asset_ref,
    message: *mut c_char,
    capacity: u32,
) -> u32 {
    let prepare = || {
        if name.is_null() {
            return Err("invalid sound name".into());
        }
        if values.is_null() && count != 0 {
            return Err("invalid parameter".into());
        }
        let patch = match patch.is_null() {
            true => None,
            false => Some(unsafe { text(patch) }.ok_or("line 1: not UTF-8")?),
        };
        let values = unsafe { array(values.cast_mut(), count as usize) };
        unsafe { this(p) }.prepare(unsafe { CStr::from_ptr(name) }.to_bytes(), values, patch)
    };
    prepare()
        .inspect_err(|why| Message(message, capacity).say(why))
        .unwrap_or(CLAP_INVALID_ID)
}
unsafe extern "C" fn contexts_select(p: *const clap_plugin, id: u32, channel: i16) -> bool {
    unsafe { this(p) }.select(id, channel)
}
unsafe extern "C" fn contexts_discard(p: *const clap_plugin, id: u32) -> bool {
    unsafe { this(p) }.discard(id)
}
struct Contexts(oscairn_plugin_sound_contexts);
// SAFETY: a table of functions and a pointer to a static table
unsafe impl Sync for Contexts {}
static CONTEXTS: Contexts = Contexts(oscairn_plugin_sound_contexts {
    capacity: Some(contexts_capacity),
    get: Some(contexts_get),
    prepare: Some(contexts_prepare),
    select: Some(contexts_select),
    discard: Some(contexts_discard),
    state: &SNAPSHOT,
    prepare_preset: None,
});

unsafe extern "C" fn snapshots_prepare(
    p: *const clap_plugin,
    stream: *const clap_istream,
    selected: *mut u32,
    message: *mut c_char,
    capacity: u32,
) -> bool {
    let prepare = || {
        if stream.is_null() || selected.is_null() {
            return Err("invalid arguments");
        }
        let ids = unsafe { this(p) }.prepare_snapshot(&read_all(stream).ok_or("invalid snapshot")?)?;
        // SAFETY: the host gives 16
        unsafe { array(selected, 16) }.copy_from_slice(&ids);
        Ok(())
    };
    prepare().inspect_err(|why| Message(message, capacity).say(why)).is_ok()
}
unsafe extern "C" fn snapshots_ring_out(p: *const clap_plugin, buffer: *const clap_audio_buffer) {
    let buffer = unsafe { buffer.as_ref() }.filter(|b| b.channel_count >= 4 && !b.data32.is_null());
    // SAFETY: at least four channels
    let channels = buffer.map(|b| core::array::from_fn(|c| unsafe { *b.data32.add(c) }));
    unsafe { this(p).audio() }.ring = channels.filter(|c: &[*mut f32; 4]| c.iter().all(|c| !c.is_null()));
}
unsafe extern "C" fn snapshots_choke_retiring(p: *const clap_plugin) -> bool {
    unsafe { this(p) }.shared.request_choke()
}
unsafe extern "C" fn snapshots_save_sound(p: *const clap_plugin, id: u32, stream: *const clap_ostream) -> bool {
    unsafe { this(p) }
        .save_sound(id)
        .is_some_and(|data| write_all(stream, &data))
}
unsafe extern "C" fn snapshots_values(
    p: *const clap_plugin,
    id: u32,
    out: *mut oscairn_sound_parameter,
    n: u32,
) -> u32 {
    let Some(values) = (unsafe { this(p) }).values_of(id) else {
        return 0;
    };
    let out = unsafe { array(out, n as usize) };
    for (id, (out, value)) in out.iter_mut().zip(values).enumerate() {
        *out = oscairn_sound_parameter {
            id: id as u32,
            value: value.into(),
        };
    }
    COUNT as u32
}
unsafe extern "C" fn snapshots_context_bus_count(_: *const clap_plugin) -> u32 {
    SLOTS as u32
}
unsafe extern "C" fn snapshots_context_outputs(p: *const clap_plugin, buffers: *const clap_audio_buffer, count: u32) {
    let n = if buffers.is_null() {
        0
    } else {
        (count as usize).min(SLOTS)
    };
    unsafe { this(p).audio() }.context_outputs = if n == 0 { (core::ptr::null(), 0) } else { (buffers, n) };
}
static SNAPSHOTS: oscairn_plugin_sound_snapshots = oscairn_plugin_sound_snapshots {
    prepare: Some(snapshots_prepare),
    ring_out: Some(snapshots_ring_out),
    choke_retiring: Some(snapshots_choke_retiring),
    save_sound: Some(snapshots_save_sound),
    sound_values: Some(snapshots_values),
    context_bus_count: Some(snapshots_context_bus_count),
    context_outputs: Some(snapshots_context_outputs),
};

// ---- voice budget and memory --------------------------------------------------------------------

unsafe extern "C" fn budget_honors_volume(_: *const clap_plugin) -> bool {
    true
}
unsafe extern "C" fn budget_set_limits(
    p: *const clap_plugin,
    limit: u32,
    list: *const oscairn_voice_budget_context,
    n: u32,
) {
    let list = unsafe { array(list.cast_mut(), n as usize) };
    unsafe { this(p).audio() }.limits.set(limit, list);
}
unsafe extern "C" fn budget_active_voices(p: *const clap_plugin, cost: *mut f64) -> u32 {
    let p = unsafe { this(p) };
    if let Some(cost) = unsafe { cost.as_mut() } {
        // one note's estimate, before any has sounded: the costliest of the sounds in use
        *cost = p.shared.slots.iter().map(|s| s.note_micros()).fold(0.0, f64::max);
    }
    unsafe { p.audio() }.active_voices()
}
unsafe extern "C" fn budget_notes(p: *const clap_plugin, out: *mut oscairn_voice_budget_note, n: u32) -> u32 {
    unsafe { this(p).audio().report_notes(array(out, n as usize)) }
}
unsafe extern "C" fn budget_importance(
    p: *const clap_plugin,
    out: *mut oscairn_voice_budget_importance,
    n: u32,
) -> u32 {
    let p = unsafe { this(p) };
    unsafe { p.audio().report_importance(&p.shared, array(out, n as usize)) }
}
static BUDGET: oscairn_plugin_voice_budget = oscairn_plugin_voice_budget {
    honors_volume: Some(budget_honors_volume),
    set_limits: Some(budget_set_limits),
    active_voices: Some(budget_active_voices),
    notes: Some(budget_notes),
    importance: Some(budget_importance),
};

// Everything is allocated with the instance, but for the tables, which the process's first instance builds and the others share (each
// declares them); a context is declared at the size of its patch.
unsafe extern "C" fn memory_estimate(p: *const clap_plugin, _: f64, _: u32, out: *mut oscairn_memory) -> bool {
    let Some(out) = (unsafe { out.as_mut() }) else {
        return false;
    };
    *out = oscairn_memory {
        shared_bytes: (size_of::<Plugin>()
            + crate::shared::STAGED_BYTES
            + size_of::<va_core::engine::Core>()
            + va_core::tables::BYTES
            + unsafe { this(p) }.model_list_bytes()) as u64,
        context_bytes: size_of::<va_core::patch::Patch>() as u64,
        asset_bytes: 0,
    };
    true
}
unsafe extern "C" fn memory_current(p: *const clap_plugin, out: *mut oscairn_memory) -> bool {
    unsafe { memory_estimate(p, 0.0, 0, out) }
}
static MEMORY: oscairn_plugin_memory = oscairn_plugin_memory {
    estimate: Some(memory_estimate),
    current: Some(memory_current),
};

// ---- factory and entry --------------------------------------------------------------------------

unsafe extern "C" fn factory_count(_: *const clap_plugin_factory) -> u32 {
    1
}

unsafe extern "C" fn factory_descriptor(_: *const clap_plugin_factory, i: u32) -> *const clap_plugin_descriptor {
    if i == 0 {
        &DESCRIPTOR
    } else {
        core::ptr::null()
    }
}

unsafe extern "C" fn factory_create(
    _: *const clap_plugin_factory,
    host: *const clap_host,
    id: *const c_char,
) -> *const clap_plugin {
    if id.is_null() || unsafe { CStr::from_ptr(id) } != PLUGIN_ID {
        return core::ptr::null();
    }
    let i = Box::new(Instance {
        clap: clap_plugin {
            desc: &DESCRIPTOR,
            plugin_data: core::ptr::null_mut(),
            init: Some(init),
            destroy: Some(destroy),
            activate: Some(activate),
            deactivate: Some(deactivate),
            start_processing: Some(start_processing),
            stop_processing: Some(stop_processing),
            reset: Some(reset),
            process: Some(process),
            get_extension: Some(get_extension),
            on_main_thread: Some(on_main_thread),
        },
        plugin: Plugin::new(host),
    });
    Box::into_raw(i).cast_const().cast()
}

static FACTORY: clap_plugin_factory = clap_plugin_factory {
    get_plugin_count: Some(factory_count),
    get_plugin_descriptor: Some(factory_descriptor),
    create_plugin: Some(factory_create),
};

unsafe extern "C" fn entry_init(path: *const c_char) -> bool {
    if let Some(p) = unsafe { text(path) } {
        let _ = PLUGIN_PATH.set(PathBuf::from(p));
    }
    true
}

unsafe extern "C" fn entry_deinit() {}

unsafe extern "C" fn entry_factory(id: *const c_char) -> *const c_void {
    if !id.is_null() && unsafe { CStr::from_ptr(id) } == CLAP_PLUGIN_FACTORY_ID {
        (&FACTORY as *const clap_plugin_factory).cast()
    } else {
        core::ptr::null()
    }
}

#[allow(non_upper_case_globals)]
#[no_mangle]
pub static clap_entry: clap_plugin_entry = clap_plugin_entry {
    clap_version: CLAP_VERSION,
    init: Some(entry_init),
    deinit: Some(entry_deinit),
    get_factory: Some(entry_factory),
};
