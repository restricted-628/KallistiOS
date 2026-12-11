/* Copyright (C) 2026 Joseph Black */
#include "../src/plane_copy.h"
#include <stdio.h>

/* Exercise the native aligned copies and byte fallback. Compare every byte,
   including both guards; a host build alone never executes the SH-4 paths. */
static _Alignas(32) uint8_t source[8192 + 96], destination[sizeof(source)];

int main(void) {
    static const unsigned offsets[] = {0, 1, 4, 8, 16, 24};
    static const unsigned lengths[] = {31, 32, 40, 96, 128, 160, 512, 8192};
    for(size_t i = 0; i < sizeof(source); ++i)
        source[i] = (uint8_t)(i * 31u ^ (i >> 4));

    unsigned cases = 0;
    for(size_t a = 0; a < sizeof(offsets)/sizeof(*offsets); ++a) {
        for(size_t b = 0; b < sizeof(offsets)/sizeof(*offsets); ++b) {
            for(size_t k = 0; k < sizeof(lengths)/sizeof(*lengths); ++k) {
                uint8_t *dst = destination + 32 + offsets[a];
                const uint8_t *src = source + offsets[b];
                const size_t n = lengths[k];
                memset(dst - 1, 0x55, n + 2);
                const unsigned before = __builtin_sh_get_fpscr();
                sfd_copy_plane(dst, src, n);
                if(__builtin_sh_get_fpscr() != before || dst[-1] != 0x55 ||
                   dst[n] != 0x55 || memcmp(dst, src, n)) {
                    printf("SFD plane copy failed: dst+%u src+%u bytes=%zu\n",
                        offsets[a], offsets[b], n);
                    return 1;
                }
                ++cases;
            }
        }
    }
    printf("SFD plane copy: %u cases passed\n", cases);
    return 0;
}
