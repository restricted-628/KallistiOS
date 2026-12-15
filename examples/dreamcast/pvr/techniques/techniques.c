/* KallistiOS ##version##
   Interactive Dreamcast PVR technique gallery. All data is procedural.
   Copyright (C) 2026 Joseph Black

   Left/right selects a study, A pauses, X switches the comparison, Start exits.
   In Flycast enable framebuffer emulation and render-to-texture buffer writes
   to observe partial updates and CPU sampling of the alpha plane.
   Study 4 checks secondary color selection with a small render first.
*/
#include "instruments.h"
#include <dc/pvr_material.h>

enum { EDGE = 256, STUDIES = 6 };
static pvr_txr_surface_t history[2], mask, light, backdrop, environment_map;
static pvr_poly_hdr_t lines, haze, write_alpha, glow;
static pvr_material_recipe_t layers[2];
static bool alternate, have_history, secondary;
static unsigned last;

static pvr_poly_cxt_t texture(const pvr_txr_surface_t *s, pvr_list_t list) {
    pvr_poly_cxt_t c;
    pvr_poly_cxt_txr(&c, list, pvr_txr_surface_pvr_format(s),
                     s->width, s->height, s->vram, PVR_FILTER_BILINEAR);
    c.gen.culling = PVR_CULLING_NONE;
    c.txr.uv_clamp = PVR_UVCLAMP_UV;
    c.txr.env = PVR_TXRENV_MODULATEALPHA;
    return c;
}

static void sample(const pvr_txr_surface_t *s, pvr_list_t list) {
    pvr_poly_hdr_t h;
    pvr_poly_cxt_t c = texture(s, list);
    pvr_poly_compile(&h, &c);
    header(&h);
}

static void allocate(pvr_txr_surface_t *s, pvr_txr_surface_format_t format) {
    assert(!pvr_txr_surface_alloc(s, EDGE, EDGE, format, PVR_TXR_SURFACE_LINEAR, false));
}

static void init_studio(void) {
    static alignas(32) uint16_t image[EDGE][EDGE];
    static alignas(32) uint16_t shine[EDGE][EDGE];
    float fog[129];

    demo_init();
    build_mesh(&retained, .24f);
    allocate(&history[0], PVR_TXR_SURFACE_RGB565);
    allocate(&history[1], PVR_TXR_SURFACE_RGB565);
    allocate(&mask, PVR_TXR_SURFACE_ARGB1555);
    allocate(&light, PVR_TXR_SURFACE_ARGB4444);
    allocate(&backdrop, PVR_TXR_SURFACE_RGB565);
    allocate(&environment_map, PVR_TXR_SURFACE_RGB565);

    for(int y = 0; y < EDGE; ++y) {
        for(int x = 0; x < EDGE; ++x) {
            float u = (x - 128) / 128.0f, v = (y - 128) / 128.0f;
            float r2 = u * u + v * v;
            float f = saturate(1 - r2);
            unsigned grid = (!(x % 16) || !(y % 16)) ? 2 : 0;
            image[y][x] = (1u + (unsigned)(2 * f)) << 11 |
                          (3u + grid + (unsigned)(9 * f)) << 5 |
                          (4u + grid + (unsigned)(8 * f));
            unsigned alpha = (unsigned)(15 * f * f * f * f);
            shine[y][x] = (alpha << 12) | 0xfff;
        }
    }
    assert(!pvr_txr_surface_upload(&backdrop, image, sizeof(image), PVR_TXR_TRANSFER_CPU));
    assert(!pvr_txr_surface_upload(&light, shine, sizeof(shine), PVR_TXR_TRANSFER_CPU));

    /* Studio lights sampled by the rotated normal. Reuse staging memory
       after both synchronous uploads above. */
    for(int y = 0; y < EDGE; ++y) {
        for(int x = 0; x < EDGE; ++x) {
            float u = (x - 128) / 128.0f, v = (y - 128) / 128.0f;
            float band = v + .32f * u + .23f * u * u;
            float f = (band > -.55f && band < -.22f) || (band > .28f && band < .4f)
                      ? 1 : .32f + .24f * (1 - v);
            image[y][x] = ((unsigned)(31 * f) << 11) |
                          ((unsigned)(63 * f) << 5) | (unsigned)(31 * f);
        }
    }
    assert(!pvr_txr_surface_upload(&environment_map, image, sizeof(image), PVR_TXR_TRANSFER_CPU));

    pvr_poly_cxt_t c;
    pvr_poly_cxt_col(&c, PVR_LIST_TR_POLY);
    c.gen.culling = PVR_CULLING_NONE;
    c.depth.write = PVR_DEPTHWRITE_DISABLE;
    pvr_poly_compile(&lines, &c);
    c.gen.fog_type = PVR_FOG_TABLE;
    pvr_poly_compile(&haze, &c);
    c.gen.fog_type = PVR_FOG_DISABLE;
    c.blend.src = PVR_BLEND_ONE;
    c.blend.dst = PVR_BLEND_ZERO;
    pvr_poly_compile(&write_alpha, &c);
    c = texture(&light, PVR_LIST_TR_POLY);
    c.depth.write = PVR_DEPTHWRITE_DISABLE;
    c.blend.dst = PVR_BLEND_ONE;
    pvr_poly_compile(&glow, &c);
    c = texture(&environment_map, PVR_LIST_OP_POLY);
    pvr_poly_compile(&reflection, &c);
    /* The compiler builds an ordered secondary seed, multiply and resolve.
       All three steps cover exactly the same fragments. */
    c = texture(&light, PVR_LIST_TR_POLY);
    for(unsigned i = 0; i < 2; ++i) {
        pvr_poly_cxt_t detail = texture(&history[i], PVR_LIST_TR_POLY);
        assert(!pvr_material_compile_lightmap(&layers[i], &c, &detail, 0, 0));
        assert(layers[i].pass_count == 3 && layers[i].requires_presort);
    }

    for(unsigned i = 0; i <= 128; ++i) {
        float d = 1 - i / 128.0f;
        fog[i] = d * d;
    }
    pvr_fog_table_color(1, .03f, .06f, .16f);
    pvr_fog_far_depth(18);
    pvr_fog_table_custom(fog);
}

static void background(void) {
    pvr_poly_cxt_t c = texture(&backdrop, PVR_LIST_OP_POLY);
    const pvr_vertex_t tri[3] = {
        {.x=0,   .y=0,   .z=.001f, .u=0, .v=0, .argb=0xffffffff},
        {.x=640, .y=0,   .z=.001f, .u=1, .v=0, .argb=0xffffffff},
        {.x=0,   .y=480, .z=.001f, .u=0, .v=1, .argb=0xffffffff}
    };
    assert(!pvr_scene_set_background_texture(&c, tri, .001f));
}

static void translucent(void) {
    assert(!pvr_list_finish());
    assert(!pvr_list_begin(PVR_LIST_TR_POLY));
}

static pvr_render_ticket_t finish(pvr_render_stage_t stage) {
    pvr_render_ticket_t t;
    assert(!pvr_list_finish());
    assert(!pvr_scene_finish_tracked(&t));
    assert(!pvr_render_ticket_wait(&t, stage, 2000));
    return t;
}

static void target(pvr_txr_surface_t *dst) {
    assert(!pvr_wait_ready());
    assert(!pvr_txr_surface_begin_render_format(dst, EDGE, EDGE, 128));
    assert(!pvr_scene_set_filter(false, 64, 128));
    assert(!pvr_list_begin(PVR_LIST_OP_POLY));
}

/* Test the whole path once. With source selection ignored, the resolve
   instead outputs its own white vertex color. An unavailable RTT readback
   is inconclusive, so the example also offers a vertex-mask reference. */
static bool test_secondary(void) {
    uint16_t pixel = 0;
    assert(!pvr_txr_surface_upload_part(&history[1], 0, &pixel, sizeof(pixel),
                                        PVR_TXR_TRANSFER_CPU));
    target(&history[0]);
    header(&demo_color_header);
    demo_quad(0, 0, EDGE, EDGE, .1f, 0xff00ff00, 0xff00ff00, 0, 0, 1, 1);
    finish(PVR_RENDER_STAGE_COMPLETE);
    target(&history[1]);
    header(&demo_color_header);
    demo_quad(0, 0, EDGE, EDGE, .1f, 0xff0000ff, 0xff0000ff, 0, 0, 1, 1);
    translucent();
    for(unsigned i = 0; i < layers[0].pass_count; ++i) {
        assert(!pvr_material_submit(&layers[0].passes[i].material));
        demo_quad(0, 0, 32, 32, 1, 0xffffffff, 0xffffffff, .5f, .5f, .5f, .5f);
    }
    finish(PVR_RENDER_STAGE_COMPLETE);
    assert(!pvr_txr_surface_readback_part(&history[1], 0, &pixel, sizeof(pixel)));
    return (pixel & 0xf800) == 0 && (pixel & 0x07e0) >= 0x0600;
}

static void disc(float x, float y, float size, uint32_t color) {
    demo_quad(x - size, y - size, 2 * size, 2 * size, 3, color, color, 0, 0, 1, 1);
}

/* Two surfaces break the recursive dependency. Finish the producer before
   sampling it. Each reader also retires before its source can be overwritten. */
static void capture(float t, bool recurse) {
    unsigned dst = last ^ 1;
    target(&history[dst]);
    sample(&backdrop, PVR_LIST_OP_POLY);
    demo_quad(0, 0, EDGE, EDGE, .01f, 0xff80ffff, 0xff802080, 0, 0, 1, 1);
    if(have_history) {
        float inset = recurse ? 27 : 2;
        uint32_t tint = recurse ? 0xffffffff : 0xffeeeeee;
        sample(&history[last], PVR_LIST_OP_POLY);
        demo_quad(inset, inset, EDGE - 2 * inset, EDGE - 2 * inset,
                  .02f, tint, tint, 0, 0, 1, 1);
    }
    shz_sincos_t a = shz_sincosf(t * 2);
    instrument(&retained, 128 + 88 * a.cos, 128 + 88 * a.sin, 47, -t, t, t, true);
    instrument(&retained, 128 - 88 * a.cos, 128 - 88 * a.sin, 47, t, t, t, false);
    finish(PVR_RENDER_STAGE_COMPLETE);
    last = dst;
    have_history = true;
}

/* Write a dark alpha marker behind the solid object. A near fragment keeps
   its alpha bit because the marker still has to pass the depth test. */
static bool visibility(float t) {
    target(&mask);
    instrument(&retained, 128 + 65 * shz_sinf(t), 128, 100, t, .55f, t, false);
    translucent();
    header(&write_alpha);
    demo_quad(0, 0, EDGE, EDGE, .01f, 0x00182447, 0x00772943, 0, 0, 1, 1);
    demo_quad(121, 121, 14, 14, .06f, 0x00fff888, 0x00ffbb40, 0, 0, 1, 1);
    finish(PVR_RENDER_STAGE_COMPLETE);
    uint16_t pixels[2];
    assert(!pvr_txr_surface_readback_part(&mask, (128 * EDGE + 128) * 2,
                                          pixels, sizeof(pixels)));
    return !(pixels[0] & pixels[1] & 0x8000);
}

/* Project the capture onto a receding receiver using reciprocal depth. */
static void shadow(void) {
    alignas(32) pvr_vertex_t v[4] = {
        {.flags=PVR_CMD_VERTEX, .x=112, .y=295, .z=.3f, .u=0, .v=0, .argb=0x20000000},
        {.flags=PVR_CMD_VERTEX, .x=362, .y=295, .z=.3f, .u=1, .v=0, .argb=0x20000000},
        {.flags=PVR_CMD_VERTEX, .x=78,  .y=412, .z=.8f, .u=0, .v=1, .argb=0xba000000},
        {.flags=PVR_CMD_VERTEX_EOL, .x=562, .y=412, .z=.8f, .u=1, .v=1, .argb=0xba000000}
    };
    sample(&mask, PVR_LIST_TR_POLY);
    assert(!pvr_prim(v, sizeof(v)));
}

static void display_begin(void) {
    assert(!pvr_wait_ready());
    pvr_scene_begin();
    background();
    assert(!pvr_list_begin(PVR_LIST_OP_POLY));
}

static void orbits(float t) {
    header(alternate ? &lines : &haze);
    for(int i = 0; i < 64; ++i) {
        shz_sincos_t a = shz_sincosf(t + i * SHZ_F_TAU / 64);
        shz_sincos_t b = shz_sincosf(t * .7f + i * 3 * SHZ_F_TAU / 64);
        float depth = 1 / (10 + 7 * b.cos);
        stroke(320 + 240 * a.cos, 233 + 150 * a.sin,
               320 + 115 * b.cos, 233 + 115 * b.sin, depth, 1, 5,
               (i & 1) ? 0xceb689ff : 0xd656e2fa);
    }
}

/* Each viewport runs its own scene. The image only flips after the fourth.
   The center seam is intentionally off the horizontal tile boundary. */
static void split(float t) {
    pvr_render_ticket_t first = {0};
    for(unsigned i = 0; i < 4; i++) {
        unsigned left = i & 1 ? 320 : 0, top = i & 2 ? 240 : 0;
        pvr_user_clip_t tiles = {left / 32, top / 32, (left + 319) / 32, (top + 239) / 32};
        pvr_pixel_clip_t pixels = { .left=left, .top=top, .right=left+319, .bottom=top+239 };
        assert(!pvr_wait_ready());
        pvr_scene_begin();
        assert(!pvr_scene_set_region(&tiles, i != 3));
        assert(!pvr_scene_set_pixel_clip(&pixels));
        background();
        assert(!pvr_list_begin(PVR_LIST_OP_POLY));
        instrument(i & 1 ? &animated : &retained, left + 160, top + 120,
                   alternate ? 172 : 111, t + i, i * .62f, -t, i & 2);
        translucent();
        header(&lines);
        stroke(left + 1, top + 1, left + 319, top + 1, 2, 2, 2, 0xff233452);
        stroke(left + 1, top + 1, left + 1, top + 239, 2, 2, 2, 0xff233452);
        header(&demo_font_header);
        demo_text(i + 2, left + 18, top + 12, .63f, 0xffb7ddff);
        if(i == 3)
            demo_text(7, 336, 446, .55f, 0xffd5ddff);
        pvr_render_ticket_t ticket = finish(i == 3 ? PVR_RENDER_STAGE_DISPLAYED :
                                                     PVR_RENDER_STAGE_COMPLETE);
        if(!i)
            first = ticket;
        pvr_render_stage_t stage;
        assert(!pvr_render_ticket_get_stage(&first, &stage));
        assert(stage == (i == 3 ? PVR_RENDER_STAGE_DISPLAYED : PVR_RENDER_STAGE_COMPLETE));
    }
}

/* Reference for the secondary-buffer recipe on renderers without source
   and destination selection. Interpolate the same radial mask on a grid. */
static void aperture(float offset) {
    enum { N = 16 };
    alignas(32) pvr_vertex_t row[2 * (N + 1)];
    sample(&history[last], PVR_LIST_TR_POLY);
    for(int y = 0; y < N; ++y) {
        for(int x = 0; x <= N; ++x) {
            for(int k = 0; k < 2; ++k) {
                float u = (float)x / N, v = (float)(y + k) / N;
                float dx = (u - .5f) * 1.36f, dy = (v - .5f) * 1.36f;
                float a = saturate(1 - dx * dx - dy * dy);
                row[2 * x + k] = (pvr_vertex_t) {
                    .flags=PVR_CMD_VERTEX, .x=148 + u * 344, .y=66 + v * 344,
                    .z=.2f, .u=offset + .84f * u, .v=offset + .84f * v,
                    .argb=PVR_PACK_COLOR(a * a * a * a, 1, 1, 1)
                };
            }
        }
        row[2 * N + 1].flags = PVR_CMD_VERTEX_EOL;
        assert(!pvr_prim(row, sizeof(row)));
    }
}

static void captions(unsigned page) {
    static const char *const titles[STUDIES] = {
        "01   /   Surface lighting", "02   /   Line subdivision",
        "03   /   Texture feedback", "04   /   Accumulation buffer",
        "05   /   Light visibility", "06   /   Split view"
    };
    static const char *const variants[STUDIES][2] = {
        {"Directional + specular", "Normal-based environment UVs"},
        {"Custom table fog", "Unfogged strips"},
        {"Retained trails", "Recursive video"},
        {"Vertex mask reference", "Unmasked source"},
        {"Alpha-tested flare", "Projected silhouette"},
        {"Four cameras", "Clipped close-up"}
    };
    const char *text[8] = {
        titles[page], variants[page][alternate],
        "01  Retained mesh", "02  Animated mesh", "03  Profile", "04  Tilt",
        "Light occluded", "D-pad  Study    A  Pause    X  Compare"
    };
    if(page == 3 && secondary)
        text[1] = alternate ? "Vertex mask reference" : "Secondary multiply + resolve";
    demo_hud(text);
}

static void present(unsigned page, float t) {
    bool visible = false;
    environment = page == 0 && alternate;
    if(page == 0 || page == 5)
        build_mesh(&animated, .36f * shz_sinf(2 * t));
    if(page == 5) {
        split(t);
        return;
    }
    if(page == 2 || page == 3)
        capture(t, page == 3 || alternate);
    if(page == 4)
        visible = visibility(t);

    display_begin();
    if(page == 0) {
        instrument(&retained, 166, 227, 139, t, .58f, -t, false);
        instrument(&animated, 474, 227, 139, t, .58f, -t, true);
    }
    else if(page == 1)
        instrument(&retained, 320, 233, 93, -t, t, -t, true);
    else if(page == 2 || (page == 3 && alternate && !secondary)) {
        sample(&history[last], PVR_LIST_OP_POLY);
        demo_quad(148, 66, 344, 344, .2f, 0xffffffff, 0xffffffff, 0, 0, 1, 1);
    }
    else if(page == 4) {
        if(alternate)
            instrument(&retained, 320 + 79 * shz_sinf(t), 186, 122, t, .55f, t, false);
        else {
            sample(&mask, PVR_LIST_OP_POLY);
            demo_quad(148, 66, 344, 344, .2f, 0xffffffff, 0xffffffff, 0, 0, 1, 1);
        }
    }
    translucent();
    if(page == 1)
        orbits(t);
    float offset = .08f + .07f * shz_sinf(t);
    if(page == 3 && (secondary ? alternate : !alternate))
        aperture(offset);
    if(page == 3 && secondary && !alternate) {
        /* The alpha aperture comes from the first layer. Scroll the second
           layer independently while keeping all three depth values equal. */
        const pvr_material_recipe_t *recipe = &layers[last];
        for(unsigned i = 0; i < recipe->pass_count; ++i) {
            assert(!pvr_material_submit(&recipe->passes[i].material));
            float lo = i == 1 ? offset : .16f, hi = i == 1 ? offset + .84f : .84f;
            demo_quad(148, 66, 344, 344, .2f, 0xffffffff, 0xffffffff, lo, lo, hi, hi);
        }
    }
    if(page == 4 && alternate)
        shadow();
    if(page == 4 && !alternate && visible) {
        header(&glow);
        disc(320, 238, 125, 0xffff8340);
        disc(320, 238, 52, 0xffffffc0);
        disc(320, 238, 20, 0xffffffff);
        header(&lines);
        stroke(113, 238, 320, 238, 2, .25f, 4, 0x9affc066);
        stroke(320, 238, 527, 238, 2, 4, .25f, 0x9affc066);
    }

    header(&lines);
    demo_quad(0, 0, 640, 56, 5, 0xff091224, 0xff091224, 0, 0, 1, 1);
    demo_quad(0, 424, 640, 56, 5, 0xff091224, 0xff091224, 0, 0, 1, 1);
    for(unsigned i = 0; i < STUDIES; ++i) {
        uint32_t color = i == page ? 0xff55e4eb : 0xff264060;
        demo_quad(467 + i * 24, 29, 18, 4, 6, color, color, 0, 0, 1, 1);
    }
    header(&demo_font_header);
    demo_text(0, 32, 20, .89f, 0xffffffff);
    demo_text(1, 32, 430, .68f, 0xff63eff3);
    demo_text(7, 32, 449, .57f, 0xffafc8df);
    if(page == 0) {
        demo_text(2, 96, 384, .68f, 0xff71e8ff);
        demo_text(3, 400, 384, .68f, 0xffffbc75);
    }
    if(page == 4 && !alternate && !visible)
        demo_text(6, 251, 377, .72f, 0xffffd483);
    finish(PVR_RENDER_STAGE_DISPLAYED);
}

int main(void) {
    init_studio();
    secondary = test_secondary();
    printf("PVR secondary buffer probe %s\n", secondary ? "passed" : "using vertex mask");
#ifdef TECHNIQUES_SMOKE
    for(unsigned i = 0; i < STUDIES * 2; ++i) {
        alternate = i & 1;
        have_history = false;
        captions(i / 2);
        for(unsigned f = 0; f < 4; ++f)
            present(i / 2, .4f + f * .39f);
        printf("techniques %u complete\n", i);
    }
#else
    uint32_t previous = 0;
    unsigned page = 0;
    bool paused = false;
    float t = .4f;
    captions(page);
    for(;;) {
        maple_device_t *pad = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
        cont_state_t *input = pad ? maple_dev_status(pad) : NULL;
        uint32_t held = input ? input->buttons : 0;
        uint32_t pressed = held & ~previous;
        previous = held;
        if(pressed & CONT_START)
            break;
        if(pressed & CONT_A)
            paused = !paused;
        if(pressed & (CONT_DPAD_LEFT | CONT_DPAD_RIGHT | CONT_X)) {
            if(pressed & CONT_X)
                alternate = !alternate;
            else {
                page = (page + (pressed & CONT_DPAD_LEFT ? STUDIES - 1 : 1)) % STUDIES;
                alternate = false;
            }
            have_history = false;
            captions(page);
        }
        if(paused && !pressed) {
            thd_sleep(16);
            continue;
        }
        present(page, t);
        if(!paused) {
            t += .025f;
            if(t >= SHZ_F_TAU * 10)
                t -= SHZ_F_TAU * 10;
        }
    }
#endif
    pvr_txr_surface_release(&history[0]);
    pvr_txr_surface_release(&history[1]);
    pvr_txr_surface_release(&mask);
    pvr_txr_surface_release(&light);
    pvr_txr_surface_release(&backdrop);
    pvr_txr_surface_release(&environment_map);
    demo_finish();
    puts("PVR techniques complete");
    return 0;
}
