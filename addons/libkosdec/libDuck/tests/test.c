/* Copyright (C) 2026 Joseph Black */
#include <kosdec/duck.h>
#include "../src/quantizer.h"
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if(!(x)) return __LINE__; } while(0)

/* Compare each table entry and both signs against the IMA arithmetic,
   including the two samples immediately around each clipping point. */
static int predictor(void) {
    for(int i = 0; i <= 88; ++i) {
        for(int code = 0; code < 16; ++code) {
            int mag = code & 7;
            int delta = (2*mag + 1) * scale[i] / 8;
            if(code & 8)
                delta = -delta;
            int index = i + (mag < 4 ? -1 : 2*mag - 6);
            int limit = (delta < 0 ? -32768 : 32767) - delta;
            int samples[] = {-32768, 0, 32767, limit-1, limit, limit+1};
            for(unsigned j = 0; j < sizeof(samples)/sizeof(samples[0]); ++j) {
                int value = samples[j];
                if(value < -32768 || value > 32767)
                    continue;
                channel_t ch = {value, i};
                int next = value + delta;
                next = next < -32768 ? -32768 : next > 32767 ? 32767 : next;
                CHECK(expand(&ch, code) == next && ch.sample == next);
                CHECK(ch.index == (index < 0 ? 0 : index > 88 ? 88 : index));
            }
        }
    }
    return 0;
}

static int audio(void) {
    uint8_t block[18] = {0};
    int16_t pcm[4];
    size_t n = 42;
    block[16] = 0x21;
    block[17] = 3;
    CHECK(kosdec_dk3_decode(block, 17, pcm, 2, &n) && !n);
    CHECK(kosdec_dk3_decode(block, 18, pcm, 1, &n) == KOSDEC_DUCK_NO_SPACE && !n);
    CHECK(!kosdec_dk3_decode(block, 18, pcm, 2, &n) && n == 2);
    CHECK(pcm[0] == 6 && pcm[1] == -2 && pcm[2] == 12 && pcm[3] == 4);
    block[15] = 89;
    CHECK(kosdec_dk3_decode(block, 18, pcm, 2, &n) && !n);
    uint8_t dk4[] = {1,0,0,0, 255,255,0,0, 0x1a};
    CHECK(!kosdec_dk4_decode(dk4, 9, 2, pcm, 2, &n) && n == 2);
    CHECK(pcm[0] == 1 && pcm[1] == -1 && pcm[2] == 3 && pcm[3] == -5);
    CHECK(kosdec_dk4_decode(dk4, 9, 2, pcm, 1, &n) && !n);
    dk4[4] = 0x1a;
    CHECK(!kosdec_dk4_decode(dk4, 5, 1, pcm, 3, &n) && n == 3);
    CHECK(pcm[0] == 1 && pcm[1] == 3 && pcm[2] == -1);
    dk4[2] = 89;
    CHECK(kosdec_dk4_decode(dk4, 5, 1, pcm, 3, &n) && !n);
    int16_t samples[10];
    uint8_t stereo[] = {1,0,0,0,255,255,0,0,0x1a,0x8b,0x7f,0x13};
    uint8_t mono[] = {1,0,0,0,0x1a,0x8b,0x7f,0x13};
    CHECK(!kosdec_dk4_decode(stereo, 12, 2, samples, 5, &n) && n == 5);
    CHECK(!memcmp(samples, (int16_t[]){1,-1,3,-5,3,-11,16,-24,22,-10}, 20));
    CHECK(!kosdec_dk4_decode(mono, 8, 1, samples, 9, &n) && n == 9);
    CHECK(!memcmp(samples, (int16_t[]){1,3,-1,-1,-7,6,-24,-12,15}, 18));
    CHECK(kosdec_duck_frames(KOSDEC_DUCK_DK3, 2, 2048) == 2708);
    CHECK(!kosdec_duck_frames(KOSDEC_DUCK_DK3, 1, 2048));
    CHECK(!kosdec_duck_frames(KOSDEC_DUCK_DK4, 3, 2048));
    CHECK(!kosdec_duck_frames(KOSDEC_DUCK_DK4, 1, 65536));
    CHECK(kosdec_duck_frames(KOSDEC_DUCK_DK4, 1, 4) == 1);
    uint8_t groups[21] = {0};
    groups[16] = 0x21;
    groups[17] = 0x43;
    groups[18] = 0x65;
    groups[19] = 0x87;
    groups[20] = 0x09;
    int16_t result[12];
    CHECK(!kosdec_dk3_decode(groups, sizeof(groups), result, 6, &n) && n == 6);
    CHECK(!memcmp(result, (int16_t[]){6,-2,12,4,28,2,42,16,71,47,59,35}, 24));
    return 0;
}


int main(void) {
    int rc = predictor();
    if(!rc)
        rc = audio();
    if(rc)
        printf("failed line %d\n", rc);
    else
        puts("Duck DK3 and DK4: passed");
    return !!rc;
}
