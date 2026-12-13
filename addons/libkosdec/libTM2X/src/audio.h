/* Copyright (C) 2026 Joseph Black */
#ifndef TM2X_AUDIO_H
#define TM2X_AUDIO_H
#include <kosdec/tm2x.h>
#include <kosdec/duck.h>
#include <kosdec/tm2x_avi.h>
#include "input.h"

/* Independent cursor so neither interleave distance nor chunk boundaries
   dictate the amount of storage needed for a complete audio block. */
typedef struct {
    kosdec_tm2x_avi_t avi;
    uint32_t offset, left;
    size_t have;
} tm_audio_t;

static inline int tm_supported(const kosdec_tm2x_avi_t *m) {
    return m->sample_rate && m->block_bytes <= UINT16_MAX &&
        ((m->audio_tag == 1 && m->sample_bits == 16 &&
          (m->channels == 1 || m->channels == 2) &&
          m->block_bytes == 2*m->channels) ||
         kosdec_duck_frames(m->audio_tag, m->channels, m->block_bytes));
}

/* Batch small PCM frames into 4 KiB reads. */
static inline unsigned tm_batch(const kosdec_tm2x_avi_t *m) {
    return m->audio_tag == 1 ? 4096 : m->block_bytes;
}

static inline size_t tm_frames(const kosdec_tm2x_avi_t *m) {
    return m->audio_tag == 1 ? 4096 / m->block_bytes :
        kosdec_duck_frames(m->audio_tag, m->channels, m->block_bytes);
}

/* 1 batch, 0 clean end, -1 malformed/truncated, 2 retry with same block. */
static inline int tm_block(tm_audio_t *a, uint8_t *block, int16_t *pcm,
                           size_t capacity, size_t *frames) {
    kosdec_tm2x_avi_t *m = &a->avi;
    size_t have = a->have;
    a->have = 0;
    unsigned batch = tm_batch(m);
    while(have < batch) {
        if(!a->left) {
            uint32_t offset, left;
            int type = kosdec_tm2x_next(m, &offset, &left);
            if(type == KOSDEC_TM2X_WAIT) {
                a->have = have;
                return 2;
            }
            if(type == KOSDEC_TM2X_END) {
                if(!have)
                    return 0;
                if(have % m->block_bytes)
                    return -1;
                break;
            }
            if(type == KOSDEC_TM2X_AVI_ERROR)
                return -1;
            if(type != KOSDEC_TM2X_AUDIO)
                continue;
            a->offset = offset;
            a->left = left;
        }
        size_t n = batch - have;
        if(n > a->left)
            n = a->left;
        size_t copied = 0;
        int rc = tm_fill(m, a->offset, block + have, n, &copied);
        if(rc < 0)
            return -1;
        if(rc)
            n = copied;
        a->offset += n;
        a->left -= n;
        have += n;
        if(rc) {
            a->have = have;
            return 2;
        }
    }
    if(m->audio_tag == 1) {
        *frames = have / m->block_bytes;
        if(*frames > capacity)
            return -1;
        for(size_t i = 0; i < have; i += 2)
            *pcm++ = (int16_t)(block[i] | block[i+1] << 8);
        return 1;
    }
    int error = m->audio_tag == KOSDEC_DUCK_DK3 ?
        kosdec_dk3_decode(block, have, pcm, capacity, frames) :
        kosdec_dk4_decode(block, have, m->channels, pcm, capacity, frames);
    return error ? -1 : 1;
}
#endif
