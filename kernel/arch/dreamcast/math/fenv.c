/* KallistiOS ##version##
   fenv.c
   Copyright (C) 2024 Falco Girgis
   Copyright (C) 2026 Joseph Black
*/

#ifndef __SH4_NOFPU__

#include <fenv.h>
#include <stdbool.h>

enum {
    RM_MASK = 3,
    FLAG_SHIFT = 2,
    ENABLE_SHIFT = 7,
    FLAG_MASK = FE_ALL_EXCEPT << FLAG_SHIFT,
    ENABLE_MASK = FE_ALL_EXCEPT << ENABLE_SHIFT,
    DN = 1 << 18,
    MODE_MASK = RM_MASK | ENABLE_MASK | DN,
    ENV_MASK = MODE_MASK | FLAG_MASK
};

/* KOS starts in round-to-nearest with denormals flushed to zero. */
const fenv_t __kos_fe_dfl_env = DN | FE_TONEAREST;
const femode_t __kos_fe_dfl_mode = DN | FE_TONEAREST;

static unsigned exception_bits(int excepts) {
    return (unsigned)excepts & FE_ALL_EXCEPT;
}

static unsigned get_fpscr(void) {
    return __builtin_sh_get_fpscr();
}

static void set_fpscr(unsigned value) {
    __builtin_sh_set_fpscr(value);
}

static bool valid_round(int mode) {
    return mode == FE_TONEAREST || mode == FE_TOWARDZERO;
}

int feclearexcept(int excepts) {
    set_fpscr(get_fpscr() & ~(exception_bits(excepts) << FLAG_SHIFT));
    return 0;
}

int fegetexceptflag(fexcept_t *flagp, int excepts) {
    *flagp = (fexcept_t)((get_fpscr() >> FLAG_SHIFT) & exception_bits(excepts));
    return 0;
}

int feraiseexcept(int excepts) {
    unsigned flags = exception_bits(excepts);
    unsigned fpscr = get_fpscr();

    /* A sticky flag is not a delivered trap. Report failure if trapping
       is enabled for any requested exception. */
    if(fpscr & (flags << ENABLE_SHIFT))
        return -1;

    set_fpscr(fpscr | (flags << FLAG_SHIFT));
    return 0;
}

int fesetexceptflag(const fexcept_t *flagp, int excepts) {
    unsigned mask = exception_bits(excepts);
    set_fpscr((get_fpscr() & ~(mask << FLAG_SHIFT)) |
              (((unsigned)*flagp & mask) << FLAG_SHIFT));
    return 0;
}

int fetestexcept(int excepts) {
    return (get_fpscr() >> FLAG_SHIFT) & exception_bits(excepts);
}

int fegetround(void) {
    int mode = get_fpscr() & RM_MASK;
    return valid_round(mode) ? mode : -1;
}

int fesetround(int mode) {
    if(!valid_round(mode))
        return -1;

    set_fpscr((get_fpscr() & ~RM_MASK) | (unsigned)mode);
    return 0;
}

int fegetenv(fenv_t *envp) {
    *envp = get_fpscr() & ENV_MASK;
    return 0;
}

int feholdexcept(fenv_t *envp) {
    unsigned fpscr = get_fpscr();
    *envp = fpscr & ENV_MASK;
    set_fpscr(fpscr & ~(FLAG_MASK | ENABLE_MASK));
    return 0;
}

int fesetenv(const fenv_t *envp) {
    unsigned value = *envp;
    if((value & ~ENV_MASK) || !valid_round(value & RM_MASK))
        return -1;

    /* Leave unrelated FPSCR fields (including PR, SZ and FR) alone. */
    set_fpscr((get_fpscr() & ~ENV_MASK) | value);
    return 0;
}

int feupdateenv(const fenv_t *envp) {
    int flags = fetestexcept(FE_ALL_EXCEPT);
    if(fesetenv(envp))
        return -1;

    return feraiseexcept(flags);
}

int fegetmode(femode_t *mode) {
    *mode = get_fpscr() & MODE_MASK;
    return 0;
}

int fesetmode(const femode_t *mode) {
    unsigned value = *mode;
    if((value & ~MODE_MASK) || !valid_round(value & RM_MASK))
        return -1;

    set_fpscr((get_fpscr() & ~MODE_MASK) | value);
    return 0;
}

static int enabled_exceptions(unsigned fpscr) {
    return (fpscr & ENABLE_MASK) >> ENABLE_SHIFT;
}

int feenableexcept(int excepts) {
    unsigned fpscr = get_fpscr();
    set_fpscr(fpscr | (exception_bits(excepts) << ENABLE_SHIFT));
    return enabled_exceptions(fpscr);
}

int fedisableexcept(int excepts) {
    unsigned fpscr = get_fpscr();
    set_fpscr(fpscr & ~(exception_bits(excepts) << ENABLE_SHIFT));
    return enabled_exceptions(fpscr);
}

int fegetexcept(void) {
    return enabled_exceptions(get_fpscr());
}

#endif
