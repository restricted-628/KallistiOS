/* Copyright (C) 2026 Joseph Black */
#include <kosdec/duck.h>

/* IMA ADPCM quantizer steps and magnitude adaptation. */
static const int16_t scale[89] = {
    7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,
    55,60,66,73,80,88,97,107,118,130,143,157,173,190,209,230,253,
    279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,
    1166,1282,1411,1552,1707,1878,2066,2272,2499,2749,3024,3327,
    3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,
    11487,12635,13899,15289,16818,18500,20350,22385,24623,27086,
    29794,32767
};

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

typedef struct { int sample, index; } channel_t;

static int expand(channel_t *ch, unsigned bits) {
    unsigned mag = bits & 7;
    int step = (int)(2 * mag + 1) * scale[ch->index] / 8;
    int sample = ch->sample + ((bits & 8) ? -step : step);
    int index = ch->index + (mag < 4 ? -1 : 2 * (int)mag - 6);
    ch->index = index < 0 ? 0 : index > 88 ? 88 : index;
    ch->sample = sample < -32768 ? -32768 : sample > 32767 ? 32767 : sample;
    return ch->sample;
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
    for(size_t i = channels*4; i < bytes; ++i, ++p) {
        *pcm++ = expand(&ch[0], *p >> 4);
        *pcm++ = expand(&ch[channels-1], *p & 15);
    }
    *written = frames;
    return KOSDEC_DUCK_OK;
}
