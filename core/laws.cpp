// SPDX-License-Identifier: AGPL-3.0-or-later
// The reference's measured laws, applied once per sound at load time (main thread: libm allowed
// here, never in the audio path). Sources and fit errors: docs/coverage.md.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "vcore.h"

namespace vcore {
namespace {

struct Law { const float* x; const float* y; int n; int lo, hi; };
#include "laws.inc"
#include "folder.inc"

inline float foldMixLin(int16_t raw) {
    const uint16_t w = uint16_t(raw);
    if (w & 0x8000u) return 0.f;
    return (1.f + float(w & 0x7ffu) * (1.f / 2048.f)) / float(1u << (16u - (w >> 11u)));
}
inline int partEgTimeOff(int raw) { return raw == 127 ? 255 : int(std::round((raw - 64) * 255.0 / 64.0)); }
inline int partEgSusOff(int raw) { return raw == 127 ? 511 : int(std::round((raw - 64) * 511.0 / 64.0)); }

// Linear between knots, held at the ends.
float at(const Law& l, float x) {
    if (x <= l.x[0]) return l.y[0];
    for (int i = 1; i < l.n; ++i)
        if (x <= l.x[i]) return l.y[i - 1] + (l.y[i] - l.y[i - 1]) * (x - l.x[i - 1]) / (l.x[i] - l.x[i - 1]);
    return l.y[l.n - 1];
}

// Calibration and noise gain defaults live in vcore::ModelParams (core/voices.h):
//   calibrationDb = -11.40 dB (va-round5 V1: one held saw at key 60, out level 511, filters thru, amplitude level 511)
//   noiseGain = 1.1375 (va-units-2026-12-14: tone 64, level 511 -2.68 dB RMS under the sine at 511)

// Release laws (measured on sine probes at release 160 with sustain 140-511, on probe A, and at
// release 145 on 78 notes of 0.005-1 s at sustains 140-511, decays 120-180 and attack 80): the law is
// chosen by the level at the note-off alone, also during the attack or the decay. From a level at or
// above the threshold (ModelParams::releaseThreshold = 0.443) the release follows its table and ends
// where a straight line in dB is 53 dB down; under it the release runs ModelParams::lowReleaseRate (0.912)
// times as fast and ends 87 dB down.
constexpr double kEndHighDb = -53.0, kEndLowDb = -87.0;

// Filter EG depth: 0.5 semitone of fc a step from 256 (va-round5 F2: depth 300 at cutoff 540 sounds 22.05 semitones over the static
// cutoff; on the earlier cutoff scale 0.5025, depths 96-446 within 0.08-0.11 semitone RMS, conv-cutoff), 256 a true zero (sustain
// 0 and 511 sound the same there). The depth stops at +-192 steps
// (va-round3 R1 G_*: a box driving it past 448 sounds as the static 448 within 0.01 dB).
// The part's filter offsets (0-127, 64 none; va-round4 K3: a saw at key 60 through LPF24, the EG at full sustain and released at
// once). FEG Depth adds 3 depth steps a unit to the EG's depth (1.60 semitones a unit on the earlier cutoff scale, 56-72 within 0.04; it scales with the EG
// level: none at sustain 0, K0), as depth steps before the depth's stop; Filter Cutoff Frequency adds 16 raw cutoff steps a unit
// (60-72 at 636 and 72 at 450 land on the static ladder's Hz within 0.3 semitone; 96 opens the filter). The performance's own
// offsets add to the part's unit for unit (K3: 72 + 72 sounds as 80): the converter folds them into these.
constexpr double kPartFegStepsPerUnit = 3;  // 1.5 semitones a unit (round 5, the semitone scale of fc: K3's PartFEGDepth=72 within 0.05 dB RMS)
constexpr int kPartCutoffPerUnit = 16;
// Voltage drift (sines held 8 and 30 s, 4 voices a take; 16 short notes; noise through LPF24 at 636):
// pitch = mean + static (uniform, sd as given) + amplitude x r(t), r linear between uniform knots in [-1, 1]
// every 2.85 s (knot spacing fitted on drift 127: 2.8-2.9 s). Cents, at drift 0 / 32 / 64 / 80 / 100 / 127; linear between.
// 64: mean +0.85 (12 voices over 30 s +0.75, 16 note starts +1.03), static sd 1.0, amplitude 3.6 (within-voice
// sd 1.8 less the tracker's 0.6). Over 64 (va-round8 D: four sines held 30 s, three takes, 12 voices; 16 note starts): the voices'
// mean offset (the held and the note starts' means averaged), the movement's amplitude from the within-voice sd (less the tracker's 0.6,
// over the 0.43 sd of r about a 29 s mean), the static sd from the voices' means less the movement's share of them (0.178 amplitude).
// The cutoff: a static offset per voice, uniform within +-the half-width (semitones; va-round8 DC: a saw at key 36 through LPF24 at 600,
// each of 16 notes' cutoff fitted on harmonics 1-14 with the filter's own response, within 0.01 dB: sd 0.30 / 0.77 / 1.67 / 3.99 at
// 64 / 80 / 100 / 127, means within their standard errors of 0; 32: half of 64's, not measured).
constexpr float kDriftX[] = {0, 32, 64, 80, 100, 127};  // knot values (driftMean/StaticSd/Amp/Cut, driftPeriod) in ModelParams

// Oscillator band-limiting (saw and pulse alone, filters thru, drift 0, every key 36-108): quarter-octave
// levels of floor(2^(n/4)) harmonics; with u = 4 log2(F / f0), level floor(u) + 1 weighs u - floor(u)
// (F = 18530 Hz, 75 keys within 0.1 %). The harmonics also roll off with frequency, the same for saw and
// pulse (dB at the centre of each kHz, 0.5 .. 17.5 kHz; extended at the last slope).
constexpr double kTabF = 18530, kPi = 3.14159265358979323846;
constexpr float kRollDb[] = {0.01f, -0.03f, -0.07f, -0.14f, -0.23f, -0.33f, -0.44f, -0.56f, -0.69f, -0.83f, -0.97f, -1.09f, -1.21f, -1.32f, -1.44f, -1.54f, -1.63f, -1.69f};
double rolloffDb(double f) {
    const double x = f / 1000 - 0.5;
    if (x <= 0) return 0;
    const int i = int(x);
    if (i >= 17) return kRollDb[17] + (kRollDb[17] - kRollDb[16]) * (x - 17);
    return kRollDb[i] + (kRollDb[i + 1] - kRollDb[i]) * (x - i);
}

// Oscillator out level (probe A, one oscillator at a time, key 84; both oscillators, saw and pulse alike within
// 0.05 dB): dB re 511 at 511/420/330/250/160. Under 160 (not covered) the converter's table cubed, which
// fits the measured knots within 0.6 dB, joined at 160; under 80 linear to 0.
// va-round4 W1 (a sine on oscillators 1 and 3 alike, every wave alike): 300 / 164 / 90 -> -9.25 / -19.75 / -30.17 dB. Under 90
// (not covered) the converter's table cubed, joined at 90; under 80 linear to 0.
constexpr float kOscLevelDbX[] = {90, 160, 164, 250, 300, 330, 420, 511}, kOscLevelDbY[] = {-30.17f, -20.15f, -19.75f, -12.42f, -9.25f, -7.59f, -3.39f, 0};
constexpr float kOscLevelLowX[] = {8, 16, 32, 48, 64, 80, 90}, kOscLevelLowY[] = {-72.22f, -61.41f, -49.17f, -41.79f, -36.26f, -32.23f, -30.17f};
float oscLevel(int level) {
    if (level <= 1) return 0.f;
    if (level >= 90) {
        const Law db{kOscLevelDbX, kOscLevelDbY, 8, 90, 511};
        return float(std::pow(10.0, at(db, float(level)) / 20));
    }
    if (level >= 8) {
        const Law lo{kOscLevelLowX, kOscLevelLowY, 7, 8, 90};
        return float(std::pow(10.0, at(lo, float(level)) / 20));
    }
    return float(std::pow(10.0, kOscLevelLowY[0] / 20) * (level - 1) / 7.0);
}
// Pulse width (W1 PW_*: harmonic n of a square at width w is |sin(pi n w)| / n, fitted within 0.03 dB): w = 0.01 + 0.98 raw / 256
// (0-240 within 0.0005; 255 reads 0.99, here 0.986), 1 % to 99 %; the oscillator's LFO moves it by its depth - 128 raw steps at
// LFO value 1 (W1 PM_*: 8.02 / 32.05 / 64.06 at depths 136 / 160 / 192).
float pulseWidth(float raw) { const float w = raw >= 255.f ? 0.99f : 0.01f + 0.98f * raw / 256.f; return w < 0.01f ? 0.01f : w > 0.99f ? 0.99f : w; }

// LFOs (pitch, filter cutoff and amplitude share them; sine on oscillator 1 at key 60, pitch tracked; va-round2 L1/L2).
// Speed, raw -> Hz: linear up to 64 (0.0042709 Hz a step, 0 at 0), log-frequency between knots above (every 8 from 80
// to 320; at 16-step spacing the knots between were predicted within 4 %). Knots up to 320 from the pitch track (sine
// fits, 2-20 s), above from the FM sidebands (336-415).
constexpr float kLfoSpeedX[] = {0, 16, 32, 48, 64, 80, 88, 96, 104, 112, 120, 128, 136, 139, 144, 150, 152, 160, 168, 176, 184, 192, 200, 208, 216, 224, 225, 232, 240, 248, 256, 264, 272, 280, 288, 296, 304, 312, 320, 336, 352, 368, 384, 400, 415};
constexpr float kLfoSpeedY[] = {0, 0.068341f, 0.13669f, 0.20503f, 0.27337f, 0.34697f, 0.41532f, 0.48366f, 0.55199f, 0.62034f, 0.70446f, 0.84114f, 0.97782f, 1.0304f, 1.1461f, 1.2828f, 1.3247f, 1.6613f, 2.0398f, 2.3973f, 2.8178f, 3.5328f, 4.2898f, 5.0048f, 6.3086f, 7.9908f, 8.2432f, 9.6731f, 11.944f, 15.309f, 18.673f, 22.543f, 29.272f, 36.337f, 43.066f, 56.525f, 69.983f, 83.441f, 107.67f, 161.4f, 258.47f, 387.5f, 602.8f, 947.5f, 1356.6f};
constexpr int kLfoSpeedN = sizeof kLfoSpeedX / sizeof kLfoSpeedX[0];
double lfoHz(int raw) {
    if (raw <= 64) return at(Law{kLfoSpeedX, kLfoSpeedY, kLfoSpeedN, 0, 415}, float(raw));
    int i = 5; while (i < kLfoSpeedN - 1 && raw > kLfoSpeedX[i]) ++i;
    const double u = (raw - kLfoSpeedX[i - 1]) / double(kLfoSpeedX[i] - kLfoSpeedX[i - 1]);
    return std::exp((1 - u) * std::log(double(kLfoSpeedY[i - 1])) + u * std::log(double(kLfoSpeedY[i])));
}
// Oscillator pitch LFO depth: steps from 247 -> cents at the LFO's peak (symmetric, the sign inverts); the reference
// moves in 1/2048 octave (0.586 cent); linear between the measured steps (28-123: ten knots from va-round3 R1's box steps,
// C_mw and S_clamp; the line between 80 and 96 was 12.6 and 3.5 cents high at 86 and 92) (the 19 knots added in L2 were predicted within
// 0.1 % by the others, except at 168-184: 9-24 %, now measured).
constexpr float kLfoDepthX[] = {0, 1, 2, 3, 4, 6, 8, 12, 15, 16, 20, 24, 25, 28, 30, 31, 32, 35, 36, 38, 40, 48, 50, 52, 53, 58, 61, 64, 80, 86, 92, 96, 100, 104, 108, 116, 120, 123, 124, 128, 136, 144, 152, 160, 168, 176, 184, 192, 200, 208, 216, 224, 232, 240, 247};
constexpr float kLfoDepthY[] = {0, 0.59f, 0.58f, 1.17f, 1.76f, 2.93f, 4.10f, 5.86f, 7.62f, 7.62f, 9.96f, 14.07f, 14.65f, 17.58f, 21.09f, 21.09f, 21.68f, 24.61f, 27.54f, 32.23f, 37.49f, 57.42f, 62.11f, 67.38f, 69.73f, 82.62f, 92.58f, 97.26f, 137.11f, 150.00f, 184.57f, 205.08f, 225.00f, 244.92f, 264.85f, 304.69f, 324.61f, 345.12f, 345.12f, 365.04f, 404.88f, 444.73f, 484.57f, 525.00f, 564.84f, 624.61f, 825.00f, 1024.80f, 1224.61f, 1424.99f, 1624.80f, 1824.60f, 2024.99f, 2224.82f, 2400.00f};
constexpr int kLfoDepthN = sizeof kLfoDepthX / sizeof kLfoDepthX[0];
// Filter cutoff LFO depth: 25.17 cents of cutoff a step from 256 at the LFO's peak (va-round8 F and round 7 A3: a saw at key 36 through
// LPF24 at 500, a square LFO; each static's swing of harmonics 3-6 matched to the engine's at a fractional depth through the same
// analysis: 24 depths from -128 to +128 steps (8-128 either way) within 0.83 %; the earlier 26.6, fitted through a filter model at
// 8-40 steps, read the swings 4-5 % large). All five waves (0 saw, 1 square, 2 triangle, 3 sine, 4 random/S&H) share the pitch LFO's
// block (va-flfo-waves-2026-12-16: key 84 sine through LPF24 at cutoff 600, depth +-48 steps; waves 0-3 match in shape, phase and
// amplitude within 0.06 % and 0.9-2.2 cents RMS; wave 4 steps once per cycle across +-depth with flat plateaus; phase 90 deg, negative
// depth inversion, speed 100/150/208 and key-on reset on/off all match). Amplitude LFO depth: the gain in dB is -A (1 - value),
// the top at the level (within 0.01 dB), A by steps from 128 (dB, sine in dB within 0.01 dB; linear between knots); the
// amplitude LFO runs a quarter cycle ahead of the pitch LFO (sine, reset on: at the top at the note-on, 80-87 degrees).
constexpr double kLfoCutCentsPerStep = 25.17;
constexpr float kLfoAmpX[] = {0, 4, 8, 12, 16, 24, 32, 40, 48, 64, 80, 96, 104, 112, 120, 124, 127};
constexpr float kLfoAmpY[] = {0, 0.188f, 0.378f, 0.753f, 1.13f, 1.693f, 2.45f, 3.198f, 3.951f, 6.02f, 8.466f, 12.04f, 14.487f, 18.062f, 24.271f, 30.479f, 48.164f};
// the amplitude LFO's depth (steps from 128) as lfoAmp (log2 gain at the LFO's value 1; the sign inverts)
float lfoAmpLaw(int a) { return float(std::copysign(double(at(Law{kLfoAmpX, kLfoAmpY, 17, 0, 127}, float(std::abs(a)))) / 6.0206, double(a))); }
// Delay: 0.00563 d^1.5 s (8-96, within 0.5 %); the LFO runs from the note-on and the delay gates it. Fade-in: the level
// rises as 1 - (1 - u)^2 over 2^((x - 154.5) / 15.7) s (96-214; 128-214 within 1 %).
constexpr float kLfoPhaseDeg[] = {0, 30, 45, 60, 90, 120, 135, 150, 180, 210, 225, 240, 270, 300, 315, 330};
void lfoLaws(Lfo& o, int wave, int speed, int reset, int phase, int delay, int fade, double sr) {
    o.rate = float(std::min(lfoHz(speed) / sr, double(kLfoMaxRate)));
    o.wave = uint8_t(wave);
    o.reset = reset != 0;
    o.phase0 = kLfoPhaseDeg[phase & 15] / 360.f;
    o.delay = float(0.00563 * std::pow(double(delay), 1.5) * sr);
    o.fadeRate = fade ? float(1 / (std::exp2((fade - 154.5) / 15.7) * sr)) : 1e30f;
}

// Portamento (va-round4 P1: a sine glides 60 -> 72, the pitch by zero crossings): linear in semitones, rate by the time
// (semitones a second: a line through 20-80 % of the way, residual 0.02-0.04 semitone from 49, 0.1-0.2 at 8-34); 0 is no glide;
// log-rate between the knots. Time mode 1 (and 3) takes the octave's time whatever the interval (7 / 12 / 24 semitones in
// 0.172 / 0.186 / 0.175 s at 49); modes 2 and 3 start at most 12 semitones away (60 -> 84 from 72). Times 1-7 glide as 8 (va-round7
// A3: an octave at 72 -> 84 5-95 % of the way in 27-44 ms, time 8 in 35-42 ms by the same tracking).
constexpr float kPortaX[] = {8, 12, 18, 24, 34, 49, 64, 80, 96, 112, 127};
constexpr float kPortaRate[] = {332.9f, 267.6f, 219.8f, 172.5f, 123.0f, 68.16f, 36.52f, 17.76f, 7.516f, 2.415f, 0.1219f};
double portaRate(int t) {  // semitones a second
    if (t <= 0) return 1e9;
    int i = 1; while (i < 10 && t > kPortaX[i]) ++i;
    const double u = t <= kPortaX[0] ? 0 : (t - kPortaX[i - 1]) / double(kPortaX[i] - kPortaX[i - 1]);
    return std::exp((1 - u) * std::log(double(kPortaRate[i - 1])) + u * std::log(double(kPortaRate[i])));
}


// The saturators (va-round7 X1, va-coverage-2026-11-22 S, va-sat-drive-2026-12-16):
// Filter 1 and filter 2 share one memoryless waveshaper over the full drive range 0-80 (a filter's acts only where the filter does;
// thru: none): z = g_in(d) x, s = z / sqrt(1 + z^2), y = (g_small(d) / g_in(d)) (s + 0.25 s^2 - dc), x the filter's output over a single
// sine at oscillator level 511 (1.1663 in engine units). For small z (drive 1-32), this reduces to g_small(d) (x + a2 x^2 - dc) with
// a2 = 0.25 g_in(d). Above 32, g_in(d) = 0.104285 * 2^((d - 32) / 8) (exact 6.0206 dB per 8 steps, verified across drives 33-80 and
// oscillator levels 64, 128, 256, 511 and 2-osc in phase: compression within 0.05 dB and harmonics h2-h6 within ~0.1 dB; filter 2 and
// F1+F2 in series match within 0.03 dB on gain and 0.3 dB on h2-h4). g_small(d) is not monotonic in the drive, so every drive 0-80 has
// its own measured small-signal gain (0-31 from X1 / S; 32-80 measured at low amplitude with the tiny compression backed out).
// The amplitude saturator (after the amplitude EG and filter out levels, before the amplitude level; verified 2026-12-17 across
// drives 32-80, oscillator levels 64/160/300/511, amplitude level 300, sustain 128/256, filter 1 out level 80, and series F1=48+A=64)
// shares the same waveshaper shape with its own input scale, asymmetry and input clamp: z = clamp(g_in(d) x, -16/3, 16/3),
// s = z / sqrt(1 + z^2), y = (g_small(d) / g_in(d)) (s + 0.116133 s^2 - dc), with g_in(32) = 0.145096 doubling every 8 drive steps
// (0.0139 dB RMS, max 0.068 dB across 191 harmonic readings on h2-h6; small-signal gains match osc level 160 and 511 within 0.009 dB).
constexpr int kSatLowDrives = 33;  // 0-32 quadratic a2 knots
constexpr float kSatFiltDb[kSatFiltDrives] = {
    0, 0.07f, 0.166f, 0.309f, 0.537f, 0.785f, 0.984f, 1.07f, 1.165f, 1.247f, 1.281f, 1.316f, 1.131f, 0.926f, 0.839f, 1.072f,
    1.298f, 1.378f, 1.288f, 1.198f, 0.908f, 0.603f, 0.53f, 0.727f, 0.906f, 1.09f, 1.231f, 1.369f, 1.509f, 1.589f, 1.581f, 1.573f,
    1.594f, 1.727f, 1.908f, 2.089f, 2.268f, 2.447f, 2.612f, 2.546f, 2.483f, 2.414f, 2.347f, 2.281f, 2.334f, 2.529f, 2.722f, 2.912f,
    3.105f, 3.297f, 3.449f, 3.581f, 3.713f, 3.846f, 3.976f, 4.111f, 4.243f, 4.382f, 4.514f, 4.649f, 4.782f, 5.060f, 5.497f, 5.931f,
    6.368f, 6.805f, 7.349f, 7.981f, 8.615f, 9.247f, 9.881f, 10.446f, 10.980f, 11.517f, 12.145f, 12.806f, 13.467f, 14.128f, 14.780f, 15.432f,
    16.085f};
constexpr float kSatFiltA2[kSatLowDrives] = {0, 0.00181f, 0.00188f, 0.00216f, 0.00224f, 0.00257f, 0.0028f, 0.00291f, 0.00318f, 0.00363f, 0.00396f, 0.00431f, 0.00448f, 0.00513f, 0.0056f, 0.00581f, 0.00633f, 0.00726f, 0.00791f, 0.00862f, 0.0094f, 0.01025f, 0.01117f, 0.01159f, 0.01328f, 0.01448f, 0.01578f, 0.01721f, 0.01876f, 0.02044f, 0.02228f, 0.02427f, 0.02644f};
constexpr double kSatFiltIn32 = 0.104285;  // g_in(32) in reference sine units (a2 = 0.25 * g_in); doubles every 8 drive steps
constexpr float kSatAmpDb[kSatDrives] = {
    0, 0.050f, 0.148f, 0.272f, 0.363f, 0.481f, 0.544f, 0.579f, 0.609f, 0.644f, 0.675f, 0.714f, 0.768f, 0.807f, 0.827f, 0.859f,
    0.878f, 0.889f, 0.909f, 1.103f, 1.291f, 1.484f, 1.617f, 1.716f, 1.787f, 1.588f, 1.291f, 0.995f, 1.026f, 1.080f, 1.133f, 1.189f,
    1.311f, 1.437f, 1.610f, 1.786f, 1.959f, 2.134f, 2.305f, 2.521f, 2.739f, 2.952f, 3.166f, 3.382f, 3.595f, 3.823f, 4.058f, 4.292f,
    4.529f, 4.764f, 4.971f, 5.180f, 5.388f, 5.596f, 5.802f, 6.101f, 6.459f, 6.813f, 7.170f, 7.528f, 7.896f, 8.345f, 8.794f, 9.244f,
    9.691f, 10.139f, 10.666f, 11.201f, 11.737f, 12.274f, 12.863f, 13.457f, 14.044f, 14.639f, 15.279f, 15.917f, 16.561f, 17.231f, 17.899f, 18.571f,
    19.238f};
constexpr float kSatAmpA2[kSatLowDrives] = {0, 0.00115f, 0.00124f, 0.00137f, 0.00148f, 0.00162f, 0.00177f, 0.00191f, 0.00209f, 0.00229f, 0.0025f, 0.00273f, 0.00295f, 0.00324f, 0.00354f, 0.00383f, 0.00417f, 0.00458f, 0.00499f, 0.00545f, 0.00594f, 0.00647f, 0.00705f, 0.00763f, 0.00838f, 0.00914f, 0.00996f, 0.01085f, 0.01182f, 0.01287f, 0.01401f, 0.01526f, 0.01661f};
constexpr double kSatAmpIn32 = 0.145096;    // g_in(32) in reference sine units; doubles every 8 drive steps
constexpr double kSatAmpAlpha = 0.116133;   // quadratic asymmetry weight on s^2 (a2 = alpha * g_in at small signal)
constexpr double kSatUnit = 1.1663;  // the engine's single sine at oscillator level 511, filter open

// Unison (va-round8 U: a sine at keys 60, 84 and 96, each copy's partial read in the left and right channels; va-round7 X1 for the values
// the parts use): mode 1 is two copies at -/+ the detune in cents (0-15: within 0.07 cent), each 3.01 dB down (1 / sqrt 2); mode 2 four at
// -2, -2/3, +2/3 and +2 times it (within 0.06 cent), each 6.02 dB down. The flat copies sit left, the sharp right: the near channel at the
// copy's level, the far one attenuated by the spread (dB at spread 0-15, read within 0.01 dB; mode 2's inner copies as mode 1's at 2/3 of the
// spread, its outer ones at twice it; past -60 dB, under the method's floor, silent). The same at every key; a glide moves the copies together.
constexpr float kUniFarDb[3][16] = {
    {0, 0, -0.38f, -0.38f, -0.75f, -1.50f, -1.88f, -2.63f, -3.39f, -4.51f, -5.64f, -6.77f, -8.66f, -10.16f, -12.42f, -14.68f},  // mode 1
    {0, 0, 0, -0.38f, -0.38f, -0.75f, -0.75f, -1.13f, -1.51f, -1.88f, -2.26f, -3.01f, -3.39f, -4.14f, -4.89f, -5.65f},           // mode 2 inner
    {0, -0.38f, -0.75f, -1.88f, -3.39f, -5.65f, -8.65f, -12.42f, -17.66f, -26.28f, -44.97f, -200, -200, -200, -200, -200}};    // mode 2 outer
void unisonLaws(Sound& s, const Patch& q) {
    const int u = std::min(2, int(q[Unison]));
    s.unison = uint8_t(1 << u);
    for (auto& sp : s.uniGain) for (auto& side : sp) for (float& x : side) x = 1;
    for (float& x : s.uniMul) x = 0;
    if (!u) return;
    const float g = u == 1 ? float(std::sqrt(0.5)) : 0.5f;
    static const float kMul[2][4] = {{-1, 1}, {-2, -2.f / 3, 2.f / 3, 2}};
    for (int k = 0; k < s.unison; ++k) {
        const float m = kMul[u - 1][k];
        s.uniMul[k] = m / 100;
        for (int sp = 0; sp < 16; ++sp) {
            const float far = g * float(std::pow(10.0, kUniFarDb[u == 1 ? 0 : std::fabs(m) > 1 ? 2 : 1][sp] / 20));
            s.uniGain[sp][0][k] = m < 0 ? g : far; s.uniGain[sp][1][k] = m < 0 ? far : g;
        }
    }
}

// The pan box (118; va-coverage-2026-11-22 P: a sine at key 60, the wheel stepping through a +32 and a -32 box): a balance, 128 steps at
// a full box within +-64 (trunc(sum x 128 / 8192)); the near side at its level, the far side (left for a positive sum) down by this table
// of the steps (dB; 63 and 64 silent). Each step's reading is the stepped level's plateau (the still takes at the wheel's 48 and 96 equal
// it within 0.001 dB; the negative sweep's mirror equals the positive's at every step)
constexpr float kPanDb[65] = {0, 0, 0, 0, 0, -0.376, -0.376, -0.376, -0.376, -0.376, -0.753, -0.753, -0.753, -1.129, -1.129, -1.505, -1.505, -1.881, -1.881, -2.258, -2.258, -2.634, -3.01, -3.387, -3.387, -3.763, -4.139, -4.515, -4.892, -5.268, -5.644, -6.021, -6.397, -6.773, -7.526, -7.902, -8.655, -9.031, -9.783, -10.16, -10.912, -11.665, -12.417, -13.17, -13.923, -14.675, -15.804, -16.557, -17.685, -18.814, -20.319, -21.448, -22.953, -24.835, -26.34, -28.598, -30.856, -33.49, -36.5, -40.639, -45.531, -52.68, -64.721, -200, -200};

// ---- the filters ------------------------------------------------------------------------------------------------------------
// va-round5 F1: every type is a cascade of the reference's sections (core.cpp filterRun, filterControl), read within 0.001 dB on a
// 32.7 Hz saw's harmonics against thru. The cutoff law gives the reference's fc (Hz) at each raw value (F3: LPF12 every 8 raw
// steps, its F and q fitted within 0.001 dB); a section's undamped coefficient is Ft = 2 sin(pi fc / 44100), its damping
// q = 2^(1 - r / 32) at resonance r (r 64 / 128 / 192 / 255: 0.5 / 0.125 / 0.031 / 0.0079, within 1 %), F = Ft (1 - min(q, 1) Ft / 4)
// (within 0.4 % over every cutoff and resonance), q at most max(1, 3 - 2F) (864-1023 at r < 32), and the resonant low-pass section
// carries a one-zero (1 - k) lp[n] + k lp[n - 1] with k = max(0, fc / 44100 - 0.5 q^2); a one-pole's c = 1 - e^(-2 pi fc / 44100)
// (LPF6 and LPF18 at 540-960 within 0.3 %). The filter EG adds 0.5 semitone of fc a depth step (F2: depth 300 at 540 sounds at
// 22.0 semitones over the static cutoff).
#include "filters.inc"
double filterFc(int c) {  // log-frequency between the knots
    int i = 1; while (i < kFcN - 1 && c > kFcX[i]) ++i;
    const double u = std::max(0.0, std::min(1.0, (c - kFcX[i - 1]) / double(kFcX[i] - kFcX[i - 1])));
    return std::exp((1 - u) * std::log(double(kFcY[i - 1])) + u * std::log(double(kFcY[i])));
}
}  // namespace
int satIndex(int drive) { return drive >= 0 && drive < kSatDrives ? drive : -1; }
double cutoffHz(int raw) { return filterFc(std::max(0, std::min(1023, raw))); }
namespace {
// Part velocity curve (va-vkm-2026-12-16: 16 depth/offset combinations x 9 velocities, 0.026 dB RMS, max 0.092 dB;
// verified on both amplitude and filter cutoff velocity sensitivities): transforms incoming MIDI velocity v (0..127)
// before all velocity sensitivities: v' = clamp(v * depth / 64 + (offset - 64) * 2, 0, 127).
double velCurve(int v, int depth, int offset) {
    return std::max(0.0, std::min(127.0, v * (depth / 64.0) + (offset - 64) * 2.0));
}

// Level velocity sensitivity (va-coverage-2026-11-22 G; extended to 1..511 in va-vkm-2026-12-16; confirmed identical on
// Osc1/2/3 out level in 2026-12-17 across -255..+255 and levels 300/511, 0.105 dB RMS): the gain is the amplitude level
// law's at x = 511 - c u against its value at 511, where u = 127 - v' for a positive sensitivity s (raw - 256), or v'
// for a negative one (v' after PartVelocitySensitivityDepth/Offset). Slope c by |s|: for |s| <= 128,
// c = (|s| / 32) * scale; for |s| > 128, c = (512 / (256 - |s|)) * scale, with scale = 128/127 for s > 0 and 1 for s < 0
// (288 readings across +128..+255 and -144..-255 down to -40 dB: 0.097 dB RMS; under the level law's 56, (x / 511)^2).
void levelVelocityLaw(float out[128], int sens, int depth, int offset) {
    const double top = at(kAmpLevel, 511);
    const int a = std::abs(sens);
    const double scale = sens > 0 ? 128.0 / 127.0 : 1.0;
    const double k = a == 0 ? 0.0 : (a <= 128 ? a / 32.0 : 512.0 / (256.0 - a)) * scale;
    for (int v = 0; v < 128; ++v) {
        const double ve = velCurve(v, depth, offset);
        const double u = sens > 0 ? 127.0 - ve : sens < 0 ? ve : 0.0;
        const double x = 511.0 - k * u;
        double g;
        if (x >= 56.0) g = std::pow(10.0, (at(kAmpLevel, float(x)) - top) / 20.0);
        else if (x > 0.0) { const double r = x / 511.0; g = r * r; }
        else g = 0.0;
        out[v] = float(g);
    }
}

// Amplitude level key follow (va-coverage-2026-11-22 H; ceiling verified across amplitude levels 128-511 and with
// velocity sensitivity in va-vkm-2026-12-16): dB = -slope (key - 60), linear in the key (within 0.02 dB); the combined
// velocity + key-follow gain stops at the amplitude level's top (511: ampHeadroom = level(511) / level(AmplitudeLevel)).
constexpr float kKeyAmpX[] = {0, 8, 16, 32, 64, 96, 127}, kKeyAmpSlope[] = {0, 0.03129f, 0.06263f, 0.12538f, 0.2508f, 0.37617f, 0.5019f};
void ampKeyLaw(Sound& s, int follow, int level) {
    const double slope = at(Law{kKeyAmpX, kKeyAmpSlope, 7, 0, 127}, float(follow)), top = at(kAmpLevel, 511) - at(kAmpLevel, float(level));
    s.ampHeadroom = float(std::pow(10.0, top / 20.0));
    for (int k = 0; k < 128; ++k) s.keyAmp[k] = float(std::pow(10.0, (-slope * (k - 60)) / 20.0));
}

void velocityLaws(Sound& s, int f, int cut, int feg, int res, int sat, int depth, int offset) {
    for (int v = 0; v < 128; ++v) {
        const double ve = velCurve(v, depth, offset);
        const float vc = float(cut < 0 ? 128.0 - ve : ve), vf = float(feg < 0 ? 128.0 - ve : ve);
        const double c = std::abs(cut) * at(Law{kVelX, kVelCut, 5, 1, 127}, vc);
        s.velCut[f][v] = int16_t(std::max(-1000.0, std::min(1000.0, std::round(c * 8))));
        const double m = std::max(0.0, 1 + std::abs(feg) * double(at(Law{kVelFegX, kVelFeg, 3, 1, 127}, vf)));
        s.velFeg[f][v] = uint8_t(std::min(255.0, std::round(m * 128)));
        // resonance velocity sensitivity (verified 2026-12-17 across v=1,16,32,64,96,112,127, sens +-64/+-128/+-255, F1 & F2):
        // trunc(-res * (127 - ve) / 256) for res > 0; trunc(res * ve / 256) for res < 0.
        const int rr = res > 0 ? int(-res * (127.0 - ve) / 256.0) : res < 0 ? int(res * ve / 256.0) : 0;
        s.velRes[f][v] = int8_t(std::max(-127, std::min(0, rr)));
        // saturator drive velocity sensitivity (verified 2026-12-17 across v=1..127, sens +-32/+-64/+-128/+-255, F1 & F2, and velCurve):
        // trunc(sat * 80 * ve / 32768) added to the filter's saturator drive before clamping to [0, 80] (raises from 0 too).
        const int ds = sat ? int(sat * 80.0 * ve / 32768.0) : 0;
        s.velSat[f][v] = int8_t(std::max(-80, std::min(80, ds)));
    }
}

double log2Coef(double tau, double sr) { return -1.0 / (tau * sr * std::log(2.0)); }  // per frame
double attackTau(int raw) { return raw >= 100 ? at(kAmpAttack, float(raw)) : at(kShortAttack, float(raw < 96 ? raw : 96)); }

void envelope(Env& e, double a, double d, double s, double r, double sr, double releaseThreshold, double lowReleaseRate) {
    e.la = float(log2Coef(a, sr));
    e.ld = float(log2Coef(d, sr));
    e.lr = float(log2Coef(r, sr));
    e.lrLow = float(log2Coef(r / lowReleaseRate, sr));
    e.sustain = float(s);
    e.endHigh = float(std::pow(10.0, kEndHighDb / 20));
    e.endLow = float(std::pow(10.0, kEndLowDb / 20));
    e.threshold = float(releaseThreshold);
}
}  // namespace

// Level n holds the saw (rising, -1..1) with its roll-off taken at the pitch where the level plays alone. The other waves against
// the saw (va-round4 W1, harmonics re the saw's at the same key and out level, keys 36-72): saw 2 is the saw's harmonics x 1.148
// (+1.2 dB) with the fundamental x 1.493 (+3.48 dB) (within 0.3 dB to the 9th harmonic, 0.8 dB at the 21st at key 72); the
// triangle (odd harmonics 1 / n^2, alternating) has its fundamental x 1.496 (+3.50; h3-h11 within 0.06 dB of 1 / n^2); the
// sine x 1.832 (+5.25 dB, 5.15-5.32 over the keys), nothing else (under -100 dB). All band-limited as the saw (the same
// harmonics at keys 84-108, saw 2 two more at 84).
static float gTab[4 * kLevels * (kTabN + 1) + kTabN + 1];  // saw, square, triangle, saw 2 levels, then the one sine level
static bool buildTables() {
    static double sn[kTabN];
    for (int k = 0; k < kTabN; ++k) sn[k] = std::sin(2 * kPi * k / kTabN);
    for (int n = 0; n < kLevels; ++n) {
        const int H = std::min(int(std::floor(std::exp2(n / 4.0) + 1e-9)), kTabN / 2 - 1);
        const double f0 = kTabF / std::exp2(n / 4.0);
        double c[kTabN / 2];
        for (int h = 1; h <= H; ++h) c[h] = -2 / (kPi * h) * std::pow(10.0, rolloffDb(h * f0) / 20);
        float* t = gTab + n * (kTabN + 1);
        for (int k = 0; k < kTabN; ++k) {
            double y = 0;
            for (int h = 1; h <= H; ++h) y += c[h] * sn[(h * k) & (kTabN - 1)];
            t[k] = float(y);
        }
        t[kTabN] = t[0];
        float* q = t + kLevels * (kTabN + 1);
        for (int k = 0; k <= kTabN; ++k) q[k] = t[k] - t[(k + kTabN / 2) & (kTabN - 1)];
        float* tri = t + 2 * kLevels * (kTabN + 1);
        float* s2 = t + 3 * kLevels * (kTabN + 1);
        double g[kTabN / 2];  // the triangle's gain a harmonic (left-to-right, as the product it replaces)
        const double r0 = rolloffDb(f0);
        for (int h = 1; h <= H; h += 2) g[h] = c[1] * 1.496 * ((h >> 1) & 1 ? -1 : 1) / (double(h) * h) * std::pow(10.0, (rolloffDb(h * f0) - r0) / 20);
        for (int k = 0; k < kTabN; ++k) {
            double y = 0;
            for (int h = 1; h <= H; h += 2) y += g[h] * sn[(h * k) & (kTabN - 1)];
            tri[k] = float(y);
            s2[k] = float(1.148 * t[k] + (1.493 - 1.148) * c[1] * sn[k]);
        }
        tri[kTabN] = tri[0]; s2[kTabN] = s2[0];
    }
    float* sine = gTab + 4 * kLevels * (kTabN + 1);
    for (int k = 0; k <= kTabN; ++k) sine[k] = float(-2 / kPi * 1.832 * sn[k & (kTabN - 1)]);
    return true;
}
static bool buildTablesTraced() {
    const char* e = std::getenv("OSCAIRN_VA_TRACE");  // "1": one stderr line with the build time (once a process)
    if (!e || e[0] != '1' || e[1]) return buildTables();
    const auto t0 = std::chrono::steady_clock::now();
    buildTables();
    std::fprintf(stderr, "oscairn-va: tables built in %.1f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    return true;
}
const float* bandTables() { static const bool built = buildTablesTraced(); (void)built; return gTab; }

// ---- laws at every raw value (control rate: the controller boxes move a destination's raw value) ------------------
namespace {
double pitchDepthSemi(int d) { return std::copysign(double(at(Law{kLfoDepthX, kLfoDepthY, kLfoDepthN, 0, 247}, float(std::abs(d)))), double(d)) / 100; }
// Filter EG decay and release share one law (va-round3 R2 FD_/FR_: equal within 1 % at 176, 208, 232 and 255): the
// generated tables to 208, then 220-255 fitted on the first 15-70 % of the segment (a saw through LPF24 read against a static
// depth bank, reference against reference; the method reads the engine's own law back within 1 % at 176-208). Under 144 the
// amplitude decay's table stands in (not covered). Past 70 % of the way the reference runs slower than one exponential
// (at 144: 0.13 of the way left at 0.3 s against 0.02): not modelled (docs/acceptance.md).
constexpr float kFegTimeX[] = {144, 148, 152, 156, 160, 164, 168, 172, 176, 180, 184, 188, 192, 196, 200, 204, 208, 220, 232, 244, 255};
constexpr float kFegTimeY[] = {0.09438556f, 0.1122494f, 0.1335085f, 0.1620045f, 0.1965986f, 0.2289998f, 0.2667505f, 0.3229769f, 0.3910709f,
                               0.4566108f, 0.5331451f, 0.6455899f, 0.7817613f, 0.9128375f, 1.065898f, 1.292156f, 1.566451f, 2.614f, 4.278f, 7.237f, 12.153f};
constexpr Law kFegTime{kFegTimeX, kFegTimeY, 21, 144, 255};
// Under 144 (va-round7 E1: a saw at key 84 through LPF24 at 650 read against a static depth bank at the same key, 2.5 ms frames, the
// first 15-70 % of the segment from its peak, two takes each within 3 %): 100 / 104 / 110 / 117 / 120 / 126 / 133 / 138 -> 14.6 / 16.7 /
// 23.6 / 29.4 / 34.0 / 46.1 / 59.4 / 73.6 ms; the knots are the amplitude decay's table scaled by the reference's reading over the engine's
// through the same analysis (which reads the engine's law within 1 %).
constexpr float kFegDecayLowX[] = {100, 104, 110, 117, 120, 126, 133, 138, 144};
constexpr float kFegDecayLowY[] = {0.01440f, 0.01669f, 0.02399f, 0.02991f, 0.03414f, 0.04691f, 0.05998f, 0.07421f, 0.09438556f};
constexpr float kAmpRelLowX[] = {0, 16, 32, 48, 64, 80, 96, 104, 112};
constexpr float kAmpRelLowY[] = {0.000652f, 0.000992f, 0.001509f, 0.002294f, 0.00377f, 0.00629f, 0.01212f, 0.01736f, 0.02432072f};
double ampReleaseTau(int raw) { return raw < 112 ? at(Law{kAmpRelLowX, kAmpRelLowY, 9, 0, 112}, float(raw)) : at(kAmpRelease, float(raw)); }
// Amplitude EG decay under 100 (measured 2026-12-17, 2093 Hz sine, 0..112): shares kAmpRelLow (0..96, Ageing=100 mean; 64: 3.75 vs
// 3.77 ms, 80: 6.28 vs 6.29 ms, 96: 12.45 vs 12.12 ms, 100: 14.15 vs 14.05 ms), spliced smoothly to kAmpDecay at 100.
constexpr float kAmpDecayLowX[] = {0, 16, 32, 48, 64, 80, 96, 100};
constexpr float kAmpDecayLowY[] = {0.000652f, 0.000992f, 0.001509f, 0.002294f, 0.00377f, 0.00629f, 0.01212f, 0.01405376f};
double ampDecayTau(int raw) { return raw < 100 ? at(Law{kAmpDecayLowX, kAmpDecayLowY, 8, 0, 100}, float(raw)) : at(kAmpDecay, float(raw)); }
double fegDecayTau(int raw) { return raw >= 144 ? at(kFegTime, float(raw)) : raw >= 100 ? at(Law{kFegDecayLowX, kFegDecayLowY, 9, 100, 144}, float(raw)) : ampReleaseTau(raw); }
// The filter EG's release under 128 is the amplitude's (va-round8 R2 and R: a 2093 Hz sine through LPF24 at 500 with depth 352, its level
// read as the EG's level through a static depth bank; 55 / 60 / 64 / 70 / 80 (12 notes) / 100 / 128 (4) -> 2.77 / 3.27 / 3.90 / 4.85 /
// 6.72 / 13.98 / 47.4 ms against the amplitude's law 2.94 / 3.40 / 3.77 / 4.72 / 6.29 / 14.74 / 46.1; under 55 the filter's own response
// hides the EG, not resolved).
double fegReleaseTau(int raw) { return raw >= 144 ? at(kFegTime, float(raw)) : raw >= 128 ? at(kFegRelease, float(raw)) : ampReleaseTau(raw); }
// Minimum-voice release time (fastest of the 16 voices, independent of Ageing; va-aging-2026-12-16): piecewise-linear in
// rate (1 / tau) per 16-step octave anchored at raw 64 -> 2.900 ms (raw 0 / 32 / 55 / 64 / 80 / 96 / 100 / 112 ->
// 0.181 / 0.725 / 1.856 / 2.900 / 5.800 / 11.60 / 13.26 / 23.20 ms, matching the reference's minimum voice within 1.8 %).
double releaseBaseTau(int raw) {
    if (raw >= 128) return ampReleaseTau(raw);
    const int oct = raw / 16;
    const double frac = (raw - 16 * oct) / 16.0;
    const double rateHi = (1000.0 / 2.900) * std::ldexp(1.0, 4 - oct);
    return 1.0 / (rateHi * (1.0 - 0.5 * frac));
}
}  // namespace

static LawTables gLaw;
static bool buildLaws() {
    for (int i = 0; i < 1024; ++i) gLaw.cutSemi[i] = float(12 * std::log2(filterFc(i)));
    for (int k = 0; k < 4; ++k)
        for (int i = 0; i < kHpN; ++i) gLaw.hpGain[k][i] = float(std::pow(10.0, at(Law{kHpTabX[k], kHpTabY[k], kHpTabN[k], 0, 0}, float(i)) / 20));
    for (int i = 0; i < kHpN; ++i) gLaw.bpGain[i] = float(std::pow(10.0, at(Law{kBp6X, kBp6Y, kBp6N, 0, 0}, float(i)) / 20));
    // High-pass resonant section (HPF24/18/12 section A) cutoff-gain fade weight w(r) (2026-12-17: 56 combos across
    // HPF24/18/12, cutoffs 0-960, resonance 0-255: 0.054 dB RMS): linear in gain between hpGain[2](fc) at r <= 16
    // (w = 1) and 1.0 at r >= 112 (w = 0), piecewise-linear on 16-step boundaries (checked at 24, 40, 104 within 0.001).
    static constexpr float kHpResWX[] = {0, 16, 32, 48, 64, 96, 112, 255};
    static constexpr float kHpResWY[] = {1.0f, 1.0f, 0.95015f, 0.80363f, 0.60939f, 0.21970f, 0.0f, 0.0f};
    for (int i = 0; i < 256; ++i) gLaw.hpResW[i] = at(Law{kHpResWX, kHpResWY, 8, 0, 255}, float(i));
    for (int i = 0; i <= 494; ++i) gLaw.pitchSemi[i] = float(pitchDepthSemi(i - 247));
    for (int i = 0; i < 512; ++i) gLaw.oscLevel[i] = oscLevel(i);
    for (int i = 0; i <= 415; ++i) gLaw.lfoHz[i] = float(lfoHz(i));
    for (int i = 0; i < 128; ++i) gLaw.portaRate[i] = float(portaRate(i));
    for (int i = 0; i < 256; ++i) gLaw.lfoAmp[i] = lfoAmpLaw(i - 128);
    // the FM level's index in table units: radians over 2 pi and the sine table's peak (the modulator is oscillator 3's table value)
    for (int i = 0; i < 256; ++i) gLaw.fmIdx[i] = float((i >= 8 ? std::exp2(at(kFmIndex, float(i))) : std::exp2(at(kFmIndex, 8)) * std::max(0, i - 4) / 4) / (2 * kPi * 2 / kPi * 1.832));
    for (int i = 0; i < 256; ++i) gLaw.ringMix[i] = at(kRing, float(i));
    for (int i = 0; i <= kShaperN; ++i) gLaw.waveShaper[i] = kWaveShaperY[i];
    for (int i = 0; i < 512; ++i) gLaw.noiseLevel[i] = float(i >= 8 ? std::pow(10.0, at(kNoiseLevel, float(i)) / 20) : std::pow(10.0, at(kNoiseLevel, 8) / 20) * i / 8);
    for (int i = 0; i < 128; ++i) {
        gLaw.noiseLow[i] = float(std::pow(10.0, at(kNoiseLow, float(i)) / 20)); gLaw.noiseHigh[i] = float(std::pow(10.0, at(kNoiseHigh, float(i)) / 20));
        gLaw.noiseCorner[i] = at(kNoiseCorner, float(i));
    }
    for (int i = 0; i <= 64; ++i) gLaw.panFar[i] = kPanDb[i] <= -200 ? 0.f : float(std::pow(10.0, kPanDb[i] / 20.0));
    for (int i = 0; i < kSatFiltDrives; ++i) {
        gLaw.satFiltGain[i] = float(std::pow(10.0, kSatFiltDb[i] / 20.0));
        const double gi = i == 0 ? 0.0 : i < kSatLowDrives ? 4.0 * kSatFiltA2[i] : kSatFiltIn32 * std::exp2((i - 32) / 8.0);
        gLaw.satFiltIn[i] = float(gi / kSatUnit);
    }
    for (int i = 0; i < 256; ++i) {
        gLaw.resGain[i] = float(std::pow(10.0, at(Law{kResGainX, kResGainY, kResGainN, 0, 255}, float(i)) / 20));
        gLaw.invTau[TAttack][i] = float(1 / attackTau(i));
        gLaw.invTau[TAmpDecay][i] = float(1 / ampDecayTau(i));
        gLaw.invTau[TAmpRelease][i] = float(1 / ampReleaseTau(i));
        gLaw.invTau[TFegDecay][i] = float(1 / fegDecayTau(i));
        gLaw.invTau[TFegRelease][i] = float(1 / fegReleaseTau(i));
        gLaw.invTauRelBase[i] = float(1 / releaseBaseTau(i));
    }
    return true;
}
const LawTables& lawTables() { static const bool built = buildLaws(); (void)built; return gLaw; }

// Ageing (va-aging-2026-12-16): deterministic 16-voice release-time spread for amp and filter EGs. The fastest voice keeps
// the base release time tau0(raw); the slowest adds dtMax = 0.905 ms x (3 - ageing / 100) (2.715 / 1.810 / 0.905 ms at
// ageing 0 / 100 / 200, 3:2:1). Across ranks k = 0..15, each voice's release index is raw + floor((k / 15) x (rawMax - raw)),
// quantized to integer raw steps (so the spread vanishes once a single raw step exceeds dtMax: raw >= 128 at ageing >= 100,
// raw >= 144 at all ageing). No libm calls (safe at control rate).
bool releaseAgeRates(int raw, int ageing, float invSrLn2, float outLr[16]) {
    if (raw < 0) raw = 0;
    if (raw >= 144) return false;
    if (ageing < 0) ageing = 0;
    if (ageing > 200) ageing = 200;
    const LawTables& t = lawTables();
    const float dtMax = 0.000905f * (3.f - float(ageing) * 0.01f);
    const float target = 1.f / t.invTauRelBase[raw] + dtMax;
    int hi = raw + 1;
    while (hi < 255 && 1.f / t.invTauRelBase[hi] < target) ++hi;
    const float tLo = 1.f / t.invTauRelBase[hi - 1], tHi = 1.f / t.invTauRelBase[hi];
    const float frac = tHi > tLo ? (target - tLo) / (tHi - tLo) : 0.f;
    const float span = float(hi - 1 - raw) + (frac < 0.f ? 0.f : frac > 1.f ? 1.f : frac);
    if (span < 1.f) return false;
    for (int k = 0; k < 16; ++k) {
        int rk = raw + int((float(k) * span) * (1.f / 15.f) + 1e-6f);
        if (rk > 255) rk = 255;
        outLr[k] = -invSrLn2 * t.invTauRelBase[rk];
    }
    return true;
}

// Curves (the box's curve bank 0): 0 the linear one (Standard, parameter 5: c = s, 1024 at 1023); the others measured at the
// mod wheel's 128 values (curves.inc: each wheel value v at curveKnot(v)), straight between. They replace six 17-point tables
// (va-round3 R1 V_*: the wheel at 0, 8, ..., 120, 127 through a box on the pitch LFO's depth, c read back to +-5 of 1024), which
// the 128-point readings match at those points within 6 of 1024; between them the old straight lines were off by up to 197.
const CurveDef kCurves[kCurveCount] = {
    {0, 5, 0, {}},
#include "curves.inc"
};
// the mod wheel's value v as a box source: the 7-bit map (va-round5 C1, Core's sevenBit): 8 v up to 64, then 512 + (v - 64) 512 / 63
float curveKnot(int v) { return v <= 64 ? float(8 * v) : 512.f + float(v - 64) * (512.f / 63); }
int findCurve(int bank, int type, int p1, int p2) {
    if (bank) return -1;
    for (int i = 0; i < kCurveCount; ++i) if (kCurves[i].type == type && kCurves[i].p1 == p1 && (type != 2 || kCurves[i].p2 == p2)) return i;
    return -1;
}
float curveAt(int id, float s) {  // no libm: control rate
    if (id <= 0) return s >= 1023.f ? 1024.f : s;
    const int16_t* y = kCurves[id].y;
    // the wheel value at or below s (the 7-bit map's inverse), then straight to the next
    const float t = s <= 512.f ? s * 0.125f : 64.f + (s - 512.f) * (63.f / 512);
    int v = t < 0 ? 0 : t > 126 ? 126 : int(t);
    if (v < 126 && s >= curveKnot(v + 1)) ++v;
    const float x0 = curveKnot(v), u = (s - x0) / (curveKnot(v + 1) - x0);
    return float(y[v]) + float(y[v + 1] - y[v]) * (u < 0 ? 0 : u > 1 ? 1 : u);
}

// Each destination's span (raw steps at a full box) and raw range (va-round3 R1: the box law; the spans are the
// reference's, read back from the boxes' effect on the pitch LFO's depth (247), the cutoff (1023), the filter EG's depth (192)
// and decay (255)).
const DestDef kDestDefs[kDests] = {
    {247, 0, 494}, {247, 0, 494}, {511, 0, 511}, {511, 0, 511}, {1023, 0, 1023}, {192, -192, 192}, {255, 0, 255},
    {255, 0, 255}, {255, 0, 255}, {255, 0, 255}, {255, 0, 255}, {255, 0, 255}, {255, 0, 255}, {247, 0, 494},
    {1023, 0, 1023}, {192, -192, 192}, {255, 0, 255},  // filter 2's cutoff, EG depth and resonance as filter 1's
    // va-round6 A1: the pulse width (255), the filter LFO's depth (192), the pitch LFO's speed (415), the oscillators' frequency
    // (3600 cents: 36 semitones at a full box)
    {255, 0, 255}, {255, 0, 255}, {192, 64, 448}, {415, 0, 415}, {3600, -3600, 3600}, {3600, -3600, 3600}, {3600, -3600, 3600},
    {127, 0, 127},  // va-round6 A1 / round 7 A2: the portamento time (127 at a full box; a glide follows it: Core::render)
    {8192, -8192, 8192},  // va-coverage-2026-11-22 A: the part's pitch, a cent an output unit (+-8192 cents at the box sum's limit)
    {415, -415, 415},  // va-coverage-2026-11-22 B: every LFO's speed (119), 415 at a full box, added to each LFO's own (401's after its steps)
    {127, 1, 255},  // va-coverage-2026-11-22 C: the amplitude LFO's depth (150), 127 at a full box within its range
    {16, 0, 15}, {16, 0, 15},  // va-coverage-2026-11-22 D: the unison detune and spread (375, 376), 16 at a full box within 0-15
    {128, -64, 64},  // va-coverage-2026-11-22 P: the pan (118), 128 steps at a full box within +-64
    // va-round7 A2: the oscillators' wave (4 steps at a full box, rounded half away from zero: boxRaw)
    {4, 0, 4}, {4, 0, 4}, {4, 0, 4},
    {1, 0, 1},  // va-coverage-2026-11-22 F: mono/poly (53, 0 mono, 1 poly), moved by a box sum past half a full box (boxRaw), read at a note-on
    {192, 0, 192}, {192, 0, 192}, {192, 0, 192},  // va-units-2026-12-14 S: each oscillator's sync pitch (128), 192 at a full box within 0-192
    {192, 64, 448}, {192, 64, 448}, {192, 64, 448}, {192, 64, 448}, {192, 64, 448}, {192, 64, 448},  // V: its EG and LFO depths (129, 130)
    {255, 0, 255}, {255, 0, 255},  // V: oscillators 1-2's FM level (134), 255 at a full box within 0-255 (+16 / +32 / +16 at half the wheel / -32 within a step)
    {511, 0, 511}, {127, 0, 127},  // U: the noise level (138, +16 / +32 / -32 from 256 -> 383 / 511 / silent) and tone (137, +16 from 64 sounds as 96)
    {255, 0, 255}, {255, 0, 255},  // V: oscillators 1-2's ring level (135), 255 at a full box (+16 / +32 from 64 -> 127 / 191)
    {255, 0, 255}, {255, 0, 255}, {255, 0, 255},  // W: each oscillator's wave shaper (131), 255 at a full box (+16 / +32 / -16 -> 127 / 191 / 65)
    {80, 0, 80}, {80, 0, 80},  // filter 1-2 saturator drive (146), 80 at a full box within 0-80 (+8 / +12 / -8 / -16 from 16 -> 26 / 31 / 6 / 0, +8 / +16 from 0 -> 10 / 20)
    {127, 1, 255}, {127, 1, 255},  // oscillators 1-2 pulse width LFO depth (127), 127 at a full box within 1-255 (+16 / +32 / +64 / -32 from 128, -16 from 160)
    {511, 0, 511}, {255, 0, 255}, {192, 64, 448}};  // oscillator 3 level (136) and pulse width (125), filter 2 cutoff LFO depth (144)

int keyDestToBoxDest(int kd) {
    switch (kd) {
    case 1: return kDestPitch;
    case 27: return kDestPan;
    case 28: return kDestLfoAll;
    case 29: return kDestWave;
    case 30: return kDestPitchDepth;
    case 31: return kDestPw;
    case 32: return kDestPwLfo;
    case 33: return kDestSync;
    case 34: return kDestSyncLfo;
    case 35: return kDestShaper;
    case 37: return kDestFm;
    case 38: return kDestRing;
    case 39: return kDestOscLevel;
    case 40: return kDestNoiseTone;
    case 41: return kDestNoise;
    case 42: return kDestCutoff;
    case 43: return kDestFegDepth;
    case 44: return kDestLfoCutDepth;
    case 45: return kDestReso;
    case 46: return kDestSat;
    case 47: return kDestAmpLfo;
    case 48: return kDestUniDet;
    case 49: return kDestUniSpread;
    case 50: return kDestPitchLfoSpeed;
    case 55: return kDestFreq;
    default: return -1;
    }
}

// The destinations' raw values with the boxes at these source values (src: s 0..1023 per source; knobs 0..1).
void boxRaw(const Sound& s, const float* src, const float* knob, int16_t* raw, const int16_t* stored, const float* mod, float kpres) {
    if (!stored) stored = s.stored;
    float out[16], total[kDests] = {};
    for (int b = 0; b < s.boxes; ++b) {
        const Sound::Box& x = s.box[b];
        const float v = x.src >= 8 && x.src <= 15 ? float(int(knob[x.src - 8] * 1023.f + 0.5f)) : src[x.src];
        const float o = (curveAt(x.curve, v) + x.off - 1024.f) * x.ratio * 0.125f;
        out[b] = o < -8192.f ? -8192.f : o > 8192.f ? 8192.f : o;
    }
    for (int t = 0; t < s.targets; ++t) total[s.target[t].dest] += out[s.target[t].box];
    if (kpres >= 0.f && s.kboxes) {
        float kout[4];
        for (int b = 0; b < s.kboxes; ++b) {
            const Sound::KeyBox& x = s.kbox[b];
            const float o = (curveAt(x.curve, kpres) + x.off - 1024.f) * x.ratio * 0.125f;
            kout[b] = o < -8192.f ? -8192.f : o > 8192.f ? 8192.f : o;
        }
        for (int t = 0; t < s.ktargets; ++t) total[s.ktarget[t].dest] += kout[s.ktarget[t].box];
    }
    if (mod) for (int d = 0; d < kDests; ++d) total[d] += mod[d];
    auto linear = [&](int d) {
        const float tt = total[d] < -8192.f ? -8192.f : total[d] > 8192.f ? 8192.f : total[d];
        int v = stored[d] + int(tt * float(kDestDefs[d].span) * (1.f / 8192));  // toward zero, as the reference
        raw[d] = int16_t(v < kDestDefs[d].lo ? kDestDefs[d].lo : v > kDestDefs[d].hi ? kDestDefs[d].hi : v);
    };
    for (int d = 0; d < DWave1; ++d) linear(d);
    for (int d = DSync1; d < kDests; ++d) linear(d);  // the sync pitch and depths (the waves and mono/poly below)
    for (int d = DWave1; d <= DWave3; ++d) {  // the wave rounded half away from zero (va-round7 A2: +-1024 of a box moves it a step)
        const float tt = total[d] < -8192.f ? -8192.f : total[d] > 8192.f ? 8192.f : total[d], x = tt * (4.f / 8192);
        const int v = stored[d] + int(x + (x < 0 ? -0.5f : 0.5f));
        raw[d] = int16_t(v < 0 ? 0 : v > 4 ? 4 : v);
    }
    {  // mono/poly: a sum past half a full box either way moves it (F: -4160 turns poly to mono, -4096 and -2048 do not; +4096 from mono not, +8192 does)
        const float tt = total[DMono];
        const int v = stored[DMono] + (tt > 4096.f ? 1 : tt < -4096.f ? -1 : 0);
        raw[DMono] = int16_t(v < 0 ? 0 : v > 1 ? 1 : v);
    }
}

const float* waveTable(int wave, bool square) {
    const TabSet set = wave == 1 ? TSaw2 : wave == 2 ? (square ? TSquare : TSaw) : wave == 3 ? TTriangle : wave == 4 ? TSine : TSaw;
    return bandTables() + set * kLevels * (kTabN + 1);
}

void applyLaws(Sound& s, const Patch& q, double sr, const ModelParams& m) {
    s.plan = describe(q);
    const int stride = Osc2OscillatorWave - Osc1OscillatorWave;
    for (int n = 0; n < 3; ++n) {
        auto P = [&](Param p) { return q[Param(p + n * stride)]; };
        const int level = P(Osc1OscillatorOutLevel), wave = P(Osc1OscillatorWave);
        s.wave[n] = uint8_t(wave);
        s.osc[n] = oscLevel(level);
        s.pw[n] = pulseWidth(float(P(Osc1OscillatorPulseWidth)));
        s.tab[n] = waveTable(wave, wave != 2 || s.plan.osc[n] != Wave::Pulse);
        s.stride[n] = wave == 4 ? 0.f : float(kTabN + 1);
        // Self sync (va-units-2026-12-14 S, V: a sine and a saw at keys 24-108, sync 0-192): the slave's ratio 2^(S / 48); the EG depth adds
        // depth - 256 steps of S at EG level 1, the LFO depth (depth - 256) / 2 at LFO value 1; above the frequency of key 72 at octave 3
        // the whole S scales by 1 - octaves / 4 (keys 78-108 and two octave shifts within 0.4 S); the oscillator's EG has the filter EG's
        // laws (attack 128 / 192, decay 192, release 128 / 192 within 1-2 % of the attack, filter decay and filter release laws).
        s.stored[DSyncEg1 + n] = int16_t(P(Osc1OscillatorSelfSyncEGDepth)); s.stored[DSyncLfo1 + n] = int16_t(P(Osc1OscillatorSelfSyncLFODepth));
        envelope(s.oscEg[n], attackTau(P(Osc1OscillatorEGAttackTime)), fegDecayTau(P(Osc1OscillatorEGDecayTime)), P(Osc1OscillatorEGSustainLevel) / 511.0,
                 fegReleaseTau(P(Osc1OscillatorEGReleaseTime)), sr, m.releaseThreshold, m.lowReleaseRate);
        s.stored[DSync1 + n] = int16_t(P(Osc1OscillatorSelfSyncPitch));
        s.stored[DShaper1 + n] = int16_t(P(Osc1OscillatorWaveShaper));
        s.shaperEg[n] = at(kShaperEg, float(P(Osc1OscillatorWaveShaperEGDepth)));
        if (n < 2) s.shaperLfo[n] = at(kShaperLfo, float(P(Osc1OscillatorWaveShaperLFODepth)));
        if (n < 2) { s.stored[DFm1 + n] = int16_t(P(Osc1OscillatorFMLevel)); s.stored[DRing1 + n] = int16_t(P(Osc1OscillatorRingLevel)); }
        s.pwRaw[n] = float(P(Osc1OscillatorPulseWidth));
        // Pulse width EG depth (va-osc-eg-2026-12-16; osc 3 verified 2026-12-17): 2 * (depth - 128) raw PW steps at EG level 1.
        s.pwEg[n] = float(2 * (P(Osc1OscillatorPulseWidthEGDepth) - 128));
        if (n < 2) {
            s.pwDepth[n] = float(P(Osc1OscillatorPulseWidthLFODepth) - 128);
            lfoLaws(s.oscLfo[n], P(Osc1OscillatorLFOWave), P(Osc1OscillatorLFOSpeed), P(Osc1OscillatorLFOKeyOnReset), P(Osc1OscillatorLFOPhase),
                    P(Osc1OscillatorLFODelayTime), P(Osc1OscillatorLFOFadeInTime), sr);
        }
        const double d = P(Osc1OscillatorPitch) - 504;
        const double cents = std::copysign(double(at(kPitchCents, float(std::fabs(d)))), d);
        // PartDetune (0-255, neutral 128; verified 2026-12-17): integer cents trunc((raw - 128) * 50 / 127) clamped to [-50, +50].
        const int partDt = q[PartDetune] - 128;
        const int partDtCents = std::max(-50, std::min(50, (partDt * 50) / 127));
        s.pitch[n] = float(std::log2(440.0 / sr) - 69.0 / 12 + (P(Osc1OscillatorOctave) - 3) + (cents + partDtCents) / 1200);
    }
    s.tabU = float(4 * std::log2(kTabF / sr));
    s.syncLg0 = float(std::log2(440.0 * std::exp2(3.0 / 12) / sr));  // key 72: 523.25 Hz
    s.syncOct = at(kSyncOct, 192) / 192; s.syncKey = (at(kSyncKey, 0) - at(kSyncKey, 4)) / 4;  // the tables are straight lines
    s.syncEgStep = (at(kSyncEg, 448) - at(kSyncEg, 64)) / 384; s.syncLfoStep = (at(kSyncLfo, 448) - at(kSyncLfo, 64)) / 384;
    lfoLaws(s.lfo[0], q[PitchLFOWave], q[PitchLFOSpeed], q[PitchLFOKeyOnReset], q[PitchLFOPhase], q[PitchLFODelayTime], q[PitchLFOFadeInTime], sr);
    lfoLaws(s.lfo[1], q[FilterCutoffLFOWave], q[FilterCutoffLFOSpeed], q[FilterCutoffLFOKeyOnReset], q[FilterCutoffLFOPhase], q[FilterCutoffLFODelayTime], q[FilterCutoffLFOFadeInTime], sr);
    lfoLaws(s.lfo[2], q[AmplitudeLFOWave], q[AmplitudeLFOSpeed], q[AmplitudeLFOKeyOnReset], q[AmplitudeLFOPhase], q[AmplitudeLFODelayTime], q[AmplitudeLFOFadeInTime], sr);
    for (int n = 0; n < 3; ++n) {
        const int d = q[Param(Osc1OscillatorPitchLFODepth + n * stride)] - 247;
        s.lfoPitch[n] = float(std::copysign(double(at(Law{kLfoDepthX, kLfoDepthY, kLfoDepthN, 0, 247}, float(std::abs(d)))), double(d)) / 100);
        // Oscillator pitch EG depth (va-osc-eg-2026-12-16): driven by the shared part Pitch EG; 2 * pitchDepthSemi(depth - 247) semitones
        // at EG level 1 (+-4800 cents at 0/494), identical on osc 1-3, symmetric to 0.01 cents across 17 depths and linear in sustain (511/256/128).
        const int pd = q[Param(Osc1OscillatorPitchEGDepth + n * stride)] - 247;
        s.pitchEg[n] = float(2.0 * pitchDepthSemi(pd));
    }
    s.lfoCut[0] = float((q[Filter1FilterCutoffLFODepth] - 256) * kLfoCutCentsPerStep / 100);
    s.lfoCut[1] = float((q[Filter2FilterCutoffLFODepth] - 256) * kLfoCutCentsPerStep / 100);
    s.lfoCutPerStep = float(kLfoCutCentsPerStep / 100);
    {
        const int a = q[AmplitudeLevelLFODepth] - 128;
        s.lfoAmp = lfoAmpLaw(a);
        // Amplitude LFO waves start at peak (+1, 0 dB) at phase 0 (measured 2026-12-17): saw is falling 1 - 2 ph (shift +0.5 + invert
        // in core.cpp), square is +1/-1 (no shift), triangle and sine shift +0.25, random (S&H) steps once per cycle (no shift).
        const float shift = s.lfo[2].wave == 0 ? 0.5f : (s.lfo[2].wave == 2 || s.lfo[2].wave == 3) ? 0.25f : 0.f;
        s.lfo[2].phase0 += shift;
        if (s.lfo[2].phase0 >= 1.f) s.lfo[2].phase0 -= 1.f;
    }
    s.lfoSpeed[0] = int16_t(q[FilterCutoffLFOSpeed]); s.lfoSpeed[1] = int16_t(q[AmplitudeLFOSpeed]);
    s.lfoSpeed[2] = int16_t(q[Osc1OscillatorLFOSpeed]); s.lfoSpeed[3] = int16_t(q[Osc2OscillatorLFOSpeed]);
    unisonLaws(s, q);
    const int vDepth = q[PartVelocitySensitivityDepth], vOff = q[PartVelocitySensitivityOffset];
    levelVelocityLaw(s.velAmp, q[AmplitudeLevelVelocitySensitivity] - 256, vDepth, vOff);
    s.hasOscVel = false;
    for (int n = 0; n < 3; ++n) {
        const int os = q[Param(Osc1OscillatorOutLevelVelocitySensitivity + n * stride)] - 256;
        s.hasOscVel |= (os != 0);
        levelVelocityLaw(s.velOsc[n], os, vDepth, vOff);
    }
    // FM level velocity sensitivity (osc 1-2; verified 2026-12-17 across v=1..127 and s=+-64/+-128/+-255):
    // round(s * v' / 128) added to the raw FM level before clamping to [0, 255] (raises from 0 too).
    s.hasFmVel = false;
    for (int n = 0; n < 2; ++n) {
        const int fs = q[Param(Osc1OscillatorFMLevelVelocitySensitivity + n * stride)] - 256;
        s.hasFmVel |= (fs != 0);
        for (int v = 0; v < 128; ++v) {
            const double ve = velCurve(v, vDepth, vOff);
            s.velFm[n][v] = fs ? int16_t(std::max(-255.0, std::min(255.0, std::round(fs * ve / 128.0)))) : 0;
        }
    }
    // Remaining 5 oscillator velocity sensitivities (measured 2026-12-17 against reference):
    // ring & wave shaper: round(s * v' / 128); pulse width: trunc(s * v' / 256); self sync: trunc(s * v' * 192 / 32768);
    // pitch EG depth: same multiplicative ratio curve as filter EG depth (kVelFeg, x 128).
    s.oscModVelMask = 0;
    for (int n = 0; n < 3; ++n) {
        auto P = [&](Param p) { return q[Param(p + n * stride)]; };
        const int sp = P(Osc1OscillatorPitchEGDepthVelocitySensitivity) - 256;
        const int ss = P(Osc1OscillatorSelfSyncPitchVelocitySensitivity) - 256;
        const int sw = P(Osc1OscillatorWaveShaperVelocitySensitivity) - 256;
        const int spw = P(Osc1OscillatorPulseWidthVelocitySensitivity) - 256;
        const int sr0 = n < 2 ? P(Osc1OscillatorRingLevelVelocitySensitivity) - 256 : 0;
        if (sp) s.oscModVelMask |= 1;
        if (ss) s.oscModVelMask |= 2;
        if (sw) s.oscModVelMask |= 4;
        if (spw) s.oscModVelMask |= 8;
        if (sr0) s.oscModVelMask |= 16;
        for (int v = 0; v < 128; ++v) {
            const double ve = velCurve(v, vDepth, vOff);
            const float vf = float(sp < 0 ? 128.0 - ve : ve);
            const double m = sp ? std::max(0.0, 1.0 + std::abs(sp) * double(at(Law{kVelFegX, kVelFeg, 3, 1, 127}, vf))) : 1.0;
            s.velPeg[n][v] = uint8_t(std::min(255.0, std::round(m * 128.0)));
            s.velSync[n][v] = ss ? int16_t(std::max(-192, std::min(192, int(ss * ve * 192.0 / 32768.0)))) : 0;
            s.velShaper[n][v] = sw ? int16_t(std::max(-255.0, std::min(255.0, std::round(sw * ve / 128.0)))) : 0;
            s.velPw[n][v] = spw ? int8_t(std::max(-127, std::min(127, int(spw * ve / 256.0)))) : 0;
            if (n < 2) s.velRing[n][v] = sr0 ? int16_t(std::max(-255.0, std::min(255.0, std::round(sr0 * ve / 128.0)))) : 0;
        }
    }
    // EG time velocity sensitivity (amplitude, filter, pitch; verified 2026-12-17 across v=1..127, s=+-128/+-255, and velCurve):
    // affects attack, decay and release equally, adding -round(s * v' / 256) raw steps before clamping to [0, 255].
    auto timeVel = [&](int8_t out[128], int sens) {
        for (int v = 0; v < 128; ++v) {
            const double ve = velCurve(v, vDepth, vOff);
            out[v] = sens ? int8_t(std::max(-127.0, std::min(127.0, -std::round(sens * ve / 256.0)))) : 0;
        }
        return sens != 0;
    };
    s.hasAmpTimeVel = timeVel(s.velAmpTime, q[AmplitudeEGTimeVelocitySensitivity] - 256);
    s.hasFegTimeVel = timeVel(s.velFegTime, q[FilterCutoffEGTimeVelocitySensitivity] - 256);
    s.hasPegTimeVel = timeVel(s.velPegTime, q[PitchEGTimeVelocitySensitivity] - 256);
    s.rawPegA = uint8_t(q[PitchEGAttackTime]); s.rawPegD = uint8_t(q[PitchEGDecayTime]); s.rawPegR = uint8_t(q[PitchEGReleaseTime]);
    s.oscReset = uint8_t(q[OSCReset]);
    ampKeyLaw(s, q[AmplitudeLevelKeyFollow], q[AmplitudeLevel]);
    s.porta = q[PortamentoMaster] && q[PartPortamentoSwitch];
    s.portaFull = q[PartPortamentoMode] != 0;
    s.portaTimeMode = uint8_t(q[PartPortamentoTimeMode]);
    s.portaRate = float(portaRate(q[PartPortamentoTime]) / sr);
    s.mono = q[PartMonoPolyMode] == 0;
    s.single = q[PartKeyAssignMode] == 0;
    s.keyOffset = float(12 * (q[ZoneZoneOctaveShift] - 64) + (q[ZoneZoneTranspose] - 64) + (q[PartNoteShift] - 64));
    s.bendUp = q[PartReceivePitchBend] ? float(q[PartPitchBendRangeUpper] - 64) : 0.f;
    s.bendDown = q[PartReceivePitchBend] ? float(q[PartPitchBendRangeLower] - 64) : 0.f;
    {
        const float d = float(q[VoltageDrift]);
        const Law mean{kDriftX, m.driftMean, 6, 0, 127}, sd{kDriftX, m.driftStaticSd, 6, 0, 127}, amp{kDriftX, m.driftAmp, 6, 0, 127}, cut{kDriftX, m.driftCut, 6, 0, 127};
        s.driftMean = (s.oscReset & 2) ? 0.f : at(mean, d) / 100; s.driftStatic = at(sd, d) * std::sqrt(3.f) / 100; s.driftAmp = at(amp, d) / 100;
        s.driftRate = float(1 / (m.driftPeriod * sr));
        s.driftCutMean = 0; s.driftCutSpread = at(cut, d);
    }

    // Filters (va-round5 F1-F3; filterFt and the laws above): the type (the band-passes are not built: thru, reported), the cutoff in
    // raw steps (filter 1 with the part's offset), the EG's move in raw steps, the resonance, key follow.
    s.rateRatio = float(44100.0 / sr);
    s.cutOffset = int16_t(kPartCutoffPerUnit * (q[PartFilterCutoffFrequency] - 64));
    const int cutoff = std::max(0, std::min(1023, q[Filter1FilterCutoff] + s.cutOffset));
    s.fegOffSteps = float(kPartFegStepsPerUnit * (q[PartFEGDepth] - 64));
    const int fstride = Filter2FilterType - Filter1FilterType;
    for (int f = 0; f < 2; ++f) {
        auto P = [&](Param p) { return q[Param(p + f * fstride)]; };
        Sound::Filter& x = s.flt[f];
        const int type = P(Filter1FilterType);
        x.type = uint8_t(type < kFilterTypes ? type : 0);
        x.cut = float(12 * std::log2(filterFc(f ? P(Filter1FilterCutoff) : cutoff)));
        x.feg = float(kFegSemisPerStep * std::max(-192.0, std::min(192.0, P(Filter1FilterCutoffEGDepth) - 256 + (f ? 0.0 : double(s.fegOffSteps)))));
        x.res = float(P(Filter1FilterResonance));
        x.keyFollow = m.keyFollowSemis[std::min(5, P(Filter1FilterCutoffKeyFollow))];
        velocityLaws(s, f, P(Filter1FilterCutoffVelocitySensitivity) - 256, P(Filter1FilterCutoffEGDepthVelocitySensitivity) - 256,
                     P(Filter1FilterResonanceVelocitySensitivity) - 256, P(Filter1FilterSaturatorDriveVelocitySensitivity) - 256,
                     q[PartVelocitySensitivityDepth], q[PartVelocitySensitivityOffset]);
    }

    // Envelopes: one-pole segments; sustain = level / 511, linear.
    // Part AEG/FEG offsets (0-127, neutral 64; verified 2026-12-17): time adds round((raw-64)*255/64) (255 at 127),
    // sustain adds round((raw-64)*511/64) (511 at 127), clamped to [0, 255] / [0, 511].
    s.partEgOff[0] = int16_t(partEgTimeOff(q[PartAEGAttackTime]));
    s.partEgOff[1] = int16_t(partEgTimeOff(q[PartAEGDecayTime]));
    s.partEgOff[2] = int16_t(partEgTimeOff(q[PartAEGReleaseTime]));
    s.partEgOff[3] = int16_t(partEgTimeOff(q[PartFEGAttackTime]));
    s.partEgOff[4] = int16_t(partEgTimeOff(q[PartFEGDecayTime]));
    s.partEgOff[5] = int16_t(partEgTimeOff(q[PartFEGReleaseTime]));
    auto cl255 = [](int x) { return x < 0 ? 0 : x > 255 ? 255 : x; };
    auto cl511 = [](int x) { return x < 0 ? 0 : x > 511 ? 511 : x; };
    const int ampA = cl255(q[AmplitudeEGAttackTime] + s.partEgOff[0]);
    const int ampD = cl255(q[AmplitudeEGDecayTime] + s.partEgOff[1]);
    const int ampS = cl511(q[AmplitudeEGSustainLevel] + partEgSusOff(q[PartAEGSustainLevel]));
    const int ampR = cl255(q[AmplitudeEGReleaseTime] + s.partEgOff[2]);
    const int fegA = cl255(q[FilterCutoffEGAttackTime] + s.partEgOff[3]);
    const int fegD = cl255(q[FilterCutoffEGDecayTime] + s.partEgOff[4]);
    const int fegS = cl511(q[FilterCutoffEGSustainLevel] + partEgSusOff(q[PartFEGSustainLevel]));
    const int fegR = cl255(q[FilterCutoffEGReleaseTime] + s.partEgOff[5]);
    envelope(s.amp, attackTau(ampA), ampDecayTau(ampD), ampS / 511.0, ampReleaseTau(ampR), sr, m.releaseThreshold, m.lowReleaseRate);
    envelope(s.feg, attackTau(fegA), fegDecayTau(fegD), fegS / 511.0, fegReleaseTau(fegR), sr, m.releaseThreshold, m.lowReleaseRate);
    // Part pitch EG (va-osc-eg-2026-12-16): shares the filter EG's attack, decay and release laws (attack 128/160, decay 144/176, release 144/176).
    envelope(s.peg, attackTau(q[PitchEGAttackTime]), fegDecayTau(q[PitchEGDecayTime]), q[PitchEGSustainLevel] / 511.0,
             fegReleaseTau(q[PitchEGReleaseTime]), sr, m.releaseThreshold, m.lowReleaseRate);
    s.invSrLn2 = float(1 / (sr * std::log(2.0)));
    s.ageing = uint8_t(q[Ageing]);
    s.ampAge = releaseAgeRates(ampR, s.ageing, s.invSrLn2, s.ampRelAge);
    s.fegAge = releaseAgeRates(fegR, s.ageing, s.invSrLn2, s.fegRelAge);

    // Controller boxes (boxRaw): every box switched on whose source, curve and destination the core has; an oscillator's
    // or filter 1's destination only where that unit's switch for the box is on. The knobs are live (Core::setKnob), the
    // other sources are the channel's controllers (Core::setController); what was not measured is reported (notCovered).
    (void)lawTables();
    {
        const int o[2] = {Osc1OscillatorPitchLFODepth, Osc2OscillatorPitchLFODepth}, l[2] = {Osc1OscillatorOutLevel, Osc2OscillatorOutLevel};
        s.stored[DPitchDepth1] = int16_t(q[Param(o[0])]); s.stored[DPitchDepth2] = int16_t(q[Param(o[1])]);
        s.stored[DOscLevel1] = int16_t(q[Param(l[0])]); s.stored[DOscLevel2] = int16_t(q[Param(l[1])]); s.stored[DOscLevel3] = int16_t(q[Osc3OscillatorOutLevel]);
        s.stored[DCutoff] = int16_t(cutoff); s.stored[DFegDepth] = int16_t(q[Filter1FilterCutoffEGDepth] - 256);
        s.stored[DReso] = int16_t(q[Filter1FilterResonance]);
        s.stored[DCutoff2] = int16_t(q[Filter2FilterCutoff]); s.stored[DFegDepth2] = int16_t(q[Filter2FilterCutoffEGDepth] - 256);
        s.stored[DReso2] = int16_t(q[Filter2FilterResonance]);
        s.stored[DFegAttack] = int16_t(q[FilterCutoffEGAttackTime]); s.stored[DFegDecay] = int16_t(q[FilterCutoffEGDecayTime]);
        s.stored[DFegRelease] = int16_t(q[FilterCutoffEGReleaseTime]); s.stored[DAmpAttack] = int16_t(q[AmplitudeEGAttackTime]);
        s.stored[DAmpDecay] = int16_t(q[AmplitudeEGDecayTime]); s.stored[DAmpRelease] = int16_t(q[AmplitudeEGReleaseTime]);
        s.stored[DPitchDepth3] = int16_t(q[Osc3OscillatorPitchLFODepth]);
        s.stored[DPw1] = int16_t(q[Osc1OscillatorPulseWidth]); s.stored[DPw2] = int16_t(q[Osc2OscillatorPulseWidth]); s.stored[DPw3] = int16_t(q[Osc3OscillatorPulseWidth]);
        s.stored[DPwLfo1] = int16_t(q[Osc1OscillatorPulseWidthLFODepth]); s.stored[DPwLfo2] = int16_t(q[Osc2OscillatorPulseWidthLFODepth]);
        s.stored[DSat1] = int16_t(q[Filter1FilterSaturatorDrive]); s.stored[DSat2] = int16_t(q[Filter2FilterSaturatorDrive]);
        s.stored[DLfoCutDepth] = int16_t(q[Filter1FilterCutoffLFODepth]); s.stored[DLfoCutDepth2] = int16_t(q[Filter2FilterCutoffLFODepth]); s.stored[DLfoSpeed] = int16_t(q[PitchLFOSpeed]);
        for (int n = 0; n < 3; ++n) s.stored[DWave1 + n] = int16_t(q[Param(Osc1OscillatorWave + n * stride)]);
        s.stored[DPorta] = int16_t(q[PartPortamentoTime]);
        s.stored[DAmpLfo] = int16_t(q[AmplitudeLevelLFODepth]);
        s.stored[DNoise] = int16_t(q[NoiseGeneratorOutLevel]); s.stored[DNoiseTone] = int16_t(q[NoiseGeneratorTone]);
        s.stored[DMono] = int16_t(q[PartMonoPolyMode]);
        s.stored[DUniDet] = int16_t(q[UnisonDetune]); s.stored[DUniSpread] = int16_t(q[UnisonSpread]);
    }
    auto addDestTargets = [&](int dest, auto oscOn, bool f1, bool f2, auto aim) {
        switch (dest) {
        case kDestPitchDepth: for (int n = 0; n < 2; ++n) if (oscOn(n)) aim(Dest(DPitchDepth1 + n)); if (oscOn(2)) aim(DPitchDepth3); break;
        case kDestOscLevel: for (int n = 0; n < 2; ++n) if (oscOn(n)) aim(Dest(DOscLevel1 + n)); if (oscOn(2)) aim(DOscLevel3); break;
        case kDestCutoff: if (f1) aim(DCutoff); if (f2) aim(DCutoff2); break;
        case kDestFegDepth: if (f1) aim(DFegDepth); if (f2) aim(DFegDepth2); break;
        case kDestReso: if (f1) aim(DReso); if (f2) aim(DReso2); break;
        case kDestSat: if (f1) aim(DSat1); if (f2) aim(DSat2); break;
        case kDestFegAttack: aim(DFegAttack); break;
        case kDestFegDecay: aim(DFegDecay); break;
        case kDestFegRelease: aim(DFegRelease); break;
        case kDestAmpAttack: aim(DAmpAttack); break;
        case kDestAmpDecay: aim(DAmpDecay); break;
        case kDestAmpRelease: aim(DAmpRelease); break;
        case kDestPw: for (int n = 0; n < 2; ++n) if (oscOn(n)) aim(Dest(DPw1 + n)); if (oscOn(2)) aim(DPw3); break;
        case kDestPwLfo: for (int n = 0; n < 2; ++n) if (oscOn(n)) aim(Dest(DPwLfo1 + n)); break;
        case kDestFreq: for (int n = 0; n < 3; ++n) if (oscOn(n)) aim(Dest(DFreq1 + n)); break;
        case kDestLfoCutDepth: if (f1) aim(DLfoCutDepth); if (f2) aim(DLfoCutDepth2); break;
        case kDestPitchLfoSpeed: aim(DLfoSpeed); break;
        case kDestWave: for (int n = 0; n < 3; ++n) if (oscOn(n)) aim(Dest(DWave1 + n)); break;
        case kDestPorta: if (s.porta) aim(DPorta); break;
        case kDestPitch: aim(DPitch); break;
        case kDestLfoAll: aim(DLfoAll); break;
        case kDestAmpLfo: aim(DAmpLfo); break;
        case kDestUniDet: if (s.unison > 1) aim(DUniDet); break;
        case kDestUniSpread: if (s.unison > 1) aim(DUniSpread); break;
        case kDestMono: aim(DMono); break;
        case kDestPan: aim(DPan); break;
        case kDestSync: for (int n = 0; n < 3; ++n) if (oscOn(n)) aim(Dest(DSync1 + n)); break;
        case kDestSyncEg: for (int n = 0; n < 3; ++n) if (oscOn(n)) aim(Dest(DSyncEg1 + n)); break;
        case kDestSyncLfo: for (int n = 0; n < 3; ++n) if (oscOn(n)) aim(Dest(DSyncLfo1 + n)); break;
        case kDestShaper: for (int n = 0; n < 3; ++n) if (oscOn(n)) aim(Dest(DShaper1 + n)); break;
        case kDestFm: for (int n = 0; n < 2; ++n) if (oscOn(n)) aim(Dest(DFm1 + n)); break;
        case kDestRing: for (int n = 0; n < 2; ++n) if (oscOn(n)) aim(Dest(DRing1 + n)); break;
        case kDestNoise: aim(DNoise); break;
        case kDestNoiseTone: aim(DNoiseTone); break;
        default: break;
        }
    };
    const int bs = Box2ControllerSetSwitch - Box1ControllerSetSwitch;
    for (int b = 0; b < 16; ++b) {
        auto B = [&](Param p) { return q[Param(p + b * bs)]; };
        if (!B(Box1ControllerSetSwitch)) continue;
        const int src = B(Box1ControllerSetSource), dest = B(Box1ControllerSetDestination);
        const int curve = findCurve(B(Box1ControllerSetCurveBank), B(Box1ControllerSetCurveType), B(Box1ControllerSetCurveParameter1), B(Box1ControllerSetCurveParameter2));
        if (src >= kSources) continue;
        const uint8_t before = s.targets;
        auto aim = [&](Dest d) { if (s.targets < 32) s.target[s.targets++] = {s.boxes, uint8_t(d)}; };
        auto oscOn = [&](int n) { return q[Param(Osc1OscillatorControllerSet1Switch + n * stride + b)] != 0; };
        const bool f1 = q[Param(Filter1FilterControllerBox1Switch + b)] != 0, f2 = q[Param(Filter2FilterControllerBox1Switch + b)] != 0;
        addDestTargets(dest, oscOn, f1, f2, aim);
        if (s.targets == before) continue;
        const int r = B(Box1ControllerSetRatio) - 128;
        s.box[s.boxes++] = {uint8_t(src), uint8_t(curve < 0 ? 0 : curve), float(r == 127 ? 128 : r), B(Box1ControllerSetPolarity) ? 512.f : 1024.f};
    }
    const int kbs = PartKeyControllerSet2Switch - PartKeyControllerSet1Switch;
    for (int k = 0; k < 4; ++k) {
        auto K = [&](Param p) { return q[Param(p + k * kbs)]; };
        if (!K(PartKeyControllerSet1Switch)) continue;
        const int dest = keyDestToBoxDest(K(PartKeyControllerSet1Destination));
        if (dest < 0) continue;
        const int curve = findCurve(K(PartKeyControllerSet1CurveBank), K(PartKeyControllerSet1CurveType), K(PartKeyControllerSet1CurveParameter1), K(PartKeyControllerSet1CurveParameter2));
        const uint8_t before = s.ktargets;
        auto aim = [&](Dest d) { if (s.ktargets < 16) s.ktarget[s.ktargets++] = {s.kboxes, uint8_t(d)}; };
        auto oscOn = [&](int n) { return q[Param(Osc1OscillatorKeyControllerSet1Switch + n * stride + k)] != 0; };
        const bool f1 = q[Param(Filter1FilterKeyControllerBox1Switch + k)] != 0, f2 = q[Param(Filter2FilterKeyControllerBox1Switch + k)] != 0;
        addDestTargets(dest, oscOn, f1, f2, aim);
        if (s.ktargets == before) continue;
        const int r = K(PartKeyControllerSet1Ratio) - 128;
        s.kbox[s.kboxes++] = {uint8_t(curve < 0 ? 0 : curve), float(r == 127 ? 128 : r), K(PartKeyControllerSet1Polarity) ? 512.f : 1024.f};
    }
    for (int k = 0; k < 8; ++k) s.knob[k] = float(q[Param(PartAssignableKnob1Value + k)]) / 1023.f;

    // Level: amplitude level law (dB), filter 1's out level, calibration. The out level: 6.0206 / 16 dB a step about 64 (va-coverage-2026-11-22
    // I: a sine through LPF24 at 1023 at 32-96, LPF12 and thru at 32 / 64 / 96: 0.37626 dB a step within 0.002 dB at every value, every type
    // alike; 0.375 before, 0.04 dB under it at 32 and 96)
    const double f1OutDb = (q[Filter1FilterOutLevel] - 64) * (6.0206 / 16);
    const double f2OutDb = (q[Filter2FilterOutLevel] - 64) * (6.0206 / 16);
    const double f1OutGain = std::pow(10.0, f1OutDb / 20.0);
    s.f1OutGain = float(f1OutGain);
    double db = at(kAmpLevel, float(q[AmplitudeLevel])) + f1OutDb + f2OutDb + m.calibrationDb;
    if (highPassAsGain(q)) {
        const int k = q[Filter2FilterType] - 5;
        db += at(Law{kHpTabX[k], kHpTabY[k], kHpTabN[k], 0, 0}, float(12 * std::log2(filterFc(q[Filter2FilterCutoff]))));
    }
    // Signal chain (verified 2026-12-17): F1 -> F1Sat -> F1OutLevel -> F2 -> F2Sat -> F2OutLevel -> AmpEG -> AmpSat -> AmpLevel.
    // F1OutLevel scales F2Sat's and AmpSat's inputs; F2OutLevel scales AmpSat's input; small-signal gains multiply into s.level.
    const LawTables& lt = lawTables();
    double g = 1;
    float f1 = 0.f, f2 = 0.f;
    for (int f = 0; f < 2; ++f) {
        const int d = q[f ? Filter2FilterType : Filter1FilterType] ? std::max(0, std::min(kSatFiltDrives - 1, q[f ? Filter2FilterSaturatorDrive : Filter1FilterSaturatorDrive])) : 0;
        if (d > 0) { (f ? f2 : f1) = float(lt.satFiltIn[d] * g * (f ? f1OutGain : 1.0)); g *= lt.satFiltGain[d]; }
    }
    const int da = std::max(0, std::min(kSatDrives - 1, q[AmplitudeSaturatorDrive]));
    const double giAmp = da == 0 ? 0.0 : da < kSatLowDrives ? kSatAmpA2[da] / kSatAmpAlpha : kSatAmpIn32 * std::exp2((da - 32) / 8.0);
    const double fOutGain = std::pow(10.0, (f1OutDb + f2OutDb) / 20.0);
    const double satAmpIn = da > 0 ? giAmp * fOutGain / kSatUnit : 0.0;
    const double ga = da > 0 ? std::pow(10.0, kSatAmpDb[da] / 20) : 1.0;
    s.hasSatVel = (q[Filter1FilterType] && q[Filter1FilterSaturatorDriveVelocitySensitivity] != 256) ||
                  (q[Filter2FilterType] && q[Filter2FilterSaturatorDriveVelocitySensitivity] != 256);
    s.satF1 = f1; s.satF2 = f2; s.satCa = float(satAmpIn * g);
    s.sat = s.satF1 != 0.f || s.satF2 != 0.f || s.satCa != 0.f || s.hasSatVel;
    s.satAmpIn = float(satAmpIn); s.satAmpGain = float(ga);
    if (da > 0) g *= ga;
    // the synced sound's high-pass (va-units-2026-12-14 S: the windowed slave's waveform at sync 4-64 fits within 1e-5 of its energy only
    // through a first-order high-pass at 17 Hz, 16.8-17.5 at sync 4-12 and 64)
    s.hpK = float(1 - std::exp(-2 * kPi * (m.oscHighpassHz > 0.f ? double(m.oscHighpassHz) : 17.0) / sr));
    s.modelHpK = m.oscHighpassHz > 0.f ? float(1 - std::exp(-2 * kPi * double(m.oscHighpassHz) / sr)) : 0.f;
    s.modelInvert = m.outputInvert ? 1.f : 0.f;
    // noise: out select 1 skips the filters (U: through LPF24 at 300, select 0 -54.5 dB, 1 as unfiltered); the white source's gain puts
    // tone 64 at level 511 at the reference's -2.68 dB under a full-scale sine (RMS, U N_l511 against CAL_a)
    s.noiseSel = q[NoiseGeneratorOutSelect] != 0;
    s.noiseGain = m.noiseGain;
    s.satK = float(1 - std::exp(-2 * kPi * 5 / sr));  // shortcut: the 5 Hz corner of the DC removal is not measured (only that no DC remains)
    s.levelBase = float(std::pow(10.0, db / 20));
    s.level = float(std::pow(10.0, db / 20) * g);
    // Pan modulation (va-pan-mod-2026-12-16): random (0-127), alternate (-63..+63, -64 as -63), scaling (-64..+64, +63 as +64).
    s.panRand = uint8_t(q[RandomPanDepth]);
    const int alt = q[AlternatePanDepth] - 64;
    s.panAlt = int8_t(alt < -63 ? -63 : alt);
    const int sc = q[ScalingPanDepth] - 64;
    s.panScale = int8_t(sc == 63 ? 64 : sc);
    s.panMod = s.panRand != 0 || s.panAlt != 0 || s.panScale != 0;
    // Key-on delay (0-127, verified 2026-12-17 within 0.3% of the 64-frame-at-44.1-kHz table; tempo sync 5-21 at 120 BPM).
    {
        static constexpr uint16_t kKeyOnDelayBlocks[128] = {
            0, 10, 15, 20, 39, 46, 57, 75, 91, 108, 126, 148, 168, 186, 206, 227,
            248, 280, 296, 325, 357, 371, 401, 430, 464, 492, 515, 544, 582, 606, 643, 679,
            703, 740, 775, 809, 844, 875, 916, 955, 986, 1027, 1065, 1100, 1137, 1182, 1211, 1252,
            1298, 1337, 1376, 1420, 1460, 1502, 1545, 1591, 1635, 1676, 1721, 1762, 1814, 1863, 1901, 1952,
            1994, 2041, 2089, 2133, 2181, 2234, 2276, 2329, 2380, 2433, 2476, 2523, 2580, 2626, 2684, 2731,
            2790, 2836, 2887, 2947, 3004, 3050, 3106, 3159, 3211, 3269, 3324, 3376, 3437, 3487, 3547, 3604,
            3660, 3712, 3778, 3831, 3896, 3948, 4009, 4069, 4125, 4192, 4245, 4308, 4367, 4432, 4494, 4554,
            4614, 4679, 4740, 4803, 4862, 4923, 4987, 5047, 5119, 5178, 5245, 5313, 5370, 5443, 5506, 5570};
        const int kl = std::max(0, std::min(127, q[KeyOnDelayTimeLength]));
        s.delayFrames = uint32_t(std::llround(double(kKeyOnDelayBlocks[kl]) * (64.0 / 44100.0) * sr));
        s.delaySync = q[KeyOnDelayTempoSyncSwitch] != 0;
        s.delayNote = uint8_t(q[KeyOnDelayNoteLength]);
    }
    // Part LFO (verified 2026-12-17: shares the platform part LFO speed, phase, envelope and 13 wave laws).
    {
        Sound::PartLfo& pl = s.partLfo;
        pl = Sound::PartLfo{};
        const int spd = q[PartLfoLFOSpeed];
        const double hz = spd <= 0 ? 0.0 : spd == 1 ? 0.00177 : std::exp2(-4.26258 + 0.124591 * double(spd));
        pl.rate = float(hz / sr);
        pl.wave = uint8_t(q[PartLfoLFOWave]);
        pl.reset = uint8_t(q[PartLfoLFOKeyOnReset]);
        static constexpr float kStartPhase[6] = {0.f, 0.25f, 1.f / 3.f, 0.5f, 2.f / 3.f, 0.75f};
        pl.phase0 = kStartPhase[std::max(0, std::min(5, q[PartLfoLFOPhase]))];
        auto plTime = [](int raw) { return raw <= 0 ? 0.f : float(0.017476 * std::exp2(double(raw) / 13.635)); };
        pl.delay = plTime(q[PartLfoLFODelayTime]);
        pl.fadeIn = plTime(q[PartLfoLFOFadeInTime]);
        pl.hold = q[PartLfoLFOHoldTime] >= 127 ? -1.f : plTime(q[PartLfoLFOHoldTime]);
        pl.fadeOut = plTime(q[PartLfoLFOFadeOutTime]);
        static constexpr uint8_t kCycles[7] = {2, 3, 4, 6, 8, 12, 16};
        pl.cycle = kCycles[std::max(0, std::min(6, q[PartLfoUserLFOCycle]))];
        pl.slope = uint8_t(q[PartLfoUserLFOSlope]);
        for (int k = 0; k < 16; ++k) pl.step[k] = int8_t(q[Param(PartLfoUserLFOStepValue1 + k)] - 64);
        for (int k = 0; k < 3; ++k) {
            const int dep = q[Param(PartLfoLFODepth1 + 2 * k)];
            const int dst = q[Param(PartLfoLFODestination1 + 2 * k)];
            if (dep <= 0 || !((dst >= 79 && dst <= 85) || dst == 87 || dst == 88)) continue;
            Sound::PartLfoSlot& sl = pl.slot[pl.slots++];
            sl.dest = uint8_t(dst);
            sl.depth = uint8_t(dep);
            for (int n = 0; n < 3; ++n) {
                const bool sw = q[Param(Osc1LFOBox1Switch + n * stride + k)] != 0;
                const int rr = q[Param(Osc1PartLFODestination1DepthRatio + n * stride + k)];
                sl.oscRatio[n] = sw ? float(rr) / 127.f : 0.f;
            }
            for (int f = 0; f < 2; ++f) {
                const bool sw = q[Param(Filter1LFOBox1Switch + f * fstride + k)] != 0;
                const int rr = q[Param(Filter1PartLFODestination1DepthRatio + f * fstride + k)];
                sl.fltRatio[f] = sw ? float(rr) / 127.f : 0.f;
            }
        }
    }
    if (s.plan.folder) {
        Sound::Folder& fl = s.folder;
        fl.depth = uint8_t(q[ModifierWaveFolder]);
        fl.tex = uint8_t(q[ModifierWaveFolderTexture]);
        fl.type = uint8_t(q[ModifierWaveFolderType] != 0 ? 1 : 0);
        constexpr float kQ15 = 1.f / 32768.f;
        fl.texA = float(kFoldTexA[fl.tex]) * kQ15;
        fl.texB = float(kFoldTexB[fl.tex]) * kQ15;
        fl.texC = float(kFoldTexC[fl.tex]) * kQ15 * 16.f;
        fl.texD = float(kFoldTexD[fl.tex]) * kQ15;
        const int vs = q[ModifierWaveFolderVelocitySensitivity] - 256;
        fl.hasVel = vs != 0;
        for (int v = 0; v < 128; ++v) {
            const double ve = velCurve(v, vDepth, vOff);
            fl.vel[v] = vs ? int16_t(std::max(-255.0, std::min(255.0, std::round(vs * ve / 128.0)))) : 0;
        }
        const int egd = q[ModifierWaveFolderEGDepth] - 128;
        const int lfd = q[ModifierWaveFolderLFODepth] - 128;
        fl.egDpt = float(egd) * (fl.type ? 0.01337f / 127.f : 1.f / 512.f);
        fl.lfoDpt = float(lfd) * (fl.type ? 0.00668f / 127.f : 1.f / 1024.f);
        fl.egMix = float(-egd) * (1.f / 256.f);
        fl.lfoMix = float(-lfd) * (1.f / 512.f);
        if (s.plan.modEg) {
            envelope(fl.eg, attackTau(q[ModifierEGAttackTime]), fegDecayTau(q[ModifierEGDecayTime]),
                     q[ModifierEGSustainLevel] / 511.0, fegReleaseTau(q[ModifierEGReleaseTime]),
                     sr, m.releaseThreshold, m.lowReleaseRate);
        }
        if (s.plan.modLfo) {
            lfoLaws(fl.lfo, q[ModifierLFOWave], q[ModifierLFOSpeed], q[ModifierLFOKeyOnReset],
                    q[ModifierLFOPhase], q[ModifierLFODelayTime], q[ModifierLFOFadeInTime], sr);
        }
    }
}

Sound::FoldCoef folderCoef(int type, int depth) {
    const int d = depth < 0 ? 0 : depth > 255 ? 255 : depth;
    constexpr float kQ15 = 1.f / 32768.f;
    if (type) return {float(kFoldDpt1[d]) * kQ15, foldMixLin(kFoldMix1[d]) * -2.f, float(kFoldSlope1[d]), float(kFoldGain1[d])};
    return {float(kFoldDpt0[d]) * kQ15, foldMixLin(kFoldMix0[d]) * -2.f, float(kFoldSlope0[d]), float(kFoldGain0[d])};
}

}  // namespace vcore
