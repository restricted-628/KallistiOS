/* Compare complete RGB565 images across a verified compaction, with an
   independent fixed-size allocation as the render target. */
#include <kos.h>
#include <dc/pvr/pvr_texture_heap.h>
#ifdef TEST_HOLLY_READBACK
#include <dc/pvr/pvr_readback.h>
#endif
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if(!(expr)) { \
    printf("COMPACTION FAIL line %d: %s errno=%d\n", __LINE__, #expr, errno); \
    fflush(stdout); exit(1); } } while(0)

enum { WIDTH = 64, HEIGHT = 64, COUNT = 3 };
static const uint16_t colors[COUNT] = {0xf800, 0x07e0, 0x001f};
static uint16_t image[WIDTH * HEIGHT], reference[WIDTH * HEIGHT];
static uint16_t encoded[8192];
static pvr_texture_heap_t heap;
static pvr_texture_heap_slot_t slots[5];
static pvr_texture_handle_t textures[COUNT];
static pvr_txr_surface_t target;
static pvr_ptr_t sample_base[COUNT];

#ifdef TEST_HOLLY_READBACK
static alignas(32) uint8_t result[sizeof(encoded)];
static pvr_readback_id_t read_id;

static void start_compare(unsigned i, size_t n) {
    const pvr_txr_surface_t *view;
    CHECK(n <= sizeof(result));
    CHECK(pvr_texture_heap_pin(&heap, textures[i], &view) == 0);
    CHECK(pvr_txr_surface_readback(view, encoded, n) == 0);
    CHECK(pvr_texture_heap_discard(&heap, textures[i]) == 0);
    memset(result, 0xa5, n);
    CHECK(pvr_texture_heap_readback_begin(&heap, textures[i], result, n, &read_id) == 0);
    CHECK(pvr_texture_heap_free(&heap, textures[i]) < 0 && errno == EBUSY);
}

static void finish_compare(size_t n) {
    int status;
    while((status = pvr_readback_poll(read_id)) == 0)
        thd_pass();
    CHECK(status == 1 && !memcmp(result, encoded, n));
}
#endif

static void draw(unsigned i, bool relocated) {
    const pvr_txr_surface_t *s;
    pvr_ptr_t address;
    pvr_poly_cxt_t ctx;
    alignas(32) pvr_poly_hdr_t header;
    CHECK(pvr_texture_heap_pin(&heap, textures[i], &s) == 0);
    CHECK(pvr_txr_surface_get_texture_address(s, &address) == 0);
    if(relocated)
        CHECK(address != sample_base[i]);
    sample_base[i] = address;
    pvr_poly_cxt_txr(&ctx, PVR_LIST_OP_POLY, pvr_txr_surface_pvr_format(s),
                     s->width, s->height, address, PVR_FILTER_NONE);
    ctx.gen.culling = PVR_CULLING_NONE;
    pvr_poly_compile(&header, &ctx);
    float left = 2 + 21 * i, right = left + 18;
    const alignas(32) pvr_vertex_t vertices[4] = {
        {.flags=PVR_CMD_VERTEX, .x=left, .y=8, .z=1, .u=0, .v=0, .argb=0xffffffff},
        {.flags=PVR_CMD_VERTEX, .x=right, .y=8, .z=1, .u=1, .v=0, .argb=0xffffffff},
        {.flags=PVR_CMD_VERTEX, .x=left, .y=56, .z=1, .u=0, .v=1, .argb=0xffffffff},
        {.flags=PVR_CMD_VERTEX_EOL, .x=right, .y=56, .z=1, .u=1, .v=1, .argb=0xffffffff}
    };
    CHECK(pvr_prim(&header, sizeof(header)) == 0);
    CHECK(pvr_prim(vertices, sizeof(vertices)) == 0);
}

static void capture(bool relocated) {
    pvr_render_ticket_t ticket;
    CHECK(pvr_wait_ready() == 0);
    memset(image, relocated ? 0xcc : 0x77, sizeof(image));
    CHECK(pvr_txr_surface_upload(&target, image, sizeof(image), PVR_TXR_TRANSFER_CPU) == 0);
    CHECK(pvr_txr_surface_begin_render(&target, WIDTH, HEIGHT) == 0);
    CHECK(pvr_list_begin(PVR_LIST_OP_POLY) == 0);
    for(unsigned i = 0; i < COUNT; ++i)
        draw(i, relocated);
    CHECK(pvr_list_finish() == 0);
    CHECK(pvr_scene_finish_tracked(&ticket) == 0);
    for(unsigned i = 0; i < COUNT; ++i)
        CHECK(pvr_texture_heap_track(&heap, textures[i], &ticket) == 0);
    CHECK(pvr_render_ticket_wait(&ticket, PVR_RENDER_STAGE_COMPLETE, 2000) == 0);
    for(unsigned i = 0; i < COUNT; ++i)
        CHECK(pvr_texture_heap_retire(&heap, textures[i]) == 0);
    CHECK(pvr_txr_surface_readback(&target, image, sizeof(image)) == 0);
    printf("RGB565 %s: %04x %04x %04x exterior %04x\n", relocated ? "after" : "before",
           image[32*WIDTH+10], image[32*WIDTH+31], image[32*WIDTH+52], image[0]);
    CHECK(image[0] == 0);
    for(unsigned i = 0; i < COUNT; ++i)
        CHECK(image[32 * WIDTH + 10 + 21 * i] == colors[i]);
}

int main(void) {
    vid_set_mode(DM_640x480, PM_RGB565);
    pvr_init_params_t params = {.opb_sizes={PVR_BINSIZE_16}, .vertex_buf_size=128*1024};
    CHECK(pvr_init(&params) == 0);
    pvr_mem_pressure_t pressure;
    CHECK(pvr_mem_get_pressure(&pressure) == 0 && pressure.largest_payload > 0);
    CHECK(!pvr_mem_malloc(pressure.largest_payload + 1));
    pvr_ptr_t max = pvr_mem_malloc(pressure.largest_payload);
    CHECK(max);
    pvr_mem_free(max);
    pvr_set_bg_color(0, 0, 0);
    CHECK(pvr_txr_surface_alloc(&target, WIDTH, HEIGHT, PVR_TXR_SURFACE_RGB565,
                                PVR_TXR_SURFACE_LINEAR, false) == 0);
    pvr_txr_surface_t layout[COUNT], big;
    CHECK(pvr_txr_surface_init_vq(&layout[0], 64, 64, PVR_TXR_SURFACE_RGB565, 256, false) == 0);
    CHECK(pvr_txr_surface_init_vq(&layout[1], 64, 64, PVR_TXR_SURFACE_RGB565, 16, false) == 0);
    CHECK(pvr_txr_surface_init(&layout[2], 64, 64, PVR_TXR_SURFACE_RGB565,
                               PVR_TXR_SURFACE_TWIDDLED, false) == 0);
    CHECK(pvr_txr_surface_init(&big, 128, 64, PVR_TXR_SURFACE_RGB565,
                               PVR_TXR_SURFACE_TWIDDLED, false) == 0);
    pvr_texture_handle_t hole, large;
    size_t bytes = big.byte_size;
    for(unsigned i = 0; i < COUNT; ++i)
        bytes += layout[i].byte_size;
    CHECK(pvr_texture_heap_open(&heap, bytes, slots, 5) == 0);
    CHECK(pvr_texture_heap_alloc(&heap, &layout[2], false, &hole) == 0);
    for(unsigned i = 0; i < COUNT; ++i) {
        const pvr_txr_surface_t *s = &layout[i];
        CHECK(pvr_texture_heap_alloc(&heap, s, false, &textures[i]) == 0);
        for(size_t j = 0; j < s->byte_size / 2; ++j)
            encoded[j] = colors[i];
        if(s->codebook_size) {
            /* Index 255 selects the final physically stored entry in both layouts. */
            memset((uint8_t *)encoded + s->codebook_size, 255, s->data_size);
            for(size_t j = 0; j < (s->codebook_size - 8) / 2; ++j)
                encoded[j] = 0;
        }
        CHECK(pvr_texture_heap_upload(&heap, textures[i], encoded, s->byte_size, false) == 0);
    }
    capture(false);
    memcpy(reference, image, sizeof(image));
    CHECK(pvr_texture_heap_free(&heap, hole) == 0);
    CHECK(pvr_texture_heap_alloc(&heap, &big, false, &large) < 0 && errno == ENOSPC);
    pvr_texture_move_t move;
#ifdef TEST_HOLLY_READBACK
    /* Keep the twiddled texture pinned while both VQ textures move. */
    start_compare(2, layout[2].byte_size);
#endif
    for(unsigned i = 0; i < COUNT; ++i) {
#ifdef TEST_HOLLY_READBACK
        if(i == 2) {
            CHECK(pvr_texture_heap_compact_step(&heap, &move) == 0);
            finish_compare(layout[2].byte_size);
        }
#endif
        CHECK(pvr_texture_heap_compact_step(&heap, &move) == 1);
        CHECK(move.before.generation == textures[i].generation);
        const pvr_txr_surface_t *stale;
        CHECK(pvr_texture_heap_pin(&heap, textures[i], &stale) < 0 && errno == ESTALE);
        textures[i] = move.after;
    }
    CHECK(pvr_texture_heap_alloc(&heap, &big, false, &large) == 0);
    memset(encoded, 0xff, sizeof(encoded));
    CHECK(pvr_texture_heap_upload(&heap, large, encoded, sizeof(encoded), false) == 0);
    capture(true);
    CHECK(!memcmp(reference, image, sizeof(image)));
#ifdef TEST_HOLLY_READBACK
    for(unsigned i = 0; i < COUNT; ++i) {
        start_compare(i, layout[i].byte_size);
        finish_compare(layout[i].byte_size);
    }
    puts("HOLLY DMA relocated full VQ, compact VQ and twiddled texture PASS");
#endif
    for(unsigned i = 0; i < COUNT; ++i)
        CHECK(pvr_texture_heap_free(&heap, textures[i]) == 0);
    CHECK(pvr_texture_heap_free(&heap, large) == 0);
    CHECK(pvr_texture_heap_close(&heap) == 0);
    pvr_txr_surface_release(&target);
    CHECK(pvr_shutdown() == 0);
    puts("RESULT: PASS VRAM compaction 4096 RGB565 pixels");
    return 0;
}
