/* Banked KVX sector directory. N video byte counts, then N+1 audio CRCs. */
#ifndef KVX_BANK_H
#define KVX_BANK_H
#include "wire.h"

enum { SECTOR_BYTES = 2048, HALF = 8192, BANK = 2*HALF, BANK_SECTORS = BANK/SECTOR_BYTES,
       MAX_GROUPS = 4095, MAX_GROUP_BYTES = 11*(RECORD+LIMIT) };

static inline unsigned sectors_for(unsigned bytes) {
    return (bytes+SECTOR_BYTES-1)/SECTOR_BYTES;
}

static inline unsigned directory_sectors(unsigned groups) {
    return sectors_for(HEADER + 8*groups + 4);
}

/* Picture i belongs to the bank containing its first stereo sample. */
static inline unsigned first_picture(unsigned group) {
    return (group*BANK + TICK-1)/TICK;
}

static inline uint32_t directory_crc(const uint8_t *data, unsigned groups) {
    return ~update(update(~0u,data,28),data+HEADER,8*groups+4);
}
#endif
