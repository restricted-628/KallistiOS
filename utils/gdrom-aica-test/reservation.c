/* Exercise the proposed optical adapter with the real writer state machine. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "snd_mem_reservation.h"

typedef uint64_t gdrom_direct_aica_reservation_t;
typedef int gdrom_direct_sector_type_t;
typedef struct { size_t transferred; } gdrom_direct_result_t;

enum { SECTOR = 2048, RAW_SECTOR = 2352, COOKED = 0, RAW = 1,
       BASE = 0x40000, TOTAL = 2 * SECTOR };
static wave_reservation_t allocation;
static size_t actual_bytes;
static int transport_error;
static unsigned transfers, pins;

static int outcome(int error) {
    if(!error)
        return 0;
    errno = error;
    return -1;
}

static size_t dma_range_bytes(size_t sectors, gdrom_direct_sector_type_t type) {
    if(type == RAW && !(sectors & 1u) && sectors <= SIZE_MAX / RAW_SECTOR)
        return sectors * RAW_SECTOR;
    if(type == COOKED && sectors <= SIZE_MAX / SECTOR)
        return sectors * SECTOR;
    return 0;
}

static int aica_read_args(uint32_t fad, size_t sectors, size_t bytes,
                          uint32_t timeout) {
    return outcome(fad < 150 || !sectors || !bytes || !timeout || timeout > 500
                   ? EINVAL : 0);
}

int snd_mem_reserve_wave(size_t bytes, uint64_t *token) {
    return outcome(token ? wave_reserve(&allocation, BASE, bytes, token) : EINVAL);
}

int snd_mem_wave_begin(uint64_t token, size_t offset, size_t bytes,
                              wave_write_t *writer, uint32_t *destination) {
    ++pins;
    return outcome(wave_begin(&allocation, token, offset, bytes, writer,
                              destination));
}

int snd_mem_wave_finish(wave_write_t writer, int error, size_t transferred) {
    return outcome(wave_finish(&allocation, writer, error, transferred));
}

int snd_mem_wave_close(uint64_t token, uint32_t *published) {
    uint32_t discard;
    return outcome(wave_close(&allocation, token, published != NULL,
                              published ? published : &discard));
}

static int gdrom_direct_read_sectors_dma_aica(uint32_t offset, uint32_t fad,
        size_t sectors, gdrom_direct_sector_type_t type, uint32_t timeout,
        gdrom_direct_result_t *result) {
    uint32_t unchanged = 0;
    assert(fad == (offset == BASE ? 150u : 151u));
    assert(timeout == 500 && allocation.writing == dma_range_bytes(sectors, type));
    assert(offset == BASE + allocation.filled);
    assert(snd_mem_wave_close(allocation.owner, NULL) == -1 && errno == EBUSY);
    assert(snd_mem_wave_close(allocation.owner, &unchanged) == -1 && errno == EBUSY);
    assert(!unchanged);
    wave_write_t other;
    assert(wave_begin(&allocation, allocation.owner, allocation.filled,
                      allocation.writing, &other, &unchanged) == EBUSY);
    ++transfers;
    result->transferred = actual_bytes;
    return outcome(transport_error);
}

#include "gdrom_aica_reservation.inc"

int main(void) {
    gdrom_direct_aica_reservation_t token = 0, next = 0;
    gdrom_direct_result_t result = {1};
    uint32_t offset = UINT32_MAX;

    assert(gdrom_direct_aica_reserve(TOTAL + 1, &token) == -1 && errno == EINVAL && !token);
    assert(gdrom_direct_aica_reserve(TOTAL, &token) == 0 && token);
    assert(gdrom_direct_aica_fill(token, 0, 150, SIZE_MAX, 0, 500, &result) == -1
           && errno == EINVAL && !pins && !result.transferred);
    assert(gdrom_direct_aica_fill(token, 0, 150, 1, 0, 0, NULL) == -1
           && errno == EINVAL && !pins);
    assert(gdrom_direct_aica_fill(token, SECTOR, 151, 1, 0, 500, NULL) == -1
           && errno == EINVAL && !transfers);
    assert(gdrom_direct_aica_adopt(token, &offset) == -1
           && errno == ENODATA && offset == UINT32_MAX);

    actual_bytes = SECTOR;
    assert(gdrom_direct_aica_fill(token, 0, 150, 1, 0, 500, &result) == 0
           && result.transferred == SECTOR);
    assert(gdrom_direct_aica_fill(token, SECTOR, 151, 2, 0, 500, NULL) == -1
           && errno == EINVAL && transfers == 1);
    transport_error = ETIMEDOUT;
    actual_bytes = SECTOR / 2;
    assert(gdrom_direct_aica_fill(token, SECTOR, 151, 1, 0, 500, &result) == -1
           && errno == ETIMEDOUT && result.transferred == SECTOR / 2);
    assert(gdrom_direct_aica_adopt(token, &offset) == -1
           && errno == ENODATA && offset == UINT32_MAX);
    transport_error = 0;
    assert(gdrom_direct_aica_fill(token, SECTOR, 151, 1, 0, 500, NULL) == -1
           && errno == EIO);
    assert(gdrom_direct_aica_adopt(token, &offset) == -1
           && errno == ENODATA && offset == UINT32_MAX);
    actual_bytes = SECTOR;
    assert(gdrom_direct_aica_fill(token, SECTOR, 151, 1, 0, 500, NULL) == 0);
    assert(gdrom_direct_aica_adopt(token, NULL) == -1 && errno == EINVAL);
    assert(gdrom_direct_aica_adopt(token, &offset) == 0 && offset == BASE);
    assert(gdrom_direct_aica_discard(token) == -1 && errno == ESTALE);
    assert(gdrom_direct_aica_reserve(TOTAL, &next) == 0 && next != token);
    assert(gdrom_direct_aica_adopt(token, &offset) == -1 && errno == ESTALE);
    assert(gdrom_direct_aica_discard(next) == 0 && transfers == 4);

    assert(gdrom_direct_aica_reserve(18 * SECTOR, &token) == 0);
    assert(gdrom_direct_aica_fill(token, 0, 150, 1, COOKED, 500, NULL) == 0);
    transport_error = EIO;
    actual_bytes = 16 * SECTOR; /* One retired segment before the later failure. */
    assert(gdrom_direct_aica_fill(token, SECTOR, 151, 17, COOKED, 500, &result) == -1
           && errno == EIO && result.transferred == 16 * SECTOR);
    assert(allocation.filled == SECTOR && !allocation.writing);
    assert(gdrom_direct_aica_discard(token) == 0);

    assert(gdrom_direct_aica_reserve(2 * RAW_SECTOR, &token) == 0);
    assert(gdrom_direct_aica_fill(token, 0, 150, 1, RAW, 500, &result) == -1
           && errno == EINVAL && !result.transferred);
    transport_error = 0;
    actual_bytes = 2 * RAW_SECTOR;
    assert(gdrom_direct_aica_fill(token, 0, 150, 2, RAW, 500, &result) == 0
           && result.transferred == 2 * RAW_SECTOR);
    assert(gdrom_direct_aica_adopt(token, &offset) == 0 && offset == BASE);
    puts("GD wave reservation: validation, retirement, retry and adoption PASS");
}
