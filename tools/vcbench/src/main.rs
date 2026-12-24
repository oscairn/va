// SPDX-License-Identifier: AGPL-3.0-or-later
//! Bench, cost and render driver for the DSP core (crates/va-core), 128-frame blocks.
//!
//! ```text
//! vcbench render PATCH RATE SECONDS OUT.f32 EVENT...   stereo interleaved float32; events on@t:key:vel(0-127) off@t:key,
//!                                                       applied on their exact frame; also cc@t:number:value (the box
//!                                                       sources' MIDI controllers, as the plugin maps them) and pb@t:value
//!                                                       (14-bit, 8192 centre)
//! vcbench cg CASE WARM MEAS TSV                         one callgrind dump per measured block (tools/cost/cg.sh)
//! vcbench time [CPU]                                    thread-CPU and wall time per block for every case (also 8 held
//!                                                       voices of "probeA-boxes": the LFOs, 16 boxes, moving controllers;
//!                                                       and of "probeA-osc3" and "probeA-pwm")
//! vcbench bench                                         µs a block at 0, 8, 16 and 32 voices of six sounds and of five
//!                                                       together, rest + per voice, and a hash of each sound's output (equal hashes: the same bit for bit)
//! vcbench check                                         NaN/Inf/subnormal check over random notes (exit 1 on failure)
//! vcbench coverage PATCH                                what the patch uses that the core does not cover (exit 1 if any)
//! ```
//! CASE: rest | held N | pattern | shed N (N held voices choked in one block, 3 ms fade); at 48 kHz, probe A.
//! PATCH: a file with a vcore-patch/1 text, "probeA" for the built-in probe A patch, "probeA-boxes" (tools/cost/plans/9-*),
//! "probeA-osc3" (10-*) or "probeA-pwm" (11-*).
use std::fmt::Write as _;
use std::io::Write as _;
use std::mem::MaybeUninit;
use std::process::ExitCode;
use std::time::Instant;
use va_core::engine::{Core, MAX_VOICES};
use va_core::params::PARAM_DEFS;
use va_core::patch::{not_covered, Patch};
use va_core::sound::ModelParams;
use va_core::{IMPL, W};

/// Frames a block.
const B: usize = 128;

/// The time mode's box plan class: probe A with the three LFOs and 16 controller boxes (tools/cost/plans/9-*.patch).
const PROBE_A_BOXES: &str =
    "vcore-patch/1 UnisonDetune=7 UnisonSpread=2 FilterCutoffEGAttackTime=30 FilterCutoffEGDecayTime=117 \
    FilterCutoffEGSustainLevel=41 FilterCutoffEGReleaseTime=145 AmplitudeEGDecayTime=150 \
    AmplitudeEGSustainLevel=140 AmplitudeEGReleaseTime=145 Osc2OscillatorWave=2 Osc2OscillatorPitch=554 \
    Osc2OscillatorOutLevel=330 Osc3OscillatorWave=4 Osc3OscillatorOutLevel=0 Filter1FilterCutoff=636 \
    Filter1FilterCutoffEGDepth=257 Filter1FilterResonance=50 Filter2FilterControllerBox2Switch=0 \
    Filter2FilterControllerBox4Switch=0 PartPortamentoSwitch=0 PartAssignableKnob2Value=1023 \
    PartAssignableKnob3Value=473 PartAssignableKnob4Value=0 PartFEGDepth=65 PartFilterCutoffFrequency=63 \
    ZoneZoneOctaveShift=61 ZoneZoneNoteLimitLow=84 ZoneZoneNoteLimitHigh=96 Box1ControllerSetSwitch=1 \
    Box1ControllerSetSource=8 Box1ControllerSetDestination=143 Box1ControllerSetPolarity=1 \
    Box2ControllerSetSwitch=1 Box2ControllerSetSource=9 Box2ControllerSetDestination=140 \
    Box2ControllerSetPolarity=1 PitchLFOWave=3 PitchLFOSpeed=225 Osc1OscillatorPitchLFODepth=300 \
    Osc2OscillatorPitchLFODepth=300 Filter1FilterCutoffLFODepth=280 AmplitudeLevelLFODepth=160 AmplitudeLFOWave=3 \
    Box3ControllerSetSwitch=1 Box3ControllerSetSource=1 Box3ControllerSetDestination=124 \
    Box3ControllerSetRatio=136 Box3ControllerSetPolarity=0 Box3ControllerSetCurveParameter1=6 \
    Box4ControllerSetSwitch=1 Box4ControllerSetSource=0 Box4ControllerSetDestination=142 \
    Box4ControllerSetRatio=137 Box4ControllerSetPolarity=1 Box5ControllerSetSwitch=1 Box5ControllerSetSource=7 \
    Box5ControllerSetDestination=145 Box5ControllerSetRatio=138 Box5ControllerSetPolarity=0 \
    Box6ControllerSetSwitch=1 Box6ControllerSetSource=3 Box6ControllerSetDestination=136 \
    Box6ControllerSetRatio=139 Box6ControllerSetPolarity=1 Box6ControllerSetCurveParameter1=6 \
    Box7ControllerSetSwitch=1 Box7ControllerSetSource=6 Box7ControllerSetDestination=139 \
    Box7ControllerSetRatio=140 Box7ControllerSetPolarity=0 Box8ControllerSetSwitch=1 Box8ControllerSetSource=16 \
    Box8ControllerSetDestination=140 Box8ControllerSetRatio=136 Box8ControllerSetPolarity=1 \
    Box9ControllerSetSwitch=1 Box9ControllerSetSource=17 Box9ControllerSetDestination=141 \
    Box9ControllerSetRatio=137 Box9ControllerSetPolarity=0 Box9ControllerSetCurveParameter1=6 \
    Box10ControllerSetSwitch=1 Box10ControllerSetSource=10 Box10ControllerSetDestination=147 \
    Box10ControllerSetRatio=138 Box10ControllerSetPolarity=1 Box11ControllerSetSwitch=1 \
    Box11ControllerSetSource=11 Box11ControllerSetDestination=148 Box11ControllerSetRatio=139 \
    Box11ControllerSetPolarity=0 Box12ControllerSetSwitch=1 Box12ControllerSetSource=12 \
    Box12ControllerSetDestination=149 Box12ControllerSetRatio=140 Box12ControllerSetPolarity=1 \
    Box12ControllerSetCurveParameter1=6 Box13ControllerSetSwitch=1 Box13ControllerSetSource=1 \
    Box13ControllerSetDestination=124 Box13ControllerSetRatio=136 Box13ControllerSetPolarity=0 \
    Box14ControllerSetSwitch=1 Box14ControllerSetSource=1 Box14ControllerSetDestination=142 \
    Box14ControllerSetRatio=137 Box14ControllerSetPolarity=1 Box15ControllerSetSwitch=1 Box15ControllerSetSource=0 \
    Box15ControllerSetDestination=143 Box15ControllerSetRatio=138 Box15ControllerSetPolarity=0 \
    Box15ControllerSetCurveParameter1=6 Box16ControllerSetSwitch=1 Box16ControllerSetSource=7 \
    Box16ControllerSetDestination=136 Box16ControllerSetRatio=139 Box16ControllerSetPolarity=1";
/// The time mode's other plan classes (tools/cost/plans/10-*, 11-*): probe A with a third oscillator, and with a pulse width LFO.
const OSC3: &str = " Osc3OscillatorWave=4 Osc3OscillatorOutLevel=300";
const PWM: &str = " Osc2OscillatorPulseWidth=61 Osc2OscillatorPulseWidthLFODepth=160 Osc2OscillatorLFOWave=3 \
    Osc2OscillatorLFOSpeed=150";

/// The "probe A" patch, from the strings of tools/probeA.inc (shared with the C++ host tools).
fn probe_a() -> String {
    include_str!("../../probeA.inc")
        .lines()
        .filter_map(|l| l.trim().strip_prefix('"')?.strip_suffix('"'))
        .collect()
}

type Result<T> = std::result::Result<T, String>;

fn load_patch(name: &str) -> Result<Patch> {
    let text = match name {
        "probeA" => probe_a(),
        "probeA-boxes" => PROBE_A_BOXES.into(),
        "probeA-osc3" => probe_a() + OSC3,
        "probeA-pwm" => probe_a() + PWM,
        file => std::fs::read_to_string(file).map_err(|e| format!("cannot open {file}: {e}"))?,
    };
    Patch::parse(&text).map_err(|e| format!("patch: {e}"))
}

#[derive(Clone, Copy)]
enum What {
    On { key: i32, velocity: f32 },
    Off { key: i32 },
    Controller { number: i32, value: i32 },
    Bend(i32),
}
#[derive(Clone, Copy)]
struct Event {
    frame: usize,
    what: What,
}

/// The engine with voice slots assigned in order (a stand-in for the shell's allocation).
struct Host {
    core: Box<MaybeUninit<Core>>,
    key_of: [i32; MAX_VOICES],
    left: [f32; B],
    right: [f32; B],
}
impl Host {
    fn new(patch: &Patch, sample_rate: f64) -> Host {
        let mut core = Box::new_uninit();
        let c = Core::new_in(&mut core);
        c.prepare(sample_rate);
        c.load(0, patch, &ModelParams::default());
        c.set_gain(0, 1.0, 0.0);
        Host {
            core,
            key_of: [-1; MAX_VOICES],
            left: [0.0; B],
            right: [0.0; B],
        }
    }
    fn core(&mut self) -> &mut Core {
        // SAFETY: `new` initialized it
        unsafe { self.core.assume_init_mut() }
    }
    fn apply(&mut self, what: What) {
        match what {
            What::Bend(x) => self
                .core()
                .set_pitch_bend(0, (x - 8192) as f32 / if x > 8192 { 8191.0 } else { 8192.0 }),
            What::Controller { number, value } => {
                let x = value as f32 / 127.0;
                match number {
                    1 => self.core().set_controller(0, 1, x),
                    2 => self.core().set_controller(0, 7, x),
                    11 => self.core().set_controller(0, 3, x),
                    // the ribbon and the switches are the sound's own controls (the plugin's parameters); here the reference's CCs
                    // drive them
                    16 => self.core().set_panel(0, 6, x),
                    86 => self.core().set_panel(0, 16, x),
                    87 => self.core().set_panel(0, 17, x),
                    _ => {}
                }
            }
            What::On { key, velocity } => {
                if let Some(v) = (0..MAX_VOICES).find(|&v| !self.core().voice(v).sounding) {
                    self.core().note_on(v, 0, 0, key, velocity);
                    self.key_of[v] = key;
                }
            }
            What::Off { key } => {
                let keys = self.key_of;
                let held = |v: &usize| {
                    let state = self.core().voice(*v);
                    state.sounding && !state.releasing
                };
                if let Some(v) = (0..MAX_VOICES).filter(|&v| keys[v] == key).find(held) {
                    self.core().note_off(v);
                    self.key_of[v] = -1;
                }
            }
        }
    }
    /// One block with sample-accurate events (frames relative to the block).
    fn block(&mut self, events: &[Event]) {
        self.left.fill(0.0);
        self.right.fill(0.0);
        let mut at = 0;
        for e in events {
            self.render(at, e.frame);
            at = at.max(e.frame);
            self.apply(e.what);
        }
        self.render(at, B);
    }
    fn render(&mut self, from: usize, to: usize) {
        if from < to {
            // SAFETY: `new` initialized it
            let core = unsafe { self.core.assume_init_mut() };
            core.render_mix(&mut self.left[from..to], &mut self.right[from..to]);
        }
    }
    fn samples(&self) -> impl Iterator<Item = f32> + '_ {
        self.left.iter().zip(&self.right).flat_map(|(&l, &r)| [l, r])
    }
}

/// The events of a song, by block.
struct Song {
    events: Vec<Event>,
    next: usize,
    block: usize,
}
impl Song {
    fn new(mut events: Vec<Event>) -> Song {
        events.sort_by_key(|e| e.frame);
        Song {
            events,
            next: 0,
            block: 0,
        }
    }
    fn next_block(&mut self) -> Vec<Event> {
        let start = self.block * B;
        self.block += 1;
        let first = self.next;
        self.next += self.events[first..].iter().take_while(|e| e.frame < start + B).count();
        self.events[first..self.next]
            .iter()
            .map(|e| Event {
                frame: e.frame - start,
                ..*e
            })
            .collect()
    }
}

/// The cases' notes. The pattern: keys 84 88 91 88 (sounding 48 52 55 52), sixteenths at 84 BPM, gate 0.9, velocity 0.8.
fn song(case: &str, n: usize, blocks: usize) -> Song {
    let on = |frame, key| Event {
        frame,
        what: What::On { key, velocity: 0.8 },
    };
    Song::new(match case {
        "pattern" => {
            let step = 60.0 / 84.0 / 4.0 * 48000.0;
            let gate = 0.9 * step;
            (0..)
                .map(|k| (k as f64 * step, [84, 88, 91, 88][k % 4]))
                .take_while(|&(at, _)| at < ((blocks + 4) * B) as f64)
                .flat_map(|(at, key)| {
                    [
                        on(at as usize, key),
                        Event {
                            frame: (at + gate) as usize,
                            what: What::Off { key },
                        },
                    ]
                })
                .collect()
        }
        "held" | "shed" => (0..n).map(|k| on(0, 84 + (k % 13) as i32)).collect(),
        _ => Vec::new(),
    })
}

/// A valgrind client request without arguments (the encoding of valgrind.h); nothing outside valgrind.
#[inline(always)]
fn client_request(_request: u64) {
    #[cfg(target_arch = "aarch64")]
    // SAFETY: rotations of a scratch register that add up to 128 bits and a move onto itself; valgrind reads the six words
    // at x4 and writes its answer to x3.
    unsafe {
        let words = [_request, 0, 0, 0, 0, 0];
        core::arch::asm!("ror x12, x12, #3", "ror x12, x12, #13", "ror x12, x12, #51", "ror x12, x12, #61", "orr x10, x10, x10",
            in("x4") words.as_ptr(), inout("x3") 0u64 => _);
    }
}
/// callgrind.h: its tool base, "CT" in the upper half.
const DUMP_STATS: u64 = 0x4354_0000;
const ZERO_STATS: u64 = DUMP_STATS + 1;

fn parse_event(text: &str, sample_rate: f64) -> Option<Event> {
    let (kind, rest) = text.split_once('@')?;
    let mut fields = rest.split(':');
    let time: f64 = fields.next()?.parse().ok()?;
    let mut int = || fields.next()?.parse::<i32>().ok();
    let what = match kind {
        "on" => What::On {
            key: int()?,
            velocity: int()? as f32 / 127.0,
        },
        "off" => What::Off { key: int()? },
        "cc" => What::Controller {
            number: int()?,
            value: int()?,
        },
        "pb" => What::Bend(int()?),
        _ => return None,
    };
    Some(Event {
        frame: (time * sample_rate).round() as usize,
        what,
    })
}

fn number(text: &str) -> Result<f64> {
    text.parse().map_err(|_| format!("not a number: {text}"))
}

fn render(patch: &str, rate: &str, seconds: &str, out: &str, events: &[String]) -> Result<ExitCode> {
    let patch = load_patch(patch)?;
    let sample_rate = number(rate)?;
    let events = events
        .iter()
        .map(|e| parse_event(e, sample_rate).ok_or_else(|| format!("bad event {e}")));
    let mut song = Song::new(events.collect::<Result<_>>()?);
    let mut host = Host::new(&patch, sample_rate);
    if let Some(seed) = std::env::var("VC_SEED").ok().and_then(|s| s.parse().ok()) {
        host.core().seed(seed);
    }
    let blocks = (number(seconds)? * sample_rate / B as f64) as usize + 1;
    let mut samples = Vec::with_capacity(blocks * B * 8);
    for _ in 0..blocks {
        host.block(&song.next_block());
        samples.extend(host.samples().flat_map(f32::to_le_bytes));
    }
    std::fs::write(out, samples).map_err(|e| format!("cannot write {out}: {e}"))?;
    Ok(ExitCode::SUCCESS)
}

fn cg(args: &[String]) -> Result<ExitCode> {
    let usage = || String::from("cg CASE WARM MEAS TSV");
    let (case, args) = args.split_first().ok_or_else(usage)?;
    let counted = case == "held" || case == "shed";
    let (n, args) = if counted {
        args.split_first().ok_or_else(usage)?
    } else {
        (case, args)
    };
    let n = if counted { number(n)? as usize } else { 0 };
    let [warm, measured, .., tsv] = args else {
        return Err(usage());
    };
    let blocks = |seconds: &str| Ok::<_, String>((number(seconds)? * 48000.0 / B as f64) as usize);
    let (first, total) = (blocks(warm)?, blocks(warm)? + blocks(measured)?);
    // another patch for the same case (per-stage costs)
    let mut host = Host::new(
        &load_patch(&std::env::var("VC_PATCH").unwrap_or("probeA".into()))?,
        48000.0,
    );
    let mut song = song(case, n, total);
    let mut rows = String::new();
    let mut hash = 1469598103934665603u64;
    for b in 0..total {
        let events = song.next_block();
        if case == "shed" && b == first {
            // every held voice given up in this block (the shell's 3 ms choke)
            for v in 0..MAX_VOICES {
                if host.core().voice(v).sounding {
                    host.core().choke(v, 144);
                }
            }
        }
        if b < first {
            host.block(&events);
        } else {
            client_request(ZERO_STATS);
            host.block(&events);
            client_request(DUMP_STATS);
            let _ = writeln!(rows, "{}\t{}\t{}", b - first, host.core().voice_count(), events.len());
        }
        hash = host
            .samples()
            .fold(hash, |h, x| (h ^ u64::from(x.to_bits())).wrapping_mul(1099511628211));
    }
    std::fs::write(tsv, rows).map_err(|e| format!("cannot write {tsv}: {e}"))?;
    println!("impl {IMPL} W={W} hash {hash:016x}");
    Ok(ExitCode::SUCCESS)
}

/// This thread's CPU time, seconds.
#[cfg(unix)]
fn thread_seconds() -> f64 {
    #[repr(C)]
    struct Timespec {
        seconds: std::ffi::c_long,
        nanoseconds: std::ffi::c_long,
    }
    extern "C" {
        fn clock_gettime(clock: i32, time: *mut Timespec) -> i32;
    }
    const THREAD_CPU: i32 = if cfg!(target_vendor = "apple") { 16 } else { 3 };
    let mut t = Timespec {
        seconds: 0,
        nanoseconds: 0,
    };
    // SAFETY: the C library's function, with its 64-bit unix layout
    unsafe { clock_gettime(THREAD_CPU, &mut t) };
    t.seconds as f64 + t.nanoseconds as f64 * 1e-9
}
#[cfg(not(unix))]
fn thread_seconds() -> f64 {
    f64::NAN
}

fn stats(what: &str, mut us: Vec<f64>) {
    us.sort_by(f64::total_cmp);
    let mean = us.iter().sum::<f64>() / us.len() as f64;
    let (median, p99, max) = (us[us.len() / 2], us[us.len() * 99 / 100], us[us.len() - 1]);
    println!("  {what:<4} mean {mean:7.2} median {median:7.2} p99 {p99:7.2} max {max:8.2} us");
}

fn time_all(cpu: Option<&String>) -> Result<ExitCode> {
    println!("build {IMPL} W={W}");
    if let Some(cpu) = cpu {
        pin(number(cpu)? as usize);
    }
    let cases = [
        ("rest", 0, "probeA"),
        ("held", 1, "probeA"),
        ("held", 4, "probeA"),
        ("held", 8, "probeA"),
        ("held", 16, "probeA"),
        ("pattern", 0, "probeA"),
        ("held", 8, "probeA-boxes"),
        ("held", 8, "probeA-osc3"),
        ("held", 8, "probeA-pwm"),
    ];
    let (total, first) = (10 * 48000 / B, 4 * 48000 / B);
    for (case, n, patch) in cases {
        let mut host = Host::new(&load_patch(patch)?, 48000.0);
        let mut song = song(case, n, total);
        let (mut wall, mut cpu, mut voices, mut sink) = (Vec::new(), Vec::new(), 0, 0.0);
        for b in 0..total {
            let events = song.next_block();
            if patch == "probeA-boxes" {
                // the mod wheel, breath and bend move every block
                let x = (b % 128) as f32 / 127.0;
                host.core().set_controller(0, 1, x);
                host.core().set_controller(0, 7, 1.0 - x);
                host.core().set_pitch_bend(0, x - 0.5);
            }
            let (cpu0, wall0) = (thread_seconds(), Instant::now());
            host.block(&events);
            let (wall1, cpu1) = (wall0.elapsed(), thread_seconds());
            sink += host.left[b % B];
            if b >= first {
                wall.push(wall1.as_secs_f64() * 1e6);
                cpu.push((cpu1 - cpu0) * 1e6);
                voices += host.core().voice_count();
            }
        }
        let mean = f64::from(voices) / wall.len() as f64;
        println!("case {case} {n} {patch}: voices mean {mean:.2} (sink {sink})");
        stats("wall", wall);
        stats("cpu", cpu);
    }
    Ok(ExitCode::SUCCESS)
}
#[cfg(target_os = "linux")]
fn pin(cpu: usize) {
    extern "C" {
        fn sched_setaffinity(pid: i32, size: usize, mask: *const u64) -> i32;
    }
    let mut mask = [0u64; 16];
    if let Some(word) = mask.get_mut(cpu / 64) {
        *word = 1 << (cpu % 64);
    }
    // SAFETY: the C library's function, with a mask of `size` bytes
    let failed = unsafe { sched_setaffinity(0, size_of_val(&mask), mask.as_ptr()) } != 0;
    println!("pin cpu {cpu}: {}", if failed { "FAILED" } else { "ok" });
}
#[cfg(not(target_os = "linux"))]
fn pin(_: usize) {}

fn check() -> Result<ExitCode> {
    let mut host = Host::new(&load_patch("probeA")?, 44100.0);
    let mut r = 1u32;
    let mut random = move |n: u32| {
        r = r.wrapping_mul(1664525).wrapping_add(1013904223);
        (r >> 8) % n
    };
    for b in 0..44100 * 20 / B {
        let mut events = Vec::new();
        if random(4) == 0 {
            let frame = random(B as u32) as usize;
            let key = 84 + random(13) as i32;
            events.push(Event {
                frame,
                what: What::On {
                    key,
                    velocity: random(128) as f32 / 127.0,
                },
            });
        }
        if random(4) == 0 {
            events.push(Event {
                frame: random(B as u32) as usize,
                what: What::Off {
                    key: 84 + random(13) as i32,
                },
            });
        }
        events.sort_by_key(|e| e.frame);
        host.block(&events);
        if let Some(x) = host
            .samples()
            .find(|x| !x.is_finite() || x.is_subnormal() || x.abs() > 4.0)
        {
            println!("bad sample {x} at block {b}");
            return Ok(ExitCode::FAILURE);
        }
    }
    println!("check ok");
    Ok(ExitCode::SUCCESS)
}

fn coverage(patch: &str) -> Result<ExitCode> {
    let patch = load_patch(patch)?;
    let mut out = std::io::stdout().lock();
    let mut n = 0;
    not_covered(&patch, &mut |param, why| {
        let _ = writeln!(out, "not covered: {}={}: {why}", PARAM_DEFS[param].id, patch.get(param));
        n += 1;
    });
    let _ = writeln!(out, "{n} parameter value(s) not covered");
    Ok(if n == 0 { ExitCode::SUCCESS } else { ExitCode::FAILURE })
}

/// The bench's sounds: probe A and the cost plans' features together.
fn scenes() -> [(&'static str, String); 6] {
    let plan = |text: &str| probe_a() + " " + text;
    [
        ("saw + pulse, LP24 + HP24 (probe A)", probe_a()),
        (
            "3 oscillators, pulse width LFO, saturators",
            plan("Osc3OscillatorOutLevel=300 Filter1FilterSaturatorDrive=23 Filter2FilterSaturatorDrive=15 AmplitudeSaturatorDrive=8")
                + PWM,
        ),
        (
            "sync, FM, 3 LFOs, 16 boxes",
            PROBE_A_BOXES.to_string()
                + " Osc1OscillatorSelfSyncPitch=64 Osc1OscillatorSelfSyncEGDepth=320 Osc1OscillatorEGDecayTime=180 \
                Osc1OscillatorSelfSyncLFODepth=288 Osc1OscillatorLFOWave=3 Osc1OscillatorLFOSpeed=150 Osc1OscillatorFMLevel=128 \
                Osc3OscillatorOctave=4",
        ),
        (
            "LP24 + HP24 moving, key follow, velocity",
            plan("Filter1FilterType=1 Filter2FilterCutoff=300 Filter2FilterCutoffEGDepth=300 Filter1FilterCutoffKeyFollow=4 \
                Filter1FilterCutoffVelocitySensitivity=300"),
        ),
        ("noise", plan("NoiseGeneratorOutLevel=300 NoiseGeneratorTone=40")),
        ("unison 4", plan("Unison=2 UnisonDetune=6 UnisonSpread=3")),
    ]
}

/// µs a block with `voices` engine voices held over the sounds in turn (a unison note's copies count), the best of 50 runs of 100
/// blocks, and the output's hash.
fn bench_cost(sounds: &[Patch], voices: usize) -> Result<(f64, u64)> {
    let mut host = Host::new(&sounds[0], 48000.0);
    for (k, patch) in sounds.iter().enumerate().skip(1) {
        host.core().load(k, patch, &ModelParams::default());
        host.core().set_gain(k, 1.0, 0.0);
    }
    let notes = voices / sounds[0].unison_voices() as usize;
    for v in 0..notes {
        let sound = v % sounds.len();
        host.core().note_on(v, sound, sound as i32, 84 + (v % 13) as i32, 0.8);
    }
    let (mut best, mut hash) = (f64::MAX, 1469598103934665603u64);
    for run in 0..60 {
        let at = Instant::now();
        for _ in 0..100 {
            host.block(&[]);
            std::hint::black_box(&host.left);
        }
        if run >= 10 {
            best = best.min(at.elapsed().as_secs_f64() * 1e6 / 100.0);
        }
        hash = host
            .samples()
            .fold(hash, |h, x| (h ^ u64::from(x.to_bits())).wrapping_mul(1099511628211));
    }
    match host.core().voice_count() as usize {
        n if n == voices => Ok((best, hash)),
        n => Err(format!("{voices} voices asked, {n} sounding")),
    }
}

fn bench() -> Result<ExitCode> {
    println!("build {IMPL} W={W}, 48 kHz, {B}-frame blocks, µs a block (best of 50 x 100 blocks)");
    println!("| sound | 0 | 8 | 16 | 32 voices | rest + per voice | output |\n|---|---|---|---|---|---|---|");
    let mut cases = Vec::new();
    for (name, text) in scenes() {
        cases.push((name, vec![Patch::parse(&text).map_err(|e| format!("{name}: {e}"))?]));
    }
    let first = cases[..5].iter().map(|(_, p)| p[0].clone()).collect();
    cases.push(("the first five together", first));
    for (name, sounds) in cases {
        let counts = [0usize, 8, 16, 32];
        let (mut us, mut hash) = ([0.0; 4], 0);
        for (u, &n) in us.iter_mut().zip(&counts) {
            (*u, hash) = bench_cost(&sounds, n).map_err(|e| format!("{name}: {e}"))?;
        }
        println!(
            "| {name} | {:.1} | {:.1} | {:.1} | {:.1} | {:.1} + {:.2} | {hash:016x} |",
            us[0],
            us[1],
            us[2],
            us[3],
            us[0],
            (us[3] - us[1]) / 24.0
        );
    }
    Ok(ExitCode::SUCCESS)
}

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let words: Vec<&str> = args.iter().map(String::as_str).collect();
    let done = match words[..] {
        ["render", patch, rate, seconds, out, ..] => render(patch, rate, seconds, out, &args[5..]),
        ["cg", _, _, _, ..] => cg(&args[1..]),
        ["time", ..] => time_all(args.get(1)),
        ["bench"] => bench(),
        ["check"] => check(),
        ["coverage", patch] => coverage(patch),
        _ => Err("usage: see the head of tools/vcbench/src/main.rs".into()),
    };
    done.unwrap_or_else(|e| {
        eprintln!("{e}");
        ExitCode::from(2)
    })
}
