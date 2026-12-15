/* KallistiOS ##version##

   pvr_multipass_layout.c
   Copyright (C) 2026 Joseph Black
   Copyright (C) 2026 Daniel Fairchild (tile-restart and overflow behavior)
*/

#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pvr_multipass_layout.h"

#define PVR_REGION_EMPTY_POINTER UINT32_C(0x80000000)
#define PVR_REGION_LAST          (UINT32_C(1) << 31)
#define PVR_REGION_KEEP_DEPTH    (UINT32_C(1) << 30)
#define PVR_REGION_PRESORT       (UINT32_C(1) << 29)
#define PVR_REGION_KEEP_TILE     (UINT32_C(1) << 28)
#define PVR_REGION_VRAM_LIMIT    UINT32_C(0x01000000)
#define PVR_BUFFER_ALIGNMENT     UINT32_C(128)

static bool opb_size_valid(uint32_t size) {
    return size == 0 || size == 32 || size == 64 || size == 128;
}

static bool add_u32(uint32_t lhs, uint32_t rhs, uint32_t *result) {
    if(rhs > UINT32_MAX - lhs)
        return false;

    *result = lhs + rhs;
    return true;
}

static bool multiply_u32(uint32_t lhs, uint32_t rhs, uint32_t *result) {
    if(lhs && rhs > UINT32_MAX / lhs)
        return false;

    *result = lhs * rhs;
    return true;
}

static bool align_u32(uint32_t value, uint32_t alignment, uint32_t *result) {
    const uint32_t mask = alignment - 1u;

    if(value > UINT32_MAX - mask)
        return false;

    *result = (value + mask) & ~mask;
    return true;
}

int pvr_scanout_plan(unsigned height, unsigned strip, unsigned pal,
                     uint32_t *storage_lines, uint16_t *scale) {
    if(!height || !storage_lines || !scale ||
       (strip && ((strip & 31u) || strip > 31u * 32u ||
                  height % (2u * strip) || pal)) ||
       (pal && ((height != 240 && height != 480) ||
                pal <= height || pal > height + height / 6 ||
                (pal - height) % (height / 30)))) {
        errno = EINVAL;
        return -1;
    }
    *storage_lines = strip ? strip : pal;
    /* Round up the source step so the scaler cannot produce an extra row. */
    *scale = pal ? (uint16_t)((1024u * height + pal - 1u) / pal) : 1024u;
    return 0;
}

int pvr_ta_layout_calculate(pvr_ta_layout_t *layout, uint32_t tile_width,
                            uint32_t tile_height,
                            const pvr_ta_pass_layout_t *passes,
                            size_t pass_count) {
    uint32_t tile_count;
    uint32_t total_opb_size = 0;
    size_t pass;

    if(!layout || !passes || !tile_width || tile_width > 40 ||
            !tile_height || tile_height > 15 || !pass_count ||
            pass_count > PVR_MULTIPASS_MAX_PASSES) {
        errno = EINVAL;
        return -1;
    }

    if(!multiply_u32(tile_width, tile_height, &tile_count)) {
        errno = EOVERFLOW;
        return -1;
    }

    *layout = (pvr_ta_layout_t) {
        .tile_width = tile_width,
        .tile_height = tile_height,
        .tile_count = tile_count,
        .pass_count = pass_count
    };

    for(pass = 0; pass < pass_count; ++pass) {
        uint32_t pass_opb_size = 0;
        bool any_list = false;
        size_t list;

        layout->pass_opb_offset[pass] = total_opb_size;

        /* Region-pointer reuse only: never silently discard a separately
           allocated TR modifier list or apply it in presort mode. */
        if(passes[pass].share_modifier && (passes[pass].presort ||
                !passes[pass].opb_size[1] || !passes[pass].opb_size[2] ||
                passes[pass].opb_size[3])) {
            errno = EINVAL;
            return -1;
        }

        if((passes[pass].reverse_modifier &&
            (passes[pass].presort || !passes[pass].opb_size[0] ||
             !passes[pass].opb_size[3] || passes[pass].opb_size[1])) ||
           (passes[pass].punch_from_translucent &&
            (!passes[pass].opb_size[2] || passes[pass].opb_size[4]))) {
            errno = EINVAL;
            return -1;
        }

        for(list = 0; list < 5; ++list) {
            uint32_t list_opb_size;

            if(!opb_size_valid(passes[pass].opb_size[list])) {
                errno = EINVAL;
                return -1;
            }

            layout->list_opb_offset[pass][list] = pass_opb_size;
            any_list |= passes[pass].opb_size[list] != 0;

            if(!multiply_u32(passes[pass].opb_size[list], tile_count,
                             &list_opb_size) ||
                    !add_u32(pass_opb_size, list_opb_size,
                             &pass_opb_size)) {
                errno = EOVERFLOW;
                return -1;
            }
        }

        if(!any_list) {
            errno = EINVAL;
            return -1;
        }

        layout->pass_opb_size[pass] = pass_opb_size;
        /* Daniel Fairchild (KallistiOS PR #1594) budgets overflow in units
           of the largest pass, independently of the sum of initial bins. */
        if(pass_opb_size > layout->largest_pass_opb_size)
            layout->largest_pass_opb_size = pass_opb_size;

        if(!add_u32(total_opb_size, pass_opb_size, &total_opb_size)) {
            errno = EOVERFLOW;
            return -1;
        }
    }

    layout->total_opb_size = total_opb_size;

    if(pass_count > (SIZE_MAX / PVR_REGION_WORDS_PER_ENTRY) / tile_count) {
        errno = EOVERFLOW;
        return -1;
    }

    layout->region_words = PVR_REGION_WORDS_PER_ENTRY +
        PVR_REGION_WORDS_PER_ENTRY * pass_count * tile_count;

    return 0;
}

int pvr_ta_layout_build_regions(uint32_t *regions, size_t capacity_words,
                                uint32_t opb_base,
                                const pvr_ta_layout_t *layout,
                                const pvr_ta_pass_layout_t *passes) {
    return pvr_ta_layout_build_window(regions, capacity_words, opb_base,
                                      layout, passes, NULL);
}

int pvr_ta_layout_build_window(uint32_t *regions, size_t capacity_words,
                               uint32_t opb_base, const pvr_ta_layout_t *layout,
                               const pvr_ta_pass_layout_t *passes,
                               const pvr_region_window_t *window) {
    uint32_t *cursor = regions;

    if(!regions || !layout || !passes ||
            !layout->pass_count ||
            layout->pass_count > PVR_MULTIPASS_MAX_PASSES ||
            capacity_words < layout->region_words || (opb_base & 3u) ||
            opb_base >= PVR_REGION_VRAM_LIMIT ||
            layout->total_opb_size > PVR_REGION_VRAM_LIMIT - opb_base) {
        errno = EINVAL;
        return -1;
    }

    const pvr_region_window_t full = {
        0, 0, layout->tile_width - 1, layout->tile_height - 1, false
    };
    if(!window)
        window = &full;
    if(window->left > window->right || window->top > window->bottom ||
       window->right >= layout->tile_width || window->bottom >= layout->tile_height) {
        errno = EINVAL;
        return -1;
    }

    /* The leading empty region is retained for byte-for-byte compatibility
       with the established KOS one-pass region array. */
    cursor[0] = PVR_REGION_KEEP_TILE;
    cursor[1] = PVR_REGION_EMPTY_POINTER;
    cursor[2] = PVR_REGION_EMPTY_POINTER;
    cursor[3] = PVR_REGION_EMPTY_POINTER;
    cursor[4] = PVR_REGION_EMPTY_POINTER;
    cursor[5] = PVR_REGION_EMPTY_POINTER;
    cursor += PVR_REGION_WORDS_PER_ENTRY;

    /* KOS has historically stored columns first. Region order is independent
       of the OPB tile number, which remains row-major in each list pointer. */
    const bool horizontal = window->horizontal;
    uint32_t last = horizontal ? window->bottom : window->right;
    uint32_t end = horizontal ? window->right : window->bottom;
    for(uint32_t a = horizontal ? window->top : window->left; a <= last; ++a) {
        for(uint32_t b = horizontal ? window->left : window->top; b <= end; ++b) {
            const uint32_t x = horizontal ? b : a, y = horizontal ? a : b;
            const uint32_t tile = layout->tile_width * y + x;
            size_t pass;

            for(pass = 0; pass < layout->pass_count; ++pass) {
                uint32_t control = (y << 8) | (x << 2);
                size_t list;

                /* Daniel Fairchild's Dreamcast tests (KallistiOS #1594):
                   bit 28 suppresses writeout; it cannot preserve old color
                   if bit 30 restarts this entry from the background plane. */
                if(pass && !passes[pass].clear_depth)
                    control |= PVR_REGION_KEEP_DEPTH;

                if(passes[pass].presort)
                    control |= PVR_REGION_PRESORT;

                if(pass + 1 < layout->pass_count)
                    control |= PVR_REGION_KEEP_TILE;

                if(x == window->right && y == window->bottom &&
                        pass + 1 == layout->pass_count)
                    control |= PVR_REGION_LAST;

                cursor[0] = control;

                for(list = 0; list < 5; ++list) {
                    if(!passes[pass].opb_size[list]) {
                        cursor[list + 1] = PVR_REGION_EMPTY_POINTER;
                    }
                    else {
                        cursor[list + 1] = opb_base +
                            layout->pass_opb_offset[pass] +
                            layout->list_opb_offset[pass][list] +
                            passes[pass].opb_size[list] * tile;
                    }
                }

                if(passes[pass].share_modifier)
                    cursor[4] = cursor[2]; /* TR modifier -> same tile's OP modifier */

                if(passes[pass].reverse_modifier)
                    cursor[2] = cursor[4];
                if(passes[pass].punch_from_translucent)
                    cursor[5] = cursor[3];

                cursor += PVR_REGION_WORDS_PER_ENTRY;
            }
        }
    }

    return 0;
}

int pvr_ta_frame_layout_calculate(pvr_ta_frame_layout_t *frame_layout,
                                  uint32_t bank_base, uint32_t bank_size,
                                  uint32_t vertex_size,
                                  uint32_t total_opb_size,
                                  uint32_t overflow_unit,
                                  uint32_t opb_overflow_count,
                                  size_t region_words,
                                  uint32_t frame_size) {
    uint32_t bank_limit;
    uint32_t overflow_bytes;
    uint32_t opb_allocation;
    uint32_t region_bytes;
    uint32_t cursor;

    if(!frame_layout || !bank_size || !vertex_size || !total_opb_size ||
            !overflow_unit || overflow_unit > total_opb_size ||
            !region_words || !frame_size ||
            region_words > UINT32_MAX / sizeof(uint32_t)) {
        errno = EINVAL;
        return -1;
    }

    if(!add_u32(bank_base, bank_size, &bank_limit) ||
            !multiply_u32(overflow_unit, opb_overflow_count, &overflow_bytes) ||
            !add_u32(total_opb_size, overflow_bytes, &opb_allocation)) {
        errno = EOVERFLOW;
        return -1;
    }

    region_bytes = (uint32_t)(region_words * sizeof(uint32_t));
    *frame_layout = (pvr_ta_frame_layout_t) {
        .vertex = bank_base,
        .vertex_size = vertex_size,
        .opb_size = total_opb_size,
        .tile_matrix_size = region_bytes,
        .frame_size = frame_size
    };

    if(!add_u32(bank_base, vertex_size, &cursor) ||
            !align_u32(cursor, PVR_BUFFER_ALIGNMENT, &cursor))
        goto overflow;

    frame_layout->opb = cursor;

    if(!add_u32(cursor, opb_allocation, &cursor) ||
            !align_u32(cursor, PVR_BUFFER_ALIGNMENT, &cursor))
        goto overflow;

    if(!add_u32(cursor, PVR_REGION_HEADER_BYTES,
                &frame_layout->tile_matrix) ||
            !add_u32(frame_layout->tile_matrix, region_bytes, &cursor) ||
            !align_u32(cursor, PVR_BUFFER_ALIGNMENT, &cursor))
        goto overflow;

    frame_layout->opb_end = frame_layout->opb + opb_allocation;
    frame_layout->frame = cursor;

    if(!add_u32(cursor, frame_size, &cursor) ||
            !align_u32(cursor, PVR_BUFFER_ALIGNMENT, &cursor))
        goto overflow;

    if(cursor > bank_limit) {
        errno = ENOSPC;
        return -1;
    }

    frame_layout->bank_end = cursor;
    return 0;

overflow:
    errno = EOVERFLOW;
    return -1;
}
