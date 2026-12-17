// SPDX-License-Identifier: AGPL-3.0-or-later
// Internal plain data of the core (included by vcore.h): a sound with its laws applied, and one
// sound's voices as structure of arrays. Every value here is a bounded float or integer.
#pragma once
#include <cstdint>

namespace vcore {

constexpr int kSub = 16;
// Band-limited oscillator tables: kLevels levels of kTabN samples (plus one guard sample each).
constexpr int kTabN = 2048, kLevels = 41;
constexpr float kTabPeak = 1.281f;  // the largest |sample| of any table (test_core checks it)
constexpr float kSinePeak = 1.16628f;  // the sine table's peak (2 / pi x 1.832, laws.cpp): a ring modulator's unit
// The table sets (laws.cpp bandTables): saw, square (width 0.5), triangle, saw 2, each kLevels levels; then the sine, one level.
enum TabSet { TSaw, TSquare, TTriangle, TSaw2, TSine };  // control rate: at most this many frames between two control steps

// One envelope's laws, per frame at the prepared rate. A segment moves toward its target as
// level = target + (level - target) * 2^(l * frames).
struct Env {
    float la, ld, lr;   // attack, decay, release (log2 of the per-frame coefficient, negative)
    float lrLow;        // release below the low-release threshold (slower)
    float sustain;      // linear 0..1
    float endHigh, endLow;  // release target below zero, as a fraction of the level at note-off
    float threshold;    // the level at note-off that separates the two release laws
};

// The LFOs run at control rate: at most 1/16 cycle a 16-frame step (172 Hz at 44.1 kHz, about speed 340; the reference's speeds
// above 320 are audio rate, not covered). Faster, the per-step values alias and a resonant filter swept by them gains without bound
// (the fuzz test: +17 dBFS from a filter LFO at speed 408 and depth 388 with resonance 209).
constexpr float kLfoMaxRate = 1.f / 256;
// One LFO's laws (pitch, filter cutoff or amplitude): per frame at the prepared rate.
struct Lfo {
    float rate = 0;          // cycles per frame
    uint8_t wave = 0;        // 0 saw (rising from 0), 1 square (+1 first), 2 triangle, 3 sine, 4 random (held a cycle)
    bool reset = false;      // key-on reset: the cycle starts at phase0 on each note
    float phase0 = 0;        // 0..1
    float delay = 0;         // frames from the note-on before the LFO sounds (it runs during the delay)
    float fadeRate = 1e30f;  // 1 / fade-in frames; the fade-in level is 1 - (1 - u)^2, u = 0..1
};

// Controller box destinations the core moves (an oscillator's own destination is one entry per oscillator).
enum Dest : uint8_t { DPitchDepth1, DPitchDepth2, DOscLevel1, DOscLevel2, DCutoff, DFegDepth, DReso, DFegAttack, DFegDecay,
                      DFegRelease, DAmpAttack, DAmpDecay, DAmpRelease, DPitchDepth3, DCutoff2, DFegDepth2, DReso2,
                      DPw1, DPw2, DLfoCutDepth, DLfoSpeed, DFreq1, DFreq2, DFreq3, DPorta, DPitch, DLfoAll, DAmpLfo, DUniDet, DUniSpread, DPan, DWave1, DWave2, DWave3, DMono, DSync1, DSync2, DSync3, DSyncEg1, DSyncEg2, DSyncEg3, DSyncLfo1, DSyncLfo2, DSyncLfo3, DFm1, DFm2, DNoise, DNoiseTone, DRing1, DRing2, DShaper1, DShaper2, DShaper3, DSat1, DSat2, DPwLfo1, DPwLfo2, DOscLevel3, DPw3, DLfoCutDepth2, kDests };  // DFreq, DPitch: cents, no patch parameter
// Box sources: the reference's numbers 0-17 (0 pitch bend, 1 mod wheel, 2 aftertouch, 3-4 foot controllers, 5 foot switch,
// 6 ribbon, 7 breath, 8-15 knobs 1-8, 16-17 switches 1-2); a channel keeps kSources values.
constexpr int kSources = 18;
// The reference's destination numbers the core takes.
constexpr int kDestPitchDepth = 124, kDestOscLevel = 136, kDestFegAttack = 139, kDestFegDecay = 140, kDestFegRelease = 141,
              kDestCutoff = 142, kDestFegDepth = 143, kDestReso = 145, kDestSat = 146, kDestAmpAttack = 147, kDestAmpDecay = 148, kDestAmpRelease = 149,
              kDestFreq = 123, kDestPw = 125, kDestPwLfo = 127, kDestLfoCutDepth = 144, kDestPitchLfoSpeed = 401, kDestWave = 122, kDestPorta = 52, kDestPitch = 54, kDestLfoAll = 119, kDestAmpLfo = 150, kDestUniDet = 375, kDestUniSpread = 376, kDestMono = 53, kDestPan = 118, kDestSync = 128, kDestSyncEg = 129, kDestSyncLfo = 130, kDestShaper = 131, kDestFm = 134, kDestRing = 135, kDestNoiseTone = 137, kDestNoise = 138;
struct DestDef { int16_t span, lo, hi; };
extern const DestDef kDestDefs[kDests];
// An oscillator's table set for a wave (raw 0-4); the pulse reads the square's set (width 0.5) or, any other width, the saw's twice.
const float* waveTable(int wave, bool square);
// Curves with a measured law (laws.cpp): 0 linear; the others by their values at the mod wheel's 128 values, at curveKnot.
struct CurveDef { uint8_t type, p1, p2; int16_t y[128]; };
constexpr int kCurveCount = 82;
extern const CurveDef kCurves[kCurveCount];
float curveKnot(int v);  // the mod wheel's value v (0-127) as a box source
int findCurve(int bank, int type, int p1, int p2);  // -1: not measured
float curveAt(int id, float s);
// The laws at every raw value, built once per process (laws.cpp): the boxes look them up at control rate.
constexpr float kFegSemisPerStep = 0.5f;  // filter EG depth: semitones of the cutoff a step (laws.cpp)
enum TauKind { TAttack, TAmpDecay, TAmpRelease, TFegDecay, TFegRelease, kTaus };
// The filters (laws.cpp): cutSemi is the log of the reference's cutoff frequency fc (semitones re 1 Hz) at every raw cutoff;
// hpGain the high-passes' (HPF24, 18, 12, 6) output gain at whole semitones of fc from 1 Hz; resGain
// the pass-band gain of each resonance value. kTopSemi: 22050 Hz.
constexpr int kHpN = 182;
constexpr float kTopSemi = 173.2756f;
constexpr int kFilterTypes = 11;  // thru, LPF24, LPF18, LPF12, LPF6, HPF24, HPF18, HPF12, HPF6, BPF12, BPF6
constexpr int kShaperN = 256;
constexpr int kSatDrives = 81;      // 0-80 (amplitude saturator)
constexpr int kSatFiltDrives = 81;  // 0-80 (filter 1-2 saturators)
struct LawTables { float cutSemi[1024], hpGain[4][kHpN], bpGain[kHpN], hpResW[256], pitchSemi[495], oscLevel[512], resGain[256], invTau[kTaus][256], invTauRelBase[256], lfoHz[416], portaRate[128], lfoAmp[256], panFar[65], fmIdx[256], ringMix[256], noiseLevel[512], noiseLow[128], noiseHigh[128], noiseCorner[128], waveShaper[kShaperN + 1], satFiltGain[kSatFiltDrives], satFiltIn[kSatFiltDrives]; };
const LawTables& lawTables();
bool releaseAgeRates(int raw, int ageing, float invSrLn2, float outLr[16]);

struct ModelParams {
    float oscHighpassHz = 0.0f;       // 0..500 Hz (0: off, Neutral; 17: Yamaha AN-X)
    bool outputInvert = false;         // false: Neutral; true: Yamaha AN-X
    double calibrationDb = -11.40;     // -24..12 dB
    float noiseGain = 1.1375f;         // 0..4 linear
    double driftPeriod = 2.85;         // 0.1..30 s
    double releaseThreshold = 0.443;   // 0..1
    double lowReleaseRate = 0.912;     // 0.1..2
    float keyFollowSemis[6] = {0.f, 1.f / 3.f, 0.5f, 2.f / 3.f, 1.f, 2.f};
    float driftMean[6] = {0.f, 0.96f, 0.85f, 1.65f, 2.70f, 17.0f};
    float driftStaticSd[6] = {0.f, 0.3f, 1.0f, 2.23f, 4.99f, 7.12f};
    float driftAmp[6] = {0.f, 1.8f, 3.6f, 6.26f, 10.7f, 26.8f};
    float driftCut[6] = {0.f, 0.256f, 0.513f, 1.341f, 2.884f, 6.902f};
};
inline bool sameCompileLaws(const ModelParams& a, const ModelParams& b) {
    if (a.calibrationDb != b.calibrationDb || a.noiseGain != b.noiseGain || a.driftPeriod != b.driftPeriod ||
        a.releaseThreshold != b.releaseThreshold || a.lowReleaseRate != b.lowReleaseRate) return false;
    for (int i = 0; i < 6; ++i)
        if (a.keyFollowSemis[i] != b.keyFollowSemis[i] || a.driftMean[i] != b.driftMean[i] ||
            a.driftStaticSd[i] != b.driftStaticSd[i] || a.driftAmp[i] != b.driftAmp[i] ||
            a.driftCut[i] != b.driftCut[i]) return false;
    return true;
}

struct Kernel;  // core.cpp
struct Sound {
    bool loaded = false;
    PlanDesc plan{};
    const Kernel* kernel = nullptr;
    float osc[3] = {};      // linear output level of each oscillator (0 when off)
    float pw[3] = {};       // pulse width 0..1
    float pwRaw[3] = {};    // the pulse width's raw value (0..255), its LFO depth (raw steps at LFO 1) and EG depth (raw steps at EG 1)
    float pwDepth[2] = {}, pwEg[3] = {};
    const float* tab[3] = {};  // each oscillator's band-limited table set
    float stride[3] = {};   // floats from one level to the next (0: a one-level set, the sine)
    float pitch[3] = {};    // log2 of the phase increment at key 0, at the prepared rate
    float tabU = 0;         // 4 log2(F / sample rate): the table level is tabU - 4 log2(increment)
    float keyOffset = 0;    // semitones added to the key (zone octave and transpose, note shift)
    // Portamento: a new note's pitch starts at the previous note's and moves linearly to its own: portaRate semitones a frame,
    // or (time modes 1 and 3) the whole way in the time an octave takes at that rate; modes 2 and 3 start at most an octave away.
    // portaFull: every note glides; else (fingered) only while another key of the sound is held.
    bool porta = false, portaFull = true, mono = false, single = false;
    uint8_t portaTimeMode = 0;
    float portaRate = 0;
    float bendUp = 0, bendDown = 0;  // semitones at full bend
    // Voltage drift, per voice and oscillator (semitones): mean + a static deviation (uniform +-driftStatic) + a
    // random movement driftAmp x r(t), r linear between uniform values in [-1, 1] drawn every driftPeriod frames.
    float driftMean = 0, driftStatic = 0, driftAmp = 0, driftRate = 0;  // driftRate: knots per frame
    float driftCutMean = 0, driftCutSpread = 0;                          // cutoff: static per voice (semitones)
    // Filters 1 and 2 (laws.cpp): the type, the cutoff (semitones re 1 Hz of the reference's fc), the filter EG's move at EG level 1
    // (semitones), the resonance (raw), key follow (semitones a key from key 60), and the velocity's laws (cutoff semitones x 8, EG
    // depth factor x 128, resonance steps at each velocity 0..127). The cutoff, EG depth and resonance are box destinations.
    struct Filter { uint8_t type = 0; float cut = 0, feg = 0, res = 0, keyFollow = 0; };
    Filter flt[2];
    int16_t velCut[2][128] = {};
    float velAmp[128] = {};  // the amplitude's gain at each velocity (laws.cpp ampVelocityLaw)
    float velOsc[3][128] = {};  // each oscillator's output level velocity gain (same law as ampVelocityLaw)
    bool hasOscVel = false;  // true if any oscillator has non-neutral out level velocity sensitivity
    uint8_t oscReset = 0;    // OSCReset: bit 0 resets oscillator phase to 0 on note-on; bit 1 (Tune) clears driftMean
    float keyAmp[128] = {};  // and at each key, uncapped (ampKeyLaw; velAmp * keyAmp capped at ampHeadroom)
    float ampHeadroom = 1;   // headroom from AmplitudeLevel to 511 (linear gain ceiling for velocity + key follow)
    int8_t velRes[2][128] = {};
    int8_t velSat[2][128] = {};  // saturator drive delta (raw steps, trunc(sens * 80 * ve / 32768))
    bool hasSatVel = false;      // true if either active filter has non-neutral saturator drive velocity sensitivity
    int16_t velFm[2][128] = {};  // FM level delta (raw steps, round(sens * ve / 128))
    bool hasFmVel = false;       // true if osc 1 or 2 has non-neutral FM level velocity sensitivity
    // Remaining oscillator velocity sensitivities (measured 2026-12-17):
    // bit 0: pitch EG depth (multiplier x 128, same curve as velFeg); bit 1: sync pitch (trunc(s*ve*192/32768));
    // bit 2: wave shaper (round(s*ve/128)); bit 3: pulse width (trunc(s*ve/256)); bit 4: ring level (round(s*ve/128)).
    uint8_t oscModVelMask = 0;
    uint8_t velPeg[3][128] = {};
    int16_t velSync[3][128] = {}, velShaper[3][128] = {}, velRing[2][128] = {};
    int8_t velPw[3][128] = {};
    int16_t partEgOff[6] = {};   // part AEG/FEG time offsets (ampA, ampD, ampR, fegA, fegD, fegR; round((raw-64)*255/64), 255 at 127)
    uint8_t wave[3] = {};        // each oscillator's base wave (0-4)
    int8_t velAmpTime[128] = {}, velFegTime[128] = {}, velPegTime[128] = {};  // EG time delta (raw steps, -round(sens * ve / 256))
    bool hasAmpTimeVel = false, hasFegTimeVel = false, hasPegTimeVel = false;
    uint8_t rawPegA = 0, rawPegD = 255, rawPegR = 0;  // stored pitch EG raw times (for velocity time scaling)
    uint8_t velFeg[2][128] = {};  // the EG depth factor x 128
    float rateRatio = 1;    // 44100 / the prepared rate: the filters' poles are the reference's at 44.1 kHz (1: no mapping)
    int16_t cutOffset = 0;  // the part's cutoff offset in raw steps (a destination value set from outside gets it too)
    float fegOffSteps = 0;  // the part's FEG Depth offset in depth steps (added before the depth's stop, also under the boxes)
    // Controller boxes (laws.cpp boxRaw): a box's output is (c + off - 1024) x ratio / 8 within +-8192, c its curve at the
    // source's value (0..1023); a destination moves by its boxes' sum (within +-8192) x span / 8192 raw steps.
    struct Box { uint8_t src, curve; float ratio, off; };
    struct Target { uint8_t box, dest; };
    Box box[16] = {};
    Target target[32] = {};
    uint8_t boxes = 0, targets = 0;
    // Key controller sets 1-4 (driven by per-key polyphonic aftertouch, 0xAn; same curve/ratio/polarity law as boxes).
    struct KeyBox { uint8_t curve; float ratio, off; };
    KeyBox kbox[4] = {};
    Target ktarget[16] = {};
    uint8_t kboxes = 0, ktargets = 0;
    int16_t stored[kDests] = {};  // each destination's raw value before the boxes
    float knob[8] = {};      // the patch's own knob values, 0..1
    float invSrLn2 = 0;      // 1 / (sample rate x ln 2): an envelope time's per-frame log2 coefficient is -invTau x this
    Env amp{}, feg{}, peg{};
    // Ageing (0-200, default 100; laws.cpp releaseAgeRates): per-voice release-time spread across the 16 voice slots.
    uint8_t ageing = 100;
    bool ampAge = false, fegAge = false;
    float ampRelAge[16] = {}, fegRelAge[16] = {};
    float pitchEg[3] = {};   // semitones at Pitch EG level 1, per oscillator
    Lfo lfo[3];              // pitch, filter cutoff, amplitude
    Lfo oscLfo[2];           // oscillators 1-2's own LFOs (the pulse width's)
    int16_t lfoSpeed[4] = {};  // the filter, amplitude and oscillators 1-2's LFO speeds (raw): a box on every LFO's speed adds to them
    float lfoPitch[3] = {};  // semitones at LFO value 1, per oscillator
    float lfoCut[2] = {};    // filter LFO: semitones of cutoff at LFO value 1 (filters 1 and 2)
    float lfoCutPerStep = 0; // the same a step of its depth (a box moves the depth)
    float lfoAmp = 0;        // amplitude LFO: log2 gain = lfoAmp x value - |lfoAmp| (the top is the level; the sign inverts)
    float level = 0;        // linear: amplitude level law, filter out level, calibration (and the saturators' gain)
    float levelBase = 0;    // linear: level without saturator gains (for live filter saturator drive modulation)
    // The saturators (laws.cpp): after the filters, each active filter saturator runs s = z / sqrt(1 + z^2), y = (s + 0.25 s^2 - dc) / k
    // with z = k x (satF1, satF2 in engine units; satF2 includes filter 1's small-signal gain), followed by the amplitude saturator
    // with z = clamp(k e x, +-16/3), s = z / sqrt(1 + z^2), y = (s + 0.116133 s^2) / (k e) - dc (e the amplitude EG); their small-signal
    // gains sit in `level`; sat: any saturator acts.
    bool sat = false;
    float satF1 = 0, satF2 = 0, satCa = 0;
    float f1OutGain = 1;  // linear gain of Filter1FilterOutLevel (scales F2 saturator and amp saturator inputs)
    float satAmpIn = 0, satAmpGain = 1;  // the amplitude saturator's own g_in * filterOut / kSatUnit and linear gain (fixed)
    float satK = 0;  // DC removal one-pole coefficient at 5 Hz (per frame)
    float gain = 1, panL = 0.70710678f, panR = 0.70710678f;  // the caller's level and pan
    // Pan modulation (laws.cpp, core.cpp): per-note random, alternate and key-scaling steps added to box 118 before one +-64 clamp.
    uint8_t panRand = 0;    // raw 0..127 (uniform within +-panRand/2 steps)
    int8_t panAlt = 0;      // -63..+63 steps (raw - 64, -64 clamped to -63), flips sign every note-on
    int8_t panScale = 0;    // -64..+64 steps per 32 keys (raw - 64, +63 as +64)
    bool panMod = false;    // any pan modulation active (false: existing fast path, bit-for-bit unchanged)
    // Unison (laws.cpp): a note sounds as `unison` engine voices (1, 2 or 4), each a whole voice with its own free-running phases and
    // drift; copy c is detuned by uniMul[c] semitones a step of the detune and weighed by uniGain[spread][0 left, 1 right][c] (its level and
    // its place in the spread). The detune and the spread are box destinations: a voice keeps its copy's number (UC).
    uint8_t unison = 1;
    float uniMul[4] = {};
    float uniGain[16][2][4];
    // Self sync (laws.cpp syncLaws; plan.sync[n]): the slave runs at 2^(S / 48) times the oscillator's frequency and restarts at each of
    // its periods, windowed by the master's phase (core.cpp); S = (the sync pitch + (EG depth - 256) x the oscillator's EG + (LFO depth -
    // 256) / 2 x its LFO, within 0-192) x the key scale (1 up to the oscillator's frequency syncF0, falling by 1 / 4 an octave above it);
    // boxes move the pitch and both depths (DSync, DSyncEg, DSyncLfo). The synced sound's oscillators pass a one-pole high-pass (hpK a frame).
    // Noise (laws.cpp, plan.noise): per voice a uniform white source through a first-order shelf (the tone), at the level law times
    // noiseGain (the calibration); noiseSel: after the filters (to the amplifier) instead of before them.
    bool noiseSel = false;
    float noiseGain = 0;
    float syncLg0 = 0;      // log2 of syncF0's phase increment
    float syncOct = 0, syncKey = 0, syncEgStep = 0, syncLfoStep = 0;  // the laws' slopes (laws.inc kSyncOct, kSyncKey, kSyncEg, kSyncLfo)
    float shaperEg[3] = {}, shaperLfo[2] = {};  // wave shaper EG depth (steps at EG 1) and LFO depth (steps at LFO 1)
    Env oscEg[3]{};
    float hpK = 0;
    float modelHpK = 0;     // model oscillator high-pass coefficient (0: off); latched per note in MHPK
    float modelInvert = 0;  // model output polarity invert (0: normal, 1: inverted); latched per note in MINV
    // Modifier wave folder (measured 2026-12-17): pre-filter after oscillator mixer and HPF, types 0-1, texture 0-255.
    struct FoldCoef { float dpt, mix, slope, gain; };
    struct Folder {
        uint8_t depth = 0, tex = 128, type = 1;
        bool hasVel = false;
        int16_t vel[128] = {};
        float texA = 0, texB = 0, texC = 0, texD = 0;
        float egDpt = 0, lfoDpt = 0, egMix = 0, lfoMix = 0;
        Env eg{};
        Lfo lfo{};
    } folder;
    // Key-on delay (measured 2026-12-17 against reference): frames at prepared rate (or tempo-synced note length 5-21).
    uint32_t delayFrames = 0;
    bool delaySync = false;
    uint8_t delayNote = 14;
    // Part LFO (measured 2026-12-17): one oscillator per sound with up to 3 destination slots (79-88, except 86).
    struct PartLfoSlot { uint8_t dest; uint8_t depth; float oscRatio[3]; float fltRatio[2]; };
    struct PartLfo {
        uint8_t slots = 0, wave = 0, reset = 2, cycle = 16, slope = 0;
        float rate = 0;  // cycles per frame
        float phase0 = 0;
        float delay = 0, fadeIn = 0, hold = -1.f, fadeOut = 0;  // seconds (hold < 0: infinite)
        int8_t step[16] = {};
        PartLfoSlot slot[3] = {};
    } partLfo;
};
// Wave folder depth-dependent coefficients for type (0 or 1) and clamped depth (0..255).
Sound::FoldCoef folderCoef(int type, int depth);
// Map a Key Controller Set destination (1..58) to its controller box destination number (-1 if unbuilt/out of scope).
int keyDestToBoxDest(int kd);
// The destinations' raw values with the boxes at the given source values (src: 0..1023 per source; knob: 0..1).
// stored: each destination's value before the boxes (null: the sound's own); mod: added to each destination's box sum before
// its clamp (null: none); kpres: if >= 0, evaluate s.kbox at this per-voice polyphonic aftertouch (0..1024) and sum before clamp.
void boxRaw(const Sound& s, const float* src, const float* knob, int16_t* raw, const int16_t* stored = nullptr, const float* mod = nullptr, float kpres = -1.f);

// Per-voice fields. Oscillators, filters, amplitude ramps, envelopes, voice data.
enum Field {
    PH1, PH2, PH3, INC1, DINC1, INC2, DINC2, INC3, DINC3, TA1, TB1, TW1, DTW1, TA2, TB2, TW2, DTW2, TA3, TB3, TW3, DTW3,
    PW1, DPW1, PW2, DPW2, PW3, DPW3, LO1, LO2, LOR1, LOR2,
    L1, L2, L3, L4, LF, DLF, LQA, DLQA, LQB, DLQB, LFB, DLFB, LK, DLK, LPZ,
    H1, H2, H3, H4, HF, DHF, HQA, DHQA, HQB, DHQB, HFB, DHFB, HK, DHK, HPZ,
    GL, DGL, GR, DGR,
    AENV, ASTG, AEND, ALOW, FENV, FSTG, FEND, FLOW, PENV, PSTG, PEND, PLOW,
    LP0, LP1, LP2, LR0, LR1, LR2, LT,
    KEY, GOFF, GRATE, DS1, DS2, DS3, DA1, DB1, DP1, DA2, DB2, DP2, DA3, DB3, DP3, DCUT, DCUT2, VFEG, VFEG2, VRES, VRES2, VSAT1, VSAT2, VFM1, VFM2, VAMPT, VFEGT, VPEGT, VPEG1, VPEG2, VPEG3, VSYNC1, VSYNC2, VSYNC3, VSH1, VSH2, VSH3, VPW1, VPW2, VPW3, VRING1, VRING2, VOL, VELG, VO1, VO2, VO3, FADE, DFADE, FRESH, SAT1, SAT2, SATC, SDC, SDC2, SDCA, UC,
    PS1, PS2, PS3, SR1, DSR1, SR2, DSR2, SR3, DSR3, SD1, SD2, SD3,  // sync: the slave's phase, its ratio (ramped) and the window's depth
    SHM1, DSHM1, SHM2, DSHM2, SHM3, DSHM3, SHK1, DSHK1, SHK2, DSHK2, SHK3, DSHK3,  // wave shaper: mix m and drive k (ramped)
    OE1, OS1, OEND1, OLOW1, OE2, OS2, OEND2, OLOW2, OE3, OS3, OEND3, OLOW3, HPL,  // the oscillators' EGs; the high-pass's low-pass state
    NLP,  // the noise shelf's low-pass state
    FS0, FS1, VFOLD, ME, MS, MEND, MLOW, MLP, MLR,  // modifier wave folder: 2 filter states, vel delta, EG, LFO
    MVO, MLV,  // modifier EG and LFO values (control step -> waveFolderRun)
    PANM, // per-voice pan modulation steps (alt + scaling + random)
    MHPK, MINV,  // the model's oscillator high-pass coefficient (0: off) and output polarity invert (0 or 1) latched at note-on
    QEND,  // released: the amplitude envelope level at or under which the note's output gain is below -96 dBFS (0: none; the end test only)
    NFIELDS
};
constexpr int kStageAttack = 0, kStageDecay = 1, kStageRelease = 2;

struct Pool {
    alignas(64) float f[NFIELDS][kMaxVoices];
    uint8_t voice[kMaxVoices];   // the caller's voice slot of each position
    uint8_t channel[kMaxVoices];
    uint8_t midiKey[kMaxVoices] = {}; // played MIDI key (0..127), for polyphonic aftertouch matching
    uint8_t age[kMaxVoices] = {};     // each voice's ageing rank (0..15)
    float kpres[kMaxVoices] = {};     // per-voice polyphonic aftertouch (0..1024, mapped via sevenBit; reset on note-on)
    uint32_t rng[kMaxVoices];    // each voice's random source (drift knots)
    alignas(16) uint32_t nrng[kMaxVoices];  // and its noise generator's (xorshift, never 0)
    uint32_t n = 0;              // voices 0..n-1 are live
};

}  // namespace vcore
