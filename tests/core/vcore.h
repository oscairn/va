// SPDX-License-Identifier: AGPL-3.0-or-later
// The Rust core (crates/va-core) as its C++ tests see it, over the C functions of tests/vcore-capi.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace vcore {

enum Param : uint16_t {
#define X(id, name, lo, hi, def) id,
#include "../../core/params.inc"
#undef X
    kParamCount
};
constexpr uint32_t kMaxVoices = 64;
constexpr int kTabN = 2048, kLevels = 41, kSources = 38, kDests = 82, kCurveCount = 273;
constexpr float kTabPeak = 1.281f;
// The destinations the tests name (crates/va-core/src/sound.rs `dest`).
enum Dest : uint8_t { DPitchDepth1, DPitchDepth2, DOscLevel1, DOscLevel2, DCutoff, DFegDepth, DReso, DFegAttack, DFegDecay,
                      DFegRelease, DAmpAttack, DAmpDecay, DAmpRelease, DPitchDepth3, DCutoff2, DFegDepth2, DReso2, DSat1 = 53 };
constexpr int kDestPitch = 54;  // the reference's number

struct Patch {
    int16_t v[kParamCount];
    Patch();
    int operator[](Param p) const { return v[p]; }
    bool set(Param p, int x);
};
struct Gap { uint32_t param; char why[200]; };
enum class Wave : uint8_t { Off, Saw, Pulse };
struct PlanDesc {
    Wave osc[3];
    bool oscLfo[3], sync[3], shaper[3], oscEg[3], pitchEg, fm[2], ring[2], mod3, noise, folder, modEg, modLfo, waveBox;
    uint8_t filter[2];
    bool lfo[3];
    uint8_t boxes;
    bool sat;
};
struct Cost { double voiceBlock, rest; };
struct Env { float la, ld, lr, lrLow, sustain, endHigh, endLow, threshold; };
struct Lfo { float rate; uint8_t wave; bool reset; float phase0, delay, fadeRate; };

// A compiled sound: the laws the tests read (vcore-capi `View`).
struct Sound {
    struct Filter { uint8_t type; float cut, feg, res, keyFollow; };
    struct Box { uint8_t src; uint16_t curve; float ratio, off; };
    struct PartLfoSlot { uint8_t dest, from; float oscRatio[3], fltRatio[2]; };
    struct PartLfo {
        uint8_t slots, wave, reset, cycle, slope;
        float rate, random, phase0, delay, fadeIn, hold, fadeOut;
        int8_t step[16];
        PartLfoSlot slot[3];
    };
    void* whole = nullptr;
    float osc[3], pw[3], pitch[3], driftMean, driftCutSpread;
    Filter flt[2];
    bool hasSatVel, sat;
    uint8_t boxes, kboxes;
    Box box[16], kbox[4];
    Env amp, feg;
    Lfo lfo[3];
    float lfoPitch[3], lfoCut[2], level;
    int16_t partEgOff[6];
    PartLfo partLfo;
    int8_t velRes[2][128], velSat[2][128];
    int16_t velFm[2][128];
    int8_t velAmpTime[128], velFegTime[128], velPegTime[128];
    uint8_t velPeg[3][128];
    Sound() {}
    Sound(const Sound&) = delete;
    Sound& operator=(const Sound&) = delete;
    ~Sound();
};
struct VoiceState { bool sounding, releasing; float level; uint64_t age; };
struct RustCore;

extern "C" {
size_t vc_view_size();
void vc_compile(const RustCore*, const Patch*, Sound*);
void vc_sound_free(void*);
void vc_box_raw(const void*, const float*, const float*, int16_t*);
void vc_patch_default(Patch*);
bool vc_patch_set(Patch*, uint32_t, int);
bool vc_patch_read(const char*, Patch*, char*, size_t);
size_t vc_patch_write(const Patch*, char*, size_t);
int vc_find_param(const char*);
uint32_t vc_not_covered(const Patch*, Gap*, uint32_t);
bool vc_key_sounds(const Patch*, int, int);
void vc_describe(const Patch*, PlanDesc*);
void vc_cost(const PlanDesc*, Cost*);
const float* vc_band_tables();
const float* vc_osc_level();
const int16_t* vc_curve_y(size_t);
size_t vc_curve_count();
float vc_curve_knot(size_t);
int vc_find_curve(int, int, int, int);
float vc_curve_at(size_t, float);
RustCore* vc_new();
void vc_free(RustCore*);
void vc_prepare(RustCore*, double);
void vc_load(RustCore*, uint32_t, const Patch*);
void vc_set_gain(RustCore*, uint32_t, float, float);
void vc_set_tempo(RustCore*, double);
void vc_note_on(RustCore*, uint32_t, uint32_t, int, int, float);
void vc_note_off(RustCore*, uint32_t);
void vc_choke(RustCore*, uint32_t, uint32_t);
void vc_kill(RustCore*, uint32_t);
void vc_set_controller(RustCore*, int, int, float);
void vc_reset_controllers(RustCore*, int);
void vc_set_key_pressure(RustCore*, int, int, float);
void vc_set_destination(RustCore*, uint32_t, int, int);
void vc_reset(RustCore*);
void vc_seed(RustCore*, uint32_t);
uint32_t vc_voice_count(RustCore*);
uint32_t vc_changes(RustCore*);
void vc_voice(const RustCore*, uint32_t, VoiceState*);
void vc_render(RustCore*, float*, float*, uint32_t);
}

inline Patch::Patch() { vc_patch_default(this); }
inline bool Patch::set(Param p, int x) { return vc_patch_set(this, p, x); }
inline bool operator==(const Patch& a, const Patch& b) { return !std::memcmp(a.v, b.v, sizeof a.v); }
inline size_t writePatch(const Patch& p, char* out, size_t cap) { return vc_patch_write(&p, out, cap); }
inline bool readPatch(const char* text, Patch& out, char* error, size_t cap) { return vc_patch_read(text, &out, error, cap); }
inline uint32_t notCovered(const Patch& p, Gap* out, uint32_t cap) { return vc_not_covered(&p, out, cap); }
inline bool keySounds(const Patch& p, int key, int velocity) { return vc_key_sounds(&p, key, velocity); }
inline int unisonVoices(const Patch& p) { return 1 << (p[Unison] < 2 ? p[Unison] : 2); }
inline PlanDesc describe(const Patch& p) { PlanDesc d; vc_describe(&p, &d); return d; }
inline Cost estimateCost(const PlanDesc& d) { Cost c; vc_cost(&d, &c); return c; }
inline const float* bandTables() { return vc_band_tables(); }
struct Curve { const int16_t* y; };
struct CurveList { Curve operator[](size_t id) const { return {vc_curve_y(id)}; } };
constexpr CurveList kCurves{};
inline float curveKnot(int v) { return vc_curve_knot(size_t(v)); }
inline int findCurve(int bank, int type, int p1, int p2) { return vc_find_curve(bank, type, p1, p2); }
inline float curveAt(int id, float s) { return vc_curve_at(size_t(id), s); }
struct LawTables { const float* oscLevel; };
inline const LawTables& lawTables() { static const LawTables t{vc_osc_level()}; return t; }
inline void boxRaw(const Sound& s, const float* src, const float* knob, int16_t* raw) { vc_box_raw(s.whole, src, knob, raw); }
inline Sound::~Sound() { vc_sound_free(whole); }

class Core {
public:
    Core() : c(vc_new()) { if (vc_view_size() != sizeof(Sound) || vc_curve_count() != size_t(kCurveCount)) std::abort(); }
    ~Core() { vc_free(c); }
    Core(const Core&) = delete;
    Core& operator=(const Core&) = delete;
    void prepare(double sampleRate) { vc_prepare(c, sampleRate); }
    void compile(Sound& out, const Patch& p) const { vc_compile(c, &p, &out); }
    void load(uint32_t sound, const Patch& p) { vc_load(c, sound, &p); }
    void setGain(uint32_t sound, float gain, float pan) { vc_set_gain(c, sound, gain, pan); }
    void setTempo(double bpm) { vc_set_tempo(c, bpm); }
    void noteOn(uint32_t voice, uint32_t sound, int channel, int key, float velocity) { vc_note_on(c, voice, sound, channel, key, velocity); }
    void noteOff(uint32_t voice) { vc_note_off(c, voice); }
    void choke(uint32_t voice, uint32_t frames) { vc_choke(c, voice, frames); }
    void kill(uint32_t voice) { vc_kill(c, voice); }
    void setController(int channel, int source, float value) {
        if (source < 0) vc_reset_controllers(c, channel); else vc_set_controller(c, channel, source, value);
    }
    void setKeyPressure(int channel, int key, float value) { vc_set_key_pressure(c, channel, key, value); }
    void setDestination(uint32_t sound, int dest, int value) { vc_set_destination(c, sound, dest, value); }
    void reset() { vc_reset(c); }
    void seed(uint32_t s) { vc_seed(c, s); }
    void render(float* left, float* right, uint32_t frames) { vc_render(c, left, right, frames); }
    uint32_t voiceCount() const { return vc_voice_count(c); }
    uint32_t changes() const { return vc_changes(c); }
    VoiceState voice(uint32_t v) const { VoiceState s; vc_voice(c, v, &s); return s; }

private:
    RustCore* c;
};

}  // namespace vcore
