/* KallistiOS ##version##
   Copyright (C) 2026 Joseph Black

   KallistiOS Handbook, Part I, §1.6.11. Holly PVR-DMA uses
   the hardware-owned DDT path, not the channel-2 TA/texture uploader.
*/
#include <errno.h>
#include <dc/pvr/pvr_readback.h>
#include "../dma_memory.h"
#ifdef __DREAMCAST__
#include <arch/arch.h>
#include <dc/asic.h>
#include <dc/memory.h>
#include <dc/sq.h>
#include <dc/video.h>
#include <kos/cache.h>
#include <kos/irq.h>
#include <kos/platform.h>
#include "pvr_internal.h"

#define RB_REG(addr) (*(volatile uint32_t *)(addr))
#define RB_STAGING(ptr) (ptr)
#endif

#define PDSTAP  0xa05f7c00u
#define PDSTAR  0xa05f7c04u
#define PDLEN   0xa05f7c08u
#define PDDIR   0xa05f7c0cu
#define PDTSEL  0xa05f7c10u
#define PDEN    0xa05f7c14u
#define PDST    0xa05f7c18u
#define PDAPRO  0xa05f7c80u
#define PDTNRM  0xa05f6940u
#define PDTEXT  0xa05f6944u
#define PD_END  0x000bu
#define PD_ADDR 0x0206u
#define PD_OVER 0x0207u

static const uint16_t events[] = { PD_END, PD_ADDR, PD_OVER };
static asic_evt_claim_t claims[3];
static unsigned claimed;
static bool closing;
static pvr_readback_id_t serial;
static struct {
    pvr_readback_id_t id;
    pvr_texture_heap_slot_t *slot;
    uintptr_t dst;
    size_t bytes;
    volatile bool ended, failed;
} transfer;

static int refuse(int e) {
    errno = e;
    return -1;
}

static bool thread_context(void) {
    irq_mask_t sr = irq_disable();
    irq_restore(sr);
    return !irq_inside_int() && !(sr & 0x100000f0);
}

static void observe(uint32_t code, void *data) {
    (void)data;
    if(code == PD_END)
        transfer.ended = true;
    else
        transfer.failed = true;
}

/* Only the owner touches the tokens, with interrupts masked. A lost
   claim is not proof that another user has stopped accessing the bus. */
static int release_events(void) {
    while(claimed) {
        if(asic_evt_release(claims[claimed - 1]) < 0)
            return refuse(EBUSY);
        --claimed;
    }
    return 0;
}

static int reserve(bool capture) {
    irq_disable_scoped();
    if(!pvr_state.valid || closing)
        return refuse(ENODEV);
    if(pvr_state.strip_lines)
        return refuse(ENOTSUP);
    if(!capture && serial == UINT64_MAX)
        return refuse(EOVERFLOW);
    if(pvr_state.readback_busy || claimed || pvr_state.scene_active ||
       pvr_state.ta_busy || pvr_state.render_busy || pvr_flush_borrowed() ||
       !pvr_dma_ch2_idle() ||
       (pvr_state.multipass && pvr_state.multipass->dma_chain_active))
        return refuse(EBUSY);

    /* Check for a checked upload (including a still-converting YUV
       request). Don't hold the semaphore across caller-driven polling. */
    semaphore_t *lock = (semaphore_t *)&pvr_state.dma_lock;
    if(sem_trywait(lock) < 0)
        return refuse(EBUSY);
    sem_signal(lock);

    if((RB_REG(PDST) & 1u) || (RB_REG(PDEN) & 1u) ||
       RB_REG(PDTNRM) || RB_REG(PDTEXT))
        return refuse(EBUSY);
    if(capture) {
        /* No pending flip or TA work may recycle the displayed bank.
           CPU reads and SQ writes need no Holly DMA event claims. */
        if(pvr_state.render_completed)
            return refuse(EBUSY);
        if(!pvr_state.displayed_render_id)
            return refuse(EAGAIN);
        pvr_state.readback_busy = true;
        pvr_status_advance();
        return 0;
    }
    for(unsigned i = 0; i < sizeof(events) / sizeof(events[0]); ++i) {
        if(asic_evt_claim(events[i], ASIC_IRQ_DEFAULT, observe, NULL, &claims[i]) < 0) {
            int error = errno;
            release_events();
            return refuse(error);
        }
        ++claimed;
    }
    pvr_state.readback_busy = true;
    pvr_status_advance();
    return 0;
}

int pvr_framebuffer_capture(const pvr_txr_surface_t *surface,
                            void *scratch, size_t capacity,
                            pvr_framebuffer_mode_t mode) {
    pvr_ptr_t texture;
    uintptr_t address = (uintptr_t)scratch;
    if(!thread_context())
        return refuse(EPERM);
    if(KOS_PLATFORM_IS_NAOMI)
        return refuse(ENOTSUP);
    if(!surface || !scratch || (address & 31u) ||
       (mode != PVR_FRAMEBUFFER_STAGED && mode != PVR_FRAMEBUFFER_BANDED))
        return refuse(EINVAL);
    if(pvr_txr_surface_get_texture_address(surface, &texture) < 0)
        return -1;
    if(surface->mipmapped || (surface->layout != PVR_TXR_SURFACE_LINEAR &&
                               surface->layout != PVR_TXR_SURFACE_STRIDE) ||
       ((uintptr_t)texture & 31u))
        return refuse(EINVAL);

    size_t bytes, block;
    uintptr_t frame;
    {
        irq_disable_scoped();
        if(!pvr_state.valid || !vid_mode)
            return refuse(ENODEV);
        if(!((vid_mode->pm == PM_RGB565 && surface->format == PVR_TXR_SURFACE_RGB565) ||
             (vid_mode->pm == PM_RGB555 && surface->format == PVR_TXR_SURFACE_ARGB1555)))
            return refuse(ENOTSUP);
        /* Zero means normal scanout, without the optional PAL scaler. */
        uint32_t lines = pvr_state.scanout_lines ? pvr_state.scanout_lines :
                         (uint32_t)vid_mode->height;
        if(surface->width != (uint32_t)pvr_state.w || surface->height < lines ||
           (uintptr_t)texture - PVR_RAM_INT_BASE < pvr_state.texture_base)
            return refuse(EINVAL);
        bytes = surface->width * lines * 2u;
        block = mode == PVR_FRAMEBUFFER_BANDED && bytes > 8192 ? 8192 : bytes;
        if(!bytes || (bytes & 31u))
            return refuse(EINVAL);
        if(capacity < block)
            return refuse(ENOSPC);
        if((address & ~MEM_AREA_CACHE_MASK) != MEM_AREA_P1_BASE ||
           !dc_dma_main_ram_contains(address & MEM_AREA_CACHE_MASK, block,
                                     HW_MEMSIZE, false))
            return refuse(EFAULT);
        if(reserve(true) < 0)
            return -1;
        frame = PVR_RAM_BASE + pvr_state.frame_buffers[pvr_state.view_target].frame;
    }

    /* Read the linear 32-bit scanout aperture. Only the separate texture
       uses the bank-interleaved 64-bit aperture. Keep interrupts enabled. */
    uint32_t *stage = RB_STAGING(scratch);
    const volatile uint32_t *src = (const volatile uint32_t *)frame;
    int result = 0;
    for(size_t offset = 0; offset < bytes; offset += block) {
        size_t n = bytes - offset < block ? bytes - offset : block;
        for(size_t i = 0; i < n / sizeof(*stage); ++i)
            stage[i] = *src++;
        /* Limit each mapping to the same 1 MiB span as sq_cpy(). */
        for(size_t sent = 0; sent < n; ) {
            size_t burst = n - sent;
            if(burst > 0x100000u)
                burst = 0x100000u;
            uint32_t *sq = sq_lock((uint8_t *)texture + offset + sent);
            if(!sq) {
                result = -1;
                break;
            }
            sq_fast_cpy(sq, (uint8_t *)stage + sent, burst / 32u);
            sq_wait();
            sq_unlock();
            sent += burst;
        }
        if(result < 0)
            break;
    }
    irq_disable_scoped();
    pvr_state.readback_busy = false;
    pvr_status_advance();
    return result;
}

static int start(const pvr_txr_surface_t *surface, const pvr_render_ticket_t *writer,
                 pvr_texture_heap_slot_t *slot, void *dst, size_t bytes,
                 pvr_readback_id_t *id) {
    pvr_ptr_t sampling;
    uintptr_t destination = (uintptr_t)dst;
    uintptr_t physical = destination & MEM_AREA_CACHE_MASK;

    if(!thread_context())
        return refuse(EPERM);
    if(KOS_PLATFORM_IS_NAOMI)
        return refuse(ENOTSUP);
    if(!surface || !id || !bytes || bytes != surface->byte_size ||
       ((destination | bytes | (uintptr_t)surface->vram) & 31u))
        return refuse(EINVAL);
    if((destination & ~MEM_AREA_CACHE_MASK) != MEM_AREA_P1_BASE ||
       !dc_dma_main_ram_contains(physical, bytes, HW_MEMSIZE, false))
        return refuse(EFAULT);
    uintptr_t id_addr = (uintptr_t)id & MEM_AREA_CACHE_MASK;
    if(id_addr < physical + bytes && physical < id_addr + sizeof(*id))
        return refuse(EINVAL);
    if(pvr_txr_surface_get_texture_address(surface, &sampling) < 0)
        return -1;
    /* Sampling can be biased for small VQ codebooks. Only copy storage. */
    uintptr_t offset = (uintptr_t)surface->vram - PVR_RAM_INT_BASE;
    if(offset >= 0x800000u || bytes > 0x800000u - offset)
        return refuse(ERANGE);
    if(writer) {
        pvr_render_stage_t stage;
        if(!writer->to_texture || writer->target != surface->vram ||
           !writer->width || !writer->height || writer->width > surface->width ||
           writer->height > surface->height || writer->stride != surface->width ||
           surface->mipmapped || (surface->layout != PVR_TXR_SURFACE_LINEAR &&
                                  surface->layout != PVR_TXR_SURFACE_STRIDE))
            return refuse(EINVAL);
        if(pvr_render_ticket_get_stage(writer, &stage) < 0)
            return -1;
        if(stage < PVR_RENDER_STAGE_COMPLETE)
            return refuse(EAGAIN);
    }
    if(reserve(false) < 0)
        return -1;

    /* Entire cache lines are lent. Keep potentially long cache operations
       outside the IRQ-off sections, with admission closed. */
    dcache_inval_range(destination, bytes);
    irq_disable_scoped();
    transfer.slot = slot;
    transfer.dst = destination;
    transfer.bytes = bytes;
    transfer.id = ++serial;
    if(slot)
        slot->reading = true;
    RB_REG(ASIC_ACK_A) = 1u << PD_END;
    RB_REG(ASIC_ACK_C) = (1u << (PD_ADDR & 31)) | (1u << (PD_OVER & 31));
    /* Drain both posted clears before restoring interrupts (§2.2.8). */
    (void)RB_REG(ASIC_ACK_C);
    (void)RB_REG(ASIC_ACK_C);
    transfer.ended = transfer.failed = false;
    /* Key, first and last inclusive MiB of canonical system RAM. */
    RB_REG(PDAPRO) = 0x67024040u + (HW_MEMSIZE >> 20) - 1u;
    RB_REG(PDSTAP) = PVR_RAM_BASE_64_P0 + offset;
    RB_REG(PDSTAR) = physical;
    RB_REG(PDLEN) = bytes;
    RB_REG(PDDIR) = 1;
    RB_REG(PDTSEL) = 0;
    RB_REG(PDEN) = 1;
    RB_REG(PDST) = 1;
    *id = transfer.id;
    return 0;
}

int pvr_readback_begin(const pvr_txr_surface_t *surface,
                       const pvr_render_ticket_t *writer, void *dst,
                       size_t bytes, pvr_readback_id_t *id) {
    return start(surface, writer, NULL, dst, bytes, id);
}

int pvr_texture_heap_readback_begin(pvr_texture_heap_t *heap,
                                    pvr_texture_handle_t handle,
                                    void *dst, size_t bytes,
                                    pvr_readback_id_t *id) {
    const pvr_txr_surface_t *view;
    if(!thread_context())
        return refuse(EPERM);
    if(pvr_texture_heap_pin(heap, handle, &view) < 0)
        return -1;
    if(start(view, NULL, &heap->slots[handle.slot], dst, bytes, id) < 0) {
        int error = errno;
        pvr_texture_heap_discard(heap, handle);
        return refuse(error);
    }
    return 0;
}

int pvr_readback_poll(pvr_readback_id_t id) {
    bool failed;
    if(!thread_context())
        return refuse(EPERM);
    {
        irq_disable_scoped();
        if(!id || transfer.id != id)
            return refuse(ESTALE);
        /* Neither an idle bit before the interrupt nor an interrupt with
           the engine busy gives either side back to its owner. */
        if((!transfer.ended && !transfer.failed) || (RB_REG(PDST) & 1u))
            return 0;
        RB_REG(PDEN) = 0;
        (void)RB_REG(PDEN);
        if(release_events() < 0)
            return -1;
        failed = transfer.failed;
        transfer.id = 0;
    }
    dcache_inval_range(transfer.dst, transfer.bytes);
    irq_disable_scoped();
    if(transfer.slot) {
        transfer.slot->reading = false;
        transfer.slot->pinned = false;
        transfer.slot = NULL;
    }
    pvr_state.readback_busy = false;
    pvr_status_advance();
    return failed ? refuse(EIO) : 1;
}

int pvr_readback_stop_admission(void) {
    irq_disable_scoped();
    closing = true;
    return pvr_state.readback_busy || claimed ? refuse(EBUSY) : 0;
}
