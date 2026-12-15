/* KallistiOS ##version##
   Four registrations, one render. Switch the direct list per pass and
   mix presorted shadows and labels with depth-sorted transparent panels.
   Copyright (C) 2026 Joseph Black
*/
#include "../showcase_common.h"

enum { PASSES = 4, PANES = 9 };
static alignas(32) uint8_t buffers[PASSES][8192];
static pvr_poly_hdr_t layer, shadow;

static void setup(void) {
    pvr_init_params_t params = pvr_default_params;
    params.dma_enabled = 1;
    params.opb_overflow_count = 1;
    const pvr_pass_config_t passes[PASSES] = {
        {.opb_sizes={16, 0, 16, 0, 0}, .autosort_disabled=true},
        {.opb_sizes={16, 0, 16, 0, 0}, .autosort_disabled=true},
        {.opb_sizes={16, 0, 32, 0, 0}, .autosort_disabled=false},
        {.opb_sizes={16, 0, 16, 0, 0}, .autosort_disabled=true}
    };
    assert(!pvr_init_multipass(&params, passes, PASSES));
    for(unsigned i = 0; i < PASSES; ++i) {
        pvr_list_t direct = i & 1 ? PVR_LIST_TR_POLY : PVR_LIST_OP_POLY;
        pvr_list_t ram = i & 1 ? PVR_LIST_OP_POLY : PVR_LIST_TR_POLY;
        pvr_vertex_buffer_t slots[5] = {0};
        slots[ram] = (pvr_vertex_buffer_t){ buffers[i], sizeof(buffers[i]) };
        assert(!pvr_set_vertex_pipeline(i, direct, slots));
    }
    pvr_poly_cxt_t c;
    pvr_poly_cxt_col(&c, PVR_LIST_OP_POLY);
    c.gen.culling = PVR_CULLING_NONE;
    pvr_poly_compile(&demo_color_header, &c);
    pvr_poly_cxt_col(&c, PVR_LIST_TR_POLY);
    c.gen.culling = PVR_CULLING_NONE;
    c.depth.write = PVR_DEPTHWRITE_DISABLE;
    pvr_poly_compile(&layer, &c);
    /* A strict comparison plus a write at one common depth prevents
       overlapping footprints from darkening the receiver more than once. */
    c.depth.comparison = PVR_DEPTHCMP_GREATER;
    c.depth.write = PVR_DEPTHWRITE_ENABLE;
    pvr_poly_compile(&shadow, &c);

    demo_font = pvr_mem_malloc(sizeof(demo_font_pixels));
    assert(demo_font);
    pvr_poly_cxt_txr(&c, PVR_LIST_TR_POLY, PVR_TXRFMT_ARGB4444 |
                     PVR_TXRFMT_NONTWIDDLED, 512, 256, demo_font, PVR_FILTER_NONE);
    c.gen.culling = PVR_CULLING_NONE;
    c.depth.write = PVR_DEPTHWRITE_DISABLE;
    pvr_poly_compile(&demo_font_header, &c);
    const char *labels[8] = {
        "Four passes   /   One render",
        "01  Floor    02  Shadow    03  Glass",
        "04  Overlay    |    Start to exit"
    };
    demo_hud(labels);
}

static void begin(pvr_list_t list, const pvr_poly_hdr_t *header) {
    assert(!pvr_list_begin(list));
    assert(!pvr_prim(header, sizeof(*header)));
}

static void frame(float t) {
    shz_sincos_t p[PANES];
    for(unsigned i = 0; i < PANES; ++i)
        p[i] = shz_sincosf(t + SHZ_F_TAU * i / PANES);

    assert(!pvr_wait_ready());
    pvr_scene_begin();
    begin(PVR_LIST_OP_POLY, &demo_color_header);
    demo_quad(0, 0, 640, 480, .03f, 0xff0b1329, 0xff223970, 0, 0, 1, 1);
    demo_quad(0, 287, 640, 193, .05f, 0xff638ba0, 0xff19233e, 0, 0, 1, 1);
    assert(!pvr_list_finish());
    begin(PVR_LIST_TR_POLY, &layer);
    demo_quad(0, 286, 640, 2, .06f, 0xff93e6e1, 0xff93e6e1, 0, 0, 1, 1);
    assert(!pvr_list_finish());
    assert(!pvr_scene_next_pass());

    begin(PVR_LIST_TR_POLY, &shadow);
    for(unsigned i = 0; i < PANES; ++i)
        demo_quad(232 + 164 * p[i].cos, 341 + 33 * p[i].sin, 105, 28,
                  .07f, 0x99111a39, 0x99111a39, 0, 0, 1, 1);
    assert(!pvr_list_finish());
    assert(!pvr_scene_next_pass());

    /* Issue in model order. Which pane is nearest changes every orbit. */
    begin(PVR_LIST_TR_POLY, &layer);
    for(unsigned i = 0; i < PANES; ++i) {
        static const uint32_t tint[] = {0x9f37edeb, 0x9fffa952, 0x9fb695ff};
        float w = 1 / (3 - .52f * p[i].sin);
        float x = 320 + 500 * w * p[i].cos;
        float y = 230 + 30 * p[i].sin;
        demo_quad(x - 135 * w, y - 288 * w, 270 * w, 576 * w, w,
                  tint[i % 3], 0x653360ad, 0, 0, 1, 1);
        demo_quad(x - 135 * w, y - 288 * w, 270 * w, 3, w,
                  0xffddffff, 0xffddffff, 0, 0, 1, 1);
    }
    assert(!pvr_list_finish());
    assert(!pvr_scene_next_pass());

    begin(PVR_LIST_TR_POLY, &layer);
    demo_quad(0, 399, 640, 81, 1, 0xe6091224, 0xff091224, 0, 0, 1, 1);
    assert(!pvr_prim(&demo_font_header, sizeof(demo_font_header)));
    demo_text(0, 36, 31, .91f, 0xffffffff);
    demo_text(1, 36, 410, .75f, 0xff62e2e0);
    demo_text(2, 36, 435, .65f, 0xffd7ddfa);
    assert(!pvr_list_finish());
    pvr_render_ticket_t ticket;
    assert(!pvr_scene_finish_tracked(&ticket));
    assert(!pvr_render_ticket_wait(&ticket, PVR_RENDER_STAGE_DISPLAYED, 2000));
}

int main(void) {
    setup();
    float t = 0;
    for(;;) {
        maple_device_t *pad = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
        cont_state_t *state = pad ? maple_dev_status(pad) : NULL;
        if(state && (state->buttons & CONT_START))
            break;
        frame(t);
        t += .017f;
        if(t >= SHZ_F_TAU)
            t -= SHZ_F_TAU;
    }
    demo_finish();
    return 0;
}
