/* KallistiOS ##version##

   pvr_buffers.c
   Copyright (C) 2002, 2004 Megan Potter
   Copyright (C) 2014 Lawrence Sebald
   Copyright (C) 2026 Joseph Black
   Copyright (C) 2026 Daniel Fairchild (largest-group overflow budgeting)

 */

#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <dc/pvr.h>
#include <dc/video.h>
#include <kos/regfield.h>

#include "pvr_internal.h"
#include "pvr_multipass_layout.h"

/*

  This module handles buffer allocation for the structures that the
  TA feed into, and which the ISP/TSP read from during the scene
  rendering.

*/


/* There's quite a bit of byte vs word conversion in this file
 * these macros just help make that more readable */
#define BYTES_TO_WORDS(x) ((x) >> 2)
#define PVR_FRAME_BANK_SIZE UINT32_C(0x00400000)


/* Fill Tile Matrix buffers. This function takes a base address and sets up
   the rendering structures there. Each tile of the screen (32x32) receives
   a small buffer space. */
static void pvr_init_tile_matrix(int which, bool presort) {
    volatile pvr_ta_buffers_t   *buf;
    uint32_t      *vr;  /* Note: We're working in 4-byte pointer maths in this function */
    pvr_ta_pass_layout_t pass = { 0 };
    pvr_ta_layout_t layout;
    const pvr_ta_pass_layout_t *passes;
    const pvr_ta_layout_t *active_layout;
    uint32_t offset;
    int result;
    int i;

    vr = (uint32_t *)PVR_RAM_BASE;
    buf = pvr_state.ta_buffers + which;

    /*
        FIXME? Is this header necessary? If we're moving the tilematrix
        register to after it, how does the Dreamcast know this is here?
    */

    /* Header of zeros */
    vr += BYTES_TO_WORDS(buf->tile_matrix - PVR_REGION_HEADER_BYTES);

    for(offset = 0; offset < PVR_REGION_HEADER_BYTES; offset += 4)
        * vr++ = 0;

    if(pvr_state.multipass) {
        passes = pvr_state.multipass->passes;
        active_layout = &pvr_state.multipass->layout;
    }
    else {
        for(i = 0; i < PVR_OPB_COUNT; ++i)
            pass.opb_size[i] = pvr_state.opb_size[i];

        pass.presort = presort;
        pass.clear_depth = false;

        result = pvr_ta_layout_calculate(&layout, pvr_state.tw, pvr_state.th,
                                         &pass, 1);
        assert(result == 0);

        if(result < 0)
            return;

        passes = &pass;
        active_layout = &layout;
    }

    assert(active_layout->total_opb_size == buf->opb_size);
    assert(active_layout->region_words * sizeof(uint32_t) ==
           buf->tile_matrix_size);
    pvr_region_window_t window = pvr_state.window;
    result = pvr_ta_layout_build_window(vr, active_layout->region_words,
                                        buf->opb, active_layout, passes, &window);
    pvr_state.bank_window[which] = window;
    pvr_state.bank_presort[which] = presort;
    assert(result == 0);
}

/* Called after the previous user of this TA bank has retired. */
void pvr_prepare_window(void) {
    int bank = pvr_state.ta_target;
    const volatile pvr_region_window_t *prev = &pvr_state.bank_window[bank];
    const volatile pvr_region_window_t *next = &pvr_state.window;
    if(prev->left != next->left || prev->right != next->right ||
       prev->top != next->top || prev->bottom != next->bottom)
        pvr_init_tile_matrix(bank, pvr_state.bank_presort[bank]);
}

/* Fill all tile matrices */
void pvr_init_tile_matrices(bool presort) {
    int i;

    pvr_state.window = (pvr_region_window_t) {
        0, 0, pvr_state.tw - 1u, pvr_state.th - 1u, pvr_state.strip_lines != 0
    };
    for(i = 0; i < 2; i++)
        pvr_init_tile_matrix(i, presort);
}

void pvr_set_presort_mode(bool presort) {
    uint32_t tile_matrix;
    uint32_t *vr;
    size_t pass_count = pvr_state.multipass ?
        pvr_state.multipass->pass_count : 1;
    int x, y;

    if(presort && pvr_state.multipass) {
        for(size_t p = 0; p < pass_count; ++p) {
            if(pvr_state.multipass->passes[p].share_modifier ||
               pvr_state.multipass->passes[p].reverse_modifier) {
                errno = ENOTSUP;
                return;
            }
        }
    }

    if(__predict_false(!pvr_state.vbuf_doublebuf))
	    pvr_wait_render_done();

    pvr_state.bank_presort[pvr_state.ta_target] = presort;
    tile_matrix = pvr_state.ta_buffers[pvr_state.ta_target].tile_matrix;
    vr = (uint32_t *)PVR_RAM_BASE + BYTES_TO_WORDS(tile_matrix) + 6;

    for(x = 0; x < pvr_state.tw; x++) {
        for(y = 0; y < pvr_state.th; y++) {
            size_t pass;

            for(pass = 0; pass < pass_count; ++pass) {
                if(presort)
                    vr[0] |= BIT(29);
                else
                    vr[0] &= ~BIT(29);

                vr += PVR_REGION_WORDS_PER_ENTRY;
            }
        }
    }

    if(pvr_state.multipass) {
        size_t pass;

        for(pass = 0; pass < pass_count; ++pass)
            pvr_state.multipass->passes[pass].presort = presort;
    }
}

static void calculate_pass_masks(const pvr_ta_pass_layout_t *pass,
                                 uint32_t *enabled, uint32_t *register_mask) {
    int i;

    *enabled = 0;
    *register_mask = 0;

    for(i = 0; i < PVR_OPB_COUNT; ++i) {
        uint32_t size_code = pass->opb_size[i] / 32u;

        if(!size_code)
            continue;

        /* The 128-byte bin uses register encoding three rather than four. */
        if(size_code == 4)
            size_code = 3;

        *enabled |= BIT(i);
        *register_mask |= size_code << (4 * i);
    }
}

void pvr_activate_pass(size_t pass) {
    pvr_multipass_state_t *multipass = pvr_state.multipass;
    int i;

    assert(multipass && pass < multipass->pass_count);

    pvr_state.lists_enabled = multipass->lists_enabled[pass];
    pvr_state.list_reg_mask = multipass->list_reg_mask[pass];

    for(i = 0; i < PVR_OPB_COUNT; ++i)
        pvr_state.opb_size[i] = (int)multipass->passes[pass].opb_size[i];
}

bool pvr_registration_is_final(void) {
    return !pvr_state.multipass ||
        pvr_state.multipass->ta_pass + 1u ==
        pvr_state.multipass->pass_count;
}

volatile pvr_dma_buffers_t *pvr_pass_dma_buffer(int frame, size_t pass) {
    /* Direct registration still uses the legacy descriptors as harmless
       scratch state for common scene/status code. Only buffered multipass
       allocates pass-owned descriptors. */
    if(!pvr_state.multipass || !pvr_state.multipass->dma_buffers)
        return pvr_state.dma_buffers + frame;

    assert(frame >= 0 && frame < 2 &&
           pass < pvr_state.multipass->pass_count);
    return pvr_state.multipass->dma_buffers +
        (size_t)frame * pvr_state.multipass->pass_count + pass;
}


/* Allocate PVR buffers given a set of parameters

There's some confusion in here that is explained more fully in pvr_internal.h.

The other confusing thing is that texture ram is a 64-bit multiplexed space
rather than a copy of the flat 32-bit VRAM. So in order to maximize the
available texture RAM, the PVR structures for the two frames are broken
up and placed at 0x000000 and 0x400000.

*/
#define PVR_BACKGROUND_BYTES 96u

static int calculate_buffer_plan(const pvr_init_params_t *params,
                                 pvr_multipass_state_t *multipass,
                                 pvr_ta_pass_layout_t *pass,
                                 pvr_ta_layout_t *layout,
                                 pvr_ta_frame_layout_t *frame_layout, uint32_t lines) {
    const pvr_ta_pass_layout_t *passes;
    size_t pass_count;
    uint32_t width;
    uint32_t height;
    uint32_t tile_width;
    uint32_t tile_height;
    uint32_t bytes_per_pixel;
    uint32_t frame_size;
    int i;

    if(!params || !pass || !layout || !frame_layout || !vid_mode ||
            vid_mode->width <= 0 || vid_mode->height <= 0 ||
            params->vertex_buf_size <= 0 || params->opb_overflow_count < 0) {
        errno = EINVAL;
        return -1;
    }

    width = (uint32_t)vid_mode->width;
    height = (uint32_t)vid_mode->height;

    if(width & 31u) {
        errno = ENOTSUP;
        return -1;
    }

    tile_width = width / 32u;

    if(params->fsaa_enabled) {
        if(tile_width > UINT32_MAX / 2u) {
            errno = EOVERFLOW;
            return -1;
        }

        tile_width *= 2u;
    }

    if(height > UINT32_MAX - 31u) {
        errno = EOVERFLOW;
        return -1;
    }

    height = (height + 31u) & ~UINT32_C(31);
    tile_height = height / 32u;

    if(multipass) {
        passes = multipass->passes;
        pass_count = multipass->pass_count;
    }
    else {
        for(i = 0; i < PVR_OPB_COUNT; ++i) {
            switch(params->opb_sizes[i]) {
                case PVR_BINSIZE_0:
                case PVR_BINSIZE_8:
                case PVR_BINSIZE_16:
                case PVR_BINSIZE_32:
                    pass->opb_size[i] =
                        (uint32_t)params->opb_sizes[i] * 4u;
                    break;
                default:
                    errno = EINVAL;
                    return -1;
            }
        }

        pass->presort = !!params->autosort_disabled;
        pass->clear_depth = false;
        pass->share_modifier = false;
        pass->reverse_modifier = false;
        pass->punch_from_translucent = false;
        passes = pass;
        pass_count = 1;
    }

    if(pvr_ta_layout_calculate(layout, tile_width, tile_height,
                               passes, pass_count) < 0)
        return -1;

    if(multipass)
        multipass->layout = *layout;

    if(lines)
        height = lines;
    bytes_per_pixel = (uint32_t)vid_pmode_bpp[vid_mode->pm];

    if(!bytes_per_pixel || width > UINT32_MAX / height ||
            width * height > UINT32_MAX / bytes_per_pixel) {
        errno = EOVERFLOW;
        return -1;
    }

    frame_size = width * height * bytes_per_pixel;

    return pvr_ta_frame_layout_calculate(
        frame_layout, 0, PVR_FRAME_BANK_SIZE,
        (uint32_t)params->vertex_buf_size + PVR_BACKGROUND_BYTES, layout->total_opb_size,
        multipass && multipass->largest_overflow ?
            layout->largest_pass_opb_size : layout->total_opb_size,
        (uint32_t)params->opb_overflow_count, layout->region_words,
        frame_size);
}

int pvr_buffers_validate(const pvr_init_params_t *params,
                         pvr_multipass_state_t *multipass, uint32_t lines) {
    pvr_ta_pass_layout_t pass;
    pvr_ta_layout_t layout;
    pvr_ta_frame_layout_t frame_layout;

    return calculate_buffer_plan(params, multipass, &pass, &layout,
                                 &frame_layout, lines);
}

int pvr_allocate_buffers(const pvr_init_params_t *params,
                         pvr_multipass_state_t *multipass) {
    volatile pvr_ta_buffers_t   *buf;
    volatile pvr_frame_buffers_t    *fbuf;
    pvr_ta_pass_layout_t pass;
    pvr_ta_layout_t layout;
    pvr_ta_frame_layout_t frame_layout;
    uint32_t bank_usage;
    int i, j;

    if(calculate_buffer_plan(params, multipass, &pass, &layout,
                             &frame_layout, pvr_state.scanout_lines) < 0)
        return -1;

    /* Set screen sizes; pvr_init has ensured that we have a valid mode
       and all that by now, so we can freely dig into the vid_mode
       structure here. */
    pvr_state.w = vid_mode->width;
    pvr_state.h = (int)(layout.tile_height * 32u);
    pvr_state.tw = (int)layout.tile_width;
    pvr_state.th = (int)layout.tile_height;

    pvr_state.tsize_const = ((pvr_state.th - 1) << 16)
                            | ((pvr_state.tw - 1) << 0);

    /* Set clipping parameters */
    pvr_state.zclip = 0.0001f;
    pvr_state.pclip_left = 0;
    pvr_state.pclip_right = vid_mode->width - 1;
    pvr_state.pclip_top = 0;
    pvr_state.pclip_bottom = vid_mode->height - 1;
    pvr_state.pclip_x = (pvr_state.pclip_right << 16) | (pvr_state.pclip_left);
    pvr_state.pclip_y = (pvr_state.pclip_bottom << 16) | (pvr_state.pclip_top);
    pvr_state.next_pclip_left = pvr_state.pclip_left;
    pvr_state.next_pclip_right = pvr_state.pclip_right;
    pvr_state.next_pclip_top = pvr_state.pclip_top;
    pvr_state.next_pclip_bottom = pvr_state.pclip_bottom;
    pvr_state.next_pclip_x = pvr_state.pclip_x;
    pvr_state.next_pclip_y = pvr_state.pclip_y;
    pvr_state.curr_pclip_x = pvr_state.pclip_x;
    pvr_state.curr_pclip_y = pvr_state.pclip_y;

    /* The shared overflow area grows toward increasing addresses. */
    if(multipass) {
        size_t pass_index;

        for(pass_index = 0; pass_index < multipass->pass_count;
                ++pass_index) {
            calculate_pass_masks(&multipass->passes[pass_index],
                                 &multipass->lists_enabled[pass_index],
                                 &multipass->list_reg_mask[pass_index]);
        }

        pvr_activate_pass(0);
    }
    else {
        uint32_t enabled;
        uint32_t register_mask;

        calculate_pass_masks(&pass, &enabled, &register_mask);
        pvr_state.lists_enabled = enabled;
        pvr_state.list_reg_mask = register_mask;

        for(i = 0; i < PVR_OPB_COUNT; ++i)
            pvr_state.opb_size[i] = (int)pass.opb_size[i];
    }

    /* Initialize each buffer set */
    for(i = 0; i < 2; i++) {
        const uint32_t bank_base = (uint32_t)i * PVR_FRAME_BANK_SIZE;

        if(pvr_ta_frame_layout_calculate(
                &frame_layout, bank_base, PVR_FRAME_BANK_SIZE,
                (uint32_t)params->vertex_buf_size + PVR_BACKGROUND_BYTES, layout.total_opb_size,
                multipass && multipass->largest_overflow ?
                    layout.largest_pass_opb_size : layout.total_opb_size,
                (uint32_t)params->opb_overflow_count, layout.region_words,
                frame_layout.frame_size) < 0)
            return -1;

        /* Select a pvr_buffers_t. Note that there's no good reason
           to allocate the frame buffers at the same time as the TA
           buffers except that it's handy to do it all in one place. */
        buf = pvr_state.ta_buffers + i;
        fbuf = pvr_state.frame_buffers + i;

        /* Vertex buffer */
        buf->vertex = frame_layout.vertex;
        buf->vertex_size = frame_layout.vertex_size - PVR_BACKGROUND_BYTES;

        /* Object Pointer Blocks */
        buf->opb = frame_layout.opb;
        buf->opb_size = frame_layout.opb_size;

        /* Match the programmed limit to this bank's checked allocation. */
        buf->opb_end = frame_layout.opb_end;

        /* Set up the opb pointers to each section */
        for(j = 0; j < PVR_OPB_COUNT; j++) {
            buf->opb_addresses[j] = buf->opb +
                layout.list_opb_offset[0][j];
        }

        buf->tile_matrix = frame_layout.tile_matrix;
        buf->tile_matrix_size = frame_layout.tile_matrix_size;

        /* Output buffer */
        fbuf->frame = frame_layout.frame;
        fbuf->frame_size = frame_layout.frame_size;
    }

    /* The 32-bit frame-bank usage maps to twice as much linear 64-bit VRAM. */
    bank_usage = frame_layout.bank_end - PVR_FRAME_BANK_SIZE;
    pvr_state.texture_base = bank_usage * 2u;

#if 0
    dbglog(DBG_KDEBUG, "pvr: initialized PVR buffers:\n");
    dbglog(DBG_KDEBUG, "  texture RAM begins at %08lx\n", pvr_state.texture_base);

    for(i = 0; i < 2; i++) {
        buf = pvr_state.ta_buffers + i;
        fbuf = pvr_state.frame_buffers + i;
        dbglog(DBG_KDEBUG, "  vertex/vertex_size: %08lx/%08lx\n", buf->vertex, buf->vertex_size);
        dbglog(DBG_KDEBUG, "  opb base/opb_size: %08lx/%08lx\n", buf->opb, buf->opb_size);
        dbglog(DBG_KDEBUG, "  opbs per type: %08lx %08lx %08lx %08lx %08lx\n",
               buf->opb_type[0],
               buf->opb_type[1],
               buf->opb_type[2],
               buf->opb_type[3],
               buf->opb_type[4]);
        dbglog(DBG_KDEBUG, "  tile_matrix/tile_matrix_size: %08lx/%08lx\n", buf->tile_matrix, buf->tile_matrix_size);
        dbglog(DBG_KDEBUG, "  frame/frame_size: %08lx/%08lx\n", fbuf->frame, fbuf->frame_size);
    }

    dbglog(DBG_KDEBUG, "  list_mask %08lx\n", pvr_state.list_reg_mask);
    dbglog(DBG_KDEBUG, "  w/h = %d/%d, tw/th = %d/%d\n", pvr_state.w, pvr_state.h,
           pvr_state.tw, pvr_state.th);
    dbglog(DBG_KDEBUG, "  zclip %08lx\n", *((uint32_t *)&pvr_state.zclip));
    dbglog(DBG_KDEBUG, "  pclip_left/right %08lx/%08lx\n", pvr_state.pclip_left, pvr_state.pclip_right);
    dbglog(DBG_KDEBUG, "  pclip_top/bottom %08lx/%08lx\n", pvr_state.pclip_top, pvr_state.pclip_bottom);
    dbglog(DBG_KDEBUG, "  lists_enabled %08lx\n", pvr_state.lists_enabled);
    dbglog(DBG_KDEBUG, "Free texture memory: %ld bytes\n",
           0x800000 - pvr_state.texture_base);
#endif  /* !NDEBUG */

    return 0;
}
