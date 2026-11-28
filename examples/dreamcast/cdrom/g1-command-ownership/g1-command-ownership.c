/* KallistiOS ##version##
   Copyright (C) 2026 Joseph Black
*/
#include <kos.h>
#include <dc/cdrom.h>
#include <dc/syscalls.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

KOS_INIT_FLAGS(INIT_DEFAULT & ~INIT_CDROM);

#include "../../../../kernel/arch/dreamcast/hardware/g1_dma_retire.h"

enum { COMPLETE, ABORT, RESET, LOCK_FAIL, STARTS_DMA };
static bool testing, held;
static unsigned int scenario, polls, locks, unlocks, aborts, resets, inits, failures;
static unsigned int live_reads, service_calls, status_calls, stop_writes;

#define CHECK(c) do { if(!(c)) { ++failures; \
    printf("G1-COMMAND: failed line=%d case=%u\n", __LINE__, scenario); } } while(0)

int __real_g1_bus_lock(void);
int __real_g1_bus_unlock(void);
int __real_thd_poll(thd_cb_t cb, void *data, unsigned long timeout);
int __real_g1_bus_dma_in_progress(void);
void __real_g1_bus_dma_disable(void);

int __wrap_g1_bus_dma_in_progress(void) {
    if(!testing)
        return __real_g1_bus_dma_in_progress();
    if(!live_reads)
        return 0;
    --live_reads;
    return 1;
}

void __wrap_g1_bus_dma_disable(void) {
    if(!testing)
        __real_g1_bus_dma_disable();
    else {
        CHECK(held && live_reads);
        ++stop_writes;
    }
}

int __wrap_g1_bus_lock(void) {
    if(!testing)
        return __real_g1_bus_lock();
    ++locks;
    CHECK(!held);
    if(scenario == LOCK_FAIL) {
        errno = EIO;
        return -1;
    }
    held = true;
    return 0;
}

int __wrap_g1_bus_unlock(void) {
    if(!testing)
        return __real_g1_bus_unlock();
    CHECK(held);
    if(scenario == ABORT || scenario == RESET)
        CHECK(aborts == 1);
    if(scenario == RESET)
        CHECK(resets == 1 && inits == 1);
    ++unlocks;
    held = false;
    return 0;
}

int __wrap_thd_poll(thd_cb_t cb, void *data, unsigned long timeout) {
    if(!testing)
        return __real_thd_poll(cb, data, timeout);
    CHECK(held);
    ++polls;
    if(polls == 2 && (scenario == ABORT || scenario == RESET))
        return 0;
    if(polls == 3 && scenario == RESET)
        return 0;
    if(scenario == STARTS_DMA && polls == 2) {
        int result;
        do {
            result = cb(data);
            if(live_reads)
                CHECK(!result && !status_calls);
        } while(!result && live_reads);
        return result ? result : cb(data);
    }
    return cb(data);
}

gdc_cmd_hnd_t __wrap_syscall_gdrom_send_command(cd_cmd_code_t cmd, void *params) {
    CHECK(testing && held && cmd == CD_CMD_REQ_STAT && !params);
    return 77;
}

void __wrap_syscall_gdrom_exec_server(void) {
    CHECK(testing && held && !live_reads);
    ++service_calls;
    if(scenario == STARTS_DMA && service_calls == 2)
        live_reads = 5;
}

cd_cmd_chk_t __wrap_syscall_gdrom_check_command(gdc_cmd_hnd_t hnd,
                                              cd_cmd_chk_status_t *status) {
    CHECK(testing && held && hnd == 77 && !live_reads);
    ++status_calls;
    memset(status, 0, sizeof(*status));
    return CD_CMD_COMPLETED;
}

int __wrap_syscall_gdrom_abort_command(gdc_cmd_hnd_t hnd) {
    CHECK(testing && held && hnd == 77 && locks == 1 && unlocks == 0);
    ++aborts;
    return 0;
}

void __wrap_syscall_gdrom_reset(void) {
    CHECK(testing && held && unlocks == 0);
    ++resets;
}

void __wrap_syscall_gdrom_init(void) {
    CHECK(testing && held && unlocks == 0);
    ++inits;
}

int main(void) {
    testing = true;
    for(scenario = COMPLETE; scenario <= STARTS_DMA; ++scenario) {
        int result;
        polls = locks = unlocks = aborts = resets = inits = 0;
        live_reads = service_calls = status_calls = 0;
        result = cdrom_exec_cmd_timed(CD_CMD_REQ_STAT, NULL, 20);
        CHECK(result == ((scenario == COMPLETE || scenario == STARTS_DMA) ? ERR_OK :
                         scenario == LOCK_FAIL ? ERR_HARDWARE : ERR_TIMEOUT));
        CHECK(locks == 1 && !held);
        CHECK(unlocks == (scenario == LOCK_FAIL ? 0u : 1u));
        CHECK(aborts == (scenario == ABORT || scenario == RESET ? 1u : 0u));
        CHECK(resets == (scenario == RESET ? 1u : 0u) && inits == resets);
        CHECK(cdrom_abort_cmd(20, false) == ERR_NO_ACTIVE);
        CHECK(locks == 1);
        if(scenario == STARTS_DMA)
            CHECK(service_calls == 3 && status_calls == 1);
    }

    held = true;
    live_reads = 7;
    g1_dma_retire_or_halt(true);
    CHECK(held && stop_writes == 1 && !live_reads);
    live_reads = 4;
    g1_dma_retire_or_halt(false);
    CHECK(held && stop_writes == 1 && !live_reads);
    held = false;
    testing = false;
    printf("G1-COMMAND: %s cases=7\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
