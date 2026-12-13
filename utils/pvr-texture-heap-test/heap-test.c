/* Exercise the production owner, reservation and layout code with device
   completions driven by the test. The injected copy corrupts the destination
   before the production verification and publication steps. */
#include <assert.h>
#include <stdio.h>
#include "pvr_texture_heap.c"

_Alignas(32) unsigned char host_vram[PVR_RAM_SIZE];
static unsigned char input[32768];
static pvr_render_stage_t stage;
static uint64_t visible_ticket;
static struct pvr_txr_request { int active; } request;
static pvr_txr_request_state_t dma;
static bool allocated, destroy_busy;

pvr_ptr_t pvr_mem_malloc(size_t bytes) {
    assert(!allocated && bytes <= sizeof(host_vram) - 8192);
    allocated = true;
    return host_vram + 8192;
}
void pvr_mem_free(pvr_ptr_t p) {
    assert(allocated && p == host_vram + 8192);
    allocated = false;
}
int pvr_txr_surface_upload(const pvr_txr_surface_t *s, const void *src,
                           size_t bytes, pvr_txr_transfer_t mode) {
    assert(mode == PVR_TXR_TRANSFER_CPU);
    if(!src || bytes != s->byte_size)
        return fail(EINVAL);
    memcpy(s->vram, src, bytes);
    return 0;
}
int pvr_txr_surface_upload_async(const pvr_txr_surface_t *s, const void *src,
                                 size_t bytes, pvr_txr_request_t **out) {
    assert(!request.active && bytes == s->byte_size && src);
    request.active = 1;
    dma = PVR_TXR_REQUEST_DMA;
    *out = &request;
    return 0;
}
int pvr_txr_request_get_status(const pvr_txr_request_t *r, pvr_txr_request_status_t *out) {
    assert(r == &request && r->active);
    *out = (pvr_txr_request_status_t){ .state = dma, .result = dma == PVR_TXR_REQUEST_FAILED ? EIO : 0 };
    return 0;
}
int pvr_txr_request_destroy(pvr_txr_request_t *r) {
    assert(r == &request && r->active && dma != PVR_TXR_REQUEST_DMA);
    if(destroy_busy)
        return fail(EBUSY);
    r->active = 0;
    return 0;
}
int pvr_render_ticket_get_stage(const pvr_render_ticket_t *ticket, pvr_render_stage_t *out) {
    if(ticket->id != visible_ticket)
        return fail(ENOENT);
    *out = stage;
    return 0;
}
static void corrupt_copy(volatile uint32_t *dst, const volatile uint32_t *src, size_t span) {
    copy_words(dst, src, span);
    dst[span / 4 - 1] ^= 1;
}

static void check_vq(unsigned entries) {
    pvr_texture_heap_t heap = {0};
    pvr_texture_heap_slot_t slots[3];
    pvr_texture_handle_t gap, h, fixed;
    pvr_texture_move_t m = {0};
    pvr_txr_surface_t layout;
    const pvr_txr_surface_t *view;
    pvr_ptr_t old_base, new_base;
    assert(pvr_txr_surface_init_vq(&layout, 64, 64, PVR_TXR_SURFACE_RGB565, entries, false) == 0);
    assert(pvr_texture_heap_open(&heap, 32768, slots, 3) == 0);
    assert(pvr_texture_heap_alloc(&heap, &layout, false, &gap) == 0);
    assert(pvr_texture_heap_alloc(&heap, &layout, false, &h) == 0);
    assert(pvr_texture_heap_alloc(&heap, &layout, true, &fixed) == 0);
    assert(pvr_texture_heap_upload(&heap, fixed, input, layout.byte_size, false) == 0);
    assert(pvr_texture_heap_pin(&heap, fixed, &view) == 0);
    void *fixed_base = view->vram;
    assert(pvr_texture_heap_discard(&heap, fixed) == 0);
    assert(pvr_texture_heap_upload(&heap, h, input, layout.byte_size, false) == 0);
    assert(pvr_texture_heap_pin(&heap, h, &view) == 0);
    void *old_storage = view->vram;
    assert(pvr_txr_surface_get_texture_address(view, &old_base) == 0);
    assert((uintptr_t)old_storage - (uintptr_t)old_base == (256u - entries) * 8);
    assert(pvr_texture_heap_free(&heap, gap) == 0);
    assert(pvr_texture_heap_compact_step(&heap, &m) == 0);
    pvr_render_ticket_t ticket = {.id = 19};
    assert(pvr_texture_heap_track(&heap, h, &ticket) == 0);
    assert(pvr_texture_heap_discard(&heap, h) < 0);
    visible_ticket = 20;
    assert(pvr_texture_heap_retire(&heap, h) < 0 && errno == ENOENT);
    assert(pvr_texture_heap_free(&heap, h) < 0 && errno == EBUSY);
    visible_ticket = 19;
    stage = PVR_RENDER_STAGE_RENDERING;
    assert(pvr_texture_heap_retire(&heap, h) < 0 && errno == EAGAIN);
    assert(pvr_texture_heap_compact_step(&heap, &m) == 0);
    stage = PVR_RENDER_STAGE_COMPLETE;
    assert(pvr_texture_heap_retire(&heap, h) == 0);
    assert(pvr_texture_heap_upload(&heap, h, input, layout.byte_size, true) == 0);
    assert(pvr_texture_heap_retire(&heap, h) < 0 && errno == EAGAIN);
    assert(pvr_texture_heap_compact_step(&heap, &m) == 0);
    dma = PVR_TXR_REQUEST_FAILED;
    assert(pvr_texture_heap_retire(&heap, h) < 0 && errno == EIO);
    assert(pvr_texture_heap_pin(&heap, h, &view) < 0);
    assert(pvr_texture_heap_upload(&heap, h, input, layout.byte_size, false) == 0);
    assert(pvr_texture_heap_upload(&heap, h, input, layout.byte_size, true) == 0);
    dma = PVR_TXR_REQUEST_COMPLETE;
    destroy_busy = true;
    assert(pvr_texture_heap_retire(&heap, h) < 0 && errno == EBUSY);
    assert(pvr_texture_heap_compact_step(&heap, &m) == 0);
    destroy_busy = false;
    assert(pvr_texture_heap_retire(&heap, h) == 0);
    assert(compact_step(&heap, &m, corrupt_copy) < 0 && errno == EIO);
    assert(pvr_texture_heap_pin(&heap, h, &view) == 0 && view->vram == old_storage);
    assert(!memcmp(view->vram, input, layout.byte_size));
    assert(!m.after.generation && pvr_texture_heap_discard(&heap, h) == 0);
    assert(pvr_texture_heap_compact_step(&heap, &m) == 1);
    assert(m.before.generation == h.generation && m.after.generation != h.generation);
    assert(pvr_texture_heap_pin(&heap, h, &view) < 0 && errno == ESTALE);
    assert(pvr_texture_heap_pin(&heap, m.after, &view) == 0);
    assert(pvr_txr_surface_get_texture_address(view, &new_base) == 0);
    assert(new_base != old_base && (uintptr_t)view->vram - (uintptr_t)new_base == (256u - entries) * 8);
    assert(!memcmp(view->vram, input, layout.byte_size));
    assert(pvr_texture_heap_discard(&heap, m.after) == 0);
    assert(pvr_texture_heap_free(&heap, m.after) == 0);
    assert(pvr_texture_heap_compact_step(&heap, &m) == 0);
    assert(pvr_texture_heap_close(&heap) < 0 && errno == EBUSY);
    assert(pvr_texture_heap_pin(&heap, fixed, &view) == 0);
    assert(view->vram == fixed_base && !memcmp(view->vram, input, layout.byte_size));
    assert(pvr_texture_heap_discard(&heap, fixed) == 0);
    assert(pvr_texture_heap_free(&heap, fixed) == 0);
    assert(pvr_texture_heap_close(&heap) == 0);
}

static void fragmented(void) {
    pvr_texture_heap_t heap = {0};
    pvr_texture_heap_slot_t slots[33];
    pvr_texture_handle_t h[32], large;
    pvr_texture_move_t m;
    pvr_txr_surface_t small, big;
    assert(pvr_txr_surface_init(&small, 64, 64, PVR_TXR_SURFACE_RGB565, PVR_TXR_SURFACE_TWIDDLED, false) == 0);
    assert(pvr_txr_surface_init(&big, 128, 64, PVR_TXR_SURFACE_RGB565, PVR_TXR_SURFACE_TWIDDLED, false) == 0);
    assert(pvr_texture_heap_open(&heap, 256 * 1024, slots, 33) == 0);
    for(unsigned i = 0; i < 32; ++i) {
        memset(input, i + 1, small.byte_size);
        assert(pvr_texture_heap_alloc(&heap, &small, false, &h[i]) == 0);
        assert(pvr_texture_heap_upload(&heap, h[i], input, small.byte_size, false) == 0);
    }
    for(unsigned i = 0; i < 32; i += 2)
        assert(pvr_texture_heap_free(&heap, h[i]) == 0);
    assert(pvr_texture_heap_alloc(&heap, &big, false, &large) < 0 && errno == ENOSPC);
    int moved, count = 0;
    while((moved = pvr_texture_heap_compact_step(&heap, &m)) == 1) {
        h[m.before.slot] = m.after;
        ++count;
    }
    assert(moved == 0 && count);
    assert(pvr_texture_heap_alloc(&heap, &big, false, &large) == 0);
    assert(pvr_texture_heap_free(&heap, large) == 0);
    for(unsigned i = 1; i < 32; i += 2) {
        const pvr_txr_surface_t *view;
        assert(pvr_texture_heap_pin(&heap, h[i], &view) == 0);
        memset(input, i + 1, small.byte_size);
        assert(!memcmp(view->vram, input, small.byte_size));
        assert(pvr_texture_heap_discard(&heap, h[i]) == 0);
        assert(pvr_texture_heap_free(&heap, h[i]) == 0);
    }
    assert(pvr_texture_heap_close(&heap) == 0);
    printf("256 KiB: 16 KiB denied then admitted, %d moves, 16 retained payloads match\n", count);
}

#include "readback-test.h"
#ifdef TEST_SH4DER_TRANSFER
#include "../sh4der-glow-test/transfer-test.h"
#endif

int main(void) {
    for(size_t i = 0; i < sizeof(input); ++i)
        input[i] = (unsigned char)(i * 17 + i / 57);
    check_vq(256);
    check_vq(16);
    fragmented();
#ifdef TEST_SH4DER_TRANSFER
    check_transfers();
    cache_ops = 0;
#endif
    check_readback();
    puts("PASS full/compact VQ, copy failure, stale handle, fixed, render and upload custody");
}
