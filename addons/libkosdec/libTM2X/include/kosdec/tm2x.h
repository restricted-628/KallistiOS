/* Copyright (C) 2026 Joseph Black */
#ifndef KOSDEC_TM2X_H
#define KOSDEC_TM2X_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum kosdec_tm2x_result {
    KOSDEC_TM2X_OK, KOSDEC_TM2X_INVALID, KOSDEC_TM2X_UNSUPPORTED,
    KOSDEC_TM2X_NEED_KEY, KOSDEC_TM2X_NO_SPACE
};

/** Private fields, visible for caller allocation. Use one per video stream. */
typedef struct {
    unsigned width, height, active, pitch;
    uint8_t *surface[2];
    unsigned count[2];
    int16_t delta[2][256];
    struct {
        uint16_t offset;
        uint8_t length;
    } codes[256];
    struct {
        int16_t dx, dy;
        uint8_t mode, previous;
        union {
            uint8_t vertical[2]; /* Contoured prediction. */
            uint8_t copies;      /* Consecutive previous-picture copies. */
        };
    } blocks[255];
    int16_t shape[2][32][8];
} kosdec_tm2x_t;

/** Bytes per surface for a supported multiple-of-eight frame, else zero. */
size_t kosdec_tm2x_bytes(unsigned width, unsigned height);

/** Supply two disjoint writable buffers of at least capacity bytes EACH.
    Keep both exclusively for this stream until reset or disposal. Reinitialize
    after seeking to an independent frame. No allocator or device access. */
enum kosdec_tm2x_result kosdec_tm2x_init(kosdec_tm2x_t *ctx,
    unsigned width, unsigned height, void *first, void *second, size_t capacity);

/** As above, for padded surfaces. Pitch is in bytes, at least 2*width.
    Each buffer must have pitch*height bytes. Padding is left untouched. */
enum kosdec_tm2x_result kosdec_tm2x_init_pitched(kosdec_tm2x_t *ctx,
    unsigned width, unsigned height, unsigned pitch,
    void *first, void *second, size_t capacity);

/** Decode one complete AVI video payload, without chunk header/padding.
    Packet, context and surfaces must not overlap. On success *pixels borrows
    U,Y0,V,Y1 (2*width visible bytes, ctx->pitch stride) until the next call.
    On error *pixels is NULL; the last good reference and tables survive. */
enum kosdec_tm2x_result kosdec_tm2x_decode(kosdec_tm2x_t *ctx,
    const void *packet, size_t bytes, const uint8_t **pixels);

#ifdef __cplusplus
}
#endif
#endif
