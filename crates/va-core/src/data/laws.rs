// SPDX-License-Identifier: AGPL-3.0-or-later
use crate::laws::Law;
// Laws fitted to our own recordings of the reference instrument's audio output (probe patches played through it and
// recorded; measurement run conv-laws (2026-11-13) and va-core (2026-11-14), outside this repository), written as knot
// tables by our measurement scripts; edited by hand since (laws.cpp holds the later measured extensions).
// Each table: raw values (x) and the law's value (y), linear between knots; `lo..hi` is the measured range.

// oscillator out level -> linear amplitude; measured 80..511
pub(crate) static OSC_LEVEL_X: [f32; 55] = [
    80.0, 88.0, 96.0, 104.0, 112.0, 120.0, 128.0, 136.0, 144.0, 152.0, 160.0, 168.0, 176.0, 184.0, 192.0, 200.0, 208.0,
    216.0, 224.0, 232.0, 240.0, 248.0, 256.0, 264.0, 272.0, 280.0, 288.0, 296.0, 304.0, 312.0, 320.0, 328.0, 336.0,
    344.0, 352.0, 360.0, 368.0, 376.0, 384.0, 392.0, 400.0, 408.0, 416.0, 424.0, 432.0, 440.0, 448.0, 456.0, 464.0,
    472.0, 480.0, 488.0, 496.0, 504.0, 511.0,
];
pub(crate) static OSC_LEVEL_Y: [f32; 55] = [
    0.290496, 0.309719, 0.328218, 0.346186, 0.363488, 0.380798, 0.397445, 0.413733, 0.429901, 0.445501, 0.461182,
    0.476314, 0.491508, 0.506115, 0.520718, 0.535095, 0.549642, 0.56365, 0.577366, 0.590914, 0.604676, 0.617762,
    0.630899, 0.64397, 0.657014, 0.669983, 0.682673, 0.695462, 0.707813, 0.72015, 0.732383, 0.744719, 0.756786,
    0.768268, 0.780002, 0.791748, 0.803793, 0.81516, 0.826484, 0.837842, 0.849395, 0.860572, 0.872275, 0.88293,
    0.89414, 0.905247, 0.916036, 0.926737, 0.937666, 0.948821, 0.959327, 0.970269, 0.981006, 0.991621, 1.0,
];
pub(crate) static OSC_LEVEL: Law = Law {
    x: &OSC_LEVEL_X,
    y: &OSC_LEVEL_Y,
}; // measured 80..511

// amplitude level -> dB; measured 56..511
pub(crate) static AMP_LEVEL_X: [f32; 58] = [
    56.0, 64.0, 72.0, 80.0, 88.0, 96.0, 104.0, 112.0, 120.0, 128.0, 136.0, 144.0, 152.0, 160.0, 168.0, 176.0, 184.0,
    192.0, 200.0, 208.0, 216.0, 224.0, 232.0, 240.0, 248.0, 256.0, 264.0, 272.0, 280.0, 288.0, 296.0, 304.0, 312.0,
    320.0, 328.0, 336.0, 344.0, 352.0, 360.0, 368.0, 376.0, 384.0, 392.0, 400.0, 408.0, 416.0, 424.0, 432.0, 440.0,
    448.0, 456.0, 464.0, 472.0, 480.0, 488.0, 496.0, 504.0, 511.0,
];
pub(crate) static AMP_LEVEL_Y: [f32; 58] = [
    -39.3058, -36.9922, -34.9501, -33.1251, -31.4555, -29.9432, -28.5527, -27.2809, -26.0667, -24.9524, -23.9049,
    -22.9035, -21.9755, -21.0723, -20.2326, -19.4147, -18.6531, -17.9119, -17.2077, -16.5122, -15.8618, -15.2398,
    -14.631, -14.0276, -13.4655, -12.9129, -12.383, -11.8644, -11.3585, -10.8743, -10.391, -9.93231, -9.48196,
    -9.04369, -8.60526, -8.18307, -7.7872, -7.38864, -6.99665, -6.60058, -6.23191, -5.8696, -5.5155, -5.16013,
    -4.82117, -4.47108, -4.15411, -3.82472, -3.50236, -3.19295, -2.89106, -2.58622, -2.27869, -1.99243, -1.6993,
    -1.41507, -1.13712, -0.903876,
];
pub(crate) static AMP_LEVEL: Law = Law {
    x: &AMP_LEVEL_X,
    y: &AMP_LEVEL_Y,
}; // measured 56..511

// amplitude EG attack -> time constant (s), charging toward 1.5 and stopping at 1; measured 100..255
pub(crate) static AMP_ATTACK_X: [f32; 40] = [
    100.0, 104.0, 108.0, 112.0, 116.0, 120.0, 124.0, 128.0, 132.0, 136.0, 140.0, 144.0, 148.0, 152.0, 156.0, 160.0,
    164.0, 168.0, 172.0, 176.0, 180.0, 184.0, 188.0, 192.0, 196.0, 200.0, 204.0, 208.0, 212.0, 216.0, 220.0, 224.0,
    228.0, 232.0, 236.0, 240.0, 244.0, 248.0, 252.0, 255.0,
];
pub(crate) static AMP_ATTACK_Y: [f32; 40] = [
    0.07269399, 0.08483186, 0.1032047, 0.1197718, 0.1448603, 0.1738261, 0.199835, 0.2270149, 0.2835325, 0.3546129,
    0.4089318, 0.4711303, 0.5783962, 0.7116156, 0.8182706, 0.9470877, 1.157097, 1.415351, 1.638721, 1.89264, 2.315911,
    2.837204, 3.276079, 3.786382, 4.636673, 5.674723, 6.555792, 7.568304, 9.262811, 11.34308, 13.10023, 15.13608,
    18.53821, 22.69512, 26.21517, 30.29778, 37.1101, 45.45194, 52.54166, 58.56229,
];
pub(crate) static AMP_ATTACK: Law = Law {
    x: &AMP_ATTACK_X,
    y: &AMP_ATTACK_Y,
}; // measured 100..255

// amplitude EG decay -> time constant (s); measured 100..255
pub(crate) static AMP_DECAY_X: [f32; 40] = [
    100.0, 104.0, 108.0, 112.0, 116.0, 120.0, 124.0, 128.0, 132.0, 136.0, 140.0, 144.0, 148.0, 152.0, 156.0, 160.0,
    164.0, 168.0, 172.0, 176.0, 180.0, 184.0, 188.0, 192.0, 196.0, 200.0, 204.0, 208.0, 212.0, 216.0, 220.0, 224.0,
    228.0, 232.0, 236.0, 240.0, 244.0, 248.0, 252.0, 255.0,
];
pub(crate) static AMP_DECAY_Y: [f32; 40] = [
    0.01405376, 0.01609058, 0.01963199, 0.02376398, 0.02731714, 0.03117536, 0.03774737, 0.04589657, 0.05367857, 0.0625,
    0.07562725, 0.09179313, 0.1070784, 0.1254682, 0.1520386, 0.1843152, 0.2149135, 0.2508041, 0.3040084, 0.3678698,
    0.4295795, 0.5015829, 0.6086691, 0.7368639, 0.8600605, 1.00531, 1.216545, 1.473268, 1.720169, 2.008711, 2.432989,
    2.947782, 3.442532, 4.024613, 4.866518, 5.895606, 6.89213, 8.044373, 9.824609, 11.41865,
];
pub(crate) static AMP_DECAY: Law = Law {
    x: &AMP_DECAY_X,
    y: &AMP_DECAY_Y,
}; // measured 100..255

// amplitude EG release (above the low-release threshold) -> time constant (s); measured 112..255
pub(crate) static AMP_RELEASE_X: [f32; 37] = [
    112.0, 116.0, 120.0, 124.0, 128.0, 132.0, 136.0, 140.0, 144.0, 148.0, 152.0, 156.0, 160.0, 164.0, 168.0, 172.0,
    176.0, 180.0, 184.0, 188.0, 192.0, 196.0, 200.0, 204.0, 208.0, 212.0, 216.0, 220.0, 224.0, 228.0, 232.0, 236.0,
    240.0, 244.0, 248.0, 252.0, 255.0,
];
pub(crate) static AMP_RELEASE_Y: [f32; 37] = [
    0.02432072, 0.02815471, 0.03290932, 0.0389806, 0.04611852, 0.05426854, 0.06326538, 0.07631868, 0.09234131,
    0.1077209, 0.1261482, 0.1520811, 0.1842843, 0.2149539, 0.2508304, 0.3038599, 0.3679338, 0.4301978, 0.5015968,
    0.6081335, 0.7358533, 0.8582977, 1.002498, 1.214953, 1.47139, 1.717607, 2.005275, 2.428322, 2.941802, 3.435809,
    4.010856, 4.859103, 5.884011, 6.870047, 8.025771, 9.806375, 11.3909,
];
pub(crate) static AMP_RELEASE: Law = Law {
    x: &AMP_RELEASE_X,
    y: &AMP_RELEASE_Y,
}; // measured 112..255

// filter EG decay -> time constant (s); measured 144..208
pub(crate) static FEG_DECAY_X: [f32; 17] = [
    144.0, 148.0, 152.0, 156.0, 160.0, 164.0, 168.0, 172.0, 176.0, 180.0, 184.0, 188.0, 192.0, 196.0, 200.0, 204.0,
    208.0,
];
pub(crate) static FEG_DECAY_Y: [f32; 17] = [
    0.09438556, 0.1122494, 0.1335085, 0.1620045, 0.1965986, 0.2289998, 0.2667505, 0.3229769, 0.3910709, 0.4566108,
    0.5331451, 0.6455899, 0.7817613, 0.9128375, 1.065898, 1.292156, 1.566451,
];
pub(crate) static FEG_DECAY: Law = Law {
    x: &FEG_DECAY_X,
    y: &FEG_DECAY_Y,
}; // measured 144..208

// filter EG release -> time constant (s); measured 128..208
pub(crate) static FEG_RELEASE_X: [f32; 21] = [
    128.0, 132.0, 136.0, 140.0, 144.0, 148.0, 152.0, 156.0, 160.0, 164.0, 168.0, 172.0, 176.0, 180.0, 184.0, 188.0,
    192.0, 196.0, 200.0, 204.0, 208.0,
];
pub(crate) static FEG_RELEASE_Y: [f32; 21] = [
    0.04919515, 0.05739146, 0.06696309, 0.0810154, 0.09803223, 0.1144191, 0.1335548, 0.1616584, 0.1956919, 0.2284639,
    0.2667336, 0.3229554, 0.3910449, 0.4565868, 0.5331229, 0.645572, 0.7817504, 0.9128312, 1.065898, 1.290795,
    1.563165,
];
pub(crate) static FEG_RELEASE: Law = Law {
    x: &FEG_RELEASE_X,
    y: &FEG_RELEASE_Y,
}; // measured 128..208

// EG attack under the attack table -> time constant (s): onset-to-90 % times averaged over 5 or more renders per knot; measured 0..96
pub(crate) static SHORT_ATTACK_X: [f32; 9] = [0.0, 40.0, 48.0, 56.0, 64.0, 72.0, 80.0, 88.0, 96.0];
pub(crate) static SHORT_ATTACK_Y: [f32; 9] = [
    0.002575378,
    0.01038036,
    0.01187441,
    0.01650446,
    0.0218231,
    0.02448429,
    0.03253192,
    0.04749765,
    0.06024561,
];
pub(crate) static SHORT_ATTACK: Law = Law {
    x: &SHORT_ATTACK_X,
    y: &SHORT_ATTACK_Y,
}; // measured 0..96

// oscillator pitch: distance from 504 -> cents (symmetric), fit within 0.04 cents; measured 0..504
pub(crate) static PITCH_CENTS_X: [f32; 7] = [0.0, 80.0, 124.0, 294.0, 394.0, 454.0, 504.0];
pub(crate) static PITCH_CENTS_Y: [f32; 7] = [0.0, 8.0, 30.0, 200.0, 400.0, 700.0, 1200.0];
pub(crate) static PITCH_CENTS: Law = Law {
    x: &PITCH_CENTS_X,
    y: &PITCH_CENTS_Y,
}; // measured 0..504

// Self sync (measurement run va-units-2026-12-14, outside this repository: sines and saws at keys 24-108, the slave's ratio fitted per
// period through the window and the high-pass, or from harmonics 1-16 at high keys).
// sync pitch -> the slave's octaves over its oscillator: 2^(S / 48) within 0.4 % at 4-64, exact at 96-192; measured 0..192
pub(crate) static SYNC_OCT_X: [f32; 2] = [0.0, 192.0];
pub(crate) static SYNC_OCT_Y: [f32; 2] = [0.0, 4.0];
pub(crate) static SYNC_OCT: Law = Law {
    x: &SYNC_OCT_X,
    y: &SYNC_OCT_Y,
}; // measured 0..192
   // the oscillator's octaves over key 72 at octave 3 (523.25 Hz) -> the factor the whole sync pitch is scaled by (1 below); keys 72-108
   // and two octave shifts within 0.4 steps; measured 0..3
pub(crate) static SYNC_KEY_X: [f32; 2] = [0.0, 4.0];
pub(crate) static SYNC_KEY_Y: [f32; 2] = [1.0, 0.0];
pub(crate) static SYNC_KEY: Law = Law {
    x: &SYNC_KEY_X,
    y: &SYNC_KEY_Y,
}; // measured 0..3
   // sync EG depth -> sync pitch steps at the oscillator EG's top: depths 192-448 at sustain 511 (448 at 256 and 128), box 129 within
   // 0.1 step; measured 192..448
pub(crate) static SYNC_EG_X: [f32; 2] = [64.0, 448.0];
pub(crate) static SYNC_EG_Y: [f32; 2] = [-192.0, 192.0];
pub(crate) static SYNC_EG: Law = Law {
    x: &SYNC_EG_X,
    y: &SYNC_EG_Y,
}; // measured 192..448
   // sync LFO depth -> sync pitch steps at the LFO's peak: 224 and 288 (+-15.85 for 16), 320, box 130 (+-48); measured 224..448
pub(crate) static SYNC_LFO_X: [f32; 2] = [64.0, 448.0];
pub(crate) static SYNC_LFO_Y: [f32; 2] = [-96.0, 96.0];
pub(crate) static SYNC_LFO: Law = Law {
    x: &SYNC_LFO_X,
    y: &SYNC_LFO_Y,
}; // measured 224..448

// FM level -> log2 of the phase modulation index (radians, a sine modulator at full scale) that oscillator 3's waveform drives oscillator
// 1 or 2's phase with (measurement run va-units-2026-12-14: a sine carrier at key 60 and a sine modulator at 622 Hz, the index from the
// first sidebands or a Bessel fit; the same with the modulator at 156 and 1245 Hz, at keys 36 and 84 and on oscillator 2: phase
// modulation, key independent); under 8 the index falls linearly to 0 at 4 (4: under the readings' floor, 1e-6); measured 8..255
pub(crate) static FM_INDEX_X: [f32; 13] = [
    8.0, 16.0, 24.0, 32.0, 48.0, 64.0, 80.0, 96.0, 128.0, 160.0, 192.0, 224.0, 255.0,
];
pub(crate) static FM_INDEX_Y: [f32; 13] = [
    -11.347, -9.761, -8.762, -8.025, -6.762, -5.823, -5.043, -4.259, -2.699, -1.145, 0.407, 1.959, 3.464,
];
pub(crate) static FM_INDEX: Law = Law {
    x: &FM_INDEX_X,
    y: &FM_INDEX_Y,
}; // measured 8..255

// Noise (measurement run va-units-2026-12-14: oscillators off, filters thru; Welch spectra of 2.2 s, RMS). Out level -> dB re 511
// (40 log10(level / 511) within 0.03 dB at every reading); under 8 linear in amplitude to 0; measured 8..511
pub(crate) static NOISE_LEVEL_X: [f32; 14] = [
    8.0, 16.0, 32.0, 64.0, 96.0, 128.0, 160.0, 192.0, 256.0, 320.0, 384.0, 448.0, 480.0, 511.0,
];
pub(crate) static NOISE_LEVEL_Y: [f32; 14] = [
    -72.22, -60.18, -48.16, -36.10, -29.03, -24.04, -20.18, -17.04, -12.04, -8.13, -4.96, -2.28, -1.08, 0.0,
];
pub(crate) static NOISE_LEVEL: Law = Law {
    x: &NOISE_LEVEL_X,
    y: &NOISE_LEVEL_Y,
}; // measured 8..511
   // tone -> the engine's first-order shelf on the white source (high x + (low - high) x a one-pole low-pass y += c (x - y), c = 1 - e^(-2 pi
   // corner / rate)): the gain under the corner (dB), over it (dB; -120 for none) and the corner (Hz), fitted with this digital response at
   // 44.1 kHz to each tone's 1/6-octave bands 100 Hz-18 kHz within 0.24-0.56 dB rms (near 64 the shelf only carries the reference's roll-off
   // at the top of the band); measured 0..127
pub(crate) static NOISE_TONE_X: [f32; 25] = [
    0.0, 2.0, 4.0, 8.0, 12.0, 16.0, 24.0, 32.0, 40.0, 48.0, 56.0, 60.0, 62.0, 64.0, 66.0, 68.0, 72.0, 80.0, 88.0, 96.0,
    104.0, 112.0, 120.0, 124.0, 127.0,
];
pub(crate) static NOISE_LOW_Y: [f32; 25] = [
    8.36, 7.14, 7.54, 7.01, 6.17, 5.52, 4.46, 4.02, 2.73, 1.78, 0.98, 0.33, 0.38, 0.23, 0.28, 0.25, -0.50, -1.72,
    -1.88, -2.53, -3.26, -5.12, -7.51, -10.05, -14.48,
];
pub(crate) static NOISE_LOW: Law = Law {
    x: &NOISE_TONE_X,
    y: &NOISE_LOW_Y,
}; // measured 0..127
pub(crate) static NOISE_HIGH_Y: [f32; 25] = [
    -120.0, -28.04, -21.46, -15.74, -12.63, -10.60, -7.35, -5.40, -3.39, -2.43, -1.65, -4.30, -3.55, -10.70, -13.53,
    -25.81, 0.25, 0.60, 1.28, 1.84, 2.75, 3.41, 4.38, 4.71, 4.79,
];
pub(crate) static NOISE_HIGH: Law = Law {
    x: &NOISE_TONE_X,
    y: &NOISE_HIGH_Y,
}; // measured 0..127
pub(crate) static NOISE_CORNER_Y: [f32; 25] = [
    170.0, 214.0, 214.0, 254.0, 319.0, 390.0, 464.0, 494.0, 633.0, 910.0, 1798.0, 7865.0, 7618.0, 13550.0, 14780.0,
    17120.0, 421.0, 862.0, 1357.0, 1782.0, 2819.0, 3738.0, 5296.0, 6117.0, 6863.0,
];
pub(crate) static NOISE_CORNER: Law = Law {
    x: &NOISE_TONE_X,
    y: &NOISE_CORNER_Y,
}; // measured 0..127

// ring level -> the share of the product with oscillator 3's waveform (unit for a full-scale sine), the oscillator's own output keeping
// 1 - it (measurement run va-units-2026-12-14: a sine at key 60 and a sine on oscillator 3 at 622 Hz; the carrier and both product lines
// at 9 levels 16-255, within 0.03 dB of the line); measured 16..255
pub(crate) static RING_X: [f32; 2] = [0.0, 255.0];
pub(crate) static RING_Y: [f32; 2] = [0.0, 1.0];
pub(crate) static RING: Law = Law { x: &RING_X, y: &RING_Y }; // measured 16..255

// Wave shaper on a sine (measurement run va-units-2026-12-14: a sine at key 48 at 19 values 4-255, keys 36/72/96, out levels 256/128,
// EG depth held on 8 takes, LFO depth on 3 takes, box 131 on 3 takes; square unchanged at 64 and 192). For unit-amplitude sine x and
// shaper value v (0-255): y = (1 - m) x + m H(k x) before the out level, with m = v / 255 and k = v / 256 (255 read as 256). H(u) is
// read from the value-255 take (harmonics 1-100 with the reference's 16.7 Hz high-pass undone, DC shifted to H(0) = 0, polarity matched
// to the engine's oscillators), 257 uniform knots on [-1, 1]; residual -47 to -54 dB across all 19 sine takes (harmonics 1-100, no gain
// fitted); measured -1..1
pub(crate) static WAVE_SHAPER_X: [f32; 257] = [
    -1.0, -0.99219, -0.98438, -0.97656, -0.96875, -0.96094, -0.95312, -0.94531, -0.9375, -0.92969, -0.92188, -0.91406,
    -0.90625, -0.89844, -0.89062, -0.88281, -0.875, -0.86719, -0.85938, -0.85156, -0.84375, -0.83594, -0.82812,
    -0.82031, -0.8125, -0.80469, -0.79688, -0.78906, -0.78125, -0.77344, -0.76562, -0.75781, -0.75, -0.74219, -0.73438,
    -0.72656, -0.71875, -0.71094, -0.70312, -0.69531, -0.6875, -0.67969, -0.67188, -0.66406, -0.65625, -0.64844,
    -0.64062, -0.63281, -0.625, -0.61719, -0.60938, -0.60156, -0.59375, -0.58594, -0.57812, -0.57031, -0.5625,
    -0.55469, -0.54688, -0.53906, -0.53125, -0.52344, -0.51562, -0.50781, -0.5, -0.49219, -0.48438, -0.47656, -0.46875,
    -0.46094, -0.45312, -0.44531, -0.4375, -0.42969, -0.42188, -0.41406, -0.40625, -0.39844, -0.39062, -0.38281,
    -0.375, -0.36719, -0.35938, -0.35156, -0.34375, -0.33594, -0.32812, -0.32031, -0.3125, -0.30469, -0.29688,
    -0.28906, -0.28125, -0.27344, -0.26562, -0.25781, -0.25, -0.24219, -0.23438, -0.22656, -0.21875, -0.21094,
    -0.20312, -0.19531, -0.1875, -0.17969, -0.17188, -0.16406, -0.15625, -0.14844, -0.14062, -0.13281, -0.125,
    -0.11719, -0.10938, -0.10156, -0.09375, -0.085938, -0.078125, -0.070312, -0.0625, -0.054688, -0.046875, -0.039062,
    -0.03125, -0.023438, -0.015625, -0.007812, 0.0, 0.007812, 0.015625, 0.023438, 0.03125, 0.039062, 0.046875,
    0.054688, 0.0625, 0.070312, 0.078125, 0.085938, 0.09375, 0.10156, 0.10938, 0.11719, 0.125, 0.13281, 0.14062,
    0.14844, 0.15625, 0.16406, 0.17188, 0.17969, 0.1875, 0.19531, 0.20312, 0.21094, 0.21875, 0.22656, 0.23438, 0.24219,
    0.25, 0.25781, 0.26562, 0.27344, 0.28125, 0.28906, 0.29688, 0.30469, 0.3125, 0.32031, 0.32812, 0.33594, 0.34375,
    0.35156, 0.35938, 0.36719, 0.375, 0.38281, 0.39062, 0.39844, 0.40625, 0.41406, 0.42188, 0.42969, 0.4375, 0.44531,
    0.45312, 0.46094, 0.46875, 0.47656, 0.48438, 0.49219, 0.5, 0.50781, 0.51562, 0.52344, 0.53125, 0.53906, 0.54688,
    0.55469, 0.5625, 0.57031, 0.57812, 0.58594, 0.59375, 0.60156, 0.60938, 0.61719, 0.625, 0.63281, 0.64062, 0.64844,
    0.65625, 0.66406, 0.67188, 0.67969, 0.6875, 0.69531, 0.70312, 0.71094, 0.71875, 0.72656, 0.73438, 0.74219, 0.75,
    0.75781, 0.76562, 0.77344, 0.78125, 0.78906, 0.79688, 0.80469, 0.8125, 0.82031, 0.82812, 0.83594, 0.84375, 0.85156,
    0.85938, 0.86719, 0.875, 0.88281, 0.89062, 0.89844, 0.90625, 0.91406, 0.92188, 0.92969, 0.9375, 0.94531, 0.95312,
    0.96094, 0.96875, 0.97656, 0.98438, 0.99219, 1.0,
];
pub(crate) static WAVE_SHAPER_Y: [f32; 257] = [
    -1.0254, -1.0253, -1.0254, -1.0257, -1.0249, -1.0255, -1.0248, -1.0249, -1.0251, -1.0243, -1.0247, -1.0248,
    -1.0239, -1.024, -1.0246, -1.024, -1.0234, -1.0238, -1.0242, -1.0236, -1.0229, -1.0232, -1.0237, -1.0235, -1.0226,
    -1.0223, -1.0229, -1.0233, -1.0228, -1.0219, -1.0217, -1.0223, -1.0229, -1.0225, -1.0215, -1.021, -1.0214, -1.0222,
    -1.0223, -1.0215, -1.0205, -1.0203, -1.021, -1.0219, -1.0218, -1.0208, -1.0196, -1.0194, -1.0203, -1.0214, -1.0215,
    -1.0205, -1.019, -1.0184, -1.0191, -1.0205, -1.0213, -1.0207, -1.0189, -1.0174, -1.0173, -1.0189, -1.0207, -1.0213,
    -1.0198, -1.0172, -1.0154, -1.016, -1.0187, -1.0215, -1.022, -1.0192, -1.0144, -1.0115, -1.0134, -1.0201, -1.026,
    -1.0213, -0.99511, -0.94022, -0.85645, -0.75182, -0.64028, -0.53735, -0.45546, -0.401, -0.37401, -0.37013,
    -0.38364, -0.40993, -0.44644, -0.49207, -0.54575, -0.60525, -0.66698, -0.72672, -0.78091, -0.82764, -0.86684,
    -0.89965, -0.92743, -0.95096, -0.9702, -0.98472, -0.99434, -0.99966, -1.002, -1.003, -1.0038, -1.0046, -1.0045,
    -1.0025, -0.99737, -0.98845, -0.97563, -0.95885, -0.93756, -0.9104, -0.87523, -0.82973, -0.7721, -0.70174,
    -0.61947, -0.52733, -0.42795, -0.32387, -0.2171, -0.1089, 0.0, 0.10908, 0.2176, 0.32442, 0.42787, 0.52588, 0.61624,
    0.69691, 0.76636, 0.8239, 0.86982, 0.90537, 0.93243, 0.95308, 0.96905, 0.98143, 0.99064, 0.99667, 0.99958, 0.99974,
    0.99784, 0.99461, 0.99032, 0.98441, 0.97553, 0.96198, 0.94226, 0.91561, 0.88198, 0.84168, 0.7948, 0.7409, 0.67936,
    0.6102, 0.53499, 0.45731, 0.3822, 0.31474, 0.25852, 0.21475, 0.18285, 0.16232, 0.15499, 0.16617, 0.20362, 0.27425,
    0.37981, 0.51363, 0.66047, 0.80002, 0.91315, 0.98812, 1.0241, 1.0306, 1.0221, 1.0126, 1.0098, 1.0141, 1.0209,
    1.0251, 1.0241, 1.0198, 1.0157, 1.015, 1.0178, 1.0217, 1.0238, 1.0227, 1.0196, 1.0173, 1.0175, 1.02, 1.0228,
    1.0235, 1.0219, 1.0195, 1.0185, 1.0198, 1.0222, 1.0237, 1.023, 1.0209, 1.0196, 1.0203, 1.0224, 1.0239, 1.0235,
    1.0216, 1.0205, 1.0213, 1.0233, 1.0244, 1.0235, 1.0218, 1.0213, 1.0228, 1.0246, 1.0245, 1.0229, 1.022, 1.0231,
    1.0249, 1.025, 1.0234, 1.0226, 1.0241, 1.0256, 1.0248, 1.0233, 1.0238, 1.0257, 1.0256, 1.0239, 1.0244, 1.0263,
    1.0255, 1.0241, 1.0259, 1.0264, 1.0246, 1.0262, 1.0264, 1.025, 1.0273, 1.0252, 1.0275, 1.0259, 1.0255, 1.0257,
];
pub(crate) static WAVE_SHAPER: Law = Law {
    x: &WAVE_SHAPER_X,
    y: &WAVE_SHAPER_Y,
}; // measured -1..1
   // wave shaper EG depth -> shaper steps at the oscillator EG's top: 2 (depth - 128), measured at 1, 64, 96, 160, 192, 224, 255 (sustain
   // 511) and 192 (sustain 256), every take exact to the integer (-52 to -56 dB residual); measured 1..255
pub(crate) static SHAPER_EG_X: [f32; 2] = [1.0, 255.0];
pub(crate) static SHAPER_EG_Y: [f32; 2] = [-254.0, 254.0];
pub(crate) static SHAPER_EG: Law = Law {
    x: &SHAPER_EG_X,
    y: &SHAPER_EG_Y,
}; // measured 1..255
   // wave shaper LFO depth -> shaper steps at the oscillator LFO's peak: depth - 128, measured at 160, 192, 255 (+-32, +-64, +-127/-128
   // from 128, -49 to -50 dB median residual); measured 160..255
pub(crate) static SHAPER_LFO_X: [f32; 2] = [1.0, 255.0];
pub(crate) static SHAPER_LFO_Y: [f32; 2] = [-127.0, 127.0];
pub(crate) static SHAPER_LFO: Law = Law {
    x: &SHAPER_LFO_X,
    y: &SHAPER_LFO_Y,
}; // measured 160..255
