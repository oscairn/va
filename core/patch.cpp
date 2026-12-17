// SPDX-License-Identifier: AGPL-3.0-or-later
// The patch: defaults, text form, coverage and the plan a patch needs.
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>

#include "vcore.h"

namespace vcore {
double cutoffHz(int raw);  // laws.cpp: the cutoff law
int satIndex(int drive);   // laws.cpp: a measured saturator drive's index (-1: not measured)

const ParamDef kParamDefs[kParamCount] = {
#define X(id, name, lo, hi, def) {#id, name, lo, hi, def},
#include "params.inc"
#undef X
};

Patch::Patch() { for (int i = 0; i < kParamCount; ++i) v[i] = kParamDefs[i].def; }
bool Patch::set(Param p, int x) {
    if (p >= kParamCount || x < kParamDefs[p].lo || x > kParamDefs[p].hi) return false;
    v[p] = int16_t(x);
    return true;
}
bool operator==(const Patch& a, const Patch& b) { return !std::memcmp(a.v, b.v, sizeof a.v); }

int findParam(const char* id, size_t n) {
    for (int i = 0; i < kParamCount; ++i)
        if (std::strlen(kParamDefs[i].id) == n && !std::memcmp(kParamDefs[i].id, id, n)) return i;
    return -1;
}

static const char kHeader[] = "vcore-patch/1";

size_t writePatch(const Patch& p, char* out, size_t cap) {
    size_t need = 0;
    auto put = [&](const char* s, size_t n) {
        for (size_t i = 0; i < n; ++i, ++need) if (need + 1 < cap) out[need] = s[i];
    };
    put(kHeader, sizeof kHeader - 1);
    char buf[96];
    for (int i = 0; i < kParamCount; ++i) {
        if (p.v[i] == kParamDefs[i].def) continue;
        const int n = std::snprintf(buf, sizeof buf, " %s=%d", kParamDefs[i].id, p.v[i]);
        put(buf, size_t(n));
    }
    if (cap) out[need < cap ? need : cap - 1] = 0;
    return need;
}

bool readPatch(const char* text, Patch& out, char* error, size_t cap) {
    auto fail = [&](const char* why, const char* tok, size_t n) {
        if (error && cap) std::snprintf(error, cap, "%s '%.*s'", why, int(n > 60 ? 60 : n), tok);
        return false;
    };
    Patch p;
    const char* s = text ? text : "";
    bool first = true;
    for (;;) {
        while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') ++s;
        if (!*s) break;
        const char* tok = s;
        while (*s && *s != ' ' && *s != '\t' && *s != '\n' && *s != '\r') ++s;
        const size_t n = size_t(s - tok);
        if (first) {
            first = false;
            if (n != sizeof kHeader - 1 || std::memcmp(tok, kHeader, n)) return fail("not a vcore-patch/1 text:", tok, n);
            continue;
        }
        const char* eq = static_cast<const char*>(std::memchr(tok, '=', n));
        if (!eq) return fail("malformed", tok, n);
        const int id = findParam(tok, size_t(eq - tok));
        if (id < 0) return fail("unknown parameter in", tok, n);
        char num[16] = {};
        const size_t nl = size_t(s - eq - 1);
        if (!nl || nl >= sizeof num) return fail("bad value in", tok, n);
        std::memcpy(num, eq + 1, nl);
        char* end = nullptr;
        const long x = std::strtol(num, &end, 10);
        if (*end || !p.set(Param(id), int(x))) return fail("bad value in", tok, n);
    }
    if (first) return fail("empty patch text", "", 0);
    out = p;
    return true;
}

// ---- coverage -----------------------------------------------------------------------------------
namespace {
// The filters' measured reach (va-round5; docs/coverage.md). HPF18 and HPF6 measured from cutoff 340 to 960.
struct Gaps {
    Gap* out; uint32_t cap, n = 0;
    void add(Param p, const char* why) { if (n < cap) out[n] = {p, why}; ++n; }
    // the value must be within [lo, hi]
    void need(const Patch& q, Param p, int lo, int hi, const char* why) { if (q[p] < lo || q[p] > hi) add(p, why); }
};
// Per-oscillator and per-filter parameter blocks are laid out alike: an offset from the first.
constexpr int kOscStride = Osc2OscillatorWave - Osc1OscillatorWave;
constexpr int kFilterStride = Filter2FilterType - Filter1FilterType;
constexpr int kBoxStride = Box2ControllerSetSwitch - Box1ControllerSetSwitch;
constexpr int kKeyBoxStride = PartKeyControllerSet2Switch - PartKeyControllerSet1Switch;
Param osc(int n, Param p1) { return Param(p1 + n * kOscStride); }
Param flt(int n, Param p1) { return Param(p1 + n * kFilterStride); }
Param box(int n, Param p1) { return Param(p1 + n * kBoxStride); }
Param kbox(int n, Param p1) { return Param(p1 + n * kKeyBoxStride); }

// Why a box destination the core does not move is not played, by the reference's destination numbers.
const char* unbuiltDest(int d) {
    if (d <= 51 || (d >= 151 && d <= 374) || (d >= 377 && d <= 400))
        return "controller box on an effect, send, arpeggio, motion sequence or part mixing parameter: the host's, not the engine's";
    if (d == 132 || d == 133 || d == 403 || d >= 406)
        return "controller box on the wave shaper or the modifier: out of scope";
    if (d == 120 || d == 121 || d == 126) return "controller box on the pitch or pulse width EG: not built";
    if (d >= 56 && d <= 59) return "controller box on the part LFO: not built";
    return "controller box destination: not built";
}

// The raw range each box destination reaches: a knob source at the patch's own knob value, any other source over its
// whole range (a performance controller); the boxes' outputs summed as the reference does (laws.cpp boxRaw).
struct Reach { int lo[kDests], hi[kDests]; bool moved[kDests]; };
void reach(const Patch& q, Gaps& g, Reach& r) {
    float lo[kDests] = {}, hi[kDests] = {};
    bool any[kDests] = {};
    bool oscCan[3] = {q[Osc1OscillatorOutLevel] != 0, q[Osc2OscillatorOutLevel] != 0, q[Osc3OscillatorOutLevel] != 0};
    for (int b = 0; b < 16; ++b)
        if (q[box(b, Box1ControllerSetSwitch)] && q[box(b, Box1ControllerSetRatio)] != 128 && q[box(b, Box1ControllerSetDestination)] == kDestOscLevel)
            for (int n = 0; n < 3; ++n) oscCan[n] |= q[Param(osc(n, Osc1OscillatorControllerSet1Switch) + b)] != 0;
    for (int k = 0; k < 4; ++k)
        if (q[kbox(k, PartKeyControllerSet1Switch)] && q[kbox(k, PartKeyControllerSet1Ratio)] != 128 && keyDestToBoxDest(q[kbox(k, PartKeyControllerSet1Destination)]) == kDestOscLevel)
            for (int n = 0; n < 3; ++n) oscCan[n] |= q[Param(osc(n, Osc1OscillatorKeyControllerSet1Switch) + k)] != 0;
    for (int b = 0; b < 16; ++b) {
        if (!q[box(b, Box1ControllerSetSwitch)]) continue;
        if (q[box(b, Box1ControllerSetRatio)] == 128) continue;  // ratio 0: its output, (c + o - 1024) x ratio / 8, is 0 whatever it drives
        const int src = q[box(b, Box1ControllerSetSource)], dest = q[box(b, Box1ControllerSetDestination)];
        Dest d[4]; int nd = 0;
        auto oscOn = [&](int n) { return oscCan[n] && q[Param(osc(n, Osc1OscillatorControllerSet1Switch) + b)]; };
        const bool f1 = q[Filter1FilterType] && q[Param(Filter1FilterControllerBox1Switch + b)];
        const bool f2 = q[Filter2FilterType] && q[Param(Filter2FilterControllerBox1Switch + b)];
        switch (dest) {
        case kDestPitchDepth: for (int n = 0; n < 2; ++n) if (oscOn(n)) d[nd++] = Dest(DPitchDepth1 + n); if (oscOn(2)) d[nd++] = DPitchDepth3; break;
        case kDestOscLevel: for (int n = 0; n < 2; ++n) if (q[Param(osc(n, Osc1OscillatorControllerSet1Switch) + b)]) d[nd++] = Dest(DOscLevel1 + n); if (q[Param(Osc3OscillatorControllerSet1Switch + b)]) d[nd++] = DOscLevel3; break;
        case kDestCutoff: case kDestFegDepth: case kDestReso: case kDestSat:
            if (f1) d[nd++] = dest == kDestCutoff ? DCutoff : dest == kDestFegDepth ? DFegDepth : dest == kDestReso ? DReso : DSat1;
            if (f2) d[nd++] = dest == kDestCutoff ? DCutoff2 : dest == kDestFegDepth ? DFegDepth2 : dest == kDestReso ? DReso2 : DSat2;
            break;
        case kDestFegAttack: d[nd++] = DFegAttack; break;
        case kDestFegDecay: d[nd++] = DFegDecay; break;
        case kDestFegRelease: d[nd++] = DFegRelease; break;
        case kDestAmpAttack: d[nd++] = DAmpAttack; break;
        case kDestAmpDecay: d[nd++] = DAmpDecay; break;
        case kDestAmpRelease: d[nd++] = DAmpRelease; break;
        case kDestFreq: for (int n = 0; n < 3; ++n) if (oscOn(n)) d[nd++] = Dest(DFreq1 + n); break;
        case kDestPw:
            for (int n = 0; n < 2; ++n) if (oscOn(n)) d[nd++] = Dest(DPw1 + n);
            if (oscOn(2)) d[nd++] = DPw3;
            break;
        case kDestPwLfo:
            for (int n = 0; n < 2; ++n) if (oscOn(n)) d[nd++] = Dest(DPwLfo1 + n);
            if (oscOn(2)) g.add(box(b, Box1ControllerSetDestination), "controller box on oscillator 3's pulse width LFO depth: not built");
            break;
        case kDestLfoCutDepth:
            if (f1) d[nd++] = DLfoCutDepth;
            if (f2) d[nd++] = DLfoCutDepth2;
            break;
        case kDestPitchLfoSpeed: d[nd++] = DLfoSpeed; break;
        case kDestWave: for (int n = 0; n < 3; ++n) if (oscOn(n)) d[nd++] = Dest(DWave1 + n); break;
        case kDestPorta: if (q[PortamentoMaster] && q[PartPortamentoSwitch]) d[nd++] = DPorta; break;
        case kDestPitch: d[nd++] = DPitch; break;
        case kDestLfoAll: d[nd++] = DLfoAll; break;
        case kDestAmpLfo: d[nd++] = DAmpLfo; break;
        case kDestUniDet: if (q[Unison]) d[nd++] = DUniDet; break;
        case kDestUniSpread: if (q[Unison]) d[nd++] = DUniSpread; break;
        case kDestMono: d[nd++] = DMono; break;
        case kDestPan: d[nd++] = DPan; break;
        case kDestSync: for (int n = 0; n < 3; ++n) if (oscOn(n)) d[nd++] = Dest(DSync1 + n); break;
        case kDestSyncEg: for (int n = 0; n < 3; ++n) if (oscOn(n)) d[nd++] = Dest(DSyncEg1 + n); break;
        case kDestSyncLfo: for (int n = 0; n < 3; ++n) if (oscOn(n)) d[nd++] = Dest(DSyncLfo1 + n); break;
        case kDestShaper: for (int n = 0; n < 3; ++n) if (oscOn(n)) d[nd++] = Dest(DShaper1 + n); break;
        case kDestFm: for (int n = 0; n < 2; ++n) if (oscOn(n)) d[nd++] = Dest(DFm1 + n); break;
        case kDestRing: for (int n = 0; n < 2; ++n) if (oscOn(n)) d[nd++] = Dest(DRing1 + n); break;
        case kDestNoise: d[nd++] = DNoise; break;
        case kDestNoiseTone: if (q[NoiseGeneratorOutLevel]) d[nd++] = DNoiseTone; break;
        default: g.add(box(b, Box1ControllerSetDestination), unbuiltDest(dest)); continue;
        }
        if (!nd) continue;  // reaches no unit that sounds
        const bool knob = src >= 8 && src <= 15;
        if (src == 4 || src == 5) { g.add(box(b, Box1ControllerSetSource), "controller box source foot controller 2 / foot switch: their rest values measured (top / 0), their value map not"); continue; }
        if (src >= kSources) { g.add(box(b, Box1ControllerSetSource), "controller box source: not built (sequenced and envelope-following sources)"); continue; }
        const int curve = findCurve(q[box(b, Box1ControllerSetCurveBank)], q[box(b, Box1ControllerSetCurveType)],
                                    q[box(b, Box1ControllerSetCurveParameter1)], q[box(b, Box1ControllerSetCurveParameter2)]);
        if (curve < 0) { g.add(box(b, Box1ControllerSetCurveType), "controller box curve: not measured"); continue; }
        float clo, chi;
        if (knob) {
            const float s = float(q[Param(PartAssignableKnob1Value + src - 8)]);
            if (curve > 0) {  // a measured curve holds at its knots only
                bool onKnot = false;
                for (int v = 0; v < 128; ++v) { const float k = curveKnot(v); onKnot |= s > k - 2.5f && s < k + 2.5f; }
                if (!onKnot) g.add(box(b, Box1ControllerSetCurveType), "controller box curve: measured at the mod wheel's 128 values, the knob is between them");
            }
            clo = chi = curveAt(curve, s);
        } else {  // the 7-bit sources land on the knots; the bend (v / 16) between them
            if (curve > 0 && src == 0) g.add(box(b, Box1ControllerSetCurveType), "controller box curve: measured at the mod wheel's 128 values, the pitch bend moves between them");
            clo = 1e9f; chi = -1e9f;
            for (int v = 0; v < 128; ++v) { const float c = curveAt(curve, curveKnot(v)); clo = c < clo ? c : clo; chi = c > chi ? c : chi; }
        }
        const int rr = q[box(b, Box1ControllerSetRatio)] - 128;
        const float ratio = float(rr == 127 ? 128 : rr), off = q[box(b, Box1ControllerSetPolarity)] ? 512.f : 1024.f;
        auto out = [&](float c) { const float o = (c + off - 1024) * ratio / 8; return o < -8192 ? -8192.f : o > 8192 ? 8192.f : o; };
        const float a = out(clo), z = out(chi);
        for (int i = 0; i < nd; ++i) { lo[d[i]] += a < z ? a : z; hi[d[i]] += a < z ? z : a; any[d[i]] = true; }
    }
    // Key controller sets 1-4 (driven by per-key polyphonic aftertouch, 0xAn; same curve/ratio/polarity law as controller boxes).
    for (int k = 0; k < 4; ++k) {
        if (!q[kbox(k, PartKeyControllerSet1Switch)]) continue;
        if (q[kbox(k, PartKeyControllerSet1Ratio)] == 128) continue;
        const int kd = q[kbox(k, PartKeyControllerSet1Destination)];
        const int dest = keyDestToBoxDest(kd);
        if (dest < 0) {
            const char* why = (kd >= 56 && kd <= 58) ? "key controller box on the modifier: out of scope" : "key controller box destination: not built";
            g.add(kbox(k, PartKeyControllerSet1Destination), why);
            continue;
        }
        Dest d[4]; int nd = 0;
        auto oscOn = [&](int n) { return oscCan[n] && q[Param(osc(n, Osc1OscillatorKeyControllerSet1Switch) + k)]; };
        const bool f1 = q[Filter1FilterType] && q[Param(Filter1FilterKeyControllerBox1Switch + k)];
        const bool f2 = q[Filter2FilterType] && q[Param(Filter2FilterKeyControllerBox1Switch + k)];
        switch (dest) {
        case kDestPitchDepth: for (int n = 0; n < 2; ++n) if (oscOn(n)) d[nd++] = Dest(DPitchDepth1 + n); if (oscOn(2)) d[nd++] = DPitchDepth3; break;
        case kDestOscLevel:
            for (int n = 0; n < 2; ++n) if (q[Param(osc(n, Osc1OscillatorKeyControllerSet1Switch) + k)]) d[nd++] = Dest(DOscLevel1 + n);
            if (q[Param(Osc3OscillatorKeyControllerSet1Switch + k)]) d[nd++] = DOscLevel3;
            break;
        case kDestCutoff: case kDestFegDepth: case kDestReso: case kDestSat:
            if (f1) d[nd++] = dest == kDestCutoff ? DCutoff : dest == kDestFegDepth ? DFegDepth : dest == kDestReso ? DReso : DSat1;
            if (f2) d[nd++] = dest == kDestCutoff ? DCutoff2 : dest == kDestFegDepth ? DFegDepth2 : dest == kDestReso ? DReso2 : DSat2;
            break;
        case kDestFreq: for (int n = 0; n < 3; ++n) if (oscOn(n)) d[nd++] = Dest(DFreq1 + n); break;
        case kDestPw:
            for (int n = 0; n < 2; ++n) if (oscOn(n)) d[nd++] = Dest(DPw1 + n);
            if (oscOn(2)) d[nd++] = DPw3;
            break;
        case kDestPwLfo:
            for (int n = 0; n < 2; ++n) if (oscOn(n)) d[nd++] = Dest(DPwLfo1 + n);
            if (oscOn(2)) g.add(kbox(k, PartKeyControllerSet1Destination), "key controller box on oscillator 3's pulse width LFO depth: not built");
            break;
        case kDestLfoCutDepth:
            if (f1) d[nd++] = DLfoCutDepth;
            if (f2) d[nd++] = DLfoCutDepth2;
            break;
        case kDestPitchLfoSpeed: d[nd++] = DLfoSpeed; break;
        case kDestWave: for (int n = 0; n < 3; ++n) if (oscOn(n)) d[nd++] = Dest(DWave1 + n); break;
        case kDestPitch: d[nd++] = DPitch; break;
        case kDestLfoAll: d[nd++] = DLfoAll; break;
        case kDestAmpLfo: d[nd++] = DAmpLfo; break;
        case kDestUniDet: if (q[Unison]) d[nd++] = DUniDet; break;
        case kDestUniSpread: if (q[Unison]) d[nd++] = DUniSpread; break;
        case kDestPan: d[nd++] = DPan; break;
        case kDestSync: for (int n = 0; n < 3; ++n) if (oscOn(n)) d[nd++] = Dest(DSync1 + n); break;
        case kDestSyncLfo: for (int n = 0; n < 3; ++n) if (oscOn(n)) d[nd++] = Dest(DSyncLfo1 + n); break;
        case kDestShaper: for (int n = 0; n < 3; ++n) if (oscOn(n)) d[nd++] = Dest(DShaper1 + n); break;
        case kDestFm: for (int n = 0; n < 2; ++n) if (oscOn(n)) d[nd++] = Dest(DFm1 + n); break;
        case kDestRing: for (int n = 0; n < 2; ++n) if (oscOn(n)) d[nd++] = Dest(DRing1 + n); break;
        case kDestNoise: d[nd++] = DNoise; break;
        case kDestNoiseTone: if (q[NoiseGeneratorOutLevel]) d[nd++] = DNoiseTone; break;
        default: break;
        }
        if (!nd) continue;
        const int curve = findCurve(q[kbox(k, PartKeyControllerSet1CurveBank)], q[kbox(k, PartKeyControllerSet1CurveType)],
                                    q[kbox(k, PartKeyControllerSet1CurveParameter1)], q[kbox(k, PartKeyControllerSet1CurveParameter2)]);
        if (curve < 0) { g.add(kbox(k, PartKeyControllerSet1CurveType), "key controller box curve: not measured"); continue; }
        float clo = 1e9f, chi = -1e9f;
        for (int v = 0; v < 128; ++v) { const float c = curveAt(curve, curveKnot(v)); clo = c < clo ? c : clo; chi = c > chi ? c : chi; }
        const int rr = q[kbox(k, PartKeyControllerSet1Ratio)] - 128;
        const float ratio = float(rr == 127 ? 128 : rr), off = q[kbox(k, PartKeyControllerSet1Polarity)] ? 512.f : 1024.f;
        auto out = [&](float c) { const float o = (c + off - 1024) * ratio / 8; return o < -8192 ? -8192.f : o > 8192 ? 8192.f : o; };
        const float a = out(clo), z = out(chi);
        for (int i = 0; i < nd; ++i) { lo[d[i]] += a < z ? a : z; hi[d[i]] += a < z ? z : a; any[d[i]] = true; }
    }
    const int st[kDests] = {q[Osc1OscillatorPitchLFODepth], q[Osc2OscillatorPitchLFODepth], q[Osc1OscillatorOutLevel], q[Osc2OscillatorOutLevel],
                            [&] { const int c = q[Filter1FilterCutoff] + 16 * (q[PartFilterCutoffFrequency] - 64); return c < 0 ? 0 : c > 1023 ? 1023 : c; }(),  // the part's offset
                            q[Filter1FilterCutoffEGDepth] - 256 + 3 * (q[PartFEGDepth] - 64), q[Filter1FilterResonance], q[FilterCutoffEGAttackTime],
                            q[FilterCutoffEGDecayTime], q[FilterCutoffEGReleaseTime], q[AmplitudeEGAttackTime], q[AmplitudeEGDecayTime],
                            q[AmplitudeEGReleaseTime], q[Osc3OscillatorPitchLFODepth], q[Filter2FilterCutoff], q[Filter2FilterCutoffEGDepth] - 256,
                            q[Filter2FilterResonance], q[Osc1OscillatorPulseWidth], q[Osc2OscillatorPulseWidth], q[Filter1FilterCutoffLFODepth],
                            q[PitchLFOSpeed], 0, 0, 0, q[PartPortamentoTime], 0, 0, q[AmplitudeLevelLFODepth], q[UnisonDetune], q[UnisonSpread], 0, q[Osc1OscillatorWave], q[Osc2OscillatorWave], q[Osc3OscillatorWave], q[PartMonoPolyMode],
                            q[Osc1OscillatorSelfSyncPitch], q[Osc2OscillatorSelfSyncPitch], q[Osc3OscillatorSelfSyncPitch],
                            q[Osc1OscillatorSelfSyncEGDepth], q[Osc2OscillatorSelfSyncEGDepth], q[Osc3OscillatorSelfSyncEGDepth],
                            q[Osc1OscillatorSelfSyncLFODepth], q[Osc2OscillatorSelfSyncLFODepth], q[Osc3OscillatorSelfSyncLFODepth],
                            q[Osc1OscillatorFMLevel], q[Osc2OscillatorFMLevel], q[NoiseGeneratorOutLevel], q[NoiseGeneratorTone],
                            q[Osc1OscillatorRingLevel], q[Osc2OscillatorRingLevel],
                            q[Osc1OscillatorWaveShaper], q[Osc2OscillatorWaveShaper], q[Osc3OscillatorWaveShaper],
                            q[Filter1FilterSaturatorDrive], q[Filter2FilterSaturatorDrive],
                            q[Osc1OscillatorPulseWidthLFODepth], q[Osc2OscillatorPulseWidthLFODepth],
                            q[Osc3OscillatorOutLevel], q[Osc3OscillatorPulseWidth], q[Filter2FilterCutoffLFODepth]};
    for (int d = 0; d < kDests; ++d) {
        auto at = [&](float t) {
            t = t < -8192 ? -8192 : t > 8192 ? 8192 : t;
            const float x = t * kDestDefs[d].span / 8192;
            const int v = st[d] + int(d < DWave1 || d >= DSync1 ? x : x + (x < 0 ? -0.5f : 0.5f));  // as boxRaw
            return v < kDestDefs[d].lo ? int(kDestDefs[d].lo) : v > kDestDefs[d].hi ? int(kDestDefs[d].hi) : v;
        };
        r.lo[d] = any[d] ? at(lo[d]) : st[d]; r.hi[d] = any[d] ? at(hi[d]) : st[d];
        r.moved[d] = any[d] && (r.lo[d] != st[d] || r.hi[d] != st[d]);
    }
}
}  // namespace

uint32_t notCovered(const Patch& q, Gap* out, uint32_t cap) {
    Gaps g{out, cap};
    Reach r;
    reach(q, g, r);
    // common: key-on delay (0-127 and tempo sync 5-21) verified and built (2026-12-17)
    // OSCReset (0-3, 2026-12-17): bit 0 resets oscillator phases to 0 on note-on (Phase/Full); bit 1 removes pitch drift mean (Tune/Full).
    // ageing (va-round7 X1 / G2, va-round8 D / R2, va-aging-2026-12-16): no effect on voltage drift (0-200 at drift 0 and 100,
    // 100-200 at drift 64); its deterministic 16-voice release-time spread is built for both amplitude and filter EGs.
    // noise (va-units-2026-12-14 U, V): built; its velocity sensitivity not measured
    if (q[NoiseGeneratorOutLevel] || r.moved[DNoise]) g.need(q, NoiseGeneratorOutLevelVelocitySensitivity, 256, 256, "noise velocity sensitivity: no measured law");
    // oscillators
    for (int n = 0; n < 3; ++n) {
        const int level = q[osc(n, Osc1OscillatorOutLevel)];
        const Dest dl = n < 2 ? Dest(DOscLevel1 + n) : DOscLevel3;
        const Dest dpw = n < 2 ? Dest(DPw1 + n) : DPw3;
        if (!level && r.hi[dl] <= 0) continue;
        const int w = q[osc(n, Osc1OscillatorWave)];
        // a box on the wave (va-round7 A2): the table swapped at a control step, so only where every wave it reaches is one table read
        if (r.moved[DWave1 + n] && (q[osc(n, Osc1OscillatorPulseWidth)] != 128 || q[osc(n, Osc1OscillatorPulseWidthEGDepth)] != 128 || r.moved[dpw] || (n < 2 && (q[osc(n, Osc1OscillatorPulseWidthLFODepth)] != 128 || r.moved[DPwLfo1 + n]))))
            g.add(osc(n, Osc1OscillatorWave), "controller box on the wave with a pulse width other than 128 or moving: not built");
        if (n == 2) {  // oscillator 3: pulse width, PW EG, PW box and level box built (2026-12-17); its own LFO not built
            if (w == 2 && q[osc(n, Osc1OscillatorPulseWidthLFODepth)] != 128)
                g.add(osc(n, Osc1OscillatorPulseWidthLFODepth), "oscillator 3's LFO: not built");
        } else {
            const int pwd = q[osc(n, Osc1OscillatorPulseWidthLFODepth)];
            if ((w == 2 && (pwd != 128 || r.moved[DPwLfo1 + n])) || q[osc(n, Osc1OscillatorSelfSyncLFODepth)] != 256 || r.moved[DSyncLfo1 + n] || (w == 4 && q[osc(n, Osc1OscillatorWaveShaperLFODepth)] != 128)) {  // the oscillator's LFO runs
                g.need(q, osc(n, Osc1OscillatorLFOSpeed), 0, 320, "oscillator LFO speed over 320: audio rate, not built");
                g.need(q, osc(n, Osc1OscillatorLFODelayTime), 0, 0, "oscillator LFO delay: not measured");
                g.need(q, osc(n, Osc1OscillatorLFOFadeInTime), 0, 0, "oscillator LFO fade-in: not measured");
            }
        }
        g.need(q, osc(n, Osc1OscillatorOutSelect), 0, 0, "output to the amplifier: not built");
        g.need(q, osc(n, Osc1OscillatorOutInvertEnable), 0, 0, "invert: not built");
        const int shVal = q[osc(n, Osc1OscillatorWaveShaper)], shEg = q[osc(n, Osc1OscillatorWaveShaperEGDepth)], shLfo = q[osc(n, Osc1OscillatorWaveShaperLFODepth)];
        const bool shBox = r.moved[DShaper1 + n], shActive = shVal != 0 || shEg != 128 || shLfo != 128 || shBox;
        const bool pwEg = w == 2 && q[osc(n, Osc1OscillatorPulseWidthEGDepth)] != 128;
        // sync / pulse width / shaper EG (va-units-2026-12-14 S, W; va-osc-eg-2026-12-16): its EG has the filter EG's laws (their measured ranges), oscillator 3 has no LFO here
        if (q[osc(n, Osc1OscillatorSelfSyncEGDepth)] != 256 || r.moved[DSyncEg1 + n] || (w == 4 && shEg != 128) || pwEg) {
            g.need(q, osc(n, Osc1OscillatorEGDecayTime), 100, 255, "oscillator EG decay: the filter EG's law, measured 100-255");
            g.need(q, osc(n, Osc1OscillatorEGReleaseTime), 55, 255, "oscillator EG release: the filter EG's law, measured 55-255");
        }
        if (n == 2 && (q[Osc3OscillatorSelfSyncLFODepth] != 256 || r.moved[DSyncLfo3])) g.add(Osc3OscillatorSelfSyncLFODepth, "oscillator 3's LFO: not built");

        // wave shaper (va-units-2026-12-14 U, W): sine law and square (width 128, unchanged) built with EG, LFO (osc 1-2) and box 131;
        // saw, saw 2, triangle, non-square pulse and combinations with sync or FM stay reported
        if (shActive) {
            const bool plainSquare = w == 2 && q[osc(n, Osc1OscillatorPulseWidth)] == 128 && q[osc(n, Osc1OscillatorPulseWidthEGDepth)] == 128 && !r.moved[dpw] && (n == 2 || (q[osc(n, Osc1OscillatorPulseWidthLFODepth)] == 128 && !r.moved[DPwLfo1 + n]));
            if (r.moved[DWave1 + n] || (w != 4 && !plainSquare)) {
                const char* why = (w == 2 || r.moved[DWave1 + n]) ? "wave shaper: measured on sine and square only" : "wave shaper on saw / saw 2 / triangle: law not identified";
                if (shVal) g.add(osc(n, Osc1OscillatorWaveShaper), why);
                if (shEg != 128) g.add(osc(n, Osc1OscillatorWaveShaperEGDepth), why);
                if (shLfo != 128) g.add(osc(n, Osc1OscillatorWaveShaperLFODepth), why);
                if (shBox && !shVal && shEg == 128 && shLfo == 128) g.add(osc(n, Osc1OscillatorWaveShaper), why);
            } else if (w == 4) {
                if (n == 2 && shLfo != 128) g.add(Osc3OscillatorWaveShaperLFODepth, "oscillator 3's LFO: not built");
                const PlanDesc pd = describe(q);
                if (pd.sync[n] || (n < 2 && pd.fm[n])) g.add(osc(n, Osc1OscillatorWaveShaper), "wave shaper with sync or FM on the same oscillator: not modeled");
            }
        }
        // FM (va-units-2026-12-14 V): built on oscillators 1-2; oscillator 3's FM level has no effect (measured at 128)
        if (n < 2 && (q[osc(n, Osc1OscillatorFMLevel)] || r.moved[DFm1 + n]) && (q[osc(n, Osc1OscillatorSelfSyncPitch)] || describe(q).sync[n]))
            g.add(osc(n, Osc1OscillatorFMLevel), "FM on a synced oscillator: measured, not modeled");
        if (n == 2) g.need(q, Osc3OscillatorRingLevel, 0, 0, "oscillator 3's ring level: not measured");
        for (Param p : {Osc1OscillatorPitchEGDepthVelocitySensitivity, Osc1OscillatorSelfSyncPitchVelocitySensitivity,
                        Osc1OscillatorPulseWidthVelocitySensitivity, Osc1OscillatorWaveShaperVelocitySensitivity,
                        Osc1OscillatorRingLevelVelocitySensitivity})
            g.need(q, osc(n, p), 256, 256, "velocity sensitivity: no measured law");
    }
    // filters (va-round5: the reference's sections and their laws, docs/coverage.md)
    for (int f = 0; f < 2; ++f) {
        const int t = q[flt(f, Filter1FilterType)];
        if (!t) continue;
        const Param type = flt(f, Filter1FilterType);
        if (t > 10) { g.add(type, "band-pass filters: not built"); continue; }
        const Dest dc = f ? DCutoff2 : DCutoff, dd = f ? DFegDepth2 : DFegDepth;
        if ((t == 6 || t == 8) && (r.lo[dc] < 340 || r.hi[dc] > 960)) g.add(flt(f, Filter1FilterCutoff), "HPF18 / HPF6: measured at cutoffs 340-960");
        if (f == 1 && q[PartFilterCutoffFrequency] != 64 && !(q[Filter2FilterCutoff] == 0 && q[PartFilterCutoffFrequency] < 64))
            g.add(PartFilterCutoffFrequency, "the part's cutoff offset on filter 2: not measured");
        if (r.lo[dd] < -160) g.add(flt(f, Filter1FilterCutoffEGDepth), "EG depth (with its boxes) under 96: law measured 96-448 (it stops at 448)");
        // filter 1 saturator runs between filter 1 and filter 2 (before F1 out level); saturator/resonance vel sens built (2026-12-17)
    }
    g.need(q, ModifierWaveFolder, 0, 0, "wave folder: out of scope");
    // envelopes (short filter EG decay/release share kAmpRelLow down to 0; EG time vel sens built 2026-12-17)
    g.need(q, AmplitudeLevel, 56, 511, "amplitude level: law measured 56-511");
    // LFOs: speeds above 320 (108 Hz) are audio rate, which the control-rate LFO does not reproduce
    const PlanDesc d = describe(q);
    if (d.pitchEg) {
        g.need(q, PitchEGDecayTime, 100, 255, "pitch EG decay: the filter EG's law, measured 100-255");
        g.need(q, PitchEGReleaseTime, 55, 255, "pitch EG release: the filter EG's law, measured 55-255");
    }
    if (d.lfo[0]) {
        g.need(q, PitchLFOSpeed, 0, 320, "pitch LFO speed over 320: audio rate, not built");
        g.need(q, PitchLFODelayTime, 0, 96, "pitch LFO delay over 96: not measured (law extrapolated past 5.3 s)");
        if (q[PitchLFOFadeInTime] && q[PitchLFOFadeInTime] < 96) g.add(PitchLFOFadeInTime, "pitch LFO fade-in under 96: shorter than 76 ms, not resolved");
    }
    if (d.lfo[1]) {  // depth verified 8-128 steps either way (va-round8 F, round 7 A3; filter 2 verified 2026-12-17); all 5 waves; delay 0-127 and fade-in 0-214 verified 2026-12-17
        g.need(q, FilterCutoffLFOSpeed, 0, 320, "filter LFO speed over 320: audio rate, not built");
        if (d.filter[0]) {
            g.need(q, Filter1FilterCutoffLFODepth, 256 - 128, 256 + 128, "filter LFO depth: verified up to 128 steps from 256");
            if (r.moved[DLfoCutDepth] && (r.lo[DLfoCutDepth] < 128 || r.hi[DLfoCutDepth] > 384))
                g.add(Filter1FilterCutoffLFODepth, "filter LFO depth (with its boxes): verified up to 128 steps from 256");
        }
        if (d.filter[1]) {
            g.need(q, Filter2FilterCutoffLFODepth, 256 - 128, 256 + 128, "filter LFO depth: verified up to 128 steps from 256");
            if (r.moved[DLfoCutDepth2] && (r.lo[DLfoCutDepth2] < 128 || r.hi[DLfoCutDepth2] > 384))
                g.add(Filter2FilterCutoffLFODepth, "filter LFO depth (with its boxes): verified up to 128 steps from 256");
        }
    }
    if (d.lfo[0] && r.moved[DLfoSpeed] && r.hi[DLfoSpeed] > 320) g.add(PitchLFOSpeed, "pitch LFO speed (with its boxes) over 320: audio rate, not built");
    if (r.moved[DLfoAll]) {  // every LFO's speed (119) adds to each one's own
        const bool on[5] = {d.lfo[0], d.lfo[1], d.lfo[2], d.oscLfo[0], d.oscLfo[1]};
        const Param sp[5] = {PitchLFOSpeed, FilterCutoffLFOSpeed, AmplitudeLFOSpeed, Osc1OscillatorLFOSpeed, Osc2OscillatorLFOSpeed};
        for (int k = 0; k < 5; ++k)
            if (on[k] && (k ? q[sp[k]] : r.hi[DLfoSpeed]) + r.hi[DLfoAll] > 320) g.add(sp[k], "LFO speed (with its boxes) over 320: audio rate, not built");
    }
    if (d.lfo[2]) {  // delay and fade-in reuse the pitch LFO's exact laws (verified 2026-12-17)
        g.need(q, AmplitudeLFOSpeed, 0, 320, "amplitude LFO speed over 320: audio rate, not built");
        g.need(q, AmplitudeLFOPhase, 0, 0, "amplitude LFO phase: measured at 0 only");
    }
    // AmplitudeEGTimeVelocitySensitivity built (2026-12-17)
    // part
    if (q[PortamentoMaster] && q[PartPortamentoSwitch]) {
        if (r.moved[DPorta] && (q[PartPortamentoTimeMode] & 1)) g.add(PartPortamentoTime, "controller box on the portamento time in time modes 1 and 3: not built");
        g.need(q, PartLegatoSlope, 0, 0, "legato slope: measured at 0 only");
    }
    g.need(q, PartVolume, 100, 100, "part volume: measured only at 100");
    g.need(q, PartPan, 64, 64, "part pan: measured only at centre");
    g.need(q, PartFEGDepth, 56, 80, "part FEG depth offset: law measured 56-80");
    g.need(q, PartFilterCutoffFrequency, 48, 96, "part cutoff offset: law measured 48-96");
    for (Param p : {PartAEGAttackTime, PartAEGDecayTime, PartAEGSustainLevel, PartAEGReleaseTime, PartFEGAttackTime,
                    PartFEGDecayTime, PartFEGSustainLevel, PartFEGReleaseTime, PartFilterResonanceWidth})
        g.need(q, p, 64, 64, "part offset: not built");
    // PartDetune (0-255, neutral 128; verified 2026-12-17): integer cents trunc((raw - 128) * 50 / 127) clamped to [-50, +50]
    g.need(q, PartMicroTuningScale, 0, 0, "micro tuning: not built");
    bool partLfoActive = false;
    for (int k = 0; k < 3; ++k) {
        if (!q[Param(PartLfoLFODepth1 + 2 * k)]) continue;
        partLfoActive = true;
        const int dst = q[Param(PartLfoLFODestination1 + 2 * k)];
        if ((dst >= 79 && dst <= 85) || dst == 87 || dst == 88 || (dst >= 56 && dst <= 63)) continue;
        const Param dp = Param(PartLfoLFODestination1 + 2 * k);
        if (dst <= 55) g.add(dp, "part LFO destination: the host's (effect parameter)");
        else if (dst == 86) g.add(dp, "part LFO destination on the modifier: out of scope");
        else g.add(dp, "part LFO destination: not built");
    }
    if (partLfoActive) g.need(q, PartLfoPartLFORandomSpeedDepth, 0, 0, "part LFO random speed: not built");
    return g.n;
}

bool keySounds(const Patch& q, int key, int vel) {
    auto in = [](int x, int lo, int hi) { return lo <= hi ? x >= lo && x <= hi : x >= lo || x <= hi; };
    return in(key, q[ZoneZoneNoteLimitLow], q[ZoneZoneNoteLimitHigh]) && in(key, q[PartNoteLimitLow], q[PartNoteLimitHigh]) &&
           in(vel, q[ZoneZoneVelocityLimitLow], q[ZoneZoneVelocityLimitHigh]) && in(vel, q[PartVelocityLimitLow], q[PartVelocityLimitHigh]);
}

// Filter 2 a high-pass at cutoff 64 or under (fc at most 5.2 Hz) with no resonance, EG depth, key follow, velocity or box moving it:
// the stage is left out and its pass-band gain applied to the level (va-round5 F3: HPF24 at 0 is -0.65 dB from 20 Hz up).
bool highPassAsGain(const Patch& q) {
    if (q[Filter2FilterType] < 5 || q[Filter2FilterType] > 8 || q[Filter2FilterCutoff] > 64 || q[Filter2FilterResonance] ||
        q[Filter2FilterCutoffEGDepth] != 256 || q[Filter2FilterCutoffKeyFollow] || q[Filter2FilterCutoffVelocitySensitivity] != 256 ||
        q[Filter2FilterCutoffEGDepthVelocitySensitivity] != 256 || q[Filter2FilterResonanceVelocitySensitivity] != 256 ||
        q[Filter2FilterCutoffLFODepth] != 256)
        return false;
    for (int b = 0; b < 16; ++b) {
        const int d = q[box(b, Box1ControllerSetDestination)];
        if (q[box(b, Box1ControllerSetSwitch)] && q[Param(Filter2FilterControllerBox1Switch + b)] && (d == kDestCutoff || d == kDestFegDepth || d == kDestReso || d == kDestLfoCutDepth))
            return false;
    }
    for (int k = 0; k < 4; ++k) {
        const int d = keyDestToBoxDest(q[kbox(k, PartKeyControllerSet1Destination)]);
        if (q[kbox(k, PartKeyControllerSet1Switch)] && q[kbox(k, PartKeyControllerSet1Ratio)] != 128 && q[Param(Filter2FilterKeyControllerBox1Switch + k)] && (d == kDestCutoff || d == kDestFegDepth || d == kDestReso || d == kDestLfoCutDepth))
            return false;
    }
    for (int k = 0; k < 3; ++k) {
        const int d = q[Param(PartLfoLFODestination1 + 2 * k)];
        if (q[Param(PartLfoLFODepth1 + 2 * k)] && (d == 87 || d == 88) && q[Param(Filter2LFOBox1Switch + k)] && q[Param(Filter2PartLFODestination1DepthRatio + k)])
            return false;
    }
    return true;
}

PlanDesc describe(const Patch& q) {
    PlanDesc d{};
    // a table read for every wave but a pulse whose width is not 0.5 or moves (oscillator 3: a table read always; its LFO not built)
    // a box (ratio not 0) on a destination, reaching oscillator n (its switch for the box on), or any unit (n < 0)
    auto boxOn = [&](int dest, int n) {
        for (int b = 0; b < 16; ++b)
            if (q[box(b, Box1ControllerSetSwitch)] && q[box(b, Box1ControllerSetRatio)] != 128 && q[box(b, Box1ControllerSetDestination)] == dest &&
                (n < 0 || q[Param(osc(n, Osc1OscillatorControllerSet1Switch) + b)])) return true;
        for (int k = 0; k < 4; ++k)
            if (q[kbox(k, PartKeyControllerSet1Switch)] && q[kbox(k, PartKeyControllerSet1Ratio)] != 128 && keyDestToBoxDest(q[kbox(k, PartKeyControllerSet1Destination)]) == dest &&
                (n < 0 || q[Param(osc(n, Osc1OscillatorKeyControllerSet1Switch) + k)])) return true;
        return false;
    };
    auto plfoOscOn = [&](int dest, int n) {
        for (int k = 0; k < 3; ++k)
            if (q[Param(PartLfoLFODepth1 + 2 * k)] && q[Param(PartLfoLFODestination1 + 2 * k)] == dest &&
                q[Param(osc(n, Osc1LFOBox1Switch) + k)] && q[Param(osc(n, Osc1PartLFODestination1DepthRatio) + k)]) return true;
        return false;
    };
    auto plfoOn = [&](int dest) {
        for (int k = 0; k < 3; ++k)
            if (q[Param(PartLfoLFODepth1 + 2 * k)] && q[Param(PartLfoLFODestination1 + 2 * k)] == dest) return true;
        return false;
    };
    for (int n = 0; n < 3; ++n) {
        const bool levelOn = q[osc(n, Osc1OscillatorOutLevel)] != 0 || boxOn(kDestOscLevel, n) || plfoOscOn(83, n);
        const bool pwBox = boxOn(kDestPw, n);
        const bool pwLfo = n < 2 && (q[osc(n, Osc1OscillatorPulseWidthLFODepth)] != 128 || pwBox || boxOn(kDestPwLfo, n));
        const bool pwEg = q[osc(n, Osc1OscillatorWave)] == 2 && q[osc(n, Osc1OscillatorPulseWidthEGDepth)] != 128;
        d.osc[n] = !levelOn ? Wave::Off
                 : q[osc(n, Osc1OscillatorWave)] == 2 && (q[osc(n, Osc1OscillatorPulseWidth)] != 128 || pwLfo || pwEg || (n == 2 && pwBox)) ? Wave::Pulse : Wave::Saw;
        // synced: a sync pitch, its EG or LFO depth, or a box on its sync pitch (va-units-2026-12-14 S); its EG runs for the EG depth
        const bool eg = q[osc(n, Osc1OscillatorSelfSyncEGDepth)] != 256 || boxOn(kDestSyncEg, n);
        const bool lfo = n < 2 && (q[osc(n, Osc1OscillatorSelfSyncLFODepth)] != 256 || boxOn(kDestSyncLfo, n));
        d.sync[n] = d.osc[n] != Wave::Off && (q[osc(n, Osc1OscillatorSelfSyncPitch)] || eg || lfo || boxOn(kDestSync, n));
        const bool shEg = q[osc(n, Osc1OscillatorWaveShaperEGDepth)] != 128;
        const bool shLfo = n < 2 && q[osc(n, Osc1OscillatorWaveShaperLFODepth)] != 128;
        d.shaper[n] = d.osc[n] != Wave::Off && q[osc(n, Osc1OscillatorWave)] == 4 &&
                      (q[osc(n, Osc1OscillatorWaveShaper)] || shEg || shLfo || boxOn(kDestShaper, n));
        d.oscEg[n] = (d.sync[n] && eg) || (d.shaper[n] && shEg) || (d.osc[n] == Wave::Pulse && pwEg);
        if (n < 2) d.oscLfo[n] = (d.osc[n] == Wave::Pulse && pwLfo) || (d.sync[n] && lfo) || (d.shaper[n] && shLfo);
        // FM (va-units-2026-12-14 V): oscillator 3's waveform modulates the phase of oscillators 1 and 2, whatever its own out level
        if (n < 2) d.fm[n] = d.osc[n] != Wave::Off && (q[osc(n, Osc1OscillatorFMLevel)] || q[osc(n, Osc1OscillatorFMLevelVelocitySensitivity)] != 256 || boxOn(kDestFm, n) || plfoOscOn(81, n));
        // ring (V): the oscillator's output crossfaded with its product with oscillator 3's waveform
        if (n < 2) d.ring[n] = d.osc[n] != Wave::Off && (q[osc(n, Osc1OscillatorRingLevel)] || boxOn(kDestRing, n) || plfoOscOn(82, n));
    }
    d.mod3 = d.fm[0] || d.fm[1] || d.ring[0] || d.ring[1];
    for (int n = 0; n < 3; ++n) d.pitchEg |= (d.osc[n] != Wave::Off || (n == 2 && d.mod3)) && q[osc(n, Osc1OscillatorPitchEGDepth)] != 247;
    d.noise = q[NoiseGeneratorOutLevel] || boxOn(kDestNoise, -1) || plfoOn(85);
    for (int f = 0; f < 2; ++f) { const int t = q[flt(f, Filter1FilterType)]; d.filter[f] = uint8_t(t < kFilterTypes ? t : 0); }
    if (highPassAsGain(q)) d.filter[1] = 0;  // filter 2 a high-pass under 5.2 Hz that nothing moves: its pass-band gain only (laws.cpp)
    for (int n = 0; n < 3; ++n) d.lfo[0] |= d.osc[n] != Wave::Off && q[osc(n, Osc1OscillatorPitchLFODepth)] != 247;
    for (int b = 0; b < 16; ++b)  // a box on an oscillator's pitch LFO depth
        if (q[box(b, Box1ControllerSetSwitch)] && q[box(b, Box1ControllerSetDestination)] == kDestPitchDepth)
            for (int n = 0; n < 3; ++n) d.lfo[0] |= d.osc[n] != Wave::Off && q[Param(osc(n, Osc1OscillatorControllerSet1Switch) + b)];
    for (int k = 0; k < 4; ++k)
        if (q[kbox(k, PartKeyControllerSet1Switch)] && q[kbox(k, PartKeyControllerSet1Ratio)] != 128 && keyDestToBoxDest(q[kbox(k, PartKeyControllerSet1Destination)]) == kDestPitchDepth)
            for (int n = 0; n < 3; ++n) d.lfo[0] |= d.osc[n] != Wave::Off && q[Param(osc(n, Osc1OscillatorKeyControllerSet1Switch) + k)];
    auto fltBoxOn = [&](int dest, int f) {
        for (int b = 0; b < 16; ++b)
            if (q[box(b, Box1ControllerSetSwitch)] && q[box(b, Box1ControllerSetRatio)] != 128 && q[box(b, Box1ControllerSetDestination)] == dest &&
                q[Param(Filter1FilterControllerBox1Switch + f * kFilterStride + b)]) return true;
        for (int k = 0; k < 4; ++k)
            if (q[kbox(k, PartKeyControllerSet1Switch)] && q[kbox(k, PartKeyControllerSet1Ratio)] != 128 && keyDestToBoxDest(q[kbox(k, PartKeyControllerSet1Destination)]) == dest &&
                q[Param(Filter1FilterKeyControllerBox1Switch + f * kFilterStride + k)]) return true;
        return false;
    };
    d.lfo[1] = (d.filter[0] && (q[Filter1FilterCutoffLFODepth] != 256 || fltBoxOn(kDestLfoCutDepth, 0))) ||
               (d.filter[1] && (q[Filter2FilterCutoffLFODepth] != 256 || fltBoxOn(kDestLfoCutDepth, 1)));
    for (int b = 0; b < 16; ++b) d.boxes += q[box(b, Box1ControllerSetSwitch)] ? 1 : 0;
    d.lfo[2] = q[AmplitudeLevelLFODepth] != 128 || boxOn(kDestAmpLfo, -1);
    d.sat = q[AmplitudeSaturatorDrive] || (q[Filter1FilterType] && (q[Filter1FilterSaturatorDrive] || q[Filter1FilterSaturatorDriveVelocitySensitivity] != 256 || fltBoxOn(kDestSat, 0))) ||
            (q[Filter2FilterType] && (q[Filter2FilterSaturatorDrive] || q[Filter2FilterSaturatorDriveVelocitySensitivity] != 256 || fltBoxOn(kDestSat, 1)));
    auto add = [&](Stage s) { d.stage[d.count++] = s; };
    if (d.osc[0] != Wave::Off) add(d.osc[0] == Wave::Saw ? Stage::Saw1 : Stage::Pulse1);
    if (d.osc[1] != Wave::Off) add(d.osc[1] == Wave::Saw ? Stage::Saw2 : Stage::Pulse2);
    if (d.osc[2] != Wave::Off) add(Stage::Table3);
    if (d.filter[0]) add(Stage::Filter1);
    if (d.filter[1]) add(Stage::Filter2);
    add(Stage::Amp);
    return d;
}

}  // namespace vcore
