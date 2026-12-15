/* KallistiOS ##version##
   Copyright (C) 2026 Joseph Black

   Compare two simultaneously sampled VQ views of one physical book
   against independently backed reference textures. */

#include <assert.h>
#include <errno.h>
#include <stdalign.h>
#include <stdio.h>
#include <string.h>
#include <kos.h>
#include "vq_shared_dc.h"

KOS_INIT_FLAGS(INIT_DEFAULT);

enum {
    SIDE = 32, ENTRIES = 64, BOOK = 8 * ENTRIES, MAP = SIDE * SIDE / 4,
    SHARED = BOOK + 2 * MAP,
    RTT_W = SIDE * 2, RTT_H = SIDE,
};

static alignas(32) uint8_t control[2][BOOK + MAP];
static alignas(32) uint16_t expected[RTT_W * RTT_H], actual[RTT_W * RTT_H];

static unsigned lit(const uint16_t *pixels) {
    unsigned n = 0;
    for (unsigned i = 0; i < RTT_W * RTT_H; ++i)
        n += pixels[i] != 0;
    return n;
}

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
            control[0][k * 8 + t * 2] = rgb & 255;
            control[0][k * 8 + t * 2 + 1] = rgb >> 8;
        }
    memcpy(control[1], control[0], BOOK);
    for (unsigned i = 0; i < 2; ++i) {
        for (unsigned y = 0; y < 16; ++y)
            for (unsigned x = 0; x < 16; ++x) {
                unsigned j = morton(x, y);
                unsigned code = (x + (i ? 5 : 3) * y + i * 23) & 63;
                control[i][BOOK + j] = 192 + code;
            }
    }
}

static void draw_half(const vq_shared_dc_view_t *view, unsigned half,
                      pvr_filter_mode_t filter) {
    pvr_poly_cxt_t cxt;
    alignas(32) pvr_poly_hdr_t hdr;
    float x = half * SIDE;
    alignas(32) pvr_vertex_t v[4] = {
        { .flags=PVR_CMD_VERTEX, .x=x, .y=0, .z=1, .u=0, .v=0, .argb=0xffffffff },
        { .flags=PVR_CMD_VERTEX, .x=x+SIDE, .y=0, .z=1, .u=1, .v=0, .argb=0xffffffff },
        { .flags=PVR_CMD_VERTEX, .x=x, .y=SIDE, .z=1, .u=0, .v=1, .argb=0xffffffff },
        { .flags=PVR_CMD_VERTEX_EOL, .x=x+SIDE, .y=SIDE, .z=1, .u=1, .v=1, .argb=0xffffffff },
    };
    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, view->format,
                     view->width, view->height, view->address, filter);
    cxt.gen.culling = PVR_CULLING_NONE;
    pvr_poly_compile(&hdr, &cxt);
    assert(pvr_prim(&hdr, sizeof(hdr)) == 0);
    assert(pvr_prim(v, sizeof(v)) == 0);
}

static void capture(const pvr_txr_surface_t *rtt, const pvr_txr_surface_t pair[2],
                    vq_shared_dc_t *group, pvr_filter_mode_t filter,
                    uint16_t *result) {
    pvr_render_ticket_t ticket;
    assert(pvr_wait_ready() == 0);
    assert(pvr_txr_surface_begin_render(rtt, RTT_W, RTT_H) == 0);
    assert(pvr_list_begin(PVR_LIST_OP_POLY) == 0);
    vq_shared_dc_view_t views[2];
    for (unsigned i = 0; i < 2; ++i) {
        if (group)
            assert(vq_shared_dc_sample(group, i, &views[i]) == 0);
        else {
            pvr_ptr_t address;
            assert(pvr_txr_surface_get_texture_address(&pair[i], &address) == 0);
            views[i] = (vq_shared_dc_view_t){address, SIDE, SIDE,
                        pvr_txr_surface_pvr_format(&pair[i])};
        }
        draw_half(&views[i], i, filter);
    }
    assert(pvr_list_finish() == 0);
    if (group) {
        assert(vq_shared_dc_close(&group) == -EBUSY && group);
        assert(vq_shared_dc_finish(&group, 1, &ticket) == 0);
        assert(vq_shared_dc_sample(group, 0, &views[0]) == -EBUSY);
    }
    else
        assert(pvr_scene_finish_tracked(&ticket) == 0);
    assert(ticket.target == rtt->vram);
    assert(pvr_render_ticket_wait(&ticket, PVR_RENDER_STAGE_COMPLETE, 1000) == 0);
    if (group)
        assert(vq_shared_dc_retire(group) == 0);
    /* The Flycast OpenGL readback can trail the guest IRQ. This is a
       capture-only synchronization window, not a lifetime rule. The
       swapped-image control below still checks that the image is fresh. */
    vid_waitvbl();
    vid_waitvbl();
    assert(pvr_txr_surface_readback(rtt, result, sizeof(actual)) == 0);
}

int main(void) {
    pvr_txr_surface_t private[2], rtt;
    vid_set_mode(DM_640x480, PM_RGB565);
    assert(pvr_init_defaults() == 0);
    pvr_set_bg_color(0, 0, 0);
    make_assets();

    vq_texture_t inputs[2];
    const vq_texture_t *sources[2] = {&inputs[0], &inputs[1]};
    for (unsigned i = 0; i < 2; ++i) {
        inputs[i] = (vq_texture_t){.data=control[i], .bytes=BOOK+MAP,
            .codebook_bytes=BOOK, .index_base=256-ENTRIES, .entries=ENTRIES,
            .format=VQ_RGB565, .width=SIDE, .height=SIDE, .levels=1};
    }
    vq_shared_t asset = {0};
    vq_shared_dc_t *owner = NULL;
    assert(vq_shared_pack_exact(sources, 2, &asset) == 0);
    assert(asset.bytes == SHARED && asset.entries == ENTRIES);
    assert(vq_shared_dc_open(&owner, &asset) == 0);
    size_t reserved = vq_shared_dc_reserved_bytes(owner);
    vq_shared_free(&asset);
    for (unsigned i = 0; i < 2; ++i) {
        assert(pvr_txr_surface_alloc_vq(&private[i], SIDE, SIDE,
            PVR_TXR_SURFACE_RGB565, ENTRIES, false) == 0);
        assert(pvr_txr_surface_upload(&private[i], control[i], sizeof(control[i]),
            PVR_TXR_TRANSFER_CPU) == 0);
    }
    assert(pvr_txr_surface_alloc(&rtt, RTT_W, RTT_H,
        PVR_TXR_SURFACE_RGB565, PVR_TXR_SURFACE_LINEAR, false) == 0);
    const pvr_filter_mode_t filters[] = {PVR_FILTER_NEAREST, PVR_FILTER_BILINEAR};
    const pvr_txr_surface_t swapped[] = {private[1], private[0]};
    /* Initialize the RTT path before collecting evidence. The installed
       emulator can return untouched VRAM on the first cold capture. */
    capture(&rtt, swapped, NULL, PVR_FILTER_NEAREST, actual);
    bool pass = true;
    for (unsigned f = 0; f < 2; ++f) {
        capture(&rtt, private, NULL, filters[f], expected);
        capture(&rtt, NULL, owner, filters[f], actual);
        unsigned different = 0, nonzero[2] = {0};
        for (unsigned y = 0; y < RTT_H; ++y)
            for (unsigned x = 0; x < SIDE; ++x) {
                unsigned p = y * RTT_W + x;
                different += expected[p] != expected[p + SIDE];
                nonzero[0] += expected[p] != 0;
                nonzero[1] += expected[p + SIDE] != 0;
            }
        size_t mismatches = 0;
        for (unsigned i = 0; i < RTT_W * RTT_H; ++i)
            mismatches += expected[i] != actual[i];
        printf("shared VQ %s: %zu differences / %u pixels, lit %u/%u, first %04x/%04x\n",
               f ? "bilinear" : "nearest", mismatches, RTT_W * RTT_H,
               lit(expected), lit(actual), expected[0], actual[0]);
        pass &= mismatches == 0 && different > 256 && nonzero[0] > 256 && nonzero[1] > 256;

        /* Place a different image in the same target, then produce
           the original image again. Equality alone cannot rule out
           stale readback from a reused target. */
        capture(&rtt, swapped, NULL, filters[f], actual);
        size_t changed = 0, wrong_order = 0;
        for (unsigned y = 0; y < RTT_H; ++y)
            for (unsigned x = 0; x < RTT_W; ++x) {
                unsigned row = y * RTT_W;
                changed += actual[row + x] != expected[row + x];
                wrong_order += actual[row + x] != expected[row + (x ^ SIDE)];
            }
        capture(&rtt, NULL, owner, filters[f], actual);
        bool recovered = !memcmp(expected, actual, sizeof(actual));
        printf("shared VQ stale-read control: %zu changed, %zu wrong order, recovery %s\n",
               changed, wrong_order, recovered ? "exact" : "different");
        pass &= changed > 512 && !wrong_order && recovered;
    }
    pvr_txr_surface_release(&rtt);
    for (unsigned i = 0; i < 2; ++i)
        pvr_txr_surface_release(&private[i]);
    assert(vq_shared_dc_close(&owner) == 0 && !owner);
    assert(pvr_shutdown() == 0);
    printf("shared VQ %s (payload %u, reserved %zu)\n", pass ? "PASS" : "FAIL", SHARED, reserved);
    fflush(stdout);
    vid_set_mode(DM_640x480, PM_RGB565);
    vid_clear(0, 0, 0);
    bfont_draw_str(vram_s + 208 * 640 + 32, 640, 1,
                   pass ? "Shared VQ: PASS - nearest and bilinear" : "Shared VQ: FAIL - see serial output");
    bfont_draw_str(vram_s + 246 * 640 + 32, 640, 1, "Press START to exit");
    for (;;) {
        maple_device_t *device = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
        cont_state_t *pad = device ? maple_dev_status(device) : NULL;
        if (pad && (pad->buttons & CONT_START))
            break;
        thd_sleep(20);
    }
    return pass ? 0 : 1;
}
