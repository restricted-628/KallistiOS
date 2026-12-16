/* KallistiOS ##version##
   Copyright (C) 2026 Joseph Black
   Device boundary for the real readback owner, heap and surface layout. */
#define PVR_RAM_BASE_64_P0 0x04000000u
#define HW_MEMSIZE 0x01000000u
#define MEM_AREA_CACHE_MASK ((uintptr_t)0x1fffffffu)
#define MEM_AREA_P1_BASE 0x80000000u
#define KOS_PLATFORM_IS_NAOMI 0
#define ASIC_IRQ_DEFAULT 0
#define ASIC_ACK_A 0xa05f6900u
#define ASIC_ACK_C 0xa05f6908u
#define RB_REG(addr) regs[((addr) - ASIC_ACK_A) / 4]

typedef unsigned irq_mask_t;
typedef unsigned asic_evt_claim_t;
typedef unsigned semaphore_t;
static uint32_t regs[2048];
static struct pipeline { bool dma_chain_active; } multi;
static struct {
    bool valid, readback_busy, scene_active, ta_busy, render_busy;
    unsigned strip_lines;
    int w, view_target;
    uint32_t texture_base, scanout_lines;
    bool render_completed;
    uint64_t displayed_render_id;
    struct { uint32_t frame; } frame_buffers[2];
    semaphore_t dma_lock;
    struct pipeline *multipass;
} pvr_state = { .valid = true, .dma_lock = 1 };
static bool in_irq, ch2, borrowed;
static unsigned cache_ops, held, deny;
static void (*event_fn)(uint32_t, void *);
static int irq_inside_int(void) { return in_irq; }
static irq_mask_t irq_disable(void) { return 0; }
static void irq_restore(irq_mask_t sr) { (void)sr; }
#define irq_disable_scoped() ((void)0)
static int sem_trywait(semaphore_t *s) { if(!*s) return -1; --*s; return 0; }
static void sem_signal(semaphore_t *s) { ++*s; }
static bool pvr_dma_ch2_idle(void) { return !ch2; }
static bool pvr_flush_borrowed(void) { return borrowed; }
static void pvr_status_advance(void) {}
static int asic_evt_claim(uint16_t e, uint8_t level, void (*fn)(uint32_t, void *),
                          void *arg, asic_evt_claim_t *out) {
    assert(!level && !arg);
    if(e == deny)
        return fail(EBUSY);
    *out = e;
    event_fn = fn;
    ++held;
    return 0;
}
static int asic_evt_release(asic_evt_claim_t token) {
    assert(token && held);
    --held;
    return 0;
}
static void dcache_inval_range(uintptr_t base, size_t bytes) {
    assert(pvr_state.readback_busy && base == 0x8c100000 && bytes && !(bytes & 31));
    ++cache_ops;
}
enum { PM_RGB555, PM_RGB565 };
static struct { int pm, height; } display = { PM_RGB565, 80 }, *vid_mode = &display;
static _Alignas(32) uint32_t framebuffer[8192], staging[4096];
#define PVR_RAM_BASE ((uintptr_t)framebuffer)
#define RB_STAGING(ptr) staging
static unsigned bursts, drained, fail_burst;
static uint32_t *sq_lock(void *dst) {
    assert(pvr_state.readback_busy && !held && bursts == drained);
    if(bursts + 1 == fail_burst) {
        errno = EBUSY;
        return NULL;
    }
    ++bursts;
    return dst;
}
static void sq_fast_cpy(void *dst, const void *src, size_t lines) {
    assert(!((uintptr_t)dst & 31u) && !((uintptr_t)src & 31u));
    memcpy(dst, src, lines * 32);
}
static void sq_wait(void) { ++drained; }
static void sq_unlock(void) { assert(drained == bursts); }
#include "pvr_readback.c"

static void check_capture(void) {
    pvr_txr_surface_t surface;
    void *scratch = (void *)0x8c100000;
    assert(!pvr_txr_surface_init(&surface, 64, 128, PVR_TXR_SURFACE_RGB565,
                                 PVR_TXR_SURFACE_STRIDE, false));
    surface.vram = host_vram + 8192;
    surface.capacity = surface.byte_size;
    pvr_state.w = 64;
    pvr_state.view_target = 1;
    pvr_state.frame_buffers[1].frame = 16384;
    pvr_state.texture_base = 8192;
    for(unsigned i = 0; i < 8192; ++i)
        framebuffer[i] = 13u * i;
    memset(surface.vram, 0xaa, surface.byte_size);
    assert(pvr_framebuffer_capture(&surface, scratch, 8192, PVR_FRAMEBUFFER_BANDED) < 0 &&
           errno == EAGAIN);
    pvr_state.displayed_render_id = 1;
    pvr_state.render_completed = true;
    assert(pvr_framebuffer_capture(&surface, scratch, 8192, PVR_FRAMEBUFFER_BANDED) < 0 &&
           errno == EBUSY);
    pvr_state.render_completed = false;
    pvr_state.ta_busy = true;
    assert(pvr_framebuffer_capture(&surface, scratch, 8192, PVR_FRAMEBUFFER_BANDED) < 0 &&
           errno == EBUSY);
    pvr_state.ta_busy = false;
    assert(pvr_framebuffer_capture(&surface, scratch, 8192, PVR_FRAMEBUFFER_STAGED) < 0 &&
           errno == ENOSPC);
    assert(!bursts && !pvr_state.readback_busy);
    fail_burst = 2;
    assert(pvr_framebuffer_capture(&surface, scratch, 8192, PVR_FRAMEBUFFER_BANDED) < 0 &&
           errno == EBUSY && !pvr_state.readback_busy);
    fail_burst = 0;
    assert(!pvr_framebuffer_capture(&surface, scratch, 8192, PVR_FRAMEBUFFER_BANDED));
    assert(bursts == 3 && !memcmp(surface.vram, framebuffer + 4096, 10240));
    assert(((uint8_t *)surface.vram)[10240] == 0xaa);
    pvr_state.view_target = 0;
    assert(!pvr_framebuffer_capture(&surface, scratch, 10240, PVR_FRAMEBUFFER_STAGED));
    assert(bursts == 4 && !memcmp(surface.vram, framebuffer, 10240));
    assert(!held && !pvr_state.readback_busy && pvr_state.dma_lock);
}

static void check_readback(void) {
    check_capture();
    pvr_texture_heap_t heap = {0};
    pvr_texture_heap_slot_t slots[3];
    pvr_texture_handle_t gap, h, other;
    pvr_texture_move_t move;
    pvr_txr_surface_t layout;
    pvr_readback_id_t id = 0, stale;
    void *dst = (void *)0x8c100000;
    assert(!pvr_txr_surface_init_vq(&layout, 64, 64, PVR_TXR_SURFACE_RGB565, 16, false));
    size_t n = layout.byte_size;
    assert(!pvr_texture_heap_open(&heap, 32768, slots, 3));
    assert(!pvr_texture_heap_alloc(&heap, &layout, false, &gap));
    assert(!pvr_texture_heap_alloc(&heap, &layout, false, &h));
    assert(!pvr_texture_heap_upload(&heap, h, input, n, false));
    assert(!pvr_texture_heap_alloc(&heap, &layout, false, &other));
    assert(!pvr_texture_heap_upload(&heap, other, input, n, false));
    assert(!pvr_texture_heap_free(&heap, gap));
    pvr_texture_heap_slot_t *s = slots + h.slot;
    pvr_txr_surface_t rtt;
    assert(!pvr_txr_surface_init(&rtt, 64, 64, PVR_TXR_SURFACE_RGB565,
                                 PVR_TXR_SURFACE_LINEAR, false));
    rtt.vram = host_vram + 65536;
    rtt.capacity = rtt.byte_size;
    pvr_render_ticket_t writer = {.id = 31, .target = rtt.vram, .to_texture = 1,
                                  .width = 64, .height = 64, .stride = 64};
    visible_ticket = 31;
    stage = PVR_RENDER_STAGE_RENDERING;
    assert(pvr_readback_begin(&rtt, &writer, dst, rtt.byte_size, &id) < 0 && errno == EAGAIN);
    stage = PVR_RENDER_STAGE_COMPLETE;
    writer.stride = 32;
    assert(pvr_readback_begin(&rtt, &writer, dst, rtt.byte_size, &id) < 0 && errno == EINVAL);
    writer.stride = 64;
    writer.target = NULL;
    assert(pvr_readback_begin(&rtt, &writer, dst, rtt.byte_size, &id) < 0 && errno == EINVAL);
    writer.target = rtt.vram;
    assert(pvr_readback_begin(&rtt, &writer, dst, rtt.byte_size, dst) < 0 && errno == EINVAL);
    assert(pvr_readback_begin(&s->surface, NULL, (void *)0x8c100001, n, &id) < 0);
    assert(pvr_readback_begin(&s->surface, NULL, (void *)0x8cffffe0, n, &id) < 0);
    assert(pvr_readback_begin(&s->surface, NULL, (void *)0xac100000, n, &id) < 0);
    assert(pvr_readback_begin(&s->surface, NULL, dst, n - 32, &id) < 0);

    pvr_state.strip_lines = 64;
    assert(pvr_texture_heap_readback_begin(&heap, h, dst, n, &id) < 0 && errno == ENOTSUP);
    assert(!held && !s->pinned && !pvr_state.readback_busy);
    pvr_state.strip_lines = 0;
    pvr_state.multipass = &multi;
    bool *gates[] = { &in_irq, &ch2, &borrowed, &multi.dma_chain_active,
                      &pvr_state.scene_active, &pvr_state.ta_busy, &pvr_state.render_busy };
    for(size_t i = 0; i < sizeof(gates) / sizeof(*gates); ++i) {
        *gates[i] = true;
        assert(pvr_texture_heap_readback_begin(&heap, h, dst, n, &id) < 0);
        assert(!s->pinned);
        *gates[i] = false;
    }
    pvr_state.dma_lock = 0;
    assert(pvr_texture_heap_readback_begin(&heap, h, dst, n, &id) < 0);
    pvr_state.dma_lock = 1;
    for(unsigned i = 0; i < 3; ++i) {
        deny = events[i];
        assert(pvr_texture_heap_readback_begin(&heap, h, dst, n, &id) < 0);
        assert(!held && !s->pinned && !pvr_state.readback_busy);
    }
    deny = 0;
    RB_REG(PDTNRM) = 1;
    assert(pvr_texture_heap_readback_begin(&heap, h, dst, n, &id) < 0);
    RB_REG(PDTNRM) = 0;
    RB_REG(PDEN) = 1;
    assert(pvr_texture_heap_readback_begin(&heap, h, dst, n, &id) < 0);
    RB_REG(PDEN) = 0;
    assert(!id && !cache_ops && !RB_REG(PDST));

    assert(!pvr_texture_heap_readback_begin(&heap, h, dst, n, &id));
    assert(id && held == 3 && cache_ops == 1 && s->reading);
    assert(RB_REG(PDSTAP) == 0x04000000u + ((uintptr_t)s->surface.vram - PVR_RAM_INT_BASE));
    assert(RB_REG(PDSTAR) == 0x0c100000 && RB_REG(PDLEN) == n);
    assert(RB_REG(PDAPRO) == 0x6702404fu);
    assert(RB_REG(PDDIR) == 1 && RB_REG(PDST) && RB_REG(PDEN) && !RB_REG(PDTSEL));
    assert(pvr_readback_begin(&rtt, &writer, dst, rtt.byte_size, &stale) < 0 && errno == EBUSY);
    assert(pvr_texture_heap_track(&heap, h, &writer) < 0);
    assert(pvr_texture_heap_discard(&heap, h) < 0);
    assert(pvr_texture_heap_free(&heap, h) < 0);
    /* The earlier hole fits either texture. Skip the DMA source, move
       its neighbour and leave the source available only to Holly. */
    void *storage = s->surface.vram;
    assert(pvr_texture_heap_compact_step(&heap, &move) == 1);
    assert(move.before.generation == other.generation);
    assert(slots[move.after.slot].offset == 0);
    assert(!memcmp(slots[move.after.slot].surface.vram, input, n));
    assert(pvr_texture_heap_free(&heap, other) < 0 && errno == ESTALE);
    assert(!pvr_texture_heap_free(&heap, move.after));
    assert(!pvr_readback_poll(id) && s->reading && s->pinned && RB_REG(PDST));
    assert(s->surface.vram == storage && s->generation == h.generation);
    assert(!pvr_texture_heap_compact_step(&heap, &move));
    RB_REG(PDST) = 0;
    assert(!pvr_readback_poll(id) && held == 3 && s->pinned);
    event_fn(PD_END, NULL);
    assert(pvr_readback_poll(id) == 1 && cache_ops == 2 && !held && !s->pinned);
    stale = id;
    assert(!pvr_readback_begin(&rtt, &writer, dst, rtt.byte_size, &id));
    assert(pvr_readback_poll(stale) < 0 && errno == ESTALE);
    event_fn(PD_END, NULL);
    assert(!pvr_readback_poll(id) && RB_REG(PDEN));
    RB_REG(PDST) = 0;
    assert(pvr_readback_poll(id) == 1);
    assert(!pvr_texture_heap_readback_begin(&heap, h, dst, n, &id));
    event_fn(PD_OVER, NULL);
    assert(!pvr_readback_poll(id) && s->pinned && RB_REG(PDEN));
    assert(pvr_readback_stop_admission() < 0 && errno == EBUSY);
    event_fn(PD_END, NULL);
    RB_REG(PDST) = 0;
    assert(pvr_readback_poll(id) < 0 && errno == EIO);
    assert(!held && !s->pinned && !s->reading && !RB_REG(PDEN) && cache_ops == 6);
    assert(!pvr_readback_stop_admission());
    assert(pvr_texture_heap_readback_begin(&heap, h, dst, n, &id) < 0 && errno == ENODEV);
    assert(pvr_texture_heap_compact_step(&heap, &move) == 1);
    assert(!pvr_texture_heap_free(&heap, move.after));
    assert(!pvr_texture_heap_close(&heap));
    puts("PASS Holly readback admission, VQ storage, tickets, IRQ/idle, pin and shutdown");
}
