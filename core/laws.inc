// SPDX-License-Identifier: AGPL-3.0-or-later
// Laws fitted to our own recordings of the reference instrument's audio output (probe patches played through it and
// recorded; measurement run conv-laws (2026-11-13) and va-core (2026-11-14), outside this repository), written as knot
// tables by our measurement scripts; edited by hand since (laws.cpp holds the later measured extensions).
// Each table: raw values (x) and the law's value (y), linear between knots; `lo..hi` is the measured range.

// oscillator out level -> linear amplitude; measured 80..511
constexpr float kOscLevelX[] = {80, 88, 96, 104, 112, 120, 128, 136, 144, 152, 160, 168, 176, 184, 192, 200, 208, 216, 224, 232, 240, 248, 256, 264, 272, 280, 288, 296, 304, 312, 320, 328, 336, 344, 352, 360, 368, 376, 384, 392, 400, 408, 416, 424, 432, 440, 448, 456, 464, 472, 480, 488, 496, 504, 511};
constexpr float kOscLevelY[] = {0.290496, 0.309719, 0.328218, 0.346186, 0.363488, 0.380798, 0.397445, 0.413733, 0.429901, 0.445501, 0.461182, 0.476314, 0.491508, 0.506115, 0.520718, 0.535095, 0.549642, 0.56365, 0.577366, 0.590914, 0.604676, 0.617762, 0.630899, 0.64397, 0.657014, 0.669983, 0.682673, 0.695462, 0.707813, 0.72015, 0.732383, 0.744719, 0.756786, 0.768268, 0.780002, 0.791748, 0.803793, 0.81516, 0.826484, 0.837842, 0.849395, 0.860572, 0.872275, 0.88293, 0.89414, 0.905247, 0.916036, 0.926737, 0.937666, 0.948821, 0.959327, 0.970269, 0.981006, 0.991621, 1};
constexpr Law kOscLevel{kOscLevelX, kOscLevelY, 55, 80, 511};

// amplitude level -> dB; measured 56..511
constexpr float kAmpLevelX[] = {56, 64, 72, 80, 88, 96, 104, 112, 120, 128, 136, 144, 152, 160, 168, 176, 184, 192, 200, 208, 216, 224, 232, 240, 248, 256, 264, 272, 280, 288, 296, 304, 312, 320, 328, 336, 344, 352, 360, 368, 376, 384, 392, 400, 408, 416, 424, 432, 440, 448, 456, 464, 472, 480, 488, 496, 504, 511};
constexpr float kAmpLevelY[] = {-39.3058, -36.9922, -34.9501, -33.1251, -31.4555, -29.9432, -28.5527, -27.2809, -26.0667, -24.9524, -23.9049, -22.9035, -21.9755, -21.0723, -20.2326, -19.4147, -18.6531, -17.9119, -17.2077, -16.5122, -15.8618, -15.2398, -14.631, -14.0276, -13.4655, -12.9129, -12.383, -11.8644, -11.3585, -10.8743, -10.391, -9.93231, -9.48196, -9.04369, -8.60526, -8.18307, -7.7872, -7.38864, -6.99665, -6.60058, -6.23191, -5.8696, -5.5155, -5.16013, -4.82117, -4.47108, -4.15411, -3.82472, -3.50236, -3.19295, -2.89106, -2.58622, -2.27869, -1.99243, -1.6993, -1.41507, -1.13712, -0.903876};
constexpr Law kAmpLevel{kAmpLevelX, kAmpLevelY, 58, 56, 511};

// amplitude EG attack -> time constant (s), charging toward 1.5 and stopping at 1; measured 100..255
constexpr float kAmpAttackX[] = {100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144, 148, 152, 156, 160, 164, 168, 172, 176, 180, 184, 188, 192, 196, 200, 204, 208, 212, 216, 220, 224, 228, 232, 236, 240, 244, 248, 252, 255};
constexpr float kAmpAttackY[] = {0.07269399, 0.08483186, 0.1032047, 0.1197718, 0.1448603, 0.1738261, 0.199835, 0.2270149, 0.2835325, 0.3546129, 0.4089318, 0.4711303, 0.5783962, 0.7116156, 0.8182706, 0.9470877, 1.157097, 1.415351, 1.638721, 1.89264, 2.315911, 2.837204, 3.276079, 3.786382, 4.636673, 5.674723, 6.555792, 7.568304, 9.262811, 11.34308, 13.10023, 15.13608, 18.53821, 22.69512, 26.21517, 30.29778, 37.1101, 45.45194, 52.54166, 58.56229};
constexpr Law kAmpAttack{kAmpAttackX, kAmpAttackY, 40, 100, 255};

// amplitude EG decay -> time constant (s); measured 100..255
constexpr float kAmpDecayX[] = {100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144, 148, 152, 156, 160, 164, 168, 172, 176, 180, 184, 188, 192, 196, 200, 204, 208, 212, 216, 220, 224, 228, 232, 236, 240, 244, 248, 252, 255};
constexpr float kAmpDecayY[] = {0.01405376, 0.01609058, 0.01963199, 0.02376398, 0.02731714, 0.03117536, 0.03774737, 0.04589657, 0.05367857, 0.0625, 0.07562725, 0.09179313, 0.1070784, 0.1254682, 0.1520386, 0.1843152, 0.2149135, 0.2508041, 0.3040084, 0.3678698, 0.4295795, 0.5015829, 0.6086691, 0.7368639, 0.8600605, 1.00531, 1.216545, 1.473268, 1.720169, 2.008711, 2.432989, 2.947782, 3.442532, 4.024613, 4.866518, 5.895606, 6.89213, 8.044373, 9.824609, 11.41865};
constexpr Law kAmpDecay{kAmpDecayX, kAmpDecayY, 40, 100, 255};

// amplitude EG release (above the low-release threshold) -> time constant (s); measured 112..255
constexpr float kAmpReleaseX[] = {112, 116, 120, 124, 128, 132, 136, 140, 144, 148, 152, 156, 160, 164, 168, 172, 176, 180, 184, 188, 192, 196, 200, 204, 208, 212, 216, 220, 224, 228, 232, 236, 240, 244, 248, 252, 255};
constexpr float kAmpReleaseY[] = {0.02432072, 0.02815471, 0.03290932, 0.0389806, 0.04611852, 0.05426854, 0.06326538, 0.07631868, 0.09234131, 0.1077209, 0.1261482, 0.1520811, 0.1842843, 0.2149539, 0.2508304, 0.3038599, 0.3679338, 0.4301978, 0.5015968, 0.6081335, 0.7358533, 0.8582977, 1.002498, 1.214953, 1.47139, 1.717607, 2.005275, 2.428322, 2.941802, 3.435809, 4.010856, 4.859103, 5.884011, 6.870047, 8.025771, 9.806375, 11.3909};
constexpr Law kAmpRelease{kAmpReleaseX, kAmpReleaseY, 37, 112, 255};

// filter EG decay -> time constant (s); measured 144..208
constexpr float kFegDecayX[] = {144, 148, 152, 156, 160, 164, 168, 172, 176, 180, 184, 188, 192, 196, 200, 204, 208};
constexpr float kFegDecayY[] = {0.09438556, 0.1122494, 0.1335085, 0.1620045, 0.1965986, 0.2289998, 0.2667505, 0.3229769, 0.3910709, 0.4566108, 0.5331451, 0.6455899, 0.7817613, 0.9128375, 1.065898, 1.292156, 1.566451};
constexpr Law kFegDecay{kFegDecayX, kFegDecayY, 17, 144, 208};

// filter EG release -> time constant (s); measured 128..208
constexpr float kFegReleaseX[] = {128, 132, 136, 140, 144, 148, 152, 156, 160, 164, 168, 172, 176, 180, 184, 188, 192, 196, 200, 204, 208};
constexpr float kFegReleaseY[] = {0.04919515, 0.05739146, 0.06696309, 0.0810154, 0.09803223, 0.1144191, 0.1335548, 0.1616584, 0.1956919, 0.2284639, 0.2667336, 0.3229554, 0.3910449, 0.4565868, 0.5331229, 0.645572, 0.7817504, 0.9128312, 1.065898, 1.290795, 1.563165};
constexpr Law kFegRelease{kFegReleaseX, kFegReleaseY, 21, 128, 208};

// EG attack under the attack table -> time constant (s): onset-to-90 % times averaged over 5 or more renders per knot; measured 0..96
constexpr float kShortAttackX[] = {0, 40, 48, 56, 64, 72, 80, 88, 96};
constexpr float kShortAttackY[] = {0.002575378, 0.01038036, 0.01187441, 0.01650446, 0.0218231, 0.02448429, 0.03253192, 0.04749765, 0.06024561};
constexpr Law kShortAttack{kShortAttackX, kShortAttackY, 9, 0, 96};

// oscillator pitch: distance from 504 -> cents (symmetric), fit within 0.04 cents; measured 0..504
constexpr float kPitchCentsX[] = {0, 80, 124, 294, 394, 454, 504};
constexpr float kPitchCentsY[] = {0, 8, 30, 200, 400, 700, 1200};
constexpr Law kPitchCents{kPitchCentsX, kPitchCentsY, 7, 0, 504};

// Self sync (measurement run va-units-2026-12-14, outside this repository: sines and saws at keys 24-108, the slave's ratio fitted per
// period through the window and the high-pass, or from harmonics 1-16 at high keys).
// sync pitch -> the slave's octaves over its oscillator: 2^(S / 48) within 0.4 % at 4-64, exact at 96-192; measured 0..192
constexpr float kSyncOctX[] = {0, 192};
constexpr float kSyncOctY[] = {0, 4};
constexpr Law kSyncOct{kSyncOctX, kSyncOctY, 2, 0, 192};
// the oscillator's octaves over key 72 at octave 3 (523.25 Hz) -> the factor the whole sync pitch is scaled by (1 below); keys 72-108
// and two octave shifts within 0.4 steps; measured 0..3
constexpr float kSyncKeyX[] = {0, 4};
constexpr float kSyncKeyY[] = {1, 0};
constexpr Law kSyncKey{kSyncKeyX, kSyncKeyY, 2, 0, 3};
// sync EG depth -> sync pitch steps at the oscillator EG's top: depths 192-448 at sustain 511 (448 at 256 and 128), box 129 within
// 0.1 step; measured 192..448
constexpr float kSyncEgX[] = {64, 448};
constexpr float kSyncEgY[] = {-192, 192};
constexpr Law kSyncEg{kSyncEgX, kSyncEgY, 2, 192, 448};
// sync LFO depth -> sync pitch steps at the LFO's peak: 224 and 288 (+-15.85 for 16), 320, box 130 (+-48); measured 224..448
constexpr float kSyncLfoX[] = {64, 448};
constexpr float kSyncLfoY[] = {-96, 96};
constexpr Law kSyncLfo{kSyncLfoX, kSyncLfoY, 2, 224, 448};

// FM level -> log2 of the phase modulation index (radians, a sine modulator at full scale) that oscillator 3's waveform drives oscillator
// 1 or 2's phase with (measurement run va-units-2026-12-14: a sine carrier at key 60 and a sine modulator at 622 Hz, the index from the
// first sidebands or a Bessel fit; the same with the modulator at 156 and 1245 Hz, at keys 36 and 84 and on oscillator 2: phase
// modulation, key independent); under 8 the index falls linearly to 0 at 4 (4: under the readings' floor, 1e-6); measured 8..255
constexpr float kFmIndexX[] = {8, 16, 24, 32, 48, 64, 80, 96, 128, 160, 192, 224, 255};
constexpr float kFmIndexY[] = {-11.347f, -9.761f, -8.762f, -8.025f, -6.762f, -5.823f, -5.043f, -4.259f, -2.699f, -1.145f, 0.407f, 1.959f, 3.464f};
constexpr Law kFmIndex{kFmIndexX, kFmIndexY, 13, 8, 255};

// Noise (measurement run va-units-2026-12-14: oscillators off, filters thru; Welch spectra of 2.2 s, RMS). Out level -> dB re 511
// (40 log10(level / 511) within 0.03 dB at every reading); under 8 linear in amplitude to 0; measured 8..511
constexpr float kNoiseLevelX[] = {8, 16, 32, 64, 96, 128, 160, 192, 256, 320, 384, 448, 480, 511};
constexpr float kNoiseLevelY[] = {-72.22f, -60.18f, -48.16f, -36.10f, -29.03f, -24.04f, -20.18f, -17.04f, -12.04f, -8.13f, -4.96f, -2.28f, -1.08f, 0};
constexpr Law kNoiseLevel{kNoiseLevelX, kNoiseLevelY, 14, 8, 511};
// tone -> the engine's first-order shelf on the white source (high x + (low - high) x a one-pole low-pass y += c (x - y), c = 1 - e^(-2 pi
// corner / rate)): the gain under the corner (dB), over it (dB; -120 for none) and the corner (Hz), fitted with this digital response at
// 44.1 kHz to each tone's 1/6-octave bands 100 Hz-18 kHz within 0.24-0.56 dB rms (near 64 the shelf only carries the reference's roll-off
// at the top of the band); measured 0..127
constexpr float kNoiseToneX[] = {0, 2, 4, 8, 12, 16, 24, 32, 40, 48, 56, 60, 62, 64, 66, 68, 72, 80, 88, 96, 104, 112, 120, 124, 127};
constexpr float kNoiseLowY[] = {8.36f, 7.14f, 7.54f, 7.01f, 6.17f, 5.52f, 4.46f, 4.02f, 2.73f, 1.78f, 0.98f, 0.33f, 0.38f, 0.23f, 0.28f, 0.25f, -0.50f, -1.72f, -1.88f, -2.53f, -3.26f, -5.12f, -7.51f, -10.05f, -14.48f};
constexpr Law kNoiseLow{kNoiseToneX, kNoiseLowY, 25, 0, 127};
constexpr float kNoiseHighY[] = {-120, -28.04f, -21.46f, -15.74f, -12.63f, -10.60f, -7.35f, -5.40f, -3.39f, -2.43f, -1.65f, -4.30f, -3.55f, -10.70f, -13.53f, -25.81f, 0.25f, 0.60f, 1.28f, 1.84f, 2.75f, 3.41f, 4.38f, 4.71f, 4.79f};
constexpr Law kNoiseHigh{kNoiseToneX, kNoiseHighY, 25, 0, 127};
constexpr float kNoiseCornerY[] = {170, 214, 214, 254, 319, 390, 464, 494, 633, 910, 1798, 7865, 7618, 13550, 14780, 17120, 421, 862, 1357, 1782, 2819, 3738, 5296, 6117, 6863};
constexpr Law kNoiseCorner{kNoiseToneX, kNoiseCornerY, 25, 0, 127};

// ring level -> the share of the product with oscillator 3's waveform (unit for a full-scale sine), the oscillator's own output keeping
// 1 - it (measurement run va-units-2026-12-14: a sine at key 60 and a sine on oscillator 3 at 622 Hz; the carrier and both product lines
// at 9 levels 16-255, within 0.03 dB of the line); measured 16..255
constexpr float kRingX[] = {0, 255};
constexpr float kRingY[] = {0, 1};
constexpr Law kRing{kRingX, kRingY, 2, 16, 255};

// Wave shaper on a sine (measurement run va-units-2026-12-14: a sine at key 48 at 19 values 4-255, keys 36/72/96, out levels 256/128,
// EG depth held on 8 takes, LFO depth on 3 takes, box 131 on 3 takes; square unchanged at 64 and 192). For unit-amplitude sine x and
// shaper value v (0-255): y = (1 - m) x + m H(k x) before the out level, with m = v / 255 and k = v / 256 (255 read as 256). H(u) is
// read from the value-255 take (harmonics 1-100 with the reference's 16.7 Hz high-pass undone, DC shifted to H(0) = 0, polarity matched
// to the engine's oscillators), 257 uniform knots on [-1, 1]; residual -47 to -54 dB across all 19 sine takes (harmonics 1-100, no gain
// fitted); measured -1..1
constexpr float kWaveShaperX[] = {
    -1, -0.99219f, -0.98438f, -0.97656f, -0.96875f, -0.96094f, -0.95312f, -0.94531f, -0.9375f, -0.92969f, -0.92188f, -0.91406f, -0.90625f, -0.89844f, -0.89062f, -0.88281f,
    -0.875f, -0.86719f, -0.85938f, -0.85156f, -0.84375f, -0.83594f, -0.82812f, -0.82031f, -0.8125f, -0.80469f, -0.79688f, -0.78906f, -0.78125f, -0.77344f, -0.76562f, -0.75781f,
    -0.75f, -0.74219f, -0.73438f, -0.72656f, -0.71875f, -0.71094f, -0.70312f, -0.69531f, -0.6875f, -0.67969f, -0.67188f, -0.66406f, -0.65625f, -0.64844f, -0.64062f, -0.63281f,
    -0.625f, -0.61719f, -0.60938f, -0.60156f, -0.59375f, -0.58594f, -0.57812f, -0.57031f, -0.5625f, -0.55469f, -0.54688f, -0.53906f, -0.53125f, -0.52344f, -0.51562f, -0.50781f,
    -0.5f, -0.49219f, -0.48438f, -0.47656f, -0.46875f, -0.46094f, -0.45312f, -0.44531f, -0.4375f, -0.42969f, -0.42188f, -0.41406f, -0.40625f, -0.39844f, -0.39062f, -0.38281f,
    -0.375f, -0.36719f, -0.35938f, -0.35156f, -0.34375f, -0.33594f, -0.32812f, -0.32031f, -0.3125f, -0.30469f, -0.29688f, -0.28906f, -0.28125f, -0.27344f, -0.26562f, -0.25781f,
    -0.25f, -0.24219f, -0.23438f, -0.22656f, -0.21875f, -0.21094f, -0.20312f, -0.19531f, -0.1875f, -0.17969f, -0.17188f, -0.16406f, -0.15625f, -0.14844f, -0.14062f, -0.13281f,
    -0.125f, -0.11719f, -0.10938f, -0.10156f, -0.09375f, -0.085938f, -0.078125f, -0.070312f, -0.0625f, -0.054688f, -0.046875f, -0.039062f, -0.03125f, -0.023438f, -0.015625f, -0.007812f,
    0, 0.007812f, 0.015625f, 0.023438f, 0.03125f, 0.039062f, 0.046875f, 0.054688f, 0.0625f, 0.070312f, 0.078125f, 0.085938f, 0.09375f, 0.10156f, 0.10938f, 0.11719f,
    0.125f, 0.13281f, 0.14062f, 0.14844f, 0.15625f, 0.16406f, 0.17188f, 0.17969f, 0.1875f, 0.19531f, 0.20312f, 0.21094f, 0.21875f, 0.22656f, 0.23438f, 0.24219f,
    0.25f, 0.25781f, 0.26562f, 0.27344f, 0.28125f, 0.28906f, 0.29688f, 0.30469f, 0.3125f, 0.32031f, 0.32812f, 0.33594f, 0.34375f, 0.35156f, 0.35938f, 0.36719f,
    0.375f, 0.38281f, 0.39062f, 0.39844f, 0.40625f, 0.41406f, 0.42188f, 0.42969f, 0.4375f, 0.44531f, 0.45312f, 0.46094f, 0.46875f, 0.47656f, 0.48438f, 0.49219f,
    0.5f, 0.50781f, 0.51562f, 0.52344f, 0.53125f, 0.53906f, 0.54688f, 0.55469f, 0.5625f, 0.57031f, 0.57812f, 0.58594f, 0.59375f, 0.60156f, 0.60938f, 0.61719f,
    0.625f, 0.63281f, 0.64062f, 0.64844f, 0.65625f, 0.66406f, 0.67188f, 0.67969f, 0.6875f, 0.69531f, 0.70312f, 0.71094f, 0.71875f, 0.72656f, 0.73438f, 0.74219f,
    0.75f, 0.75781f, 0.76562f, 0.77344f, 0.78125f, 0.78906f, 0.79688f, 0.80469f, 0.8125f, 0.82031f, 0.82812f, 0.83594f, 0.84375f, 0.85156f, 0.85938f, 0.86719f,
    0.875f, 0.88281f, 0.89062f, 0.89844f, 0.90625f, 0.91406f, 0.92188f, 0.92969f, 0.9375f, 0.94531f, 0.95312f, 0.96094f, 0.96875f, 0.97656f, 0.98438f, 0.99219f,
    1
};
constexpr float kWaveShaperY[] = {
    -1.0254f, -1.0253f, -1.0254f, -1.0257f, -1.0249f, -1.0255f, -1.0248f, -1.0249f, -1.0251f, -1.0243f, -1.0247f, -1.0248f,
    -1.0239f, -1.024f, -1.0246f, -1.024f, -1.0234f, -1.0238f, -1.0242f, -1.0236f, -1.0229f, -1.0232f, -1.0237f, -1.0235f,
    -1.0226f, -1.0223f, -1.0229f, -1.0233f, -1.0228f, -1.0219f, -1.0217f, -1.0223f, -1.0229f, -1.0225f, -1.0215f, -1.021f,
    -1.0214f, -1.0222f, -1.0223f, -1.0215f, -1.0205f, -1.0203f, -1.021f, -1.0219f, -1.0218f, -1.0208f, -1.0196f, -1.0194f,
    -1.0203f, -1.0214f, -1.0215f, -1.0205f, -1.019f, -1.0184f, -1.0191f, -1.0205f, -1.0213f, -1.0207f, -1.0189f, -1.0174f,
    -1.0173f, -1.0189f, -1.0207f, -1.0213f, -1.0198f, -1.0172f, -1.0154f, -1.016f, -1.0187f, -1.0215f, -1.022f, -1.0192f,
    -1.0144f, -1.0115f, -1.0134f, -1.0201f, -1.026f, -1.0213f, -0.99511f, -0.94022f, -0.85645f, -0.75182f, -0.64028f, -0.53735f,
    -0.45546f, -0.401f, -0.37401f, -0.37013f, -0.38364f, -0.40993f, -0.44644f, -0.49207f, -0.54575f, -0.60525f, -0.66698f, -0.72672f,
    -0.78091f, -0.82764f, -0.86684f, -0.89965f, -0.92743f, -0.95096f, -0.9702f, -0.98472f, -0.99434f, -0.99966f, -1.002f, -1.003f,
    -1.0038f, -1.0046f, -1.0045f, -1.0025f, -0.99737f, -0.98845f, -0.97563f, -0.95885f, -0.93756f, -0.9104f, -0.87523f, -0.82973f,
    -0.7721f, -0.70174f, -0.61947f, -0.52733f, -0.42795f, -0.32387f, -0.2171f, -0.1089f, 0, 0.10908f, 0.2176f, 0.32442f,
    0.42787f, 0.52588f, 0.61624f, 0.69691f, 0.76636f, 0.8239f, 0.86982f, 0.90537f, 0.93243f, 0.95308f, 0.96905f, 0.98143f,
    0.99064f, 0.99667f, 0.99958f, 0.99974f, 0.99784f, 0.99461f, 0.99032f, 0.98441f, 0.97553f, 0.96198f, 0.94226f, 0.91561f,
    0.88198f, 0.84168f, 0.7948f, 0.7409f, 0.67936f, 0.6102f, 0.53499f, 0.45731f, 0.3822f, 0.31474f, 0.25852f, 0.21475f,
    0.18285f, 0.16232f, 0.15499f, 0.16617f, 0.20362f, 0.27425f, 0.37981f, 0.51363f, 0.66047f, 0.80002f, 0.91315f, 0.98812f,
    1.0241f, 1.0306f, 1.0221f, 1.0126f, 1.0098f, 1.0141f, 1.0209f, 1.0251f, 1.0241f, 1.0198f, 1.0157f, 1.015f,
    1.0178f, 1.0217f, 1.0238f, 1.0227f, 1.0196f, 1.0173f, 1.0175f, 1.02f, 1.0228f, 1.0235f, 1.0219f, 1.0195f,
    1.0185f, 1.0198f, 1.0222f, 1.0237f, 1.023f, 1.0209f, 1.0196f, 1.0203f, 1.0224f, 1.0239f, 1.0235f, 1.0216f,
    1.0205f, 1.0213f, 1.0233f, 1.0244f, 1.0235f, 1.0218f, 1.0213f, 1.0228f, 1.0246f, 1.0245f, 1.0229f, 1.022f,
    1.0231f, 1.0249f, 1.025f, 1.0234f, 1.0226f, 1.0241f, 1.0256f, 1.0248f, 1.0233f, 1.0238f, 1.0257f, 1.0256f,
    1.0239f, 1.0244f, 1.0263f, 1.0255f, 1.0241f, 1.0259f, 1.0264f, 1.0246f, 1.0262f, 1.0264f, 1.025f, 1.0273f,
    1.0252f, 1.0275f, 1.0259f, 1.0255f, 1.0257f
};
constexpr Law kWaveShaper{kWaveShaperX, kWaveShaperY, 257, -1, 1};
// wave shaper EG depth -> shaper steps at the oscillator EG's top: 2 (depth - 128), measured at 1, 64, 96, 160, 192, 224, 255 (sustain
// 511) and 192 (sustain 256), every take exact to the integer (-52 to -56 dB residual); measured 1..255
constexpr float kShaperEgX[] = {1, 255};
constexpr float kShaperEgY[] = {-254, 254};
constexpr Law kShaperEg{kShaperEgX, kShaperEgY, 2, 1, 255};
// wave shaper LFO depth -> shaper steps at the oscillator LFO's peak: depth - 128, measured at 160, 192, 255 (+-32, +-64, +-127/-128
// from 128, -49 to -50 dB median residual); measured 160..255
constexpr float kShaperLfoX[] = {1, 255};
constexpr float kShaperLfoY[] = {-127, 127};
constexpr Law kShaperLfo{kShaperLfoX, kShaperLfoY, 2, 160, 255};
