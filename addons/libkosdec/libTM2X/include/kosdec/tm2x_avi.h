/* Copyright (C) 2026 Joseph Black */
#ifndef KOSDEC_TM2X_AVI_H
#define KOSDEC_TM2X_AVI_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Read exactly bytes at offset into dst, returning zero on success. */
typedef int (*kosdec_tm2x_read_t)(void *user, uint32_t offset, void *dst,
                                  size_t bytes);

typedef struct {
    unsigned width, height;
    uint32_t rate, scale;  /**< Video frame rate is rate/scale. */
    unsigned audio_tag, channels, block_bytes, sample_rate, sample_bits;
    /* Internal traversal state. */
    kosdec_tm2x_read_t read;
    void *user;
    uint32_t cursor, end, record_end, resume;
    unsigned video, audio, streams;
    /* Optional playback input: positive progress, zero wait, negative fault.
       Each copy of the traversal has independent partial header storage. */
    ptrdiff_t (*pull)(void *, uint32_t, void *, size_t);
    int (*prefetch)(void *, uint32_t);
    uint8_t header[12];
    size_t header_used;
} kosdec_tm2x_avi_t;

enum kosdec_tm2x_packet {
    KOSDEC_TM2X_AVI_ERROR = -1, KOSDEC_TM2X_END, KOSDEC_TM2X_VIDEO,
    KOSDEC_TM2X_AUDIO, KOSDEC_TM2X_REPEAT, KOSDEC_TM2X_WAIT
};

/** Classic single-RIFF AVI. Select first TM2X video and first audio stream.
    Returns zero on success. Caller owns reader and payload storage. */
int kosdec_tm2x_open(kosdec_tm2x_avi_t *avi, kosdec_tm2x_read_t read,
                     void *user, uint32_t file_bytes);

/** Returns a payload range, not a pointer. A zero-length video repeats
    the last frame. Check audio_tag before choosing a decoder. Async
    playback returns WAIT on missing header bytes; retry the same cursor. */
enum kosdec_tm2x_packet kosdec_tm2x_next(kosdec_tm2x_avi_t *avi,
                                         uint32_t *offset, uint32_t *bytes);

#ifdef __cplusplus
}
#endif
#endif
