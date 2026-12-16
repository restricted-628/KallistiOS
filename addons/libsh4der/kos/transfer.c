/* KallistiOS ##version##
   Copyright (C) 2026 Joseph Black. */
#include <sh4der_kos_transfer.h>
#include <errno.h>
#include <limits.h>

static int fail(int error) {
    errno = error;
    return -1;
}

static bool managed(const sh4der_kos_transfer_t *j) {
    return j->kind == SH4DER_KOS_HEAP_UPLOAD || j->kind == SH4DER_KOS_HEAP_READ;
}

static bool valid(const sh4der_kos_transfer_t *j) {
    const pvr_render_ticket_t *t = &j->ticket;
    if(j->kind == SH4DER_KOS_GLOW_PAIR)
        return j->glow && j->glow->big && j->glow->small && j->maps &&
            j->maps->source.generation && j->maps->source.render;

    const void *ram = j->kind == SH4DER_KOS_UPLOAD || j->kind == SH4DER_KOS_HEAP_UPLOAD
        ? j->src : j->dst;
    if(!ram || !j->bytes || (((uintptr_t)ram | j->bytes) & 31u))
        return false;
    if(managed(j))
        return j->heap && j->handle.owner == j->heap && j->handle.generation;
    if(!j->surface || j->surface->byte_size != j->bytes)
        return false;
    if(j->kind == SH4DER_KOS_UPLOAD)
        return true;
    if(t->id && (!t->to_texture || t->target != j->surface->vram))
        return false;
    if(j->kind == SH4DER_KOS_READ)
        return true;
    const sh4der_kos_frame_binding_t *f = j->frame;
    return j->kind == SH4DER_KOS_CAPTURE && f && j->snapshot && f->generation &&
        t->id && t->target == (const void *)f->pixels && t->width == f->width &&
        t->height == f->height && t->stride == f->stride &&
        j->surface->format == PVR_TXR_SURFACE_RGB565;
}

int sh4der_kos_batch_begin(sh4der_kos_batch_t *b, sh4der_kos_transfer_t *jobs,
                           size_t count) {
    if(!b || !jobs || !count)
        return fail(EINVAL);
    if(b->jobs)
        return fail(EBUSY);
    for(size_t i = 0; i < count; ++i)
        if(!valid(&jobs[i]))
            return fail(EINVAL);
    *b = (sh4der_kos_batch_t){ .jobs = jobs, .count = count, .remaining = SIZE_MAX };
    return 0;
}

int sh4der_kos_batch_budget(sh4der_kos_batch_t *b, size_t bytes) {
    if(!b || !b->jobs)
        return fail(EINVAL);
    b->remaining = bytes;
    return 0;
}

int sh4der_kos_batch_pause(sh4der_kos_batch_t *b) {
    if(!b || !b->jobs)
        return fail(EINVAL);
    if(b->pauses == UINT_MAX)
        return fail(EOVERFLOW);
    ++b->pauses;
    return 0;
}

int sh4der_kos_batch_resume(sh4der_kos_batch_t *b) {
    if(!b || !b->jobs || !b->pauses)
        return fail(EINVAL);
    --b->pauses;
    return 0;
}

bool sh4der_kos_batch_idle(const sh4der_kos_batch_t *b) {
    return b && !b->read && !b->heap_upload && !b->upload;
}

/* No scene hooks. A sealed TMMP pass or a list DMA interrupt is not the
   end of a scene. Driver admission still arbitrates outstanding loans. */
static int quiet(bool own_read) {
    pvr_pipeline_status_t p;
    if(pvr_get_pipeline_status(&p) < 0)
        return -1;
    return !p.scene_active && !p.ta_busy && !p.render_busy &&
        (own_read || !p.dma_busy) && p.queued_render_id == p.completed_render_id;
}

static int finish(sh4der_kos_batch_t *b, int error) {
    b->jobs = NULL;
    return error ? fail(error) : 1;
}

static int start(sh4der_kos_batch_t *b, sh4der_kos_transfer_t *j) {
    size_t bytes = j->bytes;
    if(j->kind == SH4DER_KOS_GLOW_PAIR)
        bytes = b->small ? sizeof(j->maps->small) : sizeof(j->maps->big);
    if(b->pauses || bytes > b->remaining)
        return 0;
    int rc = quiet(false);
    if(rc <= 0)
        return rc < 0 ? finish(b, errno) : 0;
    const pvr_render_ticket_t *ticket = j->ticket.id ? &j->ticket : NULL;
    if(ticket) {
        pvr_render_stage_t stage;
        if(pvr_render_ticket_get_stage(ticket, &stage) < 0)
            return finish(b, errno);
        if(stage < PVR_RENDER_STAGE_COMPLETE)
            return 0;
    }

    switch(j->kind) {
        case SH4DER_KOS_HEAP_READ:
            rc = pvr_texture_heap_readback_begin(j->heap, j->handle, j->dst,
                                                 j->bytes, &b->read);
            break;
        case SH4DER_KOS_HEAP_UPLOAD:
            rc = pvr_texture_heap_upload(j->heap, j->handle, j->src, j->bytes, true);
            b->heap_upload = rc == 0;
            break;
        case SH4DER_KOS_CAPTURE:
        case SH4DER_KOS_READ:
            rc = pvr_readback_begin(j->surface, ticket, j->dst, j->bytes, &b->read);
            if(!rc && j->kind == SH4DER_KOS_CAPTURE)
                *j->snapshot = (sh4der_kos_frame_id_t){0};
            break;
        case SH4DER_KOS_UPLOAD:
            rc = pvr_txr_surface_upload_async(j->surface, j->src, j->bytes, &b->upload);
            break;
        case SH4DER_KOS_GLOW_PAIR:
            if(b->small)
                rc = pvr_txr_surface_upload_async(j->glow->small, j->maps->small,
                                                  sizeof(j->maps->small), &b->upload);
            else
                rc = pvr_txr_surface_upload_async(j->glow->big, j->maps->big,
                                                  sizeof(j->maps->big), &b->upload);
            if(!rc)
                j->glow->ready = false;
            break;
        default:
            return finish(b, EINVAL);
    }
    if(!rc && b->remaining != SIZE_MAX)
        b->remaining -= bytes;
    if(rc < 0 && errno != EBUSY && errno != EINPROGRESS && errno != EAGAIN)
        return finish(b, errno);
    return 0;
}

int sh4der_kos_batch_poll(sh4der_kos_batch_t *b) {
    if(!b || !b->jobs)
        return fail(EINVAL);
    sh4der_kos_transfer_t *j = &b->jobs[b->completed];

    /* Poll the active operation before checking the pipeline: our own
       transfer can be the reason the pipeline reports DMA busy. */
    if(b->read) {
        int rc = pvr_readback_poll(b->read);
        if(rc < 0 && errno != EIO)
            return -1;
        if(!rc)
            return 0;
        b->read = 0;
        if(rc < 0)
            return finish(b, EIO);
    }
    else if(b->heap_upload) {
        /* The heap destroys its own request before reporting the terminal
           upload result. Unknown errors must never permit reuse. */
        if(pvr_texture_heap_retire(j->heap, j->handle) < 0) {
            if(errno == EAGAIN || errno == EBUSY)
                return 0;
            if(errno != EIO && errno != ECANCELED)
                return -1;
            b->heap_upload = false;
            return finish(b, errno);
        }
        b->heap_upload = false;
    }
    else if(b->upload) {
        pvr_txr_request_status_t status;
        if(pvr_txr_request_get_status(b->upload, &status) < 0)
            return -1;
        if(status.state == PVR_TXR_REQUEST_DMA || status.state == PVR_TXR_REQUEST_CONVERTING)
            return 0;
        if(pvr_txr_request_destroy(b->upload) < 0)
            return errno == EBUSY ? 0 : -1;
        b->upload = NULL;
        if(status.result || status.state != PVR_TXR_REQUEST_COMPLETE)
            return finish(b, status.result ? status.result : EIO);
    }
    else
        return b->cancelling ? finish(b, ECANCELED) : start(b, j);

    if(b->cancelling)
        return finish(b, ECANCELED);
    if(j->kind == SH4DER_KOS_GLOW_PAIR) {
        if(!b->small) {
            b->small = true;
            return 0;
        }
        b->small = false;
        j->glow->source = j->maps->source;
        j->glow->ready = true;
    }
    if(j->kind == SH4DER_KOS_CAPTURE)
        *j->snapshot = (sh4der_kos_frame_id_t){j->frame->generation, j->ticket.id};
    return ++b->completed == b->count ? finish(b, 0) : 0;
}

int sh4der_kos_batch_cancel(sh4der_kos_batch_t *b) {
    if(!b || !b->jobs)
        return fail(EINVAL);
    b->cancelling = true;
    return sh4der_kos_batch_poll(b);
}

int sh4der_kos_batch_compact(sh4der_kos_batch_t *b, pvr_texture_heap_t *heap,
                             pvr_texture_move_t *move) {
    if(!b || !b->jobs || !heap || !move)
        return fail(EINVAL);
    if(b->heap_upload || b->upload)
        return fail(EBUSY);
    int rc = quiet(b->read != 0);
    if(rc <= 0)
        return rc < 0 ? -1 : fail(EBUSY);
    rc = pvr_texture_heap_compact_step(heap, move);
    if(rc == 1) {
        for(size_t i = b->completed; i < b->count; ++i) {
            sh4der_kos_transfer_t *j = &b->jobs[i];
            if(managed(j) && j->heap == heap && j->handle.slot == move->before.slot &&
               j->handle.generation == move->before.generation)
                j->handle = move->after;
        }
    }
    return rc;
}
