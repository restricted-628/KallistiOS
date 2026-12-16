/* KallistiOS ##version##
   Copyright (C) 2026 Joseph Black. */
#ifndef KOS_SH4DER_TRANSFER_H
#define KOS_SH4DER_TRANSFER_H
#include <dc/pvr/pvr_readback.h>
#include <sh4der_kos_glow.h>
#ifdef __cplusplus
extern "C" {
#endif

/** Whole, encoded surfaces only. No implicit staging or conversion. */
typedef enum sh4der_kos_transfer_kind {
    SH4DER_KOS_UPLOAD = 1,     /**< surface (e.g. image.surface), src, bytes */
    SH4DER_KOS_READ,           /**< surface, dst, bytes; writer for RTT */
    SH4DER_KOS_CAPTURE,        /**< READ plus frame and snapshot ID */
    SH4DER_KOS_HEAP_UPLOAD,    /**< heap, handle, src, bytes */
    SH4DER_KOS_HEAP_READ,      /**< heap, handle, dst, bytes */
    SH4DER_KOS_GLOW_PAIR       /**< glow, maps; publish only after both */
} sh4der_kos_transfer_kind_t;

typedef struct sh4der_kos_transfer {
    sh4der_kos_transfer_kind_t kind;
    /* Last use of upload destination(s), or exact RTT writer for reads.
       Zero only for idle storage. Retire heap render pins separately. */
    pvr_render_ticket_t ticket;
    const pvr_txr_surface_t *surface;
    union { const void *src; void *dst; };
    size_t bytes;
    const sh4der_kos_frame_binding_t *frame;
    sh4der_kos_frame_id_t *snapshot;
    pvr_texture_heap_t *heap;
    pvr_texture_handle_t handle;
    sh4der_kos_glow_binding_t *glow;
    const sh4der_kos_glow_stage_t *maps;
} sh4der_kos_transfer_t;

/** Zero-initialize. Fields are read-only to callers. completed counts
    successful jobs; jobs != NULL means resources are still borrowed. */
typedef struct sh4der_kos_batch {
    sh4der_kos_transfer_t *jobs;
    size_t count, completed;
    pvr_txr_request_t *upload;
    pvr_readback_id_t read;
    bool heap_upload, small, cancelling;
    unsigned pauses;
    size_t remaining;
} sh4der_kos_batch_t;

/** Admit a finite FIFO without starting hardware. Supply zero-initialized
    descriptors with the fields above, stable bindings and 32-byte aligned
    buffers (canonical P1 for readback). Control records, IDs, bindings and
    payloads must be disjoint. Jobs may reuse payloads in FIFO order.
    Keep jobs and all referenced storage
    exclusively borrowed until jobs becomes NULL, including on timeout.
    Never start a scene, rebind, free, issue raw transfers or shut down
    the PVR during a transfer. Queuing while building a scene is allowed:
    poll defers starts until the entire scene completes.
    Use heap jobs, never borrowed surface pointers, for movable textures.
    One ordinary owner thread; finish outstanding list flushes separately.
    Returns 0 or -1/errno without taking ownership on failure. */
int sh4der_kos_batch_begin(sh4der_kos_batch_t *batch,
    sh4der_kos_transfer_t *jobs, size_t count);

/** Set the byte allowance for new starts in the current gap between
    scenes. Default SIZE_MAX is unlimited. Zero stops starts. Refill once
    per gap. Each whole surface must fit, including each half of a glow pair.
    In-flight requests have already been charged. */
int sh4der_kos_batch_budget(sh4der_kos_batch_t *batch, size_t bytes);

/** Pair each successful pause with a resume while the batch is live.
    Pauses nest and block new starts only. Before starting a disc read,
    keep polling until the batch retires or batch_idle reports true.
    These calls only govern this batch. */
int sh4der_kos_batch_pause(sh4der_kos_batch_t *batch);
int sh4der_kos_batch_resume(sh4der_kos_batch_t *batch);
bool sh4der_kos_batch_idle(const sh4der_kos_batch_t *batch);

/** Service between scenes. One start or retirement per call. Returns 1
    when complete, 0 while pending, -1/errno on error. If jobs remains
    non-NULL after an error, ownership is uncertain: retain and poll again.
    A terminal failure skips the remaining jobs. Discard failed outputs.
    Independent earlier tickets still need their own retirement. */
int sh4der_kos_batch_poll(sh4der_kos_batch_t *batch);

/** Stop new starts and poll once. Continue polling until retired. Returns
    -1/ECANCELED after draining, or a transfer error; no hardware abort. */
int sh4der_kos_batch_cancel(sh4der_kos_batch_t *batch);

/** Use instead of direct heap compaction while jobs are queued. Move at
    most one texture and refresh matching queued handles. Apply the returned
    move to application handles and rebuild cached headers as usual.
    Only between scenes; no CPU moves during a channel-2 upload. */
int sh4der_kos_batch_compact(sh4der_kos_batch_t *batch,
    pvr_texture_heap_t *heap, pvr_texture_move_t *move);

#ifdef __cplusplus
}
#endif
#endif
