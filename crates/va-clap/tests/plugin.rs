// SPDX-License-Identifier: AGPL-3.0-or-later
//! The plugin through its CLAP entry, on every platform `cargo test` runs on: each saved state of a published version, and each patch of
//! `tools/cost/plans`, renders as the last C++ version (0.16.1) rendered it, and `process` never allocates.
//!
//! `goldens/*.f32` hold every 31st frame (left, right; float32, little endian) of that version's macOS arm64 build. After an intended change
//! of the sound, `VA_WRITE_GOLDENS=1 cargo test --release -p va-clap --test plugin` writes this build's in their place.
use oscairn_clap_sys::clap_sys::{
    audio_buffer::clap_audio_buffer,
    events::*,
    ext::audio_ports::{clap_audio_port_info, clap_plugin_audio_ports, CLAP_AUDIO_PORT_IS_MAIN, CLAP_EXT_AUDIO_PORTS},
    factory::plugin_factory::*,
    host::clap_host,
    plugin::clap_plugin,
    process::*,
    stream::clap_istream,
    version::CLAP_VERSION,
};
use oscairn_clap_sys::{
    ids, oscairn_memory, oscairn_plugin_memory, oscairn_plugin_sound_contexts, oscairn_plugin_sound_snapshots,
    oscairn_plugin_voice_budget, oscairn_voice_budget_context,
};
use std::alloc::{GlobalAlloc, Layout, System};
use std::cell::Cell;
use std::ffi::{c_char, c_void, CStr, CString};
use std::path::{Path, PathBuf};
use va_clap::{clap_entry, PLUGIN_ID};

const BLOCK: usize = 128;

/// Counts the allocations of the thread that asks.
struct CountingAlloc;
thread_local!(static ALLOCATIONS: Cell<Option<u32>> = const { Cell::new(None) });
fn count() {
    ALLOCATIONS.with(|n| n.set(n.get().map(|n| n + 1)));
}
// SAFETY: the system's allocator, counted
unsafe impl GlobalAlloc for CountingAlloc {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        count();
        unsafe { System.alloc(layout) }
    }
    unsafe fn dealloc(&self, p: *mut u8, layout: Layout) {
        count();
        unsafe { System.dealloc(p, layout) }
    }
}
#[global_allocator]
static ALLOCATOR: CountingAlloc = CountingAlloc;

enum Event {
    Note(clap_event_note),
    Midi(clap_event_midi),
    Value(clap_event_param_value),
}
fn header<T>(time: usize, type_: u16) -> clap_event_header {
    clap_event_header {
        size: size_of::<T>() as u32,
        time: time as u32,
        space_id: CLAP_CORE_EVENT_SPACE_ID,
        type_,
        flags: 0,
    }
}
fn note(time: usize, type_: u16, key: i16, velocity: f64) -> Event {
    let header = header::<clap_event_note>(time, type_);
    Event::Note(clap_event_note {
        header,
        note_id: key.into(),
        port_index: 0,
        channel: 0,
        key,
        velocity,
    })
}
fn on(time: usize, key: i16, velocity: f64) -> Event {
    note(time, CLAP_EVENT_NOTE_ON, key, velocity)
}
fn off(time: usize, key: i16) -> Event {
    note(time, CLAP_EVENT_NOTE_OFF, key, 0.0)
}
fn midi(time: usize, data: [u8; 3]) -> Event {
    Event::Midi(clap_event_midi {
        header: header::<clap_event_midi>(time, CLAP_EVENT_MIDI),
        port_index: 0,
        data,
    })
}
fn value(time: usize, param_id: u32, value: f64) -> Event {
    let header = header::<clap_event_param_value>(time, CLAP_EVENT_PARAM_VALUE);
    let cookie = std::ptr::null_mut();
    Event::Value(clap_event_param_value {
        header,
        param_id,
        cookie,
        note_id: -1,
        port_index: -1,
        channel: -1,
        key: -1,
        value,
    })
}
unsafe extern "C" fn events_size(list: *const clap_input_events) -> u32 {
    let events: &&[Event] = unsafe { &*(*list).ctx.cast() };
    events.len() as u32
}
unsafe extern "C" fn events_get(list: *const clap_input_events, i: u32) -> *const clap_event_header {
    match unsafe { &(&*(*list).ctx.cast::<&[Event]>())[i as usize] } {
        Event::Note(e) => (&raw const *e).cast(),
        Event::Midi(e) => (&raw const *e).cast(),
        Event::Value(e) => (&raw const *e).cast(),
    }
}
/// Counts the notes that end.
unsafe extern "C" fn events_push(list: *const clap_output_events, event: *const clap_event_header) -> bool {
    unsafe { *(*list).ctx.cast::<u32>() += u32::from((*event).type_ == CLAP_EVENT_NOTE_END) };
    true
}
unsafe extern "C" fn read(stream: *const clap_istream, to: *mut c_void, size: u64) -> i64 {
    let data = unsafe { &mut *(*stream).ctx.cast::<&[u8]>() };
    let n = data.len().min(size as usize);
    unsafe { to.cast::<u8>().copy_from_nonoverlapping(data.as_ptr(), n) };
    *data = &data[n..];
    n as i64
}
unsafe extern "C" fn no_extension(_: *const clap_host, _: *const c_char) -> *const c_void {
    std::ptr::null()
}
unsafe extern "C" fn nothing(_: *const clap_host) {}

struct Host {
    plugin: *const clap_plugin,
    left: [f32; BLOCK],
    right: [f32; BLOCK],
    ended: u32,
    _host: Box<clap_host>,
}
impl Host {
    fn new() -> Host {
        let host = Box::new(clap_host {
            clap_version: CLAP_VERSION,
            host_data: std::ptr::null_mut(),
            name: c"tests".as_ptr(),
            vendor: c"".as_ptr(),
            url: c"".as_ptr(),
            version: c"1".as_ptr(),
            get_extension: Some(no_extension),
            request_restart: Some(nothing),
            request_process: Some(nothing),
            request_callback: Some(nothing),
        });
        let plugin = unsafe {
            clap_entry.init.unwrap()(c"".as_ptr());
            let factory =
                clap_entry.get_factory.unwrap()(CLAP_PLUGIN_FACTORY_ID.as_ptr()).cast::<clap_plugin_factory>();
            let plugin = (*factory).create_plugin.unwrap()(factory, &*host, PLUGIN_ID.as_ptr());
            assert!((*plugin).init.unwrap()(plugin) && (*plugin).activate.unwrap()(plugin, 48000.0, 1, 4096));
            plugin
        };
        Host {
            plugin,
            left: [0.0; BLOCK],
            right: [0.0; BLOCK],
            ended: 0,
            _host: host,
        }
    }
    /// A table of the plugin's (static data).
    fn extension<T: 'static>(&self, id: &CStr) -> &'static T {
        unsafe { &*(*self.plugin).get_extension.unwrap()(self.plugin, id.as_ptr()).cast::<T>() }
    }
    fn contexts(&self) -> &'static oscairn_plugin_sound_contexts {
        self.extension(ids::OSCAIRN_EXT_SOUND_CONTEXTS)
    }
    /// Loads a sound-contexts snapshot.
    fn load(&mut self, mut state: &[u8]) -> bool {
        let stream = clap_istream {
            ctx: (&raw mut state).cast(),
            read: Some(read),
        };
        unsafe { (*self.contexts().state).load.unwrap()(self.plugin, &stream) }
    }
    /// Plays a patch on every channel from the next block on.
    fn play(&mut self, patch: &str) -> u32 {
        let (patch, contexts, none) = (CString::new(patch).unwrap(), self.contexts(), std::ptr::null());
        unsafe {
            let prepare = contexts.prepare.unwrap();
            let id = prepare(
                self.plugin,
                c"test".as_ptr(),
                none,
                0,
                patch.as_ptr(),
                std::ptr::null(),
                std::ptr::null_mut(),
                0,
            );
            assert!(contexts.select.unwrap()(self.plugin, id, -1), "{patch:?}");
            id
        }
    }
    /// One block; the allocations it made.
    fn block(&mut self, mut events: &[Event]) -> u32 {
        let mut channels = [self.left.as_mut_ptr(), self.right.as_mut_ptr()];
        let mut output = clap_audio_buffer {
            data32: channels.as_mut_ptr(),
            data64: std::ptr::null_mut(),
            channel_count: 2,
            latency: 0,
            constant_mask: 0,
        };
        let (size, get) = (Some(events_size as _), Some(events_get as _));
        let in_events = clap_input_events {
            ctx: (&raw mut events).cast(),
            size,
            get,
        };
        let out_events = clap_output_events {
            ctx: (&raw mut self.ended).cast(),
            try_push: Some(events_push),
        };
        let process = clap_process {
            steady_time: -1,
            frames_count: BLOCK as u32,
            transport: std::ptr::null(),
            audio_inputs: std::ptr::null(),
            audio_outputs: &mut output,
            audio_inputs_count: 0,
            audio_outputs_count: 1,
            in_events: &in_events,
            out_events: &out_events,
        };
        ALLOCATIONS.set(Some(0));
        let status = unsafe { (*self.plugin).process.unwrap()(self.plugin, &process) };
        let allocations = ALLOCATIONS.take().unwrap();
        assert_ne!(status, CLAP_PROCESS_ERROR);
        allocations
    }
}
impl Drop for Host {
    fn drop(&mut self) {
        unsafe { (*self.plugin).destroy.unwrap()(self.plugin) };
    }
}

fn root() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../..")
}
fn files(folder: &Path) -> Vec<PathBuf> {
    let mut files: Vec<_> = std::fs::read_dir(folder).unwrap().map(|f| f.unwrap().path()).collect();
    files.sort();
    files
}

/// Two notes from `key` up, the mod wheel, a release: the sound against the golden of this name.
fn compare(host: &mut Host, name: &str, key: i16) {
    let mut samples = Vec::new();
    for block in 0..240 {
        host.block(&match block {
            0 => vec![on(0, key, 0.8)],
            20 => vec![on(50, key + 7, 0.5)],
            40 => vec![midi(9, [0xb0, 1, 100])],
            100 => vec![off(77, key)],
            _ => vec![],
        });
        let first = (block * BLOCK).next_multiple_of(31) - block * BLOCK;
        samples.extend((first..BLOCK).step_by(31).flat_map(|i| [host.left[i], host.right[i]]));
    }
    let file = Path::new(env!("CARGO_MANIFEST_DIR")).join(format!("tests/goldens/{name}.f32"));
    if std::env::var_os("VA_WRITE_GOLDENS").is_some() {
        return std::fs::write(file, samples.iter().flat_map(|x| x.to_le_bytes()).collect::<Vec<u8>>()).unwrap();
    }
    let golden = std::fs::read(&file).unwrap_or_else(|e| panic!("{}: {e}", file.display()));
    let golden: Vec<f32> = golden
        .chunks_exact(4)
        .map(|x| f32::from_le_bytes(x.try_into().unwrap()))
        .collect();
    assert_eq!(golden.len(), samples.len(), "{name}");
    let peak = golden.iter().fold(0f32, |m, x| m.max(x.abs()));
    let error = golden.iter().zip(&samples).fold(0f32, |m, (a, b)| m.max((a - b).abs()));
    println!("{name}: peak {peak:.3}, largest difference {error:.1e}");
    assert!(
        peak > 0.01 && error <= TOLERANCE,
        "{name}: off by {error} (peak {peak})"
    );
}
/// The goldens' own target rounds as they do, but for the fused operations the C++ compiler chose (5e-7 at most). SSE2 and one voice a lane
/// round differently, as the C++ core did there: 2.6e-4 at most, on the edges of an unfiltered saw.
const TOLERANCE: f32 = if cfg!(all(target_arch = "aarch64", not(feature = "scalar"))) {
    5e-6
} else {
    1e-3
};

#[test]
fn every_saved_state_plays_as_it_did() {
    let mut opened = 0;
    for version in files(&root().join("tests/states")).iter().filter(|d| d.is_dir()) {
        for state in files(version) {
            let mut host = Host::new();
            assert!(
                host.load(&std::fs::read(&state).unwrap()),
                "{} does not open",
                state.display()
            );
            // (the states of one name are one sound in every version)
            compare(
                &mut host,
                &format!("state-{}", state.file_stem().unwrap().display()),
                48,
            );
            opened += 1;
        }
    }
    assert!(opened >= 42);
}

#[test]
fn every_plan_plays_as_it_did() {
    for patch in files(&root().join("tools/cost/plans")) {
        let mut host = Host::new();
        host.play(&std::fs::read_to_string(&patch).unwrap());
        compare(&mut host, &format!("plan-{}", patch.file_stem().unwrap().display()), 84);
    }
}

#[test]
fn a_null_extension_id_is_no_extension() {
    let host = Host::new();
    assert!(unsafe { (*host.plugin).get_extension.unwrap()(host.plugin, std::ptr::null()) }.is_null());
}

#[test]
fn fits_in_512k_stack() {
    let handle = std::thread::Builder::new()
        .stack_size(512 * 1024)
        .spawn(|| {
            for version in ["0.18.2", "0.18.3", "0.18.4"] {
                for state in files(&root().join("tests/states").join(version)) {
                    let mut host = Host::new();
                    assert!(
                        host.load(&std::fs::read(&state).unwrap()),
                        "{} does not open",
                        state.display()
                    );
                    host.block(&[on(0, 48, 0.8)]);
                    host.block(&[off(64, 48)]);
                    host.block(&[]);
                }
            }
        })
        .unwrap();
    handle.join().unwrap();
}

#[test]
fn the_declared_memory_has_the_engine_and_the_tables() {
    let host = Host::new();
    let table: &oscairn_plugin_memory = host.extension(ids::OSCAIRN_EXT_MEMORY);
    let mut declared: oscairn_memory = unsafe { std::mem::zeroed() };
    assert!(unsafe { table.current.unwrap()(host.plugin, &mut declared) });
    let known = size_of::<va_core::engine::Core>() + size_of_val(va_core::tables::band_tables());
    assert!(
        declared.shared_bytes > known as u64,
        "{} of {known}",
        declared.shared_bytes
    );
}

#[test]
fn process_never_allocates() {
    ALLOCATIONS.set(Some(0));
    drop(std::hint::black_box(Box::new(1)));
    assert_eq!(ALLOCATIONS.take(), Some(2), "the counter counts");
    let mut host = Host::new();
    let mut allocations = host.block(&[]);
    for patch in files(&root().join("tools/cost/plans")) {
        let id = host.play(&std::fs::read_to_string(&patch).unwrap());
        for i in 0..80i16 {
            let key = 84 + i % 12;
            allocations += host.block(&[
                on(3, key, 0.7),
                midi(20, [0xb0, 1, (i as u8 * 5) & 127]),
                midi(21, [0xe0, 0, i as u8]),
                midi(22, [0xa0, key as u8, 90]),
                value(40, 18, f64::from(i) * 12.0),
                off(100, key - i % 3),
            ]);
        }
        let budget: &oscairn_plugin_voice_budget = host.extension(ids::OSCAIRN_EXT_VOICE_BUDGET_DRAFT_2);
        let limits = oscairn_voice_budget_context {
            context: id,
            limit: 2,
            reserve: 0,
            priority: 3,
            flags: 0,
        };
        unsafe { budget.set_limits.unwrap()(host.plugin, 3, &limits, 1) }; // the notes past it fade out
        allocations += host.block(&[on(0, 90, 1.0)]);
        unsafe { budget.set_limits.unwrap()(host.plugin, 0, std::ptr::null(), 0) };
        allocations += host.block(&[midi(0, [0xb0, 120, 0])]) + host.block(&[]) + host.block(&[]);
        // the default sound again, so that this one's slot is free for the next
        unsafe { host.contexts().select.unwrap()(host.plugin, 0, -1) };
        allocations += host.block(&[]);
        assert!(unsafe { host.contexts().discard.unwrap()(host.plugin, id) });
    }
    assert_eq!(allocations, 0);
    assert!(host.ended > 500, "{} notes ended", host.ended);
}

/// A static filter keeps its coefficients from step to step; a sound loaded under a held note must not keep the old filter's.
#[test]
fn a_sound_loaded_under_a_note_computes_its_filters_again() {
    use va_core::{engine::Core, patch::Patch, sound::ModelParams};
    let sound = |kind: i32| {
        let text = format!(
            "vcore-patch/1 Osc1OscillatorOutLevel=300 Filter1FilterType={kind} Filter1FilterCutoff=600 Filter1FilterResonance=100 AmplitudeEGSustainLevel=256"
        );
        Patch::parse(&text).unwrap()
    };
    let play = |first: i32| {
        let mut memory = Box::new_uninit();
        let core = Core::new_in(&mut memory);
        core.prepare(48000.0);
        core.load(0, &sound(first), &ModelParams::default());
        core.note_on(0, 0, 0, 48, 1.0);
        core.set_gain(0, 1.0, 0.0);
        core.render_mix(&mut [0.0; 128], &mut [0.0; 128]);
        core.load(0, &sound(5), &ModelParams::default());
        let mut left = [0.0f32; 128];
        for _ in 0..800 {
            left.fill(0.0);
            core.render_mix(&mut left, &mut [0.0; 128]);
        }
        left
    };
    let (kept, changed) = (play(5), play(1));
    let peak = kept.iter().fold(0.0f32, |m, x| m.max(x.abs()));
    let off = kept.iter().zip(&changed).fold(0.0f32, |m, (a, b)| m.max((a - b).abs()));
    assert!(peak > 1e-3 && off < 0.01 * peak, "{off} off at a peak of {peak}");
}

/// All 4 curated Roland `.ova-model` files load cleanly and render finite, non-silent, pairwise distinct audio
/// (with stereo BBD spread on chorus-enabled models).
#[test]
fn roland_models_render_distinct_audio() {
    use std::path::Path;
    use va_clap::model;
    use va_core::{engine::Core, patch::Patch};

    let dir = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../Models-Roland");
    let mut refused = Vec::new();
    let models = model::list(&[dir], &mut refused);
    assert!(refused.is_empty(), "refused: {refused:?}");
    assert_eq!(models.len(), 5, "built-in + 4 Roland models");

    let patch = Patch::parse(
        "vcore-patch/1 Osc1OscillatorOutLevel=380 Filter1FilterType=1 Filter1FilterCutoff=680 Filter1FilterResonance=110 AmplitudeEGAttackTime=80 AmplitudeEGDecayTime=150 AmplitudeEGSustainLevel=320",
    )
    .unwrap();

    let mut renders: Vec<(String, Vec<f32>, Vec<f32>, bool)> = Vec::new();
    for m in &models {
        let mut memory = Box::new_uninit();
        let core = Core::new_in(&mut memory);
        core.prepare(48000.0);
        core.load(0, &patch, &m.params);
        core.set_gain(0, 1.0, 0.0);
        core.note_on(0, 0, 0, 48, 0.9);
        let mut left = vec![0.0f32; 4800];
        let mut right = vec![0.0f32; 4800];
        core.render_mix(&mut left, &mut right);
        let peak_l = left.iter().fold(0.0f32, |acc, &x| {
            assert!(x.is_finite(), "{}: non-finite sample", m.id);
            acc.max(x.abs())
        });
        assert!(peak_l > 1e-3, "{}: silent output ({peak_l})", m.id);
        let stereo_diff = left
            .iter()
            .zip(&right)
            .fold(0.0f32, |acc, (&l, &r)| acc.max((l - r).abs()));
        if m.params.chorus_mix > 0.0 {
            assert!(stereo_diff > 1e-3, "{}: expected stereo BBD spread", m.id);
        } else {
            assert!(stereo_diff == 0.0, "{}: dry model should stay centered", m.id);
        }
        renders.push((m.id.clone(), left, right, m.params.chorus_mix > 0.0));
    }

    for i in 0..renders.len() {
        for j in (i + 1)..renders.len() {
            let diff = renders[i]
                .1
                .iter()
                .zip(&renders[j].1)
                .fold(0.0f32, |acc, (&a, &b)| acc.max((a - b).abs()));
            assert!(
                diff > 1e-3,
                "models {} and {} rendered nearly identical audio ({diff})",
                renders[i].0,
                renders[j].0
            );
        }
    }
}

#[test]
fn draft_5_context_outputs_route_outside_clap_ports_and_fall_back_to_main() {
    let mut host = Host::new();

    // CLAP audio_ports exposes ONLY Main (port 0).
    let ports: &clap_plugin_audio_ports = host.extension(CLAP_EXT_AUDIO_PORTS);
    assert_eq!(unsafe { ports.count.unwrap()(host.plugin, true) }, 0);
    assert_eq!(unsafe { ports.count.unwrap()(host.plugin, false) }, 1);
    let mut info: clap_audio_port_info = unsafe { std::mem::zeroed() };
    assert!(unsafe { ports.get.unwrap()(host.plugin, 0, false, &mut info) });
    assert_eq!(info.id, 0);
    assert_eq!(info.channel_count, 2);
    assert_ne!(info.flags & CLAP_AUDIO_PORT_IS_MAIN, 0);
    assert_eq!(unsafe { CStr::from_ptr(info.name.as_ptr()) }, c"Main");
    assert!(!unsafe { ports.get.unwrap()(host.plugin, 1, false, &mut info) });

    // Both draft-5 and draft-4 IDs resolve to the same table; context_bus_count is 8.
    let snap: &oscairn_plugin_sound_snapshots = host.extension(ids::OSCAIRN_EXT_SOUND_SNAPSHOTS);
    let snap4: &oscairn_plugin_sound_snapshots = host.extension(ids::OSCAIRN_EXT_SOUND_SNAPSHOTS_DRAFT_4);
    assert!(std::ptr::eq(snap, snap4));
    assert_eq!(unsafe { snap.context_bus_count.unwrap()(host.plugin) }, 8);
    let set_ctx = snap.context_outputs.unwrap();

    // Set Output Bus (param 44) = 4 and start a note.
    let peak = |buf: &[f32]| buf.iter().fold(0.0f32, |m, &x| m.max(x.abs()));
    host.block(&[value(0, 44, 4.0), on(0, 60, 0.9)]);

    // 1. Explicit (null, 0) falls back to Main.
    unsafe { set_ctx(host.plugin, std::ptr::null(), 0) };
    let allocs = host.block(&[]);
    assert_eq!(allocs, 0);
    assert!(peak(&host.left) > 1e-3 && peak(&host.right) > 1e-3);

    // 2. Providing 4 context output buffers routes bus 4 to buffers[3] and leaves Main & buffers[0..3] silent.
    let mut ctx_l = [[0.0f32; BLOCK]; 4];
    let mut ctx_r = [[0.0f32; BLOCK]; 4];
    let mut ptrs: [[*mut f32; 2]; 4] = std::array::from_fn(|k| [ctx_l[k].as_mut_ptr(), ctx_r[k].as_mut_ptr()]);
    let bufs: [clap_audio_buffer; 4] = std::array::from_fn(|k| clap_audio_buffer {
        data32: ptrs[k].as_mut_ptr(),
        data64: std::ptr::null_mut(),
        channel_count: 2,
        latency: 0,
        constant_mask: 0,
    });
    unsafe { set_ctx(host.plugin, bufs.as_ptr(), bufs.len() as u32) };
    let allocs = host.block(&[]);
    assert_eq!(allocs, 0);
    assert_eq!(peak(&host.left), 0.0);
    assert_eq!(peak(&host.right), 0.0);
    for k in 0..3 {
        assert_eq!(peak(&ctx_l[k]), 0.0, "bus {} should be silent", k + 1);
        assert_eq!(peak(&ctx_r[k]), 0.0, "bus {} should be silent", k + 1);
    }
    assert!(peak(&ctx_l[3]) > 1e-3 && peak(&ctx_r[3]) > 1e-3);

    // 3. Subsequent block without context_outputs() reverts to Main (cleared after process()).
    let allocs = host.block(&[]);
    assert_eq!(allocs, 0);
    assert!(peak(&host.left) > 1e-3 && peak(&host.right) > 1e-3);

    // 4. Bus n > count (only 2 buffers provided for bus 4) falls back to Main.
    ctx_l.iter_mut().for_each(|b| b.fill(0.0));
    ctx_r.iter_mut().for_each(|b| b.fill(0.0));
    unsafe { set_ctx(host.plugin, bufs.as_ptr(), 2) };
    let allocs = host.block(&[]);
    assert_eq!(allocs, 0);
    assert!(peak(&host.left) > 1e-3 && peak(&host.right) > 1e-3);
    for k in 0..2 {
        assert_eq!(peak(&ctx_l[k]), 0.0);
        assert_eq!(peak(&ctx_r[k]), 0.0);
    }
}
