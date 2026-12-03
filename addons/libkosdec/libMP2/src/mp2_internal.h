#ifndef KOSDEC_MP2_INTERNAL_H
#define KOSDEC_MP2_INTERNAL_H

#include <kosdec/mp2.h>

enum { BANDS = 32, SLOTS = 36, HISTORY = 1024, MAX_CHANNELS = 2 };

struct kosdec_mp2_decoder {
    float history[MAX_CHANNELS][HISTORY];
    float subband[SLOTS][MAX_CHANNELS][BANDS];
    unsigned head, rate, channels;
};

#endif
