/* KallistiOS ##version##
   Copyright (C) 2026 Joseph Black. See libsh4der/README.md for dependencies. */
#ifndef KOS_SH4DER_CHUNK_H
#define KOS_SH4DER_CHUNK_H

#include <dc/pvr_chunk_cache.h>
#include <dc/pvr_chunk_texture_asset.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Prepare a runtime, linear PAL4 image for a Compact texture binding.
    Source rows are tightly packed, even X in the low nibble. Width and height
    are powers of two, 8..1024. Supply disjoint RAM and a 32-byte aligned
    destination. The returned image borrows that destination. Existing PTX1
    images are already encoded: pass them directly to the upload API. */
int sh4der_kos_chunk_pal4(pvr_chunk_texture_image_t *image, uint16_t id,
                          unsigned width, unsigned height,
                          const void *src, size_t bytes,
                          void *dst, size_t capacity);

#define SH4DER_KOS_CHUNK_SHORT_MAX 32

/** Reuse one scratch area across strips. Contents are private to capture. */
typedef struct sh4der_kos_chunk_scratch {
    float xf[8 * SH4DER_KOS_CHUNK_SHORT_MAX];
    uint32_t colors[SH4DER_KOS_CHUNK_SHORT_MAX];
    uint16_t indices[1 + SH4DER_KOS_CHUNK_SHORT_MAX];
    uint8_t codes[SH4DER_KOS_CHUNK_SHORT_MAX];
} sh4der_kos_chunk_scratch_t;

/** Positive view Z. Screen = (cx + x*sx/z, cy - y*sy/z, zs/z). */
typedef struct sh4der_kos_chunk_camera {
    float sx, sy, cx, cy, zs, near_z;
} sh4der_kos_chunk_camera_t;

/** Capture one admitted ordinary cache strip into aligned PVR vertices.
    xyz is indexed by original source index, not occurrence; supply finite
    view positions in the projection's numeric domain. Cached UV and ARGB
    remain per corner. Clips only the near plane; no software face culling.
    All buffers must be disjoint. Capacity is in vertices. At most 6*(n-2)
    are needed with clipping, n without. Returns the number written, 0
    when rejected, or -1 before output (ENOTSUP for long strips or varying
    offset color). For positive counts bind that strip's material and emit
    the resulting runs through the same KOS sink. No scene, DMA or SQ calls. */
int sh4der_kos_chunk_capture(const pvr_chunk_cache_draw_t *draw, size_t strip,
                             const sh4der_kos_chunk_camera_t *camera,
                             const point_t *xyz, size_t xyz_count,
                             sh4der_kos_chunk_scratch_t *scratch,
                             pvr_vertex_t *out, size_t capacity);

#ifdef __cplusplus
}
#endif
#endif
