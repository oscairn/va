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
