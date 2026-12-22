// SPDX-License-Identifier: AGPL-3.0-or-later
//! The small vector type the voice kernels are written against: NEON or SSE2 (4 voices a lane), or
//! scalar (1). `W` is the lane width; everything else in the core uses only this module's functions.
//! The back end is chosen by the target (or the `scalar` feature), never at run time.

#[cfg(all(target_arch = "aarch64", not(feature = "scalar")))]
mod neon;
#[cfg(all(target_arch = "aarch64", not(feature = "scalar")))]
pub use neon::*;

#[cfg(all(target_arch = "x86_64", not(feature = "scalar")))]
mod sse2;
#[cfg(all(target_arch = "x86_64", not(feature = "scalar")))]
pub use sse2::*;

#[cfg(any(feature = "scalar", not(any(target_arch = "aarch64", target_arch = "x86_64"))))]
mod scalar;
#[cfg(any(feature = "scalar", not(any(target_arch = "aarch64", target_arch = "x86_64"))))]
pub use scalar::*;

/// A lane's values in memory, aligned for `load` and `store`.
#[repr(C, align(16))]
#[derive(Clone, Copy)]
pub struct Lanes(pub [f32; W]);

impl Lanes {
    /// A lane of `f(voice)`.
    #[inline(always)]
    pub fn from_fn(f: impl FnMut(usize) -> f32) -> V {
        let l = Lanes(core::array::from_fn(f));
        // SAFETY: `l` is an aligned lane
        unsafe { load(l.0.as_ptr()) }
    }

    #[inline(always)]
    pub fn of(x: V) -> Lanes {
        let mut l = Lanes([0.0; W]);
        // SAFETY: `l` is an aligned lane
        unsafe { store(l.0.as_mut_ptr(), x) };
        l
    }
}

/// The first voice's value.
#[inline(always)]
pub fn lane0(x: V) -> f32 {
    Lanes::of(x).0[0]
}

/// 2^x, x clamped to +-30 (degree-5 polynomial on the fraction: 1.6e-4 relative, 0.3 cent). Control rate.
#[inline(always)]
pub fn exp2v(x: V) -> V {
    let x = vmax(vmin(x, splat(30.0)), splat(-30.0));
    let n = vfloor(x);
    let f = x - n;
    let p = fma(f, splat(1.3333558e-3), splat(9.6181291e-3));
    let p = fma(p, f, splat(5.5504109e-2));
    let p = fma(p, f, splat(2.4022650e-1));
    let p = fma(p, f, splat(core::f32::consts::LN_2));
    let p = fma(p, f, splat(1.0));
    ldexpi(p, n)
}

pub fn exp2s(x: f32) -> f32 {
    lane0(exp2v(splat(x)))
}

/// log2(x) for x > 0 normal (degree-6 polynomial on the mantissa, 4e-6). Control rate.
#[inline(always)]
pub fn log2v(x: V) -> V {
    let (e, m) = vsplit(x);
    let t = m - splat(1.0);
    let p = fma(t, splat(-0.0260663), splat(0.12191414));
    let p = fma(p, t, splat(-0.27736505));
    let p = fma(p, t, splat(0.45689417));
    let p = fma(p, t, splat(-0.71789838));
    let p = fma(p, t, splat(1.44251703));
    fma(p, t, e)
}

/// acos(x), |x| <= 1 (Abramowitz-Stegun 4.4.45: 7e-5 rad). Control rate.
#[inline(always)]
pub fn acosv(x: V) -> V {
    let a = vabs(x);
    let p = fma(a, splat(-0.0187293), splat(0.0742610));
    let p = fma(p, a, splat(-0.2121144));
    let p = fma(p, a, splat(1.5707288));
    let p = p * vsqrt(vmax(splat(1.0) - a, splat(0.0)));
    sel(lt(x, splat(0.0)), splat(core::f32::consts::PI) - p, p)
}

/// cos(x) for 0 <= x <= pi: sin(pi/2 - x) by its odd polynomial (9e-5 absolute, exact in its leading term). Control rate.
#[inline(always)]
pub fn cosv(x: V) -> V {
    let y = splat(core::f32::consts::FRAC_PI_2) - x;
    let y2 = y * y;
    y * fma(
        y2,
        fma(
            y2,
            fma(y2, splat(-1.9515296e-4), splat(8.3321608e-3)),
            splat(-0.16666654),
        ),
        splat(1.0),
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_pair_of_gathers_is_two_gathers() {
        let table: [f32; 64] = core::array::from_fn(|i| i as f32);
        let low = core::array::from_fn(|voice| table[3 * voice..].as_ptr());
        let at = Lanes::from_fn(|voice| (7 * voice) as f32);
        // SAFETY: at most 3 * 3 + 7 * 3 + 20 + 1 = 51
        let ((a0, a1), (b0, b1)) = unsafe { gather2_pair(&low, 20, at) };
        for (got, first) in [(a0, 20), (a1, 21), (b0, 0), (b1, 1)] {
            assert_eq!(Lanes::of(got).0, core::array::from_fn(|v| (first + 10 * v) as f32));
        }
    }

    #[test]
    fn all_needs_every_voice() {
        for odd in 0..W {
            assert!(!all(lt(Lanes::from_fn(|v| (v == odd) as u8 as f32), splat(0.5))));
        }
        assert!(all(lt(splat(0.0), splat(0.5))) && !all(none()));
    }
}
