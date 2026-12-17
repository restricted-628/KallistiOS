/* KOS Video interleaved layout. */
#ifndef KVX_WIRE_H
#define KVX_WIRE_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>

enum {
    WIDTH = 640, HEIGHT = 448, PIXELS = WIDTH * HEIGHT, YUV = PIXELS * 3 / 2,
    AUDIO_RATE = 48000, FPS = 30, TICK = AUDIO_RATE / FPS, LEAD = 16,
    LIMIT = 24000, HEADER = 32, RECORD = 12,
    VQ = 0, PACKED = 1, HOLD = 2, DIRECT = 3,
    BOOK = 2048, PATTERNS = 1024, CELLS = PIXELS / 16,
    BASE_BYTES = BOOK + PATTERNS + CELLS, TILE = 256, TILES = CELLS / TILE,
    DMA_BYTES = BOOK + 87 * TILE * 4
};
typedef struct {
    uint32_t size, kind, base, patches;
} kvx_op;

static inline uint32_t get32(const uint8_t *p) {
    return p[0] | p[1]<<8 | p[2]<<16 | (uint32_t)p[3]<<24;
}

static inline void put32(uint8_t *p, uint32_t n) {
    for(int i = 0; i < 4; i++)
        p[i] = (uint8_t)(n >> (8*i));
}

/* Reflected CRC-32, small table for the SH-4. */
static inline uint32_t update(uint32_t crc, const uint8_t *p, size_t n) {
    static const uint32_t table[16] = {
        0,0x1db71064,0x3b6e20c8,0x26d930ac,0x76dc4190,0x6b6b51f4,0x4db26158,0x5005713c,
        0xedb88320,0xf00f9344,0xd6d6a3e8,0xcb61b38c,0x9b64c2b0,0x86d3d2d4,0xa00ae278,0xbdbdf21c
    };
    while(n--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ table[crc & 15];
        crc = (crc >> 4) ^ table[crc & 15];
    }
    return crc;
}

static inline unsigned ahead(unsigned frames) {
    return (frames < LEAD ? frames : LEAD) * TICK;
}

static inline void header(uint8_t *p, unsigned frames, unsigned bytes) {
    memcpy(p, "KVX2", 4);
    put32(p+4, WIDTH | HEIGHT<<16);
    put32(p+8, FPS);
    put32(p+12, AUDIO_RATE);
    put32(p+16, frames);
    put32(p+20, bytes);
    memcpy(p+24, "YA4S", 4);
    put32(p+28, ~update(update(~0u, p, 28), p+HEADER, ahead(frames)));
}

static inline unsigned check_header(const uint8_t *p, unsigned bytes) {
    unsigned frames = get32(p+16);
    if(!frames || bytes < HEADER || frames > (bytes-HEADER)/(TICK+RECORD) ||
       memcmp(p,"KVX2",4) || get32(p+4) != (WIDTH | HEIGHT<<16) ||
       get32(p+8) != FPS || get32(p+12) != AUDIO_RATE || bytes != get32(p+20) ||
       memcmp(p+24,"YA4S",4))
        return 0;
    return frames;
}

static inline uint32_t initial_crc(const uint8_t *p, unsigned frames) {
    return ~update(update(~0u, p, 28), p+HEADER, ahead(frames));
}

static inline int parse(kvx_op *op, const uint8_t *p, unsigned tick) {
    uint32_t code = get32(p);
    *op = (kvx_op){code & 0xffffff, code >> 24, get32(p+4)&65535, get32(p+4)>>16};
    if(op->kind == HOLD)
        return tick && !op->size && !op->base && !op->patches ? 0 : -1;
    if(op->size > LIMIT || op->patches > CELLS || op->base+6*op->patches != op->size)
        return -1;
    if(op->kind == DIRECT) return op->base && !op->patches ? 0 : -1;
    return (op->kind == VQ && op->base == BASE_BYTES) ||
           (op->kind == PACKED && op->base && op->base < BASE_BYTES) ? 0 : -1;
}
#endif
