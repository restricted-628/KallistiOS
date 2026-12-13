/* KallistiOS ##version##
   Optional movable sampled textures backed by one VRAM reservation.
*/
#include <dc/pvr/pvr_texture_heap.h>
#include <errno.h>
#include <string.h>

static int fail(int error) {
    errno = error;
    return -1;
}

static pvr_texture_heap_slot_t *lookup(pvr_texture_heap_t *heap,
                                       pvr_texture_handle_t handle) {
    if(!heap || handle.owner != heap || !heap->slots || handle.slot >= heap->count ||
       !handle.generation || heap->slots[handle.slot].generation != handle.generation) {
        errno = ESTALE;
        return NULL;
    }
    return &heap->slots[handle.slot];
}

int pvr_texture_heap_open(pvr_texture_heap_t *heap, size_t bytes,
                          pvr_texture_heap_slot_t *slots, size_t count) {
    if(!heap || !slots || !count || count > SIZE_MAX / sizeof(*slots))
        return fail(EINVAL);
    if(heap->slots)
        return fail(EBUSY);
    if(pvr_mem_reservation_alloc(&heap->reservation, bytes) < 0)
        return -1;
    memset(slots, 0, count * sizeof(*slots));
    heap->slots = slots;
    heap->count = count;
    return 0;
}

int pvr_texture_heap_close(pvr_texture_heap_t *heap) {
    if(!heap || !heap->slots)
        return fail(EINVAL);
    for(size_t i = 0; i < heap->count; ++i)
        if(heap->slots[i].generation)
            return fail(EBUSY);
    pvr_mem_reservation_release(&heap->reservation);
    heap->slots = NULL;
    heap->count = 0;
    return 0;
}

/* Check each occupied interval. On collision the earliest candidate becomes
   its end. Slots need no sorting and fixed/pending ranges are always included. */
static bool first_fit(const pvr_texture_heap_t *heap, size_t limit,
                      size_t span, size_t *offset) {
    size_t start = 0;
    while(start <= limit && span <= limit - start) {
        size_t next = start;
        for(size_t i = 0; i < heap->count; ++i) {
            const pvr_texture_heap_slot_t *s = &heap->slots[i];
            size_t end = s->offset + s->span;
            if(s->generation && s->offset < start + span && next < end)
                next = end;
        }
        if(next == start) {
            *offset = start;
            return true;
        }
        start = next;
    }
    return false;
}

int pvr_texture_heap_alloc(pvr_texture_heap_t *heap,
                           const pvr_txr_surface_t *layout, bool fixed,
                           pvr_texture_handle_t *handle) {
    if(!heap || !heap->slots || !layout || !handle ||
       !layout->byte_size || layout->byte_size > SIZE_MAX - 31)
        return fail(EINVAL);
    if(heap->serial == UINT64_MAX)
        return fail(EOVERFLOW);
    size_t i = 0, offset;
    while(i < heap->count && heap->slots[i].generation)
        ++i;
    size_t span = (layout->byte_size + 31u) & ~(size_t)31;
    if(i == heap->count || !first_fit(heap, heap->reservation.capacity, span, &offset))
        return fail(ENOSPC);
    pvr_texture_heap_slot_t slot = { .surface = *layout, .offset = offset,
                                     .span = span, .fixed = fixed };
    if(pvr_txr_surface_bind_reservation(&slot.surface, &heap->reservation, offset) < 0)
        return -1;
    slot.generation = ++heap->serial;
    heap->slots[i] = slot;
    *handle = (pvr_texture_handle_t){ heap, i, slot.generation };
    return 0;
}

int pvr_texture_heap_free(pvr_texture_heap_t *heap, pvr_texture_handle_t handle) {
    pvr_texture_heap_slot_t *s = lookup(heap, handle);
    if(!s)
        return -1;
    if(s->pinned || s->upload)
        return fail(EBUSY);
    *s = (pvr_texture_heap_slot_t){0};
    return 0;
}

int pvr_texture_heap_upload(pvr_texture_heap_t *heap, pvr_texture_handle_t handle,
                            const void *source, size_t bytes, bool async_dma) {
    pvr_texture_heap_slot_t *s = lookup(heap, handle);
    if(!s)
        return -1;
    if(s->pinned || s->upload)
        return fail(EBUSY);
    if(async_dma) {
        if(pvr_txr_surface_upload_async(&s->surface, source, bytes, &s->upload) < 0)
            return -1;
        s->ready = false;
        return 0;
    }
    if(pvr_txr_surface_upload(&s->surface, source, bytes, PVR_TXR_TRANSFER_CPU) < 0)
        return -1;
    s->ready = true;
    return 0;
}

int pvr_texture_heap_pin(pvr_texture_heap_t *heap, pvr_texture_handle_t handle,
                         const pvr_txr_surface_t **view) {
    pvr_texture_heap_slot_t *s = lookup(heap, handle);
    if(!s)
        return -1;
    if(!view)
        return fail(EINVAL);
    if(s->pinned || s->upload || !s->ready)
        return fail(EBUSY);
    s->pinned = true;
    *view = &s->surface;
    return 0;
}

int pvr_texture_heap_track(pvr_texture_heap_t *heap, pvr_texture_handle_t handle,
                           const pvr_render_ticket_t *ticket) {
    pvr_texture_heap_slot_t *s = lookup(heap, handle);
    if(!s)
        return -1;
    if(s->reading)
        return fail(EBUSY);
    if(!ticket || !ticket->id || !s->pinned || s->ticket.id)
        return fail(EINVAL);
    s->ticket = *ticket;
    return 0;
}

int pvr_texture_heap_discard(pvr_texture_heap_t *heap, pvr_texture_handle_t handle) {
    pvr_texture_heap_slot_t *s = lookup(heap, handle);
    if(!s)
        return -1;
    if(!s->pinned || s->ticket.id || s->reading)
        return fail(EBUSY);
    s->pinned = false;
    return 0;
}

int pvr_texture_heap_retire(pvr_texture_heap_t *heap, pvr_texture_handle_t handle) {
    pvr_texture_heap_slot_t *s = lookup(heap, handle);
    if(!s)
        return -1;
    if(s->upload) {
        pvr_txr_request_status_t status;
        if(pvr_txr_request_get_status(s->upload, &status) < 0)
            return -1;
        if(status.state == PVR_TXR_REQUEST_DMA || status.state == PVR_TXR_REQUEST_CONVERTING)
            return fail(EAGAIN);
        if(pvr_txr_request_destroy(s->upload) < 0)
            return -1;
        s->upload = NULL;
        s->ready = status.state == PVR_TXR_REQUEST_COMPLETE && !status.result;
        return s->ready ? 0 : fail(status.result ? status.result : EIO);
    }
    if(!s->ticket.id)
        return fail(EINVAL);
    pvr_render_stage_t stage;
    if(pvr_render_ticket_get_stage(&s->ticket, &stage) < 0)
        return -1;
    if(stage < PVR_RENDER_STAGE_COMPLETE)
        return fail(EAGAIN);
    s->pinned = false;
    s->ticket = (pvr_render_ticket_t){0};
    return 0;
}

/* Uncached 64-bit aperture, naturally aligned SH-4 word accesses. A read
   from each destination verifies it after all stores. This path never owns
   the DMA engine and cannot leave a transfer in flight on an error. */
static void copy_words(volatile uint32_t *dst, const volatile uint32_t *src,
                         size_t span) {
    size_t words = span / sizeof(*dst);
    for(size_t i = 0; i < words; ++i)
        dst[i] = src[i];
}

static int compact_step(pvr_texture_heap_t *heap, pvr_texture_move_t *move,
                        void (*copy)(volatile uint32_t *, const volatile uint32_t *, size_t)) {
    if(!heap || !heap->slots || !move)
        return fail(EINVAL);
    for(size_t i = 0; i < heap->count; ++i) {
        pvr_texture_heap_slot_t *s = &heap->slots[i];
        size_t offset;
        if(!s->ready || s->fixed || s->pinned || s->upload ||
           !first_fit(heap, s->offset, s->span, &offset))
            continue;
        if(heap->serial == UINT64_MAX)
            return fail(EOVERFLOW);
        pvr_txr_surface_t dest = s->surface;
        dest.vram = NULL;
        dest.capacity = 0;
        if(pvr_txr_surface_bind_reservation(&dest, &heap->reservation, offset) < 0)
            return -1;
        volatile uint32_t *dst = dest.vram;
        const volatile uint32_t *src = s->surface.vram;
        size_t copy_bytes = (s->surface.byte_size + 3u) & ~(size_t)3;
        copy(dst, src, copy_bytes);
        for(size_t word = 0; word < copy_bytes / sizeof(*dst); ++word)
            if(dst[word] != src[word])
                return fail(EIO);
        move->before = (pvr_texture_handle_t){heap, i, s->generation};
        s->surface = dest;
        s->offset = offset;
        s->generation = ++heap->serial;
        move->after = (pvr_texture_handle_t){heap, i, s->generation};
        return 1;
    }
    return 0;
}

int pvr_texture_heap_compact_step(pvr_texture_heap_t *heap, pvr_texture_move_t *move) {
    return compact_step(heap, move, copy_words);
}
