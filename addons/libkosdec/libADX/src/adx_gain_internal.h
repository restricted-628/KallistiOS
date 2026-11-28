#ifndef KOSDEC_ADX_GAIN_INTERNAL_H
#define KOSDEC_ADX_GAIN_INTERNAL_H

#include <stddef.h>
#include <stdint.h>
#include "adx_legacy_gain_table.h"

static inline uint8_t legacy_gain_tl(int32_t requested) {
    const unsigned magnitude = requested < -999 ? 999 : requested < 0 ? (unsigned)-requested : 0;
    size_t lo = 0, hi = sizeof(legacy_gain_ranges) / sizeof(legacy_gain_ranges[0]);
    while(lo + 1 < hi) {
        size_t middle = lo + (hi - lo) / 2;
        if(legacy_gain_ranges[middle].first > magnitude) hi = middle;
        else lo = middle;
    }
    return legacy_gain_ranges[lo].tl;
}

#endif
