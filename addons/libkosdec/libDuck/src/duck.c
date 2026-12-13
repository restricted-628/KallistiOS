/* Copyright (C) 2026 Joseph Black */
#include <kosdec/duck.h>

#include "quantizer.h"

size_t kosdec_duck_frames(unsigned tag, unsigned channels, size_t bytes) {
    if(bytes > UINT16_MAX)
        return 0;
    if(tag == KOSDEC_DUCK_DK3 && channels == 2 && bytes >= 18)
        return (bytes - 16) * 2 / 3 * 2;
    if(tag == KOSDEC_DUCK_DK4 && (channels == 1 || channels == 2) &&
       bytes >= channels * 4)
        return 1 + (bytes - channels*4) * 2 / channels;
    return 0;
}

static inline void pair(channel_t *sum, channel_t *diff, int16_t *pcm,
                        unsigned first, unsigned side, unsigned last) {
    int a = expand(sum, first);
    int d = expand(diff, side);
    int b = expand(sum, last);
    pcm[0] = (int16_t)(a + d);
    pcm[1] = (int16_t)(a - d);
    pcm[2] = (int16_t)(b + d);
    pcm[3] = (int16_t)(b - d);
}

enum kosdec_duck_result kosdec_dk3_decode(const void *block, size_t bytes,
        int16_t *pcm, size_t capacity, size_t *written) {
    const uint8_t *p = block;
    if(!written)
        return KOSDEC_DUCK_INVALID;
    *written = 0;
    size_t frames = kosdec_duck_frames(KOSDEC_DUCK_DK3, 2, bytes);
    if(!p || !pcm || !frames || p[14] > 88 || p[15] > 88)
        return KOSDEC_DUCK_INVALID;
    size_t pairs = frames / 2;
    if(capacity < pairs * 2)
        return KOSDEC_DUCK_NO_SPACE;
    channel_t sum = { (int16_t)(p[10] | p[11] << 8), p[14] };
    channel_t diff = { (int16_t)(p[12] | p[13] << 8), p[15] };
    p += 16;
    /* Three bytes contain two full sum/difference/sum groups. */
    for(size_t i = 0; i < pairs / 2; ++i, p += 3, pcm += 8) {
        pair(&sum, &diff, pcm, p[0] & 15, p[0] >> 4, p[1] & 15);
        pair(&sum, &diff, pcm+4, p[1] >> 4, p[2] & 15, p[2] >> 4);
    }
    if(pairs & 1)
        pair(&sum, &diff, pcm, p[0] & 15, p[0] >> 4, p[1] & 15);
    *written = pairs * 2;
    return KOSDEC_DUCK_OK;
}

enum kosdec_duck_result kosdec_dk4_decode(const void *block, size_t bytes,
        unsigned channels, int16_t *pcm, size_t capacity, size_t *written) {
    const uint8_t *p = block;
    if(!written)
        return KOSDEC_DUCK_INVALID;
    *written = 0;
    size_t frames = kosdec_duck_frames(KOSDEC_DUCK_DK4, channels, bytes);
    if(!p || !pcm || !frames)
        return KOSDEC_DUCK_INVALID;
    if(capacity < frames)
        return KOSDEC_DUCK_NO_SPACE;
    channel_t ch[2];
    for(unsigned i = 0; i < channels; ++i, p += 4) {
        if(p[2] > 88 || p[3])
            return KOSDEC_DUCK_INVALID;
        ch[i] = (channel_t){(int16_t)(p[0] | p[1] << 8), p[2]};
    }
    for(unsigned i = 0; i < channels; ++i)
        *pcm++ = ch[i].sample;
    /* Stereo updates independent predictors. Mono feeds the high
       nibble's sample and index into the low nibble. */
    const uint8_t *end = (const uint8_t *)block + bytes;
    if(channels == 2) {
        for(; p < end; ++p) {
            unsigned code = *p;
            *pcm++ = expand(&ch[0], code >> 4);
            *pcm++ = expand(&ch[1], code & 15);
        }
    }
    else {
        for(; p < end; ++p) {
            unsigned code = *p;
            *pcm++ = expand(&ch[0], code >> 4);
            *pcm++ = expand(&ch[0], code & 15);
        }
    }
    *written = frames;
    return KOSDEC_DUCK_OK;
}
