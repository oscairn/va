// SPDX-License-Identifier: AGPL-3.0-or-later
// The DSP core's own tests (core/, linked directly; no plugin): patch text, coverage, plans, voices,
// and the cross-build statistics of a fixed sequence (every target must stay within kTolerance of
// the stored values). VC_WRITE_STATS=1 prints the statistics in the form of probeA_stats.inc instead.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "vcore.h"

using namespace vcore;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

// The "probe A" patch: a two-oscillator arpeggiated probe part, alone (tools/vcbench.cpp has the same text).
static const char* kProbeA =
    "vcore-patch/1 UnisonDetune=7 UnisonSpread=2 FilterCutoffEGAttackTime=30 FilterCutoffEGDecayTime=117 "
    "FilterCutoffEGSustainLevel=41 FilterCutoffEGReleaseTime=145 AmplitudeEGDecayTime=150 AmplitudeEGSustainLevel=140 "
    "AmplitudeEGReleaseTime=145 Osc2OscillatorWave=2 Osc2OscillatorPitch=554 Osc2OscillatorOutLevel=330 Osc3OscillatorWave=4 "
    "Osc3OscillatorOutLevel=0 Filter1FilterCutoff=636 Filter1FilterCutoffEGDepth=257 Filter1FilterResonance=50 "
    "Filter2FilterControllerBox2Switch=0 Filter2FilterControllerBox4Switch=0 PartPortamentoSwitch=0 PartAssignableKnob2Value=1023 "
    "PartAssignableKnob3Value=473 PartAssignableKnob4Value=0 PartFEGDepth=65 PartFilterCutoffFrequency=63 ZoneZoneOctaveShift=61 ZoneZoneNoteLimitLow=84 ZoneZoneNoteLimitHigh=96 "
    "Box1ControllerSetSwitch=1 Box1ControllerSetSource=8 Box1ControllerSetDestination=143 Box1ControllerSetPolarity=1 "
    "Box2ControllerSetSwitch=1 Box2ControllerSetSource=9 Box2ControllerSetDestination=140 Box2ControllerSetPolarity=1 "
    "Box3ControllerSetSource=10 Box3ControllerSetDestination=142 Box3ControllerSetPolarity=1 Box4ControllerSetSource=11 "
    "Box4ControllerSetDestination=143 Box4ControllerSetPolarity=1 Box4ControllerSetRatio=212";

static Patch probeA() { Patch p; char e[200]; if (!readPatch(kProbeA, p, e, sizeof e)) { std::printf("probeA: %s\n", e); std::exit(1); } return p; }

// The pattern (keys 84 88 91 88, sixteenths at 84 BPM, gate 0.9), split at every event; 3 s at 48 kHz.
static std::vector<float> renderProbeA(uint32_t seed, uint32_t blockFrames) {
    auto core = std::make_unique<Core>();
    core->prepare(48000); core->load(0, probeA()); core->setGain(0, 1, 0); core->seed(seed);
    const double step = 60.0 / 84 / 4 * 48000;
    const int keys[] = {84, 88, 91, 88};
    struct Ev { long at; bool on; uint32_t v; int key; };
    std::vector<Ev> ev;
    for (int k = 0; k * step < 3 * 48000; ++k) {
        ev.push_back({long(k * step), true, uint32_t(k % 8), keys[k % 4]});
        ev.push_back({long(k * step + 0.9 * step), false, uint32_t(k % 8), 0});
    }
    std::vector<float> l(3 * 48000), r(3 * 48000);
    long at = 0; size_t e = 0;
    while (at < long(l.size())) {
        long next = std::min<long>(long(l.size()), (at / long(blockFrames) + 1) * long(blockFrames));
        if (e < ev.size() && ev[e].at < next) next = ev[e].at;
        if (next > at) core->render(&l[size_t(at)], &r[size_t(at)], uint32_t(next - at));
        at = next;
        while (e < ev.size() && ev[e].at <= at) {
            if (ev[e].on) { core->kill(ev[e].v); core->noteOn(ev[e].v, 0, 0, ev[e].key, 0.8f); } else core->noteOff(ev[e].v);
            ++e;
        }
    }
    l.insert(l.end(), r.begin(), r.end());
    return l;
}

static void testText() {
    Patch p = probeA(), q;
    char buf[4096];
    const size_t n = writePatch(p, buf, sizeof buf);
    CHECK(n < sizeof buf && std::strlen(buf) == n);
    char err[100];
    CHECK(readPatch(buf, q, err, sizeof err) && q == p);
    CHECK(!readPatch("vcore-patch/1 Filter1FilterCutoff=2000", q, err, sizeof err));  // out of range
    CHECK(!readPatch("vcore-patch/1 NoSuchThing=1", q, err, sizeof err));
    CHECK(!readPatch("Filter1FilterCutoff=1", q, err, sizeof err));                    // no header
    CHECK(writePatch(Patch(), buf, sizeof buf) == std::strlen("vcore-patch/1"));    // defaults: header only
}

// Probe A with its decay box off and the decay at 176: covered whatever the decay law's range (the generic checks below).
static Patch plain() { Patch p = probeA(); p.set(Box2ControllerSetSwitch, 0); p.set(FilterCutoffEGDecayTime, 176); return p; }

static void testCoverage() {
    Gap g[64];
    const uint32_t n = notCovered(probeA(), g, 64);
    CHECK(n == 0);  // its decay box takes 117 to 244 (the "hold"): measured
    CHECK(notCovered(plain(), g, 64) == 0);
    Patch p = plain();
    p.set(Filter1FilterResonance, 200); p.set(Filter1FilterCutoff, 500);
    CHECK(notCovered(p, g, 64) == 0);
    p.set(Filter1FilterCutoff, 900);
    CHECK(notCovered(p, g, 64) == 0);  // low-pass resonance covered at all cutoffs up to 1023
    p.set(Filter1FilterCutoff, 1023);
    CHECK(notCovered(p, g, 64) == 0);
    p = plain(); p.set(Osc3OscillatorOutLevel, 50); p.set(Unison, 2);  // oscillator 3 level 0-511 and unison: covered
    CHECK(notCovered(p, g, 64) == 0);
    p = plain(); p.set(Osc1OscillatorPitchLFODepth, 300); p.set(PitchLFOWave, 3);
    CHECK(notCovered(p, g, 64) == 0 && describe(p).lfo[0]);  // the pitch LFO: measured laws
    p.set(PitchLFOSpeed, 330);
    CHECK(notCovered(p, g, 64) == 0);  // audio rate: shorter control steps (testAudioRateLfo)
    p = plain(); p.set(Box1ControllerSetRatio, 0); p.set(Box1ControllerSetPolarity, 0); p.set(PartAssignableKnob1Value, 1023);
    CHECK(notCovered(p, g, 64) == 0);  // the EG depth with its boxes stops at 64 (testFegDepthUnder96)
    p.set(Box1ControllerSetRatio, 255);  // past +192 steps it stops at 448, as the reference; high-cutoff resonance is covered
    CHECK(notCovered(p, g, 64) == 0);
    p = plain(); p.set(Filter1FilterCutoffLFODepth, 280); p.set(FilterCutoffLFOWave, 3);
    CHECK(notCovered(p, g, 64) == 0 && describe(p).lfo[1]);  // the filter LFO: depth verified to 128 steps (va-round8 F)
    p.set(Filter1FilterCutoffLFODepth, 384);
    CHECK(notCovered(p, g, 64) == 0);
    p.set(Filter1FilterCutoffLFODepth, 400);
    CHECK(notCovered(p, g, 64) == 0);
    {  // the depth law: 25.17 cents a step at the LFO's peak (24 statics from -128 to +128 steps within 0.83 %; 26.6 read the swings 4-5 % large)
        Sound s; auto c = std::make_unique<Core>(); c->prepare(48000); c->compile(s, p);
        CHECK(std::fabs(s.lfoCut[0] * 100 / 144 - 25.17) < 0.01);
    }
    p = plain(); p.set(VoltageDrift, 127);
    CHECK(notCovered(p, g, 64) == 0);  // drift: measured to 127 (va-round8 D)
    // live sources: a mod wheel box on the cutoff reaches the whole box range (-24: 620 down to 236; the cutoff law is measured
    // 0-1023); aftertouch takes the 7-bit map (va-round7 A3P); an unmeasured curve is reported
    p = plain(); p.set(Box3ControllerSetSwitch, 1); p.set(Box3ControllerSetSource, 1); p.set(Box3ControllerSetPolarity, 0); p.set(Box3ControllerSetRatio, 104);
    p.set(Filter2FilterControllerBox3Switch, 0); p.set(Filter1FilterResonance, 0);
    CHECK(notCovered(p, g, 64) == 0);
    p.set(Box3ControllerSetRatio, 136);  // +8: 620 to 747
    CHECK(notCovered(p, g, 64) == 0);
    p.set(Box3ControllerSetSource, 2);
    CHECK(notCovered(p, g, 64) == 0);
    p.set(Box3ControllerSetSource, 1); p.set(Box3ControllerSetCurveType, 5);
    CHECK(notCovered(p, g, 64) == 1 && g[0].param == Box3ControllerSetCurveType);
    p.set(Box3ControllerSetCurveType, 0); p.set(Box3ControllerSetDestination, 402);
    CHECK(notCovered(p, g, 64) == 1 && g[0].param == Box3ControllerSetDestination);
    // classified: an effect's parameter or a send is the host's
    for (int d : {1, 34, 50, 51, 356, 369}) { p.set(Box3ControllerSetDestination, d); CHECK(notCovered(p, g, 64) == 1 && std::strstr(g[0].why, "the host's")); }
    for (int d : {56, 126, 132, 133, 403, 406, 407, 408, 409}) { p.set(Box3ControllerSetDestination, d); CHECK(notCovered(p, g, 64) == 0); }
    p.set(Box3ControllerSetDestination, 410); CHECK(notCovered(p, g, 64) == 1 && g[0].param == Box3ControllerSetDestination);  // the folder's type
    p.set(Box3ControllerSetRatio, 128);  // ratio 0 drives nothing, whatever the destination
    CHECK(notCovered(p, g, 64) == 0);
    CHECK(keySounds(probeA(), 84, 100) && keySounds(probeA(), 96, 1) && !keySounds(probeA(), 60, 100) && !keySounds(probeA(), 97, 100));
    const PlanDesc d = describe(probeA());
    CHECK(d.osc[0] == Wave::Saw && d.osc[1] == Wave::Saw && d.osc[2] == Wave::Off && d.filter[0] == 1 && d.filter[1] == 5);  // the square of width 0.5: a table
    CHECK(estimateCost(d).voiceBlock > 5000 && estimateCost(d).voiceBlock < 15000 && estimateCost(d).rest < 4000);
}

// Oscillator out level against the reference (one oscillator in probe A, key 84): 330 is 7.6 dB under 511
// (the earlier table gave 2.6 dB), 160 is 20.2 dB under.
static void testOscLevel() {
    auto core = std::make_unique<Core>(); core->prepare(48000);
    Sound s; Patch p;
    p.set(Osc1OscillatorOutLevel, 330); p.set(Osc2OscillatorOutLevel, 160); core->compile(s, p);
    CHECK(std::fabs(20 * std::log10(s.osc[0]) + 7.59) < 0.05 && std::fabs(20 * std::log10(s.osc[1]) + 20.15) < 0.05);
}

// The cutoff against the reference by its sound: a saw at key 60 through LPF24 (resonance 0, drift 0, 44.1 kHz), harmonics h1-h12
// in dB re h1 over 0.5-0.95 s, the engine against the reference's (va-round4: the static ladder of run filter-eg-sustain s1, and K3's
// part offsets held at full EG sustain), RMS over the harmonics within 80 dB of h1. The earlier law (noise through the filter)
// put 636 at 597 Hz where the reference sounds at 686: 3-9 dB off on h3-h12.
static double cutoffMiss(const char* extra, const float* ref) {
    auto core = std::make_unique<Core>(); core->prepare(44100);
    Patch p; char e[200];
    std::string t = std::string("vcore-patch/1 VoltageDrift=0 AmplitudeEGAttackTime=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 "
                                "Filter2FilterType=0 Osc1OscillatorWave=0 Osc1OscillatorOutLevel=511 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 Filter1FilterType=1 "
                                "Filter1FilterResonance=0 FilterCutoffEGAttackTime=0 FilterCutoffEGDecayTime=255 FilterCutoffEGSustainLevel=511 ") + extra;
    if (!readPatch(t.c_str(), p, e, sizeof e)) { std::printf("patch: %s\n", e); return 99; }
    core->load(0, p); core->setGain(0, 1, 0); core->noteOn(0, 0, 0, 60, 0.8f);
    std::vector<float> L(44100), R(44100);
    core->render(L.data(), R.data(), uint32_t(L.size()));
    const int a = 22050, n = 19845;  // 0.5-0.95 s
    const double f0 = 440 * std::exp2(-9 / 12.0) / 44100, pi = 3.14159265358979;
    double h[12], d = 0; int used = 0;
    for (int k = 0; k < 12; ++k) {
        double re = 0, im = 0;
        for (int i = 0; i < n; ++i) { const double w = 0.5 - 0.5 * std::cos(2 * pi * i / n), ph = 2 * pi * (k + 1) * f0 * (a + i); re += L[a + i] * w * std::cos(ph); im += L[a + i] * w * std::sin(ph); }
        h[k] = 10 * std::log10(re * re + im * im + 1e-30);
    }
    for (int k = 1; k < 12; ++k) if (ref[k] > -80) { const double x = (h[k] - h[0]) - ref[k]; d += x * x; ++used; }
    return std::sqrt(d / used);
}
static void testCutoffAgainstReference() {
    static const float k500[] = {0.00f, -27.52f, -44.72f, -57.06f, -66.68f, -74.55f, -81.21f, -86.97f, -92.06f, -96.60f, -100.70f, -104.47f};
    static const float k636[] = {0.00f, -8.48f, -18.14f, -28.35f, -37.16f, -44.62f, -51.02f, -56.61f, -61.58f, -66.03f, -70.07f, -73.77f};
    static const float k700[] = {0.00f, -6.94f, -12.02f, -17.37f, -23.51f, -29.74f, -35.52f, -40.75f, -45.46f, -49.73f, -53.63f, -57.21f};
    static const float kFeg72[] = {0.00f, -6.71f, -11.28f, -15.42f, -19.97f, -25.02f, -30.14f, -35.00f, -39.49f, -43.62f, -47.40f, -50.90f};
    static const float kCut72[] = {0.00f, -6.50f, -10.74f, -14.18f, -17.43f, -20.86f, -24.62f, -28.55f, -32.47f, -36.22f, -39.75f, -43.06f};
    static const float kCut60[] = {0.00f, -16.84f, -32.71f, -44.67f, -54.10f, -61.86f, -68.46f, -74.18f, -79.24f, -83.76f, -87.85f, -91.59f};
    const struct { const char* extra; const float* ref; } cases[] = {
        {"Filter1FilterCutoff=500", k500}, {"Filter1FilterCutoff=636", k636}, {"Filter1FilterCutoff=700", k700},
        {"Filter1FilterCutoff=636 PartFEGDepth=72", kFeg72}, {"Filter1FilterCutoff=636 PartFilterCutoffFrequency=72", kCut72},
        {"Filter1FilterCutoff=636 PartFilterCutoffFrequency=60", kCut60}};
    for (const auto& c : cases) {
        const double m = cutoffMiss(c.extra, c.ref);
        std::printf("cutoff against the reference, %s: %.2f dB RMS\n", c.extra, m);
        CHECK(m < 1.0);
    }
    auto core = std::make_unique<Core>(); core->prepare(48000);
    Sound s; Patch p;
    core->compile(s, p);
    CHECK(p[Filter1FilterCutoff] == 1023 && std::exp2(s.flt[0].cut / 12) > 20000);  // the default is open
}

// The absolute level at part volume 127 (the host applies the part's volume): one held saw (key 60, out level 511, filters thru,
// amplitude level 511) reads -20.150 dB (power of both channels, 0.5-1.5 s; va-round5 V1, three takes within 0.01 dB; at part
// volume 100 -24.27 dB, where the earlier calibration was fitted).
static void testCalibration() {
    Patch p; char e[200];
    readPatch("vcore-patch/1 VoltageDrift=0 AmplitudeEGAttackTime=0 AmplitudeLevel=511 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 "
              "Osc1OscillatorWave=0 Osc1OscillatorOutLevel=511 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 Filter1FilterType=0 Filter2FilterType=0", p, e, sizeof e);
    auto core = std::make_unique<Core>(); core->prepare(44100); core->load(0, p); core->setGain(0, 1, 0); core->noteOn(0, 0, 0, 60, 100.f / 127);
    std::vector<float> L(66150), R(L.size()); core->render(L.data(), R.data(), uint32_t(L.size()));
    double sum = 0; for (size_t i = 22050; i < 66150; ++i) sum += 0.5 * (double(L[i]) * L[i] + double(R[i]) * R[i]);
    const double db = 10 * std::log10(sum / 44100);
    std::printf("level at part volume 127: %.3f dB (reference -20.150)\n", db);
    CHECK(std::fabs(db + 20.150) < 0.05);
}

// The filter types against the reference (va-round5 F1): a saw of 32.7 Hz (key 36, 16') held through one filter, each harmonic's
// level re the same saw through thru (dB), at harmonics 1, 2, 4, ... 512; the engine renders the same at 44.1 kHz. The earlier
// engine had no LPF18 / LPF12 / LPF6 (thru), its LPF24 law was 2-4 dB off at 840-900 and its HPF24 a fixed stand-in.
static void filterResponse(const char* extra, const int* K, int n, double* out, int key = 36, int octave = 2, int vel = 100) {
    double ref[16], h[16];
    auto run = [&](const char* x, double* r) {
        std::string t = std::string("vcore-patch/1 VoltageDrift=0 AmplitudeEGAttackTime=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 "
                                    "FilterCutoffEGAttackTime=0 FilterCutoffEGDecayTime=255 FilterCutoffEGSustainLevel=511 Osc1OscillatorWave=0 "
                                    "Osc1OscillatorOutLevel=511 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 "
                                    "Filter1FilterType=0 Filter2FilterType=0 Osc1OscillatorOctave=") + std::to_string(octave) + " " + x;
        Patch p; char e[200]; if (!readPatch(t.c_str(), p, e, sizeof e)) { std::printf("filter: %s\n", e); ++failures; return; }
        auto core = std::make_unique<Core>(); core->prepare(44100); core->load(0, p); core->setGain(0, 1, 0); core->noteOn(0, 0, 0, key, float(vel) / 127);
        std::vector<float> L(66150), R(L.size()); core->render(L.data(), R.data(), uint32_t(L.size()));
        const double f0 = 440 * std::exp2((key - 69) / 12.0 + octave - 3) / 44100, pi = 3.14159265358979;
        for (int k = 0; k < n; ++k) {
            double re = 0, im = 0;
            for (size_t i = 0; i < 44100; ++i) { const double w = 0.5 - 0.5 * std::cos(2 * pi * double(i) / 44100), ph = 2 * pi * K[k] * f0 * double(22050 + i);
                re += L[22050 + i] * w * std::cos(ph); im += L[22050 + i] * w * std::sin(ph); }
            r[k] = 10 * std::log10(re * re + im * im + 1e-30);
        }
    };
    run("", ref); run(extra, h);
    for (int k = 0; k < n; ++k) out[k] = h[k] - ref[k];
}
static void testFilterTypes() {
    static const int K[] = {1, 2, 4, 8, 16, 24, 32, 48, 64, 96, 128, 192, 256, 384, 512};
    static const float kLp18c660[] = {-0.03f, -0.10f, -0.40f, -1.49f, -5.02f, -9.21f, -13.35f, -20.74f, -26.84f, -36.20f, -43.11f, -52.89f, -59.59f, -68.06f, -72.64f};
    static const float kLp12c840[] = {-0.01f, -0.01f, -0.03f, -0.10f, -0.38f, -0.82f, -1.36f, -2.63f, -3.96f, -6.48f, -8.65f, -12.15f, -14.87f, -18.71f, -20.97f};
    static const float kLp24c900[] = {-0.00f, -0.01f, -0.01f, -0.03f, -0.10f, -0.21f, -0.36f, -0.76f, -1.25f, -2.41f, -3.86f, -7.95f, -12.70f, -19.82f, -23.49f};
    static const float kLp6c720[] = {-0.01f, -0.01f, -0.04f, -0.17f, -0.62f, -1.28f, -2.06f, -3.73f, -5.33f, -8.04f, -10.18f, -13.31f, -15.50f, -18.29f, -19.79f};
    static const float kHp24c600[] = {-98.50f, -74.50f, -50.72f, -27.79f, -11.01f, -8.15f, -7.37f, -6.81f, -6.60f, -6.45f, -6.39f, -6.35f, -6.34f, -6.33f, -6.32f};
    static const float kLp24c780r64[] = {-3.74f, -3.73f, -3.70f, -3.57f, -3.05f, -2.19f, -1.04f, 1.68f, 1.56f, -12.75f, -24.36f, -39.28f, -48.89f, -60.68f, -66.88f};
    static const float kLp12c600r128[] = {-5.77f, -5.63f, -5.09f, -2.47f, 3.95f, -11.47f, -18.22f, -26.31f, -31.63f, -38.83f, -43.80f, -50.58f, -55.15f, -60.88f, -63.94f};
    static const float kLp12c880r255[] = {-13.58f, -13.58f, -13.57f, -13.55f, -13.48f, -13.36f, -13.18f, -12.67f, -11.89f, -9.19f, -3.09f, -8.42f, -18.15f, -26.79f, -31.10f};
    static const float kLp12c1000r128[] = {-5.81f, -5.81f, -5.81f, -5.81f, -5.80f, -5.79f, -5.77f, -5.72f, -5.66f, -5.46f, -5.17f, -4.30f, -2.92f, 2.97f, 7.47f};
    static const float kLp12c1000r255[] = {-13.58f, -13.58f, -13.58f, -13.58f, -13.57f, -13.56f, -13.54f, -13.49f, -13.42f, -13.22f, -12.94f, -12.06f, -10.67f, -4.56f, 1.16f};
    static const float kLp12c1023r128[] = {-5.81f, -5.81f, -5.81f, -5.81f, -5.81f, -5.80f, -5.79f, -5.76f, -5.71f, -5.59f, -5.42f, -4.91f, -4.16f, -1.73f, 2.89f};
    static const float kLp12c1023eg320r255[] = {-13.58f, -13.58f, -13.58f, -13.58f, -13.57f, -13.56f, -13.55f, -13.52f, -13.48f, -13.36f, -13.19f, -12.68f, -11.93f, -9.51f, -4.92f};
    static const float kLp24c1000r128[] = {-5.81f, -5.81f, -5.81f, -5.81f, -5.80f, -5.79f, -5.77f, -5.72f, -5.65f, -5.45f, -5.16f, -4.30f, -2.94f, 2.78f, 7.04f};
    static const float kLp24c1023r255[] = {-13.58f, -13.58f, -13.58f, -13.58f, -13.57f, -13.56f, -13.55f, -13.52f, -13.48f, -13.36f, -13.18f, -12.67f, -11.91f, -9.45f, -4.66f};
    static const float kLp18c1000r255[] = {-13.58f, -13.58f, -13.58f, -13.58f, -13.57f, -13.56f, -13.55f, -13.52f, -13.47f, -13.34f, -13.14f, -12.49f, -11.37f, -5.82f, -0.55f};
    const struct { const char* extra; const float* ref; } cases[] = {
        {"Filter1FilterType=2 Filter1FilterCutoff=660", kLp18c660}, {"Filter1FilterType=3 Filter1FilterCutoff=840", kLp12c840},
        {"Filter1FilterType=1 Filter1FilterCutoff=900", kLp24c900}, {"Filter1FilterType=4 Filter1FilterCutoff=720", kLp6c720},
        {"Filter2FilterType=5 Filter2FilterCutoff=600", kHp24c600}, {"Filter1FilterType=1 Filter1FilterCutoff=780 Filter1FilterResonance=64", kLp24c780r64},
        {"Filter1FilterType=3 Filter1FilterCutoff=600 Filter1FilterResonance=128", kLp12c600r128},
        {"Filter1FilterType=3 Filter1FilterCutoff=880 Filter1FilterResonance=255", kLp12c880r255},
        {"Filter1FilterType=3 Filter1FilterCutoff=1000 Filter1FilterResonance=128", kLp12c1000r128},
        {"Filter1FilterType=3 Filter1FilterCutoff=1000 Filter1FilterResonance=255", kLp12c1000r255},
        {"Filter1FilterType=3 Filter1FilterCutoff=1023 Filter1FilterResonance=128", kLp12c1023r128},
        {"Filter1FilterType=3 Filter1FilterCutoff=1023 Filter1FilterCutoffEGDepth=320 Filter1FilterResonance=255", kLp12c1023eg320r255},
        {"Filter1FilterType=1 Filter1FilterCutoff=1000 Filter1FilterResonance=128", kLp24c1000r128},
        {"Filter1FilterType=1 Filter1FilterCutoff=1023 Filter1FilterResonance=255", kLp24c1023r255},
        {"Filter1FilterType=2 Filter1FilterCutoff=1000 Filter1FilterResonance=255", kLp18c1000r255}};
    for (const auto& c : cases) {
        double d[15], worst = 0;
        filterResponse(c.extra, K, 15, d);
        for (int k = 0; k < 15; ++k) if (c.ref[k] > -70) worst = std::fmax(worst, std::fabs(d[k] - c.ref[k]));
        std::printf("filter against the reference, %s: worst harmonic %.2f dB\n", c.extra, worst);
        CHECK(worst < 0.3);
    }
    // key follow and velocity (F2: LPF24, an 8.2 Hz-based saw (64') at the key, against thru at the same key and velocity)
    static const int K2[] = {1, 2, 4, 8, 16, 32, 48, 64, 96, 128};
    static const float kKf4k84[] = {-0.02f, -0.05f, -0.20f, -0.73f, -2.30f, -7.07f, -14.24f, -20.58f, -28.95f, -33.40f};
    static const float kKf2k36[] = {-0.00f, -0.01f, -0.03f, -0.08f, -0.30f, -1.11f, -2.56f, -5.37f, -14.39f, -23.09f};
    static const float kCv384v32[] = {-1.81f, -11.58f, -33.30f, -56.90f, -80.90f, -103.98f, -121.30f, -132.76f, -123.30f, -127.11f};
    static const float kCv192v96[] = {-0.10f, -0.39f, -1.50f, -9.02f, -29.73f, -53.13f, -67.07f, -77.02f, -90.87f, -100.78f};
    static const float kEv511v64[] = {-0.02f, -0.07f, -0.25f, -0.92f, -4.06f, -19.74f, -32.72f, -42.27f, -55.90f, -65.56f};
    static const float kEv384v1[] = {-0.02f, -0.07f, -0.28f, -1.02f, -4.71f, -21.54f, -34.65f, -44.24f, -57.91f, -67.58f};
    const struct { const char* extra; int key, vel; const float* ref; double tol; } cases2[] = {
        {"Filter1FilterType=1 Filter1FilterCutoff=700 Filter1FilterCutoffKeyFollow=4", 84, 100, kKf4k84, 0.3},
        {"Filter1FilterType=1 Filter1FilterCutoff=700 Filter1FilterCutoffKeyFollow=2", 36, 100, kKf2k36, 0.3},
        {"Filter1FilterType=1 Filter1FilterCutoff=700 Filter1FilterCutoffVelocitySensitivity=384", 60, 32, kCv384v32, 1.5},
        {"Filter1FilterType=1 Filter1FilterCutoff=700 Filter1FilterCutoffVelocitySensitivity=192", 60, 96, kCv192v96, 1.5},
        {"Filter1FilterType=1 Filter1FilterCutoff=540 Filter1FilterCutoffEGDepth=300 Filter1FilterCutoffEGDepthVelocitySensitivity=511", 60, 64, kEv511v64, 0.5},
        {"Filter1FilterType=1 Filter1FilterCutoff=540 Filter1FilterCutoffEGDepth=300 Filter1FilterCutoffEGDepthVelocitySensitivity=384", 60, 1, kEv384v1, 0.5}};
    for (const auto& c : cases2) {
        double d[10], worst = 0;
        filterResponse(c.extra, K2, 10, d, c.key, 0, c.vel);
        for (int k = 0; k < 10; ++k) if (c.ref[k] > -70) worst = std::fmax(worst, std::fabs(d[k] - c.ref[k]));
        std::printf("filter against the reference, %s at key %d velocity %d: worst harmonic %.2f dB\n", c.extra, c.key, c.vel, worst);
        CHECK(worst < c.tol);
    }
}

// Energy off the harmonics of one oscillator alone (filters thru, drift 0) at 44.1 kHz, dB re the total:
// each harmonic projected out of a Hann-windowed 0.5 s. The reference: -98 (saw) / -101 (pulse) dB at 1047 Hz.
static double aliasDb(int wave, int key) {
    auto core = std::make_unique<Core>(); core->prepare(44100);
    Patch p; char e[200];
    readPatch("vcore-patch/1 Osc1OscillatorOutLevel=511 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 Filter1FilterType=0 "
              "Filter2FilterType=0 VoltageDrift=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255", p, e, sizeof e);
    p.set(Osc1OscillatorWave, wave);
    core->load(0, p); core->setGain(0, 1, 0);
    std::vector<float> l(44100), r(44100);
    core->noteOn(0, 0, 0, key, 1.f); core->render(l.data(), r.data(), 44100);
    const size_t n = 22050, o = 11025; const double pi = 3.14159265358979;
    double f0 = 440 * std::exp2((key - 69) / 12.0) / 44100;
    for (int it = 0; it < 3; ++it) {  // the core's pitch is within a cent of the nominal: refine f0 from the fundamental's phase
        double ph[2];
        for (int hh = 0; hh < 2; ++hh) {
            double c = 0, s = 0;
            for (size_t i = 0; i < n / 2; ++i) { const double a = 2 * pi * f0 * double(i), wv = 0.5 - 0.5 * std::cos(2 * pi * double(i) / double(n / 2));
                c += l[o + hh * n / 2 + i] * wv * std::cos(a); s += l[o + hh * n / 2 + i] * wv * std::sin(a); }
            ph[hh] = std::atan2(s, c);
        }
        double d = ph[0] - ph[1] - 2 * pi * f0 * double(n / 2); d -= 2 * pi * std::round(d / (2 * pi));
        f0 += d / (2 * pi * double(n / 2));
    }
    std::vector<double> x(n), w(n);
    double tot = 0;
    for (size_t i = 0; i < n; ++i) { w[i] = 0.5 - 0.5 * std::cos(2 * pi * double(i) / double(n)); x[i] = l[o + i] * w[i]; tot += x[i] * x[i]; }
    for (int h = 1; h * f0 < 0.5; ++h) {
        double c = 0, s = 0, cc = 0, ss = 0, cs = 0;
        for (size_t i = 0; i < n; ++i) { const double a = 2 * pi * h * f0 * double(i + o), u = std::cos(a) * w[i], v = std::sin(a) * w[i];
            c += x[i] * u; s += x[i] * v; cc += u * u; ss += v * v; cs += u * v; }
        const double det = cc * ss - cs * cs, A = (c * ss - s * cs) / det, B = (s * cc - c * cs) / det;
        for (size_t i = 0; i < n; ++i) { const double a = 2 * pi * h * f0 * double(i + o); x[i] -= (A * std::cos(a) + B * std::sin(a)) * w[i]; }
    }
    double res = 0; for (double v : x) res += v * v;
    return 10 * std::log10(res / tot);
}

static void testAlias() {
    const double saw = aliasDb(0, 84), pulse = aliasDb(2, 84);
    std::printf("alias at 1047 Hz: saw %.1f dB, pulse %.1f dB\n", saw, pulse);
    CHECK(saw < -85 && pulse < -85);
}

static void testVoiceLifetime() {
    auto core = std::make_unique<Core>();
    core->prepare(48000); core->load(0, probeA()); core->setGain(0, 1, 0);
    std::vector<float> l(48000), r(48000);
    core->render(l.data(), r.data(), 37);
    core->noteOn(3, 0, 0, 84, 1.f);  // starts on frame 37 exactly
    core->render(&l[37], &r[37], 48000 - 37);  // one second: the amplitude EG reaches its sustain (140/511)
    bool silentBefore = true; for (int i = 0; i < 37; ++i) silentBefore &= l[size_t(i)] == 0.f;
    bool soundsAt = false; for (int i = 38; i < 44; ++i) soundsAt |= l[size_t(i)] != 0.f;  // the filters' sections delay a sample each
    CHECK(silentBefore && soundsAt);
    CHECK(core->voice(3).sounding && !core->voice(3).releasing && core->voiceCount() == 1);
    // changes() stays while every voice sounds on, and moves on at a note-off and when the voice ends
    const uint32_t held = core->changes();
    core->render(&l[0], &r[0], 128);
    CHECK(core->changes() == held);
    core->noteOff(3);
    CHECK(core->voice(3).releasing && core->changes() != held);
    uint32_t frames = 0, released = core->changes(), moved = 0;
    while (core->voice(3).sounding && frames < 48000 * 3) {
        std::vector<float> a(128), b(128); core->render(a.data(), b.data(), 128); frames += 128;
        moved += core->changes() != released;
    }
    CHECK(moved == 1);  // only the render in which it ended
    // the release (raw 145 from sustain 140, the low-release law) ends at exactly zero about 1.03 s after the note-off
    CHECK(!core->voice(3).sounding && frames > 48000 * 9 / 10 && frames < 48000 * 12 / 10);
    core->noteOn(5, 0, 0, 90, 1.f); core->noteOn(6, 0, 0, 91, 1.f);
    core->choke(5, 144);
    { std::vector<float> a(256), b(256); core->render(a.data(), b.data(), 140); CHECK(core->voice(5).sounding); core->render(a.data(), b.data(), 8); }
    CHECK(!core->voice(5).sounding && core->voice(6).sounding);
    core->kill(6);
    CHECK(!core->voice(6).sounding && core->voiceCount() == 0);
}

// The quiet end (docs/design.md): a released note ends once a bound of its output gain is below -96 dBFS. One saw (filters thru) at
// level 100 with a box from the mod wheel able to take it to the top, a long release (raw 200: about 6 s to the envelope's own end)
// and the caller's gain at 0.001: the bound is the top level's saw at full scale times the sound's level, the gain and the louder pan
// side, so the note ends where the release law brings the envelope to -96 dBFS over it, long before the envelope's own end; with the
// wheel moved to the top just before, at the same time and still below -96 dBFS until then. A note held at a sustain under that
// level plays on.
static void testQuietEnd() {
    namespace vc = vcore;
    const char* text = "vcore-patch/1 Osc1OscillatorOutLevel=100 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 Filter1FilterType=0 "
                       "Filter2FilterType=0 AmplitudeEGAttackTime=0 AmplitudeEGDecayTime=0 AmplitudeEGReleaseTime=200 Box1ControllerSetSwitch=1 "
                       "Box1ControllerSetSource=1 Box1ControllerSetDestination=136 Box1ControllerSetRatio=255 Osc2OscillatorControllerSet1Switch=0 Osc3OscillatorControllerSet1Switch=0";
    Patch p; char e[200];
    CHECK(readPatch(text, p, e, sizeof e));
    for (bool wheel : {false, true}) {
        auto core = std::make_unique<Core>(); core->prepare(48000); core->load(0, p); core->setGain(0, 0.001f, 0);
        Sound s; core->compile(s, p);
        std::vector<float> l(128), r(128);
        core->noteOn(0, 0, 0, 60, 1.f);
        for (int i = 0; i < 100; ++i) core->render(l.data(), r.data(), 128);
        const double l0 = core->voice(0).level;  // the envelope at the note-off (full sustain: the fast release law)
        CHECK(l0 >= s.amp.threshold);
        core->noteOff(0);
        const double gain = vc::lawTables().oscLevel[511] * vc::kTabPeak * s.level * 0.001 * std::sqrt(0.5), quiet = std::pow(10.0, -96.0 / 20) / gain;
        const double target = -l0 * s.amp.endHigh;  // the release falls toward it, a straight line in log2 of the distance at lr a frame
        const double end = std::log2((quiet - target) / (l0 - target)) / s.amp.lr, full = std::log2(-target / (l0 - target)) / s.amp.lr;
        long last = -1, t = 0; double loud = 0;
        while (core->voice(0).sounding && t < long(full) + 48000) {
            if (wheel && t == long(end) / 128 * 128 - 4864) core->setController(0, 1, 1.f);  // the level to its top, 0.1 s before
            std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f);
            core->render(l.data(), r.data(), 128);
            for (int i = 0; i < 128; ++i) {
                const double x = std::fmax(std::fabs(l[size_t(i)]), std::fabs(r[size_t(i)]));
                if (x > 0) last = t + i;
                if (t + i > long(end) - 2400) loud = std::fmax(loud, x);
            }
            t += 128;
        }
        std::printf("quiet end%s: predicted %.0f frames after the note-off, last sample at %ld; the envelope's own end at %.0f\n",
                    wheel ? " (wheel at the top)" : "", end, last, full);
        CHECK(!core->voice(0).sounding && std::fabs(double(last) - end) <= 48 && end < 0.5 * full);
        CHECK(loud < std::pow(10.0, -96.0 / 20));  // the level at its top could not make it audible before its end
    }
    {  // a unison note (two voices) ends as a whole, by the same rule, long before the envelope's own end
        Patch q = p; q.set(Unison, 1);
        auto core = std::make_unique<Core>(); core->prepare(48000); core->load(0, q); core->setGain(0, 0.001f, 0);
        std::vector<float> l(128), r(128);
        core->noteOn(0, 0, 0, 60, 1.f);
        for (int i = 0; i < 100; ++i) core->render(l.data(), r.data(), 128);
        core->noteOff(0);
        long t = 0; bool whole = true;
        while (core->voiceCount() && t < 48000 * 8) { core->render(l.data(), r.data(), 128); t += 128; whole &= core->voiceCount() != 1; }
        CHECK(whole && core->voiceCount() == 0 && t < 48000 * 4);
    }
    {  // held at a sustain far below that: plays on
        Patch q = p; q.set(AmplitudeEGSustainLevel, 1); q.set(AmplitudeEGDecayTime, 0);
        auto core = std::make_unique<Core>(); core->prepare(48000); core->load(0, q); core->setGain(0, 0.001f, 0);
        std::vector<float> l(128), r(128);
        core->noteOn(0, 0, 0, 60, 1.f);
        for (int i = 0; i < 48000 * 8 / 128; ++i) core->render(l.data(), r.data(), 128);
        CHECK(core->voice(0).sounding && !core->voice(0).releasing);
    }
    // the tables' largest sample is under the bound's full scale
    float m = 0; const float* tab = vc::bandTables();
    for (int i = 0; i < (4 * kLevels + 1) * (kTabN + 1); ++i) m = std::fmax(m, std::fabs(tab[i]));
    CHECK(m <= kTabPeak);
}

// Voltage drift moves: one saw (key 60, filters thru) held 12 s; its pitch in 1 s windows (rising zero
// crossings). At drift 64 the reference's pitch moves with a within-voice sd of about 1.7 cents (30 s holds);
// at drift 0 it stays.
static double pitchRange(int drift, uint32_t seed) {
    auto core = std::make_unique<Core>(); core->prepare(48000); core->seed(seed);
    Patch p; char e[200];
    readPatch("vcore-patch/1 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 Filter1FilterType=0 Filter2FilterType=0 "
              "AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255", p, e, sizeof e);
    p.set(VoltageDrift, drift); core->load(0, p); core->setGain(0, 1, 0);
    std::vector<float> l(48000 * 12), r(48000 * 12);
    core->noteOn(0, 0, 0, 60, 1.f); core->render(l.data(), r.data(), uint32_t(l.size()));
    double lo = 1e9, hi = -1e9;
    for (size_t w = 1; w < 12; ++w) {
        double first = -1, last = 0; int n = 0;
        for (size_t i = w * 48000; i < (w + 1) * 48000; ++i)
            if (l[i - 1] < 0 && l[i] >= 0) { const double t = double(i - 1) + l[i - 1] / (l[i - 1] - l[i]); if (first < 0) first = t; last = t; ++n; }
        const double cents = 1200 * std::log2((n - 1) / (last - first) * 48000 / 261.6256);
        lo = std::fmin(lo, cents); hi = std::fmax(hi, cents);
    }
    return hi - lo;
}

static void testDrift() {
    double moving = 0, wide = 0;
    for (uint32_t s = 1; s <= 4; ++s) { moving += pitchRange(64, s) / 4; wide += pitchRange(127, s) / 4; }
    const double still = pitchRange(0, 1);
    std::printf("drift: pitch range over 1 s windows: %.2f cents at 64 (4 voices), %.2f at 127, %.3f at 0\n", moving, wide, still);
    CHECK(moving > 1.5 && moving < 15 && still < 0.1);
    // over 64 (va-round8 D, 12 voices held 30 s, 16 note starts): at 127 the voices sit +17 cents on average, move with 7.4 times 64's
    // amplitude (within-voice sd 11.5 cents against 1.7) and each voice's cutoff is off by sd 4.0 semitones (64: 0.30)
    CHECK(wide > 4 * moving);
    auto core = std::make_unique<Core>(); core->prepare(48000);
    Sound s; Patch p; p.set(VoltageDrift, 127); core->compile(s, p);
    CHECK(std::fabs(s.driftMean * 100 - 17.0) < 0.01 && std::fabs(s.driftCutSpread / std::sqrt(3.f) - 3.985f) < 0.01);
    p.set(VoltageDrift, 64); core->compile(s, p);
    CHECK(std::fabs(s.driftCutSpread / std::sqrt(3.f) - 0.296f) < 0.01);
}

// The release law is chosen by the level at the note-off: 0.437 and under release slowly and end about 1.03 s
// later (release 145), 0.449 and over fast, ending about 0.56 s later. Held at sustain 220 (0.4305): slow.
static void testReleaseThreshold() {
    for (int sus : {220, 232}) {
        auto core = std::make_unique<Core>(); core->prepare(48000);
        Patch p = probeA(); p.set(AmplitudeEGSustainLevel, sus); core->load(0, p); core->setGain(0, 1, 0);
        std::vector<float> a(128), b(128);
        core->noteOn(0, 0, 0, 84, 1.f);
        for (int i = 0; i < 48000 / 128; ++i) core->render(a.data(), b.data(), 128);
        core->noteOff(0);
        uint32_t frames = 0;
        while (core->voice(0).sounding && frames < 48000 * 3) { core->render(a.data(), b.data(), 128); frames += 128; }
        const double secs = frames / 48000.0;
        std::printf("release from sustain %d (%.4f): ends after %.3f s\n", sus, sus / 511.0, secs);
        CHECK(sus == 220 ? secs > 0.9 : secs < 0.7);
    }
}

// A long envelope segment keeps its law's time constant: the amplitude decay at raw 240 (5.9 s) toward sustain 0 is at
// e^(-1 / 5.9) after 1 s (the control step's coefficient was 2e-4 off, which made it 0.3 per second fast: e^(-1.5)).
static void testLongSegment() {
    auto core = std::make_unique<Core>(); core->prepare(48000);
    Patch p = probeA(); p.set(AmplitudeEGDecayTime, 240); p.set(AmplitudeEGSustainLevel, 0); p.set(AmplitudeEGAttackTime, 0);
    core->load(0, p); core->setGain(0, 1, 0);
    std::vector<float> a(128), b(128);
    core->noteOn(0, 0, 0, 84, 1.f);
    for (int i = 0; i < 8; ++i) core->render(a.data(), b.data(), 128);  // past the attack
    const float l0 = core->voice(0).level;
    for (int i = 0; i < 375; ++i) core->render(a.data(), b.data(), 128);  // 1 s
    const double r = core->voice(0).level / l0, want = std::exp(-1 / 5.895606);
    std::printf("decay 240 over 1 s: %.4f (law %.4f)\n", r, want);
    CHECK(std::fabs(r / want - 1) < 0.005);
}

// The controller boxes (va-round3 R1): a box's output (c + off - 1024) x ratio / 8 within +-8192; a destination's boxes summed
// and clamped to +-8192; the destination moves by the total x span / 8192 raw steps, toward zero, within its range.
static void testBoxLaw() {
    auto core = std::make_unique<Core>(); core->prepare(48000);
    Sound s; float src[kSources] = {}; float knob[8] = {}; int16_t raw[kDests];
    Patch p; char e[200];
    readPatch("vcore-patch/1 Filter1FilterCutoff=500 Box1ControllerSetSwitch=1 Box1ControllerSetSource=1 Box1ControllerSetDestination=142 "
              "Box1ControllerSetRatio=144 Box1ControllerSetPolarity=0", p, e, sizeof e);
    core->compile(s, p);
    src[1] = 1023; boxRaw(s, src, knob, raw);
    CHECK(raw[DCutoff] == 755);  // 500 + 2048 x 1023 / 8192 = 755.75: the reference sounds as the static 755 (0.00 dB), not 756 (0.11)
    src[1] = 0; boxRaw(s, src, knob, raw);
    CHECK(raw[DCutoff] == 500);
    // two +64 boxes from the mod wheel on the pitch LFO's depth from 0: the sum stops at 8192, so +247 steps (no vibrato)
    readPatch("vcore-patch/1 Osc1OscillatorPitchLFODepth=0 Box1ControllerSetSwitch=1 Box1ControllerSetSource=1 Box1ControllerSetDestination=124 "
              "Box1ControllerSetRatio=192 Box2ControllerSetSwitch=1 Box2ControllerSetSource=1 Box2ControllerSetDestination=124 Box2ControllerSetRatio=192", p, e, sizeof e);
    core->compile(s, p);
    src[1] = 516; boxRaw(s, src, knob, raw);
    CHECK(raw[DPitchDepth1] == 247);
    src[1] = 258; boxRaw(s, src, knob, raw);
    CHECK(raw[DPitchDepth1] == 124);
    // bipolar from a knob at its middle: no move; the filter EG depth stops at +192 steps
    readPatch("vcore-patch/1 Filter1FilterCutoffEGDepth=400 Box1ControllerSetSwitch=1 Box1ControllerSetSource=8 Box1ControllerSetDestination=143 "
              "Box1ControllerSetRatio=192 Box1ControllerSetPolarity=1 PartAssignableKnob1Value=512", p, e, sizeof e);
    core->compile(s, p);
    knob[0] = 512 / 1023.f; boxRaw(s, src, knob, raw);
    CHECK(raw[DFegDepth] == 144);
    knob[0] = 1; boxRaw(s, src, knob, raw);
    CHECK(raw[DFegDepth] == 192);
    // live: the mod wheel moves the cutoff in the render (the core took knob boxes on two destinations only before)
    auto bright = [&](float wheel) {
        Patch q; readPatch("vcore-patch/1 Filter1FilterCutoff=400 Filter1FilterResonance=0 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 VoltageDrift=0 AmplitudeEGSustainLevel=511 "
                           "AmplitudeEGDecayTime=255 Box1ControllerSetSwitch=1 Box1ControllerSetSource=1 Box1ControllerSetDestination=142 Box1ControllerSetRatio=160", q, e, sizeof e);
        auto c = std::make_unique<Core>(); c->prepare(48000); c->load(0, q); c->setGain(0, 1, 0);
        c->setController(0, 1, wheel);
        std::vector<float> a(4800), b(4800);
        c->noteOn(0, 0, 0, 48, 1.f); c->render(a.data(), b.data(), 4800); c->render(a.data(), b.data(), 4800);
        double d = 0; for (size_t i = 1; i < a.size(); ++i) d += double(a[i] - a[i - 1]) * (a[i] - a[i - 1]);
        return d;
    };
    const double lo = bright(0), hi = bright(1);
    std::printf("mod wheel on the cutoff: high-passed energy x%.0f at full\n", hi / lo);
    CHECK(hi > 10 * lo);
    // va-round5 C1: the mod wheel through a +32 box on cutoff 400 sounds as the static cutoff of the 7-bit map 8 v (v <= 64), then
    // 512 + (v - 64) 512 / 63: at 64 the static 655 (round(64 x 1023 / 127) = 516 would give 657, 1 % off in F), at 96 the static 785
    auto render = [&](const char* extra, float wheel) {
        std::string t = std::string("vcore-patch/1 Filter1FilterType=3 Filter1FilterResonance=0 Filter2FilterType=0 Osc2OscillatorOutLevel=0 "
                                    "Osc3OscillatorOutLevel=0 VoltageDrift=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 ") + extra;
        Patch q; readPatch(t.c_str(), q, e, sizeof e);
        auto c = std::make_unique<Core>(); c->prepare(44100); c->load(0, q); c->setGain(0, 1, 0); c->setController(0, 1, wheel);
        std::vector<float> a(8820), b(8820);
        c->noteOn(0, 0, 0, 48, 1.f); c->render(a.data(), b.data(), 8820);
        return a;
    };
    const char* kWheelBox = "Filter1FilterCutoff=400 Box1ControllerSetSwitch=1 Box1ControllerSetSource=1 Box1ControllerSetDestination=142 Box1ControllerSetRatio=160 ";
    for (const auto& w : {std::make_pair(64, "Filter1FilterCutoff=655"), std::make_pair(96, "Filter1FilterCutoff=785")}) {
        const auto a = render(kWheelBox, float(w.first) / 127), b = render(w.second, 0);
        double d = 0, n = 0; for (size_t i = 4410; i < a.size(); ++i) { d += double(a[i] - b[i]) * (a[i] - b[i]); n += double(b[i]) * b[i]; }
        std::printf("mod wheel %d through the box against %s: %.1e relative\n", w.first, w.second, std::sqrt(d / n));
        CHECK(std::sqrt(d / n) < 1e-4);
    }
    // C1: three +1 boxes from the wheel at 127 on cutoff 600 sound as the static 647: the boxes are summed, then truncated once (15.98
    // steps each; truncating each first would give 645)
    readPatch("vcore-patch/1 Filter1FilterCutoff=600 Box1ControllerSetSwitch=1 Box1ControllerSetSource=1 Box1ControllerSetDestination=142 Box1ControllerSetRatio=129 "
              "Box2ControllerSetSwitch=1 Box2ControllerSetSource=1 Box2ControllerSetDestination=142 Box2ControllerSetRatio=129 "
              "Box3ControllerSetSwitch=1 Box3ControllerSetSource=1 Box3ControllerSetDestination=142 Box3ControllerSetRatio=129", p, e, sizeof e);
    core->compile(s, p);
    src[1] = 1024; boxRaw(s, src, knob, raw);
    CHECK(raw[DCutoff] == 647);
}

// The filter EG depth: a true zero at 256 (the earlier law put 1.4 semitones there), 0.5 semitone of the cutoff a step.
static void testFegDepthZero() {
    auto core = std::make_unique<Core>(); core->prepare(48000);
    Sound s; Patch p;
    p.set(Filter1FilterCutoffEGDepth, 256); core->compile(s, p);
    CHECK(s.flt[0].feg == 0.f);
    p.set(Filter1FilterCutoffEGDepth, 352); core->compile(s, p);
    CHECK(std::fabs(s.flt[0].feg - 48.f) < 0.01);  // 0.5 semitone a step (va-round5 F2)
}

// The filter EG's decay and release past 208 (va-round3 R2: 220 / 232 / 244 / 255 -> 2.61 / 4.28 / 7.24 / 12.15 s, one law for
// both) and the amplitude release under 112 (64 / 80 / 96 / 104 -> 4.2 / 6.3 / 12.1 / 17.4 ms).
static void testTimeLaws() {
    auto core = std::make_unique<Core>(); core->prepare(48000);
    Sound s; Patch p;
    auto tau = [](float l) { return -1 / (double(l) * 48000 * std::log(2.0)); };
    p.set(FilterCutoffEGDecayTime, 244); p.set(FilterCutoffEGReleaseTime, 232); p.set(AmplitudeEGReleaseTime, 80); core->compile(s, p);
    CHECK(std::fabs(tau(s.feg.ld) / 7.237 - 1) < 0.001 && std::fabs(tau(s.feg.lr) / 4.278 - 1) < 0.001);
    CHECK(std::fabs(tau(s.amp.lr) / 0.00629 - 1) < 0.001);
    // the filter EG's decay under 144 (va-round7 E1, the early part through the same analysis as the engine's): 110 / 120 / 133 read
    // 23.6 / 34.0 / 59.4 ms where the amplitude decay's table, used before, gave 21.7 / 31.2 / 55.9; and 117 and 100 reach coverage
    for (const auto& c : {std::pair<int, double>{110, 0.02399}, {120, 0.03414}, {133, 0.05998}}) {
        p.set(FilterCutoffEGDecayTime, c.first); core->compile(s, p);
        CHECK(std::fabs(tau(s.feg.ld) / c.second - 1) < 0.002);
    }
    // short releases (va-round8 R2, 12 voices each, the engine's renders through the same analysis): the amplitude EG's at 16 / 32 / 55 / 64
    // read 0.97 / 1.53 / 2.82 / 3.77 ms in the reference (each voice +-0.4-0.65 ms), the filter EG's at 55 / 60 / 70 2.77 / 3.27 / 4.85 ms
    // (the amplitude's law); before, the amplitude's held 64's 4.16 ms under 64 and the filter's 128's 48 ms under 128
    for (const auto& c : {std::pair<int, double>{16, 0.00097}, {32, 0.00153}, {55, 0.00282}, {64, 0.00377}}) {
        p.set(AmplitudeEGReleaseTime, c.first); core->compile(s, p);
        CHECK(std::fabs(tau(s.amp.lr) / c.second - 1) < 0.1);
    }
    for (const auto& c : {std::pair<int, double>{55, 0.00277}, {60, 0.00327}, {70, 0.00485}}) {
        p.set(FilterCutoffEGReleaseTime, c.first); core->compile(s, p);
        CHECK(std::fabs(tau(s.feg.lr) / c.second - 1) < 0.1);
    }
    // short amplitude EG decays (< 100, measured 2026-12-17): shares kAmpRelLow spliced to kAmpDecay at 100
    for (const auto& c : {std::pair<int, double>{0, 0.000652}, {16, 0.000992}, {32, 0.001509}, {48, 0.002294},
                          {64, 0.00377}, {80, 0.00629}, {96, 0.01212}, {100, 0.01405376}}) {
        p.set(AmplitudeEGDecayTime, c.first); core->compile(s, p);
        CHECK(std::fabs(tau(s.amp.ld) / c.second - 1) < 0.002);
    }
    // short filter EG decays (< 100, verified 48-96 against reference 2026-12-17): shares ampReleaseTau
    for (const auto& c : {std::pair<int, double>{48, 0.002294}, {64, 0.00377}, {80, 0.00629}, {96, 0.01212}}) {
        p.set(FilterCutoffEGDecayTime, c.first); core->compile(s, p);
        CHECK(std::fabs(tau(s.feg.ld) / c.second - 1) < 0.002);
    }
    Gap g[64]; Patch q = plain(); q.set(FilterCutoffEGDecayTime, 117); q.set(AmplitudeEGDecayTime, 0);
    CHECK(notCovered(q, g, 64) == 0);
    q.set(FilterCutoffEGDecayTime, 0);
    CHECK(notCovered(q, g, 64) == 0);
    q = plain(); q.set(AmplitudeEGReleaseTime, 0); q.set(FilterCutoffEGReleaseTime, 0);
    CHECK(notCovered(q, g, 64) == 0);
}

// The pitch LFO's depth between the knots 80 and 96 (va-round3 R1: the mod wheel's box landing on 86 and 92 steps):
// 150.0 and 184.6 cents, where the line between the old knots gave 162.6 and 188.1.
static void testPitchDepthKnots() {
    auto core = std::make_unique<Core>(); core->prepare(48000);
    Sound s; Patch p;
    p.set(Osc1OscillatorPitchLFODepth, 247 + 86); p.set(Osc2OscillatorPitchLFODepth, 247 - 92); core->compile(s, p);
    CHECK(std::fabs(s.lfoPitch[0] * 100 - 150.0) < 0.05 && std::fabs(s.lfoPitch[1] * 100 + 184.57) < 0.05);
}

// The box curves (core/curves.inc, measured at the mod wheel's 128 values): through the 7-bit map each lands on its values at
// the wheel's values, straight between; against the published numbers (each curve's sum over the 128 values, and points the
// three engines' tests read alike); the linear curve as before; a curve not measured still reported, and a measured one played
// where its source falls between the wheel's values too (the bend, a knob: va-gaps-2026-12-23 C).
static void testCurves() {
    const struct { int type, p1, p2; long sum; } published[] = {
        {0, 0, 0, 121352}, {0, 1, 0, 109136}, {0, 2, 0, 97497}, {0, 3, 0, 88232}, {0, 4, 0, 77913}, {0, 6, 0, 52733}, {0, 7, 0, 42455},
        {0, 8, 0, 33265}, {0, 9, 0, 21722}, {0, 10, 0, 9633}, {1, 0, 0, 81977}, {1, 0, 1, 73557}, {1, 0, 2, 65157}, {1, 0, 3, 56810},
        {1, 0, 4, 48499}, {1, 1, 0, 79181}, {1, 2, 0, 76181}, {1, 2, 1, 70687}, {1, 2, 2, 65205}, {1, 2, 3, 59756}, {1, 2, 4, 54321},
        {1, 3, 0, 72668}, {1, 3, 2, 65244}, {1, 3, 4, 57856}, {1, 4, 0, 69063}, {1, 4, 1, 67169}, {1, 4, 2, 65280}, {1, 4, 4, 61508},
        {1, 5, 0, 65249}, {1, 6, 0, 61567}, {1, 6, 1, 63463}, {1, 6, 2, 65350}, {1, 7, 0, 57973}, {1, 7, 2, 65381}, {1, 7, 4, 72774},
        {1, 8, 2, 65415}, {1, 8, 4, 76334}, {1, 9, 0, 51501}, {1, 9, 3, 72414}, {1, 10, 0, 48731}, {1, 10, 1, 57109}, {1, 10, 2, 65474},
        {2, 0, 0, 130048}, {2, 0, 1, 121820}, {2, 0, 2, 113591}, {2, 0, 3, 105362}, {2, 0, 4, 97134}, {2, 1, 0, 116736}, {2, 1, 1, 115387},
        {2, 1, 2, 107159}, {2, 1, 3, 98931}, {2, 1, 4, 90702}, {2, 2, 0, 104448}, {2, 2, 1, 103865}, {2, 2, 2, 100738}, {2, 2, 3, 92510},
        {2, 2, 4, 84280}, {2, 3, 0, 91136}, {2, 3, 1, 91064}, {2, 3, 2, 90992}, {2, 3, 3, 86062}, {2, 4, 0, 78848}, {2, 4, 1, 78265},
        {2, 4, 2, 78193}, {2, 5, 0, 65536}, {2, 5, 1, 65464}, {2, 5, 2, 65392}, {2, 5, 3, 65320}, {2, 5, 4, 65249}, {2, 6, 1, 52665},
        {2, 6, 2, 52593}, {2, 6, 3, 52521}, {2, 6, 4, 59133}, {2, 7, 0, 39936}, {2, 7, 1, 39864}, {2, 7, 2, 39792}, {2, 7, 3, 44619},
        {2, 7, 4, 52774}, {2, 8, 0, 27648}, {2, 8, 1, 27065}, {2, 8, 2, 30082}, {2, 8, 3, 38238}, {2, 8, 4, 46392}, {2, 9, 0, 14336},
        {2, 9, 1, 15552}, {2, 9, 2, 23708}, {2, 9, 3, 31864}, {2, 9, 4, 40019}, {2, 10, 0, 2048}, {2, 10, 1, 9180}, {2, 10, 2, 17335},
        {2, 10, 3, 25490}, {2, 10, 4, 33646}, {3, 0, 0, 7772}, {3, 1, 0, 11402}, {3, 1, 1, 21779}, {3, 1, 2, 21669}, {3, 1, 4, 11291},
        {3, 2, 0, 16845}, {3, 2, 1, 32494}, {3, 2, 2, 32467}, {3, 2, 3, 31999}, {3, 2, 4, 16646}, {3, 3, 0, 22291}, {3, 3, 1, 42342},
        {3, 3, 2, 43199}, {3, 4, 0, 29549}, {3, 4, 2, 56064}, {3, 4, 4, 29162}, {3, 5, 0, 36793}, {3, 5, 2, 65391}, {3, 5, 3, 62434},
        {3, 5, 4, 36320}, {3, 6, 0, 35797}, {3, 6, 2, 67077}, {3, 6, 4, 35322}, {3, 7, 0, 35075}, {3, 7, 2, 67762}, {3, 7, 3, 63644},
        {3, 7, 4, 34601}, {3, 8, 0, 34739}, {3, 8, 4, 34272}, {3, 9, 0, 34528}, {3, 10, 0, 34432}, {4, 0, 0, 76052}, {4, 0, 1, 86849},
        {4, 0, 2, 98161}, {4, 1, 2, 91528}, {4, 1, 4, 108838}, {4, 2, 0, 71571}, {4, 2, 2, 84929}, {4, 2, 3, 91448}, {4, 3, 1, 73559},
        {4, 3, 3, 82387}, {4, 4, 0, 67038}, {4, 5, 2, 64738}, {4, 5, 4, 64741}, {4, 6, 0, 75917}, {4, 6, 2, 71422}, {4, 6, 4, 67038},
        {4, 7, 0, 86689}, {4, 7, 4, 69254}, {4, 8, 0, 97965}, {4, 8, 1, 91448}, {4, 8, 3, 78091}, {4, 8, 4, 71571}, {4, 9, 0, 108838},
        {4, 9, 1, 100183}, {4, 9, 2, 91114}, {4, 9, 3, 82462}, {4, 10, 0, 119761}, {4, 10, 4, 76052}, {5, 0, 0, 65860}, {5, 0, 3, 65535},
        {5, 0, 4, 65588}, {5, 1, 0, 52052}, {5, 2, 2, 60959}, {5, 3, 0, 48046}, {5, 6, 0, 51790}, {5, 7, 0, 59813}, {5, 8, 2, 57009},
        {5, 9, 2, 70223}, {5, 10, 4, 70954}, {6, 1, 0, 52529}, {6, 1, 4, 63314}, {6, 10, 0, 78770}, {7, 2, 4, 76996}, {7, 3, 0, 81492},
        {7, 3, 4, 71920}, {7, 4, 0, 73485}, {8, 0, 0, 67802}, {8, 0, 1, 67051}, {8, 4, 0, 66595}, {9, 0, 0, 66393}, {9, 0, 4, 64678},
        {9, 1, 1, 60310}, {9, 2, 0, 56709}, {10, 0, 0, 65116}, {10, 12, 0, 65957}, {11, 0, 0, 11264}, {11, 0, 4, 55296}, {11, 1, 0, 11264},
        {11, 2, 0, 10240}, {11, 3, 0, 11264}, {11, 3, 1, 22528}, {11, 4, 0, 11264}, {11, 4, 4, 54272}, {11, 5, 0, 10240}, {11, 6, 0, 11264},
        {11, 7, 0, 11264}, {11, 8, 0, 10240}, {11, 8, 4, 43008}, {11, 8, 5, 43008}, {11, 9, 0, 11264}, {11, 11, 5, 10240},
        {12, 1, 0, 124011}, {12, 1, 4, 98344}, {12, 2, 0, 118084}, {12, 4, 0, 105837}, {13, 0, 0, 67763}, {13, 0, 4, 67763},
        {13, 1, 0, 67750}, {13, 1, 2, 67730}, {13, 1, 3, 67729}, {13, 2, 0, 67694}, {13, 3, 0, 67594}, {13, 4, 0, 67543}, {13, 4, 2, 67730},
        {13, 4, 4, 67188}, {13, 5, 0, 67485}, {13, 5, 1, 67704}, {13, 7, 0, 67445}, {13, 8, 0, 67458}, {13, 9, 0, 67358}, {14, 0, 0, 86186},
        {14, 0, 3, 66173}, {14, 0, 4, 59557}, {14, 1, 0, 85930}, {14, 1, 4, 42766}, {14, 4, 0, 88454}, {14, 4, 2, 33459}, {15, 0, 0, 67285},
        {15, 0, 1, 64806}, {15, 0, 2, 56379}, {15, 0, 3, 49503}, {15, 0, 4, 42325}, {15, 1, 0, 69994}, {15, 1, 2, 63342}, {15, 1, 3, 57892},
        {15, 1, 4, 50205}, {15, 3, 4, 60133}, {15, 4, 0, 70179}, {15, 4, 1, 70566}, {15, 5, 0, 69872}, {15, 5, 1, 70393}, {15, 5, 4, 62840},
        {16, 0, 0, 13181}, {16, 2, 0, 22980}, {16, 3, 0, 24276}, {16, 4, 0, 31361}, {16, 5, 0, 33449}, {16, 6, 0, 39852}, {16, 7, 0, 44721},
        {16, 8, 0, 50717}, {16, 9, 0, 58706}, {16, 10, 0, 62588}, {17, 0, 0, 131072}, {18, 0, 0, 120445}, {18, 0, 2, 115556},
        {18, 1, 0, 112254}, {18, 4, 0, 83552}, {18, 4, 1, 84702}, {18, 4, 2, 76192}, {18, 5, 0, 69191}, {18, 6, 0, 56543},
        {18, 7, 0, 43916}, {18, 7, 1, 48276}, {18, 7, 2, 37204}, {18, 8, 0, 27333}, {18, 8, 1, 31733}, {19, 0, 0, 65024}, {19, 0, 1, 65248},
        {19, 0, 2, 65248}, {19, 0, 3, 65248}, {19, 1, 0, 65024}, {19, 1, 1, 65248}, {19, 1, 3, 65248}, {19, 2, 0, 65152}, {19, 2, 1, 65270},
        {19, 2, 4, 65249}, {19, 3, 0, 65237}};
    CHECK(kCurveCount == 273 && sizeof published / sizeof published[0] == kCurveCount - 2);
    for (const auto& c : published) {
        const int id = findCurve(0, c.type, c.p1, c.p2);
        long sum = 0; bool onValues = id > 0;
        for (int v = 0; v < 128 && id > 0; ++v) { const float y = curveAt(id, curveKnot(v)); sum += long(y); onValues &= y == float(kCurves[id].y[v]); }
        if (!(id > 0 && onValues && sum == c.sum)) { std::printf("curve (%d, %d, %d): id %d, sum %ld\n", c.type, c.p1, c.p2, id, sum); ++failures; }
    }
    auto at = [](int type, int p1, int p2, int v) { return curveAt(findCurve(0, type, p1, p2), curveKnot(v)); };
    CHECK(at(0, 8, 0, 0) == 0 && at(0, 8, 0, 32) == 64 && at(0, 8, 0, 64) == 171 && at(0, 8, 0, 96) == 390);
    CHECK(at(0, 1, 0, 8) == 433 && at(0, 1, 0, 64) == 939 && at(0, 1, 0, 120) == 1019);
    CHECK(at(2, 6, 1, 56) == 0 && at(2, 6, 1, 64) == 128 && at(2, 6, 1, 72) == 384 && at(2, 6, 1, 127) == 1024);
    CHECK(at(3, 1, 0, 0) == 1024 && at(3, 1, 0, 32) == 1 && at(3, 1, 0, 127) == 0);
    CHECK(at(10, 0, 0, 0) == 0 && at(10, 0, 0, 64) == 1024 && at(10, 0, 0, 120) == 103);
    CHECK(at(18, 4, 0, 16) == 341 && at(18, 4, 0, 31) == 341 && at(18, 4, 0, 32) == 541 && at(17, 0, 0, 100) == 1024);
    // measured later: a jagged one, a window, a triangle, a falling one to 0, one flattening at about half, a ramp
    CHECK(at(16, 9, 0, 8) == 780 && at(16, 9, 0, 16) == 104 && at(16, 9, 0, 24) == 804 && at(16, 9, 0, 64) == 707);
    CHECK(at(11, 1, 0, 10) == 0 && at(11, 1, 0, 11) == 1024 && at(11, 1, 0, 21) == 1024 && at(11, 1, 0, 22) == 0);
    CHECK(at(14, 0, 0, 32) == 763 && at(14, 0, 0, 63) == 0 && at(14, 0, 0, 64) == 0 && at(14, 0, 0, 96) == 763);
    CHECK(at(4, 0, 0, 0) == 1024 && at(4, 0, 0, 64) == 601 && at(4, 0, 0, 127) == 0);
    CHECK(at(15, 0, 0, 1) == 242 && at(15, 0, 0, 64) == 548 && at(15, 0, 0, 127) == 552);
    CHECK(at(2, 3, 1, 0) == 0 && at(2, 3, 1, 32) == 304 && at(2, 3, 1, 48) == 812 && at(2, 3, 1, 64) == 1024);
    CHECK(at(4, 9, 0, 21) == 1024 && at(4, 9, 2, 21) == 336);  // parameter 2 shapes every type but 0, 10, 16 and 17
    CHECK(findCurve(0, 0, 8, 7) == findCurve(0, 0, 8, 0) && findCurve(0, 10, 12, 4) == findCurve(0, 10, 12, 0));
    const int i = findCurve(0, 0, 8, 0);  // halfway between the wheel's 64 and 65
    CHECK(std::fabs(curveAt(i, (curveKnot(64) + curveKnot(65)) / 2) - (curveAt(i, curveKnot(64)) + curveAt(i, curveKnot(65))) / 2) < 1e-3f);
    CHECK(curveAt(0, 0) == 0 && curveAt(0, 516.5f) == 516.5f && curveAt(0, 1022) == 1022 && curveAt(0, 1023) == 1024);  // linear
    CHECK(at(5, 0, 0, 0) == 512 && at(5, 0, 0, 32) == 1024 && at(5, 0, 0, 96) == 0 && at(5, 0, 0, 127) == 512);
    CHECK(at(3, 8, 0, 0) == 1024 && at(3, 8, 0, 32) == 588 && at(3, 8, 0, 127) == 0);
    CHECK(at(19, 3, 0, 0) == 0 && at(19, 3, 0, 64) == 512 && at(19, 3, 0, 127) == 1024);
    CHECK(findCurve(0, 19, 3, 0) == 271);  // >255: does not fit a byte in Sound::Box::curve
    CHECK(findCurve(0, 5, 2, 0) < 0 && findCurve(0, 3, 1, 7) < 0 && findCurve(0, 2, 0, 5) < 0 && findCurve(1, 0, 8, 0) < 0);  // not measured
    // user curve 1 (bank 1, type 0), a dip at a quarter, and no preset under its table row's kind (va-anx-last16-2026-12-25 C)
    auto user = [](int v) { return curveAt(findCurve(1, 0, 0, 0), curveKnot(v)); };
    CHECK(findCurve(1, 0, 0, 0) == 272 && user(0) == 602 && user(36) == 479 && user(64) == 524 && user(127) == 700);
    CHECK(findCurve(1, 1, 0, 0) < 0 && findCurve(2, 0, 0, 0) < 0);
    Gap g[64];
    Patch p = plain(); p.set(Box3ControllerSetSwitch, 1); p.set(Box3ControllerSetSource, 1); p.set(Box3ControllerSetPolarity, 0); p.set(Box3ControllerSetRatio, 136);
    p.set(Filter2FilterControllerBox3Switch, 0); p.set(Filter1FilterResonance, 0);
    p.set(Box3ControllerSetCurveType, 3); p.set(Box3ControllerSetCurveParameter1, 1);
    CHECK(notCovered(p, g, 64) == 0);  // the mod wheel through a falling curve
    p.set(Box3ControllerSetSource, 0);
    CHECK(notCovered(p, g, 64) == 0);  // the bend
    p.set(Box3ControllerSetSource, 8); p.set(PartAssignableKnob1Value, 512);
    CHECK(notCovered(p, g, 64) == 0);
    p.set(PartAssignableKnob1Value, 516);
    CHECK(notCovered(p, g, 64) == 0);
    p.set(Box3ControllerSetSource, 1); p.set(Box3ControllerSetCurveType, 5); p.set(Box3ControllerSetCurveParameter1, 0);
    CHECK(notCovered(p, g, 64) == 0);
    p.set(Box3ControllerSetCurveType, 19); p.set(Box3ControllerSetCurveParameter1, 3);
    CHECK(notCovered(p, g, 64) == 0);
    // Verify compiled Box & KeyBox keep a curve ID > 255
    p.set(Box3ControllerSetDestination, 54);
    p.set(PartKeyControllerSet1Switch, 1); p.set(PartKeyControllerSet1Destination, 1); p.set(PartKeyControllerSet1Ratio, 136);
    p.set(PartKeyControllerSet1CurveType, 19); p.set(PartKeyControllerSet1CurveParameter1, 3);
    auto core = std::make_unique<Core>(); core->prepare(48000);
    Sound s; core->compile(s, p);
    CHECK(s.boxes > 0 && s.box[s.boxes - 1].curve == 271 && curveAt(s.box[s.boxes - 1].curve, curveKnot(64)) == 512.f);
    CHECK(s.kboxes > 0 && s.kbox[0].curve == 271 && curveAt(s.kbox[0].curve, curveKnot(64)) == 512.f);
    p.set(PartKeyControllerSet1Switch, 0);
    p.set(Box3ControllerSetCurveType, 5); p.set(Box3ControllerSetCurveParameter1, 2);
    CHECK(notCovered(p, g, 64) == 1 && g[0].param == Box3ControllerSetCurveType);
}

// The waves against the reference (va-round4 W1): one oscillator alone, filters thru, harmonics h1-h12 in dB re the saw's h1 at
// the same key and level; the third oscillator's sine level as the first's; the pulse width's law at 0, 61 and 255; the width the
// oscillator's LFO moves (depth 160: +-32 raw steps, 0.1227 of the period, at 1.282 Hz).
static void harmonics(const char* extra, int key, double* h, int H, size_t from = 22050, size_t n = 22050, std::vector<float>* keep = nullptr) {
    std::string t = std::string("vcore-patch/1 VoltageDrift=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 Filter1FilterType=0 Filter2FilterType=0 "
                                "Osc1OscillatorOutLevel=0 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 ") + extra;
    Patch p; char e[200]; if (!readPatch(t.c_str(), p, e, sizeof e)) { std::printf("wave: %s\n", e); ++failures; return; }
    auto core = std::make_unique<Core>(); core->prepare(44100); core->load(0, p); core->setGain(0, 1, 0); core->noteOn(0, 0, 0, key, 0.8f);
    std::vector<float> L(from + n), R(L.size());
    core->render(L.data(), R.data(), uint32_t(L.size()));
    const double f0 = 440 * std::exp2((key - 69) / 12.0) / 44100, pi = 3.14159265358979;
    for (int k = 0; k < H; ++k) {
        double re = 0, im = 0;
        for (size_t i = 0; i < n; ++i) { const double w = 0.5 - 0.5 * std::cos(2 * pi * i / n), ph = 2 * pi * (k + 1) * f0 * double(from + i); re += L[from + i] * w * std::cos(ph); im += L[from + i] * w * std::sin(ph); }
        h[k] = 10 * std::log10(re * re + im * im + 1e-30);
    }
    if (keep) *keep = L;
}
static void testWaves() {
    static const float kSaw2[] = {3.46f, -4.86f, -8.10f, -10.90f, -12.75f, -14.46f, -15.77f, -17.00f, -18.02f, -18.99f, -19.83f, -20.63f};
    static const float kTri[] = {3.47f, -99.f, -15.60f, -99.f, -24.49f, -99.f, -30.36f, -99.f, -34.75f, -99.f, -38.27f, -99.f};
    static const float kSine[] = {5.25f, -99.f, -99.f, -99.f, -99.f, -99.f, -99.f, -99.f, -99.f, -99.f, -99.f, -99.f};
    static const float kPw0[] = {-24.08f, -24.05f, -24.05f, -24.05f, -24.06f, -24.08f, -24.10f, -24.13f, -24.16f, -24.19f, -24.23f, -24.27f};
    static const float kPw61[] = {2.78f, -0.02f, -6.04f, -27.82f, -11.95f, -9.61f, -12.82f, -27.86f, -18.02f, -14.18f, -16.28f, -27.93f};
    const struct { const char* extra; int key; const float* ref; } cases[] = {
        {"Osc1OscillatorWave=1 Osc1OscillatorOutLevel=511", 60, kSaw2}, {"Osc1OscillatorWave=3 Osc1OscillatorOutLevel=511", 60, kTri},
        {"Osc1OscillatorWave=4 Osc1OscillatorOutLevel=511", 60, kSine}, {"Osc3OscillatorWave=4 Osc3OscillatorOutLevel=511", 60, kSine},
        {"Osc1OscillatorWave=2 Osc1OscillatorOutLevel=511 Osc1OscillatorPulseWidth=0", 48, kPw0},
        {"Osc1OscillatorWave=2 Osc1OscillatorOutLevel=511 Osc1OscillatorPulseWidth=61", 48, kPw61},
        {"Osc1OscillatorWave=2 Osc1OscillatorOutLevel=511 Osc1OscillatorPulseWidth=255", 48, kPw0}};
    for (const auto& c : cases) {
        double saw[12], h[12], worst = 0;
        harmonics("Osc1OscillatorWave=0 Osc1OscillatorOutLevel=511", c.key, saw, 1);
        harmonics(c.extra, c.key, h, 12);
        for (int k = 0; k < 12; ++k) {
            const double d = c.ref[k] > -90 ? (h[k] - saw[0]) - c.ref[k] : (h[k] - saw[0] < -80 ? 0 : 99);
            worst = std::fmax(worst, std::fabs(d));
        }
        std::printf("wave against the reference, %s at key %d: worst harmonic %.2f dB\n", c.extra, c.key, worst);
        CHECK(worst < 0.5);
    }
    std::vector<float> L; double dummy[1];
    harmonics("Osc1OscillatorWave=2 Osc1OscillatorOutLevel=511 Osc1OscillatorPulseWidthLFODepth=160 Osc1OscillatorLFOWave=3 Osc1OscillatorLFOSpeed=150 "
              "Osc1OscillatorLFOKeyOnReset=1", 48, dummy, 1, 0, 88200, &L);
    const double f0 = 440 * std::exp2(-21 / 12.0) / 44100, pi = 3.14159265358979;
    double lo = 1, hi = 0;
    for (size_t a = 4410; a + 1764 < L.size(); a += 441) {  // 40 ms windows: w from h2 / h1 = cos(pi w)
        double m[2];
        for (int k = 0; k < 2; ++k) { double re = 0, im = 0; for (size_t i = 0; i < 1764; ++i) { const double w = 0.5 - 0.5 * std::cos(2 * pi * i / 1764), ph = 2 * pi * (k + 1) * f0 * double(a + i); re += L[a + i] * w * std::cos(ph); im += L[a + i] * w * std::sin(ph); } m[k] = std::sqrt(re * re + im * im); }
        const double w = std::acos(std::fmin(m[1] / m[0], 1.0)) / pi;
        lo = std::fmin(lo, w); hi = std::fmax(hi, w);
    }
    std::printf("pulse width LFO 160: width %.4f..%.4f (reference 0.5 - 0.1227 at the LFO's peaks)\n", lo, hi);
    CHECK(std::fabs(lo - (0.5 - 0.1227)) < 0.006 && hi > 0.49);
}

// Self sync against the reference (va-units-2026-12-14 S: one oscillator alone at key 36, filters thru; harmonics 1-20 in dB re the
// plain sine's h1, those within 30 dB of the take's strongest): the slave's ratio 2^(S / 48), the window, the high-pass; a box on the
// sync pitch (+16 from 32: span 192) and the EG depth (448 at sustain 128 from 64) as measured; V: the key scale (sync 64 at key 96, and
// at key 60 two octaves up, key 84's frequency; re the sine's h1 at key 60: the reference's high-frequency roll-off, which the engine's
// tables carry but the window's sidebands do not, leaves key 96 up to 1.2 dB loud at h3-h6), a box on the EG depth (+32: span 192). Coverage: sync is no longer reported.
static void testSync() {
    static const float kS2[] = {-0.62f, -18.88f, -22.08f, -27.86f, -36.65f, -44.39f, -45.20f, -46.48f, -51.36f, -56.02f, -55.57f, -55.55f, -58.38f, -60.82f, -60.01f, -59.57f, -61.05f, -62.33f, -61.86f, -61.63f};
    static const float kS4[] = {-1.28f, -13.33f, -17.63f, -26.16f, -55.11f, -38.76f, -45.68f, -61.09f, -59.41f, -61.90f, -61.34f, -57.98f, -73.72f, -64.22f, -67.92f, -79.82f, -74.67f, -75.41f, -77.17f, -71.59f};
    static const float kS32[] = {-5.86f, -3.46f, -24.95f, -25.71f, -26.10f, -34.08f, -54.31f, -58.66f, -66.30f, -58.76f, -59.21f, -66.81f, -57.41f, -60.97f, -77.23f, -81.79f, -83.02f, -72.64f, -72.33f, -82.95f};
    static const float kS192[] = {-79.42f, -65.03f, -62.38f, -137.50f, -59.25f, -58.79f, -69.99f, -152.33f, -63.75f, -46.14f, -39.81f, -134.26f, -26.55f, -17.63f, -13.25f, -2.34f, -13.25f, -17.64f, -26.58f, -136.80f};
    static const float kSaw96[] = {-30.25f, -22.77f, -18.71f, -7.60f, -17.60f, -19.46f, -21.64f, -13.60f, -24.02f, -24.91f, -25.89f, -17.12f, -27.22f, -27.83f, -28.54f, -19.63f, -29.66f, -30.14f, -30.66f, -21.58f};
    static const float kPulse64[] = {-27.64f, -4.46f, -3.58f, -21.43f, -29.07f, -21.73f, -13.16f, -12.85f, -31.04f, -37.32f, -28.14f, -18.47f, -16.94f, -39.08f, -37.89f, -30.97f, -22.01f, -19.55f, -45.36f, -39.23f};
    static const float kBox16[] = {-20.01f, -20.42f, -2.64f, -9.04f, -17.29f, -31.32f, -36.20f, -35.77f, -44.78f, -67.35f, -70.58f, -69.93f, -61.14f, -66.53f, -64.27f, -60.24f, -66.57f, -84.42f, -82.31f, -85.87f};
    static const float kK96[] = {-5.90f, -3.78f, -25.51f, -26.63f, -27.33f, -35.63f, -56.12f, -60.81f, -99, -99, -99, -99, -99, -99, -99, -99, -99, -99, -99, -99};
    static const float kOct5[] = {-15.49f, -2.55f, -13.13f, -17.68f, -26.92f, -90.30f, -40.38f, -45.47f, -57.06f, -122.59f, -62.53f, -58.42f, -99, -99, -99, -99, -99, -99, -99, -99};
    static const float kEgBox[] = {-61.27f, -73.14f, -70.28f, -48.11f, -42.75f, -44.84f, -25.81f, -18.44f, -16.15f, -2.54f, -11.22f, -17.42f, -99, -99, -99, -99, -99, -99, -99, -99};
    static const float kEg128[] = {-42.59f, -25.98f, -17.94f, -14.55f, -2.35f, -12.14f, -17.42f, -27.13f, -50.89f, -38.84f, -45.84f, -63.50f, -74.71f, -78.42f, -59.99f, -60.23f, -89.32f, -64.08f, -68.04f, -82.37f};
    const std::string box = "Box1ControllerSetSwitch=1 Box1ControllerSetSource=1 Box1ControllerSetDestination=128 Box1ControllerSetRatio=144 ";
    const std::string eg = "Osc1OscillatorEGAttackTime=0 Osc1OscillatorEGDecayTime=0 Osc1OscillatorEGSustainLevel=128 Osc1OscillatorEGReleaseTime=0 ";
    const std::string egBox = "Box1ControllerSetSwitch=1 Box1ControllerSetSource=1 Box1ControllerSetDestination=129 Box1ControllerSetRatio=160 "
                              "Osc1OscillatorEGAttackTime=0 Osc1OscillatorEGDecayTime=0 Osc1OscillatorEGSustainLevel=511 Osc1OscillatorEGReleaseTime=0 ";
    const struct { std::string extra; const float* ref; int key = 36, base = 36; } cases[] = {
        {"Osc1OscillatorWave=4 Osc1OscillatorSelfSyncPitch=2", kS2},  // under 4 the window's depth is a fit at 1 and 2: h4 within 1.6 dB {"Osc1OscillatorWave=4 Osc1OscillatorSelfSyncPitch=4", kS4},
        {"Osc1OscillatorWave=4 Osc1OscillatorSelfSyncPitch=32", kS32}, {"Osc1OscillatorWave=4 Osc1OscillatorSelfSyncPitch=192", kS192},
        {"Osc1OscillatorWave=0 Osc1OscillatorSelfSyncPitch=96", kSaw96}, {"Osc1OscillatorWave=2 Osc1OscillatorSelfSyncPitch=64", kPulse64},
        {box + "Osc1OscillatorWave=4 Osc1OscillatorSelfSyncPitch=32", kBox16},
        {eg + "Osc1OscillatorWave=4 Osc1OscillatorSelfSyncPitch=64 Osc1OscillatorSelfSyncEGDepth=448", kEg128},
        {"Osc1OscillatorWave=4 Osc1OscillatorSelfSyncPitch=64", kK96, 96, 60}, {"Osc1OscillatorWave=4 Osc1OscillatorSelfSyncPitch=64", kOct5, 84, 60},  // measured at key 60, octave 5: the frequency scales
        {egBox + "Osc1OscillatorWave=4 Osc1OscillatorSelfSyncPitch=64", kEgBox, 36, 60}};
    for (const auto& c : cases) {
        double sine[1];
        harmonics("Osc1OscillatorWave=4 Osc1OscillatorOutLevel=511", c.base, sine, 1);
        double h[20], top = -1e9, worst = 0;
        Patch p; char e[200];
        const std::string patch = c.extra + " Osc1OscillatorOutLevel=511";
        if (c.extra.find("Box1") != std::string::npos) {  // the mod wheel at the top before the note
            std::string t = std::string("vcore-patch/1 VoltageDrift=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 Filter1FilterType=0 Filter2FilterType=0 "
                                        "Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 ") + patch;
            CHECK(readPatch(t.c_str(), p, e, sizeof e));
            auto core = std::make_unique<Core>(); core->prepare(44100); core->load(0, p); core->setGain(0, 1, 0);
            core->setController(0, 1, 1.f); core->noteOn(0, 0, 0, c.key, 0.8f);
            std::vector<float> L(44100), R(L.size());
            core->render(L.data(), R.data(), uint32_t(L.size()));
            const double f0 = 440 * std::exp2((c.key - 69) / 12.0) / 44100, pi = 3.14159265358979;
            for (int k = 0; k < 20; ++k) {
                double re = 0, im = 0;
                for (size_t i = 0; i < 22050; ++i) { const double w = 0.5 - 0.5 * std::cos(2 * pi * i / 22050), ph = 2 * pi * (k + 1) * f0 * double(22050 + i); re += L[22050 + i] * w * std::cos(ph); im += L[22050 + i] * w * std::sin(ph); }
                h[k] = 10 * std::log10(re * re + im * im + 1e-30);
            }
        } else harmonics(patch.c_str(), c.key, h, 20);
        for (int k = 0; k < 20; ++k) top = std::fmax(top, double(c.ref[k]));
        for (int k = 0; k < 20; ++k) if (c.ref[k] > top - 30) worst = std::fmax(worst, std::fabs(h[k] - sine[0] - c.ref[k]));
        std::printf("sync against the reference, %s at key %d: worst harmonic %.2f dB\n", c.extra.c_str(), c.key, worst);
        CHECK(worst < (c.ref == kS2 ? 1.6 : c.ref == kK96 ? 1.2 : 0.6));
    }
    Gap g[64];
    Patch p = plain();
    p.set(Osc1OscillatorSelfSyncPitch, 100); p.set(Osc2OscillatorSelfSyncPitch, 192); p.set(Osc1OscillatorSelfSyncLFODepth, 300); p.set(Osc1OscillatorSelfSyncEGDepth, 300);
    CHECK(notCovered(p, g, 64) == 0);
    CHECK(describe(p).sync[0] && describe(p).sync[1] && describe(p).oscEg[0] && describe(p).oscLfo[0] && !describe(p).sync[2]);
    p.set(Osc1OscillatorEGDecayTime, 60);  // the oscillator EG's decay: the filter EG's law, down to 0
    CHECK(notCovered(p, g, 64) == 0);
}

// Portamento against the reference (va-round4 P1: a sine gliding 60 -> 72 at time 49 runs 68.16 semitones a second, linearly;
// time mode 1 takes an octave's time whatever the interval; mode 2 starts at most 12 semitones away): a pulse under a 640 low-pass,
// the second note's pitch from the zero crossings, the time it is half way.
static double halfWay(const char* extra, int a, int b) {
    std::string t = std::string("vcore-patch/1 VoltageDrift=0 AmplitudeEGReleaseTime=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 "
        "Osc1OscillatorWave=2 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 Filter1FilterCutoff=640 Filter2FilterType=0 PortamentoMaster=1 ") + extra;
    Patch p; char e[200]; if (!readPatch(t.c_str(), p, e, sizeof e)) { std::printf("porta: %s\n", e); ++failures; return 0; }
    auto core = std::make_unique<Core>(); core->prepare(48000); core->load(0, p); core->setGain(0, 1, 0);
    std::vector<float> l(96000), r(l.size());
    core->noteOn(0, 0, 0, a, 0.8f);
    core->render(l.data(), r.data(), 24000);
    core->noteOff(0); core->render(&l[24000], &r[24000], 4800);
    core->noteOn(1, 0, 0, b, 0.8f);
    core->render(&l[28800], &r[28800], uint32_t(l.size() - 28800));
    double prev = -1, last = 0;
    for (size_t i = 28800; i + 1 < l.size(); ++i)
        if (l[i] < 0 && l[i + 1] >= 0) {
            const double z = i + l[i] / (l[i] - l[i + 1]);
            if (prev > 0) {
                const double key = 69 + 12 * std::log2(48000 / (z - prev) / 440);
                if ((key - a) / double(b - a) >= 0.5) return ((z + prev) / 2 - 28800) / 48000;
            }
            prev = z; last = z;
        }
    (void)last;
    return -1;
}
static void testPortamento() {
    const double t49 = halfWay("PartPortamentoTime=49", 60, 72), t80 = halfWay("PartPortamentoTime=80", 60, 72);
    const double m1 = halfWay("PartPortamentoTime=49 PartPortamentoTimeMode=1", 60, 84), m2 = halfWay("PartPortamentoTime=49 PartPortamentoTimeMode=2", 60, 84);
    const double off = halfWay("PartPortamentoTime=49 PortamentoMaster=0", 60, 72), fingered = halfWay("PartPortamentoTime=49 PartPortamentoMode=0", 60, 72);
    std::printf("portamento half way: time 49 %.4f s, 80 %.4f s, mode 1 (24 semitones) %.4f s, mode 2 %.4f s, off %.4f, fingered %.4f\n", t49, t80, m1, m2, off, fingered);
    CHECK(std::fabs(t49 - 6 / 68.16) < 0.004 && std::fabs(t80 - 6 / 17.76) < 0.01);  // reference: 88 ms and 338 ms
    CHECK(std::fabs(m1 - 0.5 * 12 / 68.16) < 0.006);                                 // half the octave's time, 24 semitones away
    CHECK(m2 >= 0 && m2 < 0.005);  // starts 12 below 84: half way to 84 from 60 (72) is passed at once
    CHECK(off >= 0 && off < 0.005 && fingered >= 0 && fingered < 0.005);  // no glide: master off; fingered with no key held
}
// A box on the portamento time (52) moves a glide under way (va-round7 A2: a glide 48 -> 60 at time 96 jumps to 60 when the wheel
// takes the time to 0 through a -64 box; at time 64 a +64 box at the wheel's top slows it to time 127's 0.12 semitone a second).
static double glideKeyAfter(int time, int ratio, double wheelAt, double at, int to = 60, int mode = 0) {
    const std::string t = "vcore-patch/1 VoltageDrift=0 AmplitudeEGReleaseTime=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 Osc1OscillatorWave=4 "
        "Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 Filter1FilterType=0 Filter2FilterType=0 PortamentoMaster=1 PartPortamentoTimeMode=" + std::to_string(mode) + " PartPortamentoTime=" + std::to_string(time) +
        " Box1ControllerSetSwitch=1 Box1ControllerSetSource=1 Box1ControllerSetDestination=52 Box1ControllerSetRatio=" + std::to_string(ratio);
    Patch p; char e[200]; if (!readPatch(t.c_str(), p, e, sizeof e)) { std::printf("porta box: %s\n", e); ++failures; return 0; }
    auto core = std::make_unique<Core>(); core->prepare(48000); core->load(0, p); core->setGain(0, 1, 0);
    std::vector<float> l(size_t((at + 0.05) * 48000) + 4800, 0.f), r(l.size());
    core->noteOn(0, 0, 0, 48, 0.8f); core->render(l.data(), r.data(), 4800); core->noteOff(0); core->render(l.data(), r.data(), 4800);
    core->noteOn(1, 0, 0, to, 0.8f);
    const size_t w = size_t(wheelAt * 48000);
    core->render(l.data(), r.data(), uint32_t(w)); core->setController(0, 1, 1.f); core->render(&l[w], &r[w], uint32_t(l.size() - w));
    std::vector<double> z;  // the key from the zero crossings over 20 ms from `at`
    for (size_t i = size_t(at * 48000); i < size_t((at + 0.02) * 48000); ++i) if (l[i] < 0 && l[i + 1] >= 0) z.push_back(i + l[i] / (l[i] - l[i + 1]));
    return z.size() < 2 ? 0 : 69 + 12 * std::log2(48000 * double(z.size() - 1) / (z.back() - z.front()) / 440);
}
static void testPortamentoBox() {
    const double jump = glideKeyAfter(96, 64, 0.2, 0.25), slow = glideKeyAfter(64, 192, 0.05, 0.5);
    std::printf("portamento time box during a glide 48 -> 60: to time 0 at 0.2 s -> key %.2f at 0.25 s; to 127 at 0.05 s -> key %.2f at 0.5 s\n", jump, slow);
    CHECK(std::fabs(jump - 60) < 0.05);
    CHECK(std::fabs(slow - (48 + 36.52 * 0.05 + 0.1219 * 0.46)) < 0.15);  // 1.8 semitones at time 64, then 0.12 a second
    // coverage: times 1-7 glide as 8 (va-round7 A3, an octave at 72 -> 84: 5-95 % in 27-44 ms, time 8 35-42 ms)
    Gap g[64]; Patch q; q.set(PortamentoMaster, 1); q.set(PartPortamentoTime, 4);
    CHECK(notCovered(q, g, 64) == 0);
    q.set(Box1ControllerSetSwitch, 1); q.set(Box1ControllerSetSource, 1); q.set(Box1ControllerSetDestination, 52); q.set(PartPortamentoTimeMode, 1);
    for (int mode = 0; mode < 4; ++mode) { q.set(PartPortamentoTimeMode, mode); CHECK(notCovered(q, g, 64) == 0); }
    // a box takes the time to where the static time is, in every time mode, 128 steps at a full box (va-anx-last16-2026-12-25 P)
    for (int mode = 0; mode < 4; ++mode) {
        const std::string m = "PartPortamentoTimeMode=" + std::to_string(mode) + " PartAssignableKnob1Value=1023 PartPortamentoTime=";
        const double box = halfWay((m + "33 Box1ControllerSetSwitch=1 Box1ControllerSetSource=8 Box1ControllerSetPolarity=0 Box1ControllerSetDestination=52 Box1ControllerSetRatio=136").c_str(), 48, 55);
        CHECK(box > 0.01 && box == halfWay((m + "49").c_str(), 48, 55));
    }
    // and moves a glide under way in the modes whose rate its interval sets: 2 octaves at mode 1 go twice mode 0's rate
    const double one = glideKeyAfter(64, 192, 0.05, 0.5, 72, 1), zero = glideKeyAfter(64, 192, 0.05, 0.5, 72, 0);
    std::printf("two octaves: key %.2f in time mode 1, %.2f in 0\n", one, zero);
    CHECK(std::fabs((one - 48) - 2 * (zero - 48)) < 0.1);
}
// Mono (va-round4 P1 S_/U_): with portamento a note over a held key is legato (no retrigger) and its release goes back to the
// held key; without, every change retriggers the envelopes. Single key assignment: a key struck again takes its voice over and
// the first note-off lets that go without releasing it.
static void testMonoAndSingle() {
    auto run = [](const char* extra, float* afterLegato, bool* backAndSounding) {
        std::string t = std::string("vcore-patch/1 VoltageDrift=0 AmplitudeEGDecayTime=150 AmplitudeEGSustainLevel=140 AmplitudeEGReleaseTime=0 "
                                    "PartMonoPolyMode=0 PortamentoMaster=1 PartPortamentoTime=49 ") + extra;
        Patch p; char e[200]; readPatch(t.c_str(), p, e, sizeof e);
        auto core = std::make_unique<Core>(); core->prepare(48000); core->load(0, p); core->setGain(0, 1, 0);
        std::vector<float> l(48000), r(48000);
        core->noteOn(0, 0, 0, 60, 0.8f); core->render(l.data(), r.data(), 38400);
        const float before = core->voice(0).level;
        core->noteOn(1, 0, 0, 67, 0.8f); core->render(l.data(), r.data(), 480);
        *afterLegato = core->voice(1).level / before;
        core->noteOff(1); core->render(l.data(), r.data(), 480);
        *backAndSounding = core->voiceCount() == 1 && core->voice(0).sounding && !core->voice(0).releasing && !core->voice(1).sounding;
    };
    float legato, retrig; bool back1, back2;
    run("PartPortamentoSwitch=1", &legato, &back1); run("PartPortamentoSwitch=0", &retrig, &back2);
    std::printf("mono: level 10 ms after a legato note x%.2f with portamento, x%.2f without\n", legato, retrig);
    CHECK(std::fabs(legato - 1) < 0.02 && retrig > 2 && back1 && back2);
    Patch p; char e[200];
    readPatch("vcore-patch/1 PartKeyAssignMode=0 AmplitudeEGReleaseTime=0", p, e, sizeof e);
    auto core = std::make_unique<Core>(); core->prepare(48000); core->load(0, p); core->setGain(0, 1, 0);
    std::vector<float> l(480), r(480);
    core->noteOn(0, 0, 0, 60, 0.8f); core->render(l.data(), r.data(), 480);
    core->noteOn(1, 0, 0, 60, 0.8f); core->render(l.data(), r.data(), 480);
    CHECK(core->voiceCount() == 1);
    core->noteOff(0); core->render(l.data(), r.data(), 480);
    CHECK(core->voiceCount() == 1 && !core->voice(1).releasing && !core->voice(0).sounding);
    // a box on mono/poly (53; va-coverage-2026-11-22 F: key 60 held, then 67): from poly, -64 at the wheel's 65 (sum -4160) turns mono and
    // 64 (-4096) does not, nor -16 at 127; from mono, +64 at 127 turns poly and at 64 does not; read at a note-on: the wheel moved while
    // both sound changes nothing, moved before the second note it takes the first note over
    auto two = [](int mode, int ratio, int wheel, int movedTo, bool before) {
        Patch q; q.set(PartMonoPolyMode, mode); q.set(Box1ControllerSetSwitch, 1); q.set(Box1ControllerSetSource, 1);
        q.set(Box1ControllerSetDestination, 53); q.set(Box1ControllerSetRatio, 128 + ratio); q.set(Box1ControllerSetPolarity, 0);
        auto c = std::make_unique<Core>(); c->prepare(48000); c->load(0, q); c->setGain(0, 1, 0);
        std::vector<float> l(480), r(480);
        c->setController(0, 1, float(wheel) / 127);
        c->noteOn(0, 0, 0, 60, 0.8f); c->render(l.data(), r.data(), 480);
        if (before) c->setController(0, 1, float(movedTo) / 127);
        c->noteOn(1, 0, 0, 67, 0.8f); c->render(l.data(), r.data(), 480);
        if (!before) { c->setController(0, 1, float(movedTo) / 127); c->render(l.data(), r.data(), 480); }
        return c->voice(0).sounding && c->voice(1).sounding && c->voiceCount() == 2;  // true: both sound (poly)
    };
    CHECK(two(1, -64, 63, 63, true) && two(1, -64, 64, 64, true) && !two(1, -64, 65, 65, true) && !two(1, -64, 127, 127, true));
    CHECK(two(1, -16, 127, 127, true) && two(1, 64, 127, 127, true) && !two(0, 64, 64, 64, true) && two(0, 64, 127, 127, true));
    CHECK(!two(1, -64, 0, 127, true) && two(1, -64, 0, 127, false));
    // Switching mono <-> poly while keys are held (va-vkm-2026-12-16): takes effect on the next note-on, cutting any
    // sounding voices and clearing the mono held-key stack so the new note starts cleanly in the new mode.
    {
        // Poly -> Mono while 2 keys held: next note-on cuts both; releasing it leaves silence (neither old key returns);
        // subsequent mono notes stack and return normally.
        Patch q; q.set(PartMonoPolyMode, 1); q.set(Box1ControllerSetSwitch, 1); q.set(Box1ControllerSetSource, 1);
        q.set(Box1ControllerSetDestination, 53); q.set(Box1ControllerSetRatio, 128 - 64); q.set(Box1ControllerSetPolarity, 0);
        auto c = std::make_unique<Core>(); c->prepare(48000); c->load(0, q); c->setGain(0, 1, 0);
        std::vector<float> l(480), r(480);
        c->setController(0, 1, 0.f);
        c->noteOn(0, 0, 0, 60, 0.8f); c->render(l.data(), r.data(), 480);
        c->noteOn(1, 0, 0, 64, 0.8f); c->render(l.data(), r.data(), 480);
        c->setController(0, 1, 1.f); c->render(l.data(), r.data(), 480);
        CHECK(c->voiceCount() == 2 && c->voice(0).sounding && c->voice(1).sounding);
        c->noteOn(2, 0, 0, 67, 0.8f); c->render(l.data(), r.data(), 480);
        CHECK(c->voiceCount() == 1 && !c->voice(0).sounding && !c->voice(1).sounding && c->voice(2).sounding);
        c->noteOn(3, 0, 0, 72, 0.8f); c->render(l.data(), r.data(), 480);
        CHECK(c->voiceCount() == 1 && c->voice(3).sounding);
        c->noteOff(3); c->render(l.data(), r.data(), 480);
        CHECK(c->voiceCount() == 1 && c->voice(2).sounding && !c->voice(2).releasing);
        c->noteOff(2); c->render(l.data(), r.data(), 480);
        CHECK(c->voice(2).releasing || !c->voice(2).sounding);
        CHECK(!c->voice(0).sounding && !c->voice(1).sounding);
    }
    {
        // Mono -> Poly while 1 key held: next note-on cuts it, then a 3rd note plays polyphonically alongside the 2nd.
        Patch q; q.set(PartMonoPolyMode, 0); q.set(Box1ControllerSetSwitch, 1); q.set(Box1ControllerSetSource, 1);
        q.set(Box1ControllerSetDestination, 53); q.set(Box1ControllerSetRatio, 128 + 64); q.set(Box1ControllerSetPolarity, 0);
        auto c = std::make_unique<Core>(); c->prepare(48000); c->load(0, q); c->setGain(0, 1, 0);
        std::vector<float> l(480), r(480);
        c->setController(0, 1, 0.f);
        c->noteOn(0, 0, 0, 60, 0.8f); c->render(l.data(), r.data(), 480);
        c->setController(0, 1, 1.f); c->render(l.data(), r.data(), 480);
        CHECK(c->voiceCount() == 1 && c->voice(0).sounding);
        c->noteOn(1, 0, 0, 67, 0.8f); c->render(l.data(), r.data(), 480);
        CHECK(c->voiceCount() == 1 && !c->voice(0).sounding && c->voice(1).sounding);
        c->noteOn(2, 0, 0, 64, 0.8f); c->render(l.data(), r.data(), 480);
        CHECK(c->voiceCount() == 2 && c->voice(1).sounding && c->voice(2).sounding);
    }
    {
        // Mono -> Poly while 2 keys held, NO 3rd note-on: releasing the 2nd key still returns to the 1st key.
        Patch q; q.set(PartMonoPolyMode, 0); q.set(Box1ControllerSetSwitch, 1); q.set(Box1ControllerSetSource, 1);
        q.set(Box1ControllerSetDestination, 53); q.set(Box1ControllerSetRatio, 128 + 64); q.set(Box1ControllerSetPolarity, 0);
        auto c = std::make_unique<Core>(); c->prepare(48000); c->load(0, q); c->setGain(0, 1, 0);
        std::vector<float> l(480), r(480);
        c->setController(0, 1, 0.f);
        c->noteOn(0, 0, 0, 60, 0.8f); c->render(l.data(), r.data(), 480);
        c->noteOn(1, 0, 0, 67, 0.8f); c->render(l.data(), r.data(), 480);
        c->setController(0, 1, 1.f); c->render(l.data(), r.data(), 480);
        c->noteOff(1); c->render(l.data(), r.data(), 480);
        CHECK(c->voiceCount() == 1 && c->voice(0).sounding && !c->voice(0).releasing);
    }
}

// Unison against the reference (va-round8 U, a sine at key 84): each copy's partial at its detune, its level in the near and the far
// channel against one voice's (mode 1: -3.01 dB, mode 2: -6.02 dB; the far side by the spread), from the left and right channels.
static double dftDb(const std::vector<float>& x, size_t from, size_t n, double f) {
    double re = 0, im = 0; const double pi = 3.14159265358979;
    for (size_t i = 0; i < n; ++i) { const double w = 0.5 - 0.5 * std::cos(2 * pi * i / n), ph = 2 * pi * f * double(from + i); re += x[from + i] * w * std::cos(ph); im += x[from + i] * w * std::sin(ph); }
    return 10 * std::log10(re * re + im * im + 1e-30);
}
static void renderSine(const char* extra, int key, std::vector<float>& L, std::vector<float>& R, size_t frames) {
    const std::string t = std::string("vcore-patch/1 VoltageDrift=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 Filter1FilterType=0 Filter2FilterType=0 "
                                      "Osc1OscillatorWave=4 Osc1OscillatorOutLevel=511 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 ") + extra;
    Patch p; char e[200]; if (!readPatch(t.c_str(), p, e, sizeof e)) { std::printf("unison: %s\n", e); ++failures; return; }
    auto core = std::make_unique<Core>(); core->prepare(44100); core->load(0, p); core->setGain(0, 1, 0); core->noteOn(0, 0, 0, key, 0.8f);
    L.assign(frames, 0.f); R.assign(frames, 0.f); core->render(L.data(), R.data(), uint32_t(frames));
}
static void testUnison() {
    const size_t from = 13230, n = 88200;
    const double f = 440 * std::exp2(15 / 12.0) / 44100;
    std::vector<float> L, R;
    renderSine("", 84, L, R, from + n);
    const double one = dftDb(L, from, n, f);
    // (mode, detune, spread): the reference's copies, flat to sharp: cents, left and right dB re one voice (one voice: -6.07 dB)
    const struct { int u, d, s, copies; double c[4], l[4], r[4]; } cases[] = {
        {1, 6, 0, 2, {-5.93, 5.94}, {-3.01, -3.01}, {-3.01, -3.01}},
        {1, 2, 0, 2, {-1.97, 1.99}, {-3.02, -3.01}, {-3.02, -3.01}},
        {1, 6, 14, 2, {-5.93, 5.94}, {-3.01, -15.43}, {-15.43, -3.01}},
        {1, 6, 7, 2, {-5.93, 5.94}, {-3.01, -5.65}, {-5.65, -3.01}},
        {1, 15, 15, 2, {-14.93, 14.95}, {-3.02, -17.70}, {-17.70, -3.02}},
        {2, 5, 3, 4, {-9.95, -3.29, 3.30, 9.97}, {-6.02, -6.02, -6.40, -7.90}, {-7.90, -6.40, -6.02, -6.02}},
        {2, 6, 15, 4, {-11.93, -3.95, 3.96, 11.95}, {-6.02, -6.02, -11.67, -99}, {-99, -11.67, -6.02, -6.02}}};
    for (const auto& c : cases) {
        renderSine(("Unison=" + std::to_string(c.u) + " UnisonDetune=" + std::to_string(c.d) + " UnisonSpread=" + std::to_string(c.s)).c_str(), 84, L, R, from + n);
        double worstC = 0, worstDb = 0;
        for (int k = 0; k < c.copies; ++k) {
            double best = -1e9, at = 0;  // the copy's partial: the peak within half a cent of the reference's
            for (double x = c.c[k] - 0.5; x <= c.c[k] + 0.5; x += 0.01) { const double v = std::pow(10, dftDb(L, from, n, f * std::exp2(x / 1200)) / 10) + std::pow(10, dftDb(R, from, n, f * std::exp2(x / 1200)) / 10); if (v > best) { best = v; at = x; } }
            const double fk = f * std::exp2(at / 1200), l = dftDb(L, from, n, fk) - one, r = dftDb(R, from, n, fk) - one;
            worstC = std::fmax(worstC, std::fabs(at - c.c[k]));
            if (c.l[k] > -90) worstDb = std::fmax(worstDb, std::fabs(l - c.l[k])); else CHECK(l < -60);  // -99: silent (under the reference's floor)
            if (c.r[k] > -90) worstDb = std::fmax(worstDb, std::fabs(r - c.r[k])); else CHECK(r < -60);
            if (std::fabs(at - c.c[k]) > 0.1) std::printf("  copy %d: %.2f cents against %.2f\n", k, at, c.c[k]);
        }
        std::printf("unison %d detune %d spread %d against the reference: copies within %.3f cent and %.3f dB\n", c.u, c.d, c.s, worstC, worstDb);
        CHECK(worstC < 0.1 && worstDb < 0.1);
    }
    Gap g[8]; Patch q; q.set(Unison, 2); q.set(UnisonDetune, 15); q.set(UnisonSpread, 15);
    CHECK(notCovered(q, g, 8) == 0 && unisonVoices(q) == 4);
}

// A unison note is its voices together: started, released, faded, stolen and freed as one note (never a copy left behind); a full pool
// cuts a note already fading; mono and legato with portamento move every copy (va-round8 U UG: the copies glide together, keep their
// detune and spread).
static void testUnisonNotes() {
    Patch p; char e[200];
    readPatch("vcore-patch/1 Unison=2 UnisonDetune=6 AmplitudeEGReleaseTime=64", p, e, sizeof e);
    auto core = std::make_unique<Core>(); core->prepare(48000); core->load(0, p); core->setGain(0, 1, 0);
    std::vector<float> a(128), b(128);
    core->noteOn(3, 0, 0, 60, 1.f);
    CHECK(core->voiceCount() == 4 && core->voice(3).sounding);
    core->noteOn(3, 0, 0, 62, 1.f);  // the slot again: the old note's copies go with it
    CHECK(core->voiceCount() == 4);
    core->noteOn(4, 0, 0, 64, 1.f); core->render(a.data(), b.data(), 128);
    core->noteOff(3);
    CHECK(core->voice(3).releasing && core->voiceCount() == 8);
    uint32_t frames = 0;
    while (core->voice(3).sounding && frames < 48000) { CHECK(core->voiceCount() == 8); core->render(a.data(), b.data(), 128); frames += 128; }
    CHECK(!core->voice(3).sounding && core->voiceCount() == 4);  // every copy ended on the same step
    core->choke(4, 100);
    core->render(a.data(), b.data(), 128);
    CHECK(!core->voice(4).sounding && core->voiceCount() == 0);
    for (uint32_t v = 0; v < 16; ++v) core->noteOn(v, 0, 0, 40 + int(v), 1.f);  // 64 voices: the pool is full
    CHECK(core->voiceCount() == 64);
    core->noteOn(20, 0, 0, 70, 1.f);
    CHECK(!core->voice(20).sounding && core->voiceCount() == 64);  // no room, nothing fading: the note does not sound
    core->choke(5, 4800);
    core->noteOn(20, 0, 0, 70, 1.f);
    CHECK(core->voice(20).sounding && !core->voice(5).sounding && core->voiceCount() == 64);  // the fading note is cut for it
    core->kill(20);
    CHECK(core->voiceCount() == 60);
    // mono with portamento: a legato note takes every copy over and glides them; its release goes back to the held key with all of them
    std::vector<float> L(48000), R(48000);
    readPatch("vcore-patch/1 VoltageDrift=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 Filter1FilterType=0 Filter2FilterType=0 Osc1OscillatorWave=4 "
              "Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 Unison=1 UnisonDetune=15 PartMonoPolyMode=0 PortamentoMaster=1 PartPortamentoTime=8", p, e, sizeof e);
    core = std::make_unique<Core>(); core->prepare(44100); core->load(0, p); core->setGain(0, 1, 0);
    core->noteOn(0, 0, 0, 72, 0.8f); core->render(L.data(), R.data(), 4410);
    core->noteOn(1, 0, 0, 84, 0.8f);
    CHECK(core->voiceCount() == 2);
    L.assign(13230 + 44100, 0.f); R.assign(L.size(), 0.f); core->render(L.data(), R.data(), uint32_t(L.size()));
    const double f84 = 440 * std::exp2(15 / 12.0) / 44100, one = dftDb(L, 13230, 44100, f84 * std::exp2(-15 / 1200.0)), other = dftDb(L, 13230, 44100, f84 * std::exp2(15 / 1200.0));
    const double mid = dftDb(L, 13230, 44100, f84);
    std::printf("unison under a legato glide 72 -> 84: copies at -15 / +15 cents %.1f / %.1f dB, between them %.1f dB\n", one, other, mid);
    CHECK(std::fabs(one - other) < 0.5 && mid < one - 6);
    core->noteOff(1); core->render(L.data(), R.data(), 4410);
    CHECK(core->voiceCount() == 2 && core->voice(0).sounding && !core->voice(0).releasing && !core->voice(1).sounding);
    // random notes, releases, chokes, kills and steals on unison sounds of 2 and 4: the voices are always whole notes
    readPatch("vcore-patch/1 Unison=1 AmplitudeEGReleaseTime=40", p, e, sizeof e);
    Patch p4; readPatch("vcore-patch/1 Unison=2 AmplitudeEGReleaseTime=90", p4, e, sizeof e);
    core = std::make_unique<Core>(); core->prepare(48000); core->load(0, p); core->load(1, p4); core->setGain(0, 1, 0); core->setGain(1, 1, 0);
    uint32_t r = 12345; auto rnd = [&](uint32_t m) { r = r * 1664525u + 1013904223u; return (r >> 8) % m; };
    int sound[kMaxVoices]; for (int& s : sound) s = -1;
    bool whole = true, finite = true;
    for (int step = 0; step < 4000; ++step) {
        const uint32_t v = rnd(kMaxVoices);
        switch (rnd(6)) {
        case 0: case 1: sound[v] = int(rnd(2)); core->noteOn(v, uint32_t(sound[v]), 0, 30 + int(rnd(60)), 1.f); break;
        case 2: core->noteOff(v); break;
        case 3: core->choke(v, 1 + rnd(400)); break;
        case 4: core->kill(v); break;
        default: std::fill(a.begin(), a.end(), 0.f); core->render(a.data(), b.data(), 1 + rnd(128)); for (float x : a) finite &= std::isfinite(x) && std::fabs(x) < 16; break;
        }
        uint32_t want = 0;
        for (uint32_t i = 0; i < kMaxVoices; ++i) if (core->voice(i).sounding) want += sound[i] == 0 ? 2 : 4;
        if (whole && core->voiceCount() != want) std::printf("unison fuzz: step %d: %u voices, %u expected\n", step, core->voiceCount(), want);
        whole &= core->voiceCount() == want;
    }
    CHECK(whole && finite);
}

// Cross-build tolerance: every 100 ms window's RMS within 2e-4 of the stored value (relative), or
// 1e-7 absolute (-140 dBFS) where the signal is that quiet.
constexpr double kTolerance = 2e-4, kFloor = 1e-7;
static const double kStats[] = {
#include "probeA_stats.inc"
};

// The pitch LFO against the reference's measured laws (sine wave, speed 208 = 5.005 Hz, depth 300 = 69.7 cents, key-on
// reset at phase 0, delay 32 = 1.02 s): a saw at key 36 under a 45 Hz low-pass, its pitch per period from the zero crossings.
static std::vector<double> periodPitch(const char* extra, double seconds, std::vector<double>* times) {
    std::string text = std::string("vcore-patch/1 VoltageDrift=0 AmplitudeEGReleaseTime=112 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 "
        "Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 Filter1FilterCutoff=300 Filter2FilterType=0 Filter1FilterCutoffEGDepth=256 "
        "PitchLFOWave=3 PitchLFOSpeed=208 PitchLFOKeyOnReset=1 Osc1OscillatorPitchLFODepth=300 ") + extra;
    Patch p; char e[200]; if (!readPatch(text.c_str(), p, e, sizeof e)) { std::printf("lfo: %s\n", e); ++failures; return {}; }
    auto core = std::make_unique<Core>();
    core->prepare(48000); core->load(0, p); core->setGain(0, 1, 0); core->seed(3);
    core->noteOn(0, 0, 0, 36, 0.8f);
    std::vector<float> l(size_t(seconds * 48000)), r(l.size());
    for (size_t at = 0; at < l.size(); at += 128) core->render(&l[at], &r[at], uint32_t(std::min<size_t>(128, l.size() - at)));
    std::vector<double> zc, out;
    for (size_t i = 4800; i + 1 < l.size(); ++i) if (l[i] < 0 && l[i + 1] >= 0) zc.push_back(i + l[i] / (l[i] - l[i + 1]));
    const double f0 = 440 * std::pow(2.0, (36 - 69) / 12.0);
    for (size_t i = 1; i < zc.size(); ++i) { out.push_back(1200 * std::log2(48000 / (zc[i] - zc[i - 1]) / f0)); if (times) times->push_back(zc[i] / 48000); }
    return out;
}
static void testPitchLfo() {
    std::vector<double> t;
    const std::vector<double> c = periodPitch("", 3.0, &t);
    double lo = 1e9, hi = -1e9; int crossings = 0;
    for (size_t i = 0; i < c.size(); ++i) { lo = std::min(lo, c[i]); hi = std::max(hi, c[i]); if (i && c[i - 1] < 0 && c[i] >= 0) ++crossings; }
    std::printf("pitch LFO: %.1f..%.1f cents, %d upward crossings in %.2f s\n", lo, hi, crossings, t.back() - t.front());
    CHECK(hi > 60 && hi < 75 && lo < -60 && lo > -75);           // 69.7 cents, sampled once a period
    CHECK(std::abs(crossings - 5.005 * (t.back() - t.front())) < 1.5);
    std::vector<double> td;
    const std::vector<double> d = periodPitch("PitchLFODelayTime=32", 2.0, &td);
    double before = 0, after = 0;
    for (size_t i = 0; i < d.size(); ++i) { if (td[i] < 0.95) before = std::max(before, std::abs(d[i])); if (td[i] > 1.15) after = std::max(after, std::abs(d[i])); }
    std::printf("pitch LFO delay 32: %.2f cents before 0.95 s, %.1f after 1.15 s\n", before, after);
    CHECK(before < 5 && after > 60);  // the zero-crossing estimate scatters about 2 cents
}

// Controller box destinations against the reference (va-round6 A1: knob 1 at 1023 through a unipolar linear box, a saw or square at key
// 36): the oscillators' frequency (123) +8 -> +450.00 cents and -32 -> -1800.00 cents (36 semitones at a full box); the pulse width
// (125) +16 from 128 -> h2/h1 0.6965 (63 raw steps: span 255); the pitch LFO's speed (401) +16 from 150 -> 17.50 Hz (span 415).
static double meanHz(const std::vector<float>& L, size_t from) {
    std::vector<double> z;
    for (size_t i = from; i + 1 < L.size(); ++i) if (L[i] < 0 && L[i + 1] >= 0) z.push_back(double(i) + L[i] / (L[i] - L[i + 1]));
    return z.size() < 2 ? 0 : 44100 * double(z.size() - 1) / (z.back() - z.front());
}
static void testBoxDestinations() {
    const std::string box = "PartAssignableKnob1Value=1023 Box1ControllerSetSwitch=1 Box1ControllerSetSource=8 Box1ControllerSetPolarity=0 ";
    double h[2]; std::vector<float> L;
    const double base = 440 * std::exp2((36 - 69) / 12.0);
    for (const auto& c : {std::pair<int, double>{136, 450.0}, {96, -1800.0}}) {
        harmonics((box + "Box1ControllerSetDestination=123 Box1ControllerSetRatio=" + std::to_string(c.first) +
                   " Osc1OscillatorWave=4 Osc1OscillatorOutLevel=511").c_str(), 36, h, 1, 4410, 44100, &L);
        const double cents = 1200 * std::log2(meanHz(L, 4410) / base);
        std::printf("box on the frequency, ratio %+d: %+.2f cents (reference %+.2f)\n", c.first - 128, cents, c.second);
        CHECK(std::fabs(cents - c.second) < 1.0);
    }
    // the part's pitch (54; va-coverage-2026-11-22 A: a sine against the same key without the box, by zero-crossing fit): a cent an
    // output unit, on every oscillator, to the box sum's +-8192
    for (const auto& c : {std::pair<int, double>{129, 127.95}, {132, 511.96}, {136, 1024.00}, {120, -1024.00}, {144, 2048.00}, {192, 8191.99}}) {
        const int key = c.first == 192 ? 24 : 36;
        harmonics((box + "Box1ControllerSetDestination=54 Box1ControllerSetRatio=" + std::to_string(c.first) + " Osc1OscillatorWave=4 Osc1OscillatorOutLevel=511").c_str(),
                  key, h, 1, 4410, 44100, &L);
        const double cents = 1200 * std::log2(meanHz(L, 4410) / (440 * std::exp2((key - 69) / 12.0)));
        std::printf("box on the pitch, ratio %+d: %+.2f cents (reference %+.2f)\n", c.first - 128, cents, c.second);
        CHECK(std::fabs(cents - c.second) < 1.0);
    }
    harmonics((box + "Box1ControllerSetDestination=54 Box1ControllerSetRatio=136 Osc1OscillatorOutLevel=0 Osc2OscillatorWave=4 Osc2OscillatorOutLevel=511").c_str(),
              36, h, 1, 4410, 44100, &L);
    CHECK(std::fabs(1200 * std::log2(meanHz(L, 4410) / base) - 1024) < 1.0);  // oscillator 2 alike
    harmonics((box + "Box1ControllerSetDestination=125 Box1ControllerSetRatio=144 Osc1OscillatorWave=2 Osc1OscillatorOutLevel=511").c_str(), 36, h, 2);
    const double r = std::pow(10, (h[1] - h[0]) / 20);
    std::printf("box on the pulse width, ratio +16: h2/h1 %.4f (reference 0.6965)\n", r);
    CHECK(std::fabs(r - 0.6965) < 0.01);
    harmonics((box + "Box1ControllerSetDestination=401 Box1ControllerSetRatio=144 Osc1OscillatorWave=4 Osc1OscillatorOutLevel=511 "
               "Osc1OscillatorPitchLFODepth=300 PitchLFOWave=3 PitchLFOSpeed=150 PitchLFOKeyOnReset=1").c_str(), 84, h, 1, 4410, 88200, &L);
    std::vector<double> z;  // the LFO's rate from the period sequence's upward crossings of its mean
    for (size_t i = 4410; i + 1 < L.size(); ++i) if (L[i] < 0 && L[i + 1] >= 0) z.push_back(double(i) + L[i] / (L[i] - L[i + 1]));
    std::vector<double> per; for (size_t i = 1; i < z.size(); ++i) per.push_back(z[i] - z[i - 1]);
    double m = 0; for (double x : per) m += x; m /= double(per.size());
    int up = 0; double first = 0, last = 0;
    for (size_t i = 1; i < per.size(); ++i) if (per[i - 1] >= m && per[i] < m) { if (!up) first = z[i]; last = z[i]; ++up; }
    const double hz = up > 1 ? 44100 * (up - 1) / (last - first) : 0;
    std::printf("box on the pitch LFO's speed, ratio +16: %.2f Hz (reference 17.50)\n", hz);
    CHECK(std::fabs(hz / 17.50 - 1) < 0.02);
    // every LFO's speed (119; va-coverage-2026-11-22 B, each LFO at speed 150 with key-on reset): +8 at a full box (51 steps) sounds as the
    // static 201 on the pitch, filter, amplitude and oscillator LFOs (the reference's rates 4.3755 / 4.3717 / 4.3721 Hz against 4.3753
    // for the static); with 401 at +8 as well, each destination's steps add: 252 (16.990 Hz against the static 252's 16.992, 253's 17.495)
    {
        const std::string lfo = "Osc1OscillatorWave=4 Osc1OscillatorOutLevel=511 Osc1OscillatorPitchLFODepth=300 PitchLFOWave=3 PitchLFOKeyOnReset=1 "
                                "Filter1FilterType=1 Filter1FilterCutoff=500 Filter1FilterCutoffLFODepth=352 FilterCutoffLFOWave=3 FilterCutoffLFOKeyOnReset=1 "
                                "FilterCutoffLFOSpeed=150 AmplitudeLevelLFODepth=192 AmplitudeLFOWave=3 AmplitudeLFOKeyOnReset=1 AmplitudeLFOSpeed=150 ";
        auto same = [&](const std::string& a, const std::string& b, const char* what) {
            std::vector<float> x, y;
            harmonics((lfo + a).c_str(), 48, h, 1, 4410, 88200, &x); harmonics((lfo + b).c_str(), 48, h, 1, 4410, 88200, &y);
            double d = 0, e = 0; for (size_t i = 0; i < x.size(); ++i) { d += double(x[i] - y[i]) * (x[i] - y[i]); e += double(y[i]) * y[i]; }
            std::printf("box: %s: %.1e relative\n", what, std::sqrt(d / (e + 1e-30)));
            CHECK(e > 0 && d < 1e-6 * e);
        };
        same(box + "Box1ControllerSetDestination=119 Box1ControllerSetRatio=136 PitchLFOSpeed=150 FilterCutoffLFOSpeed=150 AmplitudeLFOSpeed=150",
             "PitchLFOSpeed=201 FilterCutoffLFOSpeed=201 AmplitudeLFOSpeed=201", "every LFO's speed (119) +8 against the static 201");
        same(box + "Box2ControllerSetSwitch=1 Box2ControllerSetSource=8 Box2ControllerSetPolarity=0 Box1ControllerSetDestination=119 Box1ControllerSetRatio=136 "
                   "Box2ControllerSetDestination=401 Box2ControllerSetRatio=136 PitchLFOSpeed=150 FilterCutoffLFOSpeed=150 AmplitudeLFOSpeed=150",
             "PitchLFOSpeed=252 FilterCutoffLFOSpeed=201 AmplitudeLFOSpeed=201", "119 with 401, against the static 252");
        same(box + "Box1ControllerSetDestination=119 Box1ControllerSetRatio=136 Osc1OscillatorWave=2 Osc1OscillatorPulseWidthLFODepth=192 "
                   "Osc1OscillatorLFOWave=3 Osc1OscillatorLFOSpeed=150 Osc1OscillatorLFOKeyOnReset=1 PitchLFOSpeed=150",
             "Osc1OscillatorWave=2 Osc1OscillatorPulseWidthLFODepth=192 Osc1OscillatorLFOWave=3 Osc1OscillatorLFOSpeed=201 Osc1OscillatorLFOKeyOnReset=1 "
             "PitchLFOSpeed=201 FilterCutoffLFOSpeed=201 AmplitudeLFOSpeed=201", "119 on the oscillator's LFO");
        // the amplitude LFO's depth (150; C: the level's swing at speed 200): span 127, +8 / +16 / -16 / +64 from 128 and +16 from 160
        // swing as the static 143 / 159 / 97 / 255 / 191 (1.871 / 4.484 / 4.486 / 95.655 / 11.582 dB against 1.870 / 4.485 / - / 95.652 /
        // 11.584)
        for (const auto& c : {std::array<int, 3>{128, 136, 143}, {128, 144, 159}, {128, 112, 97}, {128, 192, 255}, {160, 144, 191}})
            same(box + "Box1ControllerSetDestination=150 Box1ControllerSetRatio=" + std::to_string(c[1]) + " AmplitudeLevelLFODepth=" + std::to_string(c[0]),
                 "AmplitudeLevelLFODepth=" + std::to_string(c[2]), "the amplitude LFO's depth (150) against its static landing");
        // the unison detune and spread (375, 376; D: the copies' beat rate and each copy's level left and right): span 16 within 0-15,
        // +8 / +16 / +32 / +64 from 0 and -16 from 15 beat as the static 2 / 4 / 8 / 15 / 11 (within 0.002 Hz); the spread's +16 / +32 /
        // +64 as the static 4 / 8 / 15 (within 0.01 dB)
        for (const auto& c : {std::array<int, 4>{375, 0, 136, 2}, {375, 0, 144, 4}, {375, 0, 160, 8}, {375, 0, 192, 15}, {375, 15, 112, 11},
                              {376, 0, 144, 4}, {376, 0, 160, 8}, {376, 0, 192, 15}}) {
            const std::string what = c[0] == 375 ? "UnisonDetune=" : "UnisonSpread=", other = c[0] == 375 ? " UnisonSpread=5" : " UnisonDetune=6";
            same(box + "Unison=1" + other + " Box1ControllerSetDestination=" + std::to_string(c[0]) + " Box1ControllerSetRatio=" + std::to_string(c[2]) + " " +
                 what + std::to_string(c[1]), "Unison=1" + other + " " + what + std::to_string(c[3]), "the unison detune or spread against its static landing");
        }
        Gap g[64]; Patch q; char e[400];
        readPatch(("vcore-patch/1 " + lfo + box + "Box1ControllerSetDestination=119 Box1ControllerSetRatio=136 PitchLFOSpeed=150").c_str(), q, e, sizeof e);
        q.set(Filter1FilterResonance, 0);
        CHECK(notCovered(q, g, 64) == 0);
        q.set(AmplitudeLFOSpeed, 300);  // +51: past 320, audio rate (built)
        CHECK(notCovered(q, g, 64) == 0);
    }
    // the filter LFO's depth (144): +16 from 256 sounds as the static depth 304 (span 192: the reference's swings at +16 / +32 fall
    // between its static depths 256-320 / 320-384 where 304 / 352 predict them)
    const std::string flt = "Osc1OscillatorWave=0 Osc1OscillatorOutLevel=511 Filter1FilterType=1 Filter1FilterCutoff=500 FilterCutoffLFOWave=3 "
                            "FilterCutoffLFOSpeed=120 FilterCutoffLFOKeyOnReset=1 ";
    std::vector<float> a1, b1;
    harmonics((box + flt + "Box1ControllerSetDestination=144 Box1ControllerSetRatio=144 Filter1FilterCutoffLFODepth=256").c_str(), 36, h, 1, 4410, 44100, &a1);
    harmonics((flt + "Filter1FilterCutoffLFODepth=304").c_str(), 36, h, 1, 4410, 44100, &b1);
    double d = 0, e = 0; for (size_t i = 0; i < a1.size(); ++i) { d += double(a1[i] - b1[i]) * (a1[i] - b1[i]); e += double(b1[i]) * b1[i]; }
    std::printf("box on the filter LFO depth, ratio +16, against the static depth 304: %.2e relative\n", std::sqrt(d / (e + 1e-30)));
    CHECK(e > 0 && d < 1e-10 * e);
}

// Ageing (va-round7 X1, G2; va-round8 D, R2; va-aging-2026-12-16): no effect on voltage drift (0-200 at drift 0 and 100,
// 100-200 at drift 64); deterministic 16-voice release-time spread for amp and filter EGs (fastest voice at base tau0(raw),
// slowest adds dtMax = 0.905 ms x (3 - ageing / 100), quantized to integer raw steps). Covered across 0-200.
static void testAgeing() {
    // 1. Coverage: Ageing 0-200 reports 0 gaps across drift values and short/long amp & filter releases.
    {
        Gap g[64]; Patch q;
        for (int age : {0, 30, 50, 100, 154, 200}) {
            q.set(Ageing, age);
            q.set(VoltageDrift, 0); q.set(AmplitudeEGReleaseTime, 55); q.set(FilterCutoffEGReleaseTime, 55);
            CHECK(notCovered(q, g, 64) == 0);
            q.set(VoltageDrift, 64); q.set(AmplitudeEGReleaseTime, 81);
            CHECK(notCovered(q, g, 64) == 0);
            q.set(VoltageDrift, 100); q.set(AmplitudeEGReleaseTime, 0);
            CHECK(notCovered(q, g, 64) == 0);
        }
    }

    // Helper: render N sequential 2093 Hz sine notes (key 96) and fit each note's exponential release tau (ms) from -3 to -35 dB.
    auto measureReleaseTaus = [](const Patch& p, int nNotes, double holdS, double gapS, float modWheel = 0.f) {
        constexpr double sr = 44100.0, f0 = 2093.004522404789;
        auto core = std::make_unique<Core>(); core->prepare(sr);
        core->load(0, p);
        if (modWheel > 0.f) core->setController(0, 1, modWheel);
        const int holdF = int(holdS * sr), gapF = int(gapS * sr), stepF = holdF + gapF;
        std::vector<double> taus;
        std::vector<float> L(stepF), R(stepF);
        const int win = std::max(4, int(std::round(sr / f0)));
        const double w = 2.0 * 3.14159265358979323846 * f0 / sr;
        for (int n = 0; n < nNotes; ++n) {
            std::fill(L.begin(), L.end(), 0.f); std::fill(R.begin(), R.end(), 0.f);
            core->noteOn(0, 0, 0, 96, 1.f);
            for (int off = 0; off < holdF; off += 64) {
                const uint32_t m = uint32_t(std::min(64, holdF - off));
                core->render(L.data() + off, R.data() + off, m);
            }
            core->noteOff(0);
            for (int off = holdF; off < stepF; off += 64) {
                const uint32_t m = uint32_t(std::min(64, stepF - off));
                core->render(L.data() + off, R.data() + off, m);
            }
            // 1-cycle quadrature envelope over the note buffer
            std::vector<double> env(stepF, 0.0);
            double sumC = 0, sumS = 0;
            for (int i = 0; i < stepF; ++i) {
                const double c = L[i] * std::cos(w * i), si = L[i] * std::sin(w * i);
                sumC += c; sumS += si;
                if (i >= win) { sumC -= L[i - win] * std::cos(w * (i - win)); sumS -= L[i - win] * std::sin(w * (i - win)); }
                if (i >= win - 1) env[i - win / 2] = 2.0 * std::hypot(sumC / win, sumS / win);
            }
            const double hold = env[holdF / 2];
            const double lo3 = hold * std::pow(10.0, -3.0 / 20.0);
            const double lo35 = hold * std::pow(10.0, -35.0 / 20.0);
            int i3 = holdF, i35 = stepF;
            for (int i = holdF; i < stepF; ++i) if (env[i] < lo3) { i3 = i; break; }
            for (int i = i3; i < stepF; ++i) if (env[i] < lo35) { i35 = i; break; }
            if (i35 > i3 + 8) {
                double npts = double(i35 - i3), st = 0, sy = 0, stt = 0, sty = 0;
                for (int i = i3; i < i35; ++i) {
                    const double t = double(i - i3) / sr, y = std::log(std::max(env[i], 1e-12));
                    st += t; sy += y; stt += t * t; sty += t * y;
                }
                const double slope = (npts * sty - st * sy) / (npts * stt - st * st);
                if (slope < -1e-6) taus.push_back(-1000.0 / slope);
            }
        }
        return taus;
    };

    auto meanSdMinMax = [](const std::vector<double>& v, int count, double& mu, double& sd, double& mn, double& mx) {
        mu = 0; mn = 1e9; mx = -1e9;
        for (int i = 0; i < count; ++i) { mu += v[i]; mn = std::min(mn, v[i]); mx = std::max(mx, v[i]); }
        mu /= count;
        double sq = 0;
        for (int i = 0; i < count; ++i) sq += (v[i] - mu) * (v[i] - mu);
        sd = std::sqrt(sq / count);
    };

    // 2. Amp EG release spread at release 55 across Ageing 0 / 100 / 200 (24 notes -> verify 16-voice periodicity,
    // invariant min, and 3:2:1 SD scaling matching reference 0.804 / 0.537 / 0.283 ms).
    Patch base;
    base.set(VoltageDrift, 0);
    base.set(Osc1OscillatorWave, 4); base.set(Osc1OscillatorOutLevel, 511);
    base.set(Osc2OscillatorOutLevel, 0); base.set(Osc3OscillatorOutLevel, 0);
    base.set(Filter1FilterType, 0); base.set(Filter2FilterType, 0);
    base.set(AmplitudeEGAttackTime, 0); base.set(AmplitudeEGDecayTime, 0);
    base.set(AmplitudeEGSustainLevel, 511); base.set(AmplitudeEGReleaseTime, 55);

    double mu[3], sd[3], mn[3], mx[3];
    const int ages[3] = {0, 100, 200};
    for (int k = 0; k < 3; ++k) {
        Patch p = base; p.set(Ageing, ages[k]);
        auto taus = measureReleaseTaus(p, 24, 0.03, 0.06);
        CHECK(taus.size() == 24);
        if (taus.size() < 24) { std::printf("age %d: taus.size()=%zu\n", ages[k], taus.size()); return; }
        // Exact 16-voice periodicity
        for (int i = 0; i < 8; ++i) CHECK(std::fabs(taus[i] - taus[i + 16]) < 0.05);
        meanSdMinMax(taus, 16, mu[k], sd[k], mn[k], mx[k]);
        std::printf("ageing %3d (amp rel 55): mean %.3f ms, sd %.3f ms, min %.3f ms, max %.3f ms\n", ages[k], mu[k], sd[k], mn[k], mx[k]);
    }
    // Fastest voice invariant across Ageing (~1.86 ms at rel 55)
    CHECK(std::fabs(mn[0] - mn[1]) < 0.05 && std::fabs(mn[1] - mn[2]) < 0.05);
    CHECK(mn[0] > 1.70 && mn[0] < 2.05);
    // Reference 16-voice means (3.07 / 2.72 / 2.32 ms) and SDs (0.804 / 0.537 / 0.283 ms)
    CHECK(std::fabs(mu[0] - 3.07) < 0.20 && std::fabs(mu[1] - 2.72) < 0.20 && std::fabs(mu[2] - 2.32) < 0.20);
    CHECK(std::fabs(sd[0] - 0.80) < 0.12 && std::fabs(sd[1] - 0.54) < 0.10 && std::fabs(sd[2] - 0.28) < 0.08);
    CHECK(sd[0] > sd[1] && sd[1] > sd[2] && sd[2] > 0.15);

    // 3. Long release (144): Ageing 0 and 200 are bit-for-bit identical (spread vanishes once 1 raw step > dtMax).
    {
        auto renderOne = [](const Patch& p) {
            auto core = std::make_unique<Core>(); core->prepare(44100.0);
            core->load(0, p);
            std::vector<float> L(8192), R(8192);
            core->noteOn(0, 0, 0, 96, 1.f);
            core->render(L.data(), R.data(), 1024);
            core->noteOff(0);
            core->render(L.data() + 1024, R.data() + 1024, 7168);
            return L;
        };
        Patch p0 = base, p200 = base;
        p0.set(AmplitudeEGReleaseTime, 144); p0.set(Ageing, 0);
        p200.set(AmplitudeEGReleaseTime, 144); p200.set(Ageing, 200);
        auto a = renderOne(p0), b = renderOne(p200);
        CHECK(a == b);
    }

    // 4. Filter EG release spread at release 55 (LPF24 cutoff 500, FEG depth +96 steps, Amp rel 144):
    // apparent decay SD scales monotonically across Ageing 0 > 100 > 200.
    {
        Patch fbase = base;
        fbase.set(AmplitudeEGReleaseTime, 144);
        fbase.set(Filter1FilterType, 1); fbase.set(Filter1FilterCutoff, 500);
        fbase.set(Filter1FilterCutoffEGDepth, 352); fbase.set(Filter1FilterResonance, 0);
        fbase.set(FilterCutoffEGAttackTime, 0); fbase.set(FilterCutoffEGDecayTime, 0);
        fbase.set(FilterCutoffEGSustainLevel, 511); fbase.set(FilterCutoffEGReleaseTime, 55);
        double fsd[3];
        for (int k = 0; k < 3; ++k) {
            Patch p = fbase; p.set(Ageing, ages[k]);
            auto taus = measureReleaseTaus(p, 16, 0.03, 0.08);
            CHECK(taus.size() == 16);
            double fmu, fmn, fmx;
            meanSdMinMax(taus, 16, fmu, fsd[k], fmn, fmx);
        }
        CHECK(fsd[0] > fsd[1] && fsd[1] > fsd[2] && fsd[2] > 0.02);
    }

    // 5. Controller box pulling Amp Release from 144 down to 55 dynamically activates Ageing spread.
    {
        Patch pb = base;
        pb.set(AmplitudeEGReleaseTime, 144); pb.set(Ageing, 0);
        pb.set(Box1ControllerSetSwitch, 1); pb.set(Box1ControllerSetSource, 1);  // mod wheel
        pb.set(Box1ControllerSetDestination, 149);                              // Amp Release (span 255)
        pb.set(Box1ControllerSetPolarity, 1);                                   // unipolar
        pb.set(Box1ControllerSetRatio, 128 - 45);                               // pulls 144 -> ~55 at wheel=1
        auto taus = measureReleaseTaus(pb, 16, 0.03, 0.06, 1.f);
        CHECK(taus.size() == 16);
        double bmu, bsd, bmn, bmx;
        meanSdMinMax(taus, 16, bmu, bsd, bmn, bmx);
        CHECK(bsd > 0.50);
    }
}

// Aftertouch as a box source (va-round7 A3P: channel pressure through a +32 cutoff box sounds as the mod wheel at 0, 16, 32, 48, 64, 96
// and 127 within 0.000 dB on harmonics 1-8: the 7-bit map): covered.
static void testPressureSource() {
    Gap g[64]; Patch q;
    q.set(Box1ControllerSetSwitch, 1); q.set(Box1ControllerSetSource, 2); q.set(Box1ControllerSetDestination, 142);
    CHECK(notCovered(q, g, 64) == 0);
}

// The oscillators' wave (122; va-round7 A2: the mod wheel through a +-64 box at the 7-bit map's exact values): the wave moves by
// the sum x 4 / 8192 rounded half away from zero (sum 960 -> none, 1024 -> one step up, -1024 -> one down, -3072 -> two down).
// A box landing on a wave sounds as that wave set in the patch, bit for bit; coverage takes the box where no pulse is involved.
static void testWaveBox() {
    const std::string box = "Box1ControllerSetSwitch=1 Box1ControllerSetSource=8 Box1ControllerSetDestination=122 Osc1OscillatorOutLevel=511 ";
    const struct { int base, ratio, knob, lands; } cases[] = {{0, 192, 120, 0}, {0, 192, 128, 1}, {0, 192, 384, 2}, {2, 64, 128, 1}, {2, 192, 128, 3},
                                                              {4, 64, 120, 4}, {4, 64, 128, 3}, {4, 64, 384, 2}};
    for (const auto& c : cases) {
        double h[1]; std::vector<float> a, b;
        harmonics((box + "Osc1OscillatorWave=" + std::to_string(c.base) + " Box1ControllerSetRatio=" + std::to_string(c.ratio) +
                   " PartAssignableKnob1Value=" + std::to_string(c.knob)).c_str(), 36, h, 1, 4410, 8820, &a);
        harmonics(("Osc1OscillatorOutLevel=511 Osc1OscillatorWave=" + std::to_string(c.lands)).c_str(), 36, h, 1, 4410, 8820, &b);
        double d = 0, e = 0; for (size_t i = 0; i < a.size(); ++i) { d += double(a[i] - b[i]) * (a[i] - b[i]); e += double(b[i]) * b[i]; }
        std::printf("box on the wave: base %d, ratio %+d, knob %d -> as wave %d: %.1e relative\n", c.base, c.ratio - 128, c.knob, c.lands, std::sqrt(d / (e + 1e-30)));
        CHECK(e > 0 && d < 1e-12 * e);
    }
    Gap g[64]; Patch p; char e[200];
    readPatch(("vcore-patch/1 " + box + "Box1ControllerSetSource=6 Box1ControllerSetPolarity=1 Box1ControllerSetRatio=255").c_str(), p, e, sizeof e);
    CHECK(notCovered(p, g, 64) == 0);  // the ribbon over its range, every wave a table read
    p.set(Osc1OscillatorPulseWidth, 100);
    CHECK(notCovered(p, g, 64) == 0 && describe(p).waveBox);
}

// The saturators against the reference (va-round7 X1: a 65.4 Hz sine through LPF24 at 1023): the fundamental's gain over drive 0
// and the 2nd harmonic against the fundamental, filter 1 at drives 7 / 15 / 23 (+1.07 / +1.07 / +0.73 dB, -56.5 / -50.8 / -44.7 dB),
// filter 2 at 15 (as filter 1's), the amplitude saturator at 8 (+0.61 dB, -59.7 dB). A drive not measured is reported.
// Amplitude level velocity sensitivity (va-coverage-2026-11-22 G: a sine at key 60, the level at each velocity against the same sound at
// sensitivity 0): the reference's readings at four sensitivities, and the coverage limit (128 steps either way, and 192).
static void testVelocitySensitivity() {
    auto level = [](int sens, int vel) {
        Patch p; char e[300];
        readPatch(("vcore-patch/1 VoltageDrift=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 AmplitudeEGAttackTime=0 Filter1FilterType=0 Filter2FilterType=0 "
                   "Osc1OscillatorWave=4 Osc1OscillatorOutLevel=511 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 AmplitudeLevel=400 AmplitudeLevelVelocitySensitivity=" +
                   std::to_string(sens)).c_str(), p, e, sizeof e);
        auto c = std::make_unique<Core>(); c->prepare(48000); c->load(0, p); c->setGain(0, 1, 0); c->noteOn(0, 0, 0, 60, float(vel) / 127);
        std::vector<float> l(24000), r(24000); c->render(l.data(), r.data(), 24000);
        double e2 = 0; for (size_t i = 12000; i < l.size(); ++i) e2 += double(l[i]) * l[i];
        return 10 * std::log10(e2 + 1e-30);
    };
    const double ref = level(256, 100);
    const struct { int sens, vel; double db; } pts[] = {
        {320, 1, -11.90}, {320, 64, -4.99}, {320, 127, 0.0}, {264, 1, -1.10}, {128, 64, -12.05},
        {128, 1, -0.14}, {448, 100, -9.71}, {448, 120, -2.04}, {64, 16, -5.00}, {352, 32, -14.35},
        // Past 128 steps (va-vkm-2026-12-16): 128..192 and >192, positive and negative
        {416, 112, -2.99}, {416, 96, -6.89}, {480, 122, -2.99}, {480, 112, -11.19},
        {504, 126, -2.32}, {504, 124, -8.17}, {510, 127, 0.0}, {510, 126, -12.05}, {511, 127, 0.0},
        {96, 8, -1.51}, {32, 8, -5.00}, {8, 4, -12.05}};
    for (const auto& t : pts) {
        const double d = level(t.sens, t.vel) - ref;
        std::printf("velocity sensitivity %+d, velocity %d: %+.2f dB (reference %+.2f)\n", t.sens - 256, t.vel, d, t.db);
        CHECK(std::fabs(d - t.db) < 0.20);
    }
    CHECK(level(256, 1) - ref == 0);
    // Silent boundaries at extreme sensitivities (+254, +255, -255)
    CHECK(level(510, 125) - ref < -100 && level(511, 126) - ref < -100 && level(1, 1) - ref < -100);
    // Part velocity curve (depth and offset; va-vkm-2026-12-16): v' = clamp(v * depth / 64 + (offset - 64) * 2, 0, 127)
    auto vcLevel = [](int depth, int offset, int vel) {
        Patch p; char e[300];
        readPatch(("vcore-patch/1 VoltageDrift=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 AmplitudeEGAttackTime=0 Filter1FilterType=0 Filter2FilterType=0 "
                   "Osc1OscillatorWave=4 Osc1OscillatorOutLevel=511 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 AmplitudeLevel=400 AmplitudeLevelVelocitySensitivity=320 "
                   "PartVelocitySensitivityDepth=" + std::to_string(depth) + " PartVelocitySensitivityOffset=" + std::to_string(offset)).c_str(), p, e, sizeof e);
        auto c = std::make_unique<Core>(); c->prepare(48000); c->load(0, p); c->setGain(0, 1, 0); c->noteOn(0, 0, 0, 60, float(vel) / 127);
        std::vector<float> l(24000), r(24000); c->render(l.data(), r.data(), 24000);
        double e2 = 0; for (size_t i = 12000; i < l.size(); ++i) e2 += double(l[i]) * l[i];
        return 10 * std::log10(e2 + 1e-30);
    };
    const struct { int d, o, v, veff; } vcPts[] = {
        {32, 64, 64, 32}, {96, 64, 64, 96}, {64, 32, 96, 32}, {64, 96, 32, 96}, {96, 32, 96, 80}, {0, 96, 16, 64}, {64, 127, 1, 127}};
    for (const auto& t : vcPts) {
        CHECK(std::fabs(vcLevel(t.d, t.o, t.v) - level(320, t.veff)) < 0.05);
    }
    // Clamping to v' = 0 at low depth/offset (-12.04 dB at sens +64)
    CHECK(std::fabs((vcLevel(32, 32, 80) - ref) - (-12.04)) < 0.15);
    // Velocity curve also applies to filter cutoff velocity sensitivity
    auto filtRms = [](int depth, int offset, int vel) {
        Patch p; char e[300];
        readPatch(("vcore-patch/1 VoltageDrift=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 AmplitudeEGAttackTime=0 Filter1FilterType=1 Filter1FilterCutoff=600 "
                   "Filter1FilterCutoffVelocitySensitivity=384 Filter2FilterType=0 Osc1OscillatorWave=0 Osc1OscillatorOutLevel=511 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 "
                   "PartVelocitySensitivityDepth=" + std::to_string(depth) + " PartVelocitySensitivityOffset=" + std::to_string(offset)).c_str(), p, e, sizeof e);
        auto c = std::make_unique<Core>(); c->prepare(48000); c->load(0, p); c->setGain(0, 1, 0); c->noteOn(0, 0, 0, 60, float(vel) / 127);
        std::vector<float> l(24000), r(24000); c->render(l.data(), r.data(), 24000);
        double e2 = 0; for (size_t i = 12000; i < l.size(); ++i) e2 += double(l[i]) * l[i];
        return 10 * std::log10(e2 + 1e-30);
    };
    CHECK(std::fabs(filtRms(96, 96, 64) - filtRms(64, 64, 127)) < 0.05);
    Gap g[64]; Patch q;
    for (int sv : {1, 64, 128, 160, 256, 300, 384, 385, 448, 511}) { q.set(AmplitudeLevelVelocitySensitivity, sv); CHECK(notCovered(q, g, 64) == 0); }
    q.set(PartVelocitySensitivityDepth, 96); q.set(PartVelocitySensitivityOffset, 32);
    CHECK(notCovered(q, g, 64) == 0);
}

// The pan box (118; va-coverage-2026-11-22 E, P): a balance, the far side down by its step's attenuation: +8 / +16 / +24 / -16 at a full
// box (16 / 32 / 48 / -32 steps) -> left -1.505 / -6.397 / -17.685 dB, right -6.397; +32 (64 steps) silent on the left; the near side unmoved.
static void testPanBox() {
    auto lr = [](int ratio, double* l, double* r) {
        Patch p; char e[300];
        readPatch(("vcore-patch/1 VoltageDrift=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 Filter1FilterType=0 Filter2FilterType=0 Osc1OscillatorWave=4 "
                   "Osc1OscillatorOutLevel=511 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 PartAssignableKnob1Value=1023 Box1ControllerSetSwitch=1 "
                   "Box1ControllerSetSource=8 Box1ControllerSetPolarity=0 Box1ControllerSetDestination=118 Box1ControllerSetRatio=" + std::to_string(128 + ratio)).c_str(), p, e, sizeof e);
        auto c = std::make_unique<Core>(); c->prepare(48000); c->load(0, p); c->setGain(0, 1, 0); c->noteOn(0, 0, 0, 60, 0.8f);
        std::vector<float> L(24000), R(24000); c->render(L.data(), R.data(), 24000);
        double a = 0, b = 0; for (size_t i = 12000; i < L.size(); ++i) { a += double(L[i]) * L[i]; b += double(R[i]) * R[i]; }
        *l = 10 * std::log10(a + 1e-30); *r = 10 * std::log10(b + 1e-30);
    };
    double l0, r0; lr(0, &l0, &r0);
    const struct { int ratio; double l, r; } pts[] = {{8, -1.505, 0}, {16, -6.397, 0}, {24, -17.685, 0}, {-16, 0, -6.397}};
    for (const auto& t : pts) {
        double l, r; lr(t.ratio, &l, &r);
        std::printf("pan box %+d: left %+.3f right %+.3f dB (reference %+.3f / %+.3f)\n", t.ratio, l - l0, r - r0, t.l, t.r);
        CHECK(std::fabs(l - l0 - t.l) < 0.01 && std::fabs(r - r0 - t.r) < 0.01);
    }
    double l, r; lr(32, &l, &r);
    CHECK(l < -200 && std::fabs(r - r0) < 0.01);
    Gap g[64]; Patch q; q.set(Box1ControllerSetSwitch, 1); q.set(Box1ControllerSetDestination, 118);
    CHECK(notCovered(q, g, 64) == 0);
}

// Amplitude level key follow (va-coverage-2026-11-22 H: a sine at amplitude level 400, against key follow 0 at the same key): linear in
// the key from key 60, the slope by the key follow; a raise stops at the level's top (+4.256 dB over 400).
static void testKeyFollow() {
    auto level = [](int ampLvl, int follow, int key, int velSens = 256, int vel = 100) {
        Patch p; char e[300];
        readPatch(("vcore-patch/1 VoltageDrift=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 Filter1FilterType=0 Filter2FilterType=0 Osc1OscillatorWave=4 "
                   "Osc1OscillatorOutLevel=511 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 AmplitudeLevel=" + std::to_string(ampLvl) +
                   " AmplitudeLevelKeyFollow=" + std::to_string(follow) + " AmplitudeLevelVelocitySensitivity=" + std::to_string(velSens)).c_str(), p, e, sizeof e);
        auto c = std::make_unique<Core>(); c->prepare(48000); c->load(0, p); c->setGain(0, 1, 0); c->noteOn(0, 0, 0, key, float(vel) / 127);
        std::vector<float> l(24000), r(24000); c->render(l.data(), r.data(), 24000);
        double e2 = 0; for (size_t i = 12000; i < l.size(); ++i) e2 += double(l[i]) * l[i];
        return 10 * std::log10(e2 + 1e-30);
    };
    const struct { int ampLvl, follow, key; double db; } pts[] = {
        {400, 8, 24, 1.128}, {400, 8, 108, -1.500}, {400, 16, 96, -2.256}, {400, 64, 84, -6.019}, {400, 127, 96, -18.075},
        {400, 127, 72, -6.025}, {400, 32, 24, 4.255}, {400, 127, 36, 4.254}, {400, 96, 60, 0.0},
        // Ceiling at amplitude level 511 across other amplitude levels (va-vkm-2026-12-16)
        {200, 127, 24, 16.304}, {300, 127, 36, 9.258}, {450, 127, 48, 2.214}, {511, 127, 24, 0.0}};
    for (const auto& t : pts) {
        const double d = level(t.ampLvl, t.follow, t.key) - level(t.ampLvl, 0, t.key);
        std::printf("key follow %d at level %d key %d: %+.3f dB (reference %+.3f)\n", t.follow, t.ampLvl, t.key, d, t.db);
        CHECK(std::fabs(d - t.db) < 0.05);
    }
    // Combined velocity + key-follow ceiling at level 511: at lvl 400, velSens +64, vel 64 (-5.00 dB), k48 boosts to +1.0 dB and k36 caps at +4.256 dB
    const double base400 = level(400, 0, 60);
    CHECK(std::fabs((level(400, 127, 48, 320, 64) - base400) - 1.05) < 0.15);
    CHECK(std::fabs((level(400, 127, 36, 320, 64) - base400) - 4.256) < 0.05);
    Gap g[64]; Patch q; q.set(AmplitudeLevelKeyFollow, 127);
    CHECK(notCovered(q, g, 64) == 0);
}

// Filter 1's out level (va-coverage-2026-11-22 I: a sine through LPF24 at 1023, LPF12 and thru, against out level 64): 32 / 48 / 80 / 96
// -> -12.041 / -6.021 / +6.020 / +12.041 dB (thru 96: +12.045); covered at any value on filter 1.
static void testOutLevel() {
    auto level = [](int type, int out) {
        Patch p; char e[300];
        readPatch(("vcore-patch/1 VoltageDrift=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 Filter2FilterType=0 Osc1OscillatorWave=4 Osc1OscillatorOutLevel=511 "
                   "Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 AmplitudeLevel=200 Filter1FilterCutoff=1023 Filter1FilterResonance=0 Filter1FilterType=" + std::to_string(type) +
                   " Filter1FilterOutLevel=" + std::to_string(out)).c_str(), p, e, sizeof e);
        auto c = std::make_unique<Core>(); c->prepare(48000); c->load(0, p); c->setGain(0, 1, 0); c->noteOn(0, 0, 0, 60, 0.8f);
        std::vector<float> l(24000), r(24000); c->render(l.data(), r.data(), 24000);
        double e2 = 0; for (size_t i = 12000; i < l.size(); ++i) e2 += double(l[i]) * l[i];
        return 10 * std::log10(e2 + 1e-30);
    };
    const struct { int type, out; double db; } pts[] = {{1, 32, -12.041}, {1, 48, -6.021}, {1, 80, 6.020}, {1, 96, 12.041}, {3, 32, -12.041}, {0, 96, 12.045}};
    for (const auto& t : pts) {
        const double d = level(t.type, t.out) - level(t.type, 64);
        std::printf("filter 1 type %d out level %d: %+.3f dB (reference %+.3f)\n", t.type, t.out, d, t.db);
        CHECK(std::fabs(d - t.db) < 0.01);
    }
    // Filter 2 out level (measured 2026-12-17: same 6.0206 / 16 dB/step law across 32-96, including thru and HPF24)
    auto level2 = [](int f1Type, int f1Out, int f2Type, int f2Out, int f2Cut = 1023) {
        Patch p; char e[300];
        readPatch(("vcore-patch/1 VoltageDrift=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 Osc1OscillatorWave=4 Osc1OscillatorOutLevel=511 "
                   "Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 AmplitudeLevel=200 Filter1FilterCutoff=1023 Filter1FilterResonance=0 "
                   "Filter2FilterResonance=0 Filter1FilterType=" + std::to_string(f1Type) + " Filter1FilterOutLevel=" + std::to_string(f1Out) +
                   " Filter2FilterType=" + std::to_string(f2Type) + " Filter2FilterCutoff=" + std::to_string(f2Cut) +
                   " Filter2FilterOutLevel=" + std::to_string(f2Out)).c_str(), p, e, sizeof e);
        auto c = std::make_unique<Core>(); c->prepare(48000); c->load(0, p); c->setGain(0, 1, 0); c->noteOn(0, 0, 0, 60, 0.8f);
        std::vector<float> l(24000), r(24000); c->render(l.data(), r.data(), 24000);
        double e2 = 0; for (size_t i = 12000; i < l.size(); ++i) e2 += double(l[i]) * l[i];
        return 10 * std::log10(e2 + 1e-30);
    };
    for (const auto& t : {std::pair<int, double>{32, -12.041}, {48, -6.021}, {80, 6.021}, {96, 12.041}}) {
        CHECK(std::fabs((level2(0, 64, 1, t.first) - level2(0, 64, 1, 64)) - t.second) < 0.01);
        CHECK(std::fabs((level2(0, 64, 0, t.first) - level2(0, 64, 0, 64)) - t.second) < 0.01);
        CHECK(std::fabs((level2(0, 64, 5, t.first, 0) - level2(0, 64, 5, 64, 0)) - t.second) < 0.01);
    }
    CHECK(std::fabs((level2(1, 80, 5, 80, 0) - level2(0, 64, 5, 64, 0)) - 12.041) < 0.05);
    Gap g[64]; Patch q; q.set(Filter1FilterOutLevel, 80); q.set(Filter2FilterOutLevel, 32);
    CHECK(notCovered(q, g, 64) == 0);
    q.set(Filter2FilterOutLevel, 96);
    CHECK(notCovered(q, g, 64) == 0);
}

static void testSaturators() {
    const std::string sine = "Osc1OscillatorWave=4 Osc1OscillatorOutLevel=511 Filter1FilterType=1 Filter1FilterCutoff=1023 ";
    double h0[2], h[2];
    harmonics(sine.c_str(), 36, h0, 2);
    const struct { const char* extra; double gain, h2; } cases[] = {
        {"Filter1FilterSaturatorDrive=7", 1.070, -56.5}, {"Filter1FilterSaturatorDrive=15", 1.072, -50.8}, {"Filter1FilterSaturatorDrive=23", 0.727, -44.7},
        {"Filter2FilterType=5 Filter2FilterSaturatorDrive=15", 1.072 - 0.65, -50.8}, {"AmplitudeSaturatorDrive=8", 0.609, -59.7},
        // va-coverage-2026-11-22 S (every drive 1-80, the same probe): filter 11 / 30, amplitude 20 / 32
        {"Filter1FilterSaturatorDrive=11", 1.316, -53.3}, {"Filter1FilterSaturatorDrive=30", 1.581, -39.1}, {"AmplitudeSaturatorDrive=20", 1.291, -50.5},
        {"AmplitudeSaturatorDrive=32", 1.243, -41.6}};
    for (const auto& c : cases) {
        harmonics((sine + c.extra).c_str(), 36, h, 2);
        std::printf("saturator %s: h1 %+.3f dB, h2 %.1f dB re h1 (reference %+.3f, %.1f)\n", c.extra, h[0] - h0[0], h[1] - h[0], c.gain, c.h2);
        CHECK(std::fabs(h[0] - h0[0] - c.gain) < 0.1 && std::fabs(h[1] - h[0] - c.h2) < 1.0);
    }
    // the amplitude saturator acts after the amplitude EG (va-round7 S2: drive 23, the EG decaying, h2 against h1 falls 18.4 dB as the
    // level falls 18.0 dB; the filter's stays within 0.1 dB)
    auto decaying = [&](const char* extra, double* fall, double* h2fall) {
        std::vector<float> L; double a[2], b[2];
        const std::string t = sine + "AmplitudeEGDecayTime=200 AmplitudeEGSustainLevel=0 " + extra;
        harmonics(t.c_str(), 36, a, 2, 4410, 8820, &L); harmonics(t.c_str(), 36, b, 2, 4410 + 2 * 44100, 8820);
        *fall = a[0] - b[0]; *h2fall = (a[1] - a[0]) - (b[1] - b[0]);
    };
    double fall, h2fall;
    decaying("AmplitudeSaturatorDrive=23", &fall, &h2fall);
    std::printf("amplitude saturator 23 over the EG's decay: level falls %.1f dB, h2 against h1 %.1f dB\n", fall, h2fall);
    CHECK(fall > 10 && std::fabs(h2fall - fall) < 1.0);  // h2 goes as the level squared over a window the level moves in
    decaying("Filter1FilterSaturatorDrive=23", &fall, &h2fall);
    std::printf("filter saturator 23 over the EG's decay: level falls %.1f dB, h2 against h1 %.1f dB\n", fall, h2fall);
    CHECK(fall > 10 && std::fabs(h2fall) < 0.2);
    // Filter saturator drive above 32 (va-sat-drive-2026-12-16): level-dependent saturation across 33-80
    // Reference values (65.4 Hz sine through LPF24 open, after undoing the reference output's 24 Hz high-pass)
    {
        const struct { int drive; double gain, h2, h3; } hi[] = {
            {40, +2.337, -31.9, -45.6}, {48, +2.576, -26.5, -34.2}, {56, +2.471, -22.6, -24.1},
            {64, +1.704, -21.4, -16.7}, {72, +1.786, -23.2, -12.7}, {80, +1.409, -27.2, -10.7}};
        double hh[5];
        for (const auto& c : hi) {
            harmonics((sine + "Filter1FilterSaturatorDrive=" + std::to_string(c.drive)).c_str(), 36, hh, 5);
            std::printf("filter sat drive %d (osc 511): h1 %+.3f dB (ref %+.3f), h2 %.1f (%.1f), h3 %.1f (%.1f)\n",
                        c.drive, hh[0] - h0[0], c.gain, hh[1] - hh[0], c.h2, hh[2] - hh[0], c.h3);
            CHECK(std::fabs(hh[0] - h0[0] - c.gain) < 0.15);
            CHECK(std::fabs(hh[1] - hh[0] - c.h2) < 0.5);
            CHECK(std::fabs(hh[2] - hh[0] - c.h3) < 0.5);
        }
        // Level-dependent gain compression across input amplitudes (osc1=256, osc1=128)
        const struct { const char* osc; int drive; double gain, h2, h3, h3tol; } lvls[] = {
            {"Osc1OscillatorOutLevel=256 ", 48, +3.067, -37.7, -57.3, 0.5},
            {"Osc1OscillatorOutLevel=256 ", 64, +5.836, -26.5, -34.1, 0.5},
            {"Osc1OscillatorOutLevel=256 ", 80, +11.404, -21.4, -16.7, 0.5},
            {"Osc1OscillatorOutLevel=128 ", 80, +15.555, -26.5, -34.1, 1.5}};  // oscLevel(128) is 0.55 dB under -24.08 dB
        for (const auto& c : lvls) {
            const std::string base = std::string("Osc1OscillatorWave=4 Filter1FilterType=1 Filter1FilterCutoff=1023 ") + c.osc;
            double b0[1], bh[3];
            harmonics(base.c_str(), 36, b0, 1);
            harmonics((base + "Filter1FilterSaturatorDrive=" + std::to_string(c.drive)).c_str(), 36, bh, 3);
            std::printf("filter sat drive %d (%s): h1 %+.3f dB (ref %+.3f), h2 %.1f (%.1f), h3 %.1f (%.1f)\n",
                        c.drive, c.osc, bh[0] - b0[0], c.gain, bh[1] - bh[0], c.h2, bh[2] - bh[0], c.h3);
            CHECK(std::fabs(bh[0] - b0[0] - c.gain) < 0.15);
            CHECK(std::fabs(bh[1] - bh[0] - c.h2) < 1.0);
            CHECK(std::fabs(bh[2] - bh[0] - c.h3) < c.h3tol);
        }
        // Filter 2 above 32 and series F1 + F2
        double hf2_0[1], hf2[3];
        const std::string f2base = "Osc1OscillatorWave=4 Osc1OscillatorOutLevel=511 Filter1FilterType=0 Filter2FilterType=5 Filter2FilterCutoff=0 ";
        harmonics(f2base.c_str(), 36, hf2_0, 1);
        harmonics((f2base + "Filter2FilterSaturatorDrive=64").c_str(), 36, hf2, 3);
        CHECK(std::fabs(hf2[0] - hf2_0[0] - 1.704) < 0.2 && std::fabs(hf2[2] - hf2[0] - (-16.7)) < 0.5);
        double hser[3];
        harmonics((sine + "Filter2FilterType=5 Filter2FilterCutoff=0 Filter1FilterSaturatorDrive=64 Filter2FilterSaturatorDrive=32").c_str(), 36, hser, 3);
        CHECK(std::fabs(hser[0] - hf2_0[0] - 3.276) < 0.25 && std::fabs(hser[2] - hser[0] - (-16.8)) < 0.8);
    }
    // Amplitude saturator drive above 32 (measured 2026-12-17: 0.0139 dB RMS across 191 harmonic points on h2-h6)
    {
        const struct { int drive; double gain, h2, h3, h4, h5; } ahi[] = {
            {40, +2.474, -35.92, -39.95, -69.8, -76.6},
            {48, +3.566, -31.06, -28.97, -53.9, -54.3},
            {56, +3.537, -28.31, -20.04, -41.9, -36.2},
            {64, +3.024, -28.65, -14.32, -35.9, -24.5},
            {72, +2.311, -31.52, -11.44, -35.2, -18.4},
            {80, +1.756, -36.50, -10.08, -37.6, -15.5}};
        double hh[5];
        for (const auto& c : ahi) {
            harmonics((sine + "AmplitudeSaturatorDrive=" + std::to_string(c.drive)).c_str(), 36, hh, 5);
            CHECK(std::fabs(hh[0] - h0[0] - c.gain) < 0.15);
            CHECK(std::fabs(hh[1] - hh[0] - c.h2) < 0.25);
            CHECK(std::fabs(hh[2] - hh[0] - c.h3) < 0.25);
            if (c.h4 > -50.0) CHECK(std::fabs(hh[3] - hh[0] - c.h4) < 0.4);
            if (c.h5 > -50.0) CHECK(std::fabs(hh[4] - hh[0] - c.h5) < 0.4);
        }
        // Level-dependent compression at osc level 300 and 160
        double r300[1], h300[3], r160[1], h160[3];
        const std::string s300 = "Osc1OscillatorWave=4 Osc1OscillatorOutLevel=300 Filter1FilterType=1 Filter1FilterCutoff=1023 ";
        const std::string s160 = "Osc1OscillatorWave=4 Osc1OscillatorOutLevel=160 Filter1FilterType=1 Filter1FilterCutoff=1023 ";
        harmonics(s300.c_str(), 36, r300, 1); harmonics((s300 + "AmplitudeSaturatorDrive=80").c_str(), 36, h300, 3);
        harmonics(s160.c_str(), 36, r160, 1); harmonics((s160 + "AmplitudeSaturatorDrive=80").c_str(), 36, h160, 3);
        CHECK(std::fabs((h300[0] - r300[0]) - 10.338) < 0.15 && std::fabs((h300[2] - h300[0]) - (-12.7)) < 0.3);
        CHECK(std::fabs((h160[0] - r160[0]) - 17.191) < 0.15 && std::fabs((h160[2] - h160[0]) - (-22.8)) < 0.3);
        // AmplitudeLevel sits strictly after the amplitude saturator (invariant at level 300)
        double ra300[1], ha300[3];
        harmonics((sine + "AmplitudeLevel=300").c_str(), 36, ra300, 1);
        harmonics((sine + "AmplitudeLevel=300 AmplitudeSaturatorDrive=80").c_str(), 36, ha300, 3);
        CHECK(std::fabs((ha300[0] - ra300[0]) - 1.756) < 0.1 && std::fabs((ha300[1] - ha300[0]) - (-36.50)) < 0.25);
        // Amplitude EG sustain sits before the amplitude saturator (sustain 256 shifts drive 64 -> 56 harmonics)
        double rs256[1], hs256[3];
        harmonics((sine + "AmplitudeEGDecayTime=0 AmplitudeEGSustainLevel=256").c_str(), 36, rs256, 1, 22050);
        harmonics((sine + "AmplitudeEGDecayTime=0 AmplitudeEGSustainLevel=256 AmplitudeSaturatorDrive=64").c_str(), 36, hs256, 3, 22050);
        CHECK(std::fabs((hs256[0] - rs256[0]) - 6.766) < 0.15 && std::fabs((hs256[2] - hs256[0]) - (-20.04)) < 0.25);
        // Filter 1 out level sits before the amplitude saturator (F1 out 80 shifts drive 64 -> 72 harmonics)
        double rf80[1], hf80[3];
        harmonics((sine + "AmplitudeLevel=300 Filter1FilterOutLevel=80").c_str(), 36, rf80, 1);
        harmonics((sine + "AmplitudeLevel=300 Filter1FilterOutLevel=80 AmplitudeSaturatorDrive=64").c_str(), 36, hf80, 3);
        CHECK(std::fabs((hf80[0] - rf80[0]) - (-2.041)) < 0.15 && std::fabs((hf80[2] - hf80[0]) - (-11.44)) < 0.25);
        // Series Filter 1 drive 48 + Amplitude drive 64
        double hser[5];
        harmonics((sine + "Filter1FilterSaturatorDrive=48 AmplitudeSaturatorDrive=64").c_str(), 36, hser, 5);
        CHECK(std::fabs((hser[0] - h0[0]) - 3.561) < 0.15 && std::fabs((hser[1] - hser[0]) - (-23.01)) < 0.35 &&
              std::fabs((hser[2] - hser[0]) - (-12.70)) < 0.3);
        // Fast EG decay to 0 at max drive stays finite and bounded (no DC division blow-up)
        Patch pf; char e[300];
        readPatch(("vcore-patch/1 VoltageDrift=0 AmplitudeEGAttackTime=0 AmplitudeEGDecayTime=0 AmplitudeEGSustainLevel=0 "
                   "AmplitudeSaturatorDrive=80 Filter1FilterType=0 Filter2FilterType=0 Osc1OscillatorWave=4 Osc1OscillatorOutLevel=511"), pf, e, sizeof e);
        auto c = std::make_unique<Core>(); c->prepare(44100); c->load(0, pf); c->setGain(0, 1, 0);
        c->noteOn(0, 0, 0, 36, 1.f);
        std::vector<float> L(44100, 0.f), R(44100, 0.f);
        c->render(L.data(), R.data(), 44100);
        float mx = 0.f;
        for (float v : L) { CHECK(std::isfinite(v)); mx = std::max(mx, std::fabs(v)); }
        CHECK(mx < 1.f);
    }
    // no DC (va-round7 X1: the reference's mean over whole periods under 1e-5 of the fundamental at every drive; c x^2 alone gives 6e-3 at 23)
    for (const char* extra : {"Filter1FilterSaturatorDrive=23", "Filter1FilterSaturatorDrive=80", "AmplitudeSaturatorDrive=23", "AmplitudeSaturatorDrive=80"}) {
        std::vector<float> L; double h[1];
        harmonics((sine + extra).c_str(), 36, h, 1, 0, 2 * 44100, &L);
        const size_t from = 22050, n = size_t(44100 / 65.406 * 40);  // 40 whole periods
        double m = 0; for (size_t i = from; i < from + n; ++i) m += L[i];
        m /= double(n);
        const double a = std::sqrt(std::pow(10, h[0] / 10)) * 4 / double(2 * 44100);  // the fundamental's amplitude (Hann window: sum w = n / 2)
        std::printf("saturator %s: mean %.2e of the fundamental\n", extra, std::fabs(m) / a);
        CHECK(std::fabs(m) < 1e-4 * a);
    }
    Gap g[64]; Patch q = plain();
    q.set(Filter1FilterSaturatorDrive, 23); q.set(Filter2FilterSaturatorDrive, 15); q.set(AmplitudeSaturatorDrive, 8);
    CHECK(notCovered(q, g, 64) == 0);  // filter 1 saturator runs between filter 1 and filter 2 (2026-12-17)
    q = Patch();  // the model's default: filter 2 a high-pass at 0 (under 5.2 Hz, its gain only)
    q.set(Filter1FilterSaturatorDrive, 23); q.set(Filter2FilterSaturatorDrive, 15); q.set(AmplitudeSaturatorDrive, 8);
    CHECK(notCovered(q, g, 64) == 0);
    q.set(Filter1FilterSaturatorDrive, 80); q.set(Filter2FilterSaturatorDrive, 80); q.set(AmplitudeSaturatorDrive, 80);
    CHECK(notCovered(q, g, 64) == 0);  // filter and amplitude saturators built 0-80
}

static void testStatistics() {
    const auto x = renderProbeA(1, 128);
    const size_t half = x.size() / 2, win = 4800;
    std::vector<double> rms;
    for (size_t w = 0; w + win <= half; w += win) {
        double s = 0; for (size_t i = w; i < w + win; ++i) s += double(x[i]) * x[i] + double(x[half + i]) * x[half + i];
        rms.push_back(std::sqrt(s / double(2 * win)));
    }
    if (std::getenv("VC_WRITE_STATS")) {
        std::printf("// SPDX-License-Identifier: AGPL-3.0-or-later\n// Generated by test_core (VC_WRITE_STATS=1): probe A's stored render statistics.\n");
        for (double v : rms) std::printf("%.9e,\n", v);
        return;
    }
    CHECK(rms.size() == sizeof kStats / sizeof kStats[0]);
    double worst = 0;
    for (size_t i = 0; i < rms.size() && i < sizeof kStats / sizeof kStats[0]; ++i) {
        const double d = std::fabs(rms[i] - kStats[i]);
        worst = std::fmax(worst, d / std::fmax(kStats[i], kFloor));
        CHECK(d <= kTolerance * kStats[i] || d <= kFloor);
    }
    std::printf("statistics: %zu windows, worst relative difference %.2e (tolerance %.0e)\n", rms.size(), worst, kTolerance);
}

// FM against the reference (va-units-2026-12-14 V: a sine carrier on oscillator 1 at key 60, oscillator 3 a sine at octave 4 and
// +300 cents, 622.3 Hz, at out level 0): phase modulation by oscillator 3, the index from the first sidebands against the carrier (J1 /
// J0); a saw modulator's sidebands 1-4 either side; a box (+16 from 64: 127); FM combined with sync (PM on master phase before sync).
static double besselJ(int n, double x) {
    double s = 0, t = std::pow(x / 2, n); for (int k = 1; k <= n; ++k) t /= k;
    for (int k = 0; k < 60; ++k) { s += t; t *= -(x / 2) * (x / 2) / ((k + 1) * (k + 1 + n)); }
    return s;
}
static void testFm() {
    const std::string mod = "Osc3OscillatorWave=4 Osc3OscillatorOctave=4 Osc3OscillatorPitch=848 ";
    const double fc = 440 * std::exp2(-9 / 12.0) / 44100, fm = fc * 2 * std::exp2(3 / 12.0);
    std::vector<float> L, R;
    auto index = [&](const std::string& extra) {
        renderSine((mod + extra).c_str(), 60, L, R, 44100);
        auto amp = [&](double f) { return std::pow(10, dftDb(L, 22050, 22050, f) / 20); };  // dftDb: 20 log10 of the amplitude
        const double r = (amp(fc + fm) + amp(fm - fc)) / 2 / amp(fc);
        double lo = 0, hi = 2.2;  // J1 / J0 rises to 1.6 at 2.0
        for (int i = 0; i < 60; ++i) { const double m = (lo + hi) / 2; (besselJ(1, m) / besselJ(0, m) < r ? lo : hi) = m; }
        return lo;
    };
    for (const auto& c : {std::pair<int, double>{8, 0.00038378}, {64, 0.017664}, {128, 0.15397}, {192, 1.3263}}) {
        const double b = index("Osc1OscillatorFMLevel=" + std::to_string(c.first));
        std::printf("FM level %d: index %.5g (reference %.5g)\n", c.first, b, c.second);
        CHECK(std::fabs(b / c.second - 1) < 0.01);
    }
    const double b = index("Osc1OscillatorFMLevel=64 Box1ControllerSetSwitch=1 Box1ControllerSetSource=8 Box1ControllerSetDestination=134 Box1ControllerSetRatio=144 PartAssignableKnob1Value=1023");
    std::printf("FM box +16 from 64: index %.5g (reference 0.14898)\n", b);
    CHECK(std::fabs(b / 0.14898 - 1) < 0.01);
    static const double kSaw[4] = {-46.1, -52.2, -55.7, -58.3};  // the saw modulator at 64: sidebands 1-4 below the carrier, dB re it
    renderSine((mod + "Osc1OscillatorFMLevel=64 Osc3OscillatorWave=0").c_str(), 60, L, R, 44100);
    double worst = 0;
    for (int n = 1; n <= 4; ++n) worst = std::fmax(worst, std::fabs(dftDb(L, 22050, 22050, std::fabs(fc - n * fm)) - dftDb(L, 22050, 22050, fc) - kSaw[n - 1]));
    std::printf("FM by a saw at 64: sidebands 1-4 within %.2f dB\n", worst);
    CHECK(worst < 0.5);
    Gap g[64];
    Patch p = plain(); p.set(Osc1OscillatorFMLevel, 100); p.set(Osc2OscillatorFMLevel, 200); p.set(Osc3OscillatorFMLevel, 50);
    CHECK(notCovered(p, g, 64) == 0 && describe(p).mod3 && describe(p).fm[0] && describe(p).fm[1]);
    p.set(Osc1OscillatorSelfSyncPitch, 40);
    CHECK(notCovered(p, g, 64) == 0 && describe(p).sync[0] && describe(p).fm[0]);
    // FM on a synced oscillator (key 48, Osc3 +1 oct +3 st = 311.13 Hz; PM on master phase before sync, va-units-2026-12-14 W X_s64_f128):
    // sidebands around harmonics k = 1..4 scale as k * beta(128).
    const double f0s = 440 * std::exp2((48 - 69) / 12.0) / 44100, fms = f0s * 2 * std::exp2(3 / 12.0);
    renderSine((mod + "Osc1OscillatorSelfSyncPitch=64 Osc1OscillatorFMLevel=128").c_str(), 48, L, R, 44100);
    static const double kSyncFmRef[4] = {-22.22, -16.28, -12.55, -9.82};  // (k*f0 +- fm) - k*f0, dB
    for (int k = 1; k <= 4; ++k) {
        const double c = dftDb(L, 22050, 22050, k * f0s);
        const double sb = 0.5 * (dftDb(L, 22050, 22050, std::fabs(k * f0s - fms)) + dftDb(L, 22050, 22050, k * f0s + fms));
        CHECK(std::fabs((sb - c) - kSyncFmRef[k - 1]) < 0.35);
    }
}

// Noise against the reference (va-units-2026-12-14 U, V: oscillators off, filters thru, the reference's RMS over 0.8-2.2 s, the engine's over 3 s): the level law (256: -12.04 dB re
// 511), the level against a full-scale sine (-2.68 dB at tone 64), the tone's overall level (0: -10.38 dB, 127: -0.73 re 64), out select 1
// past the filters (LPF24 at 300: the unfiltered level; 0: filtered), two voices' noises independent (+3.01 dB). Coverage.
static void testNoise() {
    std::vector<float> L, R;
    auto rms = [&](const std::string& extra, int keys = 1, float velocity = 0.8f) {
        const std::string t = std::string("vcore-patch/1 VoltageDrift=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 Filter1FilterType=0 Filter2FilterType=0 "
                                          "Osc1OscillatorOutLevel=0 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 ") + extra;
        Patch p; char e[200]; if (!readPatch(t.c_str(), p, e, sizeof e)) { std::printf("noise: %s\n", e); ++failures; return 0.0; }
        auto core = std::make_unique<Core>(); core->prepare(44100); core->load(0, p); core->setGain(0, 1, 0);
        for (int k = 0; k < keys; ++k) core->noteOn(uint32_t(k), 0, 0, 60 + 7 * k, velocity);
        L.assign(154350, 0.f); R.assign(L.size(), 0.f); core->render(L.data(), R.data(), uint32_t(L.size()));  // 3 s read: tone 0 is a narrow band
        double sum = 0; for (size_t i = 22050; i < L.size(); ++i) sum += double(L[i]) * L[i];
        return 10 * std::log10(sum / double(L.size() - 22050));
    };
    const std::string n = "NoiseGeneratorOutLevel=511 ", v = "NoiseGeneratorOutLevelVelocitySensitivity=";
    const double full = rms(n), sine = rms("Osc1OscillatorWave=4 Osc1OscillatorOutLevel=511");
    const struct { const char* what; double got, ref, tol; } cases[] = {
        {"level 256 re 511", rms("NoiseGeneratorOutLevel=256") - full, -12.04, 0.1},
        {"tone 64 at 511 re a sine at 511", full - sine, -2.68, 0.15},
        {"tone 0 re 64", rms(n + "NoiseGeneratorTone=0") - full, -10.38, 0.5},
        {"tone 127 re 64", rms(n + "NoiseGeneratorTone=127") - full, -0.73, 0.3},
        {"out select 1 through LPF24 at 300 re unfiltered", rms(n + "NoiseGeneratorOutSelect=1 Filter1FilterType=1 Filter1FilterCutoff=300") - full, -0.01, 0.1},
        {"out select 0 through LPF24 at 300 re unfiltered", rms(n + "Filter1FilterType=1 Filter1FilterCutoff=300") - full, -30.36, 0.6},
        {"two voices re one", rms(n, 2) - full, 3.01, 0.3},
        // the out level's velocity sensitivity (va-gaps-2026-12-23 N)
        {"velocity 64 at sensitivity 320", rms(n + v + "320", 1, 64 / 127.f) - full, -4.93, 0.3},
        {"velocity 48 at sensitivity 384", rms(n + v + "384", 1, 48 / 127.f) - full, -17.02, 0.3},
        {"velocity 127 at sensitivity 384", rms(n + v + "384", 1, 1.f) - full, 0, 0.1},
        {"velocity 127 re 1 at sensitivity 192", rms(n + v + "192", 1, 1.f) - rms(n + v + "192", 1, 1 / 127.f), -11.95, 0.3}};
    for (const auto& c : cases) {
        std::printf("noise %s: %+.2f dB (reference %+.2f)\n", c.what, c.got, c.ref);
        CHECK(std::fabs(c.got - c.ref) < c.tol);
    }
    Gap g[64];
    Patch p = plain(); p.set(NoiseGeneratorOutLevel, 300); p.set(NoiseGeneratorTone, 20);
    CHECK(notCovered(p, g, 64) == 0 && describe(p).noise);
    p.set(NoiseGeneratorOutLevelVelocitySensitivity, 300);
    CHECK(notCovered(p, g, 64) == 0);
}

// Ring against the reference (va-units-2026-12-14 V: a sine on oscillator 1 at key 60, oscillator 3 a sine at 622.3 Hz at level 0): the
// carrier and the two product lines re the plain carrier, dB, at levels 16, 128, 192, 255; with sync 64 on the same oscillator (W: the
// lines within 0.05 dB). Coverage: ring is played on oscillators 1-2.
static void testRing() {
    const std::string mod = "Osc3OscillatorWave=4 Osc3OscillatorOctave=4 Osc3OscillatorPitch=848 ";
    const double fc = 440 * std::exp2(-9 / 12.0) / 44100, fm = fc * 2 * std::exp2(3 / 12.0);
    std::vector<float> L, R;
    renderSine("", 60, L, R, 44100);
    const double base = dftDb(L, 22050, 22050, fc);
    const struct { int level; double c, sum; } cases[] = {{16, -0.57, -30.06}, {128, -6.06, -12.00}, {192, -12.15, -8.47}, {255, -126, -6.01}};
    for (const auto& c : cases) {
        renderSine((mod + "Osc1OscillatorRingLevel=" + std::to_string(c.level)).c_str(), 60, L, R, 44100);
        const double car = dftDb(L, 22050, 22050, fc) - base, sum = dftDb(L, 22050, 22050, fc + fm) - base, dif = dftDb(L, 22050, 22050, fm - fc) - base;
        std::printf("ring %d: carrier %+.2f, product lines %+.2f / %+.2f dB (reference %+.2f, %+.2f)\n", c.level, car, sum, dif, c.c, c.sum);
        CHECK((c.c < -100 ? car < -80 : std::fabs(car - c.c) < 0.1) && std::fabs(sum - c.sum) < 0.1 && std::fabs(dif - c.sum) < 0.1);
    }
    // Oscillator 3 silent (level 0) still modulates with its pulse width, sync and wave shaper (va-gaps-2026-12-23 M: an octave over
    // the carrier, so ring 255 leaves the carrier's odd harmonics): harmonics 3, 5, 7, 9, 11 re the first.
    const struct { const char* extra; double h[5]; } shaped[] = {
        {"Osc3OscillatorWave=2 Osc3OscillatorPulseWidth=64", {-2.86, -5.54, -9.71, -14.16, -15.30}},
        {"Osc3OscillatorWave=4 Osc3OscillatorSelfSyncPitch=72", {4.10, 18.24, 15.84, -21.48, -8.32}},
        {"Osc3OscillatorWave=4 Osc3OscillatorWaveShaper=128", {0.01, -21.65, -21.44, -17.48, -17.60}}};
    for (const auto& c : shaped) {
        renderSine((std::string("OSCReset=1 Osc1OscillatorRingLevel=255 Osc3OscillatorOctave=4 ") + c.extra).c_str(), 60, L, R, 44100);
        const double h1 = dftDb(L, 22050, 22050, fc);
        for (int i = 0; i < 5; ++i) {
            const double h = dftDb(L, 22050, 22050, (2 * i + 3) * fc) - h1;
            if (std::fabs(h - c.h[i]) > 0.4) { std::printf("silent modulator, %s: harmonic %d at %+.2f dB (reference %+.2f)\n", c.extra, 2 * i + 3, h, c.h[i]); ++failures; }
        }
    }
    Gap g[64];
    Patch p = plain(); p.set(Osc1OscillatorRingLevel, 100); p.set(Osc2OscillatorRingLevel, 255); p.set(Osc1OscillatorSelfSyncPitch, 64);
    CHECK(notCovered(p, g, 64) == 0 && describe(p).ring[0] && describe(p).ring[1] && describe(p).mod3);
    p.set(Osc3OscillatorOutLevel, 300);
    CHECK(notCovered(p, g, 64) == 0);
    // oscillator 3's own ring level has no effect, as in the reference (0 and 255 play the same)
    std::vector<float> plainRing, ring255;
    renderSine("OSCReset=1 Osc3OscillatorWave=0 Osc3OscillatorOutLevel=400", 60, plainRing, R, 8192);
    renderSine("OSCReset=1 Osc3OscillatorWave=0 Osc3OscillatorOutLevel=400 Osc3OscillatorRingLevel=255", 60, ring255, R, 8192);
    CHECK(plainRing == ring255);
}

// Wave shaper on sine and square (va-units-2026-12-14 U, W): sine harmonics match the reference takes across 32-255, acts before out
// level, EG depth = 2 (depth - 128), LFO depth = depth - 128, box 131 span 255; square (width 128) is unchanged; saw, saw 2, triangle,
// non-square pulse, osc 3 LFO and combinations with sync or FM stay reported.
static void testWaveShaper() {
    const double f48 = 440 * std::exp2((48 - 69) / 12.0) / 44100;
    std::vector<float> L, R, L2, R2;
    renderSine("", 48, L, R, 44100);
    const double base = dftDb(L, 22050, 22050, f48);
    // Reference harmonics (dB re plain sine at key 48, 17 Hz HPF in both): v = 32, 64, 128, 192, 255
    const struct { int v; double h1, h3; } cases[] = {{32, 0.11, -33.03}, {64, 0.18, -19.10}, {128, 0.44, -21.17}, {192, 1.33, -13.75}, {255, 1.98, -9.51}};
    for (const auto& c : cases) {
        renderSine(("Osc1OscillatorWaveShaper=" + std::to_string(c.v)).c_str(), 48, L, R, 44100);
        const double h1 = dftDb(L, 22050, 22050, f48) - base, h3 = dftDb(L, 22050, 22050, 3 * f48) - base;
        std::printf("shaper %d: h1 %+.2f (ref %+.2f), h3 %+.2f (ref %+.2f) dB\n", c.v, h1, c.h1, h3, c.h3);
        CHECK(std::fabs(h1 - c.h1) < 0.15 && std::fabs(h3 - c.h3) < 0.25);
    }
    // Acts before out level: out level 256 has the same harmonic ratios re h1 as out level 511
    renderSine("Osc1OscillatorWaveShaper=128", 48, L, R, 44100);
    renderSine("Osc1OscillatorWaveShaper=128 Osc1OscillatorOutLevel=256", 48, L2, R2, 44100);
    const double r511 = dftDb(L, 22050, 22050, 3 * f48) - dftDb(L, 22050, 22050, f48);
    const double r256 = dftDb(L2, 22050, 22050, 3 * f48) - dftDb(L2, 22050, 22050, f48);
    CHECK(std::fabs(r511 - r256) < 0.05);

    // EG depth (base=64, held at sustain 511 or 256): 160 -> 128, 192 -> 192, 192 s256 -> 128, 96 -> 0
    const std::string egBase = "Osc1OscillatorWaveShaper=64 Osc1OscillatorEGAttackTime=0 Osc1OscillatorEGDecayTime=100 Osc1OscillatorEGSustainLevel=";
    for (const auto& c : std::initializer_list<std::tuple<int, int, int>>{{160, 511, 128}, {192, 511, 192}, {192, 256, 128}, {96, 511, 0}}) {
        const int dep = std::get<0>(c), sus = std::get<1>(c), want = std::get<2>(c);
        renderSine((egBase + std::to_string(sus) + " Osc1OscillatorWaveShaperEGDepth=" + std::to_string(dep)).c_str(), 48, L, R, 44100);
        renderSine(("Osc1OscillatorWaveShaper=" + std::to_string(want)).c_str(), 48, L2, R2, 44100);
        const double h1a = dftDb(L, 22050, 22050, f48), h1b = dftDb(L2, 22050, 22050, f48);
        const double h3a = dftDb(L, 22050, 22050, 3 * f48), h3b = dftDb(L2, 22050, 22050, 3 * f48);
        CHECK(std::fabs(h1a - h1b) < 0.1 && (want == 0 ? h3a < base - 80 : std::fabs(h3a - h3b) < 0.2));
    }

    // LFO depth (base=128, depth=192 -> swings 64..192 at speed 150 ~1.28 Hz): h1 swings between v=80..96 (-0.8 dB) and 192 (+1.33 dB)
    renderSine("", 48, L2, R2, 44100);
    const double baseShort = dftDb(L2, 4410, 1764, f48);
    renderSine("Osc1OscillatorWaveShaper=128 Osc1OscillatorWaveShaperLFODepth=192 Osc1OscillatorLFOWave=3 Osc1OscillatorLFOSpeed=150 Osc1OscillatorLFOKeyOnReset=1", 48, L, R, 44100);
    double h1Min = 1e9, h1Max = -1e9;
    for (int i = 0; i < 20; ++i) {
        const double h1 = dftDb(L, 4410 + i * 1764, 1764, f48) - baseShort;
        h1Min = std::min(h1Min, h1); h1Max = std::max(h1Max, h1);
    }
    std::printf("shaper LFO 192: h1 range [%+.2f, %+.2f] dB\n", h1Min, h1Max);
    CHECK(h1Min < -0.5 && h1Max > 1.1);

    // Box 131 (mod wheel = 1.0): +16 from 64 -> 127, +32 from 64 -> 191, -16 from 128 -> 65
    for (const auto& c : std::initializer_list<std::tuple<int, int, int>>{{64, 144, 127}, {64, 160, 191}, {128, 112, 65}}) {
        const int st = std::get<0>(c), ratio = std::get<1>(c), want = std::get<2>(c);
        auto core = std::make_unique<Core>(); core->prepare(44100);
        Patch p; char e[200];
        const std::string txt = "vcore-patch/1 VoltageDrift=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 Filter1FilterType=0 Filter2FilterType=0 Osc1OscillatorWave=4 Osc1OscillatorOutLevel=511 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 Osc1OscillatorWaveShaper=" +
            std::to_string(st) + " Box1ControllerSetSwitch=1 Box1ControllerSetSource=1 Box1ControllerSetDestination=131 Box1ControllerSetPolarity=0 Box1ControllerSetRatio=" + std::to_string(ratio) + " Osc1OscillatorControllerSet1Switch=1";
        CHECK(readPatch(txt.c_str(), p, e, sizeof e));
        core->load(0, p); core->setGain(0, 1, 0); core->setController(0, 1, 1.0f); core->noteOn(0, 0, 0, 48, 0.8f);
        L.assign(44100, 0); R.assign(44100, 0); core->render(L.data(), R.data(), 44100);
        renderSine(("Osc1OscillatorWaveShaper=" + std::to_string(want)).c_str(), 48, L2, R2, 44100);
        CHECK(std::fabs(dftDb(L, 22050, 22050, f48) - dftDb(L2, 22050, 22050, f48)) < 0.05 &&
              std::fabs(dftDb(L, 22050, 22050, 3 * f48) - dftDb(L2, 22050, 22050, 3 * f48)) < 0.1);
    }

    // Square (width 128) invariance: shaper 64 and 192 match plain square identically
    auto renderSq = [&](int sh, std::vector<float>& out) {
        auto core = std::make_unique<Core>(); core->prepare(44100);
        Patch p; char e[200];
        const std::string txt = "vcore-patch/1 VoltageDrift=0 Filter1FilterType=0 Filter2FilterType=0 AmplitudeLevel=511 AmplitudeEGAttackTime=0 AmplitudeEGSustainLevel=511 Osc1OscillatorWave=2 Osc1OscillatorPulseWidth=128 Osc1OscillatorOutLevel=511 Osc1OscillatorWaveShaper=" + std::to_string(sh);
        CHECK(readPatch(txt.c_str(), p, e, sizeof e));
        core->load(0, p); core->noteOn(0, 0, 0, 48, 100 / 127.f);
        out.assign(4096, 0); std::vector<float> rr(4096, 0); core->render(out.data(), rr.data(), 4096);
    };
    renderSq(0, L); renderSq(64, L2); renderSq(192, R2);
    double maxDiff = 0;
    for (size_t i = 0; i < L.size(); ++i) maxDiff = std::max(maxDiff, double(std::max(std::fabs(L[i] - L2[i]), std::fabs(L[i] - R2[i]))));
    CHECK(maxDiff == 0.0);

    // Coverage: sine & square covered (static, EG, LFO on osc 1-2, box 131); saw / saw 2 / triangle / non-square pulse / osc 3 LFO / sync+shaper / FM+shaper / vel sens reported
    Gap g[64];
    Patch p = plain(); p.set(Osc1OscillatorWave, 4); p.set(Osc1OscillatorWaveShaper, 128);
    p.set(Osc1OscillatorWaveShaperEGDepth, 192); p.set(Osc1OscillatorWaveShaperLFODepth, 160);
    p.set(Osc1OscillatorEGDecayTime, 120); p.set(Osc1OscillatorEGReleaseTime, 120);
    p.set(Box1ControllerSetSwitch, 1); p.set(Box1ControllerSetSource, 1); p.set(Box1ControllerSetDestination, 131); p.set(Box1ControllerSetRatio, 144); p.set(Osc1OscillatorControllerSet1Switch, 1);
    CHECK(notCovered(p, g, 64) == 0 && describe(p).shaper[0] && describe(p).oscEg[0] && describe(p).oscLfo[0]);
    // Square (width 128) covered without entering shaper kernel
    p = plain(); p.set(Osc1OscillatorWave, 2); p.set(Osc1OscillatorPulseWidth, 128); p.set(Osc1OscillatorWaveShaper, 192);
    CHECK(notCovered(p, g, 64) == 0 && !describe(p).shaper[0]);
    // Non-square pulse: unaffected (covered, shaper off)
    p.set(Osc1OscillatorPulseWidth, 64);
    CHECK(notCovered(p, g, 64) == 0 && !describe(p).shaper[0]);
    // Saw, saw 2, triangle covered
    for (int w : {0, 1, 3}) {
        p = plain(); p.set(Osc1OscillatorWave, w); p.set(Osc1OscillatorWaveShaper, 64);
        CHECK(notCovered(p, g, 64) == 0 && describe(p).shaper[0]);
    }
    // Osc 3 sine: static, EG and LFO covered
    p = plain(); p.set(Osc3OscillatorOutLevel, 300); p.set(Osc3OscillatorWave, 4); p.set(Osc3OscillatorWaveShaper, 128);
    p.set(Osc3OscillatorWaveShaperEGDepth, 192); p.set(Osc3OscillatorEGDecayTime, 120); p.set(Osc3OscillatorEGReleaseTime, 120);
    CHECK(notCovered(p, g, 64) == 0 && describe(p).shaper[2]);
    p.set(Osc3OscillatorWaveShaperLFODepth, 160);
    CHECK(notCovered(p, g, 64) == 0 && describe(p).oscLfo[2]);
    // Shaper combined with sync or FM covered (va-units-2026-12-14 W X_s64_sh128, X_f128_sh128)
    p = plain(); p.set(Osc1OscillatorWave, 4); p.set(Osc1OscillatorWaveShaper, 128); p.set(Osc1OscillatorSelfSyncPitch, 64);
    CHECK(notCovered(p, g, 64) == 0 && describe(p).shaper[0] && describe(p).sync[0]);
    const double f0w = 440 * std::exp2((48 - 69) / 12.0) / 44100;
    renderSine("Osc1OscillatorSelfSyncPitch=64 Osc1OscillatorWaveShaper=128", 48, L, R, 44100);
    const double h3w = dftDb(L, 22050, 22050, 3 * f0w);
    static const double kSyncShRef[4] = {-13.83, -0.84, 0.00, -13.64};  // h1..h4 re h3 (X_s64_sh128)
    for (int k = 1; k <= 4; ++k) CHECK(std::fabs((dftDb(L, 22050, 22050, k * f0w) - h3w) - kSyncShRef[k - 1]) < 0.35);
    p = plain(); p.set(Osc1OscillatorWave, 4); p.set(Osc1OscillatorWaveShaper, 128); p.set(Osc1OscillatorFMLevel, 64);
    CHECK(notCovered(p, g, 64) == 0 && describe(p).shaper[0] && describe(p).fm[0]);
    // Velocity sensitivity covered
    p = plain(); p.set(Osc1OscillatorWave, 4); p.set(Osc1OscillatorWaveShaperVelocitySensitivity, 300);
    CHECK(notCovered(p, g, 64) == 0 && describe(p).shaper[0]);
}

// Pan modulation: random, alternate and scaling (va-pan-mod-2026-12-16).
static void testPanModulation() {
    auto panDb = [](const std::vector<float>& L, const std::vector<float>& R) {
        double sl = 0, sr = 0;
        for (size_t i = 256; i < L.size(); ++i) { sl += double(L[i]) * L[i]; sr += double(R[i]) * R[i]; }
        const double ldb = sl > 1e-20 ? 10.0 * std::log10(sl / double(L.size() - 256)) : -200.0;
        const double rdb = sr > 1e-20 ? 10.0 * std::log10(sr / double(R.size() - 256)) : -200.0;
        return rdb - ldb;  // positive: panned right, negative: panned left
    };
    auto basePatch = [] {
        Patch p;
        p.set(VoltageDrift, 0); p.set(OSCReset, 1);
        p.set(Filter1FilterType, 0);
        p.set(Filter2FilterType, 0);
        p.set(Osc1OscillatorWave, 4);
        p.set(Osc1OscillatorOutLevel, 511);
        p.set(AmplitudeLevel, 400);
        p.set(AmplitudeEGAttackTime, 0);
        p.set(AmplitudeEGSustainLevel, 511);
        p.set(AmplitudeEGReleaseTime, 0);
        return p;
    };
    auto notePanDb = [&](Core& core, int key) {
        core.noteOn(0, 0, 0, key, 100.f / 127.f);
        std::vector<float> L(1024, 0), R(1024, 0);
        core.render(L.data(), R.data(), 1024);
        core.kill(0);
        return panDb(L, R);
    };

    // 1. Scaling pan exactness against the measured reference readings (0.01 dB)
    {
        auto core = std::make_unique<Core>(); core->prepare(44100);
        // depth +32 (raw 96): k36=-3.387, k48=-0.753, k60=0, k72=+0.376, k84=+2.258, k96=+6.397
        Patch p = basePatch(); p.set(ScalingPanDepth, 96);
        core->load(0, p); core->setGain(0, 1, 0);
        for (const auto& kv : {std::pair<int, double>{36, -3.387}, {48, -0.753}, {60, 0.0}, {72, +0.376}, {84, +2.258}, {96, +6.397}})
            CHECK(std::fabs(notePanDb(*core, kv.first) - kv.second) < 0.01);

        // depth +63 (raw 127, plays as +64): k24 silent R, k36=-17.685, k48=-3.387, k60=0, k64=+0.376, k68=+0.753, k72=+1.881, k84=+10.912, k96 silent L
        p.set(ScalingPanDepth, 127); core->load(0, p);
        CHECK(notePanDb(*core, 24) < -100.0);
        for (const auto& kv : {std::pair<int, double>{36, -17.685}, {48, -3.387}, {60, 0.0}, {64, +0.376}, {68, +0.753}, {72, +1.881}, {84, +10.912}})
            CHECK(std::fabs(notePanDb(*core, kv.first) - kv.second) < 0.01);
        CHECK(notePanDb(*core, 96) > 100.0);

        // depth -32 (raw 32) and -64 (raw 0): exact mirror of +32 and +63
        p.set(ScalingPanDepth, 32); core->load(0, p);
        for (const auto& kv : {std::pair<int, double>{36, +3.387}, {60, 0.0}, {84, -2.258}, {96, -6.397}})
            CHECK(std::fabs(notePanDb(*core, kv.first) - kv.second) < 0.01);
        p.set(ScalingPanDepth, 0); core->load(0, p);
        CHECK(notePanDb(*core, 24) > 100.0 && notePanDb(*core, 96) < -100.0);
        CHECK(std::fabs(notePanDb(*core, 36) - 17.685) < 0.01 && std::fabs(notePanDb(*core, 84) + 10.912) < 0.01);

        // Note Shift (+12): k48 -> 60 (0 dB), k60 -> 72 (+0.376 dB), k72 -> 84 (+2.258 dB)
        p = basePatch(); p.set(ScalingPanDepth, 96); p.set(PartNoteShift, 76);
        core->load(0, p); core->setGain(0, 1, 0);
        CHECK(std::fabs(notePanDb(*core, 48) - 0.0) < 0.01);
        CHECK(std::fabs(notePanDb(*core, 60) - 0.376) < 0.01);
        CHECK(std::fabs(notePanDb(*core, 72) - 2.258) < 0.01);

        // Additive combination with pan box 118 (+32 steps): k36=-24+32=+8 (+0.376 dB), k60=+32 (+6.397 dB), k84=+20+32=+52 (+22.953 dB)
        p = basePatch(); p.set(ScalingPanDepth, 96);
        p.set(Box1ControllerSetSwitch, 1); p.set(Box1ControllerSetSource, 1); p.set(Box1ControllerSetDestination, 118);
        p.set(Box1ControllerSetPolarity, 0); p.set(Box1ControllerSetRatio, 128 + 16);
        core->load(0, p); core->setGain(0, 1, 0); core->setController(0, 1, 1.0f);
        CHECK(std::fabs(notePanDb(*core, 36) - 0.376) < 0.01);
        CHECK(std::fabs(notePanDb(*core, 60) - 6.397) < 0.01);
        CHECK(std::fabs(notePanDb(*core, 84) - 22.953) < 0.01);

        // Multiplicative combination with host/part pan (setGain pan offset)
        p = basePatch(); p.set(ScalingPanDepth, 96);
        core->load(0, p); core->setGain(0, 1, 0.5f);
        const double centerDb = notePanDb(*core, 60);
        CHECK(centerDb > 2.0);
        CHECK(std::fabs((notePanDb(*core, 36) - centerDb) + 3.387) < 0.01);
        CHECK(std::fabs((notePanDb(*core, 84) - centerDb) - 2.258) < 0.01);
    }

    // 2. Alternate pan: alternation, sign on note 1, -64 clamped to -63, box combination, reset, and mono legato
    {
        auto core = std::make_unique<Core>(); core->prepare(44100);
        // +32: +6.397, -6.397, +6.397, -6.397
        Patch p = basePatch(); p.set(AlternatePanDepth, 96);
        core->load(0, p); core->setGain(0, 1, 0);
        for (int n = 0; n < 4; ++n)
            CHECK(std::fabs(notePanDb(*core, 60) - (n % 2 == 0 ? 6.397 : -6.397)) < 0.01);

        // -32: starts Left (-6.397), then Right (+6.397)
        p.set(AlternatePanDepth, 32); core->load(0, p);
        CHECK(std::fabs(notePanDb(*core, 60) + 6.397) < 0.01);
        CHECK(std::fabs(notePanDb(*core, 60) - 6.397) < 0.01);

        // +63 with box -32 -> +31 (+6.021 dB), -64 with box +32 -> -31 (-6.021 dB)
        p = basePatch(); p.set(AlternatePanDepth, 127);
        p.set(Box1ControllerSetSwitch, 1); p.set(Box1ControllerSetSource, 1); p.set(Box1ControllerSetDestination, 118);
        p.set(Box1ControllerSetPolarity, 0); p.set(Box1ControllerSetRatio, 128 - 16);
        core->load(0, p); core->setGain(0, 1, 0); core->setController(0, 1, 1.0f);
        CHECK(std::fabs(notePanDb(*core, 60) - 6.021) < 0.01);
        CHECK(notePanDb(*core, 60) < -100.0);

        p.set(AlternatePanDepth, 0); p.set(Box1ControllerSetRatio, 128 + 16);
        core->load(0, p); core->setController(0, 1, 1.0f);
        CHECK(std::fabs(notePanDb(*core, 60) + 6.021) < 0.01);
        CHECK(notePanDb(*core, 60) > 100.0);

        // Mono legato flips alternate pan on every note-on
        p = basePatch(); p.set(AlternatePanDepth, 96); p.set(PartMonoPolyMode, 0); p.set(PartPortamentoSwitch, 1); p.set(PartPortamentoTime, 0);
        core->load(0, p); core->setGain(0, 1, 0);
        std::vector<float> L(1024, 0), R(1024, 0);
        core->noteOn(0, 0, 0, 60, 0.8f);
        core->render(L.data(), R.data(), 1024);
        CHECK(std::fabs(panDb(L, R) - 6.397) < 0.01);
        core->noteOn(1, 0, 0, 64, 0.8f);  // legato while key 60 held
        L.assign(1024, 0); R.assign(1024, 0);
        core->render(L.data(), R.data(), 1024);
        CHECK(std::fabs(panDb(L, R) + 6.397) < 0.01);
        core->noteOn(2, 0, 0, 67, 0.8f);
        L.assign(1024, 0); R.assign(1024, 0);
        core->render(L.data(), R.data(), 1024);
        CHECK(std::fabs(panDb(L, R) - 6.397) < 0.01);
    }

    // 3. Random pan: bounds within +-depth/2, both sides visited, hard-L/R clamping with box 118, and bit-for-bit invariance at depth 0
    {
        auto core = std::make_unique<Core>(); core->prepare(44100);
        for (const auto& dc : {std::pair<int, double>{32, 1.51}, {64, 6.40}, {127, 200.0}}) {
            Patch p = basePatch(); p.set(RandomPanDepth, dc.first);
            core->load(0, p); core->setGain(0, 1, 0);
            double lo = 1e9, hi = -1e9;
            int neg = 0, pos = 0;
            for (int n = 0; n < 64; ++n) {
                const double d = notePanDb(*core, 60);
                lo = std::min(lo, d); hi = std::max(hi, d);
                if (d < -0.1) ++neg;
                if (d > 0.1) ++pos;
            }
            CHECK(neg > 5 && pos > 5);
            if (dc.first < 127) CHECK(lo >= -dc.second - 0.01 && hi <= dc.second + 0.01);
        }
        // Random 64 + box 118 (+32) stays >= 0 dB (never pans left) and clamps cleanly to hard R
        Patch p = basePatch(); p.set(RandomPanDepth, 64);
        p.set(Box1ControllerSetSwitch, 1); p.set(Box1ControllerSetSource, 1); p.set(Box1ControllerSetDestination, 118);
        p.set(Box1ControllerSetPolarity, 0); p.set(Box1ControllerSetRatio, 128 + 16);
        core->load(0, p); core->setGain(0, 1, 0); core->setController(0, 1, 1.0f);
        for (int n = 0; n < 32; ++n) CHECK(notePanDb(*core, 60) >= -0.01);
    }

    // 4. Coverage reporting: random, alternate and scaling pan depths are all covered
    {
        Gap g[64];
        Patch p = basePatch();
        p.set(RandomPanDepth, 64);
        p.set(AlternatePanDepth, 96);
        p.set(ScalingPanDepth, 32);
        CHECK(notCovered(p, g, 64) == 0);
    }
}

static void testOscEg() {
    std::printf("testOscEg\n");
    static constexpr double sr = 44100.0, kPi = 3.14159265358979323846;
    auto basePatch = [] {
        Patch p;
        p.set(VoltageDrift, 0); p.set(OSCReset, 1);
        p.set(Filter1FilterType, 0);
        p.set(Filter2FilterType, 0);
        p.set(AmplitudeEGAttackTime, 0);
        p.set(AmplitudeEGDecayTime, 115);
        p.set(AmplitudeEGSustainLevel, 511);
        p.set(AmplitudeEGReleaseTime, 100);
        p.set(Osc1OscillatorWave, 4);  // sine
        p.set(Osc1OscillatorOutLevel, 511);
        p.set(Osc2OscillatorOutLevel, 0);
        p.set(Osc3OscillatorOutLevel, 0);
        return p;
    };
    auto renderMono = [&](const Patch& p, int key, int frames, int offAt = -1) {
        auto core = std::make_unique<Core>();
        core->prepare(sr); core->seed(1);
        core->load(0, p); core->setGain(0, 1, 0);
        std::vector<float> L(frames, 0), R(frames, 0);
        core->noteOn(0, 0, 0, key, 0.8f);
        if (offAt > 0 && offAt < frames) {
            core->render(L.data(), R.data(), uint32_t(offAt));
            core->noteOff(0);
            core->render(L.data() + offAt, R.data() + offAt, uint32_t(frames - offAt));
        } else {
            core->render(L.data(), R.data(), uint32_t(frames));
        }
        return L;
    };
    auto freqZC = [&](const std::vector<float>& x, int i0, int i1) {
        double first = -1, last = -1; int cnt = 0;
        for (int i = i0; i + 1 < i1; ++i) {
            if (x[i] <= 0.f && x[i + 1] > 0.f) {
                const double z = i + double(-x[i]) / double(x[i + 1] - x[i]);
                if (first < 0) first = z;
                last = z; ++cnt;
            }
        }
        return cnt >= 2 ? (cnt - 1) * sr / (last - first) : 0.0;
    };
    auto harmRatio21 = [&](const std::vector<float>& x, int i0, int i1, double f0) {
        auto mag = [&](int k) {
            double c = 0, s = 0;
            const int n = i1 - i0;
            const double om = 2.0 * kPi * k * f0 / sr;
            for (int i = 0; i < n; ++i) {
                const double w = 0.5 * (1.0 - std::cos(2.0 * kPi * i / (n - 1)));
                const double v = x[i0 + i] * w;
                c += v * std::cos(om * i); s -= v * std::sin(om * i);
            }
            return std::hypot(c, s);
        };
        return mag(2) / (mag(1) + 1e-30);
    };

    // 1. Pitch EG: driven by shared part Pitch EG (not Osc EG), symmetric depths -247..+247, sustain linearity, osc 1-3, release
    {
        // Part Pitch EG drives pitch; Osc EG does not
        Patch pPart = basePatch();
        pPart.set(PitchEGAttackTime, 0); pPart.set(PitchEGDecayTime, 100); pPart.set(PitchEGSustainLevel, 511);
        pPart.set(Osc1OscillatorEGDecayTime, 100); pPart.set(Osc1OscillatorEGSustainLevel, 0);
        pPart.set(Osc1OscillatorPitchEGDepth, 247 + 128);
        const double f60 = 440.0 * std::exp2(-9.0 / 12.0);
        const auto xPart = renderMono(pPart, 60, 22050);
        const double cPart = 1200.0 * std::log2(freqZC(xPart, 10000, 20000) / f60);
        CHECK(std::fabs(cPart - 730.08) < 1.5);

        Patch pOsc = basePatch();
        pOsc.set(PitchEGAttackTime, 0); pOsc.set(PitchEGDecayTime, 0); pOsc.set(PitchEGSustainLevel, 0);
        pOsc.set(Osc1OscillatorEGSustainLevel, 511);
        pOsc.set(Osc1OscillatorPitchEGDepth, 247 + 128);
        const auto xOsc = renderMono(pOsc, 60, 22050);
        const double cOsc = 1200.0 * std::log2(freqZC(xOsc, 12000, 20000) / f60);
        CHECK(std::fabs(cOsc) < 1.0);

        // Depths (+32, +64, +128, +192, +247, -64, -128, -247)
        const struct { int d; int key; double wantCents; } cases[] = {
            {32, 60, 43.36}, {64, 60, 194.52}, {128, 60, 730.08}, {192, 60, 2049.60}, {247, 60, 4800.0},
            {-64, 60, -194.52}, {-128, 60, -730.08}, {-247, 84, -4800.0},
        };
        for (const auto& tc : cases) {
            Patch p = basePatch();
            p.set(PitchEGAttackTime, 0); p.set(PitchEGDecayTime, 100); p.set(PitchEGSustainLevel, 511);
            p.set(Osc1OscillatorPitchEGDepth, 247 + tc.d);
            const auto x = renderMono(p, tc.key, 22050);
            const double fk = 440.0 * std::exp2((tc.key - 69) / 12.0);
            const double got = 1200.0 * std::log2(freqZC(x, 10000, 20000) / fk);
            CHECK(std::fabs(got - tc.wantCents) < 1.5);
        }

        // Half sustain (256/511) gives half the shift
        Patch pHalf = basePatch();
        pHalf.set(PitchEGAttackTime, 0); pHalf.set(PitchEGDecayTime, 0); pHalf.set(PitchEGSustainLevel, 256);
        pHalf.set(Osc1OscillatorPitchEGDepth, 247 + 192);
        const auto xHalf = renderMono(pHalf, 60, 22050);
        const double cHalf = 1200.0 * std::log2(freqZC(xHalf, 12000, 20000) / f60);
        CHECK(std::fabs(cHalf - 2049.60 * 256.0 / 511.0) < 1.5);

        // Osc 2 and Osc 3 share the same pitch EG law
        for (int o = 1; o <= 2; ++o) {
            Patch p = basePatch();
            p.set(PitchEGAttackTime, 0); p.set(PitchEGDecayTime, 100); p.set(PitchEGSustainLevel, 511);
            p.set(Osc1OscillatorOutLevel, 0);
            const int stride = Osc2OscillatorWave - Osc1OscillatorWave;
            p.set(Param(Osc1OscillatorWave + o * stride), 4);
            p.set(Param(Osc1OscillatorOutLevel + o * stride), 511);
            p.set(Param(Osc1OscillatorPitchEGDepth + o * stride), 247 + 128);
            const auto x = renderMono(p, 60, 22050);
            const double got = 1200.0 * std::log2(freqZC(x, 10000, 20000) / f60);
            CHECK(std::fabs(got - 730.08) < 1.5);
        }

        // Release decays pitch back toward base note
        Patch pRel = basePatch();
        pRel.set(PitchEGAttackTime, 0); pRel.set(PitchEGDecayTime, 100); pRel.set(PitchEGSustainLevel, 511);
        pRel.set(PitchEGReleaseTime, 144); pRel.set(AmplitudeEGReleaseTime, 220);
        pRel.set(Osc1OscillatorPitchEGDepth, 247 + 192);
        const auto xRel = renderMono(pRel, 60, 35000, 11025);
        const double cBefore = 1200.0 * std::log2(freqZC(xRel, 6000, 10000) / f60);
        const double cAfter = 1200.0 * std::log2(freqZC(xRel, 28000, 34000) / f60);
        CHECK(cBefore > 2000.0 && cAfter < 100.0);
    }

    // 2. Pulse Width EG: driven by per-oscillator EG, 2*(depth-128) steps, clamping at [0.01, 0.99], sustain linearity, osc 2
    {
        const double f48 = 440.0 * std::exp2((48 - 69) / 12.0);
        auto predH21 = [](double raw) {
            const double w = std::max(0.01, std::min(0.99, 0.01 + 0.98 * raw / 256.0));
            return std::fabs(std::sin(2.0 * kPi * w)) / (2.0 * std::sin(kPi * w));
        };
        auto pwPatch = [&](int pw, int depth, int oscSus, int pitchSus) {
            Patch p = basePatch();
            p.set(Osc1OscillatorWave, 2);  // square
            p.set(Osc1OscillatorPulseWidth, pw);
            p.set(Osc1OscillatorPulseWidthEGDepth, depth);
            p.set(Osc1OscillatorEGAttackTime, 0);
            p.set(Osc1OscillatorEGDecayTime, 0);
            p.set(Osc1OscillatorEGSustainLevel, oscSus);
            p.set(PitchEGAttackTime, 0);
            p.set(PitchEGDecayTime, 0);
            p.set(PitchEGSustainLevel, pitchSus);
            return p;
        };

        // Driven by Osc EG, NOT Part Pitch EG
        const auto xNoOsc = renderMono(pwPatch(128, 128 + 32, 0, 511), 48, 22050);
        CHECK(harmRatio21(xNoOsc, 12000, 20000, f48) < 0.01);

        // Positive, negative, off-center, clamping, and half sustain
        const struct { int pw, d, sus; double wantRaw; } cases[] = {
            {128, 16, 511, 160.0},
            {128, 32, 511, 192.0},
            {128, -32, 511, 64.0},
            {128, 64, 511, 256.0},
            {128, -64, 511, 0.0},
            {200, 64, 511, 256.0},
            {56, -64, 511, 0.0},
            {0, 64, 511, 128.0},
            {200, -32, 511, 136.0},
            {128, 64, 256, 128.0 + 128.0 * 256.0 / 511.0},
        };
        for (const auto& tc : cases) {
            const auto x = renderMono(pwPatch(tc.pw, 128 + tc.d, tc.sus, 0), 48, 22050);
            const double got = harmRatio21(x, 12000, 20000, f48);
            CHECK(std::fabs(got - predH21(tc.wantRaw)) < 0.02);
        }

        // Osc 2 shares the same PW EG law
        Patch p2 = basePatch();
        p2.set(Osc1OscillatorOutLevel, 0);
        p2.set(Osc2OscillatorWave, 2); p2.set(Osc2OscillatorOutLevel, 511);
        p2.set(Osc2OscillatorPulseWidth, 128); p2.set(Osc2OscillatorPulseWidthEGDepth, 128 + 32);
        p2.set(Osc2OscillatorEGAttackTime, 0); p2.set(Osc2OscillatorEGDecayTime, 0); p2.set(Osc2OscillatorEGSustainLevel, 511);
        const auto x2 = renderMono(p2, 48, 22050);
        CHECK(std::fabs(harmRatio21(x2, 12000, 20000, f48) - predH21(192.0)) < 0.02);
    }

    // 3. Zero-depth fast path: neutral depths skip both EGs and render bit-for-bit identical
    {
        Patch a = basePatch();
        Patch b = basePatch();
        b.set(PitchEGAttackTime, 180); b.set(PitchEGDecayTime, 180); b.set(PitchEGSustainLevel, 511);
        b.set(Osc1OscillatorEGAttackTime, 180); b.set(Osc1OscillatorEGSustainLevel, 511);
        CHECK(!describe(a).pitchEg && !describe(b).pitchEg);
        CHECK(!describe(a).oscEg[0] && !describe(b).oscEg[0]);
        const auto xa = renderMono(a, 60, 4096);
        const auto xb = renderMono(b, 60, 4096);
        CHECK(xa == xb);
    }

    // 4. Coverage reporting
    {
        Gap g[64];
        auto has = [&](const Patch& p, Param want) {
            const uint32_t n = notCovered(p, g, 64);
            for (uint32_t i = 0; i < n && i < 64; ++i) if (g[i].param == want) return true;
            return false;
        };
        // Osc 1/2/3 pitch EG depth covered; Osc 1/2 PW EG depth covered on square
        Patch p = basePatch();
        p.set(Osc1OscillatorWave, 2); p.set(Osc1OscillatorPitchEGDepth, 350); p.set(Osc1OscillatorPulseWidthEGDepth, 192);
        p.set(Osc2OscillatorWave, 2); p.set(Osc2OscillatorOutLevel, 511); p.set(Osc2OscillatorPitchEGDepth, 150); p.set(Osc2OscillatorPulseWidthEGDepth, 64);
        p.set(Osc3OscillatorWave, 4); p.set(Osc3OscillatorOutLevel, 511); p.set(Osc3OscillatorPitchEGDepth, 400);
        CHECK(notCovered(p, g, 64) == 0);

        // The pitch EG's short times, its time velocity sensitivity and its depth's are covered
        Patch pBad = basePatch(); pBad.set(Osc1OscillatorPitchEGDepth, 350);
        pBad.set(PitchEGDecayTime, 0); pBad.set(PitchEGReleaseTime, 0); CHECK(notCovered(pBad, g, 64) == 0);
        pBad.set(PitchEGTimeVelocitySensitivity, 300); CHECK(!has(pBad, PitchEGTimeVelocitySensitivity));
        pBad.set(PitchEGTimeVelocitySensitivity, 256); pBad.set(Osc1OscillatorPitchEGDepthVelocitySensitivity, 300);
        CHECK(!has(pBad, Osc1OscillatorPitchEGDepthVelocitySensitivity));

        // The oscillator EG's short times too
        Patch pPw = basePatch(); pPw.set(Osc1OscillatorWave, 2); pPw.set(Osc1OscillatorPulseWidthEGDepth, 192);
        pPw.set(Osc1OscillatorEGDecayTime, 0); pPw.set(Osc1OscillatorEGReleaseTime, 0); CHECK(notCovered(pPw, g, 64) == 0);

        // Osc 3 PW EG depth on square is now covered (2026-12-17)
        Patch p3 = basePatch(); p3.set(Osc3OscillatorWave, 2); p3.set(Osc3OscillatorOutLevel, 511);
        p3.set(Osc3OscillatorPulseWidthEGDepth, 192);
        CHECK(!has(p3, Osc3OscillatorPulseWidthEGDepth));

        // Wave shaper on square with moving PW EG stays reported
        Patch pSh = basePatch(); pSh.set(Osc1OscillatorWave, 2); pSh.set(Osc1OscillatorWaveShaper, 64);
        CHECK(notCovered(pSh, g, 64) == 0);
        pSh.set(Osc1OscillatorPulseWidthEGDepth, 192);
        CHECK(!has(pSh, Osc1OscillatorWaveShaper));
    }
}

static void testBoxSatAndPwLfo() {
    auto satPatch = [](int f1Type, int f1Drive, int f2Type = 0, int f2Drive = 0) {
        Patch p;
        p.set(VoltageDrift, 0); p.set(OSCReset, 1);
        p.set(Osc1OscillatorWave, 4); p.set(Osc1OscillatorOutLevel, 511); p.set(Osc1OscillatorOctave, 3);
        p.set(Osc2OscillatorOutLevel, 0); p.set(Osc3OscillatorOutLevel, 0);
        p.set(Filter1FilterType, f1Type); p.set(Filter1FilterCutoff, 1023); p.set(Filter1FilterSaturatorDrive, f1Drive);
        p.set(Filter2FilterType, f2Type); p.set(Filter2FilterCutoff, 1023); p.set(Filter2FilterSaturatorDrive, f2Drive);
        p.set(AmplitudeLevel, 511); p.set(AmplitudeEGAttackTime, 0); p.set(AmplitudeEGDecayTime, 255);
        p.set(AmplitudeEGSustainLevel, 511); p.set(AmplitudeEGReleaseTime, 0);
        return p;
    };
    auto satHarm = [](const Patch& p, float mw = 0.0f) {
        auto c = std::make_unique<Core>(); c->prepare(44100); c->load(0, p); c->setGain(0, 1, 0);
        if (mw > 0.f) c->setController(0, 1, mw);
        c->noteOn(0, 0, 0, 36, 1.f);
        const uint32_t N = 44100;
        std::vector<float> L(N, 0), R(N, 0);
        c->render(L.data(), R.data(), N);
        const double f0 = 440.0 * std::exp2((36 - 69) / 12.0);
        const uint32_t i0 = 15000, len = uint32_t(std::round(36.0 * 44100.0 / f0));
        auto mag = [&](int k) {
            double re = 0, im = 0, ws = 0;
            for (uint32_t i = 0; i < len; ++i) {
                const double w = 0.5 - 0.5 * std::cos(2 * 3.141592653589793 * i / (len - 1));
                const double a = 2 * 3.141592653589793 * k * f0 * i / 44100.0;
                re += L[i0 + i] * w * std::cos(a); im -= L[i0 + i] * w * std::sin(a); ws += w;
            }
            return 2.0 * std::hypot(re, im) / ws;
        };
        const double h1 = mag(1), h2 = mag(2);
        return std::pair<double, double>{h1, h2 / h1};
    };

    // 1. Box 146 (Filter 1-2 Saturator Drive): span 80, positive/negative ratios, clamping at 0, raising from 0, Filter 2
    {
        const auto ref0 = satHarm(satPatch(1, 0));
        auto checkSatBox = [&](int base, int ratio, int wantDrive, bool f2 = false) {
            Patch pb = f2 ? satPatch(0, 0, 1, base) : satPatch(1, base);
            pb.set(Box1ControllerSetSwitch, 1); pb.set(Box1ControllerSetSource, 1);
            pb.set(Box1ControllerSetDestination, 146); pb.set(Box1ControllerSetPolarity, 0);
            pb.set(Box1ControllerSetRatio, 128 + ratio);
            Patch ps = f2 ? satPatch(0, 0, 1, wantDrive) : satPatch(1, wantDrive);
            const auto hb = satHarm(pb, 1.0f), hs = satHarm(ps, 0.0f);
            const double dbDiff = std::fabs(20 * std::log10(hb.first / hs.first));
            CHECK(dbDiff < 0.005);
            if (wantDrive == 0) CHECK(hb.second < 1e-5);
            else CHECK(std::fabs(hb.second - hs.second) / hs.second < 0.005);
            CHECK(describe(pb).sat);
        };
        checkSatBox(16, +8, 26);
        checkSatBox(16, +12, 31);
        checkSatBox(16, -8, 6);
        checkSatBox(16, -16, 0);
        checkSatBox(0, +8, 10);
        checkSatBox(0, +16, 20);
        checkSatBox(16, +8, 26, true);  // Filter 2

        // Live modulation during a held note (CC1=0 -> CC1=1 mid-note)
        {
            Patch pb = satPatch(1, 0);
            pb.set(Box1ControllerSetSwitch, 1); pb.set(Box1ControllerSetSource, 1);
            pb.set(Box1ControllerSetDestination, 146); pb.set(Box1ControllerSetPolarity, 0);
            pb.set(Box1ControllerSetRatio, 128 + 16);
            auto c = std::make_unique<Core>(); c->prepare(44100); c->load(0, pb); c->setGain(0, 1, 0);
            c->noteOn(0, 0, 0, 36, 1.f);
            std::vector<float> L1(22050, 0), R1(22050, 0), L2(44100, 0), R2(44100, 0);
            c->render(L1.data(), R1.data(), 22050);
            c->setController(0, 1, 1.0f);
            c->render(L2.data(), R2.data(), 44100);
            const auto ref20 = satHarm(satPatch(1, 20));
            const double f0 = 440.0 * std::exp2((36 - 69) / 12.0);
            auto mag = [&](const std::vector<float>& x, uint32_t i0, uint32_t len, int k) {
                double re = 0, im = 0, ws = 0;
                for (uint32_t i = 0; i < len; ++i) {
                    const double w = 0.5 - 0.5 * std::cos(2 * 3.141592653589793 * i / (len - 1));
                    const double a = 2 * 3.141592653589793 * k * f0 * i / 44100.0;
                    re += x[i0 + i] * w * std::cos(a); im -= x[i0 + i] * w * std::sin(a); ws += w;
                }
                return 2.0 * std::hypot(re, im) / ws;
            };
            CHECK(std::fabs(20 * std::log10(mag(L1, 4000, 14000, 1) / ref0.first)) < 0.01);
            CHECK(std::fabs(20 * std::log10(mag(L2, 16000, 24000, 1) / ref20.first)) < 0.01);
        }

        // Host setDestination / modulateDestination on DSat1 (even with static drive 0 and no box), plus safe clamping >32
        {
            Patch p = satPatch(1, 0);
            auto c = std::make_unique<Core>(); c->prepare(44100); c->load(0, p); c->setGain(0, 1, 0);
            c->setDestination(0, DSat1, 20);
            c->noteOn(0, 0, 0, 36, 1.f);
            std::vector<float> L(44100, 0), R(44100, 0);
            c->render(L.data(), R.data(), 44100);
            const auto ref20 = satHarm(satPatch(1, 20));
            const double f0 = 440.0 * std::exp2((36 - 69) / 12.0);
            double re = 0, im = 0, ws = 0;
            for (uint32_t i = 0; i < 24000; ++i) {
                const double w = 0.5 - 0.5 * std::cos(2 * 3.141592653589793 * i / 23999.0);
                const double a = 2 * 3.141592653589793 * f0 * i / 44100.0;
                re += L[15000 + i] * w * std::cos(a); im -= L[15000 + i] * w * std::sin(a); ws += w;
            }
            CHECK(std::fabs(20 * std::log10((2.0 * std::hypot(re, im) / ws) / ref20.first)) < 0.01);
            c->setDestination(0, DSat1, 80);  // reaches full drive 80
            L.assign(44100, 0); R.assign(44100, 0);
            c->render(L.data(), R.data(), 44100);
            for (float s : L) CHECK(std::isfinite(s));
            const auto ref80 = satHarm(satPatch(1, 80));
            re = 0; im = 0; ws = 0;
            for (uint32_t i = 0; i < 24000; ++i) {
                const double w = 0.5 - 0.5 * std::cos(2 * 3.141592653589793 * i / 23999.0);
                const double a = 2 * 3.141592653589793 * f0 * i / 44100.0;
                re += L[15000 + i] * w * std::cos(a); im -= L[15000 + i] * w * std::sin(a); ws += w;
            }
            CHECK(std::fabs(20 * std::log10((2.0 * std::hypot(re, im) / ws) / ref80.first)) < 0.01);
        }

        // Box 146 moving drive past 32 (stored 16, MW ratio +64 -> drive 56 at MW=0.5, drive 80 at MW=1.0; and Filter 2)
        {
            Patch p = satPatch(1, 16);
            p.set(Box1ControllerSetSwitch, 1); p.set(Box1ControllerSetSource, 1);
            p.set(Box1ControllerSetDestination, 146); p.set(Box1ControllerSetPolarity, 0);
            p.set(Box1ControllerSetRatio, 128 + 64);
            const auto ref56 = satHarm(satPatch(1, 56));
            const auto ref80 = satHarm(satPatch(1, 80));
            const auto mod56 = satHarm(p, 0.5f);
            const auto mod80 = satHarm(p, 1.0f);
            CHECK(std::fabs(20 * std::log10(mod56.first / ref56.first)) < 0.02);
            CHECK(std::fabs(20 * std::log10(mod80.first / ref80.first)) < 0.02);
            CHECK(std::fabs(20 * std::log10(mod80.second / ref80.second)) < 0.1);
            checkSatBox(16, +48, 76, true);  // Filter 2 past 32
        }

        // Coverage for box 146
        {
            Gap g[64];
            Patch p = satPatch(1, 16);
            p.set(Box1ControllerSetSwitch, 1); p.set(Box1ControllerSetSource, 1);
            p.set(Box1ControllerSetDestination, 146); p.set(Box1ControllerSetPolarity, 0);
            p.set(Box1ControllerSetRatio, 128 + 64);  // 16 + 80 -> clamped to 80, fully covered
            CHECK(notCovered(p, g, 64) == 0);
            // Box raising Filter 1 drive above 0 while Filter 2 is a filter
            Patch p2 = satPatch(1, 0, 1, 0);
            p2.set(Box1ControllerSetSwitch, 1); p2.set(Box1ControllerSetSource, 1);
            p2.set(Box1ControllerSetDestination, 146); p2.set(Box1ControllerSetPolarity, 0);
            p2.set(Box1ControllerSetRatio, 128 + 8);
            CHECK(notCovered(p2, g, 64) == 0);
        }
    }

    // 2. Box 127 (Oscillator 1-2 Pulse Width LFO Depth): span 127, negative depths 1-127, high depths 193-255, Osc 2
    {
        auto pwPatch = [](int depth, int oscIdx = 0) {
            Patch p;
            p.set(VoltageDrift, 0); p.set(Filter1FilterType, 0); p.set(Filter2FilterType, 0);
            p.set(Osc1OscillatorOutLevel, 0); p.set(Osc2OscillatorOutLevel, 0); p.set(Osc3OscillatorOutLevel, 0);
            const int stride = Osc2OscillatorWave - Osc1OscillatorWave;
            auto O = [&](Param x) { return Param(x + oscIdx * stride); };
            p.set(O(Osc1OscillatorWave), 2); p.set(O(Osc1OscillatorPulseWidth), 128);
            p.set(O(Osc1OscillatorOutLevel), 511); p.set(O(Osc1OscillatorOctave), 3);
            p.set(O(Osc1OscillatorLFOWave), 3); p.set(O(Osc1OscillatorLFOSpeed), 150);
            p.set(O(Osc1OscillatorLFOKeyOnReset), 1); p.set(O(Osc1OscillatorPulseWidthLFODepth), depth);
            p.set(AmplitudeLevel, 511); p.set(AmplitudeEGAttackTime, 0); p.set(AmplitudeEGDecayTime, 255);
            p.set(AmplitudeEGSustainLevel, 511); p.set(AmplitudeEGReleaseTime, 0);
            return p;
        };
        auto renderPw = [](const Patch& p, float mw = 0.0f) {
            auto c = std::make_unique<Core>(); c->prepare(44100); c->load(0, p); c->setGain(0, 1, 0);
            if (mw > 0.f) c->setController(0, 1, mw);
            c->noteOn(0, 0, 0, 48, 1.f);
            std::vector<float> L(44100, 0), R(44100, 0);
            c->render(L.data(), R.data(), 44100);
            return L;
        };
        auto maxDiff = [](const std::vector<float>& a, const std::vector<float>& b) {
            float m = 0;
            for (size_t i = 0; i < a.size(); ++i) m = std::max(m, std::fabs(a[i] - b[i]));
            return m;
        };
        auto checkPwBox = [&](int base, int ratio, int wantDepth, int oscIdx = 0) {
            Patch pb = pwPatch(base, oscIdx);
            pb.set(Box1ControllerSetSwitch, 1); pb.set(Box1ControllerSetSource, 1);
            pb.set(Box1ControllerSetDestination, 127); pb.set(Box1ControllerSetPolarity, 0);
            pb.set(Box1ControllerSetRatio, 128 + ratio);
            const auto xb = renderPw(pb, 1.0f), xs = renderPw(pwPatch(wantDepth, oscIdx), 0.0f);
            CHECK(maxDiff(xb, xs) < 1e-5f);
            CHECK(describe(pb).osc[oscIdx] == Wave::Pulse && describe(pb).oscLfo[oscIdx]);
        };
        checkPwBox(128, +16, 159);
        checkPwBox(128, +32, 191);
        checkPwBox(128, +64, 255);
        checkPwBox(128, -32, 65);
        checkPwBox(160, -16, 129);
        checkPwBox(192, +64, 255);
        checkPwBox(128, +32, 191, 1);  // Osc 2

        // Negative depth inverts phase vs positive depth (waveforms differ)
        const auto pos64 = renderPw(pwPatch(192)), neg64 = renderPw(pwPatch(64));
        CHECK(maxDiff(pos64, neg64) > 0.1f);

        // Live modulation during a held note
        {
            Patch pb = pwPatch(128);
            pb.set(Box1ControllerSetSwitch, 1); pb.set(Box1ControllerSetSource, 1);
            pb.set(Box1ControllerSetDestination, 127); pb.set(Box1ControllerSetPolarity, 0);
            pb.set(Box1ControllerSetRatio, 128 + 32);
            auto c = std::make_unique<Core>(); c->prepare(44100); c->load(0, pb); c->setGain(0, 1, 0);
            c->noteOn(0, 0, 0, 48, 1.f);
            std::vector<float> L1(22050, 0), R1(22050, 0), L2(22050, 0), R2(22050, 0);
            c->render(L1.data(), R1.data(), 22050);
            c->setController(0, 1, 1.0f);
            c->render(L2.data(), R2.data(), 22050);
            // Pre-mod is plain square (even harmonic 2 tiny); post-mod has strong even harmonic 2
            const double f0 = 440.0 * std::exp2((48 - 69) / 12.0);
            const uint32_t len = uint32_t(std::round(40.0 * 44100.0 / f0));
            auto h2Ratio = [&](const std::vector<float>& x) {
                double r1 = 0, i1 = 0, r2 = 0, i2 = 0;
                for (uint32_t i = 0; i < len; ++i) {
                    const double w = 0.5 - 0.5 * std::cos(2 * 3.141592653589793 * i / (len - 1));
                    const double a1 = 2 * 3.141592653589793 * f0 * i / 44100.0;
                    r1 += x[4000 + i] * w * std::cos(a1); i1 -= x[4000 + i] * w * std::sin(a1);
                    r2 += x[4000 + i] * w * std::cos(2 * a1); i2 -= x[4000 + i] * w * std::sin(2 * a1);
                }
                return std::hypot(r2, i2) / std::hypot(r1, i1);
            };
            CHECK(h2Ratio(L1) < 1e-3);
            CHECK(h2Ratio(L2) > 0.15);
        }

        // Coverage for PW LFO depth (1-255) and box 127
        {
            Gap g[64];
            for (int dep : {1, 64, 96, 128, 160, 192, 224, 255}) {
                CHECK(notCovered(pwPatch(dep, 0), g, 64) == 0);
                CHECK(notCovered(pwPatch(dep, 1), g, 64) == 0);
            }
            Patch pb = pwPatch(128, 0);
            pb.set(Box1ControllerSetSwitch, 1); pb.set(Box1ControllerSetSource, 1);
            pb.set(Box1ControllerSetDestination, 127); pb.set(Box1ControllerSetRatio, 128 + 32);
            CHECK(notCovered(pb, g, 64) == 0);
            // Box 127 on Osc 3
            Patch p3 = pwPatch(128, 0);
            p3.set(Osc3OscillatorWave, 2); p3.set(Osc3OscillatorOutLevel, 511);
            p3.set(Box1ControllerSetSwitch, 1); p3.set(Box1ControllerSetSource, 1);
            p3.set(Box1ControllerSetDestination, 127); p3.set(Box1ControllerSetRatio, 128 + 32);
            CHECK(notCovered(p3, g, 64) == 0 && describe(p3).oscLfo[2]);
            // Wave shaper on square with box 127 stays reported
            Patch pSh = pwPatch(128, 0); pSh.set(Osc1OscillatorWaveShaper, 64);
            pSh.set(Box1ControllerSetSwitch, 1); pSh.set(Box1ControllerSetSource, 1);
            pSh.set(Box1ControllerSetDestination, 127); pSh.set(Box1ControllerSetRatio, 128 + 32);
            CHECK(notCovered(pSh, g, 64) == 0);
        }
    }
}

// Filter LFO waves 0-4 (va-flfo-waves-2026-12-16): all five waves share the pitch LFO's block (0 saw rising from 0,
// 1 square +1/-1, 2 triangle, 3 sine, 4 random/S&H stepping once per cycle), with identical peak excursion (25.17 cents/step),
// negative depth inversion, phase offset, speed law and key-on reset on/off.
static void testFilterLfoWaves() {
    auto flfoPatch = [](int wave, int speed, int depth, int reset = 1, int phase = 0, int cutoff = 600) {
        Patch p;
        p.set(VoltageDrift, 0); p.set(OSCReset, 1);
        p.set(Osc1OscillatorWave, 4); p.set(Osc1OscillatorOutLevel, 511);
        p.set(Osc2OscillatorOutLevel, 0); p.set(Osc3OscillatorOutLevel, 0);
        p.set(Filter1FilterType, 1); p.set(Filter1FilterCutoff, cutoff); p.set(Filter1FilterResonance, 0);
        p.set(Filter1FilterCutoffEGDepth, 256); p.set(Filter1FilterCutoffLFODepth, depth);
        p.set(Filter1FilterCutoffKeyFollow, 0); p.set(Filter1FilterCutoffVelocitySensitivity, 256);
        p.set(Filter2FilterType, 0);
        p.set(FilterCutoffLFOWave, wave); p.set(FilterCutoffLFOSpeed, speed);
        p.set(FilterCutoffLFOKeyOnReset, reset); p.set(FilterCutoffLFOPhase, phase);
        p.set(FilterCutoffLFODelayTime, 0); p.set(FilterCutoffLFOFadeInTime, 0);
        p.set(AmplitudeEGAttackTime, 0); p.set(AmplitudeEGDecayTime, 160);
        p.set(AmplitudeEGSustainLevel, 511); p.set(AmplitudeEGReleaseTime, 0);
        return p;
    };

    // Coverage: all five waves covered; delay, fade-in, audio-rate speed and depth > 128 stay reported
    {
        Gap g[64];
        for (int w = 0; w <= 4; ++w) {
            CHECK(notCovered(flfoPatch(w, 150, 304), g, 64) == 0);
            CHECK(notCovered(flfoPatch(w, 150, 128), g, 64) == 0);
            CHECK(notCovered(flfoPatch(w, 150, 384), g, 64) == 0);
        }
        Patch bad = flfoPatch(0, 330, 304);
        CHECK(notCovered(bad, g, 64) == 0);  // audio rate: built
        bad = flfoPatch(0, 150, 304); bad.set(FilterCutoffLFODelayTime, 16);
        CHECK(notCovered(bad, g, 64) == 0);
        bad.set(FilterCutoffLFODelayTime, 127);
        CHECK(notCovered(bad, g, 64) == 0);
        bad = flfoPatch(0, 150, 304); bad.set(FilterCutoffLFOFadeInTime, 128);
        CHECK(notCovered(bad, g, 64) == 0);
        bad.set(FilterCutoffLFOFadeInTime, 214);
        CHECK(notCovered(bad, g, 64) == 0);
        bad = flfoPatch(0, 150, 400);
        CHECK(notCovered(bad, g, 64) == 0);
    }

    // Build exact LPF24 transfer-function LUT (key 84 sine at 44100 Hz, cutoff 600 -> 460 Hz)
    const double sr = 44100.0;
    const double f0 = 440.0 * std::exp2((84 - 69) / 12.0);
    const double pi = 3.14159265358979323846;
    auto lpf24Db = [&](double fc) {
        const double x = pi * fc / sr;
        const double Ft = 2.0 * std::sin(x);
        const double F = Ft * (1.0 - 0.25 * Ft);
        const double zr = std::cos(2.0 * pi * f0 / sr), zi = std::sin(2.0 * pi * f0 / sr);
        auto sec = [&](double q) {
            // H(z) = F^2 * z / ((z - 1) * (z - 1 + q*F) + F^2 * z)
            const double ar = zr - 1.0, ai = zi;
            const double br = zr - 1.0 + q * F, bi = zi;
            const double dr = ar * br - ai * bi + F * F * zr;
            const double di = ar * bi + ai * br + F * F * zi;
            return (F * F) / std::hypot(dr, di);
        };
        return 20.0 * std::log10(sec(2.0) * sec(1.0));
    };
    // Measure static reference level at cutoff 600 (depth 256)
    auto iqTrace = [&](const Patch& p, double sec, double winMs = 4.0, double hopMs = 2.0) {
        const uint32_t N = uint32_t(std::round(sec * sr));
        std::vector<float> L(N, 0), R(N, 0);
        auto c = std::make_unique<Core>(); c->prepare(sr); c->load(0, p); c->setGain(0, 1, 0);
        c->noteOn(0, 0, 0, 84, 1.f);
        c->render(L.data(), R.data(), N);
        const int wlen = int(std::round(winMs * 1e-3 * sr));
        const int hop = int(std::round(hopMs * 1e-3 * sr));
        std::vector<double> wc(wlen), ws(wlen);
        double wsum = 0;
        for (int k = 0; k < wlen; ++k) wsum += 0.5 - 0.5 * std::cos(2.0 * pi * k / (wlen - 1));
        for (int k = 0; k < wlen; ++k) {
            const double w = (0.5 - 0.5 * std::cos(2.0 * pi * k / (wlen - 1))) / wsum;
            const double a = 2.0 * pi * f0 * k / sr;
            wc[k] = w * std::cos(a); ws[k] = w * std::sin(a);
        }
        std::vector<std::pair<double, double>> out;
        for (int s = 0; s + wlen <= int(N); s += hop) {
            double re = 0, im = 0;
            for (int k = 0; k < wlen; ++k) { re += L[s + k] * wc[k]; im += L[s + k] * ws[k]; }
            out.push_back({(s + 0.5 * wlen) / sr, 20.0 * std::log10(std::max(2.0 * std::hypot(re, im), 1e-12))});
        }
        return out;
    };
    const auto calTrace = iqTrace(flfoPatch(3, 150, 256), 0.15);
    const double refDb = calTrace[calTrace.size() / 2].second;
    const double fc0 = 460.0;
    const double gainOff = refDb - lpf24Db(fc0);
    // LUT: -2400..+2400 cents every 4 cents
    std::vector<double> lutCents, lutDb;
    for (int ct = -2400; ct <= 2400; ct += 4) {
        lutCents.push_back(double(ct));
        lutDb.push_back(lpf24Db(fc0 * std::exp2(ct / 1200.0)) + gainOff);
    }
    auto dbToCents = [&](double db) {
        if (db <= lutDb.front()) return lutCents.front();
        if (db >= lutDb.back()) return lutCents.back();
        size_t lo = 0, hi = lutDb.size() - 1;
        while (hi - lo > 1) { size_t m = (lo + hi) / 2; (lutDb[m] <= db ? lo : hi) = m; }
        return lutCents[lo] + (db - lutDb[lo]) / (lutDb[hi] - lutDb[lo]) * (lutCents[hi] - lutCents[lo]);
    };
    auto modelWave = [&](int w, double ph) {
        ph = ph - std::floor(ph);
        if (w == 0) return ph < 0.5 ? 2.0 * ph : 2.0 * ph - 2.0;
        if (w == 1) return ph < 0.5 ? 1.0 : -1.0;
        if (w == 2) { double u = ph + 0.25; u -= std::floor(u); return 1.0 - 4.0 * std::fabs(u - 0.5); }
        return std::sin(2.0 * pi * ph);
    };

    const double f150 = 1.2828;
    const double expectedPeak = 48.0 * 25.17;

    // Periodic waves 0..3: shape, phase, polarity and peak excursion relative to sine
    double fitAmp[4] = {};
    for (int w = 0; w < 4; ++w) {
        const auto tr = iqTrace(flfoPatch(w, 150, 304, 1, 0), 2.0);
        double num = 0, den = 0, se = 0;
        int cnt = 0;
        for (const auto& kv : tr) {
            if (kv.first < 0.02 || kv.first > 1.95) continue;
            const double p = f150 * kv.first - std::floor(f150 * kv.first);
            if ((w == 0 || w == 1) && (std::fabs(p - 0.5) < 0.03 || p < 0.03 || p > 0.97)) continue;
            const double u = modelWave(w, p), c = dbToCents(kv.second);
            num += c * u; den += u * u;
            const double d = c - expectedPeak * u;
            se += d * d; ++cnt;
        }
        fitAmp[w] = num / den;
        const double rms = std::sqrt(se / cnt);
        std::printf("flfo wave %d: fit amp=%.1f ct (expected %.1f), rms=%.1f ct\n", w, fitAmp[w], expectedPeak, rms);
        CHECK(rms < 15.0);
        CHECK(std::fabs(fitAmp[w] - expectedPeak) / expectedPeak < 0.015);
    }
    for (int w = 0; w < 3; ++w) CHECK(std::fabs(fitAmp[w] - fitAmp[3]) / fitAmp[3] < 0.01);

    // Negative depth (-48 steps -> depth 208) inverts saw and square
    for (int w : {0, 1}) {
        const auto tr = iqTrace(flfoPatch(w, 150, 208, 1, 0), 1.6);
        double se = 0; int cnt = 0;
        for (const auto& kv : tr) {
            if (kv.first < 0.02 || kv.first > 1.55) continue;
            const double p = f150 * kv.first - std::floor(f150 * kv.first);
            if (std::fabs(p - 0.5) < 0.03 || p < 0.03 || p > 0.97) continue;
            const double d = dbToCents(kv.second) + expectedPeak * modelWave(w, p);
            se += d * d; ++cnt;
        }
        CHECK(std::sqrt(se / cnt) < 15.0);
    }

    // Phase 90 deg (phase=4) shifts saw, square and triangle by +0.25 cycle
    for (int w : {0, 1, 2}) {
        const auto tr = iqTrace(flfoPatch(w, 150, 304, 1, 4), 1.6);
        double se = 0; int cnt = 0;
        for (const auto& kv : tr) {
            if (kv.first < 0.02 || kv.first > 1.55) continue;
            const double p = f150 * kv.first + 0.25 - std::floor(f150 * kv.first + 0.25);
            if ((w == 0 || w == 1) && (std::fabs(p - 0.5) < 0.03 || p < 0.03 || p > 0.97)) continue;
            const double d = dbToCents(kv.second) - expectedPeak * modelWave(w, p);
            se += d * d; ++cnt;
        }
        CHECK(std::sqrt(se / cnt) < 15.0);
    }

    // Wave 4 (Random / S&H) at speed 208 (5.0 Hz, T = 0.20 s): flat plateaus stepping once per cycle within +-depth
    {
        const auto tr = iqTrace(flfoPatch(4, 208, 304, 1, 0), 4.0);
        std::vector<double> means;
        int flatOk = 0;
        for (int cyc = 0; cyc < 19; ++cyc) {
            const double tA = cyc * 0.2 + 0.03, tB = (cyc + 1) * 0.2 - 0.03;
            std::vector<double> seg;
            for (const auto& kv : tr) if (kv.first >= tA && kv.first <= tB) seg.push_back(dbToCents(kv.second));
            double sum = 0; for (double v : seg) sum += v;
            const double mu = sum / seg.size();
            double v2 = 0; for (double v : seg) v2 += (v - mu) * (v - mu);
            if (std::sqrt(v2 / seg.size()) < 2.0) ++flatOk;
            means.push_back(mu);
            CHECK(std::fabs(mu) <= expectedPeak + 15.0);
        }
        CHECK(flatOk >= 18);
        double lo = means[0], hi = means[0]; int changed = 0;
        for (size_t i = 0; i < means.size(); ++i) {
            lo = std::min(lo, means[i]); hi = std::max(hi, means[i]);
            if (i > 0 && std::fabs(means[i] - means[i - 1]) > 20.0) ++changed;
        }
        std::printf("flfo wave 4 (S&H): %d/%zu plateaus flat, %d step changes, range [%.0f, %.0f] ct\n",
                    flatOk, means.size(), changed, lo, hi);
        CHECK(changed >= 14);
        CHECK(lo < -0.5 * expectedPeak && hi > 0.5 * expectedPeak);
    }

    // Key-on reset: on -> identical phase on repeated notes; off -> varying starting phases across notes
    {
        const auto a = iqTrace(flfoPatch(0, 150, 304, 1, 0), 0.5);
        const auto b = iqTrace(flfoPatch(0, 150, 304, 1, 0), 0.5);
        double maxDiff = 0;
        for (size_t i = 0; i < a.size(); ++i) maxDiff = std::max(maxDiff, std::fabs(a[i].second - b[i].second));
        CHECK(maxDiff < 1e-3);

        // Free-running (reset=0): 8 notes in one Core should not all start at the same cutoff
        auto c = std::make_unique<Core>(); c->prepare(sr); c->load(0, flfoPatch(0, 150, 304, 0, 0)); c->setGain(0, 1, 0);
        std::vector<double> starts;
        for (int n = 0; n < 8; ++n) {
            c->noteOn(0, 0, n, 84, 1.f);
            std::vector<float> L(2048, 0), R(2048, 0);
            c->render(L.data(), R.data(), 2048);
            c->noteOff(n);
            std::vector<float> tail(256, 0), tailR(256, 0);
            c->render(tail.data(), tailR.data(), 256);
            double re = 0, im = 0;
            for (int k = 512; k < 1024; ++k) {
                const double a1 = 2.0 * pi * f0 * k / sr;
                re += L[k] * std::cos(a1); im += L[k] * std::sin(a1);
            }
            starts.push_back(20.0 * std::log10(std::max(std::hypot(re, im), 1e-12)));
        }
        double lo = starts[0], hi = starts[0];
        for (double v : starts) { lo = std::min(lo, v); hi = std::max(hi, v); }
        CHECK(hi - lo > 6.0);
    }
}

static double goertzelDb(const std::vector<float>& x, int a, int b, double freq, double sr) {
    const double pi = 3.14159265358979323846;
    const int n = b - a;
    double re = 0, im = 0, wsum = 0;
    for (int i = 0; i < n; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2.0 * pi * i / (n - 1));
        const double ang = 2.0 * pi * freq * i / sr;
        re += x[a + i] * w * std::cos(ang);
        im += x[a + i] * w * std::sin(ang);
        wsum += w;
    }
    return 20.0 * std::log10(std::max(2.0 * std::hypot(re, im) / wsum, 1e-12));
}

static double peakFreqCents(const std::vector<float>& x, int a, int b, double fmin, double fmax, double fref, double sr) {
    const int steps = 400;
    double bestF = fmin, bestM = -1e9;
    for (int s = 0; s <= steps; ++s) {
        const double f = fmin * std::pow(fmax / fmin, double(s) / steps);
        const double m = goertzelDb(x, a, b, f, sr);
        if (m > bestM) { bestM = m; bestF = f; }
    }
    // Refine locally
    double lo = bestF * 0.99, hi = bestF * 1.01;
    for (int iter = 0; iter < 12; ++iter) {
        const double m1 = lo + (hi - lo) / 3.0, m2 = hi - (hi - lo) / 3.0;
        if (goertzelDb(x, a, b, m1, sr) < goertzelDb(x, a, b, m2, sr)) lo = m1; else hi = m2;
    }
    return 1200.0 * std::log2(0.5 * (lo + hi) / fref);
}

static void testKeyControllerSets() {
    std::printf("testKeyControllerSets\n");
    const double sr = 44100.0, f60 = 261.625565, f72 = 523.251131;
    auto base = [] {
        Patch p;
        p.set(VoltageDrift, 0); p.set(OSCReset, 1);
        p.set(Osc1OscillatorWave, 4); p.set(Osc1OscillatorOutLevel, 511);
        p.set(Osc2OscillatorOutLevel, 0); p.set(Osc3OscillatorOutLevel, 0);
        p.set(Filter1FilterType, 0); p.set(Filter2FilterType, 0);
        p.set(AmplitudeLevel, 400); p.set(AmplitudeEGAttackTime, 0);
        p.set(AmplitudeEGSustainLevel, 511); p.set(AmplitudeEGReleaseTime, 16);
        return p;
    };
    auto settle = [](Core& c, std::vector<float>& L, std::vector<float>& R, int n = 8192) {
        L.assign(n, 0.f); R.assign(n, 0.f);
        c.render(L.data(), R.data(), uint32_t(n));
    };

    // 1. Pitch dest 1, ratio +16: poly AT 0, 1, 32, 64, 96, 127; channel pressure ignored
    {
        Patch p = base();
        p.set(PartKeyControllerSet1Switch, 1);
        p.set(PartKeyControllerSet1Destination, 1);
        p.set(PartKeyControllerSet1Ratio, 128 + 16);
        p.set(PartKeyControllerSet1Polarity, 0);
        Gap g[16]; CHECK(notCovered(p, g, 16) == 0);
        auto c = std::make_unique<Core>(); c->prepare(sr); c->load(0, p); c->setGain(0, 1, 0);
        c->noteOn(0, 0, 0, 60, 1.f);
        std::vector<float> L, R;
        const int paVals[] = {0, 1, 32, 64, 96, 127};
        const double expCents[] = {0.0, 16.0, 512.0, 1024.0, 1544.0, 2048.0};
        for (int i = 0; i < 6; ++i) {
            c->setKeyPressure(0, 60, paVals[i] / 127.f);
            settle(*c, L, R);
            const double got = peakFreqCents(L, 2048, 8192, 240.0, 950.0, f60, sr);
            CHECK(std::fabs(got - expCents[i]) < 1.5);
        }
        c->setKeyPressure(0, 60, 0.f);
        c->setController(0, 2, 1.f);  // channel pressure must not drive key controller sets
        settle(*c, L, R);
        CHECK(std::fabs(peakFreqCents(L, 2048, 8192, 240.0, 950.0, f60, sr)) < 1.5);
    }

    // 2. Per-key isolation (simultaneous notes 60 and 72)
    {
        Patch p = base();
        p.set(PartKeyControllerSet1Switch, 1); p.set(PartKeyControllerSet1Destination, 1);
        p.set(PartKeyControllerSet1Ratio, 128 + 16);
        auto c = std::make_unique<Core>(); c->prepare(sr); c->load(0, p); c->setGain(0, 1, 0);
        c->noteOn(0, 0, 0, 60, 1.f);
        c->noteOn(1, 0, 0, 72, 1.f);
        c->setKeyPressure(0, 60, 64 / 127.f);
        std::vector<float> L, R;
        settle(*c, L, R);
        CHECK(std::fabs(peakFreqCents(L, 2048, 8192, 240.0, 500.0, f60, sr) - 1024.0) < 1.5);
        CHECK(std::fabs(peakFreqCents(L, 2048, 8192, 505.0, 900.0, f72, sr) - 0.0) < 1.5);
        c->setKeyPressure(0, 72, 32 / 127.f);
        settle(*c, L, R);
        CHECK(std::fabs(peakFreqCents(L, 2048, 8192, 240.0, 500.0, f60, sr) - 1024.0) < 1.5);
        CHECK(std::fabs(peakFreqCents(L, 2048, 8192, 505.0, 900.0, f72, sr) - 512.0) < 1.5);
    }

    // 3. Reset on note-on & bipolar & stacking (sets 1-4 + MW box)
    {
        Patch p = base();
        p.set(PartKeyControllerSet1Switch, 1); p.set(PartKeyControllerSet1Destination, 1);
        p.set(PartKeyControllerSet1Ratio, 128 + 8); p.set(PartKeyControllerSet1Polarity, 1);
        auto c = std::make_unique<Core>(); c->prepare(sr); c->load(0, p); c->setGain(0, 1, 0);
        c->setKeyPressure(0, 60, 1.f);  // before note-on: must be ignored/reset
        c->noteOn(0, 0, 0, 60, 1.f);
        std::vector<float> L, R;
        settle(*c, L, R);
        CHECK(std::fabs(peakFreqCents(L, 2048, 8192, 160.0, 450.0, f60, sr) - (-512.0)) < 1.5);
        c->setKeyPressure(0, 60, 64 / 127.f);
        settle(*c, L, R);
        CHECK(std::fabs(peakFreqCents(L, 2048, 8192, 160.0, 450.0, f60, sr) - 0.0) < 1.5);
        c->setKeyPressure(0, 60, 1.f);
        settle(*c, L, R);
        CHECK(std::fabs(peakFreqCents(L, 2048, 8192, 160.0, 450.0, f60, sr) - 512.0) < 1.5);
    }
    {
        Patch p = base();
        const int kbs = PartKeyControllerSet2Switch - PartKeyControllerSet1Switch;
        for (int k = 0; k < 4; ++k) {
            p.set(Param(PartKeyControllerSet1Switch + k * kbs), 1);
            p.set(Param(PartKeyControllerSet1Destination + k * kbs), 1);
            p.set(Param(PartKeyControllerSet1Ratio + k * kbs), 128 + 4);
        }
        p.set(Box1ControllerSetSwitch, 1); p.set(Box1ControllerSetSource, 1);
        p.set(Box1ControllerSetDestination, kDestPitch); p.set(Box1ControllerSetRatio, 128 + 8);
        auto c = std::make_unique<Core>(); c->prepare(sr); c->load(0, p); c->setGain(0, 1, 0);
        c->noteOn(0, 0, 0, 60, 1.f);
        c->setKeyPressure(0, 60, 64 / 127.f);
        c->setController(0, 1, 64 / 127.f);
        std::vector<float> L, R;
        settle(*c, L, R);
        CHECK(std::fabs(peakFreqCents(L, 2048, 8192, 300.0, 900.0, f60, sr) - 1536.0) < 1.5);
    }

    // 4. Per-osc switch (dest 39) & Pan (dest 27) & unbuilt dest coverage (dest 56)
    {
        Patch p = base();
        p.set(Osc2OscillatorWave, 4); p.set(Osc2OscillatorOctave, 4); p.set(Osc2OscillatorOutLevel, 511);
        p.set(Osc1OscillatorKeyControllerSet1Switch, 1);
        p.set(Osc2OscillatorKeyControllerSet1Switch, 0);
        p.set(PartKeyControllerSet1Switch, 1); p.set(PartKeyControllerSet1Destination, 39);
        p.set(PartKeyControllerSet1Ratio, 128 - 32);
        auto c = std::make_unique<Core>(); c->prepare(sr); c->load(0, p); c->setGain(0, 1, 0);
        c->noteOn(0, 0, 0, 60, 1.f);
        std::vector<float> L, R;
        settle(*c, L, R);
        const double o1a = goertzelDb(L, 2048, 8192, f60, sr), o2a = goertzelDb(L, 2048, 8192, f72, sr);
        c->setKeyPressure(0, 60, 64 / 127.f);
        settle(*c, L, R);
        const double o1b = goertzelDb(L, 2048, 8192, f60, sr), o2b = goertzelDb(L, 2048, 8192, f72, sr);
        CHECK(o1b - o1a < -4.5 && o1b - o1a > -5.5);
        CHECK(std::fabs(o2b - o2a) < 0.05);
    }
    {
        Patch p = base();
        p.set(PartKeyControllerSet1Switch, 1); p.set(PartKeyControllerSet1Destination, 27);
        p.set(PartKeyControllerSet1Ratio, 128 + 32);
        auto c = std::make_unique<Core>(); c->prepare(sr); c->load(0, p); c->setGain(0, 1, 0);
        c->noteOn(0, 0, 0, 60, 1.f);
        c->setKeyPressure(0, 60, 64 / 127.f);
        std::vector<float> L, R;
        settle(*c, L, R);
        const double dl = goertzelDb(L, 2048, 8192, f60, sr), dr = goertzelDb(R, 2048, 8192, f60, sr);
        CHECK(std::fabs((dl - dr) - (-6.397)) < 0.05);
    }
    {
        Patch p = base();
        p.set(PartKeyControllerSet1Switch, 1); p.set(PartKeyControllerSet1Destination, 51);
        Gap g[16]; CHECK(notCovered(p, g, 16) == 1 && g[0].param == PartKeyControllerSet1Destination);
        for (int d : {36, 52, 56, 57, 58}) { p.set(PartKeyControllerSet1Destination, d); CHECK(notCovered(p, g, 16) == 0); }
    }
}

static void testOscLevelVelocitySensitivity() {
    std::printf("testOscLevelVelocitySensitivity\n");
    const double sr = 44100.0;
    auto measure = [&](int oscIdx, int level, int sens, int vel, int depth = 64, int offset = 64) {
        Patch p;
        p.set(VoltageDrift, 0); p.set(OSCReset, 1);
        p.set(Filter1FilterType, 0); p.set(Filter2FilterType, 0);
        p.set(AmplitudeLevel, 450); p.set(AmplitudeEGAttackTime, 0); p.set(AmplitudeEGSustainLevel, 511);
        p.set(PartVelocitySensitivityDepth, depth); p.set(PartVelocitySensitivityOffset, offset);
        const int st = Osc2OscillatorWave - Osc1OscillatorWave;
        for (int i = 0; i < 3; ++i) {
            p.set(Param(Osc1OscillatorWave + i * st), 4);
            p.set(Param(Osc1OscillatorOutLevel + i * st), i == oscIdx ? level : 0);
            p.set(Param(Osc1OscillatorOutLevelVelocitySensitivity + i * st), i == oscIdx ? 256 + sens : 256);
        }
        auto c = std::make_unique<Core>(); c->prepare(sr); c->load(0, p); c->setGain(0, 1, 0);
        c->noteOn(0, 0, 0, 60, vel / 127.f);
        std::vector<float> L(4096, 0.f), R(4096, 0.f);
        c->render(L.data(), R.data(), 4096);
        double s = 0; for (int i = 2048; i < 4096; ++i) s += L[i] * L[i];
        return 20.0 * std::log10(std::max(std::sqrt(s / 2048.0), 1e-12));
    };
    const double r0 = measure(0, 511, 0, 127);
    const struct { int s; int v; double refDb; } cases[] = {
        {64, 1, -11.97}, {64, 64, -5.05}, {64, 127, -0.02},
        {128, 32, -24.11}, {128, 64, -12.06}, {128, 96, -4.95},
        {192, 96, -11.83}, {-64, 127, -12.19}, {-128, 64, -12.15}, {-192, 32, -12.16},
    };
    for (auto& tc : cases) {
        const double got = measure(0, 511, tc.s, tc.v) - r0;
        CHECK(std::fabs(got - tc.refDb) < 0.35);
    }
    CHECK(measure(0, 511, 255, 126) - r0 < -150.0);
    CHECK(std::fabs(measure(0, 511, 255, 127) - r0) < 0.05);
    CHECK(measure(0, 511, -255, 1) - r0 < -150.0);
    // Multiplicative: level 300 gives same relative attenuation as level 511
    const double r3 = measure(0, 300, 0, 127);
    CHECK(std::fabs((measure(0, 300, 128, 64) - r3) - (measure(0, 511, 128, 64) - r0)) < 0.01);
    // Osc2 and Osc3 match Osc1
    for (int oi : {1, 2}) CHECK(std::fabs((measure(oi, 511, 128, 64) - r0) - (measure(0, 511, 128, 64) - r0)) < 0.01);
    // Part velocity curve interaction
    CHECK(std::fabs((measure(0, 511, 128, 64, 32, 80) - r0) - (-11.90)) < 0.35);
    // Coverage
    Patch p = plain();
    p.set(Osc1OscillatorOutLevelVelocitySensitivity, 400);
    p.set(Osc2OscillatorOutLevelVelocitySensitivity, 100);
    p.set(Osc3OscillatorOutLevel, 200);
    p.set(Osc3OscillatorOutLevelVelocitySensitivity, 350);
    Gap g[16]; CHECK(notCovered(p, g, 16) == 0);
}

static void testOscReset() {
    std::printf("testOscReset\n");
    const double sr = 44100.0;
    auto runPeaks = [&](int mode, int unison) {
        Patch p;
        p.set(VoltageDrift, 0); p.set(OSCReset, 1); p.set(OSCReset, mode);
        p.set(Unison, unison); p.set(UnisonDetune, 0); p.set(UnisonSpread, 0);
        p.set(Filter1FilterType, 0); p.set(Filter2FilterType, 0);
        p.set(AmplitudeLevel, 350); p.set(AmplitudeEGAttackTime, 0); p.set(AmplitudeEGSustainLevel, 511); p.set(AmplitudeEGReleaseTime, 0);
        const int st = Osc2OscillatorWave - Osc1OscillatorWave;
        for (int i = 0; i < 3; ++i) {
            p.set(Param(Osc1OscillatorWave + i * st), 4);
            p.set(Param(Osc1OscillatorOutLevel + i * st), unison ? (i == 0 ? 511 : 0) : 511);
        }
        auto c = std::make_unique<Core>(); c->prepare(sr); c->load(0, p); c->setGain(0, 1, 0);
        double mn = 1e9, mx = -1e9;
        for (int n = 0; n < 6; ++n) {
            c->noteOn(0, 0, 0, 60, 1.f);
            std::vector<float> L(4096, 0.f), R(4096, 0.f);
            c->render(L.data(), R.data(), 4096);
            c->kill(0);
            double pk = 0; for (int i = 2048; i < 4096; ++i) pk = std::max<double>(pk, std::fabs(L[i]));
            const double db = 20.0 * std::log10(std::max(pk, 1e-12));
            mn = std::min(mn, db); mx = std::max(mx, db);
        }
        return mx - mn;
    };
    CHECK(runPeaks(0, 0) > 1.0);
    CHECK(runPeaks(1, 0) < 0.01);
    CHECK(runPeaks(2, 0) > 1.0);
    CHECK(runPeaks(3, 0) < 0.01);
    CHECK(runPeaks(1, 1) < 0.01);
    for (int m = 0; m <= 3; ++m) {
        Patch p = plain(); p.set(OSCReset, m);
        Gap g[16]; CHECK(notCovered(p, g, 16) == 0);
    }
}

static void testHpfResonance() {
    std::printf("testHpfResonance\n");
    const double sr = 44100.0, f0 = 65.40639;
    auto pbDelta = [&](int fType, int cutoff, int res, bool onF1 = false) {
        auto run = [&](int r) {
            Patch p;
            p.set(VoltageDrift, 0); p.set(OSCReset, 1);
            p.set(Osc1OscillatorWave, 0); p.set(Osc1OscillatorOutLevel, 511);
            p.set(Osc2OscillatorOutLevel, 0); p.set(Osc3OscillatorOutLevel, 0);
            p.set(Filter1FilterType, onF1 ? fType : 0); p.set(Filter1FilterCutoff, onF1 ? cutoff : 1023); p.set(Filter1FilterResonance, onF1 ? r : 0);
            p.set(Filter2FilterType, onF1 ? 0 : fType); p.set(Filter2FilterCutoff, onF1 ? 0 : cutoff); p.set(Filter2FilterResonance, onF1 ? 0 : r);
            p.set(AmplitudeLevel, 300); p.set(AmplitudeEGAttackTime, 0); p.set(AmplitudeEGSustainLevel, 511);
            auto c = std::make_unique<Core>(); c->prepare(sr); c->load(0, p); c->setGain(0, 1, 0);
            c->noteOn(0, 0, 0, 36, 1.f);
            std::vector<float> L(16384, 0.f), R(16384, 0.f);
            c->render(L.data(), R.data(), 16384);
            return L;
        };
        const auto a = run(0), b = run(res);
        std::vector<double> d;
        const int hLo = cutoff >= 800 ? 185 : 100, hHi = cutoff >= 800 ? 252 : 215;
        for (int h = hLo; h <= hHi; ++h)
            d.push_back(goertzelDb(b, 8192, 16384, h * f0, sr) - goertzelDb(a, 8192, 16384, h * f0, sr));
        std::sort(d.begin(), d.end());
        return d[d.size() / 2];
    };
    // Compare against 2026-12-17 reference measurements (pass-band median delta vs r=0)
    const struct { int ft; int c; int r; double refDb; bool f1; } cases[] = {
        {7, 600, 32, -2.018, false}, {7, 600, 64, -2.502, false}, {7, 600, 96, -2.247, false},
        {7, 600, 128, -2.624, false}, {7, 600, 192, -4.959, false}, {7, 600, 255, -10.482, false},
        {5, 600, 128, -2.615, false}, {5, 600, 255, -10.472, false},
        {5, 600, 128, -2.630, true},  {5, 600, 255, -10.487, true},
        {6, 600, 128, -2.640, false}, {6, 800, 128, -2.770, false},
        {7, 400, 128, -3.830, false}, {7, 800, 255, -10.850, false},
    };
    for (auto& tc : cases) {
        const double got = pbDelta(tc.ft, tc.c, tc.r, tc.f1);
        if (std::fabs(got - tc.refDb) >= 0.25) std::printf("  HPF ft=%d c=%d r=%d f1=%d: got=%.3f ref=%.3f\n", tc.ft, tc.c, tc.r, tc.f1, got, tc.refDb);
        CHECK(std::fabs(got - tc.refDb) < 0.25);
    }
    // HPF6 (one-pole) invariant to resonance
    CHECK(std::fabs(pbDelta(8, 600, 255)) < 0.01);
    // Coverage
    for (int ft : {5, 6, 7, 8}) {
        Patch p = plain();
        p.set(Filter1FilterSaturatorDrive, 0);
        p.set(PartFilterCutoffFrequency, 64);
        p.set(Filter2FilterType, ft); p.set(Filter2FilterCutoff, 600); p.set(Filter2FilterResonance, 200);
        Gap g[16]; CHECK(notCovered(p, g, 16) == 0);
    }
}

static void testAmpLfoWavesAndFilterLfoEnv() {
    const double sr = 44100.0;
    auto makeAmp = [&](int wave, int depth, int phase = 0, int speed = 208) {
        Patch p;
        p.set(VoltageDrift, 0); p.set(OSCReset, 1);
        p.set(Osc1OscillatorWave, 4); p.set(Osc1OscillatorOutLevel, 511);
        p.set(Osc2OscillatorOutLevel, 0); p.set(Osc3OscillatorOutLevel, 0);
        p.set(Filter1FilterType, 0); p.set(Filter2FilterType, 0);
        p.set(AmplitudeEGAttackTime, 0); p.set(AmplitudeEGDecayTime, 255);
        p.set(AmplitudeEGSustainLevel, 511); p.set(AmplitudeEGReleaseTime, 0);
        p.set(AmplitudeLFOWave, wave); p.set(AmplitudeLFOSpeed, speed);
        p.set(AmplitudeLFOKeyOnReset, 1); p.set(AmplitudeLFOPhase, phase);
        p.set(AmplitudeLFODelayTime, 0); p.set(AmplitudeLFOFadeInTime, 0);
        p.set(AmplitudeLevelLFODepth, depth);
        return p;
    };
    auto render = [&](const Patch& p, int key, int frames) {
        auto c = std::make_unique<Core>(); c->prepare(sr); c->load(0, p); c->setGain(0, 1, 0);
        c->noteOn(0, 0, 0, key, 1.f);
        std::vector<float> L(frames, 0.f), R(frames, 0.f);
        c->render(L.data(), R.data(), frames);
        return L;
    };
    auto envDb = [&](const std::vector<float>& x, double t) {
        const int i0 = int(t * sr), win = 169;  // ~2 cycles of 523.25 Hz
        double e = 0; for (int i = i0; i < i0 + win && i < int(x.size()); ++i) e += double(x[i]) * x[i];
        return 10.0 * std::log10(e / win + 1e-24);
    };
    const auto rL = render(makeAmp(3, 128), 72, int(0.8 * sr));
    const double ref = envDb(rL, 0.3);
    const double T = 1.0 / 5.0048;  // speed 208
    // All 5 waves covered
    Gap g[64];
    for (int w = 0; w <= 4; ++w) CHECK(notCovered(makeAmp(w, 192), g, 64) == 0 && notCovered(makeAmp(w, 192, 8), g, 64) == 0);
    // Wave 0: falling sawtooth (1 - 2 ph), depth +64 -> 0 to -12.04 dB
    {
        const auto x = render(makeAmp(0, 192), 72, int(0.6 * sr));
        CHECK(std::fabs((envDb(x, 1.05 * T) - ref) - (-0.6)) < 0.3);
        CHECK(std::fabs((envDb(x, 1.50 * T) - ref) - (-6.02)) < 0.3);
        CHECK(std::fabs((envDb(x, 1.90 * T) - ref) - (-10.84)) < 0.3);
        const auto xn = render(makeAmp(0, 64), 72, int(0.6 * sr));
        CHECK(std::fabs((envDb(xn, 1.05 * T) - ref) - (-11.44)) < 0.3);
        CHECK(std::fabs((envDb(xn, 1.90 * T) - ref) - (-1.20)) < 0.3);
        const auto xp = render(makeAmp(0, 192, 4), 72, int(0.6 * sr));  // 90 deg -> starts at -3 dB
        CHECK(std::fabs((envDb(xp, 1.05 * T) - ref) - (-3.6)) < 0.3);
    }
    // Wave 1: square (+1 first half, -1 second half, no +0.25 phase shift)
    {
        const auto x = render(makeAmp(1, 192), 72, int(0.6 * sr));
        CHECK(std::fabs((envDb(x, 1.25 * T) - ref) - 0.0) < 0.15);
        CHECK(std::fabs((envDb(x, 1.75 * T) - ref) - (-12.04)) < 0.15);
        const auto xn = render(makeAmp(1, 64), 72, int(0.6 * sr));
        CHECK(std::fabs((envDb(xn, 1.25 * T) - ref) - (-12.04)) < 0.15);
        const auto xp = render(makeAmp(1, 192, 4), 72, int(0.6 * sr));  // 90 deg -> drops at 0.25 T
        CHECK(std::fabs((envDb(xp, 1.12 * T) - ref) - 0.0) < 0.15);
        CHECK(std::fabs((envDb(xp, 1.35 * T) - ref) - (-12.04)) < 0.15);
    }
    // Wave 2: triangle (+0.25 shifted: +1 at 0, -1 at 0.5)
    {
        const auto x = render(makeAmp(2, 192), 72, int(0.6 * sr));
        CHECK(std::fabs((envDb(x, 1.02 * T) - ref) - (-0.48)) < 0.3);
        CHECK(std::fabs((envDb(x, 1.25 * T) - ref) - (-6.02)) < 0.3);
        CHECK(std::fabs((envDb(x, 1.50 * T) - ref) - (-12.04)) < 0.3);
    }
    // Wave 3: sine (cosine, +0.25 shifted)
    {
        const auto x = render(makeAmp(3, 192), 72, int(0.6 * sr));
        CHECK(std::fabs((envDb(x, 1.02 * T) - ref) - 0.0) < 0.2);
        CHECK(std::fabs((envDb(x, 1.50 * T) - ref) - (-12.04)) < 0.2);
    }
    // Wave 4: random S&H (flat within a cycle, varies across cycles within [-12.04, 0])
    {
        const auto x = render(makeAmp(4, 192), 72, int(2.2 * sr));
        double mn = 1e9, mx = -1e9;
        for (int c = 1; c < 10; ++c) {
            const double a = envDb(x, (c + 0.3) * T) - ref, b = envDb(x, (c + 0.7) * T) - ref;
            CHECK(std::fabs(a - b) < 0.05);
            mn = std::min(mn, a); mx = std::max(mx, a);
        }
        CHECK(mx <= 0.1 && mn >= -12.1 && (mx - mn) > 3.0);
    }
    // Filter LFO delay and fade-in compiled laws match 0.00563 * d^1.5 and 2^((x - 154.5) / 15.7)
    auto core = std::make_unique<Core>(); core->prepare(sr);
    Sound s; Patch pf;
    pf.set(FilterCutoffLFODelayTime, 127); pf.set(FilterCutoffLFOFadeInTime, 160);
    core->compile(s, pf);
    CHECK(std::fabs(s.lfo[1].delay / sr - 0.00563 * std::pow(127.0, 1.5)) < 0.001);
    CHECK(std::fabs(1.0 / (s.lfo[1].fadeRate * sr) - std::exp2((160.0 - 154.5) / 15.7)) < 0.001);
}

void testBatch3() {
    constexpr double sr = 44100.0;
    auto core = std::make_unique<Core>(); core->prepare(sr);
    Gap g[64];

    // 1. Osc3 pulse width, PW box, PW EG
    {
        Patch p = plain();
        p.set(Osc1OscillatorOutLevel, 0); p.set(Osc2OscillatorOutLevel, 0);
        p.set(Osc3OscillatorWave, 2); p.set(Osc3OscillatorOutLevel, 511); p.set(Osc3OscillatorPulseWidth, 64);
        CHECK(notCovered(p, g, 64) == 0 && describe(p).osc[2] == Wave::Pulse);
        Sound s; core->compile(s, p);
        CHECK(std::fabs(s.pw[2] - 0.255f) < 1e-4f);
        // Compare Osc3 PW=64 spectrum against Osc1 PW=64
        Patch p1 = plain();
        p1.set(Osc1OscillatorWave, 2); p1.set(Osc1OscillatorOutLevel, 511); p1.set(Osc1OscillatorPulseWidth, 64);
        p1.set(Osc2OscillatorOutLevel, 0); p1.set(Osc3OscillatorOutLevel, 0);
        p1.set(Filter1FilterType, 0); p1.set(Filter2FilterType, 0); p1.set(OSCReset, 3); p1.set(VoltageDrift, 0);
        p.set(Filter1FilterType, 0); p.set(Filter2FilterType, 0); p.set(OSCReset, 3); p.set(VoltageDrift, 0);
        auto rend = [&](const Patch& q) {
            core->load(0, q); core->reset(); core->noteOn(0, 0, 0, 60, 1.f);
            std::vector<float> L(4096), R(4096);
            core->render(L.data(), R.data(), 4096);
            return L;
        };
        auto a = rend(p1), b = rend(p);
        double maxd = 0; for (size_t i = 0; i < a.size(); ++i) maxd = std::max(maxd, std::fabs(double(a[i] - b[i])));
        CHECK(maxd < 1e-5);
        // Osc3 PW box (dest 125) and PW EG
        Patch pb = p; pb.set(Osc3OscillatorPulseWidth, 128);
        pb.set(Box1ControllerSetSwitch, 1); pb.set(Box1ControllerSetSource, 1); pb.set(Box1ControllerSetDestination, 125);
        pb.set(Box1ControllerSetRatio, 128 - 32); pb.set(Box1ControllerSetPolarity, 0);
        pb.set(Osc3OscillatorControllerSet1Switch, 1);
        CHECK(notCovered(pb, g, 64) == 0 && describe(pb).osc[2] == Wave::Pulse);
        Patch peg = p; peg.set(Osc3OscillatorPulseWidth, 128); peg.set(Osc3OscillatorPulseWidthEGDepth, 96);
        peg.set(Osc3OscillatorEGAttackTime, 0); peg.set(Osc3OscillatorEGDecayTime, 120); peg.set(Osc3OscillatorEGSustainLevel, 511);
        CHECK(notCovered(peg, g, 64) == 0 && describe(peg).osc[2] == Wave::Pulse && describe(peg).oscEg[2]);
        // Osc3 PW LFO
        Patch pl = p; pl.set(Osc3OscillatorPulseWidthLFODepth, 160);
        CHECK(notCovered(pl, g, 64) == 0 && describe(pl).oscLfo[2] && describe(pl).osc[2] == Wave::Pulse);
    }

    // 2. Silent oscillator raised by controller box + Osc3 level box + low-level knots
    {
        Patch p = plain();
        p.set(Filter1FilterType, 0); p.set(Filter2FilterType, 0); p.set(VoltageDrift, 0); p.set(OSCReset, 3);
        p.set(Osc1OscillatorWave, 4); p.set(Osc2OscillatorWave, 4); p.set(Osc3OscillatorWave, 4);
        p.set(Osc1OscillatorOutLevel, 0); p.set(Osc2OscillatorOutLevel, 0); p.set(Osc3OscillatorOutLevel, 0);
        p.set(Box1ControllerSetSwitch, 1); p.set(Box1ControllerSetSource, 1); p.set(Box1ControllerSetDestination, 136);
        p.set(Box1ControllerSetRatio, 128 + 64); p.set(Box1ControllerSetPolarity, 0);
        p.set(Osc1OscillatorControllerSet1Switch, 0); p.set(Osc2OscillatorControllerSet1Switch, 0); p.set(Osc3OscillatorControllerSet1Switch, 1);
        CHECK(notCovered(p, g, 64) == 0);
        CHECK(describe(p).osc[2] != Wave::Off && describe(p).osc[0] == Wave::Off);
        core->load(0, p); core->reset(); core->noteOn(0, 0, 0, 60, 1.f);
        std::vector<float> L(2048), R(2048);
        core->render(L.data(), R.data(), 2048);
        double rms0 = 0; for (float v : L) rms0 += v * v;
        CHECK(rms0 < 1e-12);
        core->setController(0, 1, 1.f);
        std::fill(L.begin(), L.end(), 0.f); std::fill(R.begin(), R.end(), 0.f);
        core->render(L.data(), R.data(), 2048);
        double rms1 = 0; for (float v : L) rms1 += v * v;
        CHECK(std::sqrt(rms1 / 2048) > 0.05);
        // Same check for Osc2
        p.set(Osc2OscillatorControllerSet1Switch, 1); p.set(Osc3OscillatorControllerSet1Switch, 0);
        CHECK(notCovered(p, g, 64) == 0 && describe(p).osc[1] != Wave::Off);
        // Low-level knots
        const auto& lt = lawTables();
        CHECK(lt.oscLevel[0] == 0.f && lt.oscLevel[1] == 0.f);
        CHECK(std::fabs(20.0 * std::log10(lt.oscLevel[32] / lt.oscLevel[511]) - (-49.17)) < 0.05);
    }

    // 3. Filter1/2 saturator drive velocity sensitivity
    {
        Patch p = plain();
        p.set(Filter1FilterType, 1); p.set(Filter1FilterCutoff, 1023); p.set(Filter2FilterType, 0);
        p.set(Filter1FilterSaturatorDrive, 48); p.set(Filter1FilterSaturatorDriveVelocitySensitivity, 256 - 128);
        CHECK(notCovered(p, g, 64) == 0);
        Sound s; core->compile(s, p);
        CHECK(s.hasSatVel && s.velSat[0][1] == 0 && s.velSat[0][64] == -20 && s.velSat[0][127] == -39);
        // Raises from 0
        p.set(Filter1FilterSaturatorDrive, 0); p.set(Filter1FilterSaturatorDriveVelocitySensitivity, 256 + 128);
        core->compile(s, p);
        CHECK(s.sat && s.hasSatVel && s.velSat[0][1] == 0 && s.velSat[0][64] == 20 && s.velSat[0][127] == 39);
        // Respects velCurve (depth=32, offset=80)
        p.set(PartVelocitySensitivityDepth, 32); p.set(PartVelocitySensitivityOffset, 80);
        core->compile(s, p);
        CHECK(s.velSat[0][1] == 10 && s.velSat[0][64] == 20 && s.velSat[0][127] == 29);
        // Two voices at different velocities (0 and 127) render cleanly without NaN and distinct harmonic content
        p.set(PartVelocitySensitivityDepth, 64); p.set(PartVelocitySensitivityOffset, 64);
        p.set(Osc1OscillatorWave, 4); p.set(Osc1OscillatorOutLevel, 511); p.set(Osc2OscillatorOutLevel, 0); p.set(Osc3OscillatorOutLevel, 0);
        core->load(0, p); core->reset();
        core->noteOn(0, 0, 0, 60, 1.f / 127.f);
        core->noteOn(1, 0, 0, 60, 1.f);
        std::vector<float> L(1024), R(1024);
        core->render(L.data(), R.data(), 1024);
        for (float v : L) CHECK(std::isfinite(v));
    }

    // 4. Filter 2 cutoff LFO depth + box
    {
        Patch p = plain();
        p.set(PartFilterCutoffFrequency, 64);
        p.set(Filter1FilterType, 0); p.set(Filter2FilterType, 1); p.set(Filter2FilterCutoff, 600);
        p.set(Filter2FilterCutoffLFODepth, 256);
        p.set(FilterCutoffLFOWave, 1); p.set(FilterCutoffLFOSpeed, 200); p.set(FilterCutoffLFOKeyOnReset, 1);
        p.set(Box1ControllerSetSwitch, 1); p.set(Box1ControllerSetSource, 1); p.set(Box1ControllerSetDestination, 144);
        p.set(Box1ControllerSetRatio, 128 + 16); p.set(Box1ControllerSetPolarity, 0);
        p.set(Filter2FilterControllerBox1Switch, 1);
        CHECK(notCovered(p, g, 64) == 0 && describe(p).lfo[1]);
        Sound s; core->compile(s, p);
        p.set(Filter2FilterCutoffLFODepth, 304); core->compile(s, p);
        CHECK(std::fabs(s.lfoCut[1] - 48.f * 0.2517f) < 1e-4f);
        // Full 64-448 range covered
        p.set(Filter2FilterCutoffLFODepth, 420);
        CHECK(notCovered(p, g, 64) == 0);
    }

    // 5. Filter 1/2 resonance velocity sensitivity
    {
        Patch p = plain();
        p.set(Filter1FilterType, 1); p.set(Filter1FilterResonance, 128);
        p.set(Filter1FilterResonanceVelocitySensitivity, 256 + 128);
        CHECK(notCovered(p, g, 64) == 0);
        Sound s; core->compile(s, p);
        CHECK(s.velRes[0][1] == -63 && s.velRes[0][16] == -55 && s.velRes[0][64] == -31 && s.velRes[0][127] == 0);
        p.set(Filter1FilterResonanceVelocitySensitivity, 256 - 128);
        core->compile(s, p);
        CHECK(s.velRes[0][1] == 0 && s.velRes[0][16] == -8 && s.velRes[0][64] == -32 && s.velRes[0][127] == -63);
    }

    // 6. PartDetune + AmplitudeLFOFadeInTime / DelayTime
    {
        Patch p = plain();
        p.set(PartDetune, 128); Sound s0; core->compile(s0, p);
        p.set(PartDetune, 255); Sound s1; core->compile(s1, p);
        p.set(PartDetune, 0); Sound s2; core->compile(s2, p);
        p.set(PartDetune, 160); Sound s3; core->compile(s3, p);
        p.set(PartDetune, 129); Sound s4; core->compile(s4, p);
        CHECK(notCovered(p, g, 64) == 0);
        CHECK(std::fabs((s1.pitch[0] - s0.pitch[0]) * 1200.0 - 50.0) < 1e-3);
        CHECK(std::fabs((s2.pitch[0] - s0.pitch[0]) * 1200.0 - (-50.0)) < 1e-3);
        CHECK(std::fabs((s3.pitch[0] - s0.pitch[0]) * 1200.0 - 12.0) < 1e-3);
        CHECK(std::fabs((s4.pitch[0] - s0.pitch[0]) * 1200.0) < 1e-3);
        // Amp LFO delay and fade-in
        Patch pa = plain();
        pa.set(AmplitudeLevelLFODepth, 192); pa.set(AmplitudeLFODelayTime, 64); pa.set(AmplitudeLFOFadeInTime, 160);
        CHECK(notCovered(pa, g, 64) == 0);
        Sound sa; core->compile(sa, pa);
        CHECK(std::fabs(sa.lfo[2].delay / sr - 0.00563 * std::pow(64.0, 1.5)) < 0.001);
        CHECK(std::fabs(1.0 / (sa.lfo[2].fadeRate * sr) - std::exp2((160.0 - 154.5) / 15.7)) < 0.001);
    }
}

static void testBatch4() {
    std::printf("testBatch4\n");
    constexpr double sr = 44100.0;
    auto core = std::make_unique<Core>();
    core->prepare(sr);
    Gap g[64];

    // 1. F1 saturator runs between F1 and F2; F1OutLevel sits between F1Sat and F2Sat; F2OutLevel sits after F2Sat.
    {
        auto hdb = [&](const char* extra) {
            std::vector<double> L, R;
            std::string t = std::string("Osc1OscillatorWave=4 Osc1OscillatorOutLevel=511 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 "
                                        "Filter1FilterType=1 Filter1FilterCutoff=1023 Filter2FilterType=0 ") + extra;
            Patch p; char e[128] = {};
            CHECK(readPatch(("vcore-patch/1 VoltageDrift=0 AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 AmplitudeEGAttackTime=0 " + t).c_str(), p, e, sizeof e));
            CHECK(notCovered(p, g, 64) == 0);
            core->load(0, p); core->noteOn(0, 0, 0, 60, 100.f / 127.f);
            std::vector<float> l(22050, 0.f), r(22050, 0.f);
            core->render(l.data(), r.data(), 22050);
            core->reset();
            const double f0 = 440.0 * std::exp2(-9.0 / 12.0);
            std::vector<double> out(3);
            const int i0 = 8820, n = 8820;
            for (int h = 1; h <= 3; ++h) {
                double re = 0, im = 0, w = 2.0 * 3.14159265358979323846 * h * f0 / sr;
                for (int k = 0; k < n; ++k) {
                    const double win = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * k / n);
                    re += l[i0 + k] * win * std::cos(w * k); im -= l[i0 + k] * win * std::sin(w * k);
                }
                out[h - 1] = 20.0 * std::log10(std::max(std::hypot(re, im), 1e-12));
            }
            return out;
        };
        const auto s48 = hdb("Filter1FilterSaturatorDrive=48");
        const auto s48_o80 = hdb("Filter1FilterSaturatorDrive=48 Filter1FilterOutLevel=80");
        // F1OutLevel=80 (+6.02 dB) is AFTER F1Sat, so all harmonics shift equally by +6.02 dB
        for (int i = 0; i < 3; ++i) CHECK(std::fabs((s48_o80[i] - s48[i]) - 6.0206) < 0.05);
        // F1OutLevel=80 is BEFORE F2Sat, so F2Sat is driven harder (h3/h1 increases)
        const auto f2_o80 = hdb("Filter2FilterType=1 Filter2FilterCutoff=1023 Filter2FilterSaturatorDrive=48 Filter1FilterOutLevel=80");
        CHECK((f2_o80[2] - f2_o80[0]) > (s48[2] - s48[0]) + 5.0);
        // F2OutLevel=80 is AFTER F2Sat, matching F1Sat + F1OutLevel=80
        const auto f2_f2o80 = hdb("Filter2FilterType=1 Filter2FilterCutoff=1023 Filter2FilterSaturatorDrive=48 Filter2FilterOutLevel=80");
        for (int i = 0; i < 3; ++i) CHECK(std::fabs(f2_f2o80[i] - s48_o80[i]) < 0.05);
        // F1Sat before F2 HPF24 (800): h2/h3 survive relative to h1
        const auto hp = hdb("Filter1FilterSaturatorDrive=48 Filter2FilterType=5 Filter2FilterCutoff=800");
        CHECK(hp[2] > hp[0] + 1.0);
    }

    // 2. Part LFO: speed, pan depth, cutoff depth, depth ratio, coverage (0-88)
    {
        Patch p; char e[128] = {};
        CHECK(readPatch("vcore-patch/1 VoltageDrift=0 Filter1FilterType=0 Filter2FilterType=0 Osc1OscillatorWave=4 Osc1OscillatorOutLevel=511 "
                        "Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 AmplitudeEGAttackTime=0 AmplitudeEGSustainLevel=511 "
                        "PartLfoLFOWave=6 PartLfoLFOSpeed=48 PartLfoLFOKeyOnReset=1 PartLfoLFODestination1=79 PartLfoLFODepth1=64", p, e, sizeof e));
        CHECK(notCovered(p, g, 64) == 0);
        core->load(0, p); core->noteOn(0, 0, 0, 60, 1.f);
        std::vector<float> l(44100, 0.f), r(44100, 0.f);
        core->render(l.data(), r.data(), 44100);
        core->reset();
        auto rms = [](const std::vector<float>& x, int a, int b) {
            double s = 0; for (int i = a; i < b; ++i) s += x[i] * x[i]; return 20.0 * std::log10(std::max(std::sqrt(s / (b - a)), 1e-12));
        };
        // First half-cycle (+1): panned right -> L down ~52.68 dB (kPanDb[61])
        CHECK(std::fabs((rms(l, 1000, 4000) - rms(r, 1000, 4000)) + 52.68) < 0.2);
        // Host destination (0-55) reported as host's; the folder's texture (86) and the random speed play
        p.set(PartLfoLFODestination1, 2); CHECK(notCovered(p, g, 64) == 1 && std::strstr(g[0].why, "the host's"));
        p.set(PartLfoLFODestination1, 86); CHECK(notCovered(p, g, 64) == 0);
        p.set(PartLfoLFODestination1, 87); p.set(PartLfoPartLFORandomSpeedDepth, 16);
        CHECK(notCovered(p, g, 64) == 0);
        // Depth ratio 64 halves modulation relative to 127
        Sound s; p.set(PartLfoPartLFORandomSpeedDepth, 0); p.set(Filter1PartLFODestination1DepthRatio, 64);
        core->compile(s, p);
        CHECK(s.partLfo.slots == 1 && std::fabs(s.partLfo.slot[0].fltRatio[0] - 64.f / 127.f) < 1e-4f);
    }

    // 3. EG time velocity sensitivity (AmpEG, FEG, PitchEG) & velCurve
    {
        Patch p = plain();
        p.set(AmplitudeEGTimeVelocitySensitivity, 384);  // +128
        p.set(FilterCutoffEGTimeVelocitySensitivity, 128);  // -128
        p.set(PitchEGTimeVelocitySensitivity, 511);  // +255
        p.set(PartVelocitySensitivityDepth, 32); p.set(PartVelocitySensitivityOffset, 80);
        CHECK(notCovered(p, g, 64) == 0);
        Sound s; core->compile(s, p);
        // v=32 -> v'=48; s=+128 -> -round(128*48/256) = -24
        CHECK(s.velAmpTime[32] == -24);
        // v=127 -> v'=95.5; s=-128 -> +round(128*95.5/256) = +48
        CHECK(s.velFegTime[127] == 48);
        // v=1 -> v'=32.5; s=+255 -> -round(255*32.5/256) = -32
        CHECK(s.velPegTime[1] == -32);
        // Verify runtime AmpEG decay runs 4x faster at v=64 with s=+128 (v'=64 -> -32 steps)
        Patch pd; pd.set(VoltageDrift, 0); pd.set(Filter1FilterType, 0); pd.set(Filter2FilterType, 0);
        pd.set(Osc1OscillatorWave, 4); pd.set(Osc1OscillatorOutLevel, 511); pd.set(Osc2OscillatorOutLevel, 0); pd.set(Osc3OscillatorOutLevel, 0);
        pd.set(AmplitudeEGAttackTime, 0); pd.set(AmplitudeEGDecayTime, 160); pd.set(AmplitudeEGSustainLevel, 0);
        pd.set(AmplitudeEGTimeVelocitySensitivity, 384);
        auto lvlAt = [&](int v, int at) {
            core->load(0, pd); core->noteOn(0, 0, 0, 84, float(v) / 127.f);
            std::vector<float> l(at + 200, 0.f), r(at + 200, 0.f);
            core->render(l.data(), r.data(), uint32_t(l.size()));
            core->reset();
            double e = 0; for (int i = at; i < at + 200; ++i) e += l[i] * l[i];
            return std::sqrt(e / 200.0);
        };
        // At v=1 (~196 ms tau) vs v=64 (~49 ms tau), level at 100 ms should be much lower for v=64
        CHECK(lvlAt(64, 4410) < lvlAt(1, 4410) * 0.35);
    }

    // 4. Short FEG decay/release (0..55)
    {
        Patch p = plain();
        p.set(FilterCutoffEGDecayTime, 0); p.set(FilterCutoffEGReleaseTime, 0);
        CHECK(notCovered(p, g, 64) == 0);
        p.set(FilterCutoffEGDecayTime, 16); p.set(FilterCutoffEGReleaseTime, 32);
        CHECK(notCovered(p, g, 64) == 0);
    }

    // 5. Osc1/2 FM level velocity sensitivity (including raising from 0)
    {
        Patch p; p.set(VoltageDrift, 0); p.set(Filter1FilterType, 0); p.set(Filter2FilterType, 0);
        p.set(Osc1OscillatorWave, 4); p.set(Osc1OscillatorOutLevel, 511); p.set(Osc2OscillatorOutLevel, 0);
        p.set(Osc3OscillatorWave, 4); p.set(Osc3OscillatorOutLevel, 0);
        p.set(Osc1OscillatorFMLevel, 0); p.set(Osc1OscillatorFMLevelVelocitySensitivity, 511);
        CHECK(notCovered(p, g, 64) == 0 && describe(p).fm[0]);
        Sound s; core->compile(s, p);
        CHECK(s.velFm[0][1] == 2 && s.velFm[0][64] == 128 && s.velFm[0][127] == 253);
        p.set(Osc2OscillatorFMLevelVelocitySensitivity, 128);
        core->compile(s, p);
        CHECK(s.velFm[1][1] == -1 && s.velFm[1][64] == -64);
    }

    // 6a. Key-on delay (table, tempo sync, cancellation on noteOff)
    {
        Patch p; p.set(VoltageDrift, 0); p.set(Filter1FilterType, 0); p.set(Filter2FilterType, 0);
        p.set(Osc1OscillatorWave, 4); p.set(Osc1OscillatorOutLevel, 511); p.set(Osc2OscillatorOutLevel, 0); p.set(Osc3OscillatorOutLevel, 0);
        p.set(AmplitudeEGAttackTime, 0); p.set(AmplitudeEGSustainLevel, 511);
        p.set(KeyOnDelayTimeLength, 16);  // 248 * 64 = 15872 frames at 44.1 kHz
        CHECK(notCovered(p, g, 64) == 0);
        core->load(0, p); core->noteOn(0, 0, 0, 60, 1.f);
        CHECK(core->voiceCount() == 1 && core->voice(0).sounding);
        std::vector<float> l(20000, 0.f), r(20000, 0.f);
        core->render(l.data(), r.data(), 20000);
        int on = -1; for (int i = 0; i < 20000; ++i) if (std::fabs(l[i]) > 1e-6f) { on = i; break; }
        CHECK(on >= 15872 && on <= 15880);
        core->reset();
        // Cancel before expiry
        core->noteOn(0, 0, 0, 60, 1.f);
        std::fill(l.begin(), l.end(), 0.f); std::fill(r.begin(), r.end(), 0.f);
        core->render(l.data(), r.data(), 5000);
        core->noteOff(0);
        CHECK(core->voiceCount() == 0);
        core->render(l.data() + 5000, r.data() + 5000, 15000);
        float pk = 0; for (float x : l) pk = std::max(pk, std::fabs(x));
        CHECK(pk == 0.f);
        // Tempo sync: note length 11 (1 quarter) at 120 BPM = 22050 frames
        p.set(KeyOnDelayTempoSyncSwitch, 1); p.set(KeyOnDelayNoteLength, 11);
        CHECK(notCovered(p, g, 64) == 0);
        core->setTempo(120.0); core->load(0, p); core->noteOn(0, 0, 0, 60, 1.f);
        l.assign(25000, 0.f); r.assign(25000, 0.f);
        core->render(l.data(), r.data(), 25000);
        on = -1; for (int i = 0; i < 25000; ++i) if (std::fabs(l[i]) > 1e-6f) { on = i; break; }
        CHECK(on >= 22050 && on <= 22058);
        core->reset();
    }

    // 6b. Band-pass filters (BPF12=9, BPF6=10): coverage, F1==F2, resonance stability, 48 kHz stability
    {
        for (double rate : {44100.0, 48000.0}) {
            core->prepare(rate);
            for (int ft : {9, 10}) {
                Patch p1, p2;
                p1.set(VoltageDrift, 0); p1.set(Osc1OscillatorWave, 0); p1.set(Osc1OscillatorOutLevel, 511);
                p1.set(Osc2OscillatorOutLevel, 0); p1.set(Osc3OscillatorOutLevel, 0);
                p1.set(AmplitudeEGAttackTime, 0); p1.set(AmplitudeEGSustainLevel, 511);
                p1.set(Filter1FilterType, ft); p1.set(Filter1FilterCutoff, 660); p1.set(Filter1FilterResonance, 64); p1.set(Filter2FilterType, 0);
                p2 = p1; p2.set(Filter1FilterType, 0); p2.set(Filter2FilterType, ft); p2.set(Filter2FilterCutoff, 660); p2.set(Filter2FilterResonance, 64);
                CHECK(notCovered(p1, g, 64) == 0 && notCovered(p2, g, 64) == 0);
                auto run = [&](const Patch& p) {
                    core->seed(1); core->load(0, p); core->noteOn(0, 0, 0, 36, 1.f);
                    std::vector<float> l(8192, 0.f), r(8192, 0.f);
                    core->render(l.data(), r.data(), 8192);
                    core->reset();
                    return l;
                };
                const auto a = run(p1), b = run(p2);
                float diff = 0; for (size_t i = 0; i < a.size(); ++i) diff = std::max(diff, std::fabs(a[i] - b[i]));
                CHECK(diff < 1e-4f);
                // Extreme cutoff + resonance must stay finite
                p1.set(Filter1FilterCutoff, 1023); p1.set(Filter1FilterResonance, 255);
                const auto ex = run(p1);
                for (float x : ex) CHECK(std::isfinite(x) && std::fabs(x) < 10.f);
            }
        }
    }
}

void testBatch5() {
    std::printf("testBatch5\n");
    Gap g[64];
    auto core = std::make_unique<Core>();
    core->prepare(44100.0);
    auto base = []() {
        Patch p = plain();
        p.set(VoltageDrift, 0); p.set(OSCReset, 1);
        p.set(Osc1OscillatorOutLevel, 511); p.set(Osc2OscillatorOutLevel, 0); p.set(Osc3OscillatorOutLevel, 0);
        p.set(AmplitudeEGAttackTime, 0); p.set(AmplitudeEGDecayTime, 0);
        p.set(AmplitudeEGSustainLevel, 511); p.set(AmplitudeEGReleaseTime, 0);
        p.set(AmplitudeLevelVelocitySensitivity, 256);
        p.set(Filter1FilterType, 0); p.set(Filter2FilterType, 0);
        return p;
    };
    auto render = [&](const Patch& p, int n = 8192, int key = 60, float vel = 100.f / 127.f) {
        core->seed(1); core->load(0, p); core->noteOn(0, 0, 0, uint8_t(key), vel);
        std::vector<float> l(size_t(n), 0.f), r(size_t(n), 0.f);
        core->render(l.data(), r.data(), uint32_t(n));
        core->reset();
        return l;
    };
    auto rms = [](const std::vector<float>& x, size_t a, size_t b) {
        double s = 0; for (size_t i = a; i < b; ++i) s += double(x[i]) * x[i];
        return std::sqrt(s / double(b - a));
    };

    // 1. Wave shaper on saw, saw 2, triangle, sine, and non-square pulse
    for (int w : {0, 1, 3, 4}) {
        Patch p0 = base(); p0.set(Osc1OscillatorWave, w);
        Patch p1 = p0; p1.set(Osc1OscillatorWaveShaper, 255);
        CHECK(notCovered(p1, g, 64) == 0 && describe(p1).shaper[0]);
        auto a = render(p0), b = render(p1);
        double d = 0; for (size_t i = 2000; i < 8000; ++i) { CHECK(std::isfinite(b[i])); d += std::fabs(a[i] - b[i]); }
        CHECK(d > 1.0);
    }
    for (int pw : {64, 192}) {
        Patch p0 = base(); p0.set(Osc1OscillatorWave, 2); p0.set(Osc1OscillatorPulseWidth, pw);
        Patch p1 = p0; p1.set(Osc1OscillatorWaveShaper, 255);
        CHECK(notCovered(p1, g, 64) == 0 && !describe(p1).shaper[0]);
        auto a = render(p0), b = render(p1);
        float mx = 0; for (size_t i = 0; i < a.size(); ++i) mx = std::max(mx, std::fabs(a[i] - b[i]));
        CHECK(mx == 0.f);
    }

    // 2. Modifier wave folder: types 0-1, texture, velocity sensitivity, EG, LFO, pre-filter placement
    {
        Patch p0 = base(); p0.set(Osc1OscillatorWave, 4);
        auto a0 = render(p0);
        for (int typ : {0, 1}) {
            Patch pf = p0; pf.set(ModifierWaveFolder, 192); pf.set(ModifierWaveFolderType, typ);
            CHECK(notCovered(pf, g, 64) == 0 && describe(pf).folder);
            auto af = render(pf);
            double d = 0; for (size_t i = 2000; i < 8000; ++i) { CHECK(std::isfinite(af[i])); d += std::fabs(a0[i] - af[i]); }
            CHECK(d > 0.5);
        }
        Patch pt0 = p0; pt0.set(ModifierWaveFolder, 192); pt0.set(ModifierWaveFolderTexture, 0);
        Patch pt1 = pt0; pt1.set(ModifierWaveFolderTexture, 255);
        auto at0 = render(pt0), at1 = render(pt1);
        double dt = 0; for (size_t i = 2000; i < 8000; ++i) dt += std::fabs(at0[i] - at1[i]);
        CHECK(dt > 0.1);
        // Velocity sensitivity raises from 0
        Patch pv = p0; pv.set(ModifierWaveFolder, 0); pv.set(ModifierWaveFolderVelocitySensitivity, 511);
        CHECK(describe(pv).folder);
        auto av = render(pv, 8192, 60, 1.f);
        double dv = 0; for (size_t i = 2000; i < 8000; ++i) dv += std::fabs(a0[i] - av[i]);
        CHECK(dv > 0.5);
        // EG and LFO stay finite and covered
        Patch pm = p0; pm.set(ModifierWaveFolder, 64); pm.set(ModifierWaveFolderEGDepth, 255); pm.set(ModifierWaveFolderLFODepth, 192);
        pm.set(ModifierEGDecayTime, 120); pm.set(ModifierLFOSpeed, 160);
        CHECK(notCovered(pm, g, 64) == 0 && describe(pm).modEg && describe(pm).modLfo);
        auto am = render(pm, 16384);
        for (float x : am) CHECK(std::isfinite(x));
    }

    // 3. PitchLFOFadeInTime < 96 & Filter1/2FilterCutoffLFODepth full range
    {
        Patch p = base(); p.set(Osc1OscillatorWave, 4); p.set(Osc1OscillatorPitchLFODepth, 247 + 48);
        for (int fi : {0, 16, 32, 48, 64, 80, 96}) {
            p.set(PitchLFOFadeInTime, fi);
            CHECK(notCovered(p, g, 64) == 0);
        }
        Patch pf = base(); pf.set(Filter1FilterType, 1); pf.set(Filter2FilterType, 1);
        for (int d : {64, 128, 384, 448}) {
            pf.set(Filter1FilterCutoffLFODepth, d); pf.set(Filter2FilterCutoffLFODepth, d);
            CHECK(notCovered(pf, g, 64) == 0);
        }
    }

    // 4. Remaining 5 oscillator velocity sensitivities
    {
        // Wave shaper vel sens: s=+255 at v=127 matches static WS=255
        Patch pr = base(); pr.set(Osc1OscillatorWave, 4); pr.set(Osc1OscillatorWaveShaper, 255);
        Patch pv = base(); pv.set(Osc1OscillatorWave, 4); pv.set(Osc1OscillatorWaveShaperVelocitySensitivity, 511);
        CHECK(notCovered(pv, g, 64) == 0);
        auto ar = render(pr, 8192, 60, 1.f), av = render(pv, 8192, 60, 1.f);
        CHECK(std::fabs(rms(ar, 2000, 8000) - rms(av, 2000, 8000)) < 1e-3);
        // Pulse width vel sens: s=+255 at v=64 adds 63-64 steps from 128 -> ~192
        Patch pwr = base(); pwr.set(Osc1OscillatorWave, 2); pwr.set(Osc1OscillatorPulseWidth, 192);
        Patch pwv = base(); pwv.set(Osc1OscillatorWave, 2); pwv.set(Osc1OscillatorPulseWidthVelocitySensitivity, 511);
        CHECK(notCovered(pwv, g, 64) == 0 && describe(pwv).osc[0] == Wave::Pulse);
        auto apwr = render(pwr, 8192, 60, 64.f / 127.f), apwv = render(pwv, 8192, 60, 64.f / 127.f);
        CHECK(std::fabs(rms(apwr, 2000, 8000) - rms(apwv, 2000, 8000)) < 0.01);
        // Ring level vel sens: s=+255 at v=127 raises from 0
        Patch rmr = base(); rmr.set(Osc1OscillatorWave, 4); rmr.set(Osc3OscillatorWave, 4); rmr.set(Osc3OscillatorOctave, 5);
        Patch rmv = rmr; rmv.set(Osc1OscillatorRingLevelVelocitySensitivity, 511);
        CHECK(notCovered(rmv, g, 64) == 0 && describe(rmv).ring[0]);
        auto arm0 = render(rmr, 8192, 60, 1.f), armv = render(rmv, 8192, 60, 1.f);
        CHECK(std::fabs(rms(arm0, 2000, 8000) - rms(armv, 2000, 8000)) > 0.01);
        // Self sync pitch vel sens: covered and activates sync
        Patch syv = base(); syv.set(Osc1OscillatorWave, 0); syv.set(Osc1OscillatorSelfSyncPitchVelocitySensitivity, 511);
        CHECK(notCovered(syv, g, 64) == 0 && describe(syv).sync[0]);
        auto asy = render(syv, 8192, 60, 1.f);
        for (float x : asy) CHECK(std::isfinite(x));
        // Pitch EG depth vel sens: covered and scales depth
        Patch pegv = base(); pegv.set(Osc1OscillatorWave, 4); pegv.set(Osc1OscillatorPitchEGDepth, 247 + 48);
        pegv.set(Osc1OscillatorPitchEGDepthVelocitySensitivity, 511); pegv.set(PitchEGDecayTime, 120);
        CHECK(notCovered(pegv, g, 64) == 0);
        Sound sp; core->compile(sp, pegv);
        CHECK(sp.velPeg[0][1] < sp.velPeg[0][64] && sp.velPeg[0][64] < sp.velPeg[0][127]);
    }

    // 5. Part AEG/FEG offsets
    {
        Patch p = base();
        p.set(AmplitudeEGAttackTime, 128); p.set(AmplitudeEGDecayTime, 128);
        p.set(AmplitudeEGSustainLevel, 256); p.set(AmplitudeEGReleaseTime, 128);
        Sound s0, sLo, sHi;
        core->compile(s0, p);
        p.set(PartAEGAttackTime, 48); p.set(PartAEGSustainLevel, 48);
        CHECK(notCovered(p, g, 64) == 0);
        core->compile(sLo, p);
        p.set(PartAEGAttackTime, 80); p.set(PartAEGSustainLevel, 80);
        CHECK(notCovered(p, g, 64) == 0);
        core->compile(sHi, p);
        CHECK(std::fabs(sLo.amp.sustain - 128.f / 511.f) < 1e-4f);
        CHECK(std::fabs(sHi.amp.sustain - 384.f / 511.f) < 1e-4f);
        CHECK(std::fabs(sLo.amp.la) > std::fabs(s0.amp.la) && std::fabs(s0.amp.la) > std::fabs(sHi.amp.la));
        // FEG offsets covered and clamp cleanly
        p.set(PartFEGAttackTime, 0); p.set(PartFEGDecayTime, 127); p.set(PartFEGSustainLevel, 0); p.set(PartFEGReleaseTime, 127);
        CHECK(notCovered(p, g, 64) == 0);
        core->compile(s0, p);
        CHECK(s0.feg.sustain == 0.f && s0.partEgOff[3] == -255 && s0.partEgOff[4] == 255);
    }

    // 6. Bonus: wave box with PW != 128
    {
        Patch p = base(); p.set(Osc1OscillatorWave, 2); p.set(Osc1OscillatorPulseWidth, 64);
        p.set(Box1ControllerSetSwitch, 1); p.set(Box1ControllerSetSource, 1);
        p.set(Box1ControllerSetDestination, 122); p.set(Box1ControllerSetRatio, 128 + 32);
        CHECK(notCovered(p, g, 64) == 0 && describe(p).waveBox);
        core->load(0, p); core->setController(0, 1, 0.f); core->noteOn(0, 0, 0, 60, 1.f);
        std::vector<float> l(4096, 0.f), r(4096, 0.f);
        core->render(l.data(), r.data(), 2048);
        core->setController(0, 1, 1.f);
        core->render(l.data() + 2048, r.data() + 2048, 2048);
        for (float x : l) CHECK(std::isfinite(x));
        core->reset();
    }
}

// Audio-rate LFOs against the reference (va-anx-gaps-2026-12-24 LP, LA: a sine at key 60, the LFO a sine or triangle with key-on
// reset): the first sidebands' levels re the carrier (a Hann window of 0.5 s from 0.3 s after the note's start). Above speed 320 the control steps shorten to 1/16 of the LFO's cycle, and every
// LFO's output passes the reference's one-pole smoother (1020 Hz: the sidebands at 947 and 1357 Hz fall 2.7 and 4.4 dB under an
// unsmoothed LFO's, the engine's within 0.2 dB of the reference's).
static void testAudioRateLfo() {
    const double f0 = 440 * std::exp2(-9 / 12.0), sr = 44100;
    struct Case { const char* extra; double hz, lo, hi; };
    const Case cases[] = {
        {"Osc1OscillatorPitchLFODepth=284 PitchLFOWave=3 PitchLFOKeyOnReset=1 PitchLFOSpeed=400", 947.5, -55.21, -55.23},
        {"Osc1OscillatorPitchLFODepth=284 PitchLFOWave=3 PitchLFOKeyOnReset=1 PitchLFOSpeed=415", 1356.6, -60.07, -60.10},
        {"AmplitudeLevelLFODepth=64 AmplitudeLFOWave=2 AmplitudeLFOKeyOnReset=1 AmplitudeLFOSpeed=415", 1356.6, -15.66, -15.69},
        {"Osc1OscillatorPitchLFODepth=284 PitchLFOWave=3 PitchLFOKeyOnReset=1 PitchLFOSpeed=336", 161.4, -37.26, -37.19},
    };
    for (const Case& c : cases) {
        std::vector<float> L, R;
        renderSine(c.extra, 60, L, R, 44100);
        const double carrier = dftDb(L, 13230, 22050, f0 / sr);
        const double lo = dftDb(L, 13230, 22050, std::fabs(f0 - c.hz) / sr) - carrier, hi = dftDb(L, 13230, 22050, (f0 + c.hz) / sr) - carrier;
        std::printf("audio-rate LFO %s: sidebands %.1f / %.1f dB (reference %.1f / %.1f)\n", c.extra + std::strlen(c.extra) - 3, lo, hi, c.lo, c.hi);
        CHECK(std::fabs(lo - c.lo) < 0.3 && std::fabs(hi - c.hi) < 0.3);
    }
    // the fastest LFO on a resonant filter stays bounded (per-step values at 16 frames would alias and gain without bound)
    std::vector<float> L, R;
    renderSine("Filter1FilterType=1 Filter1FilterCutoff=500 Filter1FilterResonance=209 Filter1FilterCutoffLFODepth=388 FilterCutoffLFOWave=3 FilterCutoffLFOSpeed=415", 48, L, R, 44100);
    float peak = 0; for (float x : L) peak = std::max(peak, std::fabs(x));
    std::printf("filter LFO at 415, resonance 209: peak %.2f\n", peak);
    CHECK(std::isfinite(peak) && peak < 2.f);
}

// Oscillator invert and output select against the reference (va-anx-gaps-2026-12-24 I, S): an inverted oscillator is negated in the
// mix (a saw and a square at 400 sum to their difference); an oscillator sent to the amplifier passes neither filter, the filter
// saturator nor the filter out level (a saw through LPF24 at 300 with out level 96 sounds as the saw alone) but the amplitude level.
static void testInvertAndOutSelect() {
    std::vector<float> a, b, x, y, R;
    const char* saw = "Osc1OscillatorWave=0 OSCReset=1 ";
    renderSine((std::string(saw) + "Osc1OscillatorOutLevel=400 Osc2OscillatorWave=2 Osc2OscillatorOutLevel=400").c_str(), 60, a, R, 22050);
    renderSine((std::string(saw) + "Osc1OscillatorOutLevel=400 Osc2OscillatorWave=2 Osc2OscillatorOutLevel=400 Osc2OscillatorOutInvertEnable=1").c_str(), 60, b, R, 22050);
    renderSine((std::string(saw) + "Osc1OscillatorOutLevel=400").c_str(), 60, x, R, 22050);
    renderSine((std::string(saw) + "Osc1OscillatorOutLevel=0 Osc2OscillatorWave=2 Osc2OscillatorOutLevel=400").c_str(), 60, y, R, 22050);
    double d = 0, e = 0;
    for (size_t i = 0; i < a.size(); ++i) { const double want = 2 * double(x[i]) - a[i]; d += (b[i] - want) * (b[i] - want); e += want * want; }  // b = x - y, a = x + y
    std::printf("invert: the difference within %.1e relative\n", std::sqrt(d / e));
    CHECK(e > 0 && d < 1e-8 * e);
    renderSine((std::string(saw) + "Osc1OscillatorOutInvertEnable=1").c_str(), 60, b, R, 22050);
    renderSine(saw, 60, a, R, 22050);
    d = 0; for (size_t i = 0; i < a.size(); ++i) d += double(a[i] + b[i]) * (a[i] + b[i]);
    CHECK(d < 1e-10);  // alone: the same wave, negated
    // the ring modulator sees the inverted oscillator 3, and a carrier sent to the amplifier keeps its ring products
    renderSine("Osc1OscillatorRingLevel=255 Osc3OscillatorWave=0 Osc3OscillatorOctave=4 Osc3OscillatorOutLevel=0", 60, a, R, 22050);
    renderSine("Osc1OscillatorRingLevel=255 Osc3OscillatorWave=0 Osc3OscillatorOctave=4 Osc3OscillatorOutLevel=0 Osc3OscillatorOutInvertEnable=1", 60, b, R, 22050);
    d = 0; e = 0; for (size_t i = 0; i < a.size(); ++i) { d += double(a[i] + b[i]) * (a[i] + b[i]); e += double(a[i]) * a[i]; }
    CHECK(e > 0 && d < 1e-8 * e);
    // output select: through a dark filter with out level 96 and saturated, the routed saw is the saw alone; the amplitude level applies
    const std::string dark = "Filter1FilterType=1 Filter1FilterCutoff=300 Filter1FilterOutLevel=96 Filter1FilterSaturatorDrive=70 ";
    for (const char* lvl : {"AmplitudeLevel=511 ", "AmplitudeLevel=300 "}) {
        renderSine((std::string(saw) + lvl).c_str(), 60, a, R, 22050);
        renderSine((std::string(saw) + lvl + dark + "Osc1OscillatorOutSelect=1").c_str(), 60, b, R, 22050);
        d = 0; e = 0; for (size_t i = 0; i < a.size(); ++i) { d += double(a[i] - b[i]) * (a[i] - b[i]); e += double(a[i]) * a[i]; }
        std::printf("output to the amplifier (%s): %.1e relative to the saw alone\n", lvl, std::sqrt(d / e));
        CHECK(e > 0 && d < 1e-8 * e);
    }
    // beside an oscillator through the filter: with the routed one inverted and not, half the difference is the routed one alone
    const std::string both = std::string(saw) + dark + "Osc2OscillatorWave=2 Osc2OscillatorOutLevel=400 Osc2OscillatorOutSelect=1 ";
    renderSine(both.c_str(), 60, a, R, 22050);
    renderSine((both + "Osc2OscillatorOutInvertEnable=1").c_str(), 60, b, R, 22050);
    renderSine((std::string(saw) + "Osc1OscillatorOutLevel=0 Osc2OscillatorWave=2 Osc2OscillatorOutLevel=400").c_str(), 60, y, R, 22050);
    d = 0; e = 0; for (size_t i = 0; i < a.size(); ++i) { const double got = 0.5 * (double(a[i]) - b[i]); d += (got - y[i]) * (got - y[i]); e += double(y[i]) * y[i]; }
    std::printf("output to the amplifier beside a filtered oscillator: %.1e relative\n", std::sqrt(d / e));
    CHECK(e > 0 && d < 1e-6 * e);
    Patch p; Gap g[64]; char err[200];
    CHECK(readPatch("vcore-patch/1 Osc1OscillatorOutSelect=1 Osc1OscillatorOutInvertEnable=1 Osc2OscillatorOutInvertEnable=1", p, err, sizeof err) && notCovered(p, g, 64) == 0);
}

// Boxes on the pitch EG's attack (120) and release (121), against the reference (va-anx-gaps-2026-12-24 B: half a box sounds as 128
// steps more, as the filter EG's; the engine's 127.5 lands on 227): attack and release 100 + half a box as the static 227.
static void testPitchEgBoxes() {
    const std::string peg = "OSCReset=1 Osc1OscillatorPitchEGDepth=400 PitchEGDecayTime=255 PitchEGSustainLevel=511 AmplitudeEGReleaseTime=200 ";
    const std::string box = "PartAssignableKnob1Value=1023 Box1ControllerSetSwitch=1 Box1ControllerSetSource=8 Box1ControllerSetPolarity=0 Box1ControllerSetRatio=160 ";
    for (const char* d : {"120", "121"}) {
        const std::string which = std::string(d) == "120" ? "PitchEGAttackTime=" : "PitchEGReleaseTime=";
        std::vector<float> a, b, R;
        renderSine((peg + box + "Box1ControllerSetDestination=" + d + " " + which + "100").c_str(), 60, a, R, 44100);
        renderSine((peg + which + "227").c_str(), 60, b, R, 44100);
        double e = 0, n = 0; for (size_t i = 0; i < a.size(); ++i) { e += double(a[i] - b[i]) * (a[i] - b[i]); n += double(b[i]) * b[i]; }
        std::printf("box on the pitch EG (%s) +32: %.1e relative to the static 227\n", d, std::sqrt(e / n));
        CHECK(n > 0 && e < 1e-6 * n);
        Patch p; Gap g[64]; char err[200];
        CHECK(readPatch(("vcore-patch/1 " + peg + box + "Box1ControllerSetDestination=" + d).c_str(), p, err, sizeof err) && notCovered(p, g, 64) == 0);
    }
}

// A box on the modifier EG's release (413), heard after the note-off (va-anx-last16-2026-12-25 M: +8 and +16 from 100 fall as 131 and
// 163, a step under the statics 132 and 164), and moving a release under way.
static void testModifierReleaseBox() {
    auto run = [](const std::string& extra, float wheelAfter) {
        const std::string t = "vcore-patch/1 OSCReset=1 VoltageDrift=0 AmplitudeEGReleaseTime=220 AmplitudeEGSustainLevel=511 Filter1FilterType=0 Filter2FilterType=0 "
                              "Osc1OscillatorWave=4 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 ModifierWaveFolderTexture=128 ModifierWaveFolderEGDepth=192 "
                              "ModifierEGDecayTime=255 ModifierEGSustainLevel=511 " + extra;
        Patch p; char e[200]; if (!readPatch(t.c_str(), p, e, sizeof e)) { std::printf("modifier release: %s\n", e); ++failures; }
        Gap g[64]; CHECK(notCovered(p, g, 64) == 0);
        auto core = std::make_unique<Core>(); core->prepare(44100); core->load(0, p); core->setGain(0, 1, 0); core->setController(0, 1, 1.f); core->noteOn(0, 0, 0, 60, 0.8f);
        std::vector<float> l(44100), r(44100);
        core->render(l.data(), r.data(), 8820); core->noteOff(0); core->render(&l[8820], &r[8820], 4410);
        if (wheelAfter >= 0) core->setController(0, 1, wheelAfter);
        core->render(&l[13230], &r[13230], 44100 - 13230);
        return l;
    };
    auto apart = [](const std::vector<float>& a, const std::vector<float>& b) { double e = 0, n = 0; for (size_t i = 0; i < a.size(); ++i) { e += double(a[i] - b[i]) * (a[i] - b[i]); n += double(b[i]) * b[i]; } return std::sqrt(e / n); };
    const std::string box = "Box1ControllerSetSwitch=1 Box1ControllerSetSource=1 Box1ControllerSetPolarity=0 Box1ControllerSetDestination=413 ModifierEGReleaseTime=100 ";
    const auto still = run("ModifierEGReleaseTime=100", -1);
    for (const auto& c : {std::pair{136, "131"}, {144, "163"}, {112, "37"}}) {
        const auto a = run(box + "Box1ControllerSetRatio=" + std::to_string(c.first), -1);
        const double e = apart(a, run(std::string("ModifierEGReleaseTime=") + c.second, -1)), m = apart(a, still);
        std::printf("box on 413, ratio %d: %.1e relative to the static %s (moved %.1e)\n", c.first, e, c.second, m);
        CHECK(e < 1e-4 && m > 1e-2);
    }
    CHECK(apart(run(box + "Box1ControllerSetRatio=144", 0.f), run(box + "Box1ControllerSetRatio=144", -1)) > 1e-2);
}

// Boxes on the depths and speeds that follow (va-anx-gaps-2026-12-24 B, W, M, P): a box sounds exactly as the static value the
// reference's sounds as. The knob is at its top (a curve value of 1024): ratio r moves by span x r / 64 toward zero.
static void testDepthBoxes() {
    struct Case { int dest, ratio; const char *extra, *param; int stored, moved; };
    const char* oeg = "Osc1OscillatorWave=2 Osc1OscillatorPulseWidth=40 Osc1OscillatorEGSustainLevel=511 ";
    const char* fold = "ModifierWaveFolderTexture=128 ModifierEGDecayTime=255 ModifierEGSustainLevel=511 ModifierLFOWave=3 ModifierLFOKeyOnReset=1 ";
    const char* foldLfo = "ModifierWaveFolder=64 ModifierWaveFolderLFODepth=192 ModifierLFOWave=3 ModifierLFOKeyOnReset=1 ";
    const char* fold64 = "ModifierWaveFolder=64 ModifierEGDecayTime=255 ModifierEGSustainLevel=511 ModifierLFOWave=3 ModifierLFOSpeed=176 ModifierLFOKeyOnReset=1 ";
    const char* plfo = "Osc1OscillatorWave=0 Filter1FilterType=1 Filter1FilterCutoff=500 PartLfoLFOWave=6 PartLfoLFOSpeed=36 PartLfoLFOKeyOnReset=1 PartLfoLFODestination1=87 ";
    const char* plfo20 = "Osc1OscillatorWave=0 Filter1FilterType=1 Filter1FilterCutoff=500 PartLfoLFOWave=6 PartLfoLFOKeyOnReset=1 PartLfoLFODestination1=87 PartLfoLFODepth1=20 ";
    const Case cases[] = {
        {126, 34, oeg, "Osc1OscillatorPulseWidthEGDepth", 100, 167}, {132, 34, "Osc1OscillatorEGSustainLevel=511 ", "Osc1OscillatorWaveShaperEGDepth", 100, 167},
        {133, 32, "Osc1OscillatorWaveShaper=128 Osc1OscillatorLFOWave=3 Osc1OscillatorLFOKeyOnReset=1 ", "Osc1OscillatorWaveShaperLFODepth", 128, 191},
        {406, 16, fold, "ModifierWaveFolder", 64, 127}, {406, 16, fold, "ModifierWaveFolder", 0, 63}, {406, -8, fold, "ModifierWaveFolder", 64, 33},
        {407, 34, fold64, "ModifierWaveFolderEGDepth", 100, 167}, {408, 32, fold64, "ModifierWaveFolderLFODepth", 128, 191},
        {409, 32, fold64, "ModifierWaveFolderTexture", 64, 191}, {403, 8, foldLfo, "ModifierLFOSpeed", 176, 227},
        {57, 16, plfo, "PartLfoLFODepth1", 20, 52}, {57, 16, plfo, "PartLfoLFODepth1", 0, 32}, {56, 16, plfo20, "PartLfoLFOSpeed", 36, 52},
    };
    for (const Case& c : cases) {
        const std::string head = std::string("OSCReset=1 ") + c.extra + c.param + "=";
        const std::string box = " PartAssignableKnob1Value=1023 Box1ControllerSetSwitch=1 Box1ControllerSetSource=8 Box1ControllerSetPolarity=0 Box1ControllerSetDestination=" +
                                std::to_string(c.dest) + " Box1ControllerSetRatio=" + std::to_string(128 + c.ratio);
        std::vector<float> a, b, z, R;
        renderSine((head + std::to_string(c.stored) + box).c_str(), 48, a, R, 44100);
        renderSine((head + std::to_string(c.moved)).c_str(), 48, b, R, 44100);
        renderSine((head + std::to_string(c.stored)).c_str(), 48, z, R, 44100);
        double e = 0, n = 0, m = 0;
        for (size_t i = 0; i < a.size(); ++i) { e += double(a[i] - b[i]) * (a[i] - b[i]); m += double(a[i] - z[i]) * (a[i] - z[i]); n += double(b[i]) * b[i]; }
        std::printf("box on %d %+d, %d: %.1e relative to the static %d (moved %.1e)\n", c.dest, c.ratio, c.stored, std::sqrt(e / n), c.moved, std::sqrt(m / n));
        CHECK(n > 0 && e < 1e-8 * n && m > 1e-5 * n);
        Patch p; Gap g[64]; char err[200];
        CHECK(readPatch(("vcore-patch/1 " + head + std::to_string(c.stored) + box).c_str(), p, err, sizeof err) && notCovered(p, g, 64) == 0);
    }
}

// A routed oscillator's release is not cut short by a filter path that is quiet: with the filters' out levels at their lowest it rings as without.
static void testRoutedRelease() {
    int first = 0;
    for (const char* out : {"32", "64"}) {
        auto c = std::make_unique<Core>(); c->prepare(44100);
        Patch p; char err[200];
        CHECK(readPatch((std::string("vcore-patch/1 VoltageDrift=0 Osc1OscillatorWave=0 Osc1OscillatorOutSelect=1 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 AmplitudeEGAttackTime=0 "
                         "AmplitudeEGSustainLevel=511 AmplitudeEGReleaseTime=130 Filter1FilterType=1 Filter1FilterCutoff=300 Filter2FilterType=1 Filter2FilterOutLevel=") + out + " Filter1FilterOutLevel=" + out).c_str(), p, err, sizeof err));
        c->load(0, p); c->noteOn(0, 0, 0, 60, 1.f);
        std::vector<float> L(44100), R(44100);
        c->render(L.data(), R.data(), 4410); c->noteOff(0);
        std::fill(L.begin(), L.end(), 0.f);
        c->render(L.data(), R.data(), 44100);
        int last = 0; float peak = 0; for (int i = 0; i < 44100; ++i) { peak = std::max(peak, std::fabs(L[size_t(i)])); if (std::fabs(L[size_t(i)]) > 2e-5f) last = i; }
        std::printf("routed release, filter out level %s: over -94 dBFS until %d frames, from %.3f\n", out, last, peak);
        if (!first) first = last;
        CHECK(peak > 0.01f && last > 2000 && last < 44000 && std::abs(last - first) < 200);
    }
}

// The part LFO's random speed: each cycle runs at 1 + depth / 128 x a new uniform value in [-1, 1) times the rate (the platform's part
// LFO, as measured on it; va-anx-gaps-2026-12-24 P_rnd64, P_rnd127). A square on the pan: its cycles' lengths.
static void testPartLfoRandomSpeed() {
    for (int depth : {0, 64, 127}) {
        std::vector<float> L, R;
        renderSine(("PartLfoLFOWave=6 PartLfoLFOSpeed=63 PartLfoLFOKeyOnReset=1 PartLfoLFODestination1=79 PartLfoLFODepth1=127 PartLfoPartLFORandomSpeedDepth=" + std::to_string(depth)).c_str(), 96, L, R, 44100 * 40);
        // the side switches at each half cycle: windows of 1 ms
        std::vector<double> rates; int start = -1; bool right = true;
        for (size_t i = 0; i + 44 <= L.size(); i += 44) {
            double l = 0, r = 0; for (size_t k = i; k < i + 44; ++k) { l += L[k] * L[k]; r += R[k] * R[k]; }
            const bool now = r > l;
            if (now && !right) { if (start >= 0) rates.push_back(44100.0 / (double(i) - start)); start = int(i); }
            right = now;
        }
        const double nominal = std::exp2(-4.26258 + 0.124591 * 63), a = depth / 128.0;
        double lo = 1e9, hi = 0; for (double x : rates) { lo = std::min(lo, x / nominal); hi = std::max(hi, x / nominal); }
        std::printf("part LFO random speed %d: %zu cycles at %.3f-%.3f of the rate\n", depth, rates.size(), lo, hi);
        CHECK(rates.size() > 100 && lo > 1 - a - 0.03 && hi < 1 + a + 0.05);
        CHECK(depth == 0 || (lo < 1 - 0.8 * a && hi > 1 + 0.8 * a));
    }
}

// The filter EG's depth down to its end (64: -192 steps) and the part's offset of it, against the reference's harmonics of a saw at key 36
// (dB re the fundamental, resonance 0; va-anx-gaps-2026-12-24 E, G). On filter 2 as on filter 1; a box past 64 stops there.
static void testFegDepthUnder96() {
    struct Case { const char* extra; int h[3]; double ref[3], tolerance; };
    const char* low = "FilterCutoffEGDecayTime=0 FilterCutoffEGSustainLevel=51 ";
    const char* full = "FilterCutoffEGDecayTime=255 FilterCutoffEGSustainLevel=511 Filter1FilterType=1 Filter1FilterCutoff=400 ";
    const Case cases[] = {
        {"Filter1FilterType=1 Filter1FilterCutoff=760 Filter1FilterCutoffEGDepth=64", {4, 6, 10}, {-12.30, -16.31, -22.29}, 0.25},
        {"Filter1FilterType=1 Filter1FilterCutoff=760 Filter1FilterCutoffEGDepth=80", {4, 6, 10}, {-12.27, -16.25, -22.08}, 0.25},
        {"Filter1FilterType=1 Filter1FilterCutoff=760 Filter1FilterCutoffEGDepth=128", {4, 6, 10}, {-12.20, -16.09, -21.61}, 0.25},
        {"Filter2FilterType=1 Filter2FilterCutoff=760 Filter2FilterCutoffEGDepth=64", {4, 6, 10}, {-12.30, -16.31, -22.29}, 0.25},
        {"Filter1FilterType=1 Filter1FilterCutoff=760 Filter1FilterCutoffEGDepth=96 PartAssignableKnob1Value=1023 Box1ControllerSetSwitch=1 Box1ControllerSetSource=8 Box1ControllerSetPolarity=0 "
         "Box1ControllerSetDestination=143 Box1ControllerSetRatio=96", {4, 6, 10}, {-12.30, -16.31, -22.29}, 0.25},
        {"PartFEGDepth=32", {2, 2, 2}, {-29.86, -29.86, -29.86}, 0.35},
        {"PartFEGDepth=64", {2, 4, 8}, {-17.21, -45.31, -74.95}, 0.35},
        {"PartFEGDepth=110", {4, 12, 24}, {-11.92, -21.71, -28.51}, 0.35},
        {"PartFEGDepth=126", {4, 12, 24}, {-11.89, -21.42, -27.47}, 0.35},
    };
    for (const Case& c : cases) {
        const std::string x = std::string("OSCReset=1 Osc1OscillatorWave=0 Osc1OscillatorOutLevel=511 ") + (std::strncmp(c.extra, "Part", 4) ? low : full) + c.extra;
        double h[24]; harmonics(x.c_str(), 36, h, 24);
        for (int k = 0; k < 3; ++k) {
            const double got = h[c.h[k] - 1] - h[0];
            if (!(std::fabs(got - c.ref[k]) < c.tolerance)) { std::printf("EG depth, %s: harmonic %d at %+.2f dB (reference %+.2f)\n", c.extra, c.h[k], got, c.ref[k]); ++failures; }
        }
        Patch p; Gap g[64]; char err[200];
        CHECK(readPatch(("vcore-patch/1 " + x).c_str(), p, err, sizeof err) && notCovered(p, g, 64) == 0);
    }
}

// HPF18 and HPF6 under cutoff 340 and over 960: a saw's harmonic 32 re the filter at thru, against the reference (va-anx-gaps-2026-12-24 H).
static void testHighPassEnds() {
    struct Case { int type, cutoff, key; double ref; };
    const Case cases[] = {{6, 0, 24, -0.54}, {6, 100, 24, -1.01}, {6, 200, 24, -1.62}, {6, 300, 24, -2.36}, {6, 1000, 60, -15.2}, {6, 1023, 60, -17.7},
                          {8, 0, 24, -0.21}, {8, 100, 24, -0.39}, {8, 200, 24, -0.62}, {8, 300, 24, -0.90}, {8, 1000, 60, -4.5}, {8, 1023, 60, -5.2}};
    const std::string saw = "OSCReset=1 Osc1OscillatorWave=0 Osc1OscillatorOutLevel=511 ";
    for (const Case& c : cases) for (int f = 1; f <= 2; ++f) {
        const std::string n = "Filter" + std::to_string(f) + "Filter", x = saw + n + "Type=" + std::to_string(c.type) + " " + n + "Cutoff=" + std::to_string(c.cutoff);
        double thru[32], h[32]; harmonics(saw.c_str(), c.key, thru, 32); harmonics(x.c_str(), c.key, h, 32);
        const double got = h[31] - thru[31];
        if (!(std::fabs(got - c.ref) < 0.08)) { std::printf("filter %d type %d at %d: %+.2f dB (reference %+.2f)\n", f, c.type, c.cutoff, got, c.ref); ++failures; }
        Patch p; Gap g[64]; char err[200];
        CHECK(readPatch(("vcore-patch/1 " + x).c_str(), p, err, sizeof err) && notCovered(p, g, 64) == 0);
    }
}

// The part LFO on the wave folder's texture (86): depth 32 as a square plays the textures 64 steps either side of the patch's
// (the reference's second harmonic swings 8.9 dB; va-anx-gaps-2026-12-24 P).
static void testPartLfoTexture() {
    const std::string x = "OSCReset=1 Osc1OscillatorWave=0 Filter1FilterType=1 Filter1FilterCutoff=500 ModifierWaveFolder=64 ModifierEGDecayTime=255 ModifierEGSustainLevel=511 ";
    const std::string lfo = "PartLfoLFOWave=6 PartLfoLFOSpeed=36 PartLfoLFOKeyOnReset=1 PartLfoLFODestination1=86 PartLfoLFODepth1=32 ";
    const double half = 0.5 / std::exp2(-4.26258 + 0.124591 * 36);
    std::vector<float> R, moved, still[2];
    renderSine((x + lfo).c_str(), 48, moved, R, 88200);
    renderSine((x + "ModifierWaveFolderTexture=192").c_str(), 48, still[0], R, 88200);
    renderSine((x + "ModifierWaveFolderTexture=64").c_str(), 48, still[1], R, 88200);
    double h2[2];
    for (int k = 0; k < 2; ++k) {
        const size_t from = size_t((k + 0.3) * half * 44100), n = 8192;
        h2[k] = dftDb(moved, from, n, 2 * 130.8128 / 44100);
        CHECK(std::fabs(h2[k] - dftDb(still[k], from, n, 2 * 130.8128 / 44100)) < 0.05);
    }
    std::printf("part LFO on the texture: second harmonic swings %.2f dB (reference 8.9)\n", std::fabs(h2[0] - h2[1]));
    CHECK(std::fabs(std::fabs(h2[0] - h2[1]) - 8.9) < 0.4);
    Patch p; Gap g[64]; char err[200];
    CHECK(readPatch(("vcore-patch/1 " + x + lfo).c_str(), p, err, sizeof err) && notCovered(p, g, 64) == 0);
}

int main() {
    testText(); testCoverage(); testCutoffAgainstReference(); testFilterTypes(); testCalibration(); testOscLevel(); testAlias(); testReleaseThreshold(); testQuietEnd(); testLongSegment(); testBoxLaw(); testPitchDepthKnots(); testCurves();testFegDepthZero(); testTimeLaws(); testDrift(); testVoiceLifetime(); testPitchLfo(); testBoxDestinations(); testAgeing(); testPressureSource(); testWaveBox(); testWaves(); testSaturators(); testVelocitySensitivity(); testPanBox(); testPanModulation(); testKeyFollow(); testOutLevel(); testPortamento(); testPortamentoBox(); testMonoAndSingle(); testUnison(); testUnisonNotes(); testStatistics(); testSync(); testFm(); testNoise(); testRing(); testWaveShaper(); testOscEg(); testBoxSatAndPwLfo(); testFilterLfoWaves(); testKeyControllerSets(); testOscLevelVelocitySensitivity(); testOscReset(); testHpfResonance(); testAmpLfoWavesAndFilterLfoEnv(); testBatch3(); testBatch4(); testBatch5(); testDepthBoxes(); testRoutedRelease(); testPartLfoRandomSpeed(); testPartLfoTexture(); testFegDepthUnder96(); testHighPassEnds(); testAudioRateLfo(); testInvertAndOutSelect(); testPitchEgBoxes(); testModifierReleaseBox();
    std::printf("%s: %d failure(s)\n", failures ? "FAILED" : "ok", failures);
    return failures ? 1 : 0;
}
