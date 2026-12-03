/* KallistiOS ##version##
   Copyright (C) 2026 Joseph Black

   Compare two simultaneously sampled VQ views of one physical book
   against independently backed reference textures. */

#include <assert.h>
#include <stdalign.h>
#include <stdio.h>
#include <string.h>
#include <kos.h>

KOS_INIT_FLAGS(INIT_DEFAULT);

enum {
    SIDE = 32, ENTRIES = 64, BOOK = 8 * ENTRIES, MAP = SIDE * SIDE / 4,
    PREFIX = 2048 - BOOK, SHARED = BOOK + 2 * MAP,
    RTT_W = SIDE * 2, RTT_H = SIDE,
};

static alignas(32) uint8_t shared[SHARED], control[2][BOOK + MAP];
static alignas(32) uint16_t expected[RTT_W * RTT_H], actual[RTT_W * RTT_H];

static unsigned morton(unsigned x, unsigned y) {
    unsigned addr = 0;
    for (unsigned bit = 0; bit < 4; ++bit) {
        addr |= ((y >> bit) & 1u) << (2 * bit);
        addr |= ((x >> bit) & 1u) << (2 * bit + 1);
    }
    return addr;
}

static void make_assets(void) {
    for (unsigned k = 0; k < ENTRIES; ++k)
        for (unsigned t = 0; t < 4; ++t) {
            unsigned rgb = (((k + t * 7) & 31) << 11) |
                (((k * 9 + t * 11) & 63) << 5) | ((k * 3 + t * 17) & 31);
            shared[k * 8 + t * 2] = rgb & 255;
            shared[k * 8 + t * 2 + 1] = rgb >> 8;
        }
    for (unsigned i = 0; i < 2; ++i) {
        memcpy(control[i], shared, BOOK);
        for (unsigned y = 0; y < 16; ++y)
            for (unsigned x = 0; x < 16; ++x) {
                unsigned j = morton(x, y);
                unsigned code = (x + (i ? 5 : 3) * y + i * 23) & 63;
                control[i][BOOK + j] = 192 + code;
                shared[BOOK + i * MAP + j] = (i ? 160 : 192) + code;
            }
    }
}

static void draw_half(const pvr_txr_surface_t *surface, unsigned half,
                      pvr_filter_mode_t filter) {
    pvr_ptr_t address;
    pvr_poly_cxt_t cxt;
    alignas(32) pvr_poly_hdr_t hdr;
    float x = half * SIDE;
    alignas(32) pvr_vertex_t v[4] = {
        { .flags=PVR_CMD_VERTEX, .x=x, .y=0, .z=1, .u=0, .v=0, .argb=0xffffffff },
        { .flags=PVR_CMD_VERTEX, .x=x+SIDE, .y=0, .z=1, .u=1, .v=0, .argb=0xffffffff },
        { .flags=PVR_CMD_VERTEX, .x=x, .y=SIDE, .z=1, .u=0, .v=1, .argb=0xffffffff },
        { .flags=PVR_CMD_VERTEX_EOL, .x=x+SIDE, .y=SIDE, .z=1, .u=1, .v=1, .argb=0xffffffff },
    };
    assert(pvr_txr_surface_get_texture_address(surface, &address) == 0);
    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, pvr_txr_surface_pvr_format(surface),
                     SIDE, SIDE, address, filter);
    cxt.gen.culling = PVR_CULLING_NONE;
    pvr_poly_compile(&hdr, &cxt);
    assert(pvr_prim(&hdr, sizeof(hdr)) == 0);
    assert(pvr_prim(v, sizeof(v)) == 0);
}

static void capture(const pvr_txr_surface_t *rtt, const pvr_txr_surface_t pair[2],
                    pvr_filter_mode_t filter, uint16_t *result) {
    pvr_render_ticket_t ticket;
    assert(pvr_wait_ready() == 0);
    assert(pvr_txr_surface_begin_render(rtt, RTT_W, RTT_H) == 0);
    assert(pvr_list_begin(PVR_LIST_OP_POLY) == 0);
    draw_half(&pair[0], 0, filter);
    draw_half(&pair[1], 1, filter);
    assert(pvr_list_finish() == 0);
    assert(pvr_scene_finish_tracked(&ticket) == 0);
    assert(ticket.target == rtt->vram);
    assert(pvr_render_ticket_wait(&ticket, PVR_RENDER_STAGE_COMPLETE, 1000) == 0);
    assert(pvr_txr_surface_readback(rtt, result, sizeof(actual)) == 0);
}

int main(void) {
    pvr_txr_surface_t private[2], views[2], rtt;
    vid_set_mode(DM_640x480, PM_RGB565);
    assert(pvr_init_defaults() == 0);
    pvr_set_bg_color(0, 0, 0);
    make_assets();

    /* Keep the unused nominal prefix reserved for this standalone test. */
    pvr_ptr_t owner = pvr_mem_malloc(PREFIX + SHARED);
    assert(owner);
    pvr_ptr_t book = (uint8_t *)owner + PREFIX;
    pvr_txr_load(shared, book, sizeof(shared));
    for (unsigned i = 0; i < 2; ++i) {
        assert(pvr_txr_surface_bind_vq(&views[i], book, BOOK + (i + 1) * MAP,
            SIDE, SIDE, PVR_TXR_SURFACE_RGB565, ENTRIES + i * MAP / 8, false) == 0);
        assert(pvr_txr_surface_get_vq_index_base(&views[i]) == (i ? 160 : 192));
        assert(pvr_txr_surface_alloc_vq(&private[i], SIDE, SIDE,
            PVR_TXR_SURFACE_RGB565, ENTRIES, false) == 0);
        assert(pvr_txr_surface_upload(&private[i], control[i], sizeof(control[i]),
            PVR_TXR_TRANSFER_SQ) == 0);
    }
    assert(pvr_txr_surface_alloc(&rtt, RTT_W, RTT_H,
        PVR_TXR_SURFACE_RGB565, PVR_TXR_SURFACE_LINEAR, false) == 0);
    const pvr_filter_mode_t filters[] = {PVR_FILTER_NEAREST, PVR_FILTER_BILINEAR};
    for (unsigned f = 0; f < 2; ++f) {
        capture(&rtt, private, filters[f], expected);
        capture(&rtt, views, filters[f], actual);
        unsigned different = 0, nonzero[2] = {0};
        for (unsigned y = 0; y < RTT_H; ++y)
            for (unsigned x = 0; x < SIDE; ++x) {
                unsigned p = y * RTT_W + x;
                different += expected[p] != expected[p + SIDE];
                nonzero[0] += expected[p] != 0;
                nonzero[1] += expected[p + SIDE] != 0;
            }
        assert(different > 256 && nonzero[0] > 256 && nonzero[1] > 256);
        size_t mismatches = 0;
        for (unsigned i = 0; i < RTT_W * RTT_H; ++i)
            mismatches += expected[i] != actual[i];
        printf("shared VQ %s: %zu differences / %u pixels\n",
               f ? "bilinear" : "nearest", mismatches, RTT_W * RTT_H);
        assert(mismatches == 0);
    }
    pvr_txr_surface_release(&rtt);
    for (unsigned i = 0; i < 2; ++i) {
        pvr_txr_surface_release(&views[i]);
        pvr_txr_surface_release(&private[i]);
    }
    pvr_mem_free(owner);
    assert(pvr_shutdown() == 0);
    return 0;
}
