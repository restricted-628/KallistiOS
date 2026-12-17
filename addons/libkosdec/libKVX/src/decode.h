#ifndef KVX_DECODE_H
#define KVX_DECODE_H
#include "wire.h"
#include <lz4.h>

/* Each 64x64 tile has 256 cells in PVR Y-first Morton order. The
   1024x512 index map is two adjacent 512x512 twiddle squares. */
static inline unsigned tile_slot(unsigned t) {
    unsigned x=t%10, y=t/10;
    return ((x&8)<<3) | ((x&4)<<3) | ((y&4)<<2) | ((x&2)<<2) |
           ((y&2)<<1) | ((x&1)<<1) | (y&1);
}

typedef struct {
    _Alignas(32) uint8_t book[BOOK];
    uint32_t cells[87*TILE];
} kvx_texture;
_Static_assert(sizeof(kvx_texture)==DMA_BYTES,"unexpected texture padding");

/* A malformed record never becomes a DMA source. No reference chain. */
static inline int reconstruct(kvx_texture *out, uint8_t *scratch,
                              const kvx_op *op, const uint8_t *data) {
    if(op->kind == HOLD) return 0;
    if(op->kind == DIRECT)
        return LZ4_decompress_safe((const char *)data,(char *)out,
                                   op->base,DMA_BYTES)==DMA_BYTES ? 0 : -1;
    const uint8_t *base = data;
    if(op->kind == PACKED) {
        if(LZ4_decompress_safe((const char *)data,(char *)scratch,
                               op->base,BASE_BYTES) != BASE_BYTES)
            return -1;
        base = scratch;
    }
    uint32_t pattern[256];
    memcpy(out->book,base,BOOK);
    memcpy(pattern,base+BOOK,sizeof(pattern));
    const uint8_t *map = base + BOOK + PATTERNS;
    for(unsigned t=0;t<TILES;t++) {
        uint32_t *dst = out->cells + tile_slot(t)*TILE;
        for(unsigned i=0;i<TILE;i++)
            dst[i] = pattern[*map++];
    }
    unsigned first = 0;
    const uint8_t *patch = data + op->base;
    for(unsigned j=0;j<op->patches;j++,patch+=6) {
        unsigned at = patch[0] | patch[1]<<8;
        if(at < first || at >= CELLS) return -1;
        first = at+1;
        memcpy(&out->cells[tile_slot(at/TILE)*TILE+at%TILE],patch+2,4);
    }
    return 0;
}
#endif
