/* KallistiOS ##version##
   fenv.c
   Copyright (C) 2026 Joseph Black
*/

#include <fenv.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <kos/thread.h>

#define CHECK(test) do { \
    if(!(test)) { \
        fesetenv(FE_DFL_ENV); \
        printf("FENV FAIL at %d: %s\n", __LINE__, #test); \
        return 1; \
    } \
} while(0)

/* Keep the tested operation in the single-precision ABI. */
static volatile float one = 1.0f;
static volatile float step = 0x1.8p-23f;

static uint32_t rounded_bits(void) {
    float value = one + step;
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static void *other_thread(void *context) {
    int *passed = context;

    if(fesetenv(FE_DFL_ENV) || feraiseexcept(FE_OVERFLOW))
        return NULL;

    thd_pass();
    *passed = fegetround() == FE_TONEAREST &&
              fetestexcept(FE_ALL_EXCEPT) == FE_OVERFLOW;
    return NULL;
}

int main(void) {
    const unsigned abi_bits = 7u << 19;
    unsigned startup = __builtin_sh_get_fpscr();
    fenv_t original, saved;
    fexcept_t flags;

    CHECK(fegetenv(&original) == 0);
    CHECK(fesetenv(FE_DFL_ENV) == 0);
    CHECK(fegetround() == FE_TONEAREST);
    CHECK(fetestexcept(FE_ALL_EXCEPT) == 0);
    CHECK(fesetround(2) != 0 && fesetround(3) != 0);
    CHECK(fegetround() == FE_TONEAREST);
    uint32_t nearest = rounded_bits();
    int near_flags = fetestexcept(FE_ALL_EXCEPT);
    CHECK(feclearexcept(FE_ALL_EXCEPT) == 0);
    CHECK(fesetround(FE_TOWARDZERO) == 0);
    uint32_t toward_zero = rounded_bits();
    int zero_flags = fetestexcept(FE_ALL_EXCEPT);
    CHECK(feclearexcept(FE_ALL_EXCEPT) == 0);

    CHECK(feraiseexcept(FE_INVALID | FE_DIVBYZERO) == 0);
    CHECK(fegetexceptflag(&flags, FE_DIVBYZERO | FE_INVALID) == 0);
    CHECK(feclearexcept(FE_ALL_EXCEPT) == 0);
    CHECK(fesetexceptflag(&flags, FE_INVALID) == 0);
    CHECK(fetestexcept(FE_ALL_EXCEPT) == FE_INVALID);
    CHECK(fegetenv(&saved) == 0);
    CHECK(feholdexcept(&original) == 0 && original == saved);
    CHECK(fegetround() == FE_TOWARDZERO && fetestexcept(FE_ALL_EXCEPT) == 0);
    CHECK(fesetround(FE_TONEAREST) == 0);
    CHECK(feraiseexcept(FE_UNDERFLOW) == 0);
    CHECK(feupdateenv(&saved) == 0);
    CHECK(fegetround() == FE_TOWARDZERO);
    CHECK(fetestexcept(FE_ALL_EXCEPT) == (FE_UNDERFLOW | FE_INVALID));

    unsigned before = __builtin_sh_get_fpscr();
    const unsigned enable_invalid = FE_INVALID << 7;
    __builtin_sh_set_fpscr(before | enable_invalid);
    int refused = feraiseexcept(FE_INVALID);
    unsigned after = __builtin_sh_get_fpscr();
    CHECK(feholdexcept(&saved) == 0);
    CHECK(refused != 0 && after == (before | enable_invalid));
    CHECK((__builtin_sh_get_fpscr() & enable_invalid) == 0);
    CHECK(fetestexcept(FE_ALL_EXCEPT) == 0);
    CHECK(fesetenv(&saved) == 0);
    CHECK((__builtin_sh_get_fpscr() & enable_invalid) != 0);
    __builtin_sh_set_fpscr(before);

    int passed = 0;
    kthread_t *thread = thd_create(false, other_thread, &passed);
    CHECK(thread != NULL);
    thd_pass();
    CHECK(thd_join(thread, NULL) == 0 && passed);
    CHECK(fegetround() == FE_TOWARDZERO);
    CHECK(fetestexcept(FE_ALL_EXCEPT) == (FE_UNDERFLOW | FE_INVALID));

    /* Change modes with integer operations only while traps are enabled. */
    femode_t mode;
    CHECK(fegetexcept() == 0);
    CHECK(feenableexcept(FE_DIVBYZERO) == 0);
    CHECK(feenableexcept(FE_OVERFLOW) == FE_DIVBYZERO);
    CHECK(fegetexcept() == (FE_DIVBYZERO | FE_OVERFLOW));
    CHECK(fedisableexcept(FE_DIVBYZERO) == (FE_DIVBYZERO | FE_OVERFLOW));
    CHECK(fegetmode(&mode) == 0);
    CHECK(fesetmode(FE_DFL_MODE) == 0);
    CHECK(fegetexcept() == 0 && fegetround() == FE_TONEAREST);
    CHECK(fetestexcept(FE_ALL_EXCEPT) == (FE_UNDERFLOW | FE_INVALID));
    CHECK(fesetmode(&mode) == 0);
    CHECK(fegetexcept() == FE_OVERFLOW && fegetround() == FE_TOWARDZERO);
    CHECK(fedisableexcept(FE_ALL_EXCEPT) == FE_OVERFLOW);
    CHECK(fegetexcept() == 0);
    CHECK(fetestexcept(FE_ALL_EXCEPT) == (FE_UNDERFLOW | FE_INVALID));
    puts("FENV MODE AND ENABLE MASK PASS");

    CHECK(fesetenv(FE_DFL_ENV) == 0);
    CHECK((__builtin_sh_get_fpscr() & abi_bits) == (startup & abi_bits));
    puts("FENV API PASS");
    printf("FENV arithmetic nearest=%08lx flags=%x zero=%08lx flags=%x\n",
           (unsigned long)nearest, near_flags, (unsigned long)toward_zero, zero_flags);
    CHECK(nearest == UINT32_C(0x3f800002) && near_flags == FE_INEXACT);
    CHECK(toward_zero == UINT32_C(0x3f800001) && zero_flags == FE_INEXACT);
    puts("FENV PASS");
    return 0;
}
