/* Compact receivers, a directional shadow map and a ticket-owned impact atlas. */
#include <kos.h>
#include <dc/pvr/pvr_texture_heap.h>
#include <sh4der_kos_scene.h>
#ifdef TEST_SH4DER_TRANSFERS
#include <sh4der_kos_transfer.h>
static sh4der_kos_batch_t batch;
#endif
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(e)                                                                                       \
    do {                                                                                               \
        if(!(e)) {                                                                                     \
            printf("SCENE FAIL line %d: %s errno=%d\n", __LINE__, #e, errno);                          \
            fflush(stdout);                                                                            \
            exit(1);                                                                                   \
        }                                                                                              \
    } while(0)
enum { W = 128, H = 128, N = SH4DER_IMPACT_SHEET };
static uint16_t pixels[W * H], previous[W * H], depth[64 * 64];
static alignas(32) const uint16_t atlas[N * N] = {
#include "atlas.inc"
};
static pvr_txr_surface_t target;
static pvr_texture_heap_t heap;
static pvr_texture_heap_slot_t slots[3];
static pvr_texture_handle_t texture;
static sh4der_impact_t impacts;
static pvr_geometry_sink_t sink;
static const uint16_t strip[] = {PVR_CHUNK_STRIP_INDEX, 6, 1, 4, 0, 1, 2, 3, 0xff};

typedef struct tile {
    float lo[3], hi[3], pos[4][3];
    uint32_t words[15], colours[2][4];
    pvr_chunk_model_t model;
    pvr_chunk_model_view_t view;
    pvr_chunk_model_plan_t plan;
    pvr_chunk_vertex_index_entry_t indices[256];
} tile_t;
static tile_t tiles[3];

static void prepare_tiles(void) {
    const float sun[] = {0, 0, -1}, corners[] = {-3, -2, 3, 3, -2, 3, -3, 2, 5, 3, 2, 5};
    const float caster[4][3] = {{-2.4f, -1.2f, 3}, {-2.4f, 1.2f, 3}, {-.1f, -1.2f, 3}, {-.1f, 1.2f, 3}};
    sh4der_psm_t placement;
    sh4der_psm_raster_t raster;
    CHECK(sh4der_psm_build_uniform(&placement, sun, corners, 4));
    CHECK(sh4der_psm_raster_begin(&raster, &placement, depth, 64, -5, -2));
    sh4der_psm_raster_tri(&raster, caster[0], caster[1], caster[2]);
    sh4der_psm_raster_tri(&raster, caster[2], caster[1], caster[3]);
    const float colour[][3] = {{.4f, .8f, .5f}}, ambient[] = {.2f, .2f, .2f},
                direct[] = {.8f, .8f, .8f};
    sh4der_colour_pal_t material;
    sh4der_colour_pal_build(&material, colour, 1, ambient, direct);
    const float centers[] = {-1.25f, 1.25f, 20};
    for(unsigned t = 0; t < 3; ++t) {
        tile_t *tile = &tiles[t];
        for(unsigned i = 0; i < 4; ++i) {
            float *p = tile->pos[i];
            p[0] = centers[t] + (i >= 2 ? .75f : -.75f);
            p[1] = (i & 1) ? .8f : -.8f;
            p[2] = 4;
            tile->colours[0][i] = sh4der_kos_receiver_rgb(&material, 255, 255, NULL, p, 0, false);
            tile->colours[1][i] = sh4der_kos_receiver_rgb(&material, 255, 255, &raster, p, .01f, false);
        }
        sh4der_viewcull_fit(tile->pos, 4, tile->lo, tile->hi);
        tile->words[0] = PVR_CHUNK_VERTEX_XYZ | (13u << 16);
        tile->words[1] = 4u << 16;
        memcpy(tile->words + 2, tile->pos, sizeof(tile->pos));
        tile->words[14] = 0xff;
        tile->model = (pvr_chunk_model_t){tile->words, 15, strip, 9, {centers[t], 0, 4}, 1.2f};
        CHECK(pvr_chunk_model_open(&tile->model, &tile->view) == 0);
        CHECK(pvr_chunk_model_plan_build(&tile->view, tile->indices, 256, &tile->plan) == 0);
    }
    CHECK(tiles[0].colours[1][0] != tiles[0].colours[0][0]);
    CHECK(tiles[1].colours[1][0] == tiles[1].colours[0][0]);
}

/* Derive clip planes and pixel projection from the same shaken camera basis. */
static void camera(unsigned width, unsigned height, bool shaken, sh4der_spark_view_t *v, matrix_t *projection,
                   sh4der_viewcull_t *frustum) {
    const float eye[] = {0, 1, 0}, up[] = {0, .9701425f, .2425356f}, fwd[] = {0, -.2425356f, .9701425f};
    sh4der_shake_params_t params;
    sh4der_shake_t shake = {0};
    sh4der_shake_init(&params);
    if(shaken)
        sh4der_impact_shake(&impacts, &params, eye, &shake);
    float clip[16] = {0};
    v->right[0] = 1;
    memcpy(v->up, up, sizeof(up));
    memcpy(v->fwd, fwd, sizeof(fwd));
    memcpy(v->eye, eye, sizeof(eye));
    if(shaken)
        sh4der_kos_view_shake(v, &shake);
    for(unsigned i = 0; i < 3; ++i) {
        clip[4 * i] = v->right[i] * ((float)height / width);
        clip[4 * i + 1] = v->up[i];
        clip[4 * i + 3] = fwd[i];
    }
    for(unsigned i = 0; i < 3; ++i) {
        clip[12] -= clip[4 * i] * v->eye[i];
        clip[13] -= v->up[i] * v->eye[i];
        clip[15] -= fwd[i] * v->eye[i];
    }
    v->near_z = .1f;
    v->focal_px = height * .5f;
    CHECK(sh4der_viewcull_prepare(frustum, clip, v->near_z, 50));
    for(unsigned j = 0; j < 4; ++j) {
        float w = clip[4 * j + 3];
        (*projection)[j][0] = (clip[4 * j] + w) * (width * .5f);
        (*projection)[j][1] = (w - clip[4 * j + 1]) * (height * .5f);
        (*projection)[j][2] = (j == 3);
        (*projection)[j][3] = w;
    }
}

static pvr_poly_hdr_t receiver_header;

static int begin_receiver(const pvr_chunk_render_state_t *state, const pvr_chunk_strip_view_t *strip_view,
                          void *data) {
    (void)state;
    (void)strip_view;
    (void)data;
    return pvr_prim(&receiver_header, sizeof(receiver_header));
}

static void ground(const matrix_t *projection, const sh4der_viewcull_t *frustum, bool shadow) {
    unsigned draws = 0;
    CHECK(pvr_list_begin(PVR_LIST_OP_POLY) == 0);
    for(unsigned t = 0; t < 3; ++t) {
        tile_t *tile = &tiles[t];
        if(!sh4der_viewcull_box(frustum, tile->lo, tile->hi))
            continue;
        sh4der_kos_receiver_t receiver = {tile->colours[shadow], 4};
        pvr_vertex_t work[4];
        CHECK(pvr_chunk_model_emit_prepared(&tile->plan, projection, &sink, work, 4, begin_receiver,
                                            sh4der_kos_receiver_vertex, &receiver, NULL) == 0);
        ++draws;
    }
    CHECK(draws == 2 && pvr_list_finish() == 0);
}

static int particles(unsigned width, unsigned height, const sh4der_spark_view_t *view, const pvr_txr_surface_t *surface) {
    const sh4der_spark_screen_t screen = {width * .5f, height * .5f, height * .5f};
    const unsigned blend[] = {SH4DER_IMPACT_BLEND, SH4DER_IMPACT_BLEND, SH4DER_IMPACT_ADD,
                              SH4DER_IMPACT_PUNCH};
    const unsigned flat[] = {1, 0, 2, 2};
    sh4der_impact_budget_t budget;
    static pvr_poly_hdr_t headers[3];
    static uint64_t generation;
    if(generation != texture.generation) {
        pvr_ptr_t sample;
        CHECK(pvr_txr_surface_get_texture_address(surface, &sample) == 0);
        for(unsigned mode = 0; mode < 3; ++mode) {
            bool punch = mode == SH4DER_IMPACT_PUNCH;
            pvr_poly_cxt_t ctx;
            pvr_poly_cxt_txr(&ctx, punch ? PVR_LIST_PT_POLY : PVR_LIST_TR_POLY,
                             pvr_txr_surface_pvr_format(surface), N, N, sample, PVR_FILTER_BILINEAR);
            ctx.gen.culling = PVR_CULLING_NONE;
            ctx.txr.env = PVR_TXRENV_MODULATEALPHA;
            ctx.txr.uv_clamp = PVR_UVCLAMP_UV;
            if(!punch) {
                ctx.depth.write = PVR_DEPTHWRITE_DISABLE;
                ctx.blend.src = PVR_BLEND_SRCALPHA;
                ctx.blend.dst = mode == SH4DER_IMPACT_ADD ? PVR_BLEND_ONE : PVR_BLEND_INVSRCALPHA;
            }
            pvr_poly_compile(&headers[mode], &ctx);
        }
        generation = texture.generation;
    }
    sh4der_impact_budget_init(&budget, &impacts);
    int total = 0;
    for(unsigned i = 0; i < 4; ++i) {
        bool punch = blend[i] == SH4DER_IMPACT_PUNCH;
        pvr_list_t list = punch ? PVR_LIST_PT_POLY : PVR_LIST_TR_POLY;
        if(i == 0 || punch)
            CHECK(pvr_list_begin(list) == 0);
        CHECK(pvr_prim(&headers[blend[i]], sizeof(pvr_poly_hdr_t)) == 0);
        int n = sh4der_kos_impact_emit(&impacts, view, &screen, &budget, blend[i], flat[i], &sink);
        CHECK(n >= 0);
        total += n;
        if(i >= 2)
            CHECK(pvr_list_finish() == 0);
    }
    return total;
}

static void draw(bool display, bool shadow, bool effects, bool shaken) {
    unsigned width = display ? vid_mode->width : W;
    unsigned height = display ? vid_mode->height : H;
    sh4der_spark_view_t view = {0};
    matrix_t projection;
    sh4der_viewcull_t frustum;
    camera(width, height, shaken, &view, &projection, &frustum);
    CHECK(pvr_wait_ready() == 0);
    if(display)
        pvr_scene_begin();
    else {
        memset(pixels, 0x55, sizeof(pixels));
        CHECK(pvr_txr_surface_upload(&target, pixels, sizeof(pixels), PVR_TXR_TRANSFER_CPU) == 0);
        CHECK(pvr_txr_surface_begin_render(&target, W, H) == 0);
    }
    ground(&projection, &frustum, shadow);
#ifdef TEST_SH4DER_TRANSFERS
    CHECK(pvr_scene_next_pass() == 0);
    /* Sealing opaque geometry does not open an upload window. */
    if(batch.jobs)
        CHECK(sh4der_kos_batch_poll(&batch) == 0 && !batch.heap_upload);
#endif
    if(effects) {
        const pvr_txr_surface_t *surface;
        CHECK(pvr_texture_heap_pin(&heap, texture, &surface) == 0);
        int emitted = particles(width, height, &view, surface);
        CHECK(display || emitted > 0);
    }
    pvr_render_ticket_t ticket;
    CHECK(pvr_scene_finish_tracked(&ticket) == 0);
    if(effects)
        CHECK(pvr_texture_heap_track(&heap, texture, &ticket) == 0);
    CHECK(pvr_render_ticket_wait(&ticket, PVR_RENDER_STAGE_COMPLETE, 2000) == 0);
    if(effects)
        CHECK(pvr_texture_heap_retire(&heap, texture) == 0);
    if(display)
        CHECK(pvr_render_ticket_wait(&ticket, PVR_RENDER_STAGE_DISPLAYED, 2000) == 0);
}

static size_t render(bool shadow, bool effects, bool shaken) {
    draw(false, shadow, effects, shaken);
    CHECK(pvr_txr_surface_readback(&target, pixels, sizeof(pixels)) == 0);
    size_t different = 0;
    for(unsigned i = 0; i < W * H; ++i)
        different += pixels[i] != previous[i];
    memcpy(previous, pixels, sizeof(pixels));
    printf("shadow=%d impacts=%d shake=%d changed=%u\n", shadow, effects, shaken, (unsigned)different);
    return different;
}

int main(void) {
    vid_set_mode(DM_640x480, PM_RGB565);
    pvr_init_params_t init = {.opb_sizes = {PVR_BINSIZE_16, 0, PVR_BINSIZE_16, 0, PVR_BINSIZE_16},
                              .vertex_buf_size = 256 * 1024};
#ifdef TEST_SH4DER_TRANSFERS
    const pvr_pass_config_t passes[] = {
        {.opb_sizes = {PVR_BINSIZE_16}},
        {.opb_sizes = {0, 0, PVR_BINSIZE_16, 0, PVR_BINSIZE_16}}
    };
    const pvr_pass_depth_t depth_policy[] = {PVR_PASS_DEPTH_CLEAR, PVR_PASS_DEPTH_PRESERVE};
    CHECK(pvr_init_multipass_depth(&init, passes, depth_policy, 2) == 0);
#else
    CHECK(pvr_init(&init) == 0);
#endif
    pvr_set_bg_color(0, 0, 0);
    CHECK(pvr_txr_surface_alloc(&target, W, H, PVR_TXR_SURFACE_RGB565, PVR_TXR_SURFACE_LINEAR, false) ==
          0);
    CHECK(pvr_geometry_sink_init_current(&sink) == 0);
    pvr_poly_cxt_t ctx;
    pvr_poly_cxt_col(&ctx, PVR_LIST_OP_POLY);
    ctx.gen.culling = PVR_CULLING_NONE;
    pvr_poly_compile(&receiver_header, &ctx);
    prepare_tiles();
    sh4der_impact_reset(&impacts);
    CHECK(sh4der_impact_spawn(&impacts, SH4DER_IMPACT_ROCKET, 0, 0, 3));
    sh4der_impact_step(&impacts, .12f);
    pvr_txr_surface_t layout;
    pvr_texture_handle_t hole;
    CHECK(pvr_texture_heap_open(&heap, 2 * sizeof(atlas), slots, 3) == 0);
    CHECK(pvr_txr_surface_init(&layout, N, N, PVR_TXR_SURFACE_ARGB4444, PVR_TXR_SURFACE_LINEAR,
                               false) == 0);
    CHECK(pvr_texture_heap_alloc(&heap, &layout, false, &hole) == 0);
    CHECK(pvr_texture_heap_alloc(&heap, &layout, false, &texture) == 0);
#ifdef TEST_SH4DER_TRANSFERS
    sh4der_kos_transfer_t upload = {
        .kind=SH4DER_KOS_HEAP_UPLOAD, .heap=&heap, .handle=texture,
        .src=atlas, .bytes=sizeof(atlas)
    };
    CHECK(sh4der_kos_batch_begin(&batch, &upload, 1) == 0);
#else
    CHECK(pvr_texture_heap_upload(&heap, texture, atlas, sizeof(atlas), false) == 0);
#endif
    CHECK(render(false, false, false) > 0);
#ifdef TEST_SH4DER_TRANSFERS
    int rc;
    while((rc = sh4der_kos_batch_poll(&batch)) == 0 || batch.jobs)
        thd_pass();
    CHECK(rc == 1);
#endif
    CHECK(render(true, false, false) > 0);
    CHECK(render(true, true, false) > 0);
    CHECK(render(true, true, true) > 0);
    CHECK(pvr_texture_heap_free(&heap, hole) == 0);
    pvr_texture_move_t move;
#ifdef TEST_SH4DER_TRANSFERS
    static alignas(32) uint16_t copy[N * N];
    sh4der_kos_transfer_t fetch = {
        .kind=SH4DER_KOS_HEAP_READ, .heap=&heap, .handle=texture, .dst=copy, .bytes=sizeof(copy)
    };
    CHECK(sh4der_kos_batch_begin(&batch, &fetch, 1) == 0);
    CHECK(sh4der_kos_batch_compact(&batch, &heap, &move) == 1 &&
          move.before.generation == texture.generation);
    CHECK(fetch.handle.generation == move.after.generation);
    while((rc = sh4der_kos_batch_poll(&batch)) == 0 || batch.jobs)
        thd_pass();
    CHECK(rc == 1 && !memcmp(copy, atlas, sizeof(copy)));
    puts("SH4DER TMMP transfer and relocated atlas PASS");
#else
    CHECK(pvr_texture_heap_compact_step(&heap, &move) == 1 &&
          move.before.generation == texture.generation);
#endif
    texture = move.after;
    CHECK(pvr_texture_heap_alloc(&heap, &layout, false, &hole) == 0);
    memset(pixels, 0, sizeof(atlas));
    CHECK(pvr_texture_heap_upload(&heap, hole, pixels, sizeof(atlas), false) == 0);
    CHECK(render(true, true, true) == 0);
    CHECK(pvr_texture_heap_free(&heap, hole) == 0);
    draw(true, true, true, true);
    puts("SH4DER SCENE PASS");
    fflush(stdout);
    uint64_t last = timer_ms_gettime64();
    unsigned held = 0;
    for(;;) {
        maple_device_t *pad = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
        cont_state_t *state = pad ? maple_dev_status(pad) : NULL;
        unsigned buttons = state ? state->buttons : 0;
        unsigned pressed = buttons & ~held;
        held = buttons;
        if(pressed & CONT_START)
            break;
        uint64_t now = timer_ms_gettime64();
        sh4der_impact_step(&impacts, (float)(now - last) * .001f);
        last = now;
        if(pressed & CONT_A)
            sh4der_impact_spawn(&impacts, SH4DER_IMPACT_BULLET, -.8f, 0, 3);
        if(pressed & CONT_B)
            sh4der_impact_spawn(&impacts, SH4DER_IMPACT_ROCKET, .8f, 0, 3);
        draw(true, true, true, true);
    }
    CHECK(pvr_texture_heap_free(&heap, texture) == 0);
    CHECK(pvr_texture_heap_close(&heap) == 0);
    pvr_txr_surface_release(&target);
    CHECK(pvr_shutdown() == 0);
    return 0;
}
