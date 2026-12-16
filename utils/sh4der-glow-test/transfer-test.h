/* KallistiOS ##version##
   Copyright (C) 2026 Joseph Black.
   Run with the heap suite's real allocator and controlled PVR boundaries. */
#include <sh4der_kos_transfer.h>

static pvr_pipeline_status_t pipe_status;
int pvr_get_pipeline_status(pvr_pipeline_status_t *p) {
    *p = pipe_status;
    p->dma_busy |= pvr_state.readback_busy;
    return 0;
}

static void check_transfers(void) {
    pvr_texture_heap_t heap = {0};
    pvr_texture_heap_slot_t slots[3];
    pvr_texture_handle_t hole, a, b;
    pvr_texture_move_t move;
    pvr_txr_surface_t layout;
    void *dst = (void *)0x8c100000;
    static alignas(32) unsigned char src[8192];
    assert(!pvr_txr_surface_init_vq(&layout, 64, 64, PVR_TXR_SURFACE_RGB565, 16, false));
    size_t n = layout.byte_size;
    assert(!pvr_texture_heap_open(&heap, 32768, slots, 3));
    assert(!pvr_texture_heap_alloc(&heap, &layout, false, &hole));
    assert(!pvr_texture_heap_alloc(&heap, &layout, false, &a));
    assert(!pvr_texture_heap_alloc(&heap, &layout, false, &b));
    assert(!pvr_texture_heap_upload(&heap, a, input, n, false));
    assert(!pvr_texture_heap_upload(&heap, b, input, n, false));
    assert(!pvr_texture_heap_free(&heap, hole));
    sh4der_kos_batch_t q = {0};
    sh4der_kos_transfer_t jobs[] = {
        {.kind=SH4DER_KOS_HEAP_READ, .heap=&heap, .handle=a, .dst=dst, .bytes=n},
        {.kind=SH4DER_KOS_HEAP_UPLOAD, .heap=&heap, .handle=b, .src=src, .bytes=n},
        {.kind=SH4DER_KOS_HEAP_READ, .heap=&heap, .handle=b, .dst=dst, .bytes=n}
    };
    assert(!sh4der_kos_batch_begin(&q, jobs, 3));
    assert(sh4der_kos_batch_begin(&q, jobs, 3) < 0 && errno == EBUSY);
    bool *gates[] = {&pipe_status.scene_active, &pipe_status.ta_busy,
                     &pipe_status.render_busy, &pipe_status.dma_busy, &borrowed,
                     &multi.dma_chain_active};
    pvr_state.multipass = &multi;
    for(size_t i = 0; i < sizeof(gates) / sizeof(*gates); ++i) {
        *gates[i] = true;
        assert(!sh4der_kos_batch_poll(&q) && !q.read && !held);
        *gates[i] = false;
    }
    pipe_status.queued_render_id = 17;
    assert(!sh4der_kos_batch_poll(&q) && !held);
    pipe_status.completed_render_id = 17;
    assert(sh4der_kos_batch_resume(&q) < 0 && errno == EINVAL);
    assert(!sh4der_kos_batch_budget(&q, n - 1));
    assert(!sh4der_kos_batch_poll(&q) && sh4der_kos_batch_idle(&q));
    assert(!sh4der_kos_batch_budget(&q, n));
    assert(!sh4der_kos_batch_poll(&q) && q.read && held == 3);
    assert(!q.remaining && !sh4der_kos_batch_idle(&q));
    assert(!sh4der_kos_batch_pause(&q) && !sh4der_kos_batch_pause(&q));
    assert(sh4der_kos_batch_compact(&q, &heap, &move) == 1);
    assert(move.before.generation == b.generation);
    assert(jobs[1].handle.generation == move.after.generation);
    assert(jobs[2].handle.generation == move.after.generation);
    assert(pvr_texture_heap_free(&heap, a) < 0 && errno == EBUSY);
    event_fn(PD_END, NULL);
    assert(!sh4der_kos_batch_poll(&q) && q.read);
    RB_REG(PDST) = 0;
    assert(!sh4der_kos_batch_poll(&q) && q.completed == 1 && !held);
    assert(sh4der_kos_batch_idle(&q));
    assert(!sh4der_kos_batch_resume(&q));
    assert(!sh4der_kos_batch_budget(&q, SIZE_MAX));
    assert(!sh4der_kos_batch_poll(&q) && !q.heap_upload);
    assert(!sh4der_kos_batch_resume(&q));
    assert(!sh4der_kos_batch_poll(&q) && q.heap_upload);
    assert(sh4der_kos_batch_compact(&q, &heap, &move) < 0 && errno == EBUSY);
    assert(!sh4der_kos_batch_poll(&q) && q.heap_upload);
    dma = PVR_TXR_REQUEST_COMPLETE;
    destroy_busy = true;
    assert(!sh4der_kos_batch_poll(&q) && q.heap_upload);
    destroy_busy = false;
    assert(!sh4der_kos_batch_poll(&q) && q.completed == 2);
    assert(!sh4der_kos_batch_poll(&q) && q.read);
    assert(sh4der_kos_batch_cancel(&q) == 0 && slots[b.slot].reading);
    RB_REG(PDST) = 0;
    assert(!sh4der_kos_batch_poll(&q) && slots[b.slot].reading);
    event_fn(PD_END, NULL);
    assert(sh4der_kos_batch_poll(&q) < 0 && errno == ECANCELED && !q.jobs);
    assert(!pvr_texture_heap_free(&heap, move.after));
    assert(!pvr_texture_heap_free(&heap, a));
    assert(!pvr_texture_heap_close(&heap));

    pvr_txr_surface_t big, small;
    assert(!pvr_txr_surface_init(&big, 128, 64, PVR_TXR_SURFACE_RGB565, PVR_TXR_SURFACE_LINEAR, false));
    assert(!pvr_txr_surface_init(&small, 32, 16, PVR_TXR_SURFACE_RGB565, PVR_TXR_SURFACE_LINEAR, false));
    big.vram = host_vram + 65536;
    big.capacity = big.byte_size;
    small.vram = host_vram + 98304;
    small.capacity = small.byte_size;
    static sh4der_kos_glow_stage_t maps;
    maps.source = (sh4der_kos_frame_id_t){3, 17};
    sh4der_kos_glow_binding_t glow = {.big=&big, .small=&small, .ready=true};
    sh4der_kos_transfer_t pair = {
        .kind=SH4DER_KOS_GLOW_PAIR, .glow=&glow, .maps=&maps, .ticket={.id=16}
    };
    visible_ticket = 16;
    stage = PVR_RENDER_STAGE_RENDERING;
    assert(!sh4der_kos_batch_begin(&q, &pair, 1));
    assert(!sh4der_kos_batch_poll(&q) && glow.ready && !request.active);
    stage = PVR_RENDER_STAGE_COMPLETE;
    for(unsigned pass = 0; pass < 2; ++pass) {
        assert(!sh4der_kos_batch_budget(&q, sizeof(maps.big)));
        assert(!sh4der_kos_batch_poll(&q) && !glow.ready && q.upload);
        dma = PVR_TXR_REQUEST_COMPLETE;
        assert(!sh4der_kos_batch_poll(&q) && !glow.ready && !q.upload);
        assert(!sh4der_kos_batch_poll(&q) && !glow.ready && !q.upload && !q.remaining);
        assert(!sh4der_kos_batch_budget(&q, sizeof(maps.small)));
        assert(!sh4der_kos_batch_poll(&q) && !glow.ready && q.upload);
        if(!pass) {
            dma = PVR_TXR_REQUEST_FAILED;
            assert(sh4der_kos_batch_poll(&q) < 0 && errno == EIO && !glow.ready && !q.jobs);
            assert(!sh4der_kos_batch_begin(&q, &pair, 1));
        }
    }
    dma = PVR_TXR_REQUEST_COMPLETE;
    assert(sh4der_kos_batch_poll(&q) == 1 && glow.ready && glow.source.render == 17);
    sh4der_kos_frame_binding_t frame = {
        .pixels=big.vram, .width=96, .height=64, .stride=128, .generation=42
    };
    sh4der_kos_frame_id_t snapshot = {1, 1};
    sh4der_kos_transfer_t capture = {
        .kind=SH4DER_KOS_CAPTURE, .surface=&big, .bytes=big.byte_size, .dst=dst,
        .ticket={.id=16, .target=big.vram, .width=96, .height=64, .stride=128, .to_texture=1},
        .frame=&frame, .snapshot=&snapshot
    };
    capture.ticket.width++;
    assert(sh4der_kos_batch_begin(&q, &capture, 1) < 0 && !q.jobs);
    capture.ticket.width--;
    assert(!sh4der_kos_batch_begin(&q, &capture, 1));
    assert(!sh4der_kos_batch_poll(&q) && !snapshot.render);
    in_irq = true;
    assert(sh4der_kos_batch_poll(&q) < 0 && errno == EPERM && q.jobs && held);
    in_irq = false;
    event_fn(PD_END, NULL);
    RB_REG(PDST) = 0;
    assert(sh4der_kos_batch_poll(&q) == 1 && snapshot.render == 16 && snapshot.generation == 42);
    assert(!sh4der_kos_batch_begin(&q, &capture, 1));
    assert(sh4der_kos_batch_cancel(&q) < 0 && errno == ECANCELED && !held && !q.jobs);
    sh4der_kos_transfer_t roundtrip[] = {
        {.kind=SH4DER_KOS_UPLOAD, .surface=&small, .src=src, .bytes=small.byte_size},
        {.kind=SH4DER_KOS_READ, .surface=&small, .dst=dst, .bytes=small.byte_size}
    };
    assert(!sh4der_kos_batch_begin(&q, roundtrip, 2));
    assert(!sh4der_kos_batch_poll(&q) && q.upload);
    assert(!sh4der_kos_batch_cancel(&q) && q.jobs);
    dma = PVR_TXR_REQUEST_COMPLETE;
    assert(sh4der_kos_batch_poll(&q) < 0 && errno == ECANCELED && !q.jobs && !held);
    assert(!sh4der_kos_batch_begin(&q, roundtrip, 2));
    assert(!sh4der_kos_batch_poll(&q) && q.upload);
    dma = PVR_TXR_REQUEST_COMPLETE;
    assert(!sh4der_kos_batch_poll(&q) && !held && !q.upload && q.completed == 1);
    assert(!sh4der_kos_batch_poll(&q) && held && q.read);
    event_fn(PD_OVER, NULL);
    assert(!sh4der_kos_batch_poll(&q) && q.read);
    RB_REG(PDST) = 0;
    assert(sh4der_kos_batch_poll(&q) < 0 && errno == EIO && !q.jobs && !held);
    puts("PASS SH4DER transfers: TMMP, compaction, retirement, cancellation, paired glow, RTT identity");
}
