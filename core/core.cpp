// SPDX-License-Identifier: AGPL-3.0-or-later
// The engine: voices of each sound in structure-of-arrays lanes of W, control steps every at most
// kSub frames with linear ramps between, and one kernel per plan (template instances of the stage
// functions below; a stage a plan lacks is not in its loops). No allocation, no locks, no libm.
#include <cstring>

#include "vcore.h"
#include "vsimd.h"

namespace vcore {

void applyLaws(Sound&, const Patch&, double sampleRate, const ModelParams&);  // laws.cpp
const float* bandTables();                                 // laws.cpp

namespace {

struct Ctl {  // one sound's constants for one control step of n frames
    int n; float rn;
    float ka, kd, kr, krl, fa, fd, fr, frl;  // envelope coefficients over n frames
    float piOverSr;
    float cut[2], feg[2], res[2];             // each filter's cutoff, EG move at level 1 (semitones) and resonance, with the boxes now
    float lfoPitch[3], osc[3];                // pitch LFO depth (semitones), oscillator out level (linear)
    float freq[3], pwRaw[3], pwDepth[2], lfoCut[2];  // the boxes' frequency offsets (semitones), pulse widths & LFO depths (raw), filter LFO depths (semitones)
    float level, satF1, satF2, satCa; bool sat, oscVel, satVel, fmVel; uint8_t timeVel, satDrive[2], fmRaw[2], rawAmpA, rawAmpD, rawAmpR, rawFegA, rawFegD, rawFegR;  // live level, saturator scales, velocity-sensitivity flags & base raw times
    float lfoRate[5];                         // the pitch, filter, amplitude and oscillators 1-2's LFO speeds (cycles a frame)
    float lfoAmp;                             // the amplitude LFO's depth (Sound::lfoAmp)
    float balL, balR;                         // the pan box's balance (1 at the center)
    int panBox;                               // the pan box's raw steps (-64..64)
    const float* panFar;                      // LawTables::panFar (65 entries)
    float uniDet[4], uniL[4], uniR[4];        // each unison copy's detune (semitones) and level left and right, at the detune and spread now
    const float* tab[3]; float stride[3];     // each oscillator's table set and level stride (a box may change its wave)
    float portaRate;                          // the glide's rate (semitones a frame; time modes 0 and 2)
    float lk[8];                              // the envelopes' per-frame log2 coefficients (ka..frl over a frame)
    float sync[3], syncEg[3], syncLfo[3];     // each oscillator's sync pitch (S, 0-192), EG depth (S at EG 1), LFO depth (S at LFO 1), with the boxes
    float shaper[3];                          // each oscillator's wave shaper value (0-255), with box 131
    float fm[2], ring[2];                     // oscillators 1-2's phase modulation (cycles a unit of oscillator 3's table value) and ring level (0-1)
    float noiseAmp, noiseC, noiseLow, noiseHigh;  // the noise's level (with its gain), its shelf's one-pole coefficient and gains
    float ok[3][4];                           // the oscillators' EG coefficients over n frames (attack, decay, release, low release)
    float pk[4];                              // the part pitch EG's coefficients over n frames (attack, decay, release, low release)
    bool ampAge, fegAge;                      // per-voice ageing release spread active for amp / filter EG
    float ampLr[16], fegLr[16];               // per-rank release log2 rates when ageing spread is active
    float krv[16], krlv[16], frv[16], frlv[16];  // per-rank release step coefficients over n frames
    int16_t rawOsc[3], rawCut[2], rawRes[2], rawRing[2], rawNoise, rawNoiseTone;  // base raw values for part LFO deltas
    int16_t rawLfoSpd[5];                     // base raw LFO speeds (with DLfoAll) for part LFO dest 80
    alignas(16) float bend[16];               // semitones per channel
    float mk[4];                              // modifier EG coefficients over n frames (cold)
    uint8_t wave[3], ringRaw[2];              // live oscillator waves and raw ring levels (cold)
};

// Fixed 16-voice slot rank permutation (va-aging-2026-12-16): fastest voice rank 0, slowest rank 15 (+7 slots later).
constexpr uint8_t kAgeRank[16] = {0, 6, 7, 13, 9, 14, 12, 15, 10, 3, 5, 11, 2, 1, 8, 4};

struct Lane {
    Pool* p; int o;
    VC_INLINE vf operator()(int k) const { return load(&p->f[k][o]); }
    VC_INLINE void set(int k, vf x) const { store(&p->f[k][o], x); }
    // start a linear ramp over the step toward t; a fresh voice starts at t
    VC_INLINE void ramp(int k, int dk, vf t, vm fresh, vf rn) const {
        vf s = sel(fresh, t, (*this)(k));
        set(k, s); set(dk, (t - s) * rn);
    }
};

// ---- envelopes ----------------------------------------------------------------------------------
// attack charges toward 1.5 and stops at 1; decay toward the sustain; release toward a
// target below zero chosen at note-off (field `end`), so the level reaches exactly zero and stays.
VC_INLINE void envStep(const Lane& l, int LV, int ST, int END, int LOW, float ka, float kd, float kr, float krl, float sus) {
    vf lvl = l(LV), st = l(ST);
    vm atk = st < splat(0.5f), dec = st < splat(1.5f), low = splat(0.5f) < l(LOW);
    vf t = sel(atk, splat(1.5f), sel(dec, splat(sus), splat(0.f) - l(END)));
    vf k = sel(atk, splat(ka), sel(dec, splat(kd), sel(low, splat(krl), splat(kr))));
    lvl = fma(lvl - t, k, t);
    const vf one = splat(1.f);
    const vf hit = and0(atk, and0(lvl >= one, one));  // 1 where an attack reached the top
    lvl = vmax(lvl - hit * (lvl - one), splat(0.f));
    st = st + hit;
    l.set(LV, lvl); l.set(ST, st);
}
VC_INLINE void envStepV(const Lane& l, int LV, int ST, int END, int LOW, float ka, float kd, vf kr, vf krl, float sus) {
    vf lvl = l(LV), st = l(ST);
    vm atk = st < splat(0.5f), dec = st < splat(1.5f), low = splat(0.5f) < l(LOW);
    vf t = sel(atk, splat(1.5f), sel(dec, splat(sus), splat(0.f) - l(END)));
    vf k = sel(atk, splat(ka), sel(dec, splat(kd), sel(low, krl, kr)));
    lvl = fma(lvl - t, k, t);
    const vf one = splat(1.f);
    const vf hit = and0(atk, and0(lvl >= one, one));
    lvl = vmax(lvl - hit * (lvl - one), splat(0.f));
    st = st + hit;
    l.set(LV, lvl); l.set(ST, st);
}
VC_INLINE void envStepVV(const Lane& l, int LV, int ST, int END, int LOW, vf ka, vf kd, vf kr, vf krl, float sus) {
    vf lvl = l(LV), st = l(ST);
    vm atk = st < splat(0.5f), dec = st < splat(1.5f), low = splat(0.5f) < l(LOW);
    vf t = sel(atk, splat(1.5f), sel(dec, splat(sus), splat(0.f) - l(END)));
    vf k = sel(atk, ka, sel(dec, kd, sel(low, krl, kr)));
    lvl = fma(lvl - t, k, t);
    const vf one = splat(1.f);
    const vf hit = and0(atk, and0(lvl >= one, one));
    lvl = vmax(lvl - hit * (lvl - one), splat(0.f));
    st = st + hit;
    l.set(LV, lvl); l.set(ST, st);
}

// ---- oscillators: band-limited tables ---------------------------------------------------------
// One table per level n (0..kLevels-1) of floor(2^(n/4)) saw harmonics (at most kTabN/2 - 1), read with
// linear interpolation; two adjacent levels are crossfaded by pitch (bandTables(), laws.cpp: Sound::tabU).
VC_INLINE vf tabRead(const float* t, vf x, vf oa, vf ob, vf w) {
    const vf fl = vfloor(x), fr = x - fl;
    vf a0, a1, b0, b1;
    gather2(t, fl + oa, a0, a1); gather2(t, fl + ob, b0, b1);
    const vf ya = fma(fr, a1 - a0, a0), yb = fma(fr, b1 - b0, b0);
    return fma(w, ya - yb, yb);
}
VC_INLINE vf wrap(vf p) { return p - and0(p >= splat(1.f), splat(1.f)); }

template <Wave O>
VC_INLINE vf oscSample(const float* t, vf p, vf oa, vf ob, vf w, vf pw) {
    const vf n = splat(float(kTabN));
    if constexpr (O == Wave::Saw) return tabRead(t, p * n, oa, ob, w);
    vf q = p - pw; q = q + and0(q < splat(0.f), splat(1.f));
    return tabRead(t, p * n, oa, ob, w) - tabRead(t, q * n, oa, ob, w);  // zero mean, as the reference's (va-round4 W1: no DC at any width)
}

template <Wave O1, Wave O2, Wave O3>
VC_INLINE void oscillators(const Lane& l, const Ctl& c, int n, vf* buf) {
    const float *t1 = c.tab[0], *t2 = c.tab[1], *t3 = c.tab[2];
    vf p1 = l(PH1), i1 = l(INC1), di1 = l(DINC1), w1 = l(TW1), dw1 = l(DTW1);
    vf p2 = l(PH2), i2 = l(INC2), di2 = l(DINC2), w2 = l(TW2), dw2 = l(DTW2);
    vf p3 = l(PH3), i3 = l(INC3), di3 = l(DINC3), w3 = l(TW3), dw3 = l(DTW3);
    const vf oa1 = l(TA1), ob1 = l(TB1), oa2 = l(TA2), ob2 = l(TB2), oa3 = l(TA3), ob3 = l(TB3);
    vf a1 = splat(c.osc[0]), a2 = splat(c.osc[1]), a3 = splat(c.osc[2]);
    if (c.oscVel) { a1 = a1 * l(VO1); a2 = a2 * l(VO2); a3 = a3 * l(VO3); }
    vf pw1 = l(PW1), dpw1 = l(DPW1), pw2 = l(PW2), dpw2 = l(DPW2), pw3 = l(PW3), dpw3 = l(DPW3);
    for (int k = 0; k < n; ++k) {
        vf y = splat(0.f);
        if constexpr (O1 == Wave::Pulse) pw1 = pw1 + dpw1;
        if constexpr (O2 == Wave::Pulse) pw2 = pw2 + dpw2;
        if constexpr (O3 == Wave::Pulse) pw3 = pw3 + dpw3;
        if constexpr (O1 != Wave::Off) { i1 = i1 + di1; w1 = w1 + dw1; p1 = wrap(p1 + i1); y = a1 * oscSample<O1>(t1, p1, oa1, ob1, w1, pw1); }
        if constexpr (O2 != Wave::Off) { i2 = i2 + di2; w2 = w2 + dw2; p2 = wrap(p2 + i2); y = fma(a2, oscSample<O2>(t2, p2, oa2, ob2, w2, pw2), y); }
        if constexpr (O3 != Wave::Off) { i3 = i3 + di3; w3 = w3 + dw3; p3 = wrap(p3 + i3); y = fma(a3, oscSample<O3>(t3, p3, oa3, ob3, w3, pw3), y); }
        buf[k] = y;
    }
    l.set(PH1, p1); l.set(INC1, i1); l.set(TW1, w1); l.set(PH2, p2); l.set(INC2, i2); l.set(TW2, w2);
    if constexpr (O3 != Wave::Off) { l.set(PH3, p3); l.set(INC3, i3); l.set(TW3, w3); }
    if constexpr (O1 == Wave::Pulse) l.set(PW1, pw1);
    if constexpr (O2 == Wave::Pulse) l.set(PW2, pw2);
    if constexpr (O3 == Wave::Pulse) l.set(PW3, pw3);
}

// One oscillator of the sync kernels, added into buf. Sync (va-units-2026-12-14 S): the slave phase runs at R times the master's and
// restarts at each master period at the master's fraction past it (x R); the slave's output is windowed by the master's phase p:
// 1 - d + d W, W 0 at the restart, rising as 2 x^2 then 1 - 2 (1 - x)^2 over the period's first and last quarter (x = 4 min(p, 1 - p)),
// 1 between; d the same curve of S / 4 (sync 1 and 2 fit at depths 0.108 and 0.462: 0.125 and 0.5; full from 4).
// Mod: the master phase p is moved by fmK x the modulator's table value m (oscillator 3, phase modulation) before sync (so when combined
// with sync, both the slave phase pm x R and window W(pm) read the modulated master phase pm), and the output is crossfaded with
// its product with m over the sine table's peak by ringR (ring: 1 - r + r m, va-units-2026-12-14 V, W).
// Shaper (va-units-2026-12-14 U, W; all 5 waves 2026-12-17): 5th-order polynomial + quadratic soft-clipper per wave, applied after
// the sync window (when Sync is on) and before ring modulation. Pulse (wave 2) is unaffected (0.0001 dB across widths). Input is scaled
// by -0.5 / kSinePeak to match internal shaper scale.
constexpr float kShpCoef[5][7] = {
    {1.814941f,  0.048065f, 0.000589f, -0.060181f, 97.125000f, 0.036316f, 0.001068f},  // saw
    {2.027344f, -0.255280f, 0.000555f,  0.018433f, 68.921875f, 0.034851f, 0.006561f},  // saw 2
    {0.500000f,  0.000000f, 0.000000f,  0.000000f, 64.000000f, 0.000000f, 0.062500f},  // pulse (bypassed)
    {2.027344f, -0.255280f, 0.000555f,  0.018433f, 68.921875f, 0.034851f, 0.006561f},  // triangle
    {1.800781f,  0.231689f, 0.000160f,  0.244507f, 21.117188f, 0.046539f, 0.000702f},  // sine
};
template <bool Sync, bool Pulse, bool Mod = false, bool Shaper = false>
VC_INLINE void oscRun(const Lane& l, int o, const float* t, vf a, int n, vf* buf, const vf* mod = nullptr, vf fmK = splat(0.f), vf ringR = splat(0.f), int shWave = 4) {
    vf p = l(PH1 + o), i = l(INC1 + 2 * o), w = l(TW1 + 4 * o);
    const vf di = l(DINC1 + 2 * o), dw = l(DTW1 + 4 * o), oa = l(TA1 + 4 * o), ob = l(TB1 + 4 * o), one = splat(1.f), N = splat(float(kTabN));
    vf pw = splat(0.f), dpw = pw, ps = pw, R = pw, dR = pw, d = pw, shm = pw, dshm = pw, shk = pw, dshk = pw;
    if constexpr (Pulse) { pw = l(PW1 + 2 * o); dpw = l(DPW1 + 2 * o); }
    if constexpr (Sync) { ps = l(PS1 + o); R = l(SR1 + 2 * o); dR = l(DSR1 + 2 * o); d = l(SD1 + o); }
    if constexpr (Shaper) { shm = l(SHM1 + 2 * o); dshm = l(DSHM1 + 2 * o); shk = l(SHK1 + 2 * o); dshk = l(DSHK1 + 2 * o); }
    const float* sc = kShpCoef[shWave >= 0 && shWave < 5 ? shWave : 4];
    for (int k = 0; k < n; ++k) {
        i = i + di; w = w + dw; p = p + i;
        const vm m = p >= one;
        p = p - and0(m, one);
        vf pm = p;
        if constexpr (Mod) { pm = fma(fmK, mod[k], pm); pm = pm - vfloor(pm); }
        vf q = pm, g = a, sw = one;
        if constexpr (Sync) {
            R = R + dR;
            if constexpr (Mod) {
                ps = pm * R;
                ps = ps - vfloor(ps);
            } else {
                ps = sel(m, p * R, fma(i, R, ps));
                ps = ps - vfloor(ps);
            }
            q = ps;
            const vf x = vmin(splat(4.f) * vmin(pm, one - pm), one), y = one - x;
            const vf W = sel(x < splat(0.5f), splat(2.f) * x * x, fma(splat(-2.f) * y, y, one));
            sw = fma(d, W - one, one);
            if constexpr (!Shaper) g = a * sw;
        }
        vf v = tabRead(t, q * N, oa, ob, w);
        if constexpr (Pulse) {
            pw = pw + dpw;
            vf q2 = q - pw; q2 = q2 + and0(q2 < splat(0.f), one);
            v = v - tabRead(t, q2 * N, oa, ob, w);
        }
        if constexpr (Shaper) {
            if constexpr (Sync) v = v * sw;
            shm = shm + dshm; shk = shk + dshk;
            const vf x = v * splat(-0.5f / kSinePeak);
            const vf tx = shk * x;
            const vf u = vmax(vmin(splat(sc[0]) * tx, one), splat(-1.f));
            const vf u2 = u * u;
            const vf pp = fma(splat(sc[1]), u2 - splat(0.0625f), splat(1.f / 256.f));
            const vf qq = fma(splat(sc[3]), u2 * u2 - pp, pp * splat(0.0625f));
            const vf rr = vmax(vmin(fma(splat(sc[2]), u2, u * qq) * splat(256.f), one), splat(-1.f));
            const vf ww = vmax(vmin(splat(sc[4]) * rr, one), splat(-1.f));
            const vf aw = vmax(ww, splat(0.f) - ww);
            const vf ss = vmax(vmin(fma(splat(0.883423f), aw, splat(-0.317383f)), one), splat(0.f));
            const vf yy = ww - sel(ww < splat(0.f), splat(0.f) - ss * ss, ss * ss);
            const vf zz = vmax(vmin(fma(splat(sc[6]), tx, vmax(vmin(splat(sc[5]) * yy, one), splat(-1.f))) * splat(16.f), one), splat(-1.f));
            const vf out = vmax(vmin(fma(shm, zz - x, x), one), splat(-1.f));
            v = out * splat(-2.f * kSinePeak);
        }
        if constexpr (Mod) v = v * fma(ringR * splat(1.f / kSinePeak), mod[k], one - ringR);
        buf[k] = fma(g, v, buf[k]);
    }
    l.set(PH1 + o, p); l.set(INC1 + 2 * o, i); l.set(TW1 + 4 * o, w);
    if constexpr (Pulse) l.set(PW1 + 2 * o, pw);
    if constexpr (Sync) { l.set(PS1 + o, ps); l.set(SR1 + 2 * o, R); }
    if constexpr (Shaper) { l.set(SHM1 + 2 * o, shm); l.set(SHK1 + 2 * o, shk); }
}
// The sync kernels' oscillators: each one's loop chosen once a step, then the sound's high-pass (y - its one-pole low-pass).
// The noise generator added into buf (va-units-2026-12-14 U, V): per voice a uniform white value a sample, through the tone's first-order
// shelf: high x + (low - high) x its one-pole low-pass.
VC_NOINLINE void noiseRun(const Lane& l, const Ctl& c, int n, vf* buf) {
    vf lp = l(NLP);
    const vf k = splat(c.noiseC), hi = splat(c.noiseAmp * c.noiseHigh), d = splat(c.noiseAmp * (c.noiseLow - c.noiseHigh));
    uint32_t* r = &l.p->nrng[l.o];
    for (int j = 0; j < n; ++j) {
        const vf x = uniformStep(r);
        lp = fma(k, x - lp, lp);
        buf[j] = fma(hi, x, fma(d, lp, buf[j]));
    }
    l.set(NLP, lp);
}

// Modifier wave folder (verified 2026-12-17: 0.025-0.48 dB RMS across types 0-1 and texture, pre-filter after osc HPF).
VC_NOINLINE void waveFolderRun(const Lane& l, const Sound& s, int n, vf* buf) {
    const Sound::Folder& fl = s.folder;
    const float typA = (fl.type ? 0.905364990234375f : 0.01055908203125f) * 16777216.f;
    const float typB = (fl.type ? 0.90625f : 0.01141357421875f) * 16777216.f;
    constexpr float kInScale = -0.0625f / kSinePeak, kOutScale = -16.f * kSinePeak, kPreGain = 1.25994873046875f;
    auto cl = [](float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; };
    alignas(16) float smp[W];
    float s0[W], s1[W];
    float fdpt[W], fmix[W], fslope[W], fgain[W], fwet[W], fq[W], fs[W];
    for (int i = 0; i < W; ++i) {
        s0[i] = l.p->f[FS0][l.o + i]; s1[i] = l.p->f[FS1][l.o + i];
        int d = int(fl.depth) + (fl.hasVel ? int(l.p->f[VFOLD][l.o + i]) : 0);
        d = d < 0 ? 0 : d > 255 ? 255 : d;
        const Sound::FoldCoef fc = folderCoef(fl.type, d);
        const float eg = s.plan.modEg ? l.p->f[MVO][l.o + i] : 0.f;
        const float lfo = s.plan.modLfo ? l.p->f[MLV][l.o + i] : 0.f;
        const float d0 = cl((cl(fc.dpt + fl.egDpt * eg, -1.f, 0.f) + fl.lfoDpt * lfo) * 2.f, -1.f, 0.f);
        const float mb = d == 255 ? -0.5f : -float((d << 6) & 0xffc0) * (1.f / 32768.f);
        fwet[i] = cl((cl(mb + fl.egMix * eg, -1.f, 0.f) + fl.lfoMix * lfo) * 4.f, -1.f, 0.f);
        const int32_t q = int32_t(cl(typB + typA * d0, -16777216.f, 16777216.f));
        fq[i] = float(q);
        fs[i] = float(q >> 9) * (1.f / 128.f);
        fdpt[i] = d0; fmix[i] = fc.mix; fslope[i] = fc.slope; fgain[i] = fc.gain;
        (void)fdpt[i];
    }
    for (int k = 0; k < n; ++k) {
        store(smp, buf[k]);
        for (int i = 0; i < W; ++i) {
            if (fwet[i] == 0.f) continue;
            const float x = smp[i] * kInScale;
            s0[i] = cl(s0[i] + fl.texA * (s0[i] - x), -1.f, 1.f);
            const float hp = cl(x - s0[i], -1.f, 1.f);
            s1[i] = cl(s1[i] + fl.texB * (s1[i] - hp), -1.f, 1.f);
            const float t = cl(fl.texC * s1[i], -1.f, 1.f);
            const float u = cl((x + fl.texD * (x - t)) * kPreGain, -1.f, 1.f);
            const float au = u < 0.f ? -u : u;
            const float v15 = float(int32_t((au * au - au) * -65536.f)) * (1.f / 32768.f);
            const uint32_t wi = (uint32_t(int32_t(v15 * fq[i])) << 10u) & 0x00ffff00u;
            float v6 = float(wi) * (1.f / 16777216.f);
            v6 = (v6 * v6 - v6) * (u < 0.f ? -0.5f : 0.5f);
            v6 = cl(v6 * -8.f, -1.f, 1.f);
            float b = cl(fs[i] * fs[i] * (u * 8.f), -1.f, 1.f);
            const float ab = b < 0.f ? -b : b;
            b = b + b * (ab * -0.5f);
            float y = v6 + fmix[i] * b;
            const float og = cl(fgain[i] + cl(fslope[i] * au - fslope[i], -32768.f, 32768.f), -32768.f, 32768.f);
            y = cl(y * (float(int32_t(og)) * (1.f / 32768.f)), -1.f, 1.f);
            smp[i] = (x + fwet[i] * (x - y)) * kOutScale;
        }
        buf[k] = load(smp);
    }
    for (int i = 0; i < W; ++i) { l.p->f[FS0][l.o + i] = s0[i]; l.p->f[FS1][l.o + i] = s1[i]; }
}

// Oscillator 3 first when it modulates (its table values in m, at any out level), then 1-2 reading it.
VC_NOINLINE void oscillatorsX(const Lane& l, const Sound& s, const Ctl& c, int n, vf* buf) {
    for (int k = 0; k < n; ++k) buf[k] = splat(0.f);
    vf m[kSub];
    if (s.plan.mod3) {
        for (int k = 0; k < n; ++k) m[k] = splat(0.f);
        const bool pulse3 = s.plan.osc[2] == Wave::Pulse && (!s.plan.waveBox || c.wave[2] == 2);
        const bool sh3 = s.plan.shaper[2] && c.wave[2] != 2;
        if (sh3) {
            if (s.plan.sync[2]) oscRun<true, false, false, true>(l, 2, c.tab[2], splat(1.f), n, m, nullptr, splat(0.f), splat(0.f), c.wave[2]);
            else oscRun<false, false, false, true>(l, 2, c.tab[2], splat(1.f), n, m, nullptr, splat(0.f), splat(0.f), c.wave[2]);
        } else if (pulse3) {
            if (s.plan.sync[2]) oscRun<true, true>(l, 2, c.tab[2], splat(1.f), n, m);
            else oscRun<false, true>(l, 2, c.tab[2], splat(1.f), n, m);
        } else if (s.plan.sync[2]) oscRun<true, false>(l, 2, c.tab[2], splat(1.f), n, m);
        else oscRun<false, false>(l, 2, c.tab[2], splat(1.f), n, m);
        if (s.plan.osc[2] != Wave::Off) { const vf a = c.oscVel ? splat(c.osc[2]) * l(VO3) : splat(c.osc[2]); for (int k = 0; k < n; ++k) buf[k] = fma(a, m[k], buf[k]); }
    }
    const LawTables& lt = lawTables();
    auto fmVec = [&](int o) -> vf {
        if (!s.plan.fm[o]) return splat(0.f);
        if (!c.fmVel) return splat(c.fm[o]);
        alignas(16) float fk[W];
        for (int i = 0; i < W; ++i) {
            int idx = int(c.fmRaw[o]) + int(l.p->f[VFM1 + o][l.o + i]);
            idx = idx < 0 ? 0 : idx > 255 ? 255 : idx;
            fk[i] = lt.fmIdx[idx];
        }
        return load(fk);
    };
    auto ringVec = [&](int o) -> vf {
        if (!s.plan.ring[o]) return splat(0.f);
        if (!(s.oscModVelMask & 16)) return splat(c.ring[o]);
        alignas(16) float rk[W];
        for (int i = 0; i < W; ++i) {
            int idx = int(c.ringRaw[o]) + int(l.p->f[VRING1 + o][l.o + i]);
            idx = idx < 0 ? 0 : idx > 255 ? 255 : idx;
            rk[i] = lt.ringMix[idx];
        }
        return load(rk);
    };
    for (int o = 0; o < (s.plan.mod3 ? 2 : 3); ++o) {
        if (s.plan.osc[o] == Wave::Off) continue;
        const bool pulse = s.plan.osc[o] == Wave::Pulse && (!s.plan.waveBox || c.wave[o] == 2), sync = s.plan.sync[o], mod = o < 2 && (s.plan.fm[o] || s.plan.ring[o]), sh = s.plan.shaper[o] && c.wave[o] != 2;
        const float* t = c.tab[o]; const vf a = c.oscVel ? splat(c.osc[o]) * l(VO1 + o) : splat(c.osc[o]);
        if (sh) {  // wave shaper (pulse is bypassed)
            if (mod) {
                const vf k = fmVec(o), r = ringVec(o);
                if (sync) oscRun<true, false, true, true>(l, o, t, a, n, buf, m, k, r, c.wave[o]);
                else oscRun<false, false, true, true>(l, o, t, a, n, buf, m, k, r, c.wave[o]);
            } else if (sync) oscRun<true, false, false, true>(l, o, t, a, n, buf, nullptr, splat(0.f), splat(0.f), c.wave[o]);
            else oscRun<false, false, false, true>(l, o, t, a, n, buf, nullptr, splat(0.f), splat(0.f), c.wave[o]);
        } else if (mod) {
            const vf k = fmVec(o), r = ringVec(o);
            if (sync) { if (pulse) oscRun<true, true, true>(l, o, t, a, n, buf, m, k, r); else oscRun<true, false, true>(l, o, t, a, n, buf, m, k, r); }
            else if (pulse) oscRun<false, true, true>(l, o, t, a, n, buf, m, k, r);
            else oscRun<false, false, true>(l, o, t, a, n, buf, m, k, r);
        } else if (sync) { if (pulse) oscRun<true, true>(l, o, t, a, n, buf); else oscRun<true, false>(l, o, t, a, n, buf); }
        else if (pulse) oscRun<false, true>(l, o, t, a, n, buf);
        else oscRun<false, false>(l, o, t, a, n, buf);
    }
    if (s.plan.noise && !s.noiseSel) noiseRun(l, c, n, buf);
    vf lp = l(HPL);
    const vf k = splat(s.hpK);
    for (int j = 0; j < n; ++j) { lp = fma(k, buf[j] - lp, lp); buf[j] = buf[j] - lp; }
    l.set(HPL, lp);
    if (s.plan.folder) waveFolderRun(l, s, n, buf);
}

// ---- filters: the reference's sections (va-round5 F1: every type's response is these, within 0.001 dB) -------------------
// A state-variable section with a unit delay in its loop (lp += F bp; hp = x - lp - q bp; bp += F hp), and a one-pole
// (y += c (x - y)). The types: LPF24 = section (q of the resonance) then section (q = 1), low-pass outputs; LPF18 = section then
// one-pole; LPF12 = section; LPF6 = one-pole; the high-passes the same with high-pass outputs. Per filter and voice: F, q of the
// first section, q of the second or the one-pole's c, ramped over the control step; N lanes interleaved.
#define VC_N(...) for (int m = 0; m < N; ++m) __VA_ARGS__
enum : int { SNone, SLow, SHigh, SBand, OLow, OHigh };  // a part of a filter: none, a section (low, high or band output), a one-pole (low or high)
struct FilterKind { int a, b; };
constexpr FilterKind kKinds[kFilterTypes] = {{SNone, SNone}, {SLow, SLow}, {SLow, OLow}, {SLow, SNone}, {OLow, SNone},
                                             {SHigh, SHigh}, {SHigh, OHigh}, {SHigh, SNone}, {OHigh, SNone},
                                             {SBand, SBand}, {SBand, SNone}};
template <int N, int A, int B>
VC_INLINE void filterRun(const Lane* l, int S, int n, vf (*buf)[kSub]) {
    vf s1[N], s2[N], s3[N], s4[N], F[N], dF[N], qa[N], dqa[N], qb[N], dqb[N], Fb[N], dFb[N], kz[N], dkz[N], hpz[N];
    VC_N({ s1[m] = l[m](S); s2[m] = l[m](S + 1); s3[m] = l[m](S + 2); s4[m] = l[m](S + 3);
           F[m] = l[m](S + 4); dF[m] = l[m](S + 5); qa[m] = l[m](S + 6); dqa[m] = l[m](S + 7); qb[m] = l[m](S + 8); dqb[m] = l[m](S + 9);
           Fb[m] = l[m](S + 10); dFb[m] = l[m](S + 11);
           if constexpr (A == SLow || A == SHigh) { kz[m] = l[m](S + 12); dkz[m] = l[m](S + 13); }
           if constexpr (A == SHigh) hpz[m] = l[m](S + 14); });
    for (int k = 0; k < n; ++k) {
        VC_N({
            F[m] = F[m] + dF[m]; qa[m] = qa[m] + dqa[m]; qb[m] = qb[m] + dqb[m];
            if constexpr (B == SLow || B == SHigh || B == SBand) Fb[m] = Fb[m] + dFb[m];
            if constexpr (A == SLow || A == SHigh) kz[m] = kz[m] + dkz[m];
            vf x = buf[m][k];
            if constexpr (A == SLow || A == SHigh) {
                const vf prev = s1[m];
                s1[m] = fma(F[m], s2[m], s1[m]);
                const vf hp = x - s1[m] - qa[m] * s2[m];
                s2[m] = fma(F[m], hp, s2[m]);
                if constexpr (A == SLow) x = fma(kz[m], prev - s1[m], s1[m]);
                else { x = fma(kz[m], hpz[m] - hp, hp); hpz[m] = hp; }
            } else if constexpr (A == SBand) {  // band-pass section: hp -> bp -> lp update order (0.0003-0.03 dB RMS)
                const vf hp = x - s1[m] - qa[m] * s2[m];
                s2[m] = fma(F[m], hp, s2[m]);
                s1[m] = fma(F[m], s2[m], s1[m]);
                x = s2[m];
            } else {  // a one-pole; its c rides in qa
                s1[m] = fma(qa[m], x - s1[m], s1[m]);
                x = A == OLow ? s1[m] : x - s1[m];
            }
            if constexpr (B == SLow || B == SHigh) {
                s3[m] = fma(Fb[m], s4[m], s3[m]);
                const vf hp = x - s3[m] - qb[m] * s4[m];
                s4[m] = fma(Fb[m], hp, s4[m]);
                x = B == SLow ? s3[m] : hp;
            } else if constexpr (B == SBand) {
                const vf hp = x - s3[m] - qb[m] * s4[m];
                s4[m] = fma(Fb[m], hp, s4[m]);
                s3[m] = fma(Fb[m], s4[m], s3[m]);
                x = s4[m];
            } else if constexpr (B == OLow || B == OHigh) {
                s3[m] = fma(qb[m], x - s3[m], s3[m]);
                x = B == OLow ? s3[m] : x - s3[m];
            }
            buf[m][k] = x;
        });
    }
    VC_N({ l[m].set(S, s1[m]); l[m].set(S + 1, s2[m]); l[m].set(S + 2, s3[m]); l[m].set(S + 3, s4[m]);
           l[m].set(S + 4, F[m]); l[m].set(S + 6, qa[m]); l[m].set(S + 8, qb[m]); l[m].set(S + 10, Fb[m]);
           if constexpr (A == SLow || A == SHigh) l[m].set(S + 12, kz[m]);
           if constexpr (A == SHigh) l[m].set(S + 14, hpz[m]); });
}
// Shared by every plan's kernel (not inlined into each: the code stays small; one call a control step); filterSwitch is its body,
// inlined into the kernels the layout makes hot (VC_LAYOUT below).
template <int N>
VC_INLINE void filterSwitch(int type, const Lane* l, int S, int n, vf (*buf)[kSub]) {
    switch (type) {  // once a control step: the loops have no branch
    case 1: filterRun<N, SLow, SLow>(l, S, n, buf); break;
    case 2: filterRun<N, SLow, OLow>(l, S, n, buf); break;
    case 3: filterRun<N, SLow, SNone>(l, S, n, buf); break;
    case 4: filterRun<N, OLow, SNone>(l, S, n, buf); break;
    case 5: filterRun<N, SHigh, SHigh>(l, S, n, buf); break;
    case 6: filterRun<N, SHigh, OHigh>(l, S, n, buf); break;
    case 7: filterRun<N, SHigh, SNone>(l, S, n, buf); break;
    case 8: filterRun<N, OHigh, SNone>(l, S, n, buf); break;
    case 9: filterRun<N, SBand, SBand>(l, S, n, buf); break;
    case 10: filterRun<N, SBand, SNone>(l, S, n, buf); break;
    default: break;
    }
}
template <int N>
VC_NOINLINE void filterStage(int type, const Lane* l, int S, int n, vf (*buf)[kSub]) { filterSwitch<N>(type, l, S, n, buf); }

// asin(x), 0 <= x <= 1: its series under 0.5 (relative 1e-4 there), pi/2 - acos above. Control rate.
VC_INLINE vf asinv(vf x) {
    const vf x2 = x * x;
    const vf s = x * fma(x2, fma(x2, fma(x2, fma(x2, splat(35.f / 1152), splat(15.f / 336)), splat(3.f / 40)), splat(1.f / 6)), splat(1.f));
    return sel(x < splat(0.5f), s, splat(1.5707963f) - acosv(x));
}
// -ln(1 - u) for 0 <= u < 1: its series under 0.25 (1e-7 relative), log2 above.
VC_INLINE vf nlog1m(vf u) {
    vf p = splat(1.f / 9);
    for (int k = 8; k >= 1; --k) p = fma(p, u, splat(1.f / float(k)));
    return sel(u < splat(0.25f), u * p, log2v(splat(1.f) - u) * splat(-0.69314718f));
}
// 1 - e^-x for x >= 0: its series under 0.25, exp2 above.
VC_INLINE vf omexp(vf x) {
    vf p = splat(1.f);
    for (int k = 7; k >= 2; --k) p = splat(1.f) - x * splat(1.f / float(k)) * p;
    return sel(x < splat(0.25f), x * p, splat(1.f) - exp2v(x * splat(-1.4426950f)));
}
// sinh(x) and sin(x) for small x >= 0 (series), asinh(x) (series under 0.5, log above)
VC_INLINE vf sinhv(vf x) { const vf x2 = x * x; return x * fma(x2, fma(x2, fma(x2, splat(1.f / 5040), splat(1.f / 120)), splat(1.f / 6)), splat(1.f)); }
VC_INLINE vf sinv(vf x) { return cosv(splat(1.5707963f) - x); }
VC_INLINE vf asinhv(vf x) {
    const vf x2 = x * x;
    const vf s = x * fma(x2, fma(x2, fma(x2, splat(-5.f / 112), splat(3.f / 40)), splat(-1.f / 6)), splat(1.f));
    return sel(x < splat(0.5f), s, log2v(x + vsqrt(x2 + splat(1.f))) * splat(0.69314718f));
}
// A section's F and q (at 44.1 kHz) -> the F and q at the prepared rate with the same poles in seconds (z' = z^a, a = 44100 / rate),
// written in small quantities so that low cutoffs keep their precision: r = sqrt(1 - qF) the poles' radius, 1 - r, and
// s2 = (F^2 - (1 - r)^2) / 4r = sin^2(theta / 2) of the pole angle (negative: real poles, -sinh^2).
VC_NOINLINE void matchPoles(vf& F, vf& q, float a) {
    const vf one = splat(1.f), A = splat(a);
    const vf u = vmin(q * F, splat(0.999f)), r = vsqrt(one - u), om = u / (one + r);
    const vf s2 = vmin((F * F - om * om) / (splat(4.f) * r), one);
    const vf sig = splat(0.5f) * nlog1m(u) * A;  // the poles' decay a sample at the new rate
    const vm cplx = splat(0.f) < s2;
    const vf h = A * sel(cplx, asinv(vsqrt(vmax(s2, splat(0.f)))), asinhv(vsqrt(vmax(splat(0.f) - s2, splat(0.f)))));
    const vf sh = sel(cplx, sinv(vmin(h, splat(1.5707963f))), sinhv(h)), s2n = sh * sh;
    const vf omn = omexp(sig), rn = one - omn;
    const vf F2 = vmax(fma(omn, omn, sel(cplx, splat(4.f), splat(-4.f)) * rn * s2n), splat(1e-12f));
    F = vsqrt(F2);
    q = omn * (one + rn) / F;
}
// The two table levels and their crossfade for log2(increment) lg: u = tabU - 4 lg (u = 4 log2(F / f0));
// level floor(u) + 1 weighs u - floor(u). The weight ramps over the step unless the pair changed.
VC_INLINE void level(const Lane& l, int A, int B, int Wt, int DW, vf lg, float tabU, float stride, vm fresh, vf rn) {
    const vf u = vmax(vmin(fma(lg, splat(-4.f), splat(tabU)), splat(float(kLevels - 1))), splat(0.f));
    const vf m = vmin(vfloor(u), splat(float(kLevels - 2))), w = vmin(u - m, splat(1.f));
    const vf ob = m * splat(stride), d = ob - l(B);
    const vm keep = d * d < splat(0.25f);
    const vf start = sel(fresh, w, sel(keep, l(Wt), w));
    l.set(A, ob + splat(stride)); l.set(B, ob); l.set(Wt, start); l.set(DW, (w - start) * rn);
}

// An envelope's coefficient over a control step, 2^x for x <= 0: exp2s's polynomial is 2e-4 off near x = 0, which made
// every envelope segment about 0.3 per second fast (long times far too short); a series in double for small |x|.
inline float stepCoef(float x) {
    if (x < -0.5f) return exp2s(x);
    const double y = double(x) * 0.69314718055994531;
    return float(1 + y * (1 + y / 2 * (1 + y / 3 * (1 + y / 4 * (1 + y / 5 * (1 + y / 6 * (1 + y / 7)))))));
}

// uniform in [-1, 1) from a voice's xorshift state
VC_INLINE float unitRand(uint32_t& r) { r ^= r << 13; r ^= r >> 17; r ^= r << 5; return float(r >> 8) * (2.f / 16777216.f) - 1.f; }

// ---- LFOs (control rate) ------------------------------------------------------------------------
// One LFO of a lane advanced over the step: its value at the step's end (-1..1); m: its delay and fade-in level.
VC_INLINE vf lfoStep(const Lane& l, const Lfo& o, float rate, int n, int LP, int LR, vf t, vf& m) {
    const vf one = splat(1.f);
    vf ph = l(LP) + splat(float(n) * rate);
    const vm wrapped = ph >= one;
    ph = ph - vfloor(ph);
    l.set(LP, ph);
    if (o.wave == 4) {  // a new uniform value each cycle
        alignas(16) float w[W]; store(w, and0(wrapped, one));
        for (int i = 0; i < W; ++i) if (w[i] != 0.f) l.p->f[LR][l.o + i] = unitRand(l.p->rng[l.o + i]);
    }
    vf v;
    const vf tri = one - splat(4.f) * vabs(ph + splat(0.25f) - vfloor(ph + splat(0.25f)) - splat(0.5f));
    switch (o.wave) {
    case 0: v = ph + ph - and0(ph >= splat(0.5f), splat(2.f)); break;
    case 1: v = sel(ph < splat(0.5f), one, splat(-1.f)); break;
    case 2: v = tri; break;
    case 3: { const vf x2 = tri * tri;  // sin(pi/2 x) on the triangle: odd polynomial, 2e-6
              v = tri * fma(x2, fma(x2, fma(x2, splat(-4.6817e-3f), splat(7.96926e-2f)), splat(-0.645964f)), splat(1.5707963f)); break; }
    default: v = l(LR); break;
    }
    const vf u = vmin(vmax((t - splat(o.delay)) * splat(o.fadeRate), splat(0.f)), one), r = one - u;
    m = one - r * r;
    return v;
}

// ---- a filter's control step ------------------------------------------------------------------------------------------
// The cutoff as the log of the reference's frequency fc (semitones re 1 Hz: the patch's by the cutoff law, with the boxes; the EG,
// key follow, velocity and the LFO add semitones), stopped at 22050 Hz; the reference's coefficients there (laws.cpp:
// Ft = 2 sin(pi fc / 44100), the damping q = 2^(1 - r / 32) of the resonance r, F = Ft (1 - min(q, 1) Ft / 4), q at most 3 - 2F,
// the one-pole's c = 1 - e^(-2 pi fc / 44100)), mapped to the prepared rate, ramped over the step. Returns the filter's output
// gain (the resonance's pass-band gain, the high-pass sections' gain), which the amplitude applies.
VC_INLINE vf filterControlBody(const Lane& l, const Sound& s, const Ctl& c, int f, vf eg, vf lfo, vm fresh, vf rn) {
    const int S = f ? H1 : L1, type = s.flt[f].type;
    const FilterKind k = kKinds[type];
    const LawTables& t = lawTables();
    const vf one = splat(1.f);
    const vf semi = vmin(fma(eg, splat(c.feg[f]) * l(f ? VFEG2 : VFEG), splat(c.cut[f])) + l(f ? DCUT2 : DCUT) + lfo, splat(kTopSemi));
    const vf fcOverSr = exp2v(semi * splat(1.f / 12)) * splat(1.f / 44100);  // fc / 44100, at most 0.5
    const vf x = fcOverSr * splat(3.14159265f);  // pi fc / 44100, at most pi / 2
    const vf Ft = vmin(splat(2.f) * cosv(splat(1.5707963f) - x), splat(1.9999f));
    const vf r = vmax(vmin(splat(c.res[f]) + l(f ? VRES2 : VRES), splat(255.f)), splat(0.f));
    vf q = exp2v(one - r * splat(1.f / 32));
    // F = Ft (1 - min(q, 1) Ft / 4): stable (F^2 + 2qF <= 4 - q^2 < 4) for all q > 0 and Ft < 2.
    // The damping ceiling 3 - 2F applies only where q > 1 (r < 32), where F <= 1 so 3 - 2F >= 1.
    vf F = Ft * (one - vmin(q, one) * Ft * splat(0.25f));
    q = vmin(q, vmax(one, splat(3.f) - F - F));
    const vf kz = vmax(fcOverSr - splat(0.5f) * q * q, splat(0.f));  // resonant low-pass zero (1 - k) lp[n] + k lp[n - 1]
    vf qb = one, Fb = Ft * (one - Ft * splat(0.25f));  // the second section: its own F at its q of 1 (F1: LPF24 at 600-1023)
    const float a = s.rateRatio;
    if (a != 1.f) {
        if (k.a == SLow || k.a == SHigh || k.a == SBand) { matchPoles(F, q, a); if (k.a == SBand) { F = vmin(F, splat(1.98f)); q = vmin(q, (splat(3.98f) - F * F) / (splat(2.f) * vmax(F, splat(1e-6f)))); } }
        if (k.b == SLow || k.b == SHigh || k.b == SBand) { matchPoles(Fb, qb, a); if (k.b == SBand) { Fb = vmin(Fb, splat(1.98f)); qb = vmin(qb, (splat(3.98f) - Fb * Fb) / (splat(2.f) * vmax(Fb, splat(1e-6f)))); } }
    }
    const vf w = x * splat(2.f * a);  // the one-pole's pole e^-w at the prepared rate
    if (k.a == OLow || k.a == OHigh) q = omexp(w);
    if (k.b == OLow || k.b == OHigh) qb = omexp(w);
    l.ramp(S + 4, S + 5, F, fresh, rn); l.ramp(S + 6, S + 7, q, fresh, rn); l.ramp(S + 8, S + 9, qb, fresh, rn); l.ramp(S + 10, S + 11, Fb, fresh, rn);
    if (k.a == SLow || k.a == SHigh) l.ramp(S + 12, S + 13, kz, fresh, rn);
    vf g = one;
    if (k.a == SLow || k.a == SHigh || k.a == SBand) { const vf ri = vmin(vfloor(r), splat(254.f)); vf g0, g1; gather2(t.resGain, ri, g0, g1); g = fma(r - ri, g1 - g0, g0); }
    if (type >= 5 && type <= 8) {  // the high-pass's gain by the log of fc (laws.cpp: a semitone apart from 1 Hz)
        const vf u = vmax(vmin(semi, splat(float(kHpN - 2))), splat(0.f)), ui = vfloor(u);
        vf h0, h1; gather2(t.hpGain[type - 5], ui, h0, h1);
        g = g * fma(u - ui, h1 - h0, h0);
        if (k.a == SHigh) {  // resonant HPF section A fades its cutoff-dependent attenuation from hpGain[2] (r<=16) to 1 (r>=112)
            const vf ri = vmin(vfloor(r), splat(254.f));
            vf w0, w1, g0, g1; gather2(t.hpResW, ri, w0, w1); gather2(t.hpGain[2], ui, g0, g1);
            const vf w = fma(r - ri, w1 - w0, w0), g12 = fma(u - ui, g1 - g0, g0);
            g = g * fma(w, g12 - one, one) / g12;
        }
    } else if (type >= 9) {  // BPF12 (9) / BPF6 (10): section A fades from bpGain(fc) at r<=16 to 1 at r>=112; section B holds r=32 gain
        const vf u = vmax(vmin(semi, splat(float(kHpN - 2))), splat(0.f)), ui = vfloor(u);
        const vf ri = vmin(vfloor(r), splat(254.f));
        vf w0, w1, b0, b1; gather2(t.hpResW, ri, w0, w1); gather2(t.bpGain, ui, b0, b1);
        const vf wr = fma(r - ri, w1 - w0, w0), gbp = fma(u - ui, b1 - b0, b0);
        g = g * fma(wr, gbp - one, one);
        if (type == 9) g = g * fma(splat(t.hpResW[32]), gbp - one, one);
    }
    return g;
}
VC_NOINLINE vf filterControl(const Lane& l, const Sound& s, const Ctl& c, int f, vf eg, vf lfo, vm fresh, vf rn) {
    return filterControlBody(l, s, c, f, eg, lfo, fresh, rn);
}

// ---- control step for one lane ------------------------------------------------------------------
// Hot: inlined into its kernel with the filters' control (the layout's hot kernels); else one call a lane a step, shared by the
// lane variants.
#if defined(__GNUC__) || defined(__clang__)
#define VC_UNLIKELY(x) __builtin_expect(!!(x), 0)
#else
#define VC_UNLIKELY(x) (x)
#endif
VC_NOINLINE void envStepTimeVel(const Lane& l, const Sound& s, const Ctl& c, int which) {
    const LawTables& t = lawTables();
    const Env& e = which == 0 ? s.amp : which == 1 ? s.feg : s.peg;
    const int LV = which == 0 ? AENV : which == 1 ? FENV : PENV;
    const int ST = which == 0 ? ASTG : which == 1 ? FSTG : PSTG;
    const int END = which == 0 ? AEND : which == 1 ? FEND : PEND;
    const int LOW = which == 0 ? ALOW : which == 1 ? FLOW : PLOW;
    const int VT = which == 0 ? VAMPT : which == 1 ? VFEGT : VPEGT;
    const int kD = which == 0 ? TAmpDecay : TFegDecay, kR = which == 0 ? TAmpRelease : TFegRelease;
    const int rawA = which == 0 ? c.rawAmpA : which == 1 ? c.rawFegA : s.rawPegA;
    const int rawD = which == 0 ? c.rawAmpD : which == 1 ? c.rawFegD : s.rawPegD;
    const int rawR = which == 0 ? c.rawAmpR : which == 1 ? c.rawFegR : s.rawPegR;
    const float k = -s.invSrLn2 * float(c.n), lowRatio = e.lrLow / e.lr;
    alignas(16) float ka[W], kd[W], kr[W], krl[W];
    for (int i = 0; i < W; ++i) {
        const int dt = int(l.p->f[VT][l.o + i]);
        const int a = rawA + dt, d = rawD + dt, r = rawR + dt;
        const int ac = a < 0 ? 0 : a > 255 ? 255 : a, dc = d < 0 ? 0 : d > 255 ? 255 : d, rc = r < 0 ? 0 : r > 255 ? 255 : r;
        ka[i] = stepCoef(k * t.invTau[TAttack][ac]);
        kd[i] = stepCoef(k * t.invTau[kD][dc]);
        const float lr = k * t.invTau[kR][rc];
        kr[i] = stepCoef(lr); krl[i] = stepCoef(lr * lowRatio);
    }
    envStepVV(l, LV, ST, END, LOW, load(ka), load(kd), load(kr), load(krl), e.sustain);
}
template <bool LP, bool HP, bool O3, bool Hot, bool Sy = false>  // Sy: the sync kernels' (the others compile without the sync terms)
VC_INLINE void controlBody(const Lane& l, const Sound& s, const Ctl& c) {
    const vm fresh = splat(0.5f) < l(FRESH);
    const vf rn = splat(c.rn);
    if (VC_UNLIKELY(c.timeVel & 1)) {
        envStepTimeVel(l, s, c, 0);
    } else if (c.ampAge) {
        alignas(16) float kr[W], krl[W];
        for (int i = 0; i < W; ++i) { const int a = l.p->age[l.o + i] & 15; kr[i] = c.krv[a]; krl[i] = c.krlv[a]; }
        envStepV(l, AENV, ASTG, AEND, ALOW, c.ka, c.kd, load(kr), load(krl), s.amp.sustain);
    } else {
        envStep(l, AENV, ASTG, AEND, ALOW, c.ka, c.kd, c.kr, c.krl, s.amp.sustain);
    }
    if constexpr (LP || HP) {
        if (VC_UNLIKELY(c.timeVel & 2)) {
            envStepTimeVel(l, s, c, 1);
        } else if (c.fegAge) {
            alignas(16) float fr[W], frl[W];
            for (int i = 0; i < W; ++i) { const int a = l.p->age[l.o + i] & 15; fr[i] = c.frv[a]; frl[i] = c.frlv[a]; }
            envStepV(l, FENV, FSTG, FEND, FLOW, c.fa, c.fd, load(fr), load(frl), s.feg.sustain);
        } else {
            envStep(l, FENV, FSTG, FEND, FLOW, c.fa, c.fd, c.fr, c.frl, s.feg.sustain);
        }
    }
    // pitch: key (with the sound's offsets) + drift + the channel's bend
    alignas(16) float bend[W];
    for (int i = 0; i < W; ++i) bend[i] = c.bend[l.p->channel[l.o + i] & 15];
    alignas(16) float udet[W], ul[W], ur[W];  // each voice's unison copy: its detune and its place in the spread (one voice: 0, 1, 1)
    for (int i = 0; i < W; ++i) { const int u = int(l.p->f[UC][l.o + i]) & 3; udet[i] = c.uniDet[u]; ul[i] = c.uniL[u]; ur[i] = c.uniR[u]; }
    vf semis = l(KEY) + load(bend) + load(udet);
    if (s.porta) {  // the glide's offset toward 0, linearly
        const vf rate = s.portaTimeMode & 1 ? l(GRATE) : splat(c.portaRate);  // a box on the time moves a glide under way (va-round7 A2)
        const vf g = l(GOFF), a = vmax(vabs(g) - rate * splat(float(c.n)), splat(0.f));
        const vf ng = sel(g < splat(0.f), splat(0.f) - a, a);
        l.set(GOFF, ng);
        semis = semis + ng;
    }
    vf lp1 = splat(0.f), lp2 = splat(0.f), lp3 = splat(0.f), lcut0 = splat(0.f), lcut1 = splat(0.f), lamp = splat(0.f), olfo[2] = {lp1, lp1};
    if (s.plan.lfo[0] | s.plan.lfo[1] | s.plan.lfo[2] | s.plan.oscLfo[0] | s.plan.oscLfo[1] | (Sy && s.plan.modLfo)) {
        const vf t = l(LT) + splat(float(c.n));
        l.set(LT, t);
        vf m;
        if (s.plan.lfo[0]) {
            vf v = lfoStep(l, s.lfo[0], c.lfoRate[0], c.n, LP0, LR0, t, m);  // m is the call's output: read only after it (argument order is unspecified)
            v = v * m;
            lp1 = v * splat(c.lfoPitch[0]); lp2 = v * splat(c.lfoPitch[1]); lp3 = v * splat(c.lfoPitch[2]);
        }
        for (int o = 0; o < 2; ++o)
            if (s.plan.oscLfo[o]) {
                vf v = lfoStep(l, s.oscLfo[o], c.lfoRate[3 + o], c.n, LO1 + o, LOR1 + o, t, m);
                olfo[o] = v * m;
            }
        if constexpr (Sy) {
            if (s.plan.modLfo) {
                vf v = lfoStep(l, s.folder.lfo, s.folder.lfo.rate, c.n, MLP, MLR, t, m);
                l.set(MLV, v * m);
            }
        }
        if (s.plan.lfo[1]) {
            vf v = lfoStep(l, s.lfo[1], c.lfoRate[1], c.n, LP1, LR1, t, m);
            v = v * m;
            lcut0 = v * splat(c.lfoCut[0]); lcut1 = v * splat(c.lfoCut[1]);
        }
        // amplitude: dB = -depth (1 - value): the top is the level; delay and fade-in reuse the pitch LFO's laws (verified 2026-12-17)
        if (s.plan.lfo[2]) {
            vf v = lfoStep(l, s.lfo[2], c.lfoRate[2], c.n, LP2, LR2, t, m);
            if (s.lfo[2].wave == 0) v = splat(0.f) - v;  // falling sawtooth (1 - 2 ph)
            lamp = (v * splat(c.lfoAmp) - splat(c.lfoAmp < 0 ? -c.lfoAmp : c.lfoAmp)) * m;
        }
    }
    // drift: advance each oscillator's knot phase; a new uniform knot when it wraps (per lane, control rate)
    for (int i = 0; i < W; ++i) {
        const int v = l.o + i;
        float* f[3][3] = {{&l.p->f[DA1][v], &l.p->f[DB1][v], &l.p->f[DP1][v]}, {&l.p->f[DA2][v], &l.p->f[DB2][v], &l.p->f[DP2][v]},
                          {&l.p->f[DA3][v], &l.p->f[DB3][v], &l.p->f[DP3][v]}};
        for (int o = 0; o < (O3 ? 3 : 2); ++o) {
            float* const* d = f[o];
            *d[2] += float(c.n) * s.driftRate;
            if (*d[2] >= 1.f) { *d[2] -= 1.f; *d[0] = *d[1]; *d[1] = unitRand(l.p->rng[v]); }
        }
    }
    // oscillator EGs (sync, pulse width, wave shaper) and dynamic pulse width (LFO + EG + box)
    for (int o = 0; o < 3; ++o)
        if (s.plan.oscEg[o])
            envStep(l, OE1 + 4 * o, OS1 + 4 * o, OEND1 + 4 * o, OLOW1 + 4 * o, c.ok[o][0], c.ok[o][1], c.ok[o][2], c.ok[o][3], s.oscEg[o].sustain);
    for (int o = 0; o < 3; ++o)
        if (s.plan.osc[o] == Wave::Pulse && (o == 2 || s.plan.oscLfo[o] || s.plan.oscEg[o] || (Sy && (s.oscModVelMask & 8)))) {
            vf raw = splat(c.pwRaw[o]);
            if constexpr (Sy) { if (s.oscModVelMask & 8) raw = raw + l(VPW1 + o); }
            if (o < 2 && s.plan.oscLfo[o]) raw = fma(olfo[o], splat(c.pwDepth[o]), raw);
            if (s.plan.oscEg[o]) raw = fma(l(OE1 + 4 * o), splat(s.pwEg[o]), raw);
            const vf w = vmax(vmin(fma(raw, splat(0.98f / 256.f), splat(0.01f)), splat(0.99f)), splat(0.01f));
            l.ramp(PW1 + 2 * o, DPW1 + 2 * o, w, fresh, rn);
        }
    // modifier EG (wave folder)
    if constexpr (Sy) {
        if (s.plan.modEg) {
            envStep(l, ME, MS, MEND, MLOW, c.mk[0], c.mk[1], c.mk[2], c.mk[3], s.folder.eg.sustain);
            l.set(MVO, l(ME));
        }
    }
    // sync & wave shaper: compute sync pitch S (0-192) and wave shaper mix/drive (0-255)
    vf sl[3] = {};
    for (int o = 0; Sy && o < 3; ++o) {
        if (s.plan.sync[o]) {
            vf S = splat(c.sync[o]);
            if (s.oscModVelMask & 2) S = S + l(VSYNC1 + o);
            if (s.plan.oscEg[o]) S = fma(l(OE1 + 4 * o), splat(c.syncEg[o]), S);
            if (o < 2 && s.plan.oscLfo[o]) S = fma(olfo[o], splat(c.syncLfo[o]), S);
            sl[o] = vmax(vmin(S, splat(192.f)), splat(0.f));
        }
        if (s.plan.shaper[o]) {
            vf sh = splat(c.shaper[o]);
            if (s.oscModVelMask & 4) sh = sh + l(VSH1 + o);
            if (s.plan.oscEg[o]) sh = fma(l(OE1 + 4 * o), splat(s.shaperEg[o]), sh);
            if (o < 2 && s.plan.oscLfo[o]) sh = fma(olfo[o], splat(s.shaperLfo[o]), sh);
            sh = vmax(vmin(sh, splat(255.f)), splat(0.f));
            const vf m = sel(sh >= splat(254.5f), splat(1.f), sh * splat(1.f / 256.f));
            l.ramp(SHM1 + 2 * o, DSHM1 + 2 * o, m, fresh, rn);
            l.ramp(SHK1 + 2 * o, DSHK1 + 2 * o, m, fresh, rn);
        }
    }
    vf pe = splat(0.f);
    if (s.plan.pitchEg) {
        if (VC_UNLIKELY(c.timeVel & 4)) {
            envStepTimeVel(l, s, c, 2);
        } else {
            envStep(l, PENV, PSTG, PEND, PLOW, c.pk[0], c.pk[1], c.pk[2], c.pk[3], s.peg.sustain);
        }
        pe = l(PENV);
    }
    const vf amp = splat(s.driftAmp);
    const vf dt1 = fma(amp, fma(l(DB1) - l(DA1), l(DP1), l(DA1)), l(DS1)), dt2 = fma(amp, fma(l(DB2) - l(DA2), l(DP2), l(DA2)), l(DS2));
    vf p1 = semis + dt1 + lp1 + splat(c.freq[0]), p2 = semis + dt2 + lp2 + splat(c.freq[1]);
    if (s.plan.pitchEg) {
        if constexpr (Sy) {
            if (s.oscModVelMask & 1) {
                p1 = fma(pe * l(VPEG1), splat(s.pitchEg[0]), p1);
                p2 = fma(pe * l(VPEG2), splat(s.pitchEg[1]), p2);
            } else {
                p1 = fma(pe, splat(s.pitchEg[0]), p1); p2 = fma(pe, splat(s.pitchEg[1]), p2);
            }
        } else {
            p1 = fma(pe, splat(s.pitchEg[0]), p1); p2 = fma(pe, splat(s.pitchEg[1]), p2);
        }
    }
    const vf lg1 = fma(p1, splat(1.f / 12), splat(s.pitch[0]));
    const vf lg2 = fma(p2, splat(1.f / 12), splat(s.pitch[1]));
    const vf inc1 = vmin(exp2v(lg1), splat(0.45f)), inc2 = vmin(exp2v(lg2), splat(0.45f));
    l.ramp(INC1, DINC1, inc1, fresh, rn);
    l.ramp(INC2, DINC2, inc2, fresh, rn);
    auto slave = [&](int o, vf inc, vf lg) {  // a synced oscillator's ratio (ramped), window depth, and the slave's log2 increment
        if (!Sy || !s.plan.sync[o]) return lg;
        const vf one = splat(1.f), S = sl[o] * vmax(vmin(one - (lg - splat(s.syncLg0)) * splat(s.syncKey), one), splat(0.f));  // the key scale
        const vf x = vmin(S * splat(0.25f), one), y = one - x;  // the window's depth: the window's own curve over S 0-4
        l.set(SD1 + o, sel(x < splat(0.5f), splat(2.f) * x * x, fma(splat(-2.f) * y, y, one)));
        const vf oct = S * splat(s.syncOct);
        l.ramp(SR1 + 2 * o, DSR1 + 2 * o, vmin(exp2v(oct), splat(0.45f) / inc), fresh, rn);
        return lg + oct;
    };
    level(l, TA1, TB1, TW1, DTW1, slave(0, inc1, lg1), s.tabU, c.stride[0], fresh, rn);
    level(l, TA2, TB2, TW2, DTW2, slave(1, inc2, lg2), s.tabU, c.stride[1], fresh, rn);
    if constexpr (O3) {
        const vf dt3 = fma(amp, fma(l(DB3) - l(DA3), l(DP3), l(DA3)), l(DS3));
        vf p3 = semis + dt3 + lp3 + splat(c.freq[2]);
        if (s.plan.pitchEg) p3 = fma((Sy && (s.oscModVelMask & 1)) ? pe * l(VPEG3) : pe, splat(s.pitchEg[2]), p3);
        const vf lg3 = fma(p3, splat(1.f / 12), splat(s.pitch[2]));
        const vf inc3 = vmin(exp2v(lg3), splat(0.45f));
        l.ramp(INC3, DINC3, inc3, fresh, rn);
        level(l, TA3, TB3, TW3, DTW3, slave(2, inc3, lg3), s.tabU, c.stride[2], fresh, rn);
    }
    vf fg1 = splat(1.f), fg2 = splat(1.f);  // each filter's output gain (F1Sat runs between F1 and F2, seeing fg1 only)
    if constexpr (LP) fg1 = Hot ? filterControlBody(l, s, c, 0, l(FENV), lcut0, fresh, rn) : filterControl(l, s, c, 0, l(FENV), lcut0, fresh, rn);
    if constexpr (HP) fg2 = Hot ? filterControlBody(l, s, c, 1, l(FENV), lcut1, fresh, rn) : filterControl(l, s, c, 1, l(FENV), lcut1, fresh, rn);
    const vf fg = fg1 * fg2;
    // amplitude: EG x volume x fade x the sound's level and gain, equal-power pan
    vf fade = vmax(l(FADE) - l(DFADE) * splat(float(c.n)), splat(0.f));
    l.set(FADE, fade);
    vf lvl = splat(c.level);
    if (c.satVel) {
        const LawTables& t = lawTables();
        alignas(16) float sv1[W], sv2[W], sg[W];
        for (int i = 0; i < W; ++i) {
            int d1 = s.flt[0].type ? int(c.satDrive[0]) + int(l.p->f[VSAT1][l.o + i]) : 0;
            int d2 = s.flt[1].type ? int(c.satDrive[1]) + int(l.p->f[VSAT2][l.o + i]) : 0;
            d1 = d1 < 0 ? 0 : d1 >= kSatFiltDrives ? kSatFiltDrives - 1 : d1;
            d2 = d2 < 0 ? 0 : d2 >= kSatFiltDrives ? kSatFiltDrives - 1 : d2;
            float g1 = d1 > 0 ? t.satFiltGain[d1] : 1.f;
            float g2 = d2 > 0 ? t.satFiltGain[d2] : 1.f;
            sv1[i] = d1 > 0 ? t.satFiltIn[d1] : 0.f;
            sv2[i] = d2 > 0 ? t.satFiltIn[d2] * g1 * s.f1OutGain : 0.f;
            sg[i] = g1 * g2;
        }
        const vf vsg = load(sg);
        lvl = splat(s.levelBase * s.satAmpGain) * vsg;
        l.set(SAT1, load(sv1) * fg1);
        l.set(SAT2, load(sv2) * fg);
        if (c.satCa != 0.f) l.set(SATC, splat(s.satAmpIn) * vsg * l(AENV) * fg);
    } else if (c.sat) {  // saturator input scales on the buffer (filters' gain and amplitude EG come later)
        if (c.satF1 != 0.f) l.set(SAT1, splat(c.satF1) * fg1);
        if (c.satF2 != 0.f) l.set(SAT2, splat(c.satF2) * fg);
        if (c.satCa != 0.f) l.set(SATC, splat(c.satCa) * l(AENV) * fg);
    }
    vf g = l(AENV) * l(VOL) * l(VELG) * fade * lvl * splat(s.gain) * fg;
    if (s.plan.lfo[2]) g = g * exp2v(lamp);
    if (s.panMod) {
        alignas(16) float bl[W], br[W];
        const float* pf = c.panFar;
        for (int i = 0; i < W; ++i) {
            int st = int(l.p->f[PANM][l.o + i]) + c.panBox;
            st = st < -64 ? -64 : st > 64 ? 64 : st;
            const int a = st < 0 ? -st : st;
            bl[i] = st > 0 ? pf[a] : 1.f;
            br[i] = st < 0 ? pf[a] : 1.f;
        }
        l.ramp(GL, DGL, g * splat(s.panL) * load(bl) * load(ul), vm{}, rn);
        l.ramp(GR, DGR, g * splat(s.panR) * load(br) * load(ur), vm{}, rn);
    } else {
        l.ramp(GL, DGL, g * splat(s.panL * c.balL) * load(ul), vm{}, rn);  // a unison copy's level and place in the spread (1: one voice)
        l.ramp(GR, DGR, g * splat(s.panR * c.balR) * load(ur), vm{}, rn);
    }
    l.set(FRESH, splat(0.f));
}
template <bool LP, bool HP, bool O3, bool Sy = false>
VC_NOINLINE void control(const Lane& l, const Sound& s, const Ctl& c) { controlBody<LP, HP, O3, false, Sy>(l, s, c); }

// One filter saturator stage: s = z / sqrt(1 + z^2), y = (s + 0.25 s^2 - m) / gi with z = gi * x and 5 Hz DC removal.
VC_NOINLINE void saturateFilt(const Lane& l, int kSlot, int dcSlot, float kk, int n, vf* buf) {
    const vf k = splat(kk), one = splat(1.f), qtr = splat(0.25f);
    const vf gi = l(kSlot), inv = one / vmax(gi, splat(1e-30f));
    const vm active = splat(0.f) < gi;
    vf m = l(dcSlot);
    for (int i = 0; i < n; ++i) {
        const vf x = buf[i], z = gi * x;
        const vf s = z * vrsqrt(fma(z, z, one));
        const vf e = qtr * s * s;
        m = fma(k, e - m, m);
        buf[i] = sel(active, (s + (e - m)) * inv, x);
    }
    l.set(dcSlot, m);
}
// Post-filter saturators: filter 2's saturator (when active), then the amplitude saturator (after amp EG and filter out levels).
VC_NOINLINE void saturate(const Lane& l, const Ctl& c, float kk, int n, vf* buf) {
    const vf k = splat(kk), one = splat(1.f);
    if (c.satF2 != 0.f || c.satVel) saturateFilt(l, SAT2, SDC2, kk, n, buf);
    if (c.satCa != 0.f) {
        // Track DC in buffer units (sg = s / gi, q = alpha * s * sg) so fast AENV decay to 0 never divides m by a tiny gi.
        const vf gi = l(SATC), inv = one / vmax(gi, splat(1e-30f));
        const vf al = splat(0.116133f), lim = splat(5.333333f), nlim = splat(-5.333333f);
        vf m = l(SDCA);
        for (int i = 0; i < n; ++i) {
            const vf x = buf[i], z0 = gi * x;
            const vf z = vmin(vmax(z0, nlim), lim);
            const vf rs = vrsqrt(fma(z, z, one));
            const vf s = z * rs;
            const vf sg = sel(vabs(z0) < lim, x * rs, s * inv);
            const vf q = al * s * sg;
            m = fma(k, q - m, m);
            buf[i] = sg + (q - m);
        }
        l.set(SDCA, m);
    }
}

VC_INLINE void amp(const Lane& l, const vf* buf, int n, vf* accL, vf* accR) {
    vf gl = l(GL), dgl = l(DGL), gr = l(GR), dgr = l(DGR);
    for (int k = 0; k < n; ++k) {
        gl = gl + dgl; gr = gr + dgr;
        accL[k] = fma(buf[k], gl, accL[k]); accR[k] = fma(buf[k], gr, accR[k]);
    }
    l.set(GL, gl); l.set(GR, gr);
}

}  // namespace

struct Kernel { void (*run)(Pool&, const Sound&, const Ctl&, vf*, vf*, int interleave); };

namespace {
// The code layout, a build-time choice (CMake VA_KERNEL_LAYOUT; docs/cost.md): 0 every kernel calls the shared control step and
// filters (the smallest code), 1 the hot kernels (saw oscillators 1-2, optional oscillator 3, low-pass filter 1: the plans of most
// of the parts measured) inline them, their filters' usual types (filter 1 LPF24, filter 2 HPF24) included, 2 every kernel
// inlines everything (the largest code).
#ifndef VC_LAYOUT
#define VC_LAYOUT 0
#endif
template <int N, int T>
VC_INLINE void filterHot(int type, const Lane* l, int S, int n, vf (*buf)[kSub]) {
    if constexpr (VC_LAYOUT == 2) filterSwitch<N>(type, l, S, n, buf);
    else if (type == T) filterRun<N, kKinds[T].a, kKinds[T].b>(l, S, n, buf);
    else filterStage<N>(type, l, S, n, buf);
}
// The models (docs/models.md). A voice latches its model's oscillator high-pass coefficient (MHPK, 0 when off) and output
// polarity inversion (MINV, 0 or 1) at note-on. Per lane, once a step: a lane of Neutral voices only tests four floats and leaves buf as it is.
VC_INLINE bool anyModelHp(const Lane& l) { for (int i = 0; i < W; ++i) if (l.p->f[MHPK][l.o + i] != 0.f) return true; return false; }
VC_INLINE void modelIn(const Lane& l, int n, vf* buf) {
    if (!anyModelHp(l)) return;
    const vf k = l(MHPK);
    vf lp = l(HPL);
    for (int j = 0; j < n; ++j) { lp = fma(k, buf[j] - lp, lp); buf[j] = buf[j] - lp; }
    l.set(HPL, lp);
}
VC_INLINE bool anyModelInv(const Lane& l) { for (int i = 0; i < W; ++i) if (l.p->f[MINV][l.o + i] != 0.f) return true; return false; }
VC_INLINE void modelOut(const Lane& l, int n, vf* buf) {
    if (!anyModelInv(l)) return;
    const vf sg = splat(1.f) - splat(2.f) * l(MINV);
    for (int j = 0; j < n; ++j) buf[j] = buf[j] * sg;
}
template <Wave O1, Wave O2, Wave O3, bool LP, bool HP, bool X = false>  // X: the sync kernels (oscillatorsX, every oscillator at run time)
struct Plan {
    static constexpr bool kHot = !X && (VC_LAYOUT == 2 || (VC_LAYOUT == 1 && O1 == Wave::Saw && O2 != Wave::Pulse && LP));
    template <int N>
    static VC_INLINE void lanes(Pool& p, const Sound& s, const Ctl& c, int j, vf* aL, vf* aR) {
        Lane l[N]; vf buf[N][kSub];
        for (int m = 0; m < N; ++m) {
            l[m] = Lane{&p, (j + m) * W};
            if constexpr (kHot) controlBody<LP, HP, O3 != Wave::Off, true>(l[m], s, c);
            else control<LP, HP, X || O3 != Wave::Off, X>(l[m], s, c);
            if constexpr (X) oscillatorsX(l[m], s, c, c.n, buf[m]);
            else oscillators<O1, O2, O3>(l[m], c, c.n, buf[m]);
        }
        if constexpr (LP) {
            if constexpr (kHot) filterHot<N, 1>(s.flt[0].type, l, L1, c.n, buf); else filterStage<N>(s.flt[0].type, l, L1, c.n, buf);
            if (c.sat && (c.satF1 != 0.f || c.satVel)) for (int m = 0; m < N; ++m) saturateFilt(l[m], SAT1, SDC, s.satK, c.n, buf[m]);
        }
        if constexpr (HP) { if constexpr (kHot) filterHot<N, 5>(s.flt[1].type, l, H1, c.n, buf); else filterStage<N>(s.flt[1].type, l, H1, c.n, buf); }
        if constexpr (!X) for (int m = 0; m < N; ++m) modelIn(l[m], c.n, buf[m]);
        if constexpr (X) if (s.plan.noise && s.noiseSel) for (int m = 0; m < N; ++m) noiseRun(l[m], c, c.n, buf[m]);  // to the amplifier
        if (c.sat) for (int m = 0; m < N; ++m) saturate(l[m], c, s.satK, c.n, buf[m]);
        for (int m = 0; m < N; ++m) { modelOut(l[m], c.n, buf[m]); amp(l[m], buf[m], c.n, aL, aR); }
    }
    static void run(Pool& p, const Sound& s, const Ctl& c, vf* aL, vf* aR, int interleave) {
        const int lanes_ = int(p.n + W - 1) / W;
        int j = 0;
        if (interleave == 2) for (; j + 2 <= lanes_; j += 2) lanes<2>(p, s, c, j, aL, aR);
        for (; j < lanes_; ++j) lanes<1>(p, s, c, j, aL, aR);
    }
};

template <Wave O1, Wave O2, Wave O3, bool LP, bool HP> constexpr Kernel kK{&Plan<O1, O2, O3, LP, HP>::run};
#define VC_F(O1, O2, O3) &kK<O1, O2, O3, false, false>, &kK<O1, O2, O3, false, true>, &kK<O1, O2, O3, true, false>, &kK<O1, O2, O3, true, true>
#define VC_3(O1, O2) VC_F(O1, O2, Wave::Off), VC_F(O1, O2, Wave::Saw), VC_F(O1, O2, Wave::Pulse)
#define VC_O(O1) VC_3(O1, Wave::Off), VC_3(O1, Wave::Saw), VC_3(O1, Wave::Pulse)
const Kernel* const kKernels[108] = {VC_O(Wave::Off), VC_O(Wave::Saw), VC_O(Wave::Pulse)};
template <bool LP, bool HP> constexpr Kernel kKX{&Plan<Wave::Saw, Wave::Saw, Wave::Saw, LP, HP, true>::run};
const Kernel* const kKernelsX[4] = {&kKX<false, false>, &kKX<false, true>, &kKX<true, false>, &kKX<true, true>};
// A table read for every wave (a square of width 0.5 has its own tables); two reads for any other pulse (describe()).
const Kernel* kernelFor(const Sound& s) {
    if (s.plan.sync[0] || s.plan.sync[1] || s.plan.sync[2] || s.plan.shaper[0] || s.plan.shaper[1] || s.plan.shaper[2] || s.plan.mod3 || s.plan.noise || s.plan.folder || s.plan.waveBox || s.oscModVelMask) return kKernelsX[(s.plan.filter[0] != 0) * 2 + (s.plan.filter[1] != 0)];
    return kKernels[((int(s.plan.osc[0]) * 3 + int(s.plan.osc[1])) * 3 + int(s.plan.osc[2])) * 4 + (s.plan.filter[0] != 0) * 2 + (s.plan.filter[1] != 0)];
}

struct FtzScope {  // flush denormals to zero while rendering (speed only: no result relies on denormals)
#if defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
    uint64_t old;
    FtzScope() { __asm__ volatile("mrs %0, fpcr" : "=r"(old)); __asm__ volatile("msr fpcr, %0" ::"r"(old | (1ull << 24))); }
    ~FtzScope() { __asm__ volatile("msr fpcr, %0" ::"r"(old)); }
#elif VC_SSE2
    unsigned old;
    FtzScope() { old = _mm_getcsr(); _mm_setcsr(old | 0x8040); }
    ~FtzScope() { _mm_setcsr(old); }
#endif
};

// The quiet end (docs/design.md): each released note's QEND, the amplitude envelope level at which a bound of its output, its
// oscillators at full scale, is at -96 dBFS. The bound takes every gain on the way out as it stands now (the boxes, the host's
// values and the note's volume; a change marks the sound for this again), the oscillator levels 1-2 at their top (a box or the
// host may take them there) and the filters' resonant peaks at the highest cutoff the voice can still reach (its filter EG only
// falls in the release). The note ends as a whole: the sum over its voices. Once per render call after a change, never per step.
VC_INLINE float lane0(vf x) { alignas(16) float r[W]; store(r, x); return r[0]; }
void quietEnds(Pool& p, const Sound& s, const Ctl& c) {
    if (s.kboxes || s.partLfo.slots) { for (uint32_t i = 0; i < p.n; ++i) p.f[QEND][i] = 0.f; return; }  // poly pressure or part LFO may raise cutoff/level during release
    const LawTables& t = lawTables();
    float osc = 0;  // the oscillators' loudest sum: a pulse is two table reads
    for (int o = 0; o < 3; ++o)
        if (s.plan.osc[o] != Wave::Off) osc += t.oscLevel[511] * (s.plan.osc[o] == Wave::Pulse ? 2.f : 1.f) * kTabPeak;
    if (s.plan.ring[0] || s.plan.ring[1]) osc *= kTabPeak / kSinePeak;  // a ring's factor 1 - r + r m is at most the modulator's peak over the sine's
    if (s.plan.noise) osc += c.noiseAmp * (c.noiseLow > c.noiseHigh ? c.noiseLow : c.noiseHigh);  // the white source within +-1, the shelf's larger gain
    if (s.plan.sync[0] || s.plan.sync[1] || s.plan.sync[2] || s.plan.shaper[0] || s.plan.shaper[1] || s.plan.shaper[2] || s.plan.mod3 || s.plan.noise || s.plan.folder || s.plan.waveBox || s.oscModVelMask || s.modelHpK > 0.f) osc *= 2;  // the sync kernels' high-pass: y - its mean, at most twice the peak
    if (s.plan.folder && osc < kSinePeak * 16.f) osc = kSinePeak * 16.f;
    float hp[2] = {1, 1};  // a high-pass's output gain at its loudest cutoff
    for (int f = 0; f < 2; ++f)
        if (s.flt[f].type >= 5 && s.flt[f].type <= 8) {
            hp[f] = 0;
            const bool sh = kKinds[s.flt[f].type].a == SHigh;
            for (int i = 0; i < kHpN; ++i) {
                const float g = sh ? t.hpGain[s.flt[f].type - 5][i] / t.hpGain[2][i] : t.hpGain[s.flt[f].type - 5][i];
                if (g > hp[f]) hp[f] = g;
            }
        }
    // a section's resonant peak at damping q: 1 / (q sqrt(1 - q^2 / 4)) under q = sqrt 2, else 1 (no peak); no damping: no bound
    auto peak = [](float q) { return q >= 1.4142135f ? 1.f : q < 1e-4f ? 1e30f : 1.f / (q * lane0(vsqrt(splat(1.f - q * q * 0.25f)))); };
    float k[kMaxVoices];
    for (uint32_t i = 0; i < p.n; ++i) {
        if (p.f[ASTG][i] < kStageRelease) continue;
        float x = osc, fg = 1;  // the filters' output (before their gains) and their gains
        for (int f = 0; f < 2; ++f) {
            const int type = s.flt[f].type;
            if (!type) continue;
            const FilterKind kind = kKinds[type];
            float r = c.res[f] + p.f[f ? VRES2 : VRES][i];
            r = r < 0.f ? 0.f : r > 255.f ? 255.f : r;
            const float eg = c.feg[f] * p.f[f ? VFEG2 : VFEG][i] * p.f[FENV][i];
            const float lc = s.plan.lfo[1] ? (c.lfoCut[f] < 0.f ? -c.lfoCut[f] : c.lfoCut[f]) : 0.f;
            float semi = c.cut[f] + (eg > 0.f ? eg : 0.f) + p.f[f ? DCUT2 : DCUT][i] + lc;
            semi = semi < kTopSemi ? semi : kTopSemi;
            const float ft0 = 2.f * lane0(cosv(splat(1.5707963f - lane0(exp2v(splat(semi * (1.f / 12)))) * (3.14159265f / 44100))));
            const float ft = ft0 < 1.9999f ? ft0 : 1.9999f;
            const float q = exp2s(1.f - r * (1.f / 32)), qa = q < 1.f ? q : 1.f;
            const float F = ft * (1.f - qa * ft * 0.25f);
            const float qm = 3.f - F - F > 1.f ? 3.f - F - F : 1.f;  // the damping's ceiling applies only where q > 1 (filterControlBody)
            if (kind.a == SLow || kind.a == SHigh || kind.a == SBand) {
                x *= peak(q < qm ? q : qm);
                const float ri = float(int(r < 254.f ? r : 254.f));
                fg *= t.resGain[int(ri)] + (r - ri) * (t.resGain[int(ri) + 1] - t.resGain[int(ri)]);
            }
            if (kind.b == SLow || kind.b == SHigh || kind.b == SBand) x *= peak(1.f);
            fg *= hp[f];
        }
        if (c.satVel) {
            if (s.flt[0].type) x *= 1.25f * t.satFiltGain[kSatFiltDrives - 1];
            if (s.flt[1].type) x *= 1.25f * t.satFiltGain[kSatFiltDrives - 1];
            if (c.satCa != 0.f) x *= 1.12f;
        } else if (c.sat) {  // filter saturator: |s + 0.25 s^2 - m| / |z| <= 1.25 for all z; amplitude saturator: at most x (1 + 2 |ca| e x)
            if (c.satF1 != 0.f) x *= 1.25f;
            if (c.satF2 != 0.f) x *= 1.25f;
            if (c.satCa != 0.f) x *= 1.12f;
        }
        const float pan = s.panL > s.panR ? s.panL : s.panR, uni = s.uniGain[0][0][int(p.f[UC][i]) & 3];  // the near side's level (spread 0: both)
        k[i] = p.f[VOL][i] * p.f[VELG][i] * c.level * s.gain * fg * pan * uni * x;
    }
    for (uint32_t i = 0; i < p.n; ++i) {
        if (p.f[ASTG][i] < kStageRelease) continue;
        float sum = 0;
        for (uint32_t j = 0; j < p.n; ++j) if (p.voice[j] == p.voice[i] && p.f[ASTG][j] >= kStageRelease) sum += k[j];
        p.f[QEND][i] = sum > 0.f ? 1.5848932e-5f / sum : 2.f;  // 10^(-96 / 20); no gain at all: it ends now
    }
}

void clearPos(Pool& p, uint32_t i) {
    for (int k = 0; k < NFIELDS; ++k) p.f[k][i] = 0.f;
    p.f[INC1][i] = p.f[INC2][i] = p.f[INC3][i] = 0.01f;
    p.f[ASTG][i] = p.f[FSTG][i] = p.f[PSTG][i] = 2.f; p.f[VOL][i] = p.f[VELG][i] = p.f[VO1][i] = p.f[VO2][i] = p.f[VO3][i] = p.f[FADE][i] = 1.f; p.f[FRESH][i] = 1.f; p.f[VFEG][i] = p.f[VFEG2][i] = 1.f;
    p.voice[i] = 0xff; p.channel[i] = 0; p.midiKey[i] = 0; p.age[i] = 0; p.kpres[i] = 0.f; p.rng[i] = 1; p.nrng[i] = 1;
}
}  // namespace

Core::Core() {
    (void)bandTables();  // built once per process, here on the caller's thread, never in render
    (void)lawTables();
    for (auto& p : panel_) p[3] = 1024;  // foot controller 2 rests at the top
    reset();
}

void Core::prepare(double sr) {
    sr_ = sr > 0 ? sr : 48000;
    reset();
    for (auto& s : sound_) s.loaded = false;
}

void Core::compile(Sound& s, const Patch& q, const ModelParams& model) const {
    s = Sound{};
    applyLaws(s, q, sr_, model);
    s.kernel = kernelFor(s);
    s.loaded = true;
}

void Core::setModel(uint32_t i, float hpK, bool invert) {
    if (i < kMaxSounds) {
        sound_[i].modelHpK = hpK;
        sound_[i].modelInvert = invert ? 1.f : 0.f;
    }
}

void Core::install(uint32_t i, const Sound& in) {
    if (i >= kMaxSounds) return;
    Sound& s = sound_[i];
    const float gain = s.gain, l = s.panL, r = s.panR;
    s = in;
    s.gain = gain; s.panL = l; s.panR = r;
    for (int k = 0; k < 8; ++k) knob_[i][k] = s.knob[k];
    for (int d = 0; d < kDests; ++d) dest_[i][d] = s.stored[d];
    mono_[i] = s.mono;
    bool m = false;
    for (float x : mod_[i]) m |= x != 0.f;
    live_[i] = m;
    requiet_[i] = true;
    rng_[i] = kSeed;  // a loaded sound draws as a fresh instance's does, whatever it played before
    ageIdx_[i] = 0;
    altPan_[i] = 1;
    plfoPhase_[i] = s.partLfo.phase0;
    plfoTime_[i] = 0.f;
    if (npending_) {
        for (auto& pe : pending_) if (pe.active && pe.sound == i) { pe.active = false; --npending_; }
    }
}

// A 7-bit controller value v (0..127) as a box source (va-round5 C1: the mod wheel through a cutoff box lands on the static cutoff of
// this map at 11 values within 1e-5 of F, where round(v x 1023 / 127) misses by 0.4-1.9 %): 8 v up to 64, then 512 + (v - 64) 512 / 63.
static float sevenBit(float x) {
    const int v = int((x < 0 ? 0.f : x > 1 ? 1.f : x) * 127.f + 0.5f);
    return v <= 64 ? float(8 * v) : 512.f + float(v - 64) * (512.f / 63);
}

void Core::setPanel(uint32_t i, int source, float x) {
    const int k = source == 6 ? 0 : source == 16 ? 1 : source == 17 ? 2 : source == 4 ? 3 : source == 5 ? 4 : -1;
    if (i < kMaxSounds && k >= 0) panel_[i][k] = sevenBit(x), requiet_[i] = true;
}

void Core::setDestination(uint32_t i, int d, int v) {
    if (i >= kMaxSounds || d < 0 || d >= kDests) return;
    if (d == DCutoff) v += sound_[i].cutOffset;
    if (d == DFegDepth || d == DFegDepth2) v -= 256;
    dest_[i][d] = int16_t(v < kDestDefs[d].lo ? kDestDefs[d].lo : v > kDestDefs[d].hi ? kDestDefs[d].hi : v);
    live_[i] = requiet_[i] = true;
}

void Core::modulateDestination(uint32_t i, int d, float steps) {
    if (i >= kMaxSounds || d < 0 || d >= kDests || !(steps == steps)) return;  // NaN ignored
    const float o = steps * 8192.f / float(kDestDefs[d].span);
    mod_[i][d] = o < -16384.f ? -16384.f : o > 16384.f ? 16384.f : o;
    live_[i] = requiet_[i] = true;
}

void Core::setKnob(uint32_t i, int k, float x) {
    if (i < kMaxSounds && k >= 0 && k < 8) knob_[i][k] = x < 0 ? 0.f : x > 1 ? 1.f : x, requiet_[i] = true;
}

void Core::setGain(uint32_t i, float gain, float pan) {
    if (i >= kMaxSounds) return;
    // equal power without libm: a quarter sine by its odd polynomial on [0, pi/2]
    auto qsin = [](float x) { const float x2 = x * x; return x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72)))); };
    const float a = (pan < -1 ? -1 : pan > 1 ? 1 : pan) * 0.78539816f + 0.78539816f;
    sound_[i].gain = gain; sound_[i].panL = qsin(1.5707963f - a); sound_[i].panR = qsin(a);
    requiet_[i] = true;
}

float Core::pitchNow_(uint32_t si) const {
    const int u = lastVoice_[si];
    if (u >= 0 && slot_[u].sound == int(si) && !slot_[u].parked) {
        const Pool& p = pool_[si]; const uint32_t i = slot_[u].pos;
        return p.f[KEY][i] + p.f[GOFF][i];
    }
    return lastKey_[si];
}

void Core::glide_(uint32_t si, uint32_t i, float from) {
    Pool& p = pool_[si]; const Sound& s = sound_[si];
    float off = from - p.f[KEY][i];
    if (s.portaTimeMode >= 2) off = off < -12.f ? -12.f : off > 12.f ? 12.f : off;
    p.f[GOFF][i] = off;
    p.f[GRATE][i] = s.portaTimeMode & 1 ? (off < 0 ? -off : off) * s.portaRate / 12.f : s.portaRate;
}

void Core::retrigger_(uint32_t si, uint32_t i) {
    Pool& p = pool_[si]; const Sound& s = sound_[si];
    p.f[ASTG][i] = p.f[FSTG][i] = kStageAttack;  // from the level they are at
    if (s.plan.pitchEg) p.f[PSTG][i] = kStageAttack;
    for (int o = 0; o < 3; ++o) if (s.plan.oscEg[o]) p.f[OS1 + 4 * o][i] = kStageAttack;
    if (s.plan.modEg) p.f[MS][i] = kStageAttack;
    if (s.plan.modLfo && s.folder.lfo.reset) p.f[MLP][i] = s.folder.lfo.phase0;
    for (int k = 0; k < 3; ++k) if (s.plan.lfo[k] && s.lfo[k].reset) p.f[LP0 + k][i] = s.lfo[k].phase0;
    for (int k = 0; k < 2; ++k) if (s.plan.oscLfo[k] && s.oscLfo[k].reset) p.f[LO1 + k][i] = s.oscLfo[k].phase0;
    if (s.oscReset & 1) { p.f[PH1][i] = p.f[PH2][i] = p.f[PH3][i] = 0.f; p.f[PS1][i] = p.f[PS2][i] = p.f[PS3][i] = 0.f; }
}

void Core::park_(uint32_t si, uint32_t from, uint32_t to) {
    for (auto& x : slot_) if (x.parked && x.sound == int(si) && x.owner == from) x.owner = uint8_t(to);
    slot_[from].parked = true; slot_[from].owner = uint8_t(to);
}

void Core::unhold_(uint32_t si, uint32_t v) {
    uint8_t& n = nheld_[si];
    for (uint32_t k = 0; k < n; ++k)
        if (held_[si][k].voice == v) { for (uint32_t j = k + 1; j < n; ++j) held_[si][j - 1] = held_[si][j]; --n; return; }
}

static double noteLengthQuarters(int raw) {
    static constexpr double kQ[17] = {0.25, 1.0 / 3.0, 0.375, 0.5, 2.0 / 3.0, 0.75, 1.0, 4.0 / 3.0, 1.5, 2.0, 8.0 / 3.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0};
    return kQ[raw < 5 ? 0 : raw > 21 ? 16 : raw - 5];
}
static float partLfoEval(const Sound::PartLfo& pl, double phase, float t, uint32_t seed) {
    constexpr float kFloorDb = -26.0f;
    float env = 1.f;
    if (t < pl.delay) return 0.f;
    float u = t - pl.delay;
    if (u < pl.fadeIn) env = exp2s(kFloorDb * (1.f - u / pl.fadeIn) * (1.f / 6.0206f));
    else {
        u -= pl.fadeIn;
        if (pl.hold >= 0.f && u >= pl.hold) {
            u -= pl.hold;
            env = u < pl.fadeOut ? exp2s(kFloorDb * (u / pl.fadeOut) * (1.f / 6.0206f)) : 0.f;
        }
    }
    if (env == 0.f) return 0.f;
    const int64_t fl = int64_t(phase >= 0.0 ? phase : phase - 1.0);
    const float p = float(phase - double(fl));
    float w = 0.f;
    switch (pl.wave) {
    case 0: w = p < 0.25f ? 4.f * p : p < 0.75f ? 2.f - 4.f * p : 4.f * p - 4.f; break;
    case 1: w = p < 0.5f ? 2.f * p : 2.f - 2.f * p; break;
    case 2: w = p; break;
    case 3: w = -p; break;
    case 4: case 5: case 6: case 7: case 8: {
        static constexpr float kDuty[5] = {0.25f, 1.f / 3.f, 0.5f, 2.f / 3.f, 0.75f};
        w = p < kDuty[pl.wave - 4] ? 1.f : -1.f; break;
    }
    case 9: {
        const float tr = 2.f * (p < 0.25f ? 4.f * p : p < 0.75f ? 2.f - 4.f * p : 4.f * p - 4.f);
        w = tr < -1.f ? -1.f : tr > 1.f ? 1.f : tr; break;
    }
    case 10: case 11: {
        uint32_t h = uint32_t(fl) * 0x9e3779b1u ^ seed;
        h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12; h *= 0x297a2d39u; h ^= h >> 15;
        w = (pl.wave == 11 && (h & 1u)) ? 0.f : float(h >> 8) * (2.f / 16777216.f) - 1.f; break;
    }
    default: {
        const int n = pl.cycle > 0 ? int(pl.cycle) : 1;
        const float x = p * float(n);
        const int k = int(x) < n - 1 ? int(x) : n - 1;
        auto at = [&](int idx) { return pl.step[idx] >= 63 ? 1.f : float(pl.step[idx]) * (1.f / 64.f); };
        const float a = at(k), b = at((k + 1) % n);
        const bool ramp = pl.slope == 3 || (pl.slope == 1 && b > a) || (pl.slope == 2 && b < a);
        w = ramp ? a + (b - a) * (x - float(k)) : a; break;
    }
    }
    return env * w;
}
static float partLfoPanSteps(int depth) {
    static constexpr int8_t kKnot[8] = {0, 34, 51, 57, 61, 62, 63, 63};
    const int d = depth < 0 ? 0 : depth > 127 ? 127 : depth;
    const int k = d >> 4;
    return k >= 7 ? 63.f : float(kKnot[k]) + float(kKnot[k + 1] - kKnot[k]) * float(d & 15) * (1.f / 16.f);
}

static VC_NOINLINE void applyPartLfo(const Sound& s, Ctl& c, double& phase, float& time, uint32_t si, int n, double sr) {
    const LawTables& t = lawTables();
    const float w = partLfoEval(s.partLfo, phase, time, si * 2654435761u + 1u);
    phase += double(s.partLfo.rate) * double(n);
    time += float(n) * float(1.0 / sr);
    auto clampI = [](int x, int lo, int hi) { return x < lo ? lo : x > hi ? hi : x; };
    for (int j = 0; j < s.partLfo.slots; ++j) {
        const Sound::PartLfoSlot& sl = s.partLfo.slot[j];
        const float d = float(sl.depth) * w;
        switch (sl.dest) {
        case 79: {
            const int st = clampI(int(partLfoPanSteps(sl.depth) * w + (w >= 0 ? 0.5f : -0.5f)), -64, 64);
            c.panBox = st; c.balL = c.balR = 1.f;
            if (st) { const int a = st < 0 ? -st : st; (st > 0 ? c.balL : c.balR) = t.panFar[a]; }
            break;
        }
        case 80: {
            const int dl = int(d * (415.f / 128.f));
            for (int k = 0; k < 5; ++k) {
                const int u = clampI(int(c.rawLfoSpd[k]) + dl, 0, 415);
                const float r = t.lfoHz[u] * float(1.0 / sr); c.lfoRate[k] = r < kLfoMaxRate ? r : kLfoMaxRate;
            }
            break;
        }
        case 81: for (int o = 0; o < 2; ++o) if (sl.oscRatio[o] > 0.f) { const int u = clampI(int(c.fmRaw[o]) + int(d * 2.f * sl.oscRatio[o]), 0, 255); c.fm[o] = t.fmIdx[u]; } break;
        case 82: for (int o = 0; o < 2; ++o) if (sl.oscRatio[o] > 0.f) { const int u = clampI(int(c.rawRing[o]) + int(d * 2.f * sl.oscRatio[o]), 0, 255); c.ring[o] = t.ringMix[u]; } break;
        case 83: for (int o = 0; o < 3; ++o) if (s.plan.osc[o] != Wave::Off && sl.oscRatio[o] > 0.f) { const int u = clampI(int(c.rawOsc[o]) + int(d * 4.f * sl.oscRatio[o]), 0, 511); c.osc[o] = t.oscLevel[u]; } break;
        case 84: { const int u = clampI(int(c.rawNoiseTone) + int(d), 0, 127); c.noiseLow = t.noiseLow[u]; c.noiseHigh = t.noiseHigh[u]; c.noiseC = lane0(omexp(splat(float(6.283185307179586 / sr) * t.noiseCorner[u]))); break; }
        case 85: { const int u = clampI(int(c.rawNoise) + int(d * 4.f), 0, 511); c.noiseAmp = t.noiseLevel[u] * s.noiseGain; break; }
        case 87: for (int f = 0; f < 2; ++f) if (s.flt[f].type && sl.fltRatio[f] > 0.f) { const int u = clampI(int(c.rawCut[f]) + int(d * 8.f * sl.fltRatio[f]), 0, 1023); c.cut[f] = t.cutSemi[u]; } break;
        case 88: for (int f = 0; f < 2; ++f) if (s.flt[f].type && sl.fltRatio[f] > 0.f) { c.res[f] = float(clampI(int(c.rawRes[f]) + int(d * 2.f * sl.fltRatio[f]), 0, 255)); } break;
        default: break;
        }
    }
}

void Core::noteOn(uint32_t v, uint32_t si, int ch, int key, float vel) {
    if (v >= kMaxVoices || si >= kMaxSounds || !sound_[si].loaded) return;
    if (pending_[v].active) { pending_[v].active = false; --npending_; }
    const Sound& s = sound_[si];
    const uint32_t delay = s.delaySync ? uint32_t(noteLengthQuarters(s.delayNote) * (60.0 / tempo_) * sr_ + 0.5) : s.delayFrames;
    if (delay > 0) {
        kill(v);
        pending_[v] = {true, v, si, ch, key, vel, delay};
        ++npending_;
        ++changes_;
        return;
    }
    noteOn_(v, si, ch, key, vel);
}

void Core::noteOn_(uint32_t v, uint32_t si, int ch, int key, float vel) {
    ++changes_;
    if (v >= kMaxVoices || si >= kMaxSounds || !sound_[si].loaded) return;
    kill(v);
    Pool& p = pool_[si]; const Sound& s = sound_[si];
    if (s.boxes || live_[si]) {  // a box on mono/poly is read at the note-on (F: moved while two notes sound, both go on)
        float src[kSources]; int16_t raw[kDests];
        sources_(si, ch, src);
        boxRaw(s, src, knob_[si], raw, dest_[si], mod_[si]);
        const bool mono = raw[DMono] == 0;
        if (mono != mono_[si]) {
            // Switching mono <-> poly while keys are held takes effect on the next note-on (va-vkm-2026-12-16):
            // cut any sounding voices of this sound and clear the mono held-key stack so the new note starts cleanly.
            while (p.n > 0) free_(si, p.voice[0]);
            nheld_[si] = 0;
            mono_[si] = mono;
        }
    }
    const bool monoNow = mono_[si];
    const float k = float(key) + s.keyOffset;
    // The sound's note that takes the new one over: a mono sound's (if one sounds and is not fading), or with single key
    // assignment one already on this key. Its earlier note ends (a mono sound keeps it held, to come back to); every voice of it
    // (a unison note's copies) goes over to the new note together.
    int take = -1;
    for (uint32_t i = 0; i < p.n && take < 0; ++i)
        if (p.f[DFADE][i] == 0.f && (monoNow || (s.single && p.f[KEY][i] == k))) take = int(i);
    bool keyHeld = monoNow ? nheld_[si] > 0 : false;
    if (!monoNow) for (uint32_t i = 0; i < p.n; ++i) keyHeld |= p.f[ASTG][i] < kStageRelease && p.f[DFADE][i] == 0.f;
    if (s.partLfo.slots && (s.partLfo.reset == 1 || (s.partLfo.reset == 2 && !keyHeld))) {
        plfoPhase_[si] = s.partLfo.phase0;
        plfoTime_[si] = 0.f;
    }
    const float from = pitchNow_(si);
    const int vi = int(vel * 127.f + 0.5f) < 0 ? 0 : int(vel * 127.f + 0.5f) > 127 ? 127 : int(vel * 127.f + 0.5f);
    const int kc = key < 0 ? 0 : key > 127 ? 127 : key;
    // Per-note pan modulation (va-pan-mod-2026-12-16): alternate (flips every note-on, mono legato included),
    // key scaling (shifted key: k - 60 below 60, 0 at 60-61, ((k - 60) * 3 + 1) / 4 for 62-75, k - 64 from 76),
    // and random (uniform within +-depth/2 steps, drawn only when depth > 0).
    int panSteps = 0;
    if (s.panMod) {
        if (s.panAlt) { panSteps += altPan_[si] * s.panAlt; altPan_[si] = int8_t(-altPan_[si]); }
        if (s.panScale) {
            const int sk = int(k >= 0.f ? k + 0.5f : k - 0.5f);
            const int n = sk <= 60 ? sk - 60 : sk >= 76 ? sk - 64 : sk == 61 ? 0 : ((sk - 60) * 3 + 1) / 4;
            panSteps += (int(s.panScale) * n) / 32;
        }
        if (s.panRand) {
            uint32_t& rng = rng_[si];
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            const float u = float(rng >> 8) * (2.f / 16777216.f) - 1.f;
            const float r = u * float(s.panRand) * 0.5f;
            panSteps += int(r >= 0.f ? r + 0.5f : r - 0.5f);
        }
    }
    if (take >= 0) {
        const uint32_t u = p.voice[take];
        const bool uHeld = monoNow ? nheld_[si] && held_[si][nheld_[si] - 1].voice == u : p.f[ASTG][take] < kStageRelease;
        if (uHeld) park_(si, u, v);  // its key is still down: its note-off then only lets it go
        else { for (auto& x : slot_) if (x.parked && x.sound == int(si) && x.owner == u) x.owner = uint8_t(v); slot_[u] = Slot{}; }
        for (uint32_t i = 0; i < p.n; ++i) {
            if (p.voice[i] != u) continue;
            p.voice[i] = uint8_t(v); p.channel[i] = uint8_t(ch & 15); p.midiKey[i] = uint8_t(kc); p.kpres[i] = 0.f;
            p.age[i] = kAgeRank[ageIdx_[si]++ & 15];
            p.f[KEY][i] = k; p.f[GOFF][i] = 0; p.f[PANM][i] = float(panSteps);
            if (!(monoNow && s.porta && keyHeld)) { retrigger_(si, i); const float g = s.velAmp[vi] * s.keyAmp[kc]; p.f[VELG][i] = g < s.ampHeadroom ? g : s.ampHeadroom; for (int n = 0; n < 3; ++n) p.f[VO1 + n][i] = s.velOsc[n][vi]; for (int f = 0; f < 2; ++f) { p.f[VSAT1 + f][i] = float(s.velSat[f][vi]); p.f[VFM1 + f][i] = float(s.velFm[f][vi]); } p.f[VAMPT][i] = float(s.velAmpTime[vi]); p.f[VFEGT][i] = float(s.velFegTime[vi]); p.f[VPEGT][i] = float(s.velPegTime[vi]); if (VC_UNLIKELY(s.oscModVelMask)) { for (int n = 0; n < 3; ++n) { p.f[VPEG1 + n][i] = float(s.velPeg[n][vi]) * (1.f / 128); p.f[VSYNC1 + n][i] = float(s.velSync[n][vi]); p.f[VSH1 + n][i] = float(s.velShaper[n][vi]); p.f[VPW1 + n][i] = float(s.velPw[n][vi]); } for (int n = 0; n < 2; ++n) p.f[VRING1 + n][i] = float(s.velRing[n][vi]); } if (VC_UNLIKELY(s.plan.folder)) { p.f[VFOLD][i] = float(s.folder.vel[vi]); } p.f[MHPK][i] = s.modelHpK; p.f[MINV][i] = s.modelInvert; }  // legato only in mono with portamento, a key held (it keeps its level)
            if (s.porta && (s.portaFull || keyHeld)) glide_(si, i, from);
        }
        slot_[v] = {int8_t(si), uint8_t(take), false, 0, 0};
    } else {
        // room for every voice of the note: a note already fading out (the furthest gone first) is cut, as a full pool does
        while (p.n + s.unison > kMaxVoices) {
            int cut = -1;
            for (uint32_t i = 0; i < p.n; ++i) if (p.f[DFADE][i] > 0.f && (cut < 0 || p.f[FADE][i] < p.f[FADE][cut])) cut = int(i);
            if (cut < 0) return;  // no room: the note does not sound (voice(v) is not sounding; the caller ends it)
            free_(si, p.voice[cut]);
        }
        uint32_t& rng = rng_[si];
        auto rnd = [&rng] { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return float(rng >> 8) * (1.f / 16777216.f); };
        for (uint32_t c = 0; c < s.unison; ++c) {  // each voice of the note: its own free-running phases, drift and LFO phases
            const uint32_t i = p.n++;
            clearPos(p, i);
            p.f[MHPK][i] = s.modelHpK;
            p.f[MINV][i] = s.modelInvert;
            p.f[PANM][i] = float(panSteps);
            p.voice[i] = uint8_t(v); p.channel[i] = uint8_t(ch & 15); p.midiKey[i] = uint8_t(kc); p.kpres[i] = 0.f;
            p.age[i] = kAgeRank[ageIdx_[si]++ & 15];
            p.f[KEY][i] = float(key) + s.keyOffset;
            p.f[UC][i] = float(c);
            const bool rst = (s.oscReset & 1) != 0;
            p.f[PH1][i] = rst ? 0.f : rnd(); p.f[PH2][i] = rst ? 0.f : rnd();  // free-running oscillators unless OSCReset bit 0
            p.f[PW1][i] = s.pw[0]; p.f[PW2][i] = s.pw[1]; p.f[PW3][i] = s.pw[2];
            // drift: the process runs on in the reference's voices between notes; a fresh voice starts anywhere in it
            p.rng[i] = (rng ^= rng << 13, rng ^= rng >> 17, rng ^= rng << 5, rng | 1u);
            p.f[DS1][i] = s.driftMean + (rnd() * 2 - 1) * s.driftStatic; p.f[DS2][i] = s.driftMean + (rnd() * 2 - 1) * s.driftStatic;
            p.f[DA1][i] = rnd() * 2 - 1; p.f[DB1][i] = rnd() * 2 - 1; p.f[DP1][i] = rnd();
            p.f[DA2][i] = rnd() * 2 - 1; p.f[DB2][i] = rnd() * 2 - 1; p.f[DP2][i] = rnd();
            if (s.plan.osc[2] != Wave::Off || s.plan.mod3) {
                p.f[PH3][i] = rst ? 0.f : rnd();
                p.f[DS3][i] = s.driftMean + (rnd() * 2 - 1) * s.driftStatic;
                p.f[DA3][i] = rnd() * 2 - 1; p.f[DB3][i] = rnd() * 2 - 1; p.f[DP3][i] = rnd();
            }
            { const float g = s.velAmp[vi] * s.keyAmp[kc]; p.f[VELG][i] = g < s.ampHeadroom ? g : s.ampHeadroom; }  // the note's level by its velocity and key, capped at level 511
            for (int n = 0; n < 3; ++n) p.f[VO1 + n][i] = s.velOsc[n][vi];
            {  // its own noise: the voice's drift seed hashed, far along the xorshift cycle from every other voice's (seeds a few states
               // apart give one stream a few samples apart, a comb); the sound's random sequence is not advanced (other sounds unchanged)
                uint32_t z = p.rng[i] * 0x9E3779B9u;
                z ^= z >> 16; z *= 0x85EBCA6Bu; z ^= z >> 13; z *= 0xC2B2AE35u; z ^= z >> 16;
                p.nrng[i] = z | 1u;
            }
            p.f[DCUT][i] = s.driftCutMean + (rnd() * 2 - 1) * s.driftCutSpread;
            for (int f = 0; f < 2; ++f) {  // key follow from key 60 (the played key; with a zone or part shift not measured) and velocity, semitones
                p.f[f ? DCUT2 : DCUT][i] += s.flt[f].keyFollow * float(key - 60) + float(s.velCut[f][vi]) * 0.125f;
                p.f[f ? VFEG2 : VFEG][i] = float(s.velFeg[f][vi]) * (1.f / 128);
                p.f[f ? VRES2 : VRES][i] = float(s.velRes[f][vi]);
                p.f[VSAT1 + f][i] = float(s.velSat[f][vi]);
                p.f[VFM1 + f][i] = float(s.velFm[f][vi]);
            }
            p.f[VAMPT][i] = float(s.velAmpTime[vi]); p.f[VFEGT][i] = float(s.velFegTime[vi]); p.f[VPEGT][i] = float(s.velPegTime[vi]);
            if (VC_UNLIKELY(s.oscModVelMask)) {
                for (int n = 0; n < 3; ++n) {
                    p.f[VPEG1 + n][i] = float(s.velPeg[n][vi]) * (1.f / 128);
                    p.f[VSYNC1 + n][i] = float(s.velSync[n][vi]);
                    p.f[VSH1 + n][i] = float(s.velShaper[n][vi]);
                    p.f[VPW1 + n][i] = float(s.velPw[n][vi]);
                }
                for (int n = 0; n < 2; ++n) p.f[VRING1 + n][i] = float(s.velRing[n][vi]);
            }
            if (VC_UNLIKELY(s.plan.folder)) {
                p.f[FS0][i] = p.f[FS1][i] = p.f[ME][i] = p.f[MVO][i] = p.f[MLV][i] = 0.f;
                p.f[VFOLD][i] = float(s.folder.vel[vi]);
                p.f[MS][i] = kStageAttack;
                if (s.plan.modLfo) { p.f[MLP][i] = s.folder.lfo.reset ? s.folder.lfo.phase0 : rnd(); p.f[MLR][i] = rnd() * 2 - 1; }
            }
            for (int n = 0; n < 3; ++n) {  // key-on reset: the cycle starts at the phase; else anywhere (not measured how it continues)
                if (!s.plan.lfo[n]) continue;
                p.f[LP0 + n][i] = s.lfo[n].reset ? s.lfo[n].phase0 : rnd();
                p.f[LR0 + n][i] = rnd() * 2 - 1;
            }
            for (int n = 0; n < 2; ++n) {  // the oscillators' own LFOs (the pulse width's), the same way
                if (!s.plan.oscLfo[n]) continue;
                p.f[LO1 + n][i] = s.oscLfo[n].reset ? s.oscLfo[n].phase0 : rnd();
                p.f[LOR1 + n][i] = rnd() * 2 - 1;
            }
            p.f[ASTG][i] = p.f[FSTG][i] = p.f[PSTG][i] = kStageAttack;
            if (s.porta && (s.portaFull || keyHeld) && lastVoice_[si] >= 0) glide_(si, i, from);
            slot_[v] = {int8_t(si), uint8_t(i), false, 0, 0};
        }
    }
    if (monoNow && nheld_[si] < kMaxVoices) held_[si][nheld_[si]++] = {uint8_t(v), k};
    lastKey_[si] = k; lastVoice_[si] = int16_t(v);
    chan_[si] = uint8_t(ch & 15);
}

void Core::sources_(uint32_t si, int ch, float* src) const {
    for (int k = 0; k < kSources; ++k) src[k] = src_[ch & 15][k];
    src[6] = panel_[si][0]; src[16] = panel_[si][1]; src[17] = panel_[si][2]; src[4] = panel_[si][3]; src[5] = panel_[si][4];
}

void Core::noteOff(uint32_t v) {
    ++changes_;
    if (v >= kMaxVoices) return;
    if (pending_[v].active) { pending_[v].active = false; --npending_; return; }
    if (slot_[v].sound < 0) return;
    const uint32_t si = uint32_t(slot_[v].sound);
    Pool& p = pool_[si]; const Sound& s = sound_[si];
    if (slot_[v].parked) { unhold_(si, v); slot_[v] = Slot{}; return; }  // a key whose voice another note took over
    if (mono_[si]) {  // the key comes off the held list; the note's voices go back to the newest key still held, else release
        unhold_(si, v);
        if (nheld_[si]) {
            const Held h = held_[si][nheld_[si] - 1];
            const uint32_t lead = slot_[v].pos;
            const float from = p.f[KEY][lead] + p.f[GOFF][lead];
            for (auto& x : slot_) if (x.parked && x.sound == int(si) && x.owner == v) x.owner = h.voice;
            slot_[v] = Slot{};
            for (uint32_t i = 0; i < p.n; ++i) {
                if (p.voice[i] != v) continue;
                p.voice[i] = h.voice; p.f[KEY][i] = h.key; p.f[GOFF][i] = 0;
                if (s.porta) glide_(si, i, from); else retrigger_(si, i);
            }
            slot_[h.voice] = {int8_t(si), uint8_t(lead), false, 0, 0};
            lastKey_[si] = h.key; lastVoice_[si] = int16_t(h.voice);
            return;
        }
    }
    for (uint32_t i = 0; i < p.n; ++i) {
        if (p.voice[i] != v) continue;
        auto rel = [&](int LV, int ST, int END, int LOW, const Env& e) {
            if (p.f[ST][i] >= kStageRelease) return;
            const float lvl = p.f[LV][i];
            const bool low = lvl < e.threshold;
            p.f[ST][i] = kStageRelease; p.f[LOW][i] = low ? 1.f : 0.f;
            p.f[END][i] = lvl * (low ? e.endLow : e.endHigh);
        };
        rel(AENV, ASTG, AEND, ALOW, s.amp);
        rel(FENV, FSTG, FEND, FLOW, s.feg);
        if (s.plan.pitchEg) rel(PENV, PSTG, PEND, PLOW, s.peg);
        for (int o = 0; o < 3; ++o) if (s.plan.oscEg[o]) rel(OE1 + 4 * o, OS1 + 4 * o, OEND1 + 4 * o, OLOW1 + 4 * o, s.oscEg[o]);
        if (s.plan.modEg) rel(ME, MS, MEND, MLOW, s.folder.eg);
    }
    ending_[si] = requiet_[si] = true;
}

void Core::choke(uint32_t v, uint32_t frames) {
    ++changes_;
    if (v >= kMaxVoices) return;
    if (pending_[v].active) { pending_[v].active = false; --npending_; return; }
    if (slot_[v].sound < 0) return;
    if (slot_[v].parked) { unhold_(uint32_t(slot_[v].sound), v); slot_[v] = Slot{}; return; }
    Pool& p = pool_[slot_[v].sound];
    for (uint32_t i = 0; i < p.n; ++i)  // every voice of the note fades together
        if (p.voice[i] == v && p.f[DFADE][i] == 0.f) p.f[DFADE][i] = 1.f / float(frames ? frames : 1);
    ending_[slot_[v].sound] = true;
}

// Frees every voice of a note (all its unison copies) at once: a note never loses a part of itself.
void Core::free_(uint32_t si, uint32_t owner) {
    ++changes_;
    Pool& p = pool_[si];
    slot_[owner] = Slot{};
    for (auto& x : slot_) if (x.parked && x.sound == int(si) && x.owner == owner) x = Slot{};  // the keys it took over end with it
    if (mono_[si]) nheld_[si] = 0;
    for (uint32_t i = p.n; i-- > 0;) {
        if (p.voice[i] != owner) continue;
        const uint32_t last = --p.n;  // the positions above i are not the owner's: the one moved down is another note's
        if (i != last) {
            for (int k = 0; k < NFIELDS; ++k) p.f[k][i] = p.f[k][last];
            p.voice[i] = p.voice[last]; p.channel[i] = p.channel[last]; p.midiKey[i] = p.midiKey[last]; p.age[i] = p.age[last]; p.kpres[i] = p.kpres[last]; p.rng[i] = p.rng[last]; p.nrng[i] = p.nrng[last];
        }
        clearPos(p, last);
    }
    for (uint32_t i = 0; i < p.n; ++i) slot_[p.voice[i]].pos = uint8_t(i);
}

void Core::kill(uint32_t v) {
    ++changes_;
    if (v >= kMaxVoices) return;
    if (pending_[v].active) { pending_[v].active = false; --npending_; }
    if (slot_[v].sound < 0) return;
    const uint32_t si = uint32_t(slot_[v].sound);
    unhold_(si, v);
    if (slot_[v].parked) { slot_[v] = Slot{}; return; }
    free_(si, v);
}

void Core::setVolume(uint32_t v, float g) {
    if (v >= kMaxVoices || slot_[v].sound < 0 || slot_[v].parked) return;
    Pool& p = pool_[slot_[v].sound];
    for (uint32_t i = 0; i < p.n; ++i) if (p.voice[i] == v) p.f[VOL][i] = g;
    requiet_[slot_[v].sound] = true;
}
void Core::setPitchBend(int ch, float x) {
    if (ch < 0 || ch >= 16) return;
    bend_[ch] = x < -1 ? -1 : x > 1 ? 1 : x;
    const float v = float(int((bend_[ch] + 1) * 512.f));  // as a box source: the 14-bit bend / 16, whole (va-round3 R1 C_pb)
    src_[ch][0] = v > 1023.f ? 1023.f : v;
    for (bool& q : requiet_) q = true;  // a box may move a resonance or a cutoff
}
void Core::setController(int ch, int source, float x) {
    if (ch < 0 || ch >= 16 || source <= 0 || source >= kSources || source == 4 || source == 5 || source == 6 || source >= 8) return;  // the sound's
    src_[ch][source] = sevenBit(x);
    for (bool& q : requiet_) q = true;
}
void Core::setKeyPressure(int ch, int key, float x) {
    if (ch < 0 || ch >= 16 || key < 0 || key > 127) return;
    const float v = sevenBit(x);
    for (uint32_t si = 0; si < kMaxSounds; ++si) {
        if (!sound_[si].kboxes) continue;
        Pool& p = pool_[si];
        for (uint32_t i = 0; i < p.n; ++i)
            if (p.channel[i] == uint8_t(ch) && p.midiKey[i] == uint8_t(key)) p.kpres[i] = v;
        requiet_[si] = true;
    }
}
void Core::setVoicePressure(uint32_t v, float x) {
    if (v >= kMaxVoices || slot_[v].sound < 0 || slot_[v].parked) return;
    const uint32_t si = uint32_t(slot_[v].sound);
    if (!sound_[si].kboxes) return;
    const float val = sevenBit(x);
    Pool& p = pool_[si];
    for (uint32_t i = 0; i < p.n; ++i) if (p.voice[i] == v) p.kpres[i] = val;
    requiet_[si] = true;
}

void Core::reset() {
    ++changes_;
    for (uint32_t si = 0; si < kMaxSounds; ++si) { pool_[si].n = 0; for (uint32_t i = 0; i < kMaxVoices; ++i) clearPos(pool_[si], i); }
    for (auto& s : slot_) s = Slot{};
    for (auto& b : bend_) b = 0;
    for (uint32_t si = 0; si < kMaxSounds; ++si) { nheld_[si] = 0; lastVoice_[si] = -1; lastKey_[si] = 0; altPan_[si] = 1; plfoPhase_[si] = sound_[si].partLfo.phase0; plfoTime_[si] = 0.f; }
    for (auto& pe : pending_) pe = Pending{};
    npending_ = 0;
    for (int ch = 0; ch < 16; ++ch) resetControllers(ch);
    seed(kSeed);  // as a fresh instance
}
void Core::resetControllers(int ch) {
    if (ch < 0 || ch >= 16) return;
    float* c = src_[ch];
    for (int i = 0; i < kSources; ++i) c[i] = 0;
    c[0] = float(int((bend_[ch] + 1) * 512.f)); if (c[0] > 1023.f) c[0] = 1023.f;
    c[3] = c[4] = c[7] = 1024;  // foot controllers and breath rest at the top (the reference's reset all controllers)
    for (bool& q : requiet_) q = true;
}

// a note is done when a voice of it reached exactly zero in its release or its quiet end (QEND), or its fade ended (its voices do so
// together)
void Core::reap_(uint32_t si) {
    Pool& p = pool_[si];
    bool ending = false;
    for (uint32_t i = 0; i < p.n;) {
        const bool rel = p.f[ASTG][i] >= kStageRelease, fade = p.f[DFADE][i] > 0.f;
        if ((rel && p.f[AENV][i] <= p.f[QEND][i]) || (fade && p.f[FADE][i] <= 0.f)) { free_(si, p.voice[i]); i = 0; ending = false; continue; }  // the whole note
        ending |= rel || fade;
        ++i;
    }
    ending_[si] = ending;
}

void Core::render(float* L, float* R, uint32_t frames) {
    bool any = npending_ != 0;
    for (const auto& p : pool_) any |= p.n != 0;
    if (!any) return;  // the rest cost: nothing more when silent
    float* l[kMaxSounds]; float* r[kMaxSounds];
    for (uint32_t s = 0; s < kMaxSounds; ++s) l[s] = L, r[s] = R;
    render(l, r, frames);
}

void Core::render(float* const* L, float* const* R, uint32_t frames, uint32_t only) {
    if (!npending_) { renderSlice_(L, R, frames, only); return; }
    uint32_t pos = 0;
    while (pos < frames) {
        uint32_t step = frames - pos;
        for (const auto& pe : pending_) if (pe.active && (only >> pe.sound & 1) && pe.left < step) step = pe.left;
        if (step > 0) {
            float* l[kMaxSounds]; float* r[kMaxSounds];
            for (uint32_t s = 0; s < kMaxSounds; ++s) { l[s] = L[s] ? L[s] + pos : nullptr; r[s] = R[s] ? R[s] + pos : nullptr; }
            renderSlice_(l, r, step, only);
            pos += step;
        }
        for (auto& pe : pending_) {
            if (!pe.active || !(only >> pe.sound & 1)) continue;
            pe.left -= step;
            if (pe.left == 0) {
                const Pending fire = pe;
                pe.active = false; --npending_;
                noteOn_(fire.voice, fire.sound, fire.ch, fire.key, fire.vel);
            }
        }
    }
}

void Core::renderSlice_(float* const* L, float* const* R, uint32_t frames, uint32_t only) {
    uint8_t busy[kMaxSounds]; uint32_t nb = 0;  // the sounds with voices: no voice starts or ends within a call
    for (uint32_t si = 0; si < kMaxSounds; ++si) if (pool_[si].n && (only >> si & 1)) busy[nb++] = uint8_t(si);
    if (!nb) return;
    FtzScope ftz;
    // Each sound's control constants: the bend, the boxes' and the host's destinations are fixed for this call (they change only
    // at events, between calls), so they are computed once per call; the step coefficients again only when a step's length changes.
    Ctl ctl[kMaxSounds];
    bool splitKey[kMaxSounds] = {};
    float baseSrc[kMaxSounds][kSources] = {};
    for (uint32_t b = 0; b < nb; ++b) {
        const uint32_t si = busy[b];
        const Sound& s = sound_[si];
        Ctl& c = ctl[si];
        c.n = 0; c.piOverSr = float(3.14159265358979 / sr_);
        for (int ch = 0; ch < 16; ++ch) c.bend[ch] = bend_[ch] * (bend_[ch] >= 0 ? s.bendUp : -s.bendDown);
        float la = s.amp.la, ld = s.amp.ld, lr = s.amp.lr, lrl = s.amp.lrLow, fla = s.feg.la, fld = s.feg.ld, flr = s.feg.lr, flrl = s.feg.lrLow;
        c.ampAge = s.ampAge; c.fegAge = s.fegAge;
        if (c.ampAge) std::memcpy(c.ampLr, s.ampRelAge, sizeof c.ampLr);
        if (c.fegAge) std::memcpy(c.fegLr, s.fegRelAge, sizeof c.fegLr);
        for (int f = 0; f < 2; ++f) { c.cut[f] = s.flt[f].cut; c.feg[f] = s.flt[f].feg; c.res[f] = s.flt[f].res; }
        c.osc[0] = s.osc[0]; c.osc[1] = s.osc[1]; c.osc[2] = s.osc[2];
        for (int o = 0; o < 3; ++o) { c.tab[o] = s.tab[o]; c.stride[o] = s.stride[o]; }
        c.portaRate = s.portaRate;
        c.freq[0] = c.freq[1] = c.freq[2] = 0;
        if (s.plan.osc[0] == Wave::Pulse || s.plan.osc[1] == Wave::Pulse || s.plan.osc[2] == Wave::Pulse) {
            c.pwRaw[0] = s.pwRaw[0]; c.pwRaw[1] = s.pwRaw[1]; c.pwRaw[2] = s.pwRaw[2]; c.pwDepth[0] = s.pwDepth[0]; c.pwDepth[1] = s.pwDepth[1];
        }
        c.level = s.level; c.sat = s.sat; c.oscVel = s.hasOscVel; c.satVel = s.hasSatVel; c.fmVel = s.hasFmVel;
        c.timeVel = uint8_t((s.hasAmpTimeVel ? 1 : 0) | (s.hasFegTimeVel ? 2 : 0) | (s.hasPegTimeVel ? 4 : 0));
        if (s.plan.sat) { c.satDrive[0] = uint8_t(s.stored[DSat1]); c.satDrive[1] = uint8_t(s.stored[DSat2]); c.satF1 = s.satF1; c.satF2 = s.satF2; c.satCa = s.satCa; }
        auto egIdx = [&](int raw, int off) { const int x = raw + off; return x < 0 ? 0 : x > 255 ? 255 : x; };
        if (c.timeVel) {
            c.rawAmpA = uint8_t(egIdx(s.stored[DAmpAttack], s.partEgOff[0])); c.rawAmpD = uint8_t(egIdx(s.stored[DAmpDecay], s.partEgOff[1])); c.rawAmpR = uint8_t(egIdx(s.stored[DAmpRelease], s.partEgOff[2]));
            c.rawFegA = uint8_t(egIdx(s.stored[DFegAttack], s.partEgOff[3])); c.rawFegD = uint8_t(egIdx(s.stored[DFegDecay], s.partEgOff[4])); c.rawFegR = uint8_t(egIdx(s.stored[DFegRelease], s.partEgOff[5]));
        }
        if (c.fmVel || s.partLfo.slots) { c.fmRaw[0] = uint8_t(s.stored[DFm1]); c.fmRaw[1] = uint8_t(s.stored[DFm2]); }
        if (s.partLfo.slots) {
            for (int k = 0; k < 3; ++k) c.rawOsc[k] = s.stored[k < 2 ? DOscLevel1 + k : DOscLevel3];
            c.rawCut[0] = s.stored[DCutoff]; c.rawCut[1] = s.stored[DCutoff2];
            c.rawRes[0] = s.stored[DReso]; c.rawRes[1] = s.stored[DReso2];
            c.rawRing[0] = s.stored[DRing1]; c.rawRing[1] = s.stored[DRing2];
            c.rawNoise = s.stored[DNoise]; c.rawNoiseTone = s.stored[DNoiseTone];
            c.rawLfoSpd[0] = s.stored[DLfoSpeed]; for (int k = 0; k < 4; ++k) c.rawLfoSpd[k + 1] = s.lfoSpeed[k];
        }
        if (s.plan.lfo[0] | s.plan.lfo[1] | s.plan.lfo[2] | s.plan.oscLfo[0] | s.plan.oscLfo[1] | (s.partLfo.slots != 0)) {
            c.lfoPitch[0] = s.lfoPitch[0]; c.lfoPitch[1] = s.lfoPitch[1]; c.lfoPitch[2] = s.lfoPitch[2];
            c.lfoCut[0] = s.lfoCut[0]; c.lfoCut[1] = s.lfoCut[1];
            for (int k = 0; k < 3; ++k) c.lfoRate[k] = s.lfo[k].rate;
            c.lfoRate[3] = s.oscLfo[0].rate; c.lfoRate[4] = s.oscLfo[1].rate; c.lfoAmp = s.lfoAmp;
        }
        auto uni = [&](int det, int sp) { for (int k = 0; k < 4; ++k) { c.uniDet[k] = s.uniMul[k] * float(det); c.uniL[k] = s.uniGain[sp][0][k]; c.uniR[k] = s.uniGain[sp][1][k]; } };
        uni(s.stored[DUniDet], s.stored[DUniSpread]);
        c.balL = c.balR = 1;
        c.panBox = 0;
        const LawTables& lt = lawTables();
        c.panFar = lt.panFar;
        auto syncAt = [&](const int16_t* v) {
            for (int o = 0; o < 3; ++o) { c.sync[o] = v[DSync1 + o]; c.syncEg[o] = float(v[DSyncEg1 + o] - 256) * s.syncEgStep; c.syncLfo[o] = float(v[DSyncLfo1 + o] - 256) * s.syncLfoStep; }
        };
        const bool sy = s.plan.sync[0] || s.plan.sync[1] || s.plan.sync[2];
        if (sy) syncAt(s.stored);
        const bool sh = s.plan.shaper[0] || s.plan.shaper[1] || s.plan.shaper[2];
        if (sh || s.plan.waveBox) for (int o = 0; o < 3; ++o) { c.shaper[o] = float(s.stored[DShaper1 + o]); c.wave[o] = s.wave[o]; }
        if (s.plan.mod3) for (int o = 0; o < 2; ++o) { c.fm[o] = lt.fmIdx[s.stored[DFm1 + o]]; c.ring[o] = lt.ringMix[s.stored[DRing1 + o]]; c.ringRaw[o] = uint8_t(s.stored[DRing1 + o]); }
        auto noiseAt = [&](int level, int tone) {  // the tone's corner to a one-pole coefficient at this rate (control rate: no libm)
            c.noiseAmp = lt.noiseLevel[level] * s.noiseGain; c.noiseLow = lt.noiseLow[tone]; c.noiseHigh = lt.noiseHigh[tone];
            c.noiseC = lane0(omexp(splat(float(6.283185307179586 / sr_) * lt.noiseCorner[tone])));
        };
        if (s.plan.noise) noiseAt(s.stored[DNoise], s.stored[DNoiseTone]);
        float commonKpres = -1.f;
        if (s.kboxes) {
            const Pool& p = pool_[si];
            bool same = true;
            for (uint32_t i = 1; i < p.n && same; ++i) same = (p.kpres[i] == p.kpres[0]);
            if (same) commonKpres = p.kpres[0];
            else splitKey[si] = true;
        }
        auto applyRaw = [&](Ctl& dst, const int16_t* raw, float& rla, float& rld, float& rlr, float& rlrl, float& rfla, float& rfld, float& rflr, float& rflrl) {
            const LawTables& t = lawTables();
            dst.lfoPitch[0] = t.pitchSemi[raw[DPitchDepth1]]; dst.lfoPitch[1] = t.pitchSemi[raw[DPitchDepth2]]; dst.lfoPitch[2] = t.pitchSemi[raw[DPitchDepth3]];
            if (s.plan.osc[0] != Wave::Off) dst.osc[0] = t.oscLevel[raw[DOscLevel1]];
            if (s.plan.osc[1] != Wave::Off) dst.osc[1] = t.oscLevel[raw[DOscLevel2]];
            if (s.plan.osc[2] != Wave::Off) dst.osc[2] = t.oscLevel[raw[DOscLevel3]];
            for (int f = 0; f < 2; ++f) {
                const Dest dc = f ? DCutoff2 : DCutoff, dd = f ? DFegDepth2 : DFegDepth, dr = f ? DReso2 : DReso;
                dst.cut[f] = t.cutSemi[raw[dc]];
                const float steps = float(raw[dd]) + (f ? 0.f : s.fegOffSteps);  // the part's offset (filter 1), then the depth's stop (+-192)
                dst.feg[f] = kFegSemisPerStep * (steps < -192.f ? -192.f : steps > 192.f ? 192.f : steps);
                dst.res[f] = float(raw[dr]);
            }
            for (int n = 0; n < 3; ++n) dst.freq[n] = float(raw[DFreq1 + n] + raw[DPitch]) * 0.01f;  // each oscillator's offset and the part's pitch
            dst.pwRaw[0] = float(raw[DPw1]); dst.pwRaw[1] = float(raw[DPw2]); dst.pwRaw[2] = float(raw[DPw3]);
            dst.pwDepth[0] = float(raw[DPwLfo1] - 128); dst.pwDepth[1] = float(raw[DPwLfo2] - 128);
            if (raw[DSat1] != s.stored[DSat1] || raw[DSat2] != s.stored[DSat2]) {
                float g = 1.f, f1 = 0.f, f2 = 0.f;
                for (int f = 0; f < 2; ++f) {
                    if (!s.flt[f].type) continue;
                    int d = raw[DSat1 + f];
                    if (d > kSatFiltDrives - 1) d = kSatFiltDrives - 1;
                    if (d > 0) { (f ? f2 : f1) = t.satFiltIn[d] * g * (f ? s.f1OutGain : 1.f); g *= t.satFiltGain[d]; }
                }
                dst.satDrive[0] = uint8_t(raw[DSat1]); dst.satDrive[1] = uint8_t(raw[DSat2]);
                dst.satF1 = f1; dst.satF2 = f2; dst.satCa = s.satAmpIn * g;
                dst.sat = dst.satF1 != 0.f || dst.satF2 != 0.f || dst.satCa != 0.f || s.hasSatVel;
                dst.level = s.levelBase * g * s.satAmpGain;
            }
            if (raw[DLfoCutDepth] != s.stored[DLfoCutDepth]) dst.lfoCut[0] = float(raw[DLfoCutDepth] - 256) * s.lfoCutPerStep;
            if (raw[DLfoCutDepth2] != s.stored[DLfoCutDepth2]) dst.lfoCut[1] = float(raw[DLfoCutDepth2] - 256) * s.lfoCutPerStep;
            for (int o = 0; o < 3; ++o)
                if (raw[DWave1 + o] != s.stored[DWave1 + o]) { const int w = raw[DWave1 + o]; dst.wave[o] = uint8_t(w); dst.tab[o] = waveTable(w, w != 2 || s.plan.osc[o] != Wave::Pulse); dst.stride[o] = w == 4 ? 0.f : float(kTabN + 1); }
            if (raw[DAmpLfo] != s.stored[DAmpLfo]) dst.lfoAmp = t.lfoAmp[raw[DAmpLfo]];
            if (sy) for (int o = 0; o < 3; ++o) { dst.sync[o] = raw[DSync1 + o]; dst.syncEg[o] = float(raw[DSyncEg1 + o] - 256) * s.syncEgStep; dst.syncLfo[o] = float(raw[DSyncLfo1 + o] - 256) * s.syncLfoStep; }
            if (sh) for (int o = 0; o < 3; ++o) dst.shaper[o] = float(raw[DShaper1 + o]);
            if (s.plan.mod3) for (int o = 0; o < 2; ++o) { dst.fmRaw[o] = uint8_t(raw[DFm1 + o]); dst.ringRaw[o] = uint8_t(raw[DRing1 + o]); dst.fm[o] = t.fmIdx[raw[DFm1 + o]]; dst.ring[o] = t.ringMix[raw[DRing1 + o]]; }
            if (s.partLfo.slots) {
                for (int o = 0; o < 3; ++o) dst.rawOsc[o] = raw[o < 2 ? DOscLevel1 + o : DOscLevel3];
                dst.rawCut[0] = raw[DCutoff]; dst.rawCut[1] = raw[DCutoff2]; dst.rawRes[0] = raw[DReso]; dst.rawRes[1] = raw[DReso2];
                dst.rawRing[0] = raw[DRing1]; dst.rawRing[1] = raw[DRing2]; dst.rawNoise = raw[DNoise]; dst.rawNoiseTone = raw[DNoiseTone];
            }
            if (s.plan.noise && (raw[DNoise] != s.stored[DNoise] || raw[DNoiseTone] != s.stored[DNoiseTone])) {
                dst.noiseAmp = t.noiseLevel[raw[DNoise]] * s.noiseGain; dst.noiseLow = t.noiseLow[raw[DNoiseTone]]; dst.noiseHigh = t.noiseHigh[raw[DNoiseTone]];
                dst.noiseC = lane0(omexp(splat(float(6.283185307179586 / sr_) * t.noiseCorner[raw[DNoiseTone]])));
            }
            dst.panBox = raw[DPan];
            dst.balL = dst.balR = 1.f;
            if (raw[DPan]) { const int a = raw[DPan] < 0 ? -raw[DPan] : raw[DPan]; (raw[DPan] > 0 ? dst.balL : dst.balR) = t.panFar[a]; }
            if (raw[DUniDet] != s.stored[DUniDet] || raw[DUniSpread] != s.stored[DUniSpread])
                for (int k = 0; k < 4; ++k) { dst.uniDet[k] = s.uniMul[k] * float(raw[DUniDet]); dst.uniL[k] = s.uniGain[raw[DUniSpread]][0][k]; dst.uniR[k] = s.uniGain[raw[DUniSpread]][1][k]; }
            if (raw[DPorta] != s.stored[DPorta]) dst.portaRate = t.portaRate[raw[DPorta]] * float(1 / sr_);
            if (raw[DLfoSpeed] != s.stored[DLfoSpeed] || raw[DLfoAll]) {
                const int st[5] = {raw[DLfoSpeed], s.lfoSpeed[0], s.lfoSpeed[1], s.lfoSpeed[2], s.lfoSpeed[3]};
                for (int k = 0; k < 5; ++k) {
                    if (k && !raw[DLfoAll]) break;
                    const int v = st[k] + raw[DLfoAll], u = v < 0 ? 0 : v > 415 ? 415 : v;
                    dst.rawLfoSpd[k] = int16_t(u);
                    const float r = t.lfoHz[u] * float(1 / sr_); dst.lfoRate[k] = r < kLfoMaxRate ? r : kLfoMaxRate;
                }
            }
            if (dst.timeVel) {
                dst.rawAmpA = uint8_t(egIdx(raw[DAmpAttack], s.partEgOff[0])); dst.rawAmpD = uint8_t(egIdx(raw[DAmpDecay], s.partEgOff[1])); dst.rawAmpR = uint8_t(egIdx(raw[DAmpRelease], s.partEgOff[2]));
                dst.rawFegA = uint8_t(egIdx(raw[DFegAttack], s.partEgOff[3])); dst.rawFegD = uint8_t(egIdx(raw[DFegDecay], s.partEgOff[4])); dst.rawFegR = uint8_t(egIdx(raw[DFegRelease], s.partEgOff[5]));
            }
            const float k = -s.invSrLn2;
            auto tau = [&](int kind, int d, int oi, float stored) { return raw[d] == s.stored[d] ? stored : k * t.invTau[kind][egIdx(raw[d], s.partEgOff[oi])]; };
            rla = tau(TAttack, DAmpAttack, 0, rla); rld = tau(TAmpDecay, DAmpDecay, 1, rld);
            if (raw[DAmpRelease] != s.stored[DAmpRelease]) {
                const int ar = egIdx(raw[DAmpRelease], s.partEgOff[2]);
                rlr = k * t.invTau[TAmpRelease][ar]; rlrl = rlr * (s.amp.lrLow / s.amp.lr);
                dst.ampAge = releaseAgeRates(ar, s.ageing, s.invSrLn2, dst.ampLr);
            }
            rfla = tau(TAttack, DFegAttack, 3, rfla); rfld = tau(TFegDecay, DFegDecay, 4, rfld);
            if (raw[DFegRelease] != s.stored[DFegRelease]) {
                const int fr = egIdx(raw[DFegRelease], s.partEgOff[5]);
                rflr = k * t.invTau[TFegRelease][fr]; rflrl = rflr * (s.feg.lrLow / s.feg.lr);
                dst.fegAge = releaseAgeRates(fr, s.ageing, s.invSrLn2, dst.fegLr);
            }
        };
        if (s.boxes || live_[si] || s.kboxes) {  // the destinations the boxes (or the host) move, at the sources' values now (tables: no libm)
            int16_t raw[kDests];
            sources_(si, chan_[si], baseSrc[si]);
            if (!splitKey[si]) {
                boxRaw(s, baseSrc[si], knob_[si], raw, dest_[si], mod_[si], commonKpres);
                applyRaw(c, raw, la, ld, lr, lrl, fla, fld, flr, flrl);
            } else if (s.boxes || live_[si]) {
                // Keep c at its un-modulated base for per-voice key-box destinations, while applying regular-box EG times & portamento.
                boxRaw(s, baseSrc[si], knob_[si], raw, dest_[si], mod_[si], -1.f);
                const LawTables& t = lawTables();
                if (raw[DPorta] != s.stored[DPorta]) c.portaRate = t.portaRate[raw[DPorta]] * float(1 / sr_);
                const float k = -s.invSrLn2;
                auto tau = [&](int kind, int d, float stored) { return raw[d] == s.stored[d] ? stored : k * t.invTau[kind][raw[d]]; };
                la = tau(TAttack, DAmpAttack, la); ld = tau(TAmpDecay, DAmpDecay, ld);
                if (raw[DAmpRelease] != s.stored[DAmpRelease]) {
                    lr = k * t.invTau[TAmpRelease][raw[DAmpRelease]]; lrl = lr * (s.amp.lrLow / s.amp.lr);
                    c.ampAge = releaseAgeRates(raw[DAmpRelease], s.ageing, s.invSrLn2, c.ampLr);
                }
                fla = tau(TAttack, DFegAttack, fla); fld = tau(TFegDecay, DFegDecay, fld);
                if (raw[DFegRelease] != s.stored[DFegRelease]) {
                    flr = k * t.invTau[TFegRelease][raw[DFegRelease]]; flrl = flr * (s.feg.lrLow / s.feg.lr);
                    c.fegAge = releaseAgeRates(raw[DFegRelease], s.ageing, s.invSrLn2, c.fegLr);
                }
            }
        }
        const float lk[8] = {la, ld, lr, lrl, fla, fld, flr, flrl};
        std::memcpy(c.lk, lk, sizeof lk);
        if (requiet_[si]) { requiet_[si] = false; quietEnds(pool_[si], s, c); }
    }
    for (uint32_t done = 0; done < frames;) {
        const int n = int(frames - done < uint32_t(kSub) ? frames - done : uint32_t(kSub));
        for (uint32_t b = 0; b < nb; ++b) {
            const uint32_t si = busy[b];
            Pool& p = pool_[si]; const Sound& s = sound_[si];
            if (!p.n) continue;  // its last voice ended at an earlier step
            Ctl& c = ctl[si];
            if (c.n != n) {
                const float fn = float(n);
                c.n = n; c.rn = 1.f / fn;
                c.ka = stepCoef(c.lk[0] * fn); c.kd = stepCoef(c.lk[1] * fn); c.kr = stepCoef(c.lk[2] * fn); c.krl = stepCoef(c.lk[3] * fn);
                c.fa = stepCoef(c.lk[4] * fn); c.fd = stepCoef(c.lk[5] * fn); c.fr = stepCoef(c.lk[6] * fn); c.frl = stepCoef(c.lk[7] * fn);
                if (c.ampAge) {
                    const float lowRatio = s.amp.lrLow / s.amp.lr;
                    for (int k = 0; k < 16; ++k) { c.krv[k] = stepCoef(c.ampLr[k] * fn); c.krlv[k] = stepCoef(c.ampLr[k] * lowRatio * fn); }
                }
                if (c.fegAge) {
                    const float lowRatio = s.feg.lrLow / s.feg.lr;
                    for (int k = 0; k < 16; ++k) { c.frv[k] = stepCoef(c.fegLr[k] * fn); c.frlv[k] = stepCoef(c.fegLr[k] * lowRatio * fn); }
                }
                for (int o = 0; o < 3; ++o)
                    if (s.plan.oscEg[o]) {
                        const Env& e = s.oscEg[o];
                        c.ok[o][0] = stepCoef(e.la * fn); c.ok[o][1] = stepCoef(e.ld * fn); c.ok[o][2] = stepCoef(e.lr * fn); c.ok[o][3] = stepCoef(e.lrLow * fn);
                    }
                if (s.plan.pitchEg) {
                    const Env& e = s.peg;
                    c.pk[0] = stepCoef(e.la * fn); c.pk[1] = stepCoef(e.ld * fn); c.pk[2] = stepCoef(e.lr * fn); c.pk[3] = stepCoef(e.lrLow * fn);
                }
                if (VC_UNLIKELY(s.plan.modEg)) {
                    const Env& e = s.folder.eg;
                    c.mk[0] = stepCoef(e.la * fn); c.mk[1] = stepCoef(e.ld * fn); c.mk[2] = stepCoef(e.lr * fn); c.mk[3] = stepCoef(e.lrLow * fn);
                }
            }
            if (VC_UNLIKELY(s.partLfo.slots)) applyPartLfo(s, c, plfoPhase_[si], plfoTime_[si], si, n, sr_);
            vf accL[kSub], accR[kSub];
            for (int k = 0; k < n; ++k) accL[k] = accR[k] = splat(0.f);
            if (!splitKey[si]) {
                s.kernel->run(p, s, c, accL, accR, interleave_);
            } else {
                // Voices hold distinct polyphonic aftertouch values: step each voice independently in slot 0 with its own Ctl.
                const LawTables& t = lawTables();
                const bool sy = s.plan.sync[0] || s.plan.sync[1] || s.plan.sync[2];
                const bool sh = s.plan.shaper[0] || s.plan.shaper[1] || s.plan.shaper[2];
                const uint32_t savedN = p.n;
                float savedF[NFIELDS][W];
                uint8_t savedV[W], savedCh[W], savedMk[W], savedAge[W];
                float savedKp[W]; uint32_t savedRng[W], savedNrng[W];
                for (int w = 0; w < W; ++w) {
                    for (int f = 0; f < NFIELDS; ++f) savedF[f][w] = p.f[f][w];
                    savedV[w] = p.voice[w]; savedCh[w] = p.channel[w]; savedMk[w] = p.midiKey[w];
                    savedAge[w] = p.age[w]; savedKp[w] = p.kpres[w]; savedRng[w] = p.rng[w]; savedNrng[w] = p.nrng[w];
                }
                for (uint32_t vi = 0; vi < savedN; ++vi) {
                    const float kp = vi < uint32_t(W) ? savedKp[vi] : p.kpres[vi];
                    Ctl vc = c;
                    int16_t raw[kDests];
                    boxRaw(s, baseSrc[si], knob_[si], raw, dest_[si], mod_[si], kp);
                    vc.lfoPitch[0] = t.pitchSemi[raw[DPitchDepth1]]; vc.lfoPitch[1] = t.pitchSemi[raw[DPitchDepth2]]; vc.lfoPitch[2] = t.pitchSemi[raw[DPitchDepth3]];
                    if (s.plan.osc[0] != Wave::Off) vc.osc[0] = t.oscLevel[raw[DOscLevel1]];
                    if (s.plan.osc[1] != Wave::Off) vc.osc[1] = t.oscLevel[raw[DOscLevel2]];
                    if (s.plan.osc[2] != Wave::Off) vc.osc[2] = t.oscLevel[raw[DOscLevel3]];
                    for (int f = 0; f < 2; ++f) {
                        const Dest dc = f ? DCutoff2 : DCutoff, dd = f ? DFegDepth2 : DFegDepth, dr = f ? DReso2 : DReso;
                        vc.cut[f] = t.cutSemi[raw[dc]];
                        const float steps = float(raw[dd]) + (f ? 0.f : s.fegOffSteps);
                        vc.feg[f] = kFegSemisPerStep * (steps < -192.f ? -192.f : steps > 192.f ? 192.f : steps);
                        vc.res[f] = float(raw[dr]);
                    }
                    for (int o = 0; o < 3; ++o) vc.freq[o] = float(raw[DFreq1 + o] + raw[DPitch]) * 0.01f;
                    vc.pwRaw[0] = float(raw[DPw1]); vc.pwRaw[1] = float(raw[DPw2]); vc.pwRaw[2] = float(raw[DPw3]);
                    vc.pwDepth[0] = float(raw[DPwLfo1] - 128); vc.pwDepth[1] = float(raw[DPwLfo2] - 128);
                    if (raw[DSat1] != s.stored[DSat1] || raw[DSat2] != s.stored[DSat2]) {
                        float g = 1.f, f1 = 0.f, f2 = 0.f;
                        for (int f = 0; f < 2; ++f) {
                            if (!s.flt[f].type) continue;
                            int d = raw[DSat1 + f]; if (d > kSatFiltDrives - 1) d = kSatFiltDrives - 1;
                            if (d > 0) { (f ? f2 : f1) = t.satFiltIn[d] * g * (f ? s.f1OutGain : 1.f); g *= t.satFiltGain[d]; }
                        }
                        vc.satDrive[0] = uint8_t(raw[DSat1]); vc.satDrive[1] = uint8_t(raw[DSat2]);
                        vc.satF1 = f1; vc.satF2 = f2; vc.satCa = s.satAmpIn * g;
                        vc.sat = vc.satF1 != 0.f || vc.satF2 != 0.f || vc.satCa != 0.f || s.hasSatVel;
                        vc.level = s.levelBase * g * s.satAmpGain;
                    }
                    if (raw[DLfoCutDepth] != s.stored[DLfoCutDepth]) vc.lfoCut[0] = float(raw[DLfoCutDepth] - 256) * s.lfoCutPerStep;
                    if (raw[DLfoCutDepth2] != s.stored[DLfoCutDepth2]) vc.lfoCut[1] = float(raw[DLfoCutDepth2] - 256) * s.lfoCutPerStep;
                    for (int o = 0; o < 3; ++o)
                        if (raw[DWave1 + o] != s.stored[DWave1 + o]) { const int w = raw[DWave1 + o]; vc.wave[o] = uint8_t(w); vc.tab[o] = waveTable(w, w != 2 || s.plan.osc[o] != Wave::Pulse); vc.stride[o] = w == 4 ? 0.f : float(kTabN + 1); }
                    if (raw[DAmpLfo] != s.stored[DAmpLfo]) vc.lfoAmp = t.lfoAmp[raw[DAmpLfo]];
                    if (sy) for (int o = 0; o < 3; ++o) { vc.sync[o] = raw[DSync1 + o]; vc.syncEg[o] = float(raw[DSyncEg1 + o] - 256) * s.syncEgStep; vc.syncLfo[o] = float(raw[DSyncLfo1 + o] - 256) * s.syncLfoStep; }
                    if (sh) for (int o = 0; o < 3; ++o) vc.shaper[o] = float(raw[DShaper1 + o]);
                    if (s.plan.mod3) for (int o = 0; o < 2; ++o) { vc.fmRaw[o] = uint8_t(raw[DFm1 + o]); vc.ringRaw[o] = uint8_t(raw[DRing1 + o]); vc.fm[o] = t.fmIdx[raw[DFm1 + o]]; vc.ring[o] = t.ringMix[raw[DRing1 + o]]; }
                    if (s.plan.noise && (raw[DNoise] != s.stored[DNoise] || raw[DNoiseTone] != s.stored[DNoiseTone])) {
                        vc.noiseAmp = t.noiseLevel[raw[DNoise]] * s.noiseGain; vc.noiseLow = t.noiseLow[raw[DNoiseTone]]; vc.noiseHigh = t.noiseHigh[raw[DNoiseTone]];
                        vc.noiseC = lane0(omexp(splat(float(6.283185307179586 / sr_) * t.noiseCorner[raw[DNoiseTone]])));
                    }
                    vc.panBox = raw[DPan]; vc.balL = vc.balR = 1.f;
                    if (raw[DPan]) { const int a = raw[DPan] < 0 ? -raw[DPan] : raw[DPan]; (raw[DPan] > 0 ? vc.balL : vc.balR) = t.panFar[a]; }
                    if (raw[DUniDet] != s.stored[DUniDet] || raw[DUniSpread] != s.stored[DUniSpread])
                        for (int k = 0; k < 4; ++k) { vc.uniDet[k] = s.uniMul[k] * float(raw[DUniDet]); vc.uniL[k] = s.uniGain[raw[DUniSpread]][0][k]; vc.uniR[k] = s.uniGain[raw[DUniSpread]][1][k]; }
                    if (raw[DLfoSpeed] != s.stored[DLfoSpeed] || raw[DLfoAll]) {
                        const int st[5] = {raw[DLfoSpeed], s.lfoSpeed[0], s.lfoSpeed[1], s.lfoSpeed[2], s.lfoSpeed[3]};
                        for (int k = 0; k < 5; ++k) {
                            if (k && !raw[DLfoAll]) break;
                            const int v = st[k] + raw[DLfoAll], u = v < 0 ? 0 : v > 415 ? 415 : v;
                            const float r = t.lfoHz[u] * float(1 / sr_); vc.lfoRate[k] = r < kLfoMaxRate ? r : kLfoMaxRate;
                        }
                    }
                    // Load voice vi into slot 0, clear 1..W-1, run 1-voice lane, write updated slot 0 back.
                    if (vi < uint32_t(W)) {
                        for (int f = 0; f < NFIELDS; ++f) p.f[f][0] = savedF[f][vi];
                        p.voice[0] = savedV[vi]; p.channel[0] = savedCh[vi]; p.midiKey[0] = savedMk[vi];
                        p.age[0] = savedAge[vi]; p.kpres[0] = savedKp[vi]; p.rng[0] = savedRng[vi]; p.nrng[0] = savedNrng[vi];
                    } else {
                        for (int f = 0; f < NFIELDS; ++f) p.f[f][0] = p.f[f][vi];
                        p.voice[0] = p.voice[vi]; p.channel[0] = p.channel[vi]; p.midiKey[0] = p.midiKey[vi];
                        p.age[0] = p.age[vi]; p.kpres[0] = p.kpres[vi]; p.rng[0] = p.rng[vi]; p.nrng[0] = p.nrng[vi];
                    }
                    for (int w = 1; w < W; ++w) clearPos(p, uint32_t(w));
                    p.n = 1;
                    s.kernel->run(p, s, vc, accL, accR, 1);
                    if (vi < uint32_t(W)) {
                        for (int f = 0; f < NFIELDS; ++f) savedF[f][vi] = p.f[f][0];
                        savedRng[vi] = p.rng[0]; savedNrng[vi] = p.nrng[0];
                    } else {
                        for (int f = 0; f < NFIELDS; ++f) p.f[f][vi] = p.f[f][0];
                        p.rng[vi] = p.rng[0]; p.nrng[vi] = p.nrng[0];
                    }
                }
                for (int w = 0; w < W; ++w) {
                    for (int f = 0; f < NFIELDS; ++f) p.f[f][w] = savedF[f][w];
                    p.voice[w] = savedV[w]; p.channel[w] = savedCh[w]; p.midiKey[w] = savedMk[w];
                    p.age[w] = savedAge[w]; p.kpres[w] = savedKp[w]; p.rng[w] = savedRng[w]; p.nrng[w] = savedNrng[w];
                }
                p.n = savedN;
            }
            float* const l = L[si] + done; float* const r = R[si] + done;
            for (int k = 0; k < n; ++k) { l[k] += hsum(accL[k]); r[k] += hsum(accR[k]); }
            if (ending_[si]) reap_(si);  // only a sound with a voice releasing or fading can lose one
        }
        done += uint32_t(n);
    }
    for (uint32_t b = 0; b < nb; ++b) { const Pool& p = pool_[busy[b]]; for (uint32_t i = 0; i < p.n; ++i) slot_[p.voice[i]].age += frames; }
}

uint32_t Core::voiceCount() const { uint32_t n = npending_; for (auto& p : pool_) n += p.n; return n; }

VoiceState Core::voice(uint32_t v) const {
    if (v >= kMaxVoices) return {false, false, 0.f, 0};
    if (pending_[v].active) return {true, false, 0.f, 0};
    if (slot_[v].sound < 0) return {false, false, 0.f, 0};
    if (slot_[v].parked) return {true, false, 0.f, slot_[v].age};  // a mono sound's held key: sounding through the newer note
    const Pool& p = pool_[slot_[v].sound]; const uint32_t i = slot_[v].pos;
    return {true, p.f[ASTG][i] >= kStageRelease || p.f[DFADE][i] > 0.f, p.f[AENV][i] * p.f[VOL][i] * p.f[VELG][i] * p.f[FADE][i], slot_[v].age};
}

float Core::output(uint32_t v) const {
    const VoiceState st = voice(v);
    return st.sounding ? st.level * sound_[slot_[v].sound].level * sound_[slot_[v].sound].gain : 0.f;
}

}  // namespace vcore

namespace vcore {
// Instructions per 128-frame block, measured with callgrind on aarch64 (g++ 13 -O3 -mcpu=cortex-a53, NEON,
// two lanes interleaved; tools/cost/cg.sh, plan-* runs: 8 voices held, docs/cost.md). Per voice at full
// lanes of 4; a partly filled lane costs as a full one. A table read (a saw, or a pulse of width 0.5)
// is measured; any other pulse width is two reads, counted as such (not measured).
Cost estimateCost(const PlanDesc& d) {
    constexpr double kBase = 3010, kRead = 1670, kOsc3 = 2225, kTwoSections = 2810, kOneSection = 2175, kLfo = 130, kOscLfo = 416, kBox = 47, kRest = 216,
                     kSat = 228,  // the saturators' stage (round 7 plan 15 against plan 10: 1.8k a block at 8 voices)
                     kSyncKernel = 900, kSync = 1050, kShaper = 500, kFm = 235, kNoise = 1100, kFolder = 1200;  // the sync kernels (their per-oscillator loops, the high-pass) and each synced oscillator with
                                                       // its EG (va-units-2026-12-14: plans 17 and 18 against probe A, +2.36k and +3.41k a voice)
    double v = kBase + kBox * d.boxes;  // the boxes run once per sound a step: their share at 8 voices
    for (int n = 0; n < 2; ++n) v += d.osc[n] == Wave::Saw ? kRead : d.osc[n] == Wave::Pulse ? 2 * kRead : 0;
    if (d.osc[2] != Wave::Off) v += kOsc3;  // its read, pitch and drift (plan 10: 2.2k a voice)
    for (bool l : d.oscLfo) v += l ? kOscLfo : 0;  // the LFO and the width's ramp (plan 11: with the second read, 2.1k)
    // a filter of two sections (LPF24, HPF24; round 5 plans 4 and 14: 2.8k a voice at 48 kHz, its poles mapped), any other type as a
    // section and a one-pole (LPF18, plan 12: 2.2k; LPF12, LPF6 and their high-passes not measured, counted so); the base 3.0k: the
    // control step is one call a lane (round 5: shared by the lane variants, for code size)
    for (int f = 0; f < 2; ++f) if (d.filter[f]) v += d.filter[f] == 1 || d.filter[f] == 5 ? kTwoSections : kOneSection;
    for (bool l : d.lfo) v += l ? kLfo : 0;
    if (d.sat) v += kSat;
    if (d.sync[0] || d.sync[1] || d.sync[2] || d.shaper[0] || d.shaper[1] || d.shaper[2] || d.mod3 || d.noise || d.folder || d.waveBox) v += kSyncKernel;
    if (d.folder) v += kFolder;
    if (d.noise) v += kNoise;  // plan 20: +2.0k a voice with the kernels
    for (bool x : d.sync) v += x ? kSync : 0;
    for (bool x : d.shaper) v += x ? kShaper : 0;
    if (d.mod3 && d.osc[2] == Wave::Off) v += kOsc3;  // oscillator 3 runs as the modulator (plan 19: +3.36k a voice with the kernels)
    for (int o = 0; o < 2; ++o) v += d.fm[o] || d.ring[o] ? kFm : 0;  // the modulated read (FM and ring share it; plan 21 as plan 19)
    return {v, kRest};  // rest: the whole core with no voice sounding (a sound adds nothing at rest)
}
}  // namespace vcore
