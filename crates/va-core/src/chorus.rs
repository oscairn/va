// SPDX-License-Identifier: AGPL-3.0-or-later
//! Feed-forward stereo bucket-brigade (BBD) chorus driven by a model's numeric parameters.
//! Runs per part after voices sum; zero cost when `mix == 0.0`, no allocation, no `libm`.

/// Ring buffer length (power of two): 4096 frames covers up to 21.3 ms at 192 kHz and 42.6 ms at 96 kHz.
const N: usize = 4096;
const MASK: usize = N - 1;

/// Compiled BBD chorus parameters for one sound at one sample rate.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct ChorusParams {
    /// Wet mix 0..1 (0 disables the chorus).
    pub mix: f32,
    /// Triangle LFO rate in cycles per frame.
    pub rate: f32,
    /// Center delay in frames.
    pub center: f32,
    /// Peak modulation excursion in frames.
    pub depth: f32,
    /// One-pole low-pass coefficient on the wet BBD path.
    pub lp_k: f32,
}

/// Per-part BBD chorus state (all-zeros is the valid initial state).
#[repr(C)]
pub struct Chorus {
    buf: [f32; N],
    pos: usize,
    phase: f32,
    lp_l: f32,
    lp_r: f32,
}

impl Chorus {
    pub fn reset(&mut self) {
        self.buf.fill(0.0);
        self.pos = 0;
        self.phase = 0.0;
        self.lp_l = 0.0;
        self.lp_r = 0.0;
    }

    #[inline(never)]
    pub fn process(&mut self, p: &ChorusParams, left: &mut [f32], right: &mut [f32]) {
        let mix = p.mix;
        if !(mix.is_finite() && p.rate.is_finite() && p.center.is_finite() && p.depth.is_finite() && p.lp_k.is_finite())
        {
            return;
        }
        let dry_g = 1.0 - 0.35 * mix;
        let max_d = (N - 2) as f32;
        let mut pos = self.pos;
        let mut phase = self.phase;
        let mut lp_l = self.lp_l;
        let mut lp_r = self.lp_r;
        for (l, r) in left.iter_mut().zip(right.iter_mut()) {
            let mono = 0.5 * (*l + *r);
            self.buf[pos] = mono;
            let d = phase - 0.5;
            let tri = 1.0 - 4.0 * if d < 0.0 { -d } else { d };
            phase += p.rate;
            if phase >= 1.0 {
                phase -= 1.0;
            }
            let dl = (p.center + p.depth * tri).clamp(1.0, max_d);
            let dr = (p.center - p.depth * tri).clamp(1.0, max_d);
            let wet_l = read_interp(&self.buf, pos, dl);
            let wet_r = read_interp(&self.buf, pos, dr);
            lp_l += p.lp_k * (wet_l - lp_l);
            lp_r += p.lp_k * (wet_r - lp_r);
            *l = dry_g * *l + mix * lp_l;
            *r = dry_g * *r + mix * lp_r;
            pos = (pos + 1) & MASK;
        }
        self.pos = pos;
        self.phase = phase;
        self.lp_l = lp_l;
        self.lp_r = lp_r;
    }
}

#[inline(always)]
fn read_interp(buf: &[f32; N], pos: usize, delay: f32) -> f32 {
    let i = delay as usize;
    let frac = delay - i as f32;
    let a = buf[pos.wrapping_sub(i) & MASK];
    let b = buf[pos.wrapping_sub(i + 1) & MASK];
    a + frac * (b - a)
}
