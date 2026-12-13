/* KallistiOS ##version##

   init.c
   Copyright (C) 2003 Megan Potter
   Copyright (C) 2015 Lawrence Sebald
   Copyright (C) 2026 Joseph Black
*/

#include <stdio.h>
#include <errno.h>
#include <kos/thread.h>
#include "../../../net/net_shutdown_internal.h"
#include <malloc.h>
#include <string.h>
#include <stdbool.h>
#include <stdlib.h>
#include <reent.h>

#include <kos/banner.h>
#include <kos/dbgio.h>
#include <kos/dbglog.h>
#include <kos/init.h>
#include <kos/irq.h>
#include <kos/linker.h>
#include <kos/mm.h>
#include <kos/platform.h>
#include <kos/timer.h>
#include <arch/arch.h>
#include <arch/rtc.h>
#include <dc/gdb.h>
#include <dc/cache.h>
#include <dc/memory.h>
#include <dc/mmu.h>
#include <dc/perfctr.h>
#include <dc/ubc.h>
#include <dc/pvr.h>
#include <dc/vmufs.h>
#include <dc/syscalls.h>
#include <dc/wdt.h>
#include <dc/dcload.h>

#include "initall_hdrs.h"
#include "shutdown_internal.h"
#include "../hardware/spu_internal.h"
#include "../sound/snd_mem_reservation.h"

/* A reent struct for newlib to point to before/after threading */
static struct _reent nonthread_reent;

/* ctor/dtor stuff from libgcc. */
extern void _init(void);
extern void _fini(void);
extern void __verify_newlib_patch(void);
extern void dma_init(void);

/* Jump back to the bootloader. From startup.S */
void arch_real_exit(int ret_code) __noreturn;

void (*__kos_init_early_fn)(void) __attribute__((weak,section(".data"))) = NULL;

int main(int argc, char **argv);

void arch_init_net_dcload_ip(void) {
    union {
        uint32_t ipl;
        uint8_t ipb[4];
    } ip = { 0 };

    if(dcload_type == DCLOAD_TYPE_IP) {
        uint32_t tool_ip, tool_port;

        /* Grab the IP address from dcload before we disable dbgio... */
        ip.ipl = dcload_gethostinfo(&tool_ip, &tool_port);
        dbglog(DBG_INFO, "dc-load says our IP is %d.%d.%d.%d\n", ip.ipb[3],
               ip.ipb[2], ip.ipb[1], ip.ipb[0]);
        dbgio_disable();
    }

    net_init(ip.ipl);     /* Enable networking (and drivers) */

    if(dcload_type == DCLOAD_TYPE_IP) {
        if(!dcload_syscall_net_init()) {
            dbgio_enable();
            dbglog(DBG_INFO, "dcload_syscalls_net backend enabled\n");
        }
    }
}

void arch_init_net_no_dcload(void) {
    net_init(0);
}

KOS_INIT_FLAG_WEAK(arch_init_net_dcload_ip, true);
KOS_INIT_FLAG_WEAK(arch_init_net_no_dcload, false);

void arch_init_net(void) {
    KOS_INIT_FLAG_CALL(arch_init_net_dcload_ip);
    KOS_INIT_FLAG_CALL(arch_init_net_no_dcload);
}

void vmu_fs_init(void) {
    fs_vmu_init();
    vmufs_init();
}

void vmu_fs_shutdown(void) {
    fs_vmu_shutdown();
    vmufs_shutdown();
}

/* Mount the built-in romdisk to /rd. */
void fs_romdisk_mount_builtin(void) {
    fs_romdisk_mount("/rd", __kos_romdisk, false);
}

void fs_romdisk_mount_builtin_legacy(void) {
    fs_romdisk_mount_builtin();
}

KOS_INIT_FLAG_WEAK(arch_init_net, false);
KOS_INIT_FLAG_WEAK(net_shutdown, false);

/* Weak references do not pull optional network archive members into a link. */
extern int net_quiesce_checked(void) __weak_symbol;
extern int bba_shutdown_preflight(void) __weak_symbol;
extern void net_shutdown(void) __weak_symbol;
extern void eth_shutdown(void) __weak_symbol;
extern const struct net_shutdown_binding arch_net_shutdown_custom __weak_symbol;
extern const struct net_shutdown_binding arch_eth_shutdown_custom __weak_symbol;
extern void (*eth_shutdown_weak)(void);
static bool net_shutdown_runtime_live;
volatile int arch_net_shutdown_error;
volatile enum net_shutdown_stage arch_net_shutdown_stage;
volatile int arch_wave_shutdown_error;
static kthread_t *platform_shutdown_owner;
static bool platform_shutdown_started;
static bool auto_shutdown_started;

bool arch_net_shutdown_can_wait(void) {
    irq_mask_t sr = irq_disable();
    bool ready = net_shutdown_runtime_live && !irq_inside_int()
        && !(sr & 0x100000f0u) && thd_get_current()
        && thd_get_current()->state == STATE_RUNNING;
    irq_restore(sr);
    return ready;
}

static void arch_shutdown_wait(const char *message) __noreturn;
static void arch_shutdown_wait(const char *message) {
    if(arch_net_shutdown_can_wait()) {
        while(*message)
            if(scif_try_write(*message++) != 1)
                break;
        for(;;)
            thd_sleep(1000);
    }

    /* Unsupported entry context: never force-enable IRQs or enter genwait. */
    for(;;)
        arch_sleep();
}

void arch_net_shutdown_wait(int error, enum net_shutdown_stage stage) {
    irq_mask_t sr = irq_disable();
    arch_net_shutdown_error = error;
    arch_net_shutdown_stage = stage;
    irq_restore(sr);
    arch_shutdown_wait("KOS: network shutdown refused; resources retained.\r\n");
}

void arch_wave_shutdown_wait(int error) {
    irq_mask_t sr = irq_disable();
    arch_wave_shutdown_error = error;
    irq_restore(sr);
    arch_shutdown_wait("KOS: wave/platform shutdown refused; resources retained.\r\n");
}

int arch_shutdown_require_main_thread(void) {
    kthread_t *thread = thd_get_current();

    /* thd_shutdown destroys every carrier except the kernel thread. The
       kernel thread is also outside the device workers it must join. */
    if(!thread || thread->tid != 1 || thread->state != STATE_RUNNING) {
        errno = EPERM;
        return -1;
    }
    return 0;
}

bool arch_shutdown_owns_wave_gate(void) {
    return platform_shutdown_owner && platform_shutdown_owner == thd_get_current();
}

void arch_shutdown_prepare(void) {
    if(arch_shutdown_owns_wave_gate())
        return;

    if(arch_shutdown_require_main_thread() < 0 || snd_mem_reconfigure_begin() < 0)
        arch_wave_shutdown_wait(errno);

    /* Close before destructors or exit callbacks can free the destination. */
    if(pvr_readback_stop_admission && pvr_readback_stop_admission() < 0)
        arch_shutdown_wait("KOS: unretired PVR readback; resources retained.\r\n");

    platform_shutdown_owner = thd_get_current();
}

int arch_net_shutdown_preflight(void) {
    int (*net_check)(void) = NULL, (*eth_check)(void) = NULL;

    /* A stock checked provider does not establish a custom hook's contract. */
    if(net_shutdown_weak) {
        if(net_shutdown_weak == net_shutdown) {
            if(!net_quiesce_checked)
                goto unpaired;
        }
        else {
            if(!&arch_net_shutdown_custom
                    || arch_net_shutdown_custom.shutdown != net_shutdown_weak
                    || !(net_check = arch_net_shutdown_custom.check))
                goto unpaired;
        }
    }
    if(eth_shutdown_weak) {
        if(eth_shutdown_weak == eth_shutdown) {
            if(!bba_shutdown_preflight)
                goto unpaired;
        }
        else {
            if(!&arch_eth_shutdown_custom
                    || arch_eth_shutdown_custom.shutdown != eth_shutdown_weak
                    || !(eth_check = arch_eth_shutdown_custom.check))
                goto unpaired;
        }
    }
    if(net_check && net_check() < 0)
        return -1;
    if(eth_check && eth_check() < 0)
        return -1;
    if(net_quiesce_checked && net_quiesce_checked() < 0)
        return -1;
    if(bba_shutdown_preflight && bba_shutdown_preflight() < 0)
        return -1;
    return 0;

unpaired:
    errno = ENOSYS;
    return -1;
}

KOS_INIT_FLAG_WEAK(maple_wait_scan, true);
KOS_INIT_FLAG_WEAK(fs_romdisk_init, true);
KOS_INIT_FLAG_WEAK(fs_romdisk_shutdown, true);
KOS_INIT_FLAG_WEAK(fs_romdisk_mount_builtin, false);
KOS_INIT_FLAG_WEAK(fs_romdisk_mount_builtin_legacy, false);
KOS_INIT_FLAG_WEAK(vmu_fs_init, true);
KOS_INIT_FLAG_WEAK(vmu_fs_shutdown, true);
KOS_INIT_FLAG_WEAK(fs_iso9660_init, true);
KOS_INIT_FLAG_WEAK(fs_iso9660_shutdown, true);

/* Defined alongside the hardware driver's other init-flag pointers. Request
   workers must stop before ISO9660 destroys state used by their finalizers. */
extern void (*cdrom_shutdown_weak)(void);

void dcload_init(void) {
    if (syscall_dcload_detected()) {
        dbglog(DBG_INFO, "dc-load console support enabled\n");
        fs_dcload_init();
    }
}

KOS_INIT_FLAG_WEAK(dcload_init, true);
KOS_INIT_FLAG_WEAK(fs_dcload_init_console, true);
KOS_INIT_FLAG_WEAK(fs_dcload_shutdown, true);
KOS_INIT_FLAG_WEAK(fs_init, true);
KOS_INIT_FLAG_WEAK(fs_dev_init, true);
KOS_INIT_FLAG_WEAK(fs_dev_shutdown, true);
KOS_INIT_FLAG_WEAK(fs_shutdown, true);
KOS_INIT_FLAG_WEAK(fs_null_init, true);
KOS_INIT_FLAG_WEAK(fs_null_shutdown, true);
KOS_INIT_FLAG_WEAK(fs_pty_init, true);
KOS_INIT_FLAG_WEAK(fs_pty_shutdown, true);
KOS_INIT_FLAG_WEAK(fs_ramdisk_init, true);
KOS_INIT_FLAG_WEAK(fs_ramdisk_shutdown, true);
KOS_INIT_FLAG_WEAK(fs_rnd_init, true);
KOS_INIT_FLAG_WEAK(fs_rnd_shutdown, true);
KOS_INIT_FLAG_WEAK(library_init, true);
KOS_INIT_FLAG_WEAK(library_shutdown, true);

/* P1 kernel code/data keep their direct mapping. Applications explicitly map
   P0 workspaces; enabling translation does not create a process address space. */
void arch_init_mmu(void) {
    if(!mmu_enabled())
        mmu_init();
}

void arch_shutdown_mmu(void) {
    if(mmu_enabled())
        mmu_shutdown();
}

KOS_INIT_FLAG_WEAK(arch_init_mmu, true);
KOS_INIT_FLAG_WEAK(arch_shutdown_mmu, true);

/* Debugger-visible after an early halt. Only the stock peripheral path sets
   arch_boot_periph_errno; a custom initializer need not support errno. */
static volatile int arch_boot_periph_errno;
static volatile int arch_boot_init_result;

/* Auto-init stuff: override with a non-weak symbol if you don't want all of
   this to be linked into your code (and do the same with the
   arch_auto_shutdown function too). A negative return stops boot;
   nonnegative results continue to application startup. */
int  __weak_symbol arch_auto_init(void) {
    /* Initialize memory management */
    mm_init();

    /* Do this immediately so we can receive exceptions for init code
       and use ints for dbgio receive. */
    irq_init();         /* IRQs */
    irq_disable();      /* Turn on exceptions */

    KOS_INIT_FLAG_CALL(arch_init_mmu);

    ubc_init();

    /* Init dc-load console, if applicable */
    KOS_INIT_FLAG_CALL(fs_dcload_init_console);

    /* Init SCIF for debug stuff (maybe) */
    scif_init();

    /* Add dbgio handlers for our arch, from last to first in precedence */
    dbgio_add_handler(&dbgio_fb);
    dbgio_add_handler(&dbgio_null);
    dbgio_add_handler(&dbgio_scif);
    dbgio_add_handler(&dbgio_dcload);

    /* Init debug IO */
    dbgio_init();

    /* Print a banner */
    if(__kos_init_flags & INIT_QUIET)
        dbgio_disable();
    else {
        /* PTYs not initialized yet */
        dbgio_write_str("\n--\n");
        dbgio_write_str(kos_get_banner());
    }

    timer_init();           /* Timers */
    hardware_sys_init();        /* DC low-level hardware init */

    if (!KOS_PLATFORM_IS_NAOMI)
        syscall_sysinfo_init();

    /* Initialize our timer */
    perf_cntr_timer_enable();
    rtc_init();

    thd_init();
    net_shutdown_runtime_live = true;

    nmmgr_init();

    KOS_INIT_FLAG_CALL(fs_init);          /* VFS */
    KOS_INIT_FLAG_CALL(fs_dev_init);      /* /dev */
    KOS_INIT_FLAG_CALL(fs_null_init);     /* /dev/null */
    KOS_INIT_FLAG_CALL(fs_pty_init);      /* Pty */
    KOS_INIT_FLAG_CALL(fs_ramdisk_init);  /* Ramdisk */
    KOS_INIT_FLAG_CALL(fs_romdisk_init);  /* Romdisk */
    KOS_INIT_FLAG_CALL(fs_rnd_init);      /* /dev/urandom etc. */

    if(hardware_periph_init_boot() < 0) {
        arch_boot_periph_errno = errno;
        return -1;
    }

    if(!KOS_INIT_FLAG_CALL(fs_romdisk_mount_builtin))
        KOS_INIT_FLAG_CALL(fs_romdisk_mount_builtin_legacy);

    KOS_INIT_FLAG_CALL(dcload_init);

    if (!KOS_PLATFORM_IS_NAOMI)
        KOS_INIT_FLAG_CALL(fs_iso9660_init);

    KOS_INIT_FLAG_CALL(vmu_fs_init);

    /* Initialize library handling */
    KOS_INIT_FLAG_CALL(library_init);

    /* Now comes the optional stuff */
    if(__kos_init_flags & INIT_IRQ) {
        irq_enable();       /* Turn on IRQs */
        KOS_INIT_FLAG_CALL(maple_wait_scan);  /* Wait for the maple scan to complete */
    }

    if (!KOS_PLATFORM_IS_NAOMI)
        KOS_INIT_FLAG_CALL(arch_init_net);

    return 0;
}

void  __weak_symbol arch_auto_shutdown(void) {
    arch_shutdown_prepare();
    if(auto_shutdown_started)
        arch_wave_shutdown_wait(EALREADY);
    auto_shutdown_started = true;

    if(arch_net_shutdown_preflight() < 0)
        arch_net_shutdown_wait(errno, NET_SHUTDOWN_PLATFORM);

    /* Retire completion callbacks while their VFS and module dependencies
       are still available. The request system stays closed through reset. */
    if(spu_transfer_system_shutdown() < 0)
        arch_wave_shutdown_wait(errno);

    /* Restore the default transport before it is torn down below. */
    dcload_syscall_net_shutdown();

    /* Detach existing descriptors before unloading a module which may
       implement their handler. Module close hooks may still open temporary
       descriptors while the rest of the runtime is available. */
    if(fs_shutdown_weak)
        fs_fdtbl_destroy();

    /* Modules may own threads, handlers, and hardware resources. */
    KOS_INIT_FLAG_CALL(library_shutdown);

    /* Refuse new descriptors and close any created during module cleanup
       before filesystem handlers begin unpublishing. */
    KOS_INIT_FLAG_CALL(fs_shutdown);

    if (!KOS_PLATFORM_IS_NAOMI)
        KOS_INIT_FLAG_CALL(net_shutdown);

    KOS_INIT_FLAG_CALL(fs_dcload_shutdown);
    KOS_INIT_FLAG_CALL(vmu_fs_shutdown);
    if (!KOS_PLATFORM_IS_NAOMI) {
        KOS_INIT_FLAG_CALL(cdrom_shutdown);
        KOS_INIT_FLAG_CALL(fs_iso9660_shutdown);
    }

    KOS_INIT_FLAG_CALL(fs_rnd_shutdown);

    KOS_INIT_FLAG_CALL(fs_ramdisk_shutdown);
    KOS_INIT_FLAG_CALL(fs_romdisk_shutdown);
    KOS_INIT_FLAG_CALL(fs_null_shutdown);
    KOS_INIT_FLAG_CALL(fs_dev_shutdown);
    KOS_INIT_FLAG_CALL(fs_pty_shutdown);

    nmmgr_shutdown();

    /* Hardware cleanup can wait for workers and use interrupts here. */
    pvr_shutdown();
    hardware_shutdown_after_spu_retired();

    net_shutdown_runtime_live = false;
    thd_shutdown();

    /* Nothing below this point needs a thread, callback, or interrupt-driven
       hardware cleanup operation. */
    irq_disable();
    KOS_INIT_FLAG_CALL(arch_shutdown_mmu);
    timer_shutdown();
    rtc_shutdown();
}

/* The libgprof addon provides the strong version that starts gprof profiling.
   Called before constructors so it always profiles them. */
void __weak_symbol gprof_init(void);

/* This is the entry point inside the C program */
void arch_main(void) {
    int rv;

    /* Enable caches */
    cache_write_ccr((uint32_t)~0, CCR_DEFAULT);

    /* Init then set newlib's reent, for errno usage */
    _REENT_INIT_PTR(&nonthread_reent);
    _impure_ptr = &nonthread_reent;

    dma_init();

    /* Ensure the WDT is not enabled from a previous session */
    wdt_disable();

    /* Ensure that UBC is not enabled from a previous session */
    ubc_shutdown();

    /* Handle optional callback provided by KOS_INIT_EARLY() */
    if(__kos_init_early_fn)
        __kos_init_early_fn();

    /* Clear out the BSS area */
    memset(_bss_start, 0, (uintptr_t)end - (uintptr_t)_bss_start);

    /* Do auto-init stuff */
    rv = arch_auto_init();
    if(rv < 0) {
        /* A partial boot cannot use normal teardown, reset devices or assume
           that a custom initializer brought up a console or scheduler. */
        irq_disable();
        arch_boot_init_result = rv;
        for(;;)
            arch_sleep();
    }

    __verify_newlib_patch();

    dbglog(DBG_INFO, "\n");

    /* Start gprof profiling, if libgprof is linked in */
    if(gprof_init)
        gprof_init();

    /* Run ctors */
    _init();

    /* Call the user's main function */
    rv = main(0, (char *[]){ NULL });

    /* Call kernel exit */
    exit(rv);
}

/* Set the exit path (default is RETURN) */
int arch_exit_path = ARCH_EXIT_RETURN;
void arch_set_exit_path(int path) {
    assert(path >= ARCH_EXIT_RETURN && path <= ARCH_EXIT_REBOOT);
    arch_exit_path = path;
}

/* Does the actual shutdown stuff for a proper shutdown */
void arch_shutdown(void) {
    arch_shutdown_prepare();
    if(platform_shutdown_started || auto_shutdown_started)
        arch_wave_shutdown_wait(EALREADY);
    platform_shutdown_started = true;

    if(arch_net_shutdown_preflight() < 0)
        arch_net_shutdown_wait(errno, NET_SHUTDOWN_PLATFORM);
    /* Run dtors */
    _fini();

    dbglog(DBG_CRITICAL, "arch: shutting down kernel\n");

    /* Disable the WDT, if active */
    wdt_disable();

    /* Turn off UBC breakpoints, if any */
    ubc_shutdown();

    /* The weak hook runs with reservation admission closed. */
    arch_auto_shutdown();
    net_shutdown_runtime_live = false;

    /* Clean up newlib reent */
    _reclaim_reent(&nonthread_reent);

    if(__kos_init_flags & INIT_MALLOCSTATS) {
        malloc_stats();
    }

    /* Shut down IRQs */
    irq_shutdown();
}

/* Generic kernel exit point */
void arch_exit(void) {
    /* arch_exit always returns EXIT_SUCCESS (0)
       if return codes are desired then a call to
       newlib's exit() should be used in its place */
    exit(EXIT_SUCCESS);
}

/* Return point from newlib's _exit() (configurable) */
void arch_exit_handler(int ret_code) {
    arch_shutdown_prepare();
    if(arch_net_shutdown_preflight() < 0)
        arch_net_shutdown_wait(errno, NET_SHUTDOWN_PLATFORM);
    dbglog(DBG_INFO, "\narch: exit return code %d\n", ret_code);

    /* Shut down */
    arch_shutdown();

    switch(arch_exit_path) {
        default:
            dbglog(DBG_CRITICAL, "arch: arch_exit_path has invalid value!\n");
            __fallthrough;
        case ARCH_EXIT_RETURN:
            arch_return(ret_code);
            break;
        case ARCH_EXIT_MENU:
            arch_menu();
            break;
        case ARCH_EXIT_REBOOT:
            arch_reboot();
            break;
    }
}

/* Called to shut down the system and return to the debug handler (if any) */
void arch_return(int ret_code) {
    /* Jump back to the boot loader */
    arch_real_exit(ret_code);
}

/* Called to jump back to the BIOS menu; assumes a normal shutdown is possible */
void arch_menu(void) {
    dbglog(DBG_CRITICAL, "arch: exiting the system to the BIOS menu\n");
    syscall_system_bios_menu();
}

/* Called to shut down non-gracefully; assume the system is in peril
   and don't try to call the dtors */
__used __noreturn
void arch_abort(void) {
    /* Disable the WDT, if active */
    wdt_disable();

    /* Turn off UBC breakpoints, if any */
    ubc_shutdown();

    if(DBG_CRITICAL <= DBGLOG_LEVEL_SUPPORT && DBG_CRITICAL <= dbglog_level)
        dbgio_write_str("arch: aborting the system\n");

    /* PVR disable-by-fire */
    PVR_SET(PVR_RESET, PVR_RESET_ALL);
    PVR_SET(PVR_RESET, PVR_RESET_NONE);

    /* Maple disable-by-fire */
    maple_dma_stop();

    /* Sound disable (nothing weird done in here) */
    spu_disable();

    /* Turn off any IRQs */
    irq_disable();

    arch_real_exit(EXIT_FAILURE);
}

/* Called to reboot the system; assume the system is in peril and don't
   try to call the dtors */
void arch_reboot(void) {
    typedef void (*reboot_func)(void) __noreturn;
    reboot_func rb;

    dbglog(DBG_CRITICAL, "arch: rebooting the system\n");

    /* Ensure that interrupts are disabled */
    irq_disable();

    /* Reboot */
    rb = (reboot_func)(MEM_AREA_P2_BASE | 0x00000000);
    rb();
}
