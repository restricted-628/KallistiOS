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

__END_DECLS
#endif
