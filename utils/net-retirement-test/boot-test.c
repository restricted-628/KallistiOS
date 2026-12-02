/* Run the production arch_main with controlled entry and terminal operations.
   In particular, an overriding auto-init need not provide a working console,
   scheduler, or errno. */
#include <assert.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static jmp_buf stopped;
static int injected, auto_calls, verified, profiled, constructed, ran, logged;
static int irq_masked, arch_boot_init_result;
static unsigned char bss[8];
#define _bss_start bss
#define end (bss + sizeof(bss))
static int nonthread_reent, *_impure_ptr;
#define _REENT_INIT_PTR(p) (*(p) = 0)
#define CCR_DEFAULT 0
static void cache_write_ccr(uint32_t mask, uint32_t bits) { (void)mask; (void)bits; }
static void dma_init(void) {}
static void wdt_disable(void) {}
static void ubc_shutdown(void) {}
static void (*__kos_init_early_fn)(void);

static void irq_disable(void) { irq_masked = 1; }
static void arch_sleep(void) { assert(irq_masked); longjmp(stopped, 1); }
static int arch_auto_init(void) { ++auto_calls; return injected; }
static void __verify_newlib_patch(void) { ++verified; }
#define dbglog(...) (++logged)
static void profile(void) { ++profiled; }
static void (*gprof_init)(void) = profile;
static void construct(void) { ++constructed; }
static int application(int argc, char **argv) {
    assert(argc == 0 && argv[0] == NULL);
    ++ran;
    return 17;
}
static void finished(int status) { assert(status == 17); longjmp(stopped, 2); }
#define _init construct
#define main application
#define exit finished
#include "boot.inc"
#undef exit
#undef main
#undef _init

static void check(int result) {
    injected = result;
    irq_masked = arch_boot_init_result = auto_calls = 0;
    verified = profiled = constructed = ran = logged = 0;
    switch(setjmp(stopped)) {
        case 0: arch_main(); assert(0); break;
        case 1: assert(result < 0); break;
        case 2: assert(result >= 0); break;
        default: assert(0);
    }
    assert(auto_calls == 1);
    if(result < 0) {
        assert(arch_boot_init_result == result);
        assert(!verified && !logged && !profiled && !constructed && !ran);
    }
    else {
        assert(!irq_masked && arch_boot_init_result == 0);
        assert(verified == 1 && logged == 1 && profiled == 1 && constructed == 1 && ran == 1);
    }
}

int main(void) {
    check(-1);
    check(-23);
    check(0);
    check(7);
    puts("boot: negative auto-init halted before application startup; nonnegative continued");
}
