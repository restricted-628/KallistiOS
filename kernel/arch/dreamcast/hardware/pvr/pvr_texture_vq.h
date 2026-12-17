/* KallistiOS ##version##
   Internal checks for native libVQ indexed mip chains.
*/
#ifndef KOS_PVR_TEXTURE_VQ_H
#define KOS_PVR_TEXTURE_VQ_H

#include <dc/pvr.h>
#include <errno.h>

static inline bool pvr_indexed_vq_mips(const pvr_txr_surface_t *s) {
    return s->mipmapped && s->layout == PVR_TXR_SURFACE_VQ &&
           (s->format == PVR_TXR_SURFACE_PAL4BPP ||
            s->format == PVR_TXR_SURFACE_PAL8BPP);
}

static inline bool pvr_vq_level_shared(const pvr_txr_surface_t *s,
                                       uint32_t width) {
    return pvr_indexed_vq_mips(s) &&
           (s->format == PVR_TXR_SURFACE_PAL4BPP || width <= 2);
}

/* Low indices in a compact book could select unrelated VRAM. Check the
   intersection of the upload with the index stream before writing anything. */
static inline int pvr_vq_check_indices(const pvr_txr_surface_t *s, size_t offset,
                                       const uint8_t *src, size_t bytes) {
    unsigned base = 256u - s->codebook_size / 8u;
    size_t first = offset < s->codebook_size ? s->codebook_size : offset;
    size_t end = s->codebook_size + s->data_size;
    uintptr_t start = (uintptr_t)src;
    uintptr_t target = (uintptr_t)s->vram;

    if(start > UINTPTR_MAX - bytes ||
       (start < target + s->byte_size && target < start + bytes)) {
        errno = EINVAL;
        return -1;
    }
    if(!base)
        return 0;
    if(offset + bytes < end)
        end = offset + bytes;
    for(size_t i = first; i < end; ++i) {
        if(src[i - offset] < base) {
            errno = EILSEQ;
            return -1;
        }
    }
    return 0;
}
#endif
