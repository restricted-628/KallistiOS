/* KallistiOS ##version##

   pvr_scene.c
   Copyright (C) 2002,2004 Megan Potter
   Copyright (C) 2024 Falco Girgis
   Copyright (C) 2026 Troy Davis
   Copyright (C) 2026 Joseph Black
   Copyright (C) 2026 Daniel Fairchild (mixed list-group sequencing)

 */

#include <assert.h>
#include <errno.h>
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <arch/irq.h>
#include <dc/dmac.h>
#include <kos/dbglog.h>
#include <kos/genwait.h>
#include <kos/regfield.h>
#include <kos/thread.h>
#include <kos/timer.h>
#include <dc/pvr.h>
#include <dc/video.h>
#include <dc/sq.h>
#include "pvr_internal.h"

/* FIXME: NDEBUG is a reserved C macro, we shouldn't use it like that... */
#ifdef NDEBUG
#  define PVR_DEBUG 0
#else
#  define PVR_DEBUG 1
#endif

static volatile pvr_dma_buffers_t *current_build_buffer(void);
static int finish_buffered_pass(void);
static int flush_buffered_pass_to_ta(size_t pass);
static int catch_up_to_build(void);
static int hybrid_error;
/* Earlier sealed groups have no public receipt. On a failed blocking drain
   their storage remains scene-owned until a checked shutdown can retire it. */
static bool sync_owned, sync_quarantined, sync_irq;
static uint32_t sync_detail;
static struct {
    uint64_t serial;
    bool borrowed, complete;
    uint32_t fault_sequence, detail;
} flush_slot;

static void flush_dma_complete(void *unused) {
    (void)unused;
    flush_slot.detail = pvr_dma_completion_detail();
    flush_slot.complete = true;
    genwait_wake_all(&flush_slot);
}

static void sync_dma_complete(void *unused) {
    (void)unused;
    sync_detail = pvr_dma_completion_detail();
    sync_irq = true;
}

bool pvr_flush_blocks_transfer(pvr_dma_callback_t callback) {
    return (flush_slot.borrowed && callback != flush_dma_complete) ||
           (sync_owned && callback != sync_dma_complete);
}

bool pvr_flush_borrowed(void) {
    if(sync_quarantined && sync_irq && pvr_dma_ready() && !dma_is_running(DMA_CHANNEL_2))
        sync_quarantined = sync_owned = false;
    return flush_slot.borrowed || sync_owned;
}

void pvr_flush_reset_scene(void) {
    hybrid_error = 0;
}

static int port_available(void) {
    if(flush_slot.borrowed || hybrid_error) {
        errno = flush_slot.borrowed ? EBUSY : hybrid_error;
        return -1;
    }
    return 0;
}

static bool flush_thread_context(void) {
    int sr = irq_disable();
    irq_restore(sr);
    return !irq_inside_int() && !(sr & 0x100000f0);
}

/* Caller holds the vertex DMA semaphore. A short transfer is not an excuse
   to overwrite memory the SH-4 is still reading. Capture THIS IRQ's result. */
static int flush_blocking_dma(void *base, size_t bytes) {
    uint32_t fault = pvr_state.fault_status.sequence;
    sync_owned = true;
    sync_irq = false;
    if(pvr_dma_load_ta(base, bytes, true, sync_dma_complete, NULL) < 0) {
        sync_owned = false;
        return -1;
    }
    if(!sync_irq || !pvr_dma_ready() || dma_is_running(DMA_CHANNEL_2)) {
        sync_quarantined = true;
        hybrid_error = errno = EIO;
        return -1;
    }
    sync_owned = false;
    if(sync_detail || fault != pvr_state.fault_status.sequence) {
        hybrid_error = errno = EIO;
        return -1;
    }
    return 0;
}

/*

   Scene rendering

   Please see ../../include/dc/pvr.h for more info on this API!

*/

static void set_next_full_pixel_clip(uint32_t width, uint32_t height) {
    pvr_state.next_pclip_left = 0;
    pvr_state.next_pclip_top = 0;
    pvr_state.next_pclip_right = width - 1u;
    pvr_state.next_pclip_bottom = height - 1u;
    pvr_state.next_pclip_x = (pvr_state.next_pclip_right << 16);
    pvr_state.next_pclip_y = (pvr_state.next_pclip_bottom << 16);
}

static void set_next_default_background(uint32_t width, uint32_t height) {
    pvr_state.next_background = (pvr_background_plane_t) {
        .depth = pvr_state.zclip,
        .vertices = {
            { 0.0f, (float)height, FLT_EPSILON, pvr_state.bg_color },
            { 0.0f, 0.0f, FLT_EPSILON, pvr_state.bg_color },
            { (float)width, (float)height, FLT_EPSILON,
              pvr_state.bg_color }
        }
    };
}

static void *set_vertbuf_unchecked(size_t pass, pvr_list_t list, void *buffer,
                                   size_t len) {
    volatile pvr_dma_buffers_t *frame0 = pvr_pass_dma_buffer(0, pass);
    volatile pvr_dma_buffers_t *frame1 = pvr_pass_dma_buffer(1, pass);
    void *oldbuf;

    // Save the old value.
    oldbuf = frame0->base[list];

    // Write new values.
    frame0->base[list] = (uint8_t *)buffer;
    frame0->ptr[list] = 0;
    frame0->size[list] = len / 2;
    frame0->flushed &= ~BIT(list);
    frame0->ready = 0;
    frame1->base[list] = buffer ? (uint8_t *)buffer + len / 2 : NULL;
    frame1->ptr[list] = 0;
    frame1->size[list] = len / 2;
    frame1->flushed &= ~BIT(list);
    frame1->ready = 0;

    return oldbuf;
}

int pvr_set_vertex_pipeline(size_t pass, pvr_list_t direct,
                            const pvr_vertex_buffer_t buffers[5]) {
    if(!buffers || (direct != PVR_LIST_NONE && (unsigned)direct >= PVR_OPB_COUNT)) {
        errno = EINVAL;
        return -1;
    }
    irq_disable_scoped();
    pvr_multipass_state_t *mp = pvr_state.multipass;
    if(!pvr_state.valid || !pvr_state.dma_mode) {
        errno = pvr_state.valid ? EPERM : ENODEV;
        return -1;
    }
    if(pass >= (mp ? mp->pass_count : 1u)) {
        errno = EINVAL;
        return -1;
    }
    if(pvr_state.scene_active || pvr_state.ta_busy || flush_slot.borrowed ||
       hybrid_error || pvr_pass_dma_buffer(0, pass)->ready ||
       pvr_pass_dma_buffer(1, pass)->ready || (mp && mp->dma_chain_active)) {
        errno = EBUSY;
        return -1;
    }
    uint32_t enabled = mp ? mp->lists_enabled[pass] : pvr_state.lists_enabled;
    if(direct != PVR_LIST_NONE && !(enabled & BIT(direct))) {
        errno = EINVAL;
        return -1;
    }
    for(unsigned i = 0; i < PVR_OPB_COUNT; i++) {
        uintptr_t start = (uintptr_t)buffers[i].base;
        size_t bytes = buffers[i].bytes;
        if(!(enabled & BIT(i)) || i == (unsigned)direct) {
            if(!start && !bytes)
                continue;
        }
        else if(start && !(start & 31u) && bytes >= 128 && !(bytes & 63u) &&
                bytes <= UINTPTR_MAX - start) {
            for(unsigned j = 0; j < i; ++j) {
                uintptr_t other = (uintptr_t)buffers[j].base;
                if(start < other + buffers[j].bytes && other < start + bytes) {
                    errno = EINVAL;
                    return -1;
                }
            }
            continue;
        }
        errno = EINVAL;
        return -1;
    }
    for(unsigned i = 0; i < PVR_OPB_COUNT; ++i)
        set_vertbuf_unchecked(pass, i, buffers[i].base, buffers[i].bytes);
    return 0;
}

void *pvr_set_vertbuf(pvr_list_t list, void *buffer, size_t len) {
    void *oldbuf;
    int old_irq;

    // Make sure we have global DMA usage enabled. The DMA can still
    // be used in other situations, but the user must take care of
    // that themselves.
    assert(pvr_state.dma_mode);

    // Make sure it's an _enabled_ list.
    assert(list >= PVR_LIST_OP_POLY && list <= PVR_LIST_PT_POLY);
    assert(pvr_state.lists_enabled & BIT(list));

    // Make sure the buffer parameters are valid.
    assert(__is_aligned(buffer, 32));
    assert(len >= 128 && !(len & 63));

    old_irq = irq_disable();
    if(flush_slot.borrowed || hybrid_error) {
        irq_restore(old_irq);
        errno = EBUSY;
        return NULL;
    }
    oldbuf = set_vertbuf_unchecked(0, list, buffer, len);
    irq_restore(old_irq);

    return oldbuf;
}

static int set_pass_vertbuf_checked(size_t pass, pvr_list_t list, void *buffer,
                                    size_t len, void **old_buffer) {
    uint32_t enabled;
    void *oldbuf;
    int old_irq;

    if(list < PVR_LIST_OP_POLY || list > PVR_LIST_PT_POLY || !buffer
       || !__is_aligned(buffer, 32) || len < 128 || (len & 63)) {
        errno = EINVAL;
        return -1;
    }

    old_irq = irq_disable();

    if(!pvr_state.valid) {
        irq_restore(old_irq);
        errno = ENODEV;
        return -1;
    }

    if(!pvr_state.dma_mode) {
        irq_restore(old_irq);
        errno = EPERM;
        return -1;
    }

    if(pvr_state.multipass) {
        if(pass >= pvr_state.multipass->pass_count) {
            irq_restore(old_irq);
            errno = EINVAL;
            return -1;
        }

        enabled = pvr_state.multipass->lists_enabled[pass];
    }
    else {
        if(pass != 0) {
            irq_restore(old_irq);
            errno = EINVAL;
            return -1;
        }

        enabled = pvr_state.lists_enabled;
    }

    if(!(enabled & BIT(list))) {
        irq_restore(old_irq);
        errno = EINVAL;
        return -1;
    }

    /* A queued RAM frame may still contain offsets into the old allocation,
       even after the application's scene has ended. */
    if(pvr_state.scene_active || pvr_pass_dma_buffer(0, pass)->ready ||
            pvr_pass_dma_buffer(1, pass)->ready) {
        irq_restore(old_irq);
        errno = EBUSY;
        return -1;
    }

    oldbuf = set_vertbuf_unchecked(pass, list, buffer, len);

    if(old_buffer)
        *old_buffer = oldbuf;

    irq_restore(old_irq);
    return 0;
}

int pvr_set_vertbuf_checked(pvr_list_t list, void *buffer, size_t len,
                            void **old_buffer) {
    return set_pass_vertbuf_checked(0, list, buffer, len, old_buffer);
}

int pvr_set_pass_vertbuf_checked(size_t pass, pvr_list_t list, void *buffer,
                                 size_t len, void **old_buffer) {
    if(!pvr_state.multipass) {
        errno = ENOTSUP;
        return -1;
    }

    return set_pass_vertbuf_checked(pass, list, buffer, len, old_buffer);
}

void *pvr_vertbuf_tail(pvr_list_t list) {
    uint8_t *bufbase;
    if(hybrid_error || ((current_build_buffer()->flushed | current_build_buffer()->sealed) & BIT(list))) {
        errno = EALREADY;
        return NULL;
    }

    // Check the validity of the request.
    assert(pvr_state.dma_mode);

    // Get the buffer base.
    bufbase = pvr_pass_dma_buffer(pvr_state.ram_target,
        pvr_state.multipass ? pvr_state.multipass->build_pass : 0)->base[list];
    assert(bufbase);

    // Return the current end of the buffer.
    return bufbase + pvr_pass_dma_buffer(pvr_state.ram_target,
        pvr_state.multipass ? pvr_state.multipass->build_pass : 0)->ptr[list];
}

void pvr_vertbuf_written(pvr_list_t list, size_t amt) {
    uint32_t val;

    // Check the validity of the request.
    assert(pvr_state.dma_mode);

    // Change the current end of the buffer.
    volatile pvr_dma_buffers_t *buffer = pvr_pass_dma_buffer(
        pvr_state.ram_target,
        pvr_state.multipass ? pvr_state.multipass->build_pass : 0);

    val = buffer->ptr[list];
    if(hybrid_error || ((buffer->flushed | buffer->sealed) & BIT(list))) {
        errno = EALREADY;
        return;
    }
    val += amt;
    assert(val < buffer->size[list]);
    buffer->ptr[list] = val;
}

/* Keep the output scissor and the sparse region array in agreement.
   The TA uses twice as many horizontal tiles with FSAA enabled. */
static bool intersect_window(const volatile pvr_region_window_t *window,
                             unsigned left, unsigned top,
                             unsigned right, unsigned bottom, bool apply) {
    unsigned width = pvr_state.fsaa ? 16u : 32u;
    unsigned x0 = window->left * width;
    unsigned y0 = window->top * 32u;
    unsigned x1 = (window->right + 1u) * width - 1u;
    unsigned y1 = (window->bottom + 1u) * 32u - 1u;

    if(x0 > right || y0 > bottom || x1 < left || y1 < top)
        return false;
    /* Packed 24-bit output imposes extra pixel alignment restrictions.
       Preserve its explicit clip and let the region matrix bound writeout. */
    if(apply && (pvr_state.next_to_texture || vid_mode->pm != PM_RGB888P)) {
        pvr_state.curr_pclip_x = ((right < x1 ? right : x1) << 16) |
                                 (left > x0 ? left : x0);
        pvr_state.curr_pclip_y = ((bottom < y1 ? bottom : y1) << 16) |
                                 (top > y0 ? top : y0);
    }
    return true;
}

static int pvr_start_ta_rendering(void) {
    // Make sure to wait until the TA is ready to start rendering a new scene
    if(!pvr_state.ta_checked_ready) {
        uint32_t fault_sequence = pvr_state.fault_status.sequence;

        if(pvr_wait_ready() < 0) {
            errno = fault_sequence != pvr_state.fault_status.sequence ?
                EIO : ETIMEDOUT;
            return -1;
        }

        // If using a single vertex buffer, we have to wait until the PVR is
        // done rendering to use the TA again.
        if(!pvr_state.vbuf_doublebuf && pvr_wait_render_done() < 0) {
            errno = fault_sequence != pvr_state.fault_status.sequence ?
                EIO : ETIMEDOUT;
            return -1;
        }

        pvr_prepare_window();
        if(pvr_state.next_output.background_skip)
            pvr_state.curr_output = pvr_state.next_output;
        else {
            pvr_state.curr_output.background_skip = 0;
            pvr_state.curr_output.pack = pvr_state.next_output.pack;
            pvr_state.curr_output.alpha_threshold = pvr_state.next_output.alpha_threshold;
            pvr_state.curr_output.defer_flip = pvr_state.next_output.defer_flip;
            pvr_state.curr_output.filter = pvr_state.next_output.filter;
            if(pvr_state.next_output.filter) {
                pvr_state.curr_output.dither = pvr_state.next_output.dither;
                pvr_state.curr_output.taps = pvr_state.next_output.taps;
            }
        }
        pvr_state.curr_interval = pvr_state.next_interval;
        pvr_state.ta_checked_ready = 1;
        pvr_state.curr_to_texture = pvr_state.next_to_texture;
        pvr_state.to_txr_rp = pvr_state.next_to_txr_rp;
        pvr_state.to_txr_w = pvr_state.next_to_txr_w;
        pvr_state.to_txr_h = pvr_state.next_to_txr_h;
        pvr_state.to_txr_stride_px = pvr_state.next_to_txr_stride_px;
        pvr_state.to_txr_addr = pvr_state.next_to_txr_addr;
        pvr_state.curr_pclip_x = pvr_state.next_pclip_x;
        pvr_state.curr_pclip_y = pvr_state.next_pclip_y;
        if(pvr_state.window.left || pvr_state.window.top ||
           pvr_state.window.right + 1u != (unsigned)pvr_state.tw ||
           pvr_state.window.bottom + 1u != (unsigned)pvr_state.th)
            intersect_window(&pvr_state.window, pvr_state.next_pclip_left,
                             pvr_state.next_pclip_top, pvr_state.next_pclip_right,
                             pvr_state.next_pclip_bottom, true);
        pvr_state.curr_background = pvr_state.next_background;

        pvr_state.queued_render_id = pvr_state.scene_render_id;
        pvr_state.registration_render_id = pvr_state.scene_render_id;

        // Starting from that point, we consider that the Tile Accelerator
        // might be busy.
        pvr_state.ta_busy = 1;
        pvr_status_advance();
    }

    return 0;
}

/* Begin collecting data for a frame of 3D output to the off-screen
   frame buffer */
static int begin_scene(void) {
    int i;

    if(port_available() < 0)
        return -1;
    if(pvr_state.scene_active) {
        errno = EBUSY;
        return -1;
    }
    /* Build and TA registration share the pass masks. Don't replace the
       previous bank's final mask before it has actually launched its render. */
    if(pvr_state.multipass && pvr_state.ta_busy) {
        uint32_t sequence = pvr_state.fault_status.sequence;
        if(pvr_wait_ready() < 0 || pvr_state.ta_busy) {
            errno = sequence != pvr_state.fault_status.sequence ? EIO : ETIMEDOUT;
            return -1;
        }
    }

    /* Reserve against a readback after any wait, before changing banks. */
    {
        irq_disable_scoped();
        if(pvr_state.readback_busy || pvr_state.scene_active) {
            errno = EBUSY;
            return -1;
        }
        pvr_state.scene_active = true;
    }

    ++pvr_state.next_render_id;

    if(pvr_state.next_render_id == PVR_RENDER_ID_INVALID)
        ++pvr_state.next_render_id;

    pvr_state.scene_render_id = pvr_state.next_render_id;

    if(pvr_state.multipass) {
        pvr_state.multipass->build_pass = 0;
        pvr_state.multipass->ta_pass = 0;
        pvr_state.multipass->dma_hybrid_active = false;
        pvr_state.multipass->fault_sequence =
            pvr_state.fault_status.sequence;
        pvr_activate_pass(0);
    }

    pvr_state.next_to_texture = 0;
    pvr_state.next_output.defer_flip = false;
    pvr_state.next_output.pack = 0;
    pvr_state.next_output.filter = false;
    pvr_state.next_output.background_skip = 0;
    pvr_state.next_interval = pvr_state.interval;
    pvr_state.window = (pvr_region_window_t) {
        0, 0, pvr_state.tw - 1u, pvr_state.th - 1u, pvr_state.strip_lines != 0
    };
    set_next_full_pixel_clip((uint32_t)vid_mode->width,
                             (uint32_t)vid_mode->height);
    set_next_default_background((uint32_t)vid_mode->width,
                                (uint32_t)vid_mode->height);
    pvr_state.ta_checked_ready = 0;
    pvr_state.lists_closed = 0;

    // Get general stuff ready.
    pvr_state.list_reg_open = PVR_LIST_NONE;

    // Clear these out in case we're using DMA.
    if(pvr_state.dma_mode) {
        size_t pass_count = pvr_state.multipass ?
            pvr_state.multipass->pass_count : 1;
        size_t pass;

        for(pass = 0; pass < pass_count; ++pass) {
            volatile pvr_dma_buffers_t *buffer =
                pvr_pass_dma_buffer(pvr_state.ram_target, pass);

            buffer->flushed = 0;
            buffer->sealed = 0;

            for(i = 0; i < PVR_OPB_COUNT; ++i)
                buffer->ptr[i] = 0;
        }

        pvr_sync_stats(PVR_SYNC_BUFSTART);
    }
    else {
        // We assume registration is starting immediately
        pvr_sync_stats(PVR_SYNC_REGSTART);
    }

    pvr_status_advance();
    return 0;
}

void pvr_scene_begin(void) {
    (void)begin_scene();
}

static int finish_direct_pass_lists(void) {
    int i;

    if(pvr_state.list_reg_open != PVR_LIST_NONE && pvr_list_finish() < 0)
        return -1;

    /* Every enabled list must contribute an end marker before continuation or
       final rendering. Empty lists receive the established blank header. */
    for(i = 0; i < PVR_OPB_COUNT; ++i) {
        if((pvr_state.lists_enabled & BIT(i)) &&
                !(pvr_state.lists_closed & BIT(i))) {
            if(pvr_list_begin(i) < 0)
                return -1;

            pvr_blank_polyhdr(i);

            if(pvr_list_finish() < 0)
                return -1;
        }
    }

    return 0;
}

int pvr_scene_next_pass(void) {
    pvr_multipass_state_t *multipass = pvr_state.multipass;
    size_t next_pass;
    int old_irq;
    int wait_result = 0;

    if(port_available() < 0)
        return -1;

    if(!pvr_state.valid) {
        errno = ENODEV;
        return -1;
    }

    if(!multipass) {
        errno = ENOTSUP;
        return -1;
    }

    if(!pvr_state.scene_active) {
        errno = EPERM;
        return -1;
    }

    if(multipass->build_pass + 1u >= multipass->pass_count) {
        errno = EALREADY;
        return -1;
    }

    if(pvr_state.dma_mode) {
        if(finish_buffered_pass() < 0)
            return -1;

        next_pass = multipass->build_pass + 1u;

        /* Once a list has been flushed early, keep software construction and
           the hardware TA on the same pass. This makes later-pass flushes
           unambiguous while the fully buffered path remains asynchronous. */
        if(multipass->dma_hybrid_active) {
            if(flush_buffered_pass_to_ta(multipass->ta_pass) < 0)
                return -1;

            old_irq = irq_disable();

            if(pvr_state.lists_transferred != pvr_state.lists_enabled) {
                wait_result = genwait_wait(
                    (void *)&pvr_state.lists_transferred,
                    "PVR multipass DMA boundary", 100);
            }

            if(wait_result < 0 || pvr_state.lists_transferred != pvr_state.lists_enabled ||
                    multipass->fault_sequence !=
                    pvr_state.fault_status.sequence) {
                bool faulted = multipass->fault_sequence !=
                    pvr_state.fault_status.sequence;

                irq_restore(old_irq);
                hybrid_error = errno = faulted ? EIO : ETIMEDOUT;
                return -1;
            }

            multipass->build_pass = next_pass;
            pvr_continue_ta_pass(next_pass);
            irq_restore(old_irq);
            return 0;
        }

        multipass->build_pass = next_pass;
        pvr_activate_pass(next_pass);
        pvr_state.lists_closed = 0;
        pvr_state.list_reg_open = PVR_LIST_NONE;
        pvr_status_advance();
        return 0;
    }

    if(finish_direct_pass_lists() < 0)
        return -1;

    old_irq = irq_disable();

    if(pvr_state.lists_transferred != pvr_state.lists_enabled) {
        wait_result = genwait_wait((void *)&pvr_state.lists_transferred,
                                   "PVR multipass boundary", 100);
    }

    if(wait_result < 0) {
        bool faulted = multipass->fault_sequence !=
            pvr_state.fault_status.sequence;

        irq_restore(old_irq);
        errno = faulted ? EIO : ETIMEDOUT;
        return -1;
    }

    if(multipass->fault_sequence != pvr_state.fault_status.sequence) {
        irq_restore(old_irq);
        errno = EIO;
        return -1;
    }

    /* The IRQ cannot complete another list while the continuation registers
       and their software masks are transitioned as one operation. */
    next_pass = multipass->build_pass + 1u;
    multipass->build_pass = next_pass;
    pvr_continue_ta_pass(next_pass);
    irq_restore(old_irq);
    return 0;
}

void pvr_scene_begin_txr(pvr_ptr_t txr, uint32_t *rx, uint32_t *ry) {
    (void)ry;

    (void)pvr_scene_begin_rtt(txr, pvr_state.w, pvr_state.h, *rx);
}

int pvr_scene_begin_rtt(pvr_ptr_t txr, uint32_t render_w,
                        uint32_t render_h, uint32_t stride_px) {
    static const size_t render_modulo_max = UINT32_C(0x1ff);
    uintptr_t address = (uintptr_t)txr;
    size_t row_bytes;
    size_t target_bytes;

    if(!txr || render_w == 0 || render_h == 0 || stride_px < render_w ||
            (stride_px & 3) || render_w > UINT16_MAX + 1u ||
            render_h > UINT16_MAX + 1u) {
        errno = EINVAL;
        return -1;
    }

    if(!pvr_state.valid) {
        errno = ENODEV;
        return -1;
    }

    if(pvr_state.scene_active) {
        errno = EBUSY;
        return -1;
    }

    if(pvr_state.strip_lines) {
        errno = ENOTSUP;
        return -1;
    }

    /* The tile matrix is sized once during initialization. A smaller render
       target can clip that matrix, but a larger one has no backing tiles. */
    if(render_w > (uint32_t)pvr_state.w ||
            render_h > (uint32_t)pvr_state.h) {
        errno = EINVAL;
        return -1;
    }

    if((address & 7u) || address < PVR_RAM_INT_BASE ||
            address >= PVR_RAM_INT_TOP) {
        errno = EFAULT;
        return -1;
    }

    if(stride_px > SIZE_MAX / 2u) {
        errno = EOVERFLOW;
        return -1;
    }

    row_bytes = (size_t)stride_px * 2u;
    /* PVR_RENDER_MODULO stores the byte pitch divided by eight in nine bits. */
    if(row_bytes / 8u > render_modulo_max) {
        errno = EOVERFLOW;
        return -1;
    }

    if(render_h > SIZE_MAX / row_bytes) {
        errno = EOVERFLOW;
        return -1;
    }

    target_bytes = row_bytes * render_h;
    if(target_bytes > PVR_RAM_INT_TOP - address) {
        errno = ENOSPC;
        return -1;
    }

    if(begin_scene() < 0)
        return -1;

    /* The existing render-to-texture path programs a 16-bit render pitch in
       64-bit units. Keep that behavior explicit for the sized RTT API. */
    pvr_state.next_to_txr_rp = (int)(row_bytes / 8u);
    pvr_state.next_to_txr_w = render_w;
    pvr_state.next_to_txr_h = render_h;
    pvr_state.next_to_txr_stride_px = stride_px;
    pvr_state.next_to_txr_addr = (uint32_t)(address - PVR_RAM_INT_BASE);

    pvr_state.next_to_texture = 1;
    set_next_full_pixel_clip(render_w, render_h);
    set_next_default_background(render_w, render_h);
    pvr_status_advance();

    return 0;
}

int pvr_scene_set_pixel_clip(const pvr_pixel_clip_t *clip) {
    uint32_t target_width, target_height;

    if(!clip) {
        errno = EINVAL;
        return -1;
    }

    if(!pvr_state.valid) {
        errno = ENODEV;
        return -1;
    }

    if(!pvr_state.scene_active) {
        errno = EPERM;
        return -1;
    }

    if(pvr_state.ta_checked_ready) {
        errno = EBUSY;
        return -1;
    }

    target_width = pvr_state.next_to_texture ?
        pvr_state.next_to_txr_w : (uint32_t)vid_mode->width;
    target_height = pvr_state.next_to_texture ?
        pvr_state.next_to_txr_h : (uint32_t)vid_mode->height;

    if(clip->left > clip->right || clip->top > clip->bottom ||
            clip->right >= target_width || clip->bottom >= target_height ||
            !intersect_window(&pvr_state.window, clip->left, clip->top,
                              clip->right, clip->bottom, false)) {
        errno = EINVAL;
        return -1;
    }

    if(!pvr_state.next_to_texture && vid_mode->pm == PM_RGB888P &&
            ((clip->left | clip->top | clip->right | clip->bottom) & 1u)) {
        errno = EINVAL;
        return -1;
    }

    if(pvr_state.strip_lines && (clip->left || clip->top ||
       clip->right + 1u != target_width || clip->bottom + 1u != target_height)) {
        errno = ENOTSUP;
        return -1;
    }

    pvr_state.next_pclip_left = clip->left;
    pvr_state.next_pclip_top = clip->top;
    pvr_state.next_pclip_right = clip->right;
    pvr_state.next_pclip_bottom = clip->bottom;
    pvr_state.next_pclip_x = (clip->right << 16) | clip->left;
    pvr_state.next_pclip_y = (clip->bottom << 16) | clip->top;
    pvr_status_advance();

    return 0;
}

int pvr_scene_get_pixel_clip(pvr_pixel_clip_t *clip) {
    if(!clip) {
        errno = EINVAL;
        return -1;
    }

    if(!pvr_state.valid) {
        errno = ENODEV;
        return -1;
    }

    if(!pvr_state.scene_active) {
        errno = EPERM;
        return -1;
    }

    clip->left = pvr_state.next_pclip_left;
    clip->top = pvr_state.next_pclip_top;
    clip->right = pvr_state.next_pclip_right;
    clip->bottom = pvr_state.next_pclip_bottom;

    return 0;
}

int pvr_set_present_interval(unsigned interval) {
    irq_disable_scoped();
    if(!pvr_state.valid || pvr_state.strip_lines) {
        errno = pvr_state.valid ? ENOTSUP : ENODEV;
        return -1;
    }
    pvr_state.interval = interval;
    return 0;
}

int pvr_wait_vblanks(unsigned count, unsigned timeout_ms,
                     void (*service)(void *), void *data) {
    if(!flush_thread_context()) {
        errno = EPERM;
        return -1;
    }
    if(!pvr_state.valid) {
        errno = ENODEV;
        return -1;
    }
    const unsigned start = pvr_state.vbl_count;
    uint64_t deadline = timer_ms_gettime64() + timeout_ms;
    while(pvr_state.vbl_count - start < count) {
        if(!pvr_state.valid) {
            errno = ENODEV;
            return -1;
        }
        if(timeout_ms && timer_ms_gettime64() >= deadline) {
            errno = ETIMEDOUT;
            return -1;
        }
        if(service)
            service(data);
        thd_pass();
    }
    return 0;
}

static int output_editable(void) {
    if(!pvr_state.valid || !pvr_state.scene_active || pvr_state.ta_checked_ready) {
        errno = !pvr_state.valid ? ENODEV : !pvr_state.scene_active ? EPERM : EBUSY;
        return -1;
    }
    return 0;
}

int pvr_scene_set_region(const pvr_user_clip_t *tiles, bool defer_flip) {
    if(output_editable() < 0)
        return -1;
    if(pvr_state.strip_lines || (defer_flip && pvr_state.next_to_texture)) {
        errno = ENOTSUP;
        return -1;
    }
    unsigned cols = pvr_state.tw, rows = pvr_state.th;
    if(pvr_state.next_to_texture) {
        unsigned width = pvr_state.fsaa ? 16u : 32u;
        cols = (pvr_state.next_to_txr_w + width - 1u) / width;
        rows = (pvr_state.next_to_txr_h + 31u) / 32u;
    }
    pvr_region_window_t window = {0, 0, cols - 1u, rows - 1u, false};
    if(tiles) {
        if(tiles->left > tiles->right || tiles->right >= cols ||
           tiles->top > tiles->bottom || tiles->bottom >= rows) {
            errno = EINVAL;
            return -1;
        }
        window = (pvr_region_window_t){
            tiles->left, tiles->top, tiles->right, tiles->bottom, false
        };
    }
    if(!intersect_window(&window, pvr_state.next_pclip_left, pvr_state.next_pclip_top,
                         pvr_state.next_pclip_right, pvr_state.next_pclip_bottom, false)) {
        errno = EINVAL;
        return -1;
    }
    pvr_state.window = window;
    pvr_state.next_output.defer_flip = defer_flip;
    return 0;
}

int pvr_scene_set_filter(bool dither, uint8_t outer, uint8_t center) {
    if(output_editable() < 0)
        return -1;
    pvr_state.next_output.filter = true;
    pvr_state.next_output.dither = dither;
    pvr_state.next_output.taps = outer | ((uint16_t)center << 8);
    return 0;
}

int pvr_scene_set_background_texture(const pvr_poly_cxt_t *ctx,
                                     const pvr_vertex_t vertices[3], float depth) {
    pvr_poly_hdr_t header __attribute__((aligned(32)));
    if(output_editable() < 0)
        return -1;
    if(!ctx || !vertices || !isfinite(depth) || depth <= 0 ||
       ctx->list_type != PVR_LIST_OP_POLY || !ctx->txr.enable ||
       ctx->fmt.modifier || ctx->fmt.uv || ctx->fmt.color != PVR_CLRFMT_ARGBPACKED ||
       ctx->txr.width < 8 || ctx->txr.width > 1024 ||
       ctx->txr.height < 8 || ctx->txr.height > 1024 ||
       (ctx->txr.width & (ctx->txr.width - 1)) ||
       (ctx->txr.height & (ctx->txr.height - 1)) ||
       (uintptr_t)ctx->txr.base < PVR_RAM_INT_BASE ||
       (uintptr_t)ctx->txr.base >= PVR_RAM_INT_TOP ||
       ((uintptr_t)ctx->txr.base & 7u)) {
        errno = EINVAL;
        return -1;
    }
    for(unsigned i = 0; i < 3; ++i) {
        const pvr_vertex_t *v = vertices + i;
        if(!isfinite(v->x) || !isfinite(v->y) || !isfinite(v->z) ||
           v->z <= 0 || !isfinite(v->u) || !isfinite(v->v)) {
            errno = EINVAL;
            return -1;
        }
    }

    pvr_poly_compile(&header, ctx);
    uint32_t *words = (uint32_t *)pvr_state.next_output.background;
    words[0] = (header.mode1 & 0xfc300000u) | ((header.cmd & 15u) << 22);
    words[1] = header.mode2;
    words[2] = header.mode3;
    unsigned stride = ctx->gen.specular ? 7 : 6;
    for(unsigned i = 0; i < 3; ++i)
        memcpy(words + 3 + i * stride, &vertices[i].x, stride * sizeof(*words));
    pvr_state.next_output.background_skip = stride - 3;
    pvr_state.next_background.depth = depth;
    return 0;
}

int pvr_scene_set_background_plane(const pvr_background_plane_t *plane) {
    unsigned int i;

    if(!plane) {
        errno = EINVAL;
        return -1;
    }

    if(!pvr_state.valid) {
        errno = ENODEV;
        return -1;
    }

    if(!pvr_state.scene_active) {
        errno = EPERM;
        return -1;
    }

    if(pvr_state.ta_checked_ready) {
        errno = EBUSY;
        return -1;
    }

    if(!isfinite(plane->depth) || plane->depth <= 0.0f) {
        errno = EINVAL;
        return -1;
    }

    for(i = 0; i < 3; ++i) {
        const pvr_background_vertex_t *vertex = &plane->vertices[i];

        if(!isfinite(vertex->x) || !isfinite(vertex->y) ||
                !isfinite(vertex->z) || vertex->z <= 0.0f ||
                (vertex->color & 0xff000000u)) {
            errno = EINVAL;
            return -1;
        }
    }

    pvr_state.next_output.background_skip = 0;
    memcpy((void *)&pvr_state.next_background, plane, sizeof(*plane));
    pvr_status_advance();
    return 0;
}

int pvr_scene_get_background_plane(pvr_background_plane_t *plane) {
    if(!plane) {
        errno = EINVAL;
        return -1;
    }

    if(!pvr_state.valid) {
        errno = ENODEV;
        return -1;
    }

    if(!pvr_state.scene_active) {
        errno = EPERM;
        return -1;
    }

    if(pvr_state.next_output.background_skip) {
        errno = ENOTSUP;
        return -1;
    }
    memcpy(plane, (const void *)&pvr_state.next_background, sizeof(*plane));
    return 0;
}

int pvr_user_clip_compile(pvr_poly_hdr_t *command, pvr_list_t list,
                          const pvr_user_clip_t *clip) {
    if(!command || !clip || list < PVR_LIST_OP_POLY ||
            list > PVR_LIST_PT_POLY || clip->left > clip->right ||
            clip->top > clip->bottom || clip->right > PVR_USER_CLIP_MAX_X ||
            clip->bottom > PVR_USER_CLIP_MAX_Y) {
        errno = EINVAL;
        return -1;
    }

    memset(command, 0, sizeof(*command));
    command->cmd = PVR_CMD_USERCLIP | FIELD_PREP(PVR_TA_CMD_TYPE, list);
    command->start_x = clip->left;
    command->start_y = clip->top;
    command->end_x = clip->right;
    command->end_y = clip->bottom;

    return 0;
}

int pvr_user_clip_submit(pvr_list_t list, const pvr_user_clip_t *clip) {
    pvr_poly_hdr_t command;
    uint32_t target_width, target_height;
    uint32_t tile_width, tile_height;
    volatile pvr_dma_buffers_t *buffer;

    if(!pvr_state.valid) {
        errno = ENODEV;
        return -1;
    }

    if(!pvr_state.scene_active) {
        errno = EPERM;
        return -1;
    }

    if(pvr_user_clip_compile(&command, list, clip) < 0)
        return -1;

    if(!(pvr_state.lists_enabled & BIT(list))) {
        errno = ENODEV;
        return -1;
    }

    target_width = pvr_state.next_to_texture ?
        pvr_state.next_to_txr_w : (uint32_t)vid_mode->width;
    target_height = pvr_state.next_to_texture ?
        pvr_state.next_to_txr_h : (uint32_t)vid_mode->height;
    tile_width = (target_width + 31u) / 32u;
    tile_height = (target_height + 31u) / 32u;

    if(clip->right >= tile_width || clip->bottom >= tile_height) {
        errno = EINVAL;
        return -1;
    }

    buffer = current_build_buffer();
    if(pvr_state.dma_mode && buffer->base[list])
        return pvr_list_prim(list, &command, sizeof(command));

    if(pvr_state.list_reg_open != list) {
        errno = EBUSY;
        return -1;
    }

    return pvr_prim(&command, sizeof(command));
}

static bool pvr_list_dma;

static volatile pvr_dma_buffers_t *current_build_buffer(void) {
    size_t pass = pvr_state.multipass ?
        pvr_state.multipass->build_pass : 0;

    return pvr_pass_dma_buffer(pvr_state.ram_target, pass);
}

inline static bool pvr_list_uses_dma(pvr_list_t list) {
    return pvr_state.dma_mode &&
           current_build_buffer()->base[list];
}

/* Begin collecting data for the given list type. Lists do not have to be
   submitted in any particular order, but all types of a list must be
   submitted at once. If the given list has already been closed, then an
   error (-1) is returned. */
int pvr_list_begin(pvr_list_t list) {
    volatile pvr_dma_buffers_t *b;

    if(list < PVR_LIST_OP_POLY || list > PVR_LIST_PT_POLY) {
        errno = EINVAL;
        return -1;
    }

    if(!pvr_state.scene_active) {
        errno = EPERM;
        return -1;
    }

    if(!(pvr_state.lists_enabled & BIT(list))) {
        errno = ENODEV;
        return -1;
    }

    b = current_build_buffer();

    if(!b->base[list] && port_available() < 0)
        return -1;
    if(hybrid_error) {
        errno = hybrid_error;
        return -1;
    }

    if(pvr_state.dma_mode && (b->flushed | b->sealed) & BIT(list)) {
        errno = EALREADY;
        return -1;
    }

    /* Check to make sure we can do this */
    if(PVR_DEBUG && !pvr_state.dma_mode && pvr_state.lists_closed & BIT(list)) {
        dbglog(DBG_WARNING, "pvr_list_begin: attempt to open already closed list\n");
        return -1;
    }

    /* If we already had a list open, close it first */
    if(pvr_state.list_reg_open != PVR_LIST_NONE &&
            pvr_state.list_reg_open != list && pvr_list_finish() < 0)
        return -1;

    if(pvr_state.list_reg_open == list)
        return 0;
    pvr_list_dma = pvr_list_uses_dma(list);

    if(!pvr_list_dma) {
        if(catch_up_to_build() < 0)
            return -1;

        if(!sq_lock((void *)PVR_TA_INPUT))
            return -1;
        if(pvr_state.dma_mode && pvr_state.multipass)
            pvr_state.multipass->dma_hybrid_active = true;
    }

    /* Ok, set the flag */
    pvr_state.list_reg_open = list;
    pvr_status_advance();

    return 0;
}

/* End collecting data for the current list type. Lists can never be opened
   again within a single frame once they have been closed. Thus submitting
   a primitive that belongs in a closed list is considered an error. Closing
   a list that is already closed is also an error (-1). Note that if you open
   a list but do not submit any primitives, this causes a hardware error. For
   simplicity we just always submit a blank primitive. */
int pvr_list_finish(void) {
    if(hybrid_error) {
        errno = hybrid_error;
        return -1;
    }
    /* Check to make sure we can do this */
    if(pvr_state.list_reg_open == PVR_LIST_NONE) {
        errno = EPERM;
        dbglog(DBG_WARNING, "pvr_list_finish: attempt to close unopened list\n");
        return -1;
    }

    /* Check for immediate submission:
       A. If we are not in DMA mode, we must be submitting polygons
          immediately.
       B. If we are in DMA mode, yet there's no vertex buffer associated
          with the list type, assume we're doing hybrid drawing and
          are directly submitting this list type. */
    if(!pvr_list_dma) {
        /* In case we haven't sent anything in this list, send a dummy */
        pvr_blank_polyhdr(pvr_state.list_reg_open);

        sq_unlock();

        /* Set the flags */
        pvr_state.lists_closed |= BIT(pvr_state.list_reg_open);
        if(pvr_state.dma_mode && pvr_state.multipass)
            current_build_buffer()->flushed |= BIT(pvr_state.list_reg_open);

        /* Send an EOL marker */
        pvr_sq_set32((void *)0, 0, 32, PVR_DMA_TA);
    }

    pvr_state.list_reg_open = PVR_LIST_NONE;
    pvr_status_advance();

    return 0;
}

int pvr_prim(const void *data, size_t size) {
    if(hybrid_error) {
        errno = hybrid_error;
        return -1;
    }
    /* Check to make sure we can do this */
    if(PVR_DEBUG && pvr_state.list_reg_open == PVR_LIST_NONE) {
        dbglog(DBG_WARNING, "pvr_prim: attempt to submit to unopened list\n");
        return -1;
    }

    if(!pvr_list_dma) {
        if(PVR_DEBUG && ((uintptr_t)data & 0x7)) {
            dbglog(DBG_WARNING, "pvr_prim: attempt to submit data unaligned "
                                "to 8 bytes.\n");
            return -1;
        }

        /* Immediately send data via SQs. */
        sq_fast_cpy(SQ_MASK_DEST(PVR_TA_INPUT), data, size >> 5);
    }
    /* Defer data to RAM buffer for DMA-ing later. */
    else return pvr_list_prim(pvr_state.list_reg_open, data, size);

    return 0;
}

int pvr_list_prim(pvr_list_t list, const void *data, size_t size) {
    volatile pvr_dma_buffers_t * b;

    if(list < PVR_LIST_OP_POLY || list > PVR_LIST_PT_POLY || !data ||
            !size || (size & 31)) {
        errno = EINVAL;
        return -1;
    }

    if(!pvr_state.scene_active) {
        errno = EPERM;
        return -1;
    }

    b = current_build_buffer();

    if(!pvr_state.dma_mode || !b->base[list]) {
        errno = ENODEV;
        return -1;
    }

    if(hybrid_error) {
        errno = hybrid_error;
        return -1;
    }
    if((b->flushed | b->sealed) & BIT(list)) {
        errno = EALREADY;
        return -1;
    }

    if((uintptr_t)data & 0x3) {
        errno = EFAULT;
        return -1;
    }

    if(b->ptr[list] > b->size[list] ||
            size > b->size[list] - b->ptr[list]) {
        errno = ENOSPC;
        return -1;
    }

    memcpy(b->base[list] + b->ptr[list], data, size);
    b->ptr[list] += size;

    return 0;
}

static int submit_list_flush(pvr_list_t list, pvr_list_flush_ticket_t *ticket) {
    volatile pvr_dma_buffers_t *b;
    uint32_t old_ptr;
    size_t transfer_size;
    int rv;

    if(port_available() < 0)
        return -1;
    if(ticket && !flush_thread_context()) {
        errno = EPERM;
        return -1;
    }

    if(list < PVR_LIST_OP_POLY || list > PVR_LIST_PT_POLY) {
        errno = EINVAL;
        return -1;
    }

    if(!pvr_state.valid || !pvr_state.dma_mode) {
        errno = ENOTSUP;
        return -1;
    }

    if(!pvr_state.scene_active) {
        errno = EPERM;
        return -1;
    }

    b = current_build_buffer();

    if(!b->base[list]) {
        errno = ENODEV;
        return -1;
    }

    if((b->flushed | b->sealed) & BIT(list)) {
        errno = EALREADY;
        return -1;
    }

    if(pvr_state.list_reg_open != PVR_LIST_NONE &&
            pvr_state.list_reg_open != list) {
        errno = EBUSY;
        return -1;
    }

    old_ptr = b->ptr[list];

    /* An empty list still needs one parameter block before its delimiter. */
    if(!old_ptr) {
        if(b->size[list] < 64) {
            errno = ENOSPC;
            return -1;
        }

        pvr_blank_polyhdr_buf(list,
                              (pvr_poly_hdr_t *)(b->base[list] + old_ptr));
        b->ptr[list] += 32;
    }

    if(b->ptr[list] > b->size[list] ||
            b->size[list] - b->ptr[list] < 32) {
        b->ptr[list] = old_ptr;
        errno = ENOSPC;
        return -1;
    }

    /* A zero parameter block is the TA end-of-list delimiter. */
    memset(b->base[list] + b->ptr[list], 0, 32);
    b->ptr[list] += 32;
    transfer_size = b->ptr[list];

    if(catch_up_to_build() < 0) {
        b->ptr[list] = old_ptr;
        return -1;
    }

    if(ticket) {
        if(flush_slot.serial == UINT64_MAX) {
            b->ptr[list] = old_ptr;
            errno = EOVERFLOW;
            return -1;
        }
        if(sem_trywait((semaphore_t *)&pvr_state.dma_lock) < 0) {
            b->ptr[list] = old_ptr;
            errno = EBUSY;
            return -1;
        }
        flush_slot.complete = false;
        flush_slot.fault_sequence = pvr_state.fault_status.sequence;
        flush_slot.borrowed = true;
        rv = pvr_dma_load_ta(b->base[list], transfer_size, false,
                             flush_dma_complete, NULL);
        if(rv < 0) {
            flush_slot.borrowed = false;
            sem_signal((semaphore_t *)&pvr_state.dma_lock);
        }
        else
            ticket->id = ++flush_slot.serial;
    }
    else {
        sem_wait((semaphore_t *)&pvr_state.dma_lock);
        rv = flush_blocking_dma(b->base[list], transfer_size);
        sem_signal((semaphore_t *)&pvr_state.dma_lock);
    }

    if(rv < 0) {
        b->ptr[list] = old_ptr;
        return -1;
    }

    /* This state belongs to the RAM frame, not the global scene. The next
       scene may begin while this frame is still progressing through the TA. */
    b->flushed |= BIT(list);
    pvr_state.list_reg_open = PVR_LIST_NONE;
    pvr_state.lists_closed |= BIT(list);

    if(pvr_state.multipass)
        pvr_state.multipass->dma_hybrid_active = true;

    pvr_status_advance();

    return 0;
}

int pvr_list_flush(pvr_list_t list) {
    return submit_list_flush(list, NULL);
}

int pvr_list_flush_async(pvr_list_t list, pvr_list_flush_ticket_t *ticket) {
    if(!ticket) {
        errno = EINVAL;
        return -1;
    }
    return submit_list_flush(list, ticket);
}

int pvr_list_flush_wait(const pvr_list_flush_ticket_t *ticket) {
    if(!ticket || !ticket->id) {
        errno = EINVAL;
        return -1;
    }
    if(!flush_thread_context()) {
        errno = EPERM;
        return -1;
    }
    irq_disable_scoped();
    uint64_t deadline = timer_ms_gettime64() + 100;
    for(;;) {
        if(!flush_slot.borrowed || ticket->id != flush_slot.serial) {
            errno = ENOENT;
            return -1;
        }
        if(flush_slot.complete && pvr_dma_ready() && !dma_is_running(DMA_CHANNEL_2))
            break;
        uint64_t now = timer_ms_gettime64();
        if(now >= deadline) {
            errno = ETIMEDOUT;
            return -1;
        }
        genwait_wait(&flush_slot, "PVR list DMA", flush_slot.complete ?
                     1u : (unsigned)(deadline - now));
    }
    flush_slot.borrowed = false;
    sem_signal((semaphore_t *)&pvr_state.dma_lock);
    if(flush_slot.detail || flush_slot.fault_sequence != pvr_state.fault_status.sequence) {
        hybrid_error = errno = EIO;
        return -1;
    }
    return 0;
}

static int finish_buffered_pass(void) {
    volatile pvr_dma_buffers_t *buffer = current_build_buffer();
    int list;

    if(pvr_state.list_reg_open != PVR_LIST_NONE && pvr_list_finish() < 0)
        return -1;

    /* Preflight every enabled list before writing any blank header or EOL.
       This keeps an ENOSPC result retryable and prevents one full caller
       buffer from turning a later list's delimiter into an overrun. */
    for(list = 0; list < PVR_OPB_COUNT; ++list) {
        size_t required;

        if(!(pvr_state.lists_enabled & BIT(list)) ||
                ((buffer->sealed | buffer->flushed) & BIT(list)))
            continue;

        if(!buffer->base[list])
            continue;

        required = buffer->ptr[list] ? 32u : 64u;

        if(buffer->ptr[list] > buffer->size[list] ||
                required > buffer->size[list] - buffer->ptr[list]) {
            errno = ENOSPC;
            return -1;
        }
    }

    for(list = 0; list < PVR_OPB_COUNT; ++list) {
        if(!(pvr_state.lists_enabled & BIT(list)))
            continue;

        if((buffer->flushed | buffer->sealed) & BIT(list))
            continue;

        if(!buffer->base[list]) {
            if(pvr_list_begin(list) < 0 || pvr_list_finish() < 0)
                return -1;
            continue;
        }

        if(!buffer->ptr[list]) {
            pvr_blank_polyhdr_buf(list,
                (pvr_poly_hdr_t *)buffer->base[list]);
            buffer->ptr[list] = 32;
        }

        memset(buffer->base[list] + buffer->ptr[list], 0, 32);
        buffer->ptr[list] += 32;
        buffer->sealed |= BIT(list);
    }

    return 0;
}

static int flush_buffered_pass_to_ta(size_t pass) {
    volatile pvr_dma_buffers_t *buffer = pvr_pass_dma_buffer(pvr_state.ram_target, pass);
    int list;

    if(pvr_start_ta_rendering() < 0)
        return -1;
    sem_wait((semaphore_t *)&pvr_state.dma_lock);

    for(list = 0; list < PVR_OPB_COUNT; ++list) {
        if(!(pvr_state.lists_enabled & BIT(list)) ||
                (buffer->flushed & BIT(list)))
            continue;

        if(flush_blocking_dma(buffer->base[list], buffer->ptr[list]) < 0) {
            sem_signal((semaphore_t *)&pvr_state.dma_lock);
            return -1;
        }
        if(pvr_state.multipass->fault_sequence !=
                pvr_state.fault_status.sequence) {
            sem_signal((semaphore_t *)&pvr_state.dma_lock);
            hybrid_error = errno = EIO;
            return -1;
        }

        buffer->flushed |= BIT(list);
        pvr_state.lists_closed |= BIT(list);
    }

    sem_signal((semaphore_t *)&pvr_state.dma_lock);
    pvr_status_advance();
    return 0;
}

/* Adapted from Daniel Fairchild's mixed list-group submission: register
   sealed earlier passes in order before the first direct or flushed list. */
static int catch_up_to_build(void) {
    pvr_multipass_state_t *mp = pvr_state.multipass;
    if(pvr_start_ta_rendering() < 0)
        return -1;
    if(!pvr_state.dma_mode || !mp || mp->ta_pass == mp->build_pass)
        return 0;
    pvr_list_t saved_open = pvr_state.list_reg_open;
    pvr_activate_pass(mp->ta_pass);
    while(mp->ta_pass < mp->build_pass) {
        if(flush_buffered_pass_to_ta(mp->ta_pass) < 0) {
            hybrid_error = errno;
            return -1;
        }
        irq_disable_scoped();
        uint64_t deadline = timer_ms_gettime64() + 100;
        while(pvr_state.lists_transferred != pvr_state.lists_enabled &&
              mp->fault_sequence == pvr_state.fault_status.sequence) {
            uint64_t now = timer_ms_gettime64();
            if(now >= deadline)
                break;
            genwait_wait((void *)&pvr_state.lists_transferred,
                         "PVR earlier DMA group", (unsigned)(deadline - now));
        }
        if(mp->fault_sequence != pvr_state.fault_status.sequence ||
           pvr_state.lists_transferred != pvr_state.lists_enabled) {
            hybrid_error = errno = mp->fault_sequence != pvr_state.fault_status.sequence ?
                                  EIO : ETIMEDOUT;
            return -1;
        }
        pvr_continue_ta_pass(mp->ta_pass + 1);
    }
    pvr_state.list_reg_open = saved_open;
    mp->dma_hybrid_active = true;
    return 0;
}

/* Call this after you have finished submitting all data for a frame; once
   this has been called, you can not submit any more data until one of the
   pvr_scene_begin() functions is called again. An error (-1) is returned if
   you have not started a scene already. */
static int pvr_scene_finish_internal(pvr_render_ticket_t *ticket) {
    int i, o;
    volatile pvr_dma_buffers_t *b;
    pvr_render_ticket_t completed_ticket;
    pvr_render_id_t render_id;

    if(port_available() < 0)
        return -1;

    if(!pvr_state.scene_active) {
        errno = EPERM;
        return -1;
    }

    if(pvr_state.multipass &&
            pvr_state.multipass->build_pass + 1u !=
            pvr_state.multipass->pass_count) {
        errno = EPERM;
        return -1;
    }

    // If we're in DMA mode, then this works a little differently...
    if(pvr_state.dma_mode) {
        if(pvr_state.multipass) {
            size_t pass;
            size_t first_pass;

            if(finish_buffered_pass() < 0)
                return -1;

            if(pvr_start_ta_rendering() < 0)
                return -1;

            o = irq_disable();
            pvr_state.multipass->dma_frame = pvr_state.ram_target;
            first_pass = pvr_state.multipass->dma_hybrid_active ?
                pvr_state.multipass->ta_pass : 0;
            pvr_state.multipass->ta_pass = first_pass;
            pvr_state.multipass->dma_chain_active = true;
            pvr_state.multipass->dma_pass_fed = false;
            pvr_state.lists_dmaed = 0;

            if(!pvr_state.multipass->dma_hybrid_active)
                pvr_state.lists_transferred = 0;

            pvr_activate_pass(first_pass);

            for(pass = first_pass;
                    pass < pvr_state.multipass->pass_count; ++pass)
                pvr_pass_dma_buffer(pvr_state.ram_target, pass)->ready = 1;

            pvr_state.ram_target ^= 1;
            irq_restore(o);

            pvr_sync_stats(PVR_SYNC_BUFDONE);
            pvr_start_dma();
        }
        else {
            /* Fill empty enabled lists and append one delimiter per buffered
               list. Lists already flushed by the hybrid path are skipped. */
            b = current_build_buffer();

            /* Preflight all buffered lists before changing any of them. A
               legacy vertex buffer may be completely full, and the required
               32-byte EOL must never be written past its declared capacity. */
            for(i = 0; i < PVR_OPB_COUNT; ++i) {
                size_t required;

                if(!(pvr_state.lists_enabled & BIT(i)) ||
                        (b->flushed & BIT(i)) || !b->base[i])
                    continue;

                required = b->ptr[i] ? 32u : 64u;

                if(b->ptr[i] > b->size[i] ||
                        required > b->size[i] - b->ptr[i]) {
                    errno = ENOSPC;
                    return -1;
                }
            }

            for(i = 0; i < PVR_OPB_COUNT; i++) {
                if(!(pvr_state.lists_enabled & BIT(i)))
                    continue;

                if(b->flushed & BIT(i))
                    continue;

                if(!(pvr_state.lists_closed & BIT(i))) {
                    if(pvr_list_begin(i) < 0)
                        return -1;
                    pvr_blank_polyhdr(i);
                    if(pvr_list_finish() < 0)
                        return -1;
                }

                if(!b->base[i])
                    continue;

                if(b->ptr[i] == 0) {
                    pvr_blank_polyhdr_buf(i,
                                          (pvr_poly_hdr_t *)(b->base[i]));
                    b->ptr[i] += 32;
                }

                memset(b->base[i] + b->ptr[i], 0, 32);
                b->ptr[i] += 32;
                assert(b->ptr[i] <= b->size[i]);
            }

            if(pvr_start_ta_rendering() < 0)
                return -1;

            o = irq_disable();
            pvr_state.dma_buffers[pvr_state.ram_target].ready = 1;
            pvr_state.ram_target ^= 1;
            irq_restore(o);

            pvr_sync_stats(PVR_SYNC_BUFDONE);

            pvr_start_dma();
        }
    }
    else {
        if(finish_direct_pass_lists() < 0)
            return -1;
    }

    render_id = pvr_state.scene_render_id;
    pvr_state.scene_active = false;
    pvr_state.scene_render_id = PVR_RENDER_ID_INVALID;
    pvr_status_advance();

    if(ticket) {
        completed_ticket.id = render_id;
        completed_ticket.to_texture = pvr_state.next_to_texture;
        completed_ticket.target = pvr_state.next_to_texture ?
            (pvr_ptr_t)(PVR_RAM_INT_BASE + pvr_state.next_to_txr_addr) : NULL;
        completed_ticket.width = pvr_state.next_to_texture ?
            pvr_state.next_to_txr_w : (uint32_t)vid_mode->width;
        completed_ticket.height = pvr_state.next_to_texture ?
            pvr_state.next_to_txr_h : (uint32_t)vid_mode->height;
        completed_ticket.stride = pvr_state.next_to_texture ?
            pvr_state.next_to_txr_stride_px : (uint32_t)vid_mode->width;
        *ticket = completed_ticket;
    }

    /* Ok, now it's just a matter of waiting for the interrupt... */
    return 0;
}

int pvr_scene_finish(void) {
    return pvr_scene_finish_internal(NULL);
}

int pvr_scene_finish_tracked(pvr_render_ticket_t *ticket) {
    if(!ticket) {
        errno = EINVAL;
        return -1;
    }

    return pvr_scene_finish_internal(ticket);
}

int pvr_wait_ready(void) {
    int flags, t = 0;

    assert(pvr_state.valid);

    flags = irq_disable();

    if(pvr_state.ta_busy) {
        /* A queued display render can be waiting on a deliberate flip delay. */
        unsigned interval = pvr_state.render_completed ? pvr_state.pending_interval :
                            pvr_state.active_interval;
        unsigned timeout = 100;
        if(interval > 1 && !pvr_state.curr_to_texture)
            timeout = interval > (UINT32_MAX - 100u) / 20u ?
                      UINT32_MAX : 100u + interval * 20u;
        t = genwait_wait((void *)&pvr_state.ta_busy, "PVR wait ready", timeout);
    }

    irq_restore(flags);

    if(t < 0) {
#if 0
        dbglog(DBG_WARNING, "pvr_wait_ready: timed out\n");
        printf("VERTBUF_ADDR: %08lx\n", PVR_GET(PVR_ISP_VERTBUF_ADDR));
        printf("TILEMAT_ADDR: %08lx\n", PVR_GET(PVR_ISP_TILEMAT_ADDR));
        printf("OPB_START: %08lx\n", PVR_GET(PVR_TA_OPB_START));
        printf("OPB_END: %08lx\n", PVR_GET(PVR_TA_OPB_END));
        printf("OPB_POS: %08lx\n", PVR_GET(PVR_TA_OPB_POS));
        printf("OPB_INIT: %08lx\n", PVR_GET(PVR_TA_OPB_INIT));
        printf("VERTBUF_START: %08lx\n", PVR_GET(PVR_TA_VERTBUF_START));
        printf("VERTBUF_END: %08lx\n", PVR_GET(PVR_TA_VERTBUF_END));
        printf("VERTBUF_POS: %08lx\n", PVR_GET(PVR_TA_VERTBUF_POS));
#endif
        return -1;
    }

    return 0;
}

int pvr_check_ready(void) {
    assert(pvr_state.valid);

    if(!pvr_state.ta_busy)
        return 0;
    else
        return -1;
}

int pvr_wait_render_done(void) {
    int t = 0;

    irq_disable_scoped();

    if(pvr_state.render_busy)
        t = genwait_wait((void *)&pvr_state.render_busy, "PVR wait render done", 100);

    return t;
}

static volatile pvr_render_id_t *render_stage_counter(
        pvr_render_stage_t stage) {
    switch(stage) {
        case PVR_RENDER_STAGE_QUEUED:
            return &pvr_state.queued_render_id;
        case PVR_RENDER_STAGE_REGISTERED:
            return &pvr_state.registered_render_id;
        case PVR_RENDER_STAGE_RENDERING:
            return &pvr_state.render_started_id;
        case PVR_RENDER_STAGE_COMPLETE:
            return &pvr_state.completed_render_id;
        case PVR_RENDER_STAGE_DISPLAYED:
            return &pvr_state.displayed_render_id;
        default:
            return NULL;
    }
}

static int render_ticket_validate(const pvr_render_ticket_t *ticket,
                                  pvr_render_stage_t stage) {
    if(!ticket || ticket->id == PVR_RENDER_ID_INVALID ||
            stage < PVR_RENDER_STAGE_QUEUED ||
            stage > PVR_RENDER_STAGE_DISPLAYED) {
        errno = EINVAL;
        return -1;
    }

    if(stage == PVR_RENDER_STAGE_DISPLAYED && ticket->to_texture) {
        errno = ENOTSUP;
        return -1;
    }

    return 0;
}

int pvr_render_ticket_get_stage(const pvr_render_ticket_t *ticket,
                                pvr_render_stage_t *stage) {
    int old_irq;

    if(!stage || render_ticket_validate(ticket, PVR_RENDER_STAGE_QUEUED) < 0) {
        if(!stage)
            errno = EINVAL;

        return -1;
    }

    old_irq = irq_disable();

    if(!pvr_state.valid) {
        irq_restore(old_irq);
        errno = ENODEV;
        return -1;
    }

    if(ticket->id > pvr_state.queued_render_id) {
        irq_restore(old_irq);
        errno = ENOENT;
        return -1;
    }

    *stage = PVR_RENDER_STAGE_QUEUED;

    if(pvr_state.registered_render_id >= ticket->id)
        *stage = PVR_RENDER_STAGE_REGISTERED;

    if(pvr_state.render_started_id >= ticket->id)
        *stage = PVR_RENDER_STAGE_RENDERING;

    if(pvr_state.completed_render_id >= ticket->id)
        *stage = PVR_RENDER_STAGE_COMPLETE;

    if(!ticket->to_texture && pvr_state.displayed_render_id >= ticket->id)
        *stage = PVR_RENDER_STAGE_DISPLAYED;

    irq_restore(old_irq);
    return 0;
}

int pvr_render_ticket_wait(const pvr_render_ticket_t *ticket,
                           pvr_render_stage_t stage,
                           unsigned int timeout_ms) {
    volatile pvr_render_id_t *counter;
    uint64_t deadline = 0;
    int old_irq;

    if(render_ticket_validate(ticket, stage) < 0)
        return -1;

    counter = render_stage_counter(stage);
    assert(counter);

    if(timeout_ms)
        deadline = timer_ms_gettime64() + timeout_ms;

    old_irq = irq_disable();

    if(!pvr_state.valid) {
        irq_restore(old_irq);
        errno = ENODEV;
        return -1;
    }

    if(ticket->id > pvr_state.queued_render_id) {
        irq_restore(old_irq);
        errno = ENOENT;
        return -1;
    }

    while(*counter < ticket->id) {
        unsigned int remaining = 0;

        if(timeout_ms) {
            uint64_t now = timer_ms_gettime64();

            if(now >= deadline) {
                irq_restore(old_irq);
                errno = ETIMEDOUT;
                return -1;
            }

            remaining = (unsigned int)(deadline - now);
        }

        if(genwait_wait((void *)counter, "PVR render ticket", remaining) < 0) {
            if(errno == EAGAIN)
                errno = ETIMEDOUT;

            irq_restore(old_irq);
            return -1;
        }

        if(!pvr_state.valid) {
            irq_restore(old_irq);
            errno = ENODEV;
            return -1;
        }
    }

    irq_restore(old_irq);
    return 0;
}
