// SPDX-License-Identifier: AGPL-3.0-or-later
//! The transcendental functions the laws use (main thread only), from the standard library or, without
//! it, from `libm`. The trailing underscore keeps them apart from std's inherent methods.
#[cfg(not(any(feature = "std", feature = "libm")))]
compile_error!("va-core needs the `std` or the `libm` feature");

macro_rules! math {
    ($trait:ident, $t:ty, $($name:ident($($a:ident),*) = $std:ident, $libm:path;)*) => {
        pub(crate) trait $trait: Sized { $(fn $name(self $(, $a: Self)*) -> Self;)* }
        impl $trait for $t { $(
            #[inline]
            fn $name(self $(, $a: Self)*) -> Self {
                #[cfg(feature = "std")]
                { <$t>::$std(self $(, $a)*) }
                #[cfg(not(feature = "std"))]
                { $libm(self $(, $a)*) }
            }
        )* }
    };
}

math!(F64, f64,
    sin_() = sin, libm::sin;
    exp_() = exp, libm::exp;
    exp2_() = exp2, libm::exp2;
    ln_() = ln, libm::log;
    log2_() = log2, libm::log2;
    pow_(y) = powf, libm::pow;
    sqrt_() = sqrt, libm::sqrt;
    round_() = round, libm::round;
);
math!(F32, f32,
    sqrt_() = sqrt, libm::sqrtf;
    exp2_() = exp2, libm::exp2f;
);

/// 10^(db / 20)
pub(crate) fn db(x: f64) -> f64 {
    10f64.pow_(x / 20.0)
}
