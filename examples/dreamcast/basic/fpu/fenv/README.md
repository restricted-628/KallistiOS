# Floating-point environment

This example checks the Dreamcast implementation of C99 `<fenv.h>`.
It exercises rounding with real single-precision arithmetic, sticky flags,
environment save/hold/update, and isolation across a KOS thread switch.
Build with the normal KOS wrappers and run the resulting `fenv.elf`.
The standard declarations bind to KOS symbols, including if the application
explicitly links Newlib's `libm`.

The SH-4 exposes nearest and toward-zero rounding only. The environment
includes rounding, sticky flags, exception enables and denormal handling;
it does not change the compiler's precision, transfer size or register bank.
KOS starts with denormals flushed to zero.

Use `-frounding-math` and avoid fast-math in code that changes the environment.
This API does not change the compiler's treatment of floating-point
expressions or preserve exceptions lost in compiler-generated precision
switches. The mode and GNU trap-mask controls set hardware control bits
without clearing sticky flags. Hardware trap delivery was not qualified;
`feraiseexcept()` returns an error if any requested trap is enabled.
