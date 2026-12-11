/* Copyright (C) 2026 Joseph Black */
#ifndef KOSDEC_SFD_PLANE_COPY_H
#define KOSDEC_SFD_PLANE_COPY_H

#include <stdint.h>
#include <string.h>
#ifdef __sh__
#include <sh4zam/shz_mem.h>
#endif

/* Copy disjoint borrowed picture data to a retained main-RAM slot.
   Neither the public frame nor the supplied workspace promises cache-line
   alignment. Keep the ordinary caller's alignment and FPU-mode contract. */
static inline void sfd_copy_plane(uint8_t *dst, const uint8_t *src, size_t bytes) {
#ifdef __sh__
    if(!(((uintptr_t)dst | (uintptr_t)src | bytes) & 7u) &&
       !(__builtin_sh_get_fpscr() & ((1u << 19) | (1u << 20)))) {
        if(!(((uintptr_t)dst | bytes) & 31u))
            shz_memcpy32(dst, src, bytes);
        else
            shz_memcpy8(dst, src, bytes);
        return;
    }
#endif
    memcpy(dst, src, bytes);
}
#endif
