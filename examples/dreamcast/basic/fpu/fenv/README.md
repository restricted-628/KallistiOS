# Floating-point environment

Build with `gmake` in the configured Dreamcast SDK and load `fenv.elf`.
The example compares an inexact addition under two rounding directions,
tests save/hold/update and exception flags, and verifies two threads keep
independent FP state. Success prints `FENV PASS`. Standard `<fenv.h>`
declarations resolve to KOS, including when linking Newlib's `libm`.

The SH-4 supports nearest and toward-zero rounding. The environment
includes exception flags, enables and denormal handling, but does not
change compiler precision or register-bank conventions. KOS starts with
denormals flushed to zero.

Use `-frounding-math -fno-fast-math` for code depending on dynamic rounding.
Compiler-generated precision switches can lose exception flags. GNU
trap-mask controls preserve sticky flags; `feraiseexcept()` refuses an
enabled trap. The example does not qualify hardware trap delivery.
