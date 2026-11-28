/* KallistiOS ##version##
   Copyright (C) 2026 Joseph Black
*/
#include <kos.h>
#include <dc/asic.h>
#include <dc/gdrom_direct.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "mmio-shim.h"
#include "../../../../kernel/arch/dreamcast/hardware/g1_bus.h"
#include "../../../../kernel/arch/dreamcast/hardware/cdrom_request.h"

KOS_INIT_FLAGS(INIT_DEFAULT & ~INIT_CDROM);

_Static_assert(GDROM_DIRECT_SECTOR_MODE1 == 0, "preserve cooked ABI");
_Static_assert(GDROM_DIRECT_SECTOR_MODE2_FORM1 == 1, "preserve cooked ABI");
static unsigned checks, failures, locks, unlocks;
static bool testing, held, mmio_error;
static bool needs_status, sticky_irq, unowned_dma, bus_faulted;
static unsigned external_reads_due, posted_reads, ordered_entries;
static enum { IDLE, PACKET, DATA, DONE } phase;
static uint8_t packet[12], control;
static unsigned packet_bytes;
static size_t response_bytes, consumed, command_end, sector_size, total_sectors;
static uint8_t expected_flags;
static unsigned error_command;
static uint64_t fake_time;
static uint32_t time_step, lock_timeouts[4];
static uint16_t capacity;
static _Alignas(32) uint8_t storage[48 * GDROM_DIRECT_RAW_SECTOR_SIZE + 4];
static uint8_t *const buffer = storage + 2; /* Only two-byte aligned. */
static bool run_async;
static unsigned callbacks;
static cdrom_request_t *cancel_target;
static unsigned cancel_after;
static bool cdda_test;
static unsigned cdda_commands;
static uint8_t toc_bytes[408];
static bool mode_test, mode_data_out;
static uint8_t mode_bytes[8];
static semaphore_t entered, release_worker;

#define CHECK(c) do { ++checks; if(!(c)) { ++failures; \
    printf("DIRECT-RAW-PIO: failed line=%d errno=%d\n", __LINE__, errno); \
} } while(0)

void __wrap_cdrom_media_monitor_report_result(int result, cdrom_request_backend_t backend) {
    CHECK(result != ERR_OK && backend == CDROM_REQUEST_BACKEND_DIRECT);
}

static void completed(cdrom_request_t *request, const cdrom_request_status_t *status,
                      void *data) {
    (void)request;
    CHECK(data == buffer && !held && status->backend == CDROM_REQUEST_BACKEND_DIRECT);
    ++callbacks;
}

static int block_executor(cdrom_request_t *request, void *data) {
    (void)request; (void)data;
    sem_signal(&entered);
    sem_wait(&release_worker);
    return ERR_OK;
}

static cdrom_request_status_t finish(cdrom_request_t *request, bool callback) {
    cdrom_request_status_t status = { 0 };
    CHECK(request != NULL);
    if(!request) return status;
    CHECK(!cdrom_request_wait(request, 5000, &status));
    if(callback) CHECK(!cdrom_request_wait_callback(request, 5000));
    CHECK(!cdrom_request_destroy(request));
    return status;
}

static uint16_t group_size(void) {
    size_t remaining = command_end - consumed;
    return remaining > 2048 ? 2048 : (uint16_t)remaining;
}

static uint8_t payload(size_t offset) { return (uint8_t)(offset * 17 + 3); }

uint8_t raw_probe_in8(uintptr_t address) {
    if(!testing || !held)
        mmio_error = true;
    if(address == G1_ATA_STATUS_REG && needs_status) {
        irq_mask_t state = irq_disable();
        CHECK((state & 0xf0u) == 0xf0u);
        irq_restore(state);
        needs_status = false;
    }
    if(address == G1_ATA_ALTSTATUS || address == G1_ATA_STATUS_REG)
        return G1_ATA_SR_DRDY | ((phase == PACKET || phase == DATA) ? G1_ATA_SR_DRQ : 0);
    if(address == G1_ATA_IRQ_REASON)
        return phase == PACKET ? G1_ATA_IR_COD
            : phase == DATA ? (mode_data_out ? 0 : G1_ATA_IR_IO)
            : G1_ATA_IR_COD | G1_ATA_IR_IO;
    if(address == G1_ATA_LBA_MID)
        return (uint8_t)group_size();
    if(address == G1_ATA_LBA_HIGH)
        return (uint8_t)(group_size() >> 8);
    mmio_error = true;
    return 0;
}

uint16_t raw_probe_in16(uintptr_t address) {
    uint16_t word;
    if(!held || address != G1_ATA_DATA || phase != DATA || consumed >= response_bytes)
        mmio_error = true;
    if(mode_test)
        word = 0; /* A valid mode page with all writable fields zero. */
    else if(cdda_test)
        word = toc_bytes[consumed] | ((uint16_t)toc_bytes[consumed + 1] << 8);
    else
        word = payload(consumed) | ((uint16_t)payload(consumed + 1) << 8);
    consumed += 2;
    if(consumed == command_end)
        phase = DONE;
    return word;
}

uint32_t raw_probe_in32(uintptr_t address) {
    irq_mask_t state = irq_disable();
    CHECK(held && address == ASIC_ACK_B && !needs_status
          && (state & 0xf0u) == 0xf0u && external_reads_due);
    irq_restore(state);
    if(external_reads_due && --external_reads_due == 0)
        ++ordered_entries;
    if(posted_reads) {
        --posted_reads;
        return BIT(0) | BIT(3);
    }
    return (sticky_irq ? BIT(0) : 0) | BIT(3);
}

void raw_probe_out8(uintptr_t address, uint8_t value) {
    if(!testing || !held)
        mmio_error = true;
    CHECK(!external_reads_due && !needs_status);
    if(address == G1_ATA_CTL) {
        if(value == 0x0a) {
            irq_mask_t state = irq_disable();
            CHECK((state & 0xf0u) == 0xf0u);
            irq_restore(state);
            needs_status = true;
            external_reads_due = sticky_irq ? 5 : 4;
            posted_reads = 1;
        }
        control = value;
    }
    else if(address == G1_ATA_LBA_MID)
        capacity = (capacity & 0xff00) | value;
    else if(address == G1_ATA_LBA_HIGH)
        capacity = (capacity & 0xff) | ((uint16_t)value << 8);
    else if(address == G1_ATA_COMMAND_REG) {
        if(value != G1_ATA_CMD_PACKET
                || (phase != IDLE && !((cdda_test || mode_test) && phase == DONE)))
            mmio_error = true;
        packet_bytes = 0;
        phase = PACKET;
    }
    else if(address != G1_ATA_FEATURES && address != G1_ATA_LBA_LOW)
        mmio_error = true;
}

void raw_probe_out16(uintptr_t address, uint16_t value) {
    if(mode_data_out && held && address == G1_ATA_DATA && phase == DATA
            && consumed < sizeof(mode_bytes)) {
        CHECK(control == 0x0a && !external_reads_due && !needs_status);
        mode_bytes[consumed++] = (uint8_t)value;
        mode_bytes[consumed++] = (uint8_t)(value >> 8);
        if(consumed == sizeof(mode_bytes))
            phase = DONE;
        return;
    }
    if(!held || address != G1_ATA_DATA || phase != PACKET || packet_bytes >= 12) {
        mmio_error = true;
        return;
    }
    packet[packet_bytes++] = (uint8_t)value;
    packet[packet_bytes++] = (uint8_t)(value >> 8);
    if(packet_bytes == 12) {
        if(mode_test) {
            mode_data_out = packet[0] == 0x12;
            if(mode_data_out) {
                CHECK(packet[2] == 2 && packet[4] == sizeof(mode_bytes)
                      && capacity == sizeof(mode_bytes));
                response_bytes = command_end = sizeof(mode_bytes);
            }
            else {
                CHECK(packet[0] == 0x11 && !packet[2] && packet[4] == 32
                      && capacity == 32);
                response_bytes = command_end = 32;
            }
            consumed = 0;
            phase = DATA;
            return;
        }
        if(cdda_test) {
            ++cdda_commands;
            if(packet[0] == 0x14) {
                const uint8_t wanted[12] = {0x14, 0, 0, 1, 0x98};
                CHECK(!memcmp(packet, wanted, sizeof(wanted)) && capacity == 408);
                response_bytes = command_end = sizeof(toc_bytes);
                consumed = 0;
                phase = DATA;
            }
            else {
                const uint8_t wanted[12] = {0x20, 1, 0, 0, 150, 0, 0, 0, 0, 0x10, 0};
                CHECK(!memcmp(packet, wanted, sizeof(wanted)));
                response_bytes = command_end = consumed = 0;
                phase = DONE;
            }
            return;
        }
        size_t start = (locks - 1) * 16;
        size_t count = total_sectors - start;
        uint32_t fad = 150 + start;
        if(count > 16) count = 16;
        uint8_t wanted[12] = { 0x30, expected_flags, fad >> 16, fad >> 8, fad,
                              0, 0, 0, 0, 0, count, 0 };
        CHECK(!memcmp(packet, wanted, 12) && capacity == count * sector_size);
        command_end = locks == error_command || start + count == total_sectors ? response_bytes
            : (start + count) * sector_size;
        phase = command_end > consumed ? DATA : DONE;
    }
}

void raw_probe_out32(uintptr_t address, uint32_t value) {
    if(!held || unowned_dma
            || (address != G1_ATA_PIO_RACCESS_WAIT && address != G1_ATA_PIO_WACCESS_WAIT)
            || value != G1_ACCESS_PIO_DEFAULT)
        mmio_error = true;
}

int __real_g1_bus_lock_timed(uint32_t timeout);
int __real_g1_bus_unlock(void);
int __real_g1_bus_dma_in_progress(void);
void __real_g1_bus_mark_faulted(void);
uint64_t raw_probe_time(void) { return fake_time; }
int __wrap_g1_bus_dma_in_progress(void) {
    return testing ? unowned_dma : __real_g1_bus_dma_in_progress();
}
void __wrap_g1_bus_mark_faulted(void) {
    if(testing)
        bus_faulted = true;
    else
        __real_g1_bus_mark_faulted();
}
int __wrap_g1_bus_lock_timed(uint32_t timeout) {
    if(!testing)
        return __real_g1_bus_lock_timed(timeout);
    CHECK(!held && timeout);
    if(locks < 4) lock_timeouts[locks] = timeout;
    ++locks;
    held = true;
    return 0;
}
int __wrap_g1_bus_unlock(void) {
    if(!testing)
        return __real_g1_bus_unlock();
    CHECK(held && ((phase == DONE && consumed == command_end && control == 0x08)
                  || (cancel_target && phase == IDLE)));
    ++unlocks;
    held = false;
    phase = IDLE;
    fake_time += time_step;
    if(cancel_target && unlocks == cancel_after)
        CHECK(!cdrom_request_cancel(cancel_target));
    return 0;
}
int __wrap_g1_bus_select_device_timed(uint8_t device, uint32_t timeout, uint8_t *previous) {
    CHECK(held && device == 0 && timeout && !previous);
    return 0;
}
int __wrap_g1_bus_wait_status(uint8_t set, uint8_t clear, uint32_t timeout, uint8_t *status) {
    CHECK(held && !set && clear == (G1_ATA_SR_BSY | G1_ATA_SR_DRQ) && timeout);
    *status = G1_ATA_SR_DRDY;
    return 0;
}

static void run_read(gdrom_direct_sector_type_t type, size_t sectors, int extra,
                     int error, uint32_t step) {
    size_t expected = sectors * (type == GDROM_DIRECT_SECTOR_RAW2352 ? 2352 : 2048);
    gdrom_direct_result_t result;
    expected_flags = type == GDROM_DIRECT_SECTOR_RAW2352 ? 0x10
        : type == GDROM_DIRECT_SECTOR_MODE1 ? 0x24 : 0x28;
    sector_size = type == GDROM_DIRECT_SECTOR_RAW2352 ? 2352 : 2048;
    total_sectors = sectors;
    size_t commands = (sectors + 15) / 16;
    size_t returned_bytes = (size_t)((int)expected + extra);
    if(error_command) {
        commands = error_command;
        returned_bytes = (size_t)((int)(commands * 16 * sector_size) + extra);
    }
    if(error == ETIMEDOUT) {
        commands = (10000 + step - 1) / step;
        returned_bytes = commands * 16 * sector_size;
    }
    bool bytes_ok = true;
    size_t written_bytes = returned_bytes;
    if(written_bytes > commands * 16 * sector_size)
        written_bytes = commands * 16 * sector_size;
    memset(storage, 0xa5, sizeof(storage));
    memset(&result, 0xa5, sizeof(result));
    response_bytes = returned_bytes;
    consumed = 0;
    command_end = 0;
    fake_time = 100;
    time_step = step;
    packet_bytes = locks = unlocks = ordered_entries = 0;
    phase = IDLE;
    mmio_error = false;
    if(run_async) {
        callbacks = 0;
        cdrom_request_t *request = gdrom_direct_read_sectors_pio_async(
            buffer, 150, sectors, type, 10000, &result, completed, buffer);
        cdrom_request_status_t status = finish(request, true);
        cdrom_request_state_t state = error == ETIMEDOUT ? CDROM_REQUEST_TIMED_OUT
            : error ? CDROM_REQUEST_ERROR : CDROM_REQUEST_COMPLETE;
        size_t copied = written_bytes < expected ? written_bytes : expected;
        CHECK(status.state == state && callbacks == 1);
        CHECK(status.command == CD_CMD_PIOREAD && status.backend == CDROM_REQUEST_BACKEND_DIRECT);
        CHECK(status.completed_bytes == copied && status.io_completed_bytes == copied
              && status.remaining_bytes == expected - copied);
    }
    else {
        CHECK(gdrom_direct_read_sectors(buffer, 150, sectors, type, 10000, &result)
              == (error ? -1 : 0));
        CHECK(!error || errno == error);
    }
    CHECK(locks == commands && unlocks == commands && !held && !mmio_error);
    CHECK(ordered_entries == commands);
    for(size_t i = 0; i < commands; ++i)
        CHECK(lock_timeouts[i] == 10000 - i * step);
    CHECK(result.transferred == returned_bytes
          && result.phase == (error == ETIMEDOUT ? GDROM_DIRECT_PHASE_WAIT_IDLE
                                                 : GDROM_DIRECT_PHASE_COMPLETE)
          && !result.sense_valid && !result.recovery_attempted);
    for(size_t i = 0; i < expected; ++i)
        if(buffer[i] != (i < written_bytes ? payload(i) : 0xa5))
            bytes_ok = false;
    CHECK(bytes_ok && storage[0] == 0xa5 && storage[1] == 0xa5
          && buffer[expected] == 0xa5 && buffer[expected + 1] == 0xa5);
}

static void run_cases(void) {
    run_read(GDROM_DIRECT_SECTOR_MODE1, 1, 0, 0, 0);
    run_read(GDROM_DIRECT_SECTOR_MODE2_FORM1, 16, 0, 0, 0);
    run_read(GDROM_DIRECT_SECTOR_RAW2352, 1, 0, 0, 0);
    run_read(GDROM_DIRECT_SECTOR_RAW2352, 3, 0, 0, 0);
    run_read(GDROM_DIRECT_SECTOR_RAW2352, 16, 0, 0, 0);
    run_read(GDROM_DIRECT_SECTOR_RAW2352, 1, -2, EPROTO, 0);
    run_read(GDROM_DIRECT_SECTOR_RAW2352, 1, 2, EMSGSIZE, 0);
    run_read(GDROM_DIRECT_SECTOR_MODE1, 17, 0, 0, 0);
    run_read(GDROM_DIRECT_SECTOR_MODE2_FORM1, 33, 0, 0, 0);
    run_read(GDROM_DIRECT_SECTOR_RAW2352, 17, 0, 0, 0);
    run_read(GDROM_DIRECT_SECTOR_RAW2352, 32, 0, 0, 0);
    run_read(GDROM_DIRECT_SECTOR_RAW2352, 33, 0, 0, 4000);
    run_read(GDROM_DIRECT_SECTOR_RAW2352, 33, -2, EPROTO, 0);
    run_read(GDROM_DIRECT_SECTOR_RAW2352, 33, 2, EMSGSIZE, 0);
    run_read(GDROM_DIRECT_SECTOR_RAW2352, 33, 0, ETIMEDOUT, 10000);
    run_read(GDROM_DIRECT_SECTOR_RAW2352, 33, 0, ETIMEDOUT, 6000);
    error_command = 2;
    run_read(GDROM_DIRECT_SECTOR_RAW2352, 33, -2, EPROTO, 0);
    run_read(GDROM_DIRECT_SECTOR_RAW2352, 33, 2, EMSGSIZE, 0);
    error_command = 0;
}

static void check_cdda_density(void) {
    cdda_test = true;
    memset(toc_bytes, 0xff, sizeof(toc_bytes));
    memcpy(toc_bytes, (const uint8_t[]){1, 0, 0, 150}, 4);
    memcpy(toc_bytes + 396, (const uint8_t[]){1, 1, 0, 0}, 4);
    memcpy(toc_bytes + 400, (const uint8_t[]){1, 1, 0, 0}, 4);
    memcpy(toc_bytes + 404, (const uint8_t[]){1, 0, 0x10, 0}, 4);
    for(unsigned track = 1; track <= 2; ++track) {
        gdrom_direct_result_t result = {0};
        locks = unlocks = cdda_commands = 0;
        consumed = response_bytes = command_end = 0;
        fake_time = 100; time_step = 0; phase = IDLE; mmio_error = false;
        int rv = gdrom_direct_cdda_play(track, track, 0, CDDA_TRACKS, 1000, &result);
        if(track == 1)
            CHECK(rv == 0 && cdda_commands == 2);
        else
            CHECK(rv == -1 && errno == ENOENT && cdda_commands == 1);
        CHECK(locks == 1 && unlocks == 1 && !held && !mmio_error);
    }
    cdda_test = false;
}

static void check_pio_admission_faults(void) {
    gdrom_direct_result_t result;

    for(unsigned live = 0; live < 2; ++live) {
        locks = unlocks = ordered_entries = control = packet_bytes = 0;
        phase = IDLE;
        unowned_dma = live != 0;
        sticky_irq = !unowned_dma;
        mmio_error = bus_faulted = false;
        CHECK(gdrom_direct_read_sectors(buffer, 150, 1,
              GDROM_DIRECT_SECTOR_MODE1, 1000, &result) == -1);
        CHECK(errno == (unowned_dma ? EBUSY : EIO));
        CHECK(bus_faulted && held && locks == 1 && !unlocks && !mmio_error
              && !packet_bytes && !result.transferred);
        CHECK(ordered_entries == !unowned_dma && !external_reads_due);
        CHECK(control == (unowned_dma ? 0 : 0x0a));
        held = false; /* Reset only the fixture's retained fault. */
    }
    unowned_dma = sticky_irq = false;
}

static void check_mode_data_out(void) {
    const gdrom_direct_mode_settings_t settings = {
        .speed = GDROM_DIRECT_SPEED_2X,
        .standby_seconds = 0x0123,
        .ecc_retry = true,
        .form2_retry = true,
        .read_retry_count = 7
    };
    const uint8_t expected[8] = {2, 0, 1, 0x23, 0x11, 0, 0, 7};
    gdrom_direct_result_t result;

    locks = unlocks = ordered_entries = 0;
    phase = IDLE;
    mmio_error = false;
    mode_test = true;
    CHECK(gdrom_direct_set_mode(&settings, 1000, &result) == 0);
    CHECK(!memcmp(mode_bytes, expected, sizeof(expected)));
    CHECK(result.phase == GDROM_DIRECT_PHASE_COMPLETE
          && result.transferred == sizeof(expected) && !result.recovery_attempted);
    CHECK(locks == 1 && unlocks == 1 && !held && !mmio_error && ordered_entries == 2);
    mode_test = mode_data_out = false;
}

int main(void) {
    gdrom_direct_result_t result;
    CHECK(!cdrom_request_system_init());
    sem_init(&entered, 0);
    sem_init(&release_worker, 0);
    testing = true;
    for(unsigned pass = 0; pass < 2; ++pass) {
        run_async = pass != 0;
        run_cases();
    }
    locks = 0;
#define REJECT(b, f, n, t, ms) do { \
    memset(&result, 0xa5, sizeof(result)); \
    CHECK(gdrom_direct_read_sectors(b, f, n, t, ms, &result) == -1 && errno == EINVAL); \
    CHECK(!locks && result.transferred == 0 && !result.sense_valid); \
    CHECK(!gdrom_direct_read_sectors_pio_async(b, f, n, t, ms, NULL, NULL, NULL) \
          && errno == EINVAL && !locks); \
} while(0)
    REJECT(NULL, 150, 1, GDROM_DIRECT_SECTOR_RAW2352, 1000);
    REJECT(buffer + 1, 150, 1, GDROM_DIRECT_SECTOR_RAW2352, 1000);
    REJECT(buffer, 149, 1, GDROM_DIRECT_SECTOR_RAW2352, 1000);
    REJECT(buffer, 150, 0, GDROM_DIRECT_SECTOR_RAW2352, 1000);
    REJECT(buffer, 150, SIZE_MAX / 2352 + 1, GDROM_DIRECT_SECTOR_RAW2352, 1000);
    REJECT((void *)(UINTPTR_MAX - 1), 150, 1, GDROM_DIRECT_SECTOR_RAW2352, 1000);
    REJECT(buffer, 0xffffff, 2, GDROM_DIRECT_SECTOR_RAW2352, 1000);
    REJECT(buffer, 150, 1, (gdrom_direct_sector_type_t)99, 1000);
    REJECT(buffer, 150, 1, GDROM_DIRECT_SECTOR_RAW2352, 0);
    CHECK(gdrom_direct_read_sectors_dma(storage, 150, 1, GDROM_DIRECT_SECTOR_RAW2352,
                                       1000, &result) == -1 && errno == EINVAL && !locks);
    CHECK(!gdrom_direct_read_sectors_dma_async(storage, 150, 1, GDROM_DIRECT_SECTOR_RAW2352,
                                              1000, NULL, NULL, NULL) && errno == EINVAL);
    CHECK(!gdrom_direct_sector_range_open(150, 2, GDROM_DIRECT_SECTOR_RAW2352)
          && errno == EINVAL);
    CHECK(!gdrom_direct_stream_session_start(150, 2, GDROM_DIRECT_SECTOR_RAW2352, 1000, 1000)
          && errno == EINVAL);

    for(unsigned cancel = 0; cancel < 3; ++cancel) {
        cdrom_request_t *blocker = cdrom_request_submit_executor(CD_CMD_SEEK,
            NULL, 0, 0, 0, 0, 1000, block_executor, NULL, NULL, NULL, NULL);
        CHECK(blocker != NULL && !sem_wait_timed(&entered, 1000));
        memset(&result, 0xa5, sizeof(result));
        memset(storage, 0xa5, sizeof(storage));
        total_sectors = 17; sector_size = 2352; expected_flags = 0x10;
        response_bytes = 17 * 2352; consumed = command_end = 0;
        locks = unlocks = callbacks = 0; phase = IDLE; mmio_error = false;
        fake_time = 100; time_step = 0;
        cdrom_request_t *request = gdrom_direct_read_sectors_pio_async(
            buffer, 150, 17, GDROM_DIRECT_SECTOR_RAW2352, 100,
            &result, completed, buffer);
        CHECK(request != NULL);
        if(cancel == 1) CHECK(!cdrom_request_cancel(request));
        if(cancel == 2) { cancel_target = request; cancel_after = 1; }
        /* Time spent waiting before first execution is not charged. */
        fake_time += 1000;
        sem_signal(&release_worker);
        (void)finish(blocker, false);
        cdrom_request_status_t status = finish(request, true);
        size_t copied = cancel == 1 ? 0 : cancel == 2 ? 16 * 2352 : 17 * 2352;
        CHECK(status.state == (cancel ? CDROM_REQUEST_CANCELLED : CDROM_REQUEST_COMPLETE));
        CHECK(status.completed_bytes == copied && status.io_completed_bytes == copied
              && status.remaining_bytes == 17 * 2352 - copied && callbacks == 1);
        CHECK(!held && !mmio_error && consumed == copied);
        if(cancel == 1) CHECK(!locks && result.transferred == 0xa5a5a5a5u);
        else CHECK(locks == 2 && unlocks == 2 && lock_timeouts[0] == 100
                   && result.transferred == copied);
        bool okay = true;
        for(size_t i = 0; i < 17 * 2352; ++i)
            if(buffer[i] != (i < copied ? payload(i) : 0xa5)) okay = false;
        CHECK(okay && storage[0] == 0xa5 && buffer[17 * 2352] == 0xa5);
        cancel_target = NULL;
    }
    check_cdda_density();
    check_mode_data_out();
    check_pio_admission_faults();
    cdrom_request_system_shutdown();
    locks = 0;
    memset(&result, 0xa5, sizeof(result));
    CHECK(!gdrom_direct_read_sectors_pio_async(buffer, 150, 1,
          GDROM_DIRECT_SECTOR_RAW2352, 100, &result, NULL, NULL) && errno == ENODEV);
    CHECK(!locks && result.transferred == 0xa5a5a5a5u);
    sem_destroy(&entered);
    sem_destroy(&release_worker);
    testing = false;
    printf("DIRECT-RAW-PIO: %s checks=%u\n", failures ? "FAIL" : "PASS", checks);
    return failures ? 1 : 0;
}
