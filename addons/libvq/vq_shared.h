/* KallistiOS: offline exact packing of Dreamcast shared VQ dictionaries. */
#ifndef KOS_LIBVQ_SHARED_H
#define KOS_LIBVQ_SHARED_H

#include "vq_encode.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    unsigned width, height;
    size_t index_offset, index_bytes;
    unsigned declared_entries, index_base;
} vq_shared_view_t;

typedef struct {
    uint8_t *data;
    size_t bytes;       /* Whole upload, including zero-filled 32-byte padding. */
    size_t useful_bytes;/* Real book and index bytes only. */
    size_t min_vram_offset; /* Preceding address space, not owned by the group. */
    unsigned entries;   /* Real count, not any view's nominal book span. */
    vq_shared_view_t *views; /* Input order; actual placement may differ. */
    size_t count;
} vq_shared_t;

/* Exact union of the referenced eight-byte vectors for two or more
 * nonmipmapped RGB565 textures. Inputs may have full or compact books.
 * Produces one immutable payload at a 32-byte-aligned VRAM destination;
 * the last map may extend beyond the 2 KiB window. Failure leaves out
 * unchanged. Use a new/cleared output and disjoint inputs. The views are
 * for sampling only: never upload or free them as independent surfaces.
 * The returned host memory is not a DMA staging buffer. On target, stage
 * in suitable aligned memory or use the combined bytes as a disc asset.
 * Returns -ENOSPC when the union/placement cannot be represented. */
int vq_shared_pack_exact(const vq_texture_t *const *textures, size_t count,
                         vq_shared_t *out);
/* Validate the packed view ranges and every live index before binding. */
int vq_shared_validate(const vq_shared_t *group);
void vq_shared_free(vq_shared_t *group);

#ifdef __cplusplus
}
#endif
#endif
