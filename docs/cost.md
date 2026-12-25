# Cost

## Method

`tools/cost/cg.sh` builds `tools/vcbench` and the plugin with `-C target-cpu=cortex-a53` (the Rust version of
`rust-toolchain.toml`, aarch64 Linux, NEON) and runs each case under callgrind with one dump per measured 128-frame block
at 48 kHz (the first measured block dropped). Cases, all on the "probe A" patch: rest (no voice), 1, 4,
8 and 16 held voices, the pattern (keys 84 88 91 88, sixteenths at 84 BPM, gate 0.9; the
engine keeps 4.1 voices on average), shedding 8 or 16 held voices in one block, and the plan
variants in `tools/cost/plans/` (8 held voices each).

The gate: at most 15k instructions a voice at 8 voices, at most 4k at rest. **Regression gate**:
`cg.sh SRC OUT check` fails (exit 1) when a case's mean is more than 10 % over
`tools/cost/baseline.txt`. It needs valgrind, so it is a documented script, run in the aarch64
container (`docker run --rm -v "$PWD":/src:ro -v /tmp/cg:/out IMAGE sh /src/tools/cost/cg.sh /src /out check`),
not a test cargo runs. Shown failing with a baseline lowered to 50000 for 8 voices (exit 1, "REGRESSION held8").

Every measurement below the next section is of the C++ versions (to 0.16.1), and the files and functions it names are theirs:
`core.cpp` is now `crates/va-core/src/kernel.rs` and `engine.rs`.

## The Rust port

Instructions a 128-frame block, the same container and callgrind (3.22) for both: C++ 0.16.1 with g++ 13.3 `-O3 -mcpu=cortex-a53`,
Rust 1.95 with `-C target-cpu=cortex-a53`.

| case | C++ 0.16.1 | Rust |
|---|---|---|
| rest | 212 | 418 |
| 1 / 4 held | 47,704 / 47,728 | 48,078 / 48,105 |
| 8 held | 89,832 | 89,693 |
| 16 held | 173,785 | 172,870 |
| pattern | 56,141 | 56,022 |
| hosted, rest | 550 | 396 |
| hosted, 8 held | 92,246 | 90,804 |
| hosted, 8 held over 5 sounds | 242,403 | 242,029 |
| hosted, 8 held over 8 sounds | 385,735 | 385,985 |
| hosted, rest, 8 sounds on the main port | 774 | 445 |
| saw + LPF18 (plan 12), 8 held | 49,676 | 48,206 |
| three oscillators (plan 10), 8 held | 107,132 | 108,300 |
| unison 4 (plan 16), 8 held | 344,666 | 344,542 |
| FM (plan 19), 8 held | 119,264 | 114,341 |
| 16 boxes (plan 9), 8 held | 112,983 | 113,791 |
| first-level instruction misses, hosted, 8 held in 1 / 5 sounds | 140 / 661 | 193 / 722 |
| first-level data read misses, the same | 1,905 / 3,274 | 1,910 / 3,296 |

The control step is one function for every kernel but the sync ones (the C++ version had one for each choice of filters and
oscillator 3): the same instructions, less text. On Linux the code a control step runs outside the kernels is linked together
(`.text.hot.va`). The first-level instruction cache of a Cortex-A53 has two ways, so the misses follow the addresses, which the
compiler otherwise orders by hash: with the control step in several copies and no section, two builds that differed only in debug information had 634 and
1,144 misses a block (5 sounds); with both changes, five builds with other hashes had 601-903. One more, with debug information, had
2,377: the gate can still fail on a change that only moves code.

### The branches no voice needs, two lanes a stage

The filter poles' control step and the logarithm, arc sine and exponential it uses compute their second branch only when a voice
of the lane takes it; a table read extracts each voice's index once for its two levels; every stage of a kernel runs over two lanes
before the next; the drift's knots advance a lane at a time. The output is the same bit for bit. From CI's `cost-gates` job
(aarch64 Linux):

| case | the port (fb07b3d) | now | |
|---|---|---|---|
| rest | 418 | 429 | +3 % |
| 1 held | 48,078 | 41,888 | -13 % |
| 4 held | 48,105 | 41,915 | -13 % |
| 8 held | 89,693 | 76,992 | -14 % |
| 16 held | 172,870 | 147,512 | -15 % |
| pattern | 56,022 | 48,999 | -13 % |
| hosted, rest | 396 | 394 | -1 % |
| hosted, 8 held | 90,804 | 78,464 | -14 % |
| hosted, 8 held over 5 sounds | 242,029 | 212,365 | -12 % |
| hosted, 8 held over 8 sounds | 385,985 | 338,534 | -12 % |
| first-level instruction misses, hosted, 8 held in 1 / 5 sounds | 192 / 719 | 128 / 373 | |
| first-level data read misses, the same | 1,923 / 3,248 | 1,810 / 3,282 | |

### Shared loops, kept filter coefficients, the A53's schedule

- The 108 plain kernels, one for each choice of oscillators and filters, are one: each oscillator runs its own loop, shared by every
  sound. Several sounds playing together no longer bring a copy each.
- A filter keeps its coefficients and gain while its lane's cutoffs and resonance are the last step's (before: computed every step).
- Linux arm64 builds are scheduled for the Cortex-A53 (`.cargo/config.toml`). Releases before were built for a generic core; the
  instruction set is the same arm64 baseline.

The output is the same bit for bit (`vcbench bench` prints its hash). From CI's `cost-gates` job:

| case | before (38ec6ee) | after | |
|---|---|---|---|
| 1 held | 42,443 | 37,515 | -12 % |
| 8 held | 77,531 | 67,539 | -13 % |
| 16 held | 148,019 | 128,003 | -14 % |
| pattern | 49,562 | 43,801 | -12 % |
| hosted, 8 held | 78,617 | 69,409 | -12 % |
| hosted, 8 held over 5 sounds | 213,082 | 190,362 | -11 % |
| hosted, 8 held over 8 sounds | 339,666 | 303,314 | -11 % |
| first-level instruction misses, hosted, 8 held in 1 / 5 sounds | 230 / 940 | 226 / 867 | |
| first-level data read misses, the same | 1,831 / 3,158 | 2,008 / 3,543 | |

The plugin's text went from 1,606,120 to about 1,204,000 bytes, but the misses of a block are not about size: 8 voices over 5 sounds touch
about 400 lines (26 KB), which fit the cache. What varies is how often three lines that run every step fall in one of the 256 two-way sets, 120
misses a block each time. With the shared loops alone that made 1,522 misses in CI and 649 in a local container, the same code. So all
of a plain step is now in `.text.hot.va`, the shell's `Audio::render` (the step loop is inlined there) with it: 31 KB in one piece, under the
cache's 32, where no set can get three of its lines. Six builds with other hashes gave four layouts and 867-902 misses. Code added to
that section must keep it under 32 KB.

On the device (Cortex-A53, `vcbench bench`, one run, µs per 128-frame block; runs differ by about 4 %), the build as released before
(generic) against this one, timed before the step's code was put in one section (not timed since):

| sound | 8 voices, before | after | a voice, before | after |
|---|---|---|---|---|
| probe A | 89.4 | 72.2 | 11.40 | 9.46 |
| 3 oscillators, pulse width LFO, saturators | 151.4 | 120.8 | 20.70 | 15.60 |
| sync, FM, 3 LFOs, 16 boxes | 154.0 | 139.5 | 19.69 | 17.48 |
| LP24 + HP24 moving | 91.0 | 85.3 | 12.03 | 11.25 |
| noise | 117.1 | 92.3 | 14.86 | 11.43 |
| unison 4 | 83.7 | 68.3 | 10.20 | 9.17 |
| the first five together | 347.0 | 298.1 | 17.34 | 13.71 |

With the A53's schedule on both sides, the moving filters and the sync sound cost the same as before a voice: they gain from the schedule only.

On an Apple silicon Mac, which the change is not for, it costs a little (8 voices, µs a block, the same in three runs of each to 0.2): probe A
3.9 to 4.1, moving filters 3.9 to 4.3, sync 5.6 to 5.7, the first five together 13.6 to 13.9; noise gains, 4.9 to 4.8.

Tried on the device and dropped: four frames of an oscillator or a saturator unrolled (oscillators 27 to 36 µs, saturators 20 to 43),
prefetching the tables 2 or 4 frames ahead (slower on every sound), two lanes' filter loops interleaved (no gain, and 1,149 instruction
misses over 5 sounds), one lane at a time (no difference).

## Hosted cost (the plugin through CLAP)

`tools/hostbench.cpp` (C++, built by `cg.sh`) drives the built plugin as the host does: a sound-context snapshot of probe A loaded, 128-frame blocks at
48 kHz, `active_voices` and `notes` after every block; `cg.sh` measures it as the `hosted-*` cases (per block: `process`,
`active_voices` and `notes`). **Gate** (in `cg.sh check`): hosted at rest at most 1,000 instructions a block, with one sound and
with 8 sounds prepared on the main port (`hosted-rest-s8-main`); hosted at 8 voices at most 3 % over the core alone (`held8`). Shown failing with the shell of commit bf4a13f (hosted rest 2,611: "SHELL GATE").

| case | round 6, before | round 6 |
|---|---|---|
| **hosted rest cost** | 2,615 (core 217) | **780** (core 213) |
| **hosted cost at 8 voices** | 100,616 (core 96,879: +3.9 %) | **96,987** (core 94,633: +2.5 %) |
| hosted pattern | 62,916 (core 59,793) | 60,193 (core 58,683) |

What was trimmed: the shell's loops over the 64-voice pool every block (rendering, the helper's choke countdown, the per-block
limit count, the voice description, `notes`) visit only the active voices (a 64-bit mask kept at start and finish), so the
core's `voice()` is asked only for those; the core lists the sounds with voices once a render call instead of testing all 8 at
every control step, reaps only a sound with a voice releasing or fading, and advances the ages once a call.

## Sounds sharing the instance (0.10.0)

Parts sharing an instance (`docs/parameters.md`, output ports) put each sound on its own bus; the shell renders each sound on
its own, split only at its own channels' events. `HOSTBENCH_SOUNDS=N hostbench ...` prepares probe A N times, sound k on
channel k and bus k (nine ports, activated), the notes taken in turn. Last run (aarch64 container, `cg.sh` and hostbench, per
block):

| case | 1 sound | 5 sounds | 8 sounds |
|---|---|---|---|
| hosted rest | 666 | 2,077 | 2,125 |
| hosted, 8 held voices | 98,867 | 258,562 | 411,282 |

At rest the extra ports cost the zeroing of the ones activated and each sound's bus, once a block; with the main port only
(and no ring-out) the shell takes none of that (hosted rest 666 against 787 before, with its own process loop in place of
the SDK helper's). With voices, sharing costs what the sounds' pools cost: each sound has its own pool, and a
partly filled lane of 4 costs as a full one, so 8 voices over 5 sounds are 5 lanes (and 5 control steps) instead of 2, 2.6
times the same 8 voices in one sound, 4.2 times over 8 sounds. That is the core's cost of the same sounds in separate
instances (each its own pool), which sharing does not change; it is not under the "small amount" a shared pool would give.
Gates on the same run: core rest 211, held 8 96,257 (12.0k a voice), hosted rest 666, hosted 8 held 98,867 (+2.7 % over the
core), hosted pattern 62,167. Memory: the instance estimate (`oscairn.memory`) went from 300,808 to 301,120 shared bytes
(+312) and from 1,520 to 1,524 bytes a context.

### 0.11.0: the per-sound work trimmed

The sharing cases are now in `cg.sh` and its checked baseline (`hosted-rest-s5`, `-s8`, `hosted-held8-s5`, `-s8`: nine ports
activated; `hosted-rest-s8-main`: 8 sounds prepared, the main port only). The same script on 0.10.0 (7f71532) and on 0.11.0:

| case | 0.10.0 | 0.11.0 |
|---|---|---|
| hosted rest, 1 sound | 666 | 667 |
| hosted rest, 8 sounds, the main port | 806 | **807** (gate 1,000) |
| hosted rest, 5 / 8 sounds, nine ports | 2,077 / 2,125 | 1,906 / 1,966 |
| hosted, 8 held voices in 1 sound | 98,948 | **92,110** (core 89,829: +2.5 %) |
| hosted, 8 held voices over 5 sounds | 258,655 | **226,057** |
| hosted, 8 held voices over 8 sounds | 411,384 | **359,607** |

What changed: each sound's control constants (the boxes' and the host's destinations, the bend, the step coefficients) are built
once a render call instead of at every 16-frame step (they change only at events, between calls): 6.5k a block less for each
sound with voices, the same output bit for bit; the shell sets a sound's outputs when it first renders in a block, so a block at
rest looks at no sound, and asks the core about a sound's voices only after its `changes()` counter moved or while one fades.
With nine ports activated, rest stays over 1,000: 960 instructions of it are the zeroing of the 18 activated channels (CLAP's
constant flag does not spare the plugin writing them), the rest the pass over the ports. Each sound with voices still renders
its own lanes, so a partly filled lane still costs a full one: sharing lanes across sounds is a design for a later round
(`docs/design.md`, sounds sharing lanes: about 100k hosted expected for 8 voices over 5 sounds).

State touched a block, 8 held voices of probe A (the oscillator tables aside, the same in every case: two levels of each
oscillator's set a voice): each lane reads or writes 83 of its 103 per-voice fields (counted by instrumenting the field accessors
in a scratch build: 1,328 bytes a lane); each sound with voices adds at most its `Sound` (1,872 bytes), its box sources and
destinations (about 300), its control constants and accumulators on the stack (about 800) and its bus (1 KB of output). So about
2.7 KB of lanes and 4 KB of sound and output state in 1 sound, 6.6 KB and 20 KB over 5 sounds, 10.6 KB and 32 KB over 8 (the
per-sound terms are upper bounds from the sizes, not measured). Memory: one more per-voice field (the quiet end's level, 256
bytes a sound's pool): `sizeof(Core)` 235,712 -> 237,760 bytes (+2,048), which the instance estimate (`oscairn.memory`: the engine's size, the core in it) carries.

## Code layout (a build-time choice)

`VA_KERNEL_LAYOUT` (CMake; `VC_LAYOUT` in `core/core.cpp`, `VA_FLAGS=-DVC_LAYOUT=n` for `cg.sh`): **0** (the default) every
kernel calls the shared control step and filters; **1** the hot kernels (saw-table oscillators 1-2, an optional oscillator 3, a
low-pass filter 1: the plans of 43 of the 45 analog parts surveyed, by `describe()`) inline the control step and the filters'
control, and run filter 1's LPF24 and filter 2's HPF24 inline (other types call the shared filter); **2** every kernel inlines
everything (round 5's layout before the code size change). The output is bit-identical in the three (the bench's hash on aarch64;
a render compared byte for byte on macOS arm64). Round 6, aarch64, per voice at 8 held voices, and `core.cpp` text:

| plan (8 held) | layout 0 | layout 1 | layout 2 |
|---|---|---|---|
| probe A (saw + pulse 0.5, LPF24, HPF24) | 11.8k | **10.4k** | 10.4k |
| probe A, filter 2 left out (plan 14) | 9.1k | 8.2k | 8.2k |
| saw + LPF24 (plan 3, with filter 2's HPF24) | 10.0k | 8.6k | 8.7k |
| a third oscillator (plan 10) | 13.9k | 12.5k | 12.5k |
| saw + LPF18 (plan 12) | 6.6k | 6.2k | 6.0k |
| not hot: saw + pulse (plan 2), pulse width LFO (plan 11) | 6.3k, 13.8k | 6.3k, 13.8k | 5.9k, 12.3k |
| hosted, 8 held (probe A) | 96,875 a block | 85,203 | 85,243 |
| `core.cpp` text (g++ 13.3, -O3, cortex-a53) | **250 KB** | **381 KB** | 1.86 MB |

Where the 12.1k a voice of 0.6.0 went against the 6.9k of the core timed at commit 2549b96: about 3.2k is round 5's filter work
(filter 2 built: its HPF24 2.2k in probe A; the low-pass's two sections, each with its poles mapped to 48 kHz at every control
step, 1.0k more than the TPT pair), and 1.45k is the out-of-line structure (layout 0 against 2: calls per lane and step, the
ramps' state stored and reloaded across the calls, the filter type's switch). Layout 1 recovers all of the latter for the hot plans
at 381 KB, but not the 8.5k a voice asked for: probe A stays at 10.4k because of its filters. The default stays layout 0 until
the device timing decides, and the device's hosted timing of 0.6.0 (layout 0) supports keeping it: there the maximum block rose
about 25 % against 0.4.0 where the instructions rose 1.7x (the four cores share one 512 KB L2, so text and table bytes weigh
alongside instructions).

Bytes touched a block (callgrind with per-instruction counts, aarch64, the distinct 64-byte lines of `core.cpp` code executed in one
128-frame block; tables from the table layout, not measured):

| case | layout 0: instructions / code touched | layout 1: instructions / code touched |
|---|---|---|
| probe A, 8 held | 95,130 / 15.7 KB | 83,426 / 14.5 KB |
| the pattern (4.1 voices) | 59,188 / 14.6 KB | 54,541 / 15.6 KB |

The code one plan touches is about the same in both layouts; layout 1's cost is that each hot plan carries its own copy (381 KB
of text against 250 KB), so several different sounds playing at once touch about 12 KB more code each, where layout 0's are shared.
Tables a voice reads: two adjacent levels of each oscillator's set (16 KB an oscillator; probe A's 8 voices on keys 84-91 about
33-66 KB) and about 1.7 KB of filter laws; the same in both layouts. Layout 1 does not win on both counts, so layout 0 stays the
default. One lane at a time is now cheaper than two interleaved in layout 0 (88,569 against 94,633 a block;
layout 2: 81,913 against 82,889): the interleaved filter loop of two lanes no longer pays in instructions.

## Cortex-A53 cache gate and hot-path trims (#17)

On the device (Cortex-A53: 32 KB 2-way L1I, 32 KB 4-way L1D, 512 KB shared L2), instruction count (`Ir`) alone missed two
effects that showed up on multi-sound performances:

1. **0.11.4 -> 0.11.6**: `Ir` rose ~1 % (`held8` 89,801 -> 90,702, `hosted-held8-s5` 225,739 -> 228,741), while `controlBody`
   replaced three NEON loads (`UDET`/`UGL`/`UGR`) with an unconditional scalar `UC` gather loop and three 128-bit stack loads
   (store-forwarding stalls on Cortex-A53 even when `unison == 1`), `sizeof(Sound)` grew from 1,872 to 3,400 bytes (cold
   note-on tables inserted between hot render fields), and multi-sound `I1mr` nearly tripled (167 -> 492 on `hosted-held8-s5`).
2. **0.11.6 -> 0.15.x**: `core.o` text grew to 636 KB (2.4x), `renderSlice_` reached 25 KB (inlined `applyRaw`, `splitKey`,
   and `quietEnds`), `modelIn`/`modelOut` were inlined into all 112 `Plan::run` kernels, and `filterRun<2>` overflowed the 32
   NEON registers after adding `kz`/`dkz`/`hpz` (spilling inside the 16-sample loop: `Dw` +28 %, `I1mr` 12x).

`cg.sh check` now also runs callgrind with `--cache-sim=yes --I1=32768,2,64 --D1=32768,4,64 --LL=524288,16,64` on
`hosted-held8` and `hosted-held8-s5` (`CACHE GATE`: `hosted-held8` `I1mr <= 400`, `D1mr <= 2400`; `hosted-held8-s5`
`I1mr <= 1000`, `D1mr <= 4000`).

What was trimmed (bit-identical output): guard the `UC` unison gather and `bend` gather in `controlBody` on `s.unison > 1`
and `c.hasBend`; run `filterStage<2>` via two `filterStage<1>` calls (eliminating NEON spills and 15 KB of duplicate code);
track `Pool::modelFlags` and outline `modelInSlow`/`modelOutSlow`; outline `applyBoxRaw`, `renderSplitKey`, `quietEnds`,
`controlSatVel`, and `controlPanMod`; move cold note-on tables to the end of `Sound`; skip the HPF24 resonance-fade gather
when `c.res[f] <= 16` (`velRes <= 0`).

| case (aarch64, Cortex-A53 cache sim) | 0.11.4 | 0.11.6 | before | after |
|---|---|---|---|---|
| `held8` Ir / Dw / I1mr | 89,801 / 6,938 / 77 | 90,702 / 7,047 / 66 | 98,014 / 9,033 / 787 | **89,832 / 5,736 / 114** |
| `hosted-held8` Ir / I1mr / D1mr | 91,892 / 150 / 1,778 | 92,807 / 118 / 1,776 | 100,190 / 885 / 2,002 | **92,009 / 143 / 1,825** |
| `hosted-held8-s5` Ir / I1mr / D1mr | 225,739 / 167 / 2,979 | 228,741 / 492 / 2,918 | 248,223 / 2,151 / 3,525 | **242,038 / 608 / 3,290** |
| `core.cpp` text | 261,964 B | 264,892 B | 635,987 B | **523,576 B** |

## Instructions per block (aarch64, NEON, two lanes interleaved)

**Self sync** (after 0.11.8; va-units-2026-12-14; the same container measured origin/main alongside): rest 211, 1 held 45,167 (main
45,078), 4 held 45,191, 8 held 90,791 (main 90,702: +0.1 %, the sync destinations in the box sum), 16 held 175,936, the pattern 54,045
(main 53,913); hosted 8 held 92,906 (+2.3 % over the core); `cg.sh check` passes. A sound with sync runs its own kernels (every
oscillator's loop chosen once a step, the slave's phase and window per sample, the oscillator EG and the 17 Hz high-pass): plan 17
(probe A, oscillator 1 synced with its EG and LFO) 109,710 a block, **13.7k a voice**; plan 18 (oscillators 1 and 2 synced, both EGs)
118,083, **14.8k a voice** (gate 15k); against probe A +2.36k and +3.41k a voice (`estimateCost`: 0.90k for the kernels, 1.05k a synced
oscillator, the oscillator LFO's 0.42k). Every earlier plan renders bit for bit as on main. `core.cpp` text 303,876 bytes (main
264,892: +39 KB, the four sync kernels and their control steps). No table bytes added.

**Ring** (after 0.11.8; va-units-2026-12-14): 1 held 45,383, 8 held 91,007 (main 90,702: +0.3 %), the pattern 54,270; hosted 8 held
93,121. Ring shares FM's modulated read (one multiply-add a sample more): plan 21 (probe A, oscillator 1 at ring 128 from a sine on
oscillator 3 at level 0) 118,313 a block, **14.8k a voice**, as plan 19 (FM, 118,297); plans 17 / 18 / 20 at the same run 110,760 /
119,149 (14.9k a voice) / 106,505. `core.cpp` text 311,272 bytes.

**Noise** (after 0.11.8; va-units-2026-12-14): 1 held 45,332, 8 held 90,956 (main 90,702: +0.3 %), the pattern 54,217; hosted 8 held
93,061. A sound with noise runs the sync kernels and a noise stage (a vector xorshift, the shelf's one-pole and two multiply-adds a
sample): plan 20 (probe A with noise at 300, tone 40) 106,982 a block, **13.4k a voice**, +2.0k over probe A (`estimateCost`: the kernels
0.90k, the noise 1.10k). Plans 17-19 at the same run: 111,205 / 119,562 (**14.9k a voice**, near the gate: two synced oscillators with
their EGs) / 117,904. `core.cpp` text 310,712 bytes.

**FM** (after 0.11.8; va-units-2026-12-14): 1 held 45,282, 8 held 90,906 (main 90,702: +0.2 %), the pattern 54,164. A sound with FM
runs the sync kernels with oscillator 3 as the modulator (its table read and control step at any out level, one multiply-add and a
floor a sample on the carrier's phase): plan 19 (probe A, oscillator 1 at FM 128 from a sine on oscillator 3 at level 0) 117,789 a
block, **14.7k a voice** (gate 15k), +3.36k a voice over probe A (`estimateCost`: the kernels 0.90k, oscillator 3 2.23k, 0.24k an FM
oscillator); plan 17 (sync) 111,091. `core.cpp` text 308,156 bytes.

**0.11.0** (the control constants once a render call, the quiet end of a release, the shell's per-sound trims): rest 211, 1 held
44,509, 4 held 44,533, 8 held 89,829 (**11.2k a voice**), 16 held 174,366, 8 held one lane at a time 83,805, the pattern 53,309 (notes
also end at their quiet end); hosted rest 667, hosted 8 held 92,110 (+2.5 % over the core), hosted pattern 54,889; plans per voice at
8: saw 3,870, saw + pulse 5,663, saw + LPF24 9,448, saw + LPF18 6,043, three LFOs 11,743, 16 boxes 11,828, a third oscillator 13,346, a
pulse width LFO 13,202, a third oscillator with the saturators (plan 15) **13,766** (gate 15k), unison mode 2 (plan 16, 32 voices)
343,438 a block, 10.7k a voice. `core.cpp` text 261,772 bytes (+3,400 over 0.10.0). No table bytes added. The regression
baseline takes these figures and the sharing cases.

**Round 8** (unison, voltage drift to 127, the short release laws, the filter LFO's depth law, the saturators' DC removal): rest 211,
1 held 51,230, 4 held 51,254, 8 held 96,550 (**12.1k a voice**), 16 held 181,087, 8 held one lane at a time 90,526, the pattern 60,762
(max 99,100); hosted rest 787, hosted 8 held 99,169 (+2.7 % over the core), hosted pattern 62,419; plans per voice at 8: saw 4,706, saw +
pulse 6,503, saw + LPF24 10,284, saw + LPF18 6,879, three LFOs 12,583, 16 boxes 13,269, a third oscillator 14,186, a pulse width LFO
14,042, a third oscillator with all three saturators (plan 15) **14,606** (gate 15k; +185 for the DC removal's running mean), probe A
with unison mode 2 (plan 16: 8 notes, 32 voices) 350,159 a block, **10.9k a voice** (a unison note costs its voices; the per-sound step is
shared). Each voice has three more control-rate fields (a copy's detune and two channel gains: 0 and 1 for a note of one voice) and the
saturators' running mean: 4 fields, 1 KB a sound's pool, 8 KB in all; `Sound` grows by 56 bytes (unison, the DC removal's coefficient).
Data added: the spread table (192 bytes), the drift's knots past 64 (72 bytes) and the short release knots (32 bytes), read at compile.
`core.cpp` text 258,124 bytes (+1,336). The shell's budget counts each unison note's voices per block (hosted 8 held +2.7 % against round 7's +2.4 %, under
the 3 % gate). Probe A's output changed (the drift's cutoff spread at 64): the bench's hash on aarch64 is now 7b60be9cf6a50a91 (8 held) and
020069449dc06e17 (the pattern). Bytes touched a block were not measured. The regression baseline takes these figures.

**Round 7** (the wave and portamento time destinations, the saturators, the filter EG's decay law under 144): rest 211, 1 held 51,245,
4 held 51,269, 8 held 96,493 (**12.1k a voice**), 16 held 180,830, 8 held one lane at a time 90,429, the pattern 60,504 (max 98,570);
hosted rest 776, hosted 8 held 98,843 (+2.4 % over the core), hosted pattern 62,010; plans per voice at 8: saw 4,694, saw + pulse 6,489,
saw + LPF24 10,272, probe A without filter 2 9,299, saw + LPF18 6,867, three LFOs 12,576, 16 boxes 13,262, a third oscillator **14,173**, a
pulse width LFO **14,032**, a third oscillator with all three saturators (plan 15) **14,409** (gate 15k); layout 1, 8 held 84,901. Probe A's
output is bit-identical to round 6's (the bench's hash on aarch64, 8 held and the pattern: 449f7161bb45b815, af2fb0e65523d1ac). Every
case with a voice rose 1.3-1.4k a block whatever the voice count: the three wave destinations and the portamento time in the boxes' per-sound step
(a first version rounded the wave inside the destinations' loop, which stopped its vectorisation: 5.3k a block; the wave is now rounded
in a loop of its own), and the oscillators' table sets copied into the step's constants. The saturators cost 228 a voice where they act
(plan 15 against plan 10), counted by `vcore::estimateCost`. `core.cpp` text 256,788 bytes (+6,584; layout 1: 390,020, +7,848). Data
added: `LawTables::portaRate` (128 floats, 512 bytes, read once per sound a step only when a box moves the portamento time), the
saturators' laws (180 bytes, read at compile), the filter EG's decay knots under 144 (72 bytes, at compile), one voice field (the
saturators' x^2 term: 256 bytes a sound's pool, 2 KB in all) and four destinations in the per-sound arrays (192 bytes). Bytes touched a
block were not measured this round. The regression baseline takes these figures.

**Round 6, final** (with the round's destinations: the frequency offsets and the boxes' new outputs at each control step):
rest 213, 1 held 49,906, 4 held 49,930, 8 held 95,130 (**11.9k a voice**), 16 held 179,427, 8 held one lane at a time 89,066,
the pattern 59,188 (max 97,232); hosted rest 779, hosted 8 held 97,481 (+2.5 %), hosted pattern 60,695; plans per voice at 8: saw
4,529, saw + pulse 6,325, saw + LPF24 10,103, probe A without filter 2 9,132, saw + LPF18 6,698, three LFOs 12,405, 16 boxes 13,098,
a third oscillator **14,005**, a pulse width LFO **13,859** (gate 15k); `core.cpp` text 250,204 bytes (layout 1: 382,172; 8 held
83,426). The baseline takes these figures. Table bytes: the round adds `LawTables::lfoHz` (416 floats, 1.7 KB, read once per sound
a step only when a box moves the pitch LFO's speed).

**Round 6** (the trims above): rest 213, 1 held 49,401, 4 held 49,425, 8 held 94,633 (**11.8k a voice**), 16 held 178,946, 8
held one lane at a time 88,569, the pattern 58,683 (max 96,735); shedding 8 / 16: 100,097 / 185,561 then 30,993 / 58,575, then
rest. The regression baseline is reset to these figures.

**Round 5, code size.** The device's time per block is mostly not instructions (cache misses on the tables and the code when
other plugins run between blocks), so the kernels were made smaller: each plan's control step is one call a lane (shared by its
one- and two-lane variants) and the filters' sample loops and control step are shared by every plan, called once a control step.
`core.cpp` text at `-O3 -mcpu=cortex-a53` (g++ 13.3, aarch64): 870 KB at 0.5.0, 2.14 MB with the round's filters inlined into
every kernel, **248 KB** now. The instructions rose: rest 217, 1 held 50,647, 4 held 51,079, 8 held 96,831 (**12.1k a voice**, gate
15k), 16 held 182,232, 8 held one lane at a time 90,767 (two lanes interleaved now cost more than one: the shared control step
interleaves nothing), the pattern 59,745 (max 97,824). Plans (per voice at 8): saw 4,734; saw + pulse 6,530; saw + LPF24 (with
filter 2's HPF24) 10,316; probe A 12,104; probe A with filter 2 left out 9,343; saw + LPF18 6,909; three LFOs 12,618; 16 boxes
13,311; a third oscillator **14,210**; a pulse width LFO **14,072** (both under the 15k gate, with 0.8-0.9k to spare). The regression
baseline is reset to these figures; `vcore::estimateCost`: base 3,010, a two-section filter 2,810, any other type 2,175. Debug
builds with the address sanitizer: the control step 107 KB of stack, a plan's run 85 KB (365 KB at 0.5.0, which a
512 KB thread stack only just held).

**Round 5** (the reference's filter structure, filter 2 built, key follow and velocity; the figures before the code size change): rest 216, 1 held 47,841, 4 held 48,273,
8 held 85,745 (**10.7k a voice**, gate 15k), 16 held 159,538, 8 held one lane at a time 84,537, the pattern 55,387 (max 86,738);
shedding 8 / 16: 90,161 / 164,209 then 29,367 / 54,143, then rest. Plans (8 held voices, per voice): saw 4,506; saw + pulse 6,186;
saw + LPF24 8,918 (its box on the filter EG depth reaches filter 2 too, so filter 2's HPF24 runs); probe A 10,718; probe A with
filter 2 left out (`14-*`: its HPF24 at cutoff 0 then only a gain) 8,517; saw + LPF18 6,211; saw + LPF24 + a moving HPF24 8,918;
three LFOs 11,186; 16 boxes 11,879; a third oscillator 12,827; a pulse width LFO 12,568. Every plan class within the 15k gate.
The filters cost more than the TPT pair they replace: a two-section filter 2.3k a voice (was 1.3k), filter 2's HPF24 2.2k, LPF18
1.7k, at 48 kHz, where each section's F and q are recomputed at control rate so that its poles are the reference's at 44.1 kHz
(the mapping is skipped at 44.1 kHz; not measured there). Probe A rose by 3.2k a voice: 1.0k its low-pass, 2.2k its filter 2,
which round 4 left out as transparent (the reference's HPF24 at 0 is -0.65 dB and a box on the filter EG depth moves it). The
regression baseline (`tools/cost/baseline.txt`) is reset to these figures. `vcore::estimateCost` counts 2,283 for a two-section
filter and 1,705 for any other type (LPF12, LPF6 and the one-section high-passes not measured).

**Round 4** (commit bb74f6a: the part's filter offsets, the box destinations as parameters, portamento, mono, the new waves,
the third oscillator, the pulse width LFO): rest 215, 1 held 35,916, 4 held 36,348, 8 held 60,228 (7.5k a voice, gate 15k),
16 held 108,005, 8 held one lane at a time 60,228, the pattern 40,888 (max 61,064); shedding 8 / 16: 64,645 / 112,677 then
22,580 / 40,292, then rest. `cg.sh check` against the baseline: every case within it (held8 +1.6 %, the pattern +2.8 %).
Plans (8 held voices, per voice): saw 4,576; saw + pulse 6,256; saw + LPF24 5,843; probe A 7,529; + HPF24 8,559; + the pitch LFO
7,709; + three LFOs 7,937; + a random LFO 7,718; three LFOs and 16 boxes 8,606; **a third oscillator (a sine) 9,752**; **a pulse
width moved by its oscillator's LFO 9,615**. Gates for the new plan classes: three oscillators with two filters and LFOs at most
15k a voice (9.8k); a pulse width LFO the same (9.6k). `vcore::estimateCost` adds 2,225 for a third oscillator and 416 for an
oscillator LFO (with its pulse's second read). The probe A plan rose by about 117 a voice since round 3 (not broken down by cause).

Round 3, at the controller boxes (the earlier figures in brackets):

| case | mean | max | per voice |
|---|---|---|---|
| rest | 216 | 216 | |
| 1 held | 34,765 | 34,765 | (one lane of 4 costs as full) |
| 4 held | 35,221 | 35,221 | 8.8k |
| 8 held | 59,293 | 59,311 | **7.4k** (gate 15k) [6.9k] |
| 16 held | 107,214 | 107,231 | 6.7k |
| 8 held, one lane at a time | 59,069 | 59,087 | 7.4k |
| pattern | 39,776 | 59,544 | |

Plans (8 held voices; per voice): saw 4,452; saw + pulse 6,130; saw + LPF24 5,740; saw + pulse + LPF24 (probe A, two
knob boxes) 7,412; the same + HPF24 8,558; probe A + the pitch LFO 7,546; + the pitch, filter and amplitude LFOs 7,796; + a
random pitch LFO at speed 320 7,551; the three LFOs and 16 boxes (every live source, eleven destinations, a measured curve
on five) 8,449. Gates per plan class: two oscillators, two filters, three LFOs and 16 boxes at most 15k a voice (8.4k).
Every plan rose by about 3.7k a block (470 a voice at 8): the envelope coefficients now come from a series in double (eight
a control step, once per sound: the polynomial they replaced was 2e-4 off) and the boxes' destinations are looked up once
per sound a step. The boxes cost about 47 a voice each at 8 voices (they run per sound, not per voice: fewer voices, a larger
share). The filter sections compute their normalisers every sample (two divisions a sample a section pair). The oscillators
read band-limited tables (one read a saw, one a pulse of width 0.5 from its own tables, two any other width); the drift's
knots are drawn per voice at control rate. `vcore::estimateCost` is built from these differences (base 2,780, a table
read 1,670, LPF24 1,295, HPF24 1,155, an LFO 130, a box 47; a pulse is counted as two reads, which over-estimates a pulse of
width 0.5). The shell reports a sound's estimate through `oscairn.voice-budget` before any note sounds, at 1.15 ns an
instruction (device-calibrated for this code at commit 2549b96; not re-timed for this round's code) and scaled to the host's block.
The oscillator tables (4 x 41 levels x 2049 floats and one sine level, 1.35 MB, built once per process) are a memory-access cost callgrind does
not count.

## Shedding voices (the project's overload rule)

A voice given up (`choke`) fades over the shell's 3 ms (144 frames) and its lane is freed when the
fade ends. Measured (round 3), the blocks from the shed block on: 8 voices 63,706 / 18,339 / 216 / 216; 16
voices 111,882 / 32,535 / 216. The shed block costs the held block plus 4.4k (8 voices) and the next
block about 2/7 of it (the last 16 frames of the fade): about 2.6k extra a shed voice, less than
the 6.9k one block of that voice costs. The fade starts in the block the limit drops.

## Time on this Mac (Apple silicon, thread CPU per block, `vcbench time`)

| case | two lanes interleaved | one lane |
|---|---|---|
| rest | 0.19 us | 0.16 us |
| 1 held | 2.51 us | 2.59 us |
| 8 held | 3.88 us | 4.45 us |
| 16 held | 6.92 us | 8.37 us |
| pattern | 2.68 us | 2.77 us |

Two lanes interleaved are the default: bit-identical output (`tests/core`), equal instruction count,
3-17 % faster here, about 20 % on the device per the spike.

## Device

Static binaries for the device's time mode: `vcbench-time-neon` and `vcbench-time-scalar`, built
with `g++ -std=c++17 -O3 -DNDEBUG -mcpu=cortex-a53 -static` from `core/*.cpp tools/vcbench.cpp`
(`vcbench time [CPU]`). Timed on the device at commit 2549b96 (thread CPU per 128-frame block, a pinned idle
core, mean / median / p99): NEON 8 held 62.0 / 60.8 / 80.3 us, 16 held 125 / 121 / 173 us, the pattern
44.3 / 36.6 us (unpinned 39.4 / 36.3 / 65.4); scalar 8 held 149 us, 16 held 299 us. About 7.8 us a voice and 1.13 ns
an instruction: slower per instruction than the placeholder spike (42-53 us for 8 voices at 5.5k instructions a
voice), which had no tables: the band-limited tables cost time that callgrind does not count. 8 voices are 4.7 % of
a 1,333 us block.

## Table memory

Read by the voices (float, 41 levels of 2049 samples, a level 8.2 KB; two adjacent levels a voice at a time):

| plan | tables | bytes |
|---|---|---|
| saw | the saw set | 336 KB |
| pulse of width 0.5 | the square set | 336 KB |
| pulse of any other width | the saw set (two reads) | 336 KB |
| saw + pulse 0.5 (probe A) | both sets | 672 KB |
| triangle | the triangle set | 336 KB |
| saw 2 | the saw 2 set | 336 KB |
| sine (any oscillator) | one level | 8.2 KB |
| a third oscillator | its wave's set (probe A + a sine: 680 KB) | as its wave |
| the LFOs | none (computed) | 0 |
| controller boxes | the laws at every raw value (`LawTables`, built once per process) and the curves' values at the mod wheel's 128 values (a box reads two neighboring ones), read once per sound a step | 17.9 KB + 20.8 KB |
| filters (round 5) | per voice a control step: the resonance's gain (1 KB) and a high-pass's gain by semitone (0.7 KB a type); the cutoff law (4 KB, part of `LawTables`) once per sound a step with boxes; per sound 1 KB of velocity tables | 1.7 KB read a voice |

A voice touches two adjacent levels of a set (16 KB) per oscillator; which ones moves with its pitch.
