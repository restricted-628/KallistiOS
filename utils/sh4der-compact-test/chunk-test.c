/* KallistiOS ##version##
   Copyright (C) 2026 Joseph Black. Compact cache to RAM and PAL4 upload. */
#ifdef __DREAMCAST__
#include <kos.h>
#include <sh4der_kos_transfer.h>
#endif
#include <sh4der_kos_chunk.h>
#include <assert.h>
#include <errno.h>
#include <math.h>
#include <stdalign.h>
#include <stdio.h>
#include <string.h>

#ifndef __DREAMCAST__
int pvr_prim(const void *p, size_t n) {
    (void)p; (void)n;
    assert(!"unexpected hardware submission");
    return -1;
}
int pvr_list_prim(pvr_list_t l, const void *p, size_t n) {
    (void)l;
    return pvr_prim(p, n);
}
void pvr_mod_compile(pvr_mod_hdr_t *h, pvr_list_t l, uint32_t m, uint32_t c) {
    (void)h; (void)l; (void)m; (void)c;
    assert(!"unexpected modifier");
}
#endif

static void pal4(void) {
    alignas(32) static uint8_t linear[64] = {0x21, [8] = 0x43, [4] = 0x65};
    alignas(32) static uint8_t bytes[64];
    pvr_chunk_texture_image_t im = {0};

    assert(sh4der_kos_chunk_pal4(&im, 2, 16, 8, linear, 64, bytes, 63) < 0);
    assert(errno == ENOSPC && !im.data);
    assert(sh4der_kos_chunk_pal4(&im, 2, 16, 8, linear, 64, linear, 64) < 0);
    assert(sh4der_kos_chunk_pal4(&im, 2, 16, 8, linear, 64, bytes + 1, 64) < 0);
    assert(sh4der_kos_chunk_pal4(&im, 2, 12, 8, linear, 48, bytes, 64) < 0);
    assert(sh4der_kos_chunk_pal4(&im, 2, 16, 8, linear, 64, bytes, 64) == 0);
    assert(im.identifier == 2 && im.data == bytes && im.data_size == 64);
    assert(im.format == PVR_TXR_SURFACE_PAL4BPP && im.layout == PVR_TXR_SURFACE_TWIDDLED);
    assert(bytes[0] == 0x31 && bytes[1] == 0x42 && bytes[32] == 5 && bytes[33] == 6);
#ifdef __DREAMCAST__
    pvr_txr_surface_t surface;
    static alignas(32) uint8_t back[64];
    assert(pvr_init_defaults() == 0);
    assert(pvr_chunk_texture_image_surface_init(&im, &surface) == 0);
    assert(pvr_txr_surface_alloc(&surface, im.width, im.height, im.format,
                                 im.layout, im.mipmapped) == 0);
    sh4der_kos_transfer_t jobs[] = {
        {.kind=SH4DER_KOS_UPLOAD, .surface=&surface, .src=im.data, .bytes=im.data_size},
        {.kind=SH4DER_KOS_READ, .surface=&surface, .dst=back, .bytes=sizeof(back)}
    };
    sh4der_kos_batch_t batch = {0};
    assert(sh4der_kos_batch_begin(&batch, jobs, 2) == 0);
    int rc;
    while((rc = sh4der_kos_batch_poll(&batch)) == 0 || batch.jobs)
        thd_pass();
    assert(rc == 1 && batch.completed == 2);
    assert(!memcmp(bytes, back, sizeof(back)));
    pvr_txr_surface_release(&surface);
    pvr_shutdown();
#endif
}

static int corner(const pvr_chunk_render_state_t *state,
                  const pvr_chunk_vertex_attributes_t *attr,
                  const pvr_chunk_strip_attributes_t *ref, pvr_vertex_t *v, void *data) {
    unsigned i = (*(unsigned *)data)++;
    (void)state; (void)attr; (void)ref;
    v->u = i * .25f;
    v->argb = 0xff000000u + 32 * i;
    v->oargb = 0x10101010;
    return 0;
}

static void check_projection(void) {
    const pvr_vertex_t corners[3] = {
        {.z=1}, {.x=6, .z=2, .u=1, .argb=0xff000000, .oargb=0xff},
        {.y=6, .z=1, .v=1}
    };
    pvr_vertex_t split[12];
    float weights[36];
    assert(sh4der_kos_chunk_split(corners, 2, weights, 35, split, 12) < 0 && errno == ENOSPC);
    assert(sh4der_kos_chunk_split(corners, 2, weights, 36, split, 12) == 12);
    assert(fabsf(split[1].x - 3) < .001f && fabsf(split[1].u - 2.0f/3) < .001f);
    assert(split[1].argb == 0xaa000000 && split[1].oargb == 0xaa);
    for(unsigned i = 0; i < 12; i += 3) {
        pvr_vertex_t *v = split + i;
        assert(v[2].flags == PVR_CMD_VERTEX_EOL);
        assert((v[1].x-v[0].x)*(v[2].y-v[0].y) > (v[2].x-v[0].x)*(v[1].y-v[0].y));
    }
    alignas(32) shz_mat4x4_t view, restored;
    shz_mat4x4_init_identity(&view);
    shz_xmtrx_load_4x4(&view);
    const float bounds[][4] = {{0,0,2,.25f}, {8,0,2,.25f}, {0,0,12,.5f}};
    uint8_t reject[3];
    assert(!sh4der_kos_chunk_cull(&view, 100, 100, 100, 1, 10, bounds[0], 16, 3, reject));
    assert(!reject[0] && reject[1] && reject[2]);
    shz_xmtrx_store_4x4(&restored);
    assert(!memcmp(&view, &restored, sizeof(view)));
}

int main(void) {
    check_projection();
    uint32_t words[12] = {PVR_CHUNK_VERTEX_XYZ | (10u << 16), 3u << 16,
                          [11] = 0xff};
    const uint16_t polys[] = {PVR_CHUNK_STRIP_INDEX, 6, 1, 0x8004, 0, 1, 2, 0, 0xff};
    pvr_chunk_model_t model = {words, 12, polys, 9, {0, 0, 0}, 1};
    pvr_chunk_model_view_t view;
    static pvr_chunk_vertex_index_entry_t indices[256];
    pvr_chunk_model_plan_t plan;
    pvr_chunk_model_cache_t cache;
    pvr_chunk_cache_draw_t draw;
    alignas(32) static unsigned char storage[2048];
    static sh4der_kos_chunk_scratch_t scratch;
    const sh4der_kos_chunk_camera_t camera = {4, 4, 8, 8, 1, 1};
    point_t xyz[] = {{1, 0, 2, 0}, {-1, 0, 2, 0}, {0, 1, 2, 0}};
    alignas(32) pvr_vertex_t out[13], copy[12];
    pvr_geometry_sink_t sink;
    unsigned count = 0;

    assert(pvr_chunk_model_open(&model, &view) == 0);
    assert(pvr_chunk_model_plan_build(&view, indices, 256, &plan) == 0);
    assert(pvr_chunk_model_cache_build(&plan, storage, sizeof(storage),
                                       corner, &count, &cache) == 0);
    assert(pvr_chunk_model_cache_draw_prepare(&cache, &draw) == 0);
    assert(count == 4 && cache.source_indices[0] == 1);
    memset(out, 0, sizeof(out));
    assert(sh4der_kos_chunk_capture(&draw, 0, &camera, xyz, 2, &scratch, out, 12) < 0);
    assert(errno == ERANGE && out[0].flags == 0);
    assert(sh4der_kos_chunk_capture(&draw, 0, &camera, xyz, 3, &scratch, out, 4) == 4);
    assert(fabsf(out[0].x - 6) < .001f && fabsf(out[1].x - 10) < .001f);
    assert(out[1].x == out[3].x && out[1].u == .25f && out[3].u == .75f);
    assert(out[3].argb == 0xff000060 && out[3].flags == PVR_CMD_VERTEX_EOL);
    assert(out[3].oargb == 0x10101010);

    xyz[1].z = 0;
    assert(sh4der_kos_chunk_capture(&draw, 0, &camera, xyz, 3, &scratch, out, 12) == 10);
    assert(out[5].flags == PVR_CMD_VERTEX_EOL && out[9].flags == PVR_CMD_VERTEX_EOL);
    assert(!memcmp(out + 6, out + 7, sizeof(*out)) && out[7].u == .25f);
    assert(out[8].u == .5f && out[9].u == .75f);
    xyz[1].z = 2;
    xyz[2].z = 0;
    memset(out, 0, sizeof(out));
    assert(sh4der_kos_chunk_capture(&draw, 0, &camera, xyz, 3, &scratch, out, 11) < 0);
    assert(errno == ENOSPC && out[0].flags == 0);
    assert(sh4der_kos_chunk_capture(&draw, 0, &camera, xyz, 3, &scratch, out, 12) == 12);
    assert(out[0].u == .25f && out[0].argb == 0xff000020 && out[12].flags == 0);
    for(unsigned i = 0; i < 12; ++i) {
        assert(out[i].flags == (i % 3 == 2 ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX));
        assert(out[i].z > 0 && out[i].z <= 1.001f);
    }
    assert(pvr_geometry_sink_init_memory(&sink, copy, 12) == 0);
    assert(pvr_geometry_sink_emit(&sink, out, 12) == 0 && !memcmp(copy, out, sizeof(copy)));
    xyz[0].z = 1;
    assert(sh4der_kos_chunk_capture(&draw, 0, &camera, xyz, 3, &scratch, out, 12) == 3);
    xyz[0].z = xyz[1].z = 0;
    assert(sh4der_kos_chunk_capture(&draw, 0, &camera, xyz, 3, &scratch, out, 12) == 0);
    pal4();
    puts("Compact short strips, clipping and PAL4 PASS");
    return 0;
}
