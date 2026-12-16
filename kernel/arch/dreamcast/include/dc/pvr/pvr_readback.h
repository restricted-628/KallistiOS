/* KallistiOS ##version##
   Copyright (C) 2026 Joseph Black
*/
#ifndef __DC_PVR_READBACK_H
#define __DC_PVR_READBACK_H

#include <dc/pvr/pvr_texture_heap.h>

__BEGIN_DECLS

/** One outstanding VRAM-to-RAM transfer, independent of a render ticket. */
typedef uint64_t pvr_readback_id_t;

/** Begin a full, raw surface readback through Holly PVR-DMA on Dreamcast.
    Supply the last writing RTT ticket (must match the surface and have reached
    COMPLETE), or NULL only for a non-rendered, already retired source.
    Source: 64-bit VRAM aperture, first 8 MiB. Destination: canonical P1
    main RAM. Both addresses and the exact surface byte count must be
    32-byte aligned. All storage, including id, must be disjoint.

    One owner thread, interrupts enabled, between scenes only. Serialize other
    VRAM access including direct SQ, raw DMA, device transfers and allocator
    operations on the source. Do not use with another Holly PVR-DMA owner.
    Keep source and destination reserved and untouched until final poll.
    Returns 0 and publishes id on admission, -1 with errno otherwise. */
int pvr_readback_begin(const pvr_txr_surface_t *surface,
                       const pvr_render_ticket_t *writer,
                       void *dst, size_t bytes, pvr_readback_id_t *id);

/** Same contract for a ready, unpinned heap texture. First retire any
    upload or tracked render using pvr_texture_heap_retire(). The driver
    pins only this allocation through final poll. The same owner may
    compact other textures with pvr_texture_heap_compact_step(). */
int pvr_texture_heap_readback_begin(pvr_texture_heap_t *heap,
                                    pvr_texture_handle_t handle,
                                    void *dst, size_t bytes,
                                    pvr_readback_id_t *id);

/** Returns 0 while pending, 1 on success, or -1 on error. Only 1 or -1
    with EIO consumes the ID and releases both buffers. EIO means discard
    the result. A caller timeout, ESTALE or any other refusal releases
    nothing. Resume polling the original ID. No implicit DMA abort. */
int pvr_readback_poll(pvr_readback_id_t id);

/** \brief How much main RAM to use for a displayed-frame copy. */
typedef enum pvr_framebuffer_mode {
    PVR_FRAMEBUFFER_STAGED, /**< Read the whole frame before uploading. */
    PVR_FRAMEBUFFER_BANDED  /**< Reuse up to 8192 bytes between SQ bursts. */
} pvr_framebuffer_mode_t;

/** \brief Copy the displayed Dreamcast frame into a separate texture.

    Call between scenes after DISPLAYED, from one thread with interrupts
    enabled. Pass an idle, exclusive, non-mipmapped linear or X32-stride
    surface in texture RAM matching the display width and pixel packing
    (RGB565 or RGB555 as ARGB1555 with texture alpha ignored). Use a height
    covering the scanout lines. Extra rows stay untouched. Configure the
    shared stride separately and restrict UVs to the copied area.

    Supply 32-byte aligned P1 scratch disjoint from the descriptor, of size
    width * scanout_lines * 2, or min(that, 8192) for BANDED. Serialize raw
    VRAM access, mode changes, shutdown and device transfers as for readback.
    Both modes are synchronous. Returns 0 on success or -1 with errno, e.g.
    EAGAIN before first presentation or EBUSY during rendering or a pending
    flip. Discard the output after an SQ error. No background work survives. */
int pvr_framebuffer_capture(const pvr_txr_surface_t *surface,
                            void *scratch, size_t capacity,
                            pvr_framebuffer_mode_t mode);

__END_DECLS
#endif
