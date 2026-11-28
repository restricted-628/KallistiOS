/* KallistiOS ##version##
   sys/fenv.h
   Copyright (C) 2024 Falco Girgis
   Copyright (C) 2026 Joseph Black
*/

#ifndef KOS_DREAMCAST_SYS_FENV_H
#define KOS_DREAMCAST_SYS_FENV_H

#ifdef __SH4_NOFPU__
/* Keep Newlib's declarations and stub ABI when no FPU is available. */
#include_next <sys/fenv.h>
#else

#include <stdint.h>
#include <kos/cdefs.h>

__BEGIN_DECLS

#define FE_INEXACT    0x01
#define FE_UNDERFLOW  0x02
#define FE_OVERFLOW   0x04
#define FE_DIVBYZERO  0x08
#define FE_INVALID    0x10
#define FE_ALL_EXCEPT (FE_INEXACT | FE_UNDERFLOW | FE_OVERFLOW | FE_DIVBYZERO | FE_INVALID)

/* The other two FPSCR rounding encodings are reserved. */
#define FE_TONEAREST  0
#define FE_TOWARDZERO 1

typedef uint32_t fenv_t;
typedef uint8_t fexcept_t;
typedef uint32_t femode_t;

extern const fenv_t __kos_fe_dfl_env;
extern const femode_t __kos_fe_dfl_mode;
#define FE_DFL_ENV (&__kos_fe_dfl_env)
#define FE_DFL_MODE (&__kos_fe_dfl_mode)

/* Newlib's public header declares the same C names. Bind KOS consumers
   to the Dreamcast implementation even when they explicitly link libm
   before libkallisti. This does not replace Newlib's archive symbols. */
#define KOS_FENV_LABEL_(prefix, name) #prefix "__kos_" #name
#define KOS_FENV_LABEL(prefix, name) KOS_FENV_LABEL_(prefix, name)
#define KOS_FENV_ENTRY(name) __asm__(KOS_FENV_LABEL(__USER_LABEL_PREFIX__, name))

int feclearexcept(int excepts) KOS_FENV_ENTRY(feclearexcept);
int fegetexceptflag(fexcept_t *flagp, int excepts) KOS_FENV_ENTRY(fegetexceptflag);
int feraiseexcept(int excepts) KOS_FENV_ENTRY(feraiseexcept);
int fesetexceptflag(const fexcept_t *flagp, int excepts) KOS_FENV_ENTRY(fesetexceptflag);
int fetestexcept(int excepts) KOS_FENV_ENTRY(fetestexcept);
int fegetround(void) KOS_FENV_ENTRY(fegetround);
int fesetround(int mode) KOS_FENV_ENTRY(fesetround);
int fegetenv(fenv_t *envp) KOS_FENV_ENTRY(fegetenv);
int feholdexcept(fenv_t *envp) KOS_FENV_ENTRY(feholdexcept);
int fesetenv(const fenv_t *envp) KOS_FENV_ENTRY(fesetenv);
int feupdateenv(const fenv_t *envp) KOS_FENV_ENTRY(feupdateenv);

/* Dynamic control modes, excluding sticky exception flags. */
int fegetmode(femode_t *mode) KOS_FENV_ENTRY(fegetmode);
int fesetmode(const femode_t *mode) KOS_FENV_ENTRY(fesetmode);

/* GNU trap-enable controls. The enable/disable functions return the
   previous enable mask in FE_* bits, not the exception status flags. */
int feenableexcept(int excepts) KOS_FENV_ENTRY(feenableexcept);
int fedisableexcept(int excepts) KOS_FENV_ENTRY(fedisableexcept);
int fegetexcept(void) KOS_FENV_ENTRY(fegetexcept);

#undef KOS_FENV_ENTRY
#undef KOS_FENV_LABEL
#undef KOS_FENV_LABEL_

__END_DECLS

#endif
#endif
