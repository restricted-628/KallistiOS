#include <kosdec/sfd_pvr_scene.h>
#include "../src/pvr_alpha_internal.h"
#include "../src/mpeg_internal.h"
#ifdef MEDIA_SFD_PVR_PLAYBACK_TEST
#include <kosdec/sfd_pvr_playback.h>
#include "audio_stream_mock.h"
#endif

#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { TEXTURES = 2, TITLES = 3, TRACE_LIMIT = 8 };
struct draw {
    pvr_list_t list;
    pvr_poly_hdr_t header;
    pvr_vertex_t vertices[4];
};

struct vertex_buffer_model {
    uint8_t *base[2];
    size_t bank_bytes[2], written[2];
    unsigned bank, bind_calls;
    bool active, queued;
};

static struct vertex_buffer_model *vertex_buffers;

static struct {
    struct draw draw[TRACE_LIMIT];
    size_t draws, calls, fail_call;
    uint64_t next_ticket, complete, displayed, bad_ticket;
    bool finish_fail, palette_fail;
    unsigned palette_calls, palette_first;
    uint32_t palette[256];
} pvr;

static bool texture_geometry_valid(unsigned width, unsigned height, bool mask) {
    if(mask)
        return (width == 256 || width == 512 || width == 1024) && height == width;
    return (width == 256 && height == 256) ||
           (width == 512 && (height == 256 || height == 512)) ||
           (width == 1024 && height == 512);
}

void pvr_poly_cxt_txr(pvr_poly_cxt_t *ctx, pvr_list_t list, int format,
    int width, int height, pvr_ptr_t texture, pvr_filter_mode_t filter) {
    bool mask = ((uint32_t)format >> 27) == (PVR_TXRFMT_PAL8BPP >> 27);
    assert(mask || format == (PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED));
    assert(texture_geometry_valid(width, height, mask));
    *ctx = (pvr_poly_cxt_t){
        .list = list, .texture = texture, .filter = filter, .format = (uint32_t)format,
        .depth = {.write = PVR_DEPTHWRITE_ENABLE},
        .blend = {
            .src = list == PVR_LIST_OP_POLY ? PVR_BLEND_ONE : PVR_BLEND_SRCALPHA,
            .dst = list == PVR_LIST_OP_POLY ? PVR_BLEND_ZERO : PVR_BLEND_INVSRCALPHA
        }
    };
}

void pvr_poly_compile(pvr_poly_hdr_t *header, const pvr_poly_cxt_t *ctx) {
    bool mask = (ctx->format >> 27) == (PVR_TXRFMT_PAL8BPP >> 27);
    assert(ctx->gen.specular == !mask && ctx->gen.culling == PVR_CULLING_NONE);
    *header = (pvr_poly_hdr_t){
        .texture = ctx->texture, .src = ctx->blend.src, .dst = ctx->blend.dst,
        .filter = ctx->filter, .format = ctx->format,
        .depth_write = ctx->depth.write != PVR_DEPTHWRITE_DISABLE,
        .clamped = ctx->txr.uv_clamp == PVR_UVCLAMP_UV
    };
}

int pvr_set_vertbuf_checked(pvr_list_t list, void *buffer, size_t bytes, void **previous) {
    assert(vertex_buffers && (list == PVR_LIST_OP_POLY || list == PVR_LIST_TR_POLY));
    struct vertex_buffer_model *model = vertex_buffers;
    ++model->bind_calls;
    if(!buffer || (uintptr_t)buffer % 32 || bytes < 128 || bytes % 64) {
        errno = EINVAL;
        return -1;
    }
    if(model->active || model->queued) {
        errno = EBUSY;
        return -1;
    }
    const unsigned slot = list == PVR_LIST_TR_POLY;
    if(previous)
        *previous = model->base[slot];
    model->base[slot] = buffer;
    model->bank_bytes[slot] = bytes / 2;
    model->written[slot] = 0;
    return 0;
}

int pvr_list_prim(pvr_list_t list, const void *data, size_t bytes) {
    if(++pvr.calls == pvr.fail_call) {
        errno = ENOSPC;
        return -1;
    }

    if(vertex_buffers) {
        struct vertex_buffer_model *model = vertex_buffers;
        const unsigned slot = list == PVR_LIST_TR_POLY;
        assert(model->active && model->base[slot]);
        if(bytes > model->bank_bytes[slot] - model->written[slot]) {
            errno = ENOSPC;
            return -1;
        }
        memcpy(model->base[slot] + model->bank * model->bank_bytes[slot] +
            model->written[slot], data, bytes);
        model->written[slot] += bytes;
    }
    const size_t quad_bytes = sizeof(pvr_poly_hdr_t) + sizeof(pvr.draw[0].vertices);
    if(bytes == quad_bytes * 2) {
        assert(pvr.draws + 2 <= TRACE_LIMIT);
        for(size_t i = 0; i < 2; ++i) {
            struct draw *draw = &pvr.draw[pvr.draws++];
            draw->list = list;
            const uint8_t *quad = (const uint8_t *)data + i * quad_bytes;
            memcpy(&draw->header, quad, sizeof(draw->header));
            memcpy(draw->vertices, quad + sizeof(draw->header), sizeof(draw->vertices));
            assert(draw->vertices[0].flags == PVR_CMD_VERTEX &&
                draw->vertices[3].flags == PVR_CMD_VERTEX_EOL);
        }
        return 0;
    }
    assert(pvr.draws < TRACE_LIMIT);
    struct draw *draw = &pvr.draw[pvr.draws];
    draw->list = list;
    if(bytes == sizeof(draw->vertices)) {
        assert(pvr.draws);
        draw->header = pvr.draw[pvr.draws - 1].header;
    } else {
        assert(bytes == sizeof(draw->header) + sizeof(draw->vertices));
        memcpy(&draw->header, data, sizeof(draw->header));
        data = (const char *)data + sizeof(draw->header);
    }
    memcpy(draw->vertices, data, sizeof(draw->vertices));
    assert(draw->vertices[0].flags == PVR_CMD_VERTEX);
    assert(draw->vertices[3].flags == PVR_CMD_VERTEX_EOL);
    ++pvr.draws;
    return 0;
}

int pvr_set_pal_entries(uint32_t first, const uint32_t *values, size_t count) {
    assert(first <= 768 && !(first % 256) && count == 256);
    if(pvr.palette_fail) {
        errno = ENODEV;
        return -1;
    }
    ++pvr.palette_calls;
    pvr.palette_first = first;
    memcpy(pvr.palette, values, sizeof(pvr.palette));
    return 0;
}

int pvr_scene_finish_tracked(pvr_render_ticket_t *ticket) {
    if(pvr.finish_fail) {
        errno = EBUSY;
        return -1;
    }
    ticket->id = ++pvr.next_ticket;
    return 0;
}

int pvr_render_ticket_get_stage(const pvr_render_ticket_t *ticket,
    pvr_render_stage_t *stage) {
    assert(ticket->id && ticket->id <= pvr.next_ticket);
    if(ticket->id == pvr.bad_ticket) {
        errno = ENOENT;
        return -1;
    }
    *stage = ticket->id <= pvr.displayed ? PVR_RENDER_STAGE_DISPLAYED
        : ticket->id <= pvr.complete ? PVR_RENDER_STAGE_COMPLETE : PVR_RENDER_STAGE_QUEUED;
    return 0;
}

enum { IMAGE_WIDTH = 320, IMAGE_HEIGHT = 240, TEX_WIDTH = 512, TEX_HEIGHT = 256 };
enum { TEX_WORDS = TEX_WIDTH * TEX_HEIGHT };

static struct {
    size_t alloc_calls, live, releases, fail_alloc, address_calls, fail_address, uploads;
    bool dma_busy, mask_busy;
    size_t mask_uploads;
    pvr_ptr_t uploaded, uploaded_mask;
    const void *upload_source, *mask_source;
    uint16_t pixels[1024 * 512];
    uint8_t mask[1024 * 1024];
} vram;

int pvr_txr_surface_alloc(pvr_txr_surface_t *surface, uint32_t width, uint32_t height,
    pvr_txr_surface_format_t format, pvr_txr_surface_layout_t layout, bool mipmapped) {
    bool mask = format == PVR_TXR_SURFACE_PAL8BPP;
    assert(!mipmapped && texture_geometry_valid(width, height, mask));
    assert(mask ? layout == PVR_TXR_SURFACE_TWIDDLED
        : format == PVR_TXR_SURFACE_RGB565 && layout == PVR_TXR_SURFACE_LINEAR);
    if(++vram.alloc_calls == vram.fail_alloc) {
        errno = ENOMEM;
        return -1;
    }
    surface->vram = (void *)(uintptr_t)(0xa4000000u +
        vram.alloc_calls * TEX_WORDS * sizeof(uint16_t));
    surface->format = format;
    surface->width = width;
    surface->height = height;
    ++vram.live;
    return 0;
}

int pvr_txr_surface_get_texture_address(const pvr_txr_surface_t *surface, pvr_ptr_t *address) {
    assert(surface->vram);
    if(++vram.address_calls == vram.fail_address) {
        errno = EFAULT;
        return -1;
    }
    *address = surface->vram;
    return 0;
}

int pvr_txr_surface_upload(const pvr_txr_surface_t *surface, const void *data,
    size_t bytes, pvr_txr_transfer_t transfer) {
    bool mask = surface->format == PVR_TXR_SURFACE_PAL8BPP;
    assert(surface->vram && bytes == (size_t)surface->width * surface->height * (mask ? 1 : 2) &&
        !(31u & (uintptr_t)data));
    assert(transfer == PVR_TXR_TRANSFER_DMA);
    if(vram.dma_busy || (mask && vram.mask_busy)) {
        errno = EINPROGRESS;
        return -1;
    }
    if(mask) {
        memcpy(vram.mask, data, bytes);
        vram.uploaded_mask = surface->vram;
        vram.mask_source = data;
        ++vram.mask_uploads;
    } else {
        memcpy(vram.pixels, data, bytes);
        vram.uploaded = surface->vram;
        vram.upload_source = data;
        ++vram.uploads;
    }
    return 0;
}

void pvr_txr_surface_release(pvr_txr_surface_t *surface) {
    assert(surface->vram && vram.live);
    surface->vram = NULL;
    --vram.live;
    ++vram.releases;
    errno = 0;
}

struct fixture {
    struct kosdec_sfd_pvr_title title;
    struct kosdec_sfd_pvr_slot slots[TEXTURES];
    struct kosdec_sfd_render_backend backend;
    struct kosdec_sfd_present *present;
    pvr_ptr_t textures[TEXTURES];
    size_t uploads;
};

static enum kosdec_sfd_render_event upload(void *context, size_t slot,
    const struct kosdec_sfd_mpeg_frame *frame) {
    struct fixture *f = context;
    assert(slot < TEXTURES && frame->y && frame->cb && frame->cr);
    ++f->uploads;
    return KOSDEC_SFD_RENDER_OK;
}

static void init_title(struct fixture *f, struct kosdec_sfd_pvr_scene *scene,
    uintptr_t vram) {
    size_t bytes = kosdec_sfd_present_workspace_size(TEXTURES);
    void *memory = NULL;
    assert(!posix_memalign(&memory, kosdec_sfd_present_workspace_alignment(), bytes));
    f->present = kosdec_sfd_present_init(memory, bytes, TEXTURES);
    assert(f->present);
    f->textures[0] = (pvr_ptr_t)vram;
    f->textures[1] = (pvr_ptr_t)(vram + 512u * 256u * 2u);
    assert(kosdec_sfd_pvr_title_init(&f->title, scene, f->textures, f->slots,
        TEXTURES, upload, f, &f->backend));
    assert(kosdec_sfd_present_bind_renderer(f->present, &f->backend));
    assert(kosdec_sfd_present_set_immediate(f->present));
    assert(kosdec_sfd_present_set_draw_mode(f->present, KOSDEC_SFD_DRAW_WINDOW, 640, 480));
}

static void queue_picture(struct fixture *f, size_t index) {
    static const uint8_t y[320 * 240], chroma[160 * 120];
    const struct kosdec_sfd_mpeg_frame frame = {
        .y = y, .cb = chroma, .cr = chroma, .index = index
    };
    assert(kosdec_sfd_present_stage(f->present, &frame) == KOSDEC_SFD_PRESENT_OK);
}

static void stage(struct fixture *f, size_t index) {
    queue_picture(f, index);
    assert(kosdec_sfd_present_upload(f->present) == KOSDEC_SFD_PRESENT_OK);
}

static uint64_t shown(struct fixture *f) {
    struct kosdec_sfd_render_counts counts;
    assert(kosdec_sfd_present_get_render_counts(f->present, &counts));
    return counts.displayed;
}

static void vertex_buffer_binding(void) {
    _Alignas(32) static uint8_t opaque[384], translucent[704], replacement[384];
    static const pvr_ptr_t masks[TEXTURES] = {
        (pvr_ptr_t)0x300000, (pvr_ptr_t)0x340000
    };
    struct vertex_buffer_model model = {0};
    vertex_buffers = &model;
    void *previous = replacement;
    assert(kosdec_sfd_pvr_set_vertex_buffer((pvr_list_t)1, opaque, sizeof(opaque), &previous) ==
        -1 && errno == EINVAL && !model.bind_calls && previous == replacement);
    assert(kosdec_sfd_pvr_set_vertex_buffer(PVR_LIST_OP_POLY, opaque + 1, sizeof(opaque),
        &previous) == -1 && errno == EINVAL && previous == replacement);
    assert(kosdec_sfd_pvr_set_vertex_buffer(PVR_LIST_OP_POLY, opaque, sizeof(opaque) - 1,
        &previous) == -1 && errno == EINVAL && previous == replacement);
    assert(!kosdec_sfd_pvr_set_vertex_buffer(PVR_LIST_OP_POLY, opaque, sizeof(opaque), &previous)
        && !previous);
    assert(!kosdec_sfd_pvr_set_vertex_buffer(PVR_LIST_TR_POLY, translucent,
        sizeof(translucent), NULL));
    memset(opaque, 0xa5, sizeof(opaque));
    memset(translucent, 0xa5, sizeof(translucent));
    memset(replacement, 0xa5, sizeof(replacement));

    struct kosdec_sfd_pvr_scene scene = {0};
    struct fixture solid = {0}, masked = {0};
    assert(!kosdec_sfd_pvr_scene_enable_luma(&scene, 0));
    init_title(&solid, &scene, 0x10000);
    init_title(&masked, &scene, 0x100000);
    masked.title.masks = masks;
    assert(kosdec_sfd_pvr_set_blend(&masked.title, KOSDEC_SFD_BLEND_LUMA));

    const size_t quad = sizeof(pvr_poly_hdr_t) + sizeof(pvr.draw[0].vertices);
    for(unsigned bank = 0; bank < 2; ++bank) {
        model.bank = bank;
        model.written[0] = model.written[1] = 0;
        stage(&solid, bank);
        stage(&masked, bank);
        model.active = true;
        assert(kosdec_sfd_pvr_scene_open(&scene));
        previous = NULL;
        assert(kosdec_sfd_pvr_set_vertex_buffer(PVR_LIST_OP_POLY, replacement,
            sizeof(replacement), &previous) == -1 && errno == EBUSY && !previous);
        assert(kosdec_sfd_present_draw(solid.present) == KOSDEC_SFD_PRESENT_OK);
        assert(kosdec_sfd_present_draw(masked.present) == KOSDEC_SFD_PRESENT_OK);
        assert(model.written[0] == quad && model.written[1] == 2 * quad);
        assert(!kosdec_sfd_pvr_scene_finish(&scene));
        model.active = false;
        model.queued = true;
        assert(kosdec_sfd_pvr_set_vertex_buffer(PVR_LIST_OP_POLY, replacement,
            sizeof(replacement), &previous) == -1 && errno == EBUSY && !previous);
        uint8_t *op = (bank ? replacement : opaque) + bank * (sizeof(opaque) / 2);
        uint8_t *tr = translucent + bank * (sizeof(translucent) / 2);
        pvr_poly_hdr_t header;
        memcpy(&header, op, sizeof(header));
        assert(header.texture == solid.textures[bank] && op[quad] == 0xa5);
        memcpy(&header, tr, sizeof(header));
        assert(header.texture == masks[bank]);
        memcpy(&header, tr + quad, sizeof(header));
        assert(header.texture == masked.textures[bank] && tr[2 * quad] == 0xa5);
        if(!bank) {
            assert(opaque[sizeof(opaque) / 2] == 0xa5 &&
                translucent[sizeof(translucent) / 2] == 0xa5);
            model.queued = false;
            assert(!kosdec_sfd_pvr_set_vertex_buffer(PVR_LIST_OP_POLY, replacement,
                sizeof(replacement), &previous) && previous == opaque);
            /* The old staging buffer is reusable before texture display. */
            memset(opaque, 0x7a, sizeof(opaque));
            assert(kosdec_sfd_present_retire(solid.present) == KOSDEC_SFD_PRESENT_RETRY);
        } else {
            assert(opaque[0] == 0x7a && opaque[sizeof(opaque) / 2] == 0x7a &&
                replacement[0] == 0xa5);
        }
        model.queued = false;
        pvr.displayed = pvr.next_ticket;
        assert(kosdec_sfd_present_retire(solid.present) == KOSDEC_SFD_PRESENT_OK);
        assert(kosdec_sfd_present_retire(masked.present) == KOSDEC_SFD_PRESENT_OK);
    }
    assert(kosdec_sfd_present_stop_render(solid.present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_stop_render(masked.present) == KOSDEC_SFD_PRESENT_OK);
    free(solid.present);
    free(masked.present);
    vertex_buffers = NULL;
    memset(&pvr, 0, sizeof(pvr));
    puts("SFD VERTEX BUFFER PASS OP and masked TR banks, busy refusal and checked replacement");
}

static void repeat_count(void) {
    struct kosdec_sfd_pvr_scene scene = {0};
    struct fixture titles[2] = {0};
    memset(&pvr, 0, sizeof(pvr));
    for(size_t i = 0; i < 2; ++i) {
        init_title(&titles[i], &scene, i * 0x100000);
        assert(kosdec_sfd_present_enable_redraw(titles[i].present));
    }
    struct kosdec_sfd_present *a = titles[0].present;
    struct kosdec_sfd_present *b = titles[1].present;
    stage(&titles[0], 7);
    stage(&titles[1], 7);
    assert(kosdec_sfd_present_draw(a) == KOSDEC_SFD_PRESENT_RETRY);
    assert(!kosdec_sfd_pvr_scene_get_repeat_count(&scene));

    assert(kosdec_sfd_pvr_scene_open(&scene));
    assert(kosdec_sfd_present_draw(a) == KOSDEC_SFD_PRESENT_OK);
    assert(!kosdec_sfd_pvr_scene_get_repeat_count(&scene));
    assert(kosdec_sfd_present_draw(b) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_pvr_scene_get_repeat_count(&scene) == 1);
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    pvr.complete = pvr.displayed = pvr.next_ticket;
    assert(kosdec_sfd_present_retire(a) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_retire(b) == KOSDEC_SFD_PRESENT_OK);

    assert(kosdec_sfd_pvr_scene_open(&scene));
    assert(kosdec_sfd_present_draw(a) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_pvr_scene_get_repeat_count(&scene) == 2);
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    pvr.complete = pvr.displayed = pvr.next_ticket;
    assert(kosdec_sfd_present_retire(a) == KOSDEC_SFD_PRESENT_OK);

    stage(&titles[0], 9);
    stage(&titles[1], 0);
    assert(kosdec_sfd_pvr_scene_open(&scene));
    assert(kosdec_sfd_present_draw(a) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_pvr_scene_get_repeat_count(&scene) == 2);
    assert(kosdec_sfd_present_draw(b) == KOSDEC_SFD_PRESENT_OK);
    assert(!kosdec_sfd_pvr_scene_get_repeat_count(&scene));
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    pvr.complete = pvr.displayed = pvr.next_ticket;
    assert(kosdec_sfd_present_retire(a) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_retire(b) == KOSDEC_SFD_PRESENT_OK);
    free(a);
    free(b);
    memset(&pvr, 0, sizeof(pvr));
    puts("SFD RENDER REPEAT PASS shared selection, redraw, scene rollover and reset");
}

static void shared_scene(void) {
    struct kosdec_sfd_pvr_scene scene = {0};
    struct fixture f[TITLES] = {0};
    struct kosdec_sfd_present *renderers[TITLES + 1];
    struct kosdec_sfd_draw_pass_result results[TITLES + 1];
    for(size_t i = 0; i < TITLES; ++i) {
        init_title(&f[i], &scene, i * 512u * 256u * 2u * TEXTURES);
        queue_picture(&f[i], 0);
        renderers[i] = f[i].present;
    }
    renderers[TITLES] = NULL;
    assert(kosdec_sfd_pvr_set_blend(&f[1].title, KOSDEC_SFD_BLEND_TRANSLUCENT));
    assert(kosdec_sfd_pvr_set_blend(&f[2].title, KOSDEC_SFD_BLEND_ADDITIVE));
    assert(!kosdec_sfd_pvr_set_blend(&f[2].title, (enum kosdec_sfd_blend)99));
    assert(kosdec_sfd_present_upload(f[0].present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(f[0].present) == KOSDEC_SFD_PRESENT_RETRY);
    assert(kosdec_sfd_pvr_scene_open(&scene));
    assert(!kosdec_sfd_pvr_scene_open(&scene));
    enum kosdec_sfd_present_result uploads[TITLES + 1];
    assert(kosdec_sfd_present_service_pass(renderers, TITLES + 1, uploads,
        renderers, TITLES + 1, results));
    assert(uploads[0] == KOSDEC_SFD_PRESENT_EMPTY && uploads[1] == KOSDEC_SFD_PRESENT_OK &&
           uploads[2] == KOSDEC_SFD_PRESENT_OK && uploads[TITLES] == KOSDEC_SFD_PRESENT_EMPTY);
    assert(results[TITLES].draw == KOSDEC_SFD_PRESENT_EMPTY);
    for(size_t i = 0; i < TITLES; ++i) {
        assert(results[i].draw == KOSDEC_SFD_PRESENT_OK);
        assert(f[i].slots[0].pending);
        assert(kosdec_sfd_present_retire(f[i].present) == KOSDEC_SFD_PRESENT_RETRY);
        assert(pvr.draw[i].header.texture == f[TITLES - 1 - i].textures[0]);
    }
    assert(pvr.draws == 3);
    assert(pvr.draw[0].list == PVR_LIST_TR_POLY &&
        pvr.draw[0].header.src == PVR_BLEND_SRCALPHA &&
        pvr.draw[0].header.dst == PVR_BLEND_ONE);
    assert(pvr.draw[1].list == PVR_LIST_TR_POLY &&
        pvr.draw[1].header.src == PVR_BLEND_SRCALPHA &&
        pvr.draw[1].header.dst == PVR_BLEND_INVSRCALPHA);
    assert(pvr.draw[2].list == PVR_LIST_OP_POLY &&
        pvr.draw[2].header.src == PVR_BLEND_ONE &&
        pvr.draw[2].header.dst == PVR_BLEND_ZERO);
    assert(pvr.draw[2].header.filter == PVR_FILTER_BILINEAR);

    pvr.finish_fail = true;
    assert(kosdec_sfd_pvr_scene_finish(&scene) == -1 && errno == EBUSY);
    assert(!kosdec_sfd_pvr_scene_open(&scene));
    assert(f[0].backend.upload(f[0].backend.context, 0, NULL) == KOSDEC_SFD_RENDER_RETRY);
    pvr.finish_fail = false;
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    for(size_t i = 0; i < TITLES; ++i)
        assert(f[i].slots[0].ticket.id == 1);

    stage(&f[0], 0);
    assert(kosdec_sfd_pvr_scene_open(&scene));
    assert(kosdec_sfd_present_draw(f[0].present) == KOSDEC_SFD_PRESENT_OK);
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    assert(f[0].slots[1].ticket.id == 2);
    assert(kosdec_sfd_present_stop_render(f[0].present) == KOSDEC_SFD_PRESENT_BUSY);
    pvr.complete = 2;
    assert(kosdec_sfd_present_retire(f[0].present) == KOSDEC_SFD_PRESENT_RETRY);
    pvr.displayed = 1;
    pvr.bad_ticket = 1;
    assert(kosdec_sfd_present_retire(f[1].present) == KOSDEC_SFD_PRESENT_RENDER_ERROR);
    assert(f[1].slots[0].ticket.id == 1);
    pvr.bad_ticket = 0;
    for(size_t i = 0; i < TITLES; ++i) {
        assert(kosdec_sfd_present_retire(f[i].present) == KOSDEC_SFD_PRESENT_OK);
        assert(shown(&f[i]) == 1);
    }
    assert(kosdec_sfd_present_retire(f[0].present) == KOSDEC_SFD_PRESENT_RETRY);
    pvr.displayed = 2;
    assert(kosdec_sfd_present_retire(f[0].present) == KOSDEC_SFD_PRESENT_OK);
    assert(shown(&f[0]) == 2);
    for(size_t i = 0; i < TITLES; ++i)
        assert(kosdec_sfd_present_stop_render(f[i].present) == KOSDEC_SFD_PRESENT_OK);

    /* Stage AUTO only after the previous scene's slots have retired. */
    assert(kosdec_sfd_present_set_draw_mode(f[0].present, KOSDEC_SFD_DRAW_AUTO, 640, 576));
    assert(!kosdec_sfd_present_set_draw_mode(f[0].present, KOSDEC_SFD_DRAW_WINDOW, 640, 0));
    assert(kosdec_sfd_present_restart_render(f[0].present));
    assert(kosdec_sfd_present_set_immediate(f[0].present));
    stage(&f[0], 0);
    assert(kosdec_sfd_pvr_scene_open(&scene));
    assert(kosdec_sfd_present_draw_pass(renderers, 1, results));
    assert(results[0].draw == KOSDEC_SFD_PRESENT_OK);
    const struct draw *auto_draw = &pvr.draw[pvr.draws - 1];
    assert(auto_draw->header.filter == PVR_FILTER_BILINEAR);
    assert(auto_draw->vertices[0].x == 0 && auto_draw->vertices[0].y == 49 &&
           auto_draw->vertices[0].u == 0.25f / 512 && auto_draw->vertices[0].v == 0.25f / 256);
    assert(auto_draw->vertices[3].x == 638 && auto_draw->vertices[3].y == 527 &&
           auto_draw->vertices[3].u == 319.25f / 512 && auto_draw->vertices[3].v == 239.25f / 256);
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    assert(!shown(&f[0]));
    pvr.displayed = pvr.next_ticket;
    assert(kosdec_sfd_present_retire(f[0].present) == KOSDEC_SFD_PRESENT_OK);
    assert(shown(&f[0]) == 1);
    assert(kosdec_sfd_present_stop_render(f[0].present) == KOSDEC_SFD_PRESENT_OK);
    for(size_t i = 0; i < TITLES; ++i)
        free(f[i].present);
}

static void partial_quad(void) {
    struct kosdec_sfd_pvr_scene scene = {0};
    struct fixture f = {0};
    struct kosdec_sfd_surface_point storage[8];
    init_title(&f, &scene, 0);
    assert(kosdec_sfd_present_set_surfaces(f.present, storage, sizeof(storage), 8));
    assert(kosdec_sfd_present_set_draw_mode(f.present, KOSDEC_SFD_DRAW_SURFACES, 640, 480));
    const struct kosdec_sfd_surface_point point = {
        .x = 10, .y = 20, .depth = 4, .image_x = 64, .image_y = 128,
        .argb = UINT32_C(0x44112233), .offset_argb = UINT32_C(0x00030201)
    };
    assert(kosdec_sfd_present_set_surface_point(f.present, 0, &point));
    stage(&f, 0);
    assert(kosdec_sfd_pvr_scene_open(&scene));
    pvr.fail_call = pvr.calls + 1;
    assert(kosdec_sfd_present_draw(f.present) == KOSDEC_SFD_PRESENT_RENDER_ERROR);
    assert(!scene.count && !f.slots[0].pending);
    pvr.fail_call = pvr.calls + 2;
    assert(kosdec_sfd_present_draw(f.present) == KOSDEC_SFD_PRESENT_RENDER_ERROR);
    assert(scene.count == 1 && f.slots[0].pending);
    const pvr_vertex_t *vertex = &pvr.draw[pvr.draws - 1].vertices[0];
    assert(vertex->x == 10 && vertex->y == 20 && vertex->z == 0.25f &&
        vertex->u == 0.125f && vertex->v == 0.5f &&
        vertex->argb == point.argb && vertex->oargb == point.offset_argb);
    assert(kosdec_sfd_present_stop_render(f.present) == KOSDEC_SFD_PRESENT_BUSY);
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    pvr.displayed = pvr.next_ticket;
    assert(kosdec_sfd_present_retire(f.present) == KOSDEC_SFD_PRESENT_OK);
    assert(!shown(&f));
    assert(kosdec_sfd_present_stop_render(f.present) == KOSDEC_SFD_PRESENT_OK);
    free(f.present);
}

static void emit_movie_object(const struct kosdec_sfd_pvr_surface *surface) {
    pvr_poly_cxt_t cxt;
    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, surface->format,
        surface->texture_width, surface->texture_height, surface->texture, PVR_FILTER_NONE);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.specular = true;

    struct { pvr_poly_hdr_t header; pvr_vertex_t vertices[4]; } quad = {0};
    pvr_poly_compile(&quad.header, &cxt);
    for(size_t i = 0; i < 4; ++i) {
        quad.vertices[i] = (pvr_vertex_t){
            .flags = i == 3 ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX,
            .x = 40 + (i & 1 ? 144 : 0), .y = 80 + (i & 2 ? 108 : 0), .z = 1,
            .u = i & 1 ? (float)surface->width / surface->texture_width : 0,
            .v = i & 2 ? (float)surface->height / surface->texture_height : 0,
            .argb = UINT32_C(0xffffffff)
        };
    }
    assert(!pvr_list_prim(PVR_LIST_OP_POLY, &quad, sizeof(quad)));
}

static void surface_readback(void) {
    memset(&pvr, 0, sizeof(pvr));
    struct kosdec_sfd_pvr_scene scene = {0};
    struct fixture f = {0};
    init_title(&f, &scene, 0);
    struct kosdec_sfd_pvr_renderer image, untouched = {.binding = &scene};
    assert(kosdec_sfd_pvr_get_renderer(f.present, KOSDEC_SFD_PVR_IMAGE, &image));
    assert(!kosdec_sfd_pvr_get_renderer(f.present, KOSDEC_SFD_PVR_MASK, &untouched) &&
           untouched.binding == &scene);
    assert(!kosdec_sfd_pvr_get_renderer(f.present, (enum kosdec_sfd_pvr_plane)2, &untouched));
    struct kosdec_sfd_pvr_renderer_info info;
    assert(kosdec_sfd_pvr_renderer_get_info(&image, &info));
    assert(info.slots == TEXTURES && info.width == 320 && info.height == 240 &&
        info.texture_width == 512 && info.texture_height == 256 &&
        info.format == (PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED));
    assert(!f.uploads && !pvr.calls && !scene.sample_count);

    struct fixture other = {0};
    init_title(&other, &scene, 0x100000);
    struct kosdec_sfd_pvr_renderer other_image;
    assert(kosdec_sfd_pvr_get_renderer(other.present, KOSDEC_SFD_PVR_IMAGE, &other_image));
    assert(other_image.binding != image.binding);
    other_image.present = f.present;
    assert(!kosdec_sfd_pvr_renderer_get_info(&other_image, &info));
    assert(kosdec_sfd_present_stop_render(other.present) == KOSDEC_SFD_PRESENT_OK);
    free(other.present);

    assert(kosdec_sfd_present_enable_redraw(f.present));
    struct kosdec_sfd_display display;
    assert(kosdec_sfd_present_get_display(f.present, &display));
    display.visible = false;
    assert(kosdec_sfd_present_set_display(f.present, &display));
    stage(&f, 7);

    struct kosdec_sfd_pvr_surface view = {.width = 99};
    assert(kosdec_sfd_pvr_borrow_surface(f.present, &view) == KOSDEC_SFD_PRESENT_BUSY);
    assert(view.width == 99 && kosdec_sfd_pvr_scene_open(&scene));
    assert(kosdec_sfd_pvr_borrow_surface(f.present, &view) == KOSDEC_SFD_PRESENT_EMPTY);
    assert(!view.width && !view.height && !view.texture);
    assert(kosdec_sfd_present_draw(f.present) == KOSDEC_SFD_PRESENT_OK);
    assert(!pvr.draws);
    assert(kosdec_sfd_pvr_renderer_borrow(&image, &view) == KOSDEC_SFD_PRESENT_OK);
    assert(view.picture_index == 7 && view.texture == f.textures[0] &&
           view.width == 320 && view.height == 240 &&
           view.texture_width == 512 && view.texture_height == 256);
    assert(kosdec_sfd_pvr_borrow_surface(f.present, &view) == KOSDEC_SFD_PRESENT_BUSY);
    emit_movie_object(&view);
    assert(pvr.draws == 1 && pvr.draw[0].header.texture == f.textures[0] &&
           pvr.draw[0].vertices[3].u == 0.625f && pvr.draw[0].vertices[3].v == 0.9375f);
    assert(kosdec_sfd_present_retire(f.present) == KOSDEC_SFD_PRESENT_RETRY);
    pvr.finish_fail = true;
    assert(kosdec_sfd_pvr_scene_finish(&scene) == -1);
    assert(kosdec_sfd_pvr_retire_surface(f.present) == KOSDEC_SFD_PRESENT_RETRY);
    pvr.finish_fail = false;
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    assert(kosdec_sfd_pvr_retire_surface(f.present) == KOSDEC_SFD_PRESENT_RETRY);
    pvr.bad_ticket = 1;
    assert(kosdec_sfd_pvr_retire_surface(f.present) == KOSDEC_SFD_PRESENT_RENDER_ERROR);
    assert(kosdec_sfd_present_retire(f.present) == KOSDEC_SFD_PRESENT_RETRY);
    pvr.bad_ticket = 0;
    pvr.complete = 1;
    assert(kosdec_sfd_pvr_retire_surface(f.present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_retire(f.present) == KOSDEC_SFD_PRESENT_OK);
    assert(!shown(&f));

    assert(kosdec_sfd_pvr_scene_open(&scene));
    assert(kosdec_sfd_pvr_borrow_surface(f.present, &view) == KOSDEC_SFD_PRESENT_OK);
    assert(view.picture_index == 7 && view.texture == f.textures[0]);
    stage(&f, 8);
    assert(kosdec_sfd_present_draw(f.present) == KOSDEC_SFD_PRESENT_RETRY);
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    pvr.complete = 2;
    assert(kosdec_sfd_pvr_retire_surface(f.present) == KOSDEC_SFD_PRESENT_OK);

    display.visible = true;
    assert(kosdec_sfd_present_set_display(f.present, &display));
    assert(kosdec_sfd_pvr_scene_open(&scene));
    assert(kosdec_sfd_present_draw(f.present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_pvr_borrow_surface(f.present, &view) == KOSDEC_SFD_PRESENT_OK);
    assert(view.picture_index == 8 && view.texture == f.textures[1]);
    assert(kosdec_sfd_present_stop_render(f.present) == KOSDEC_SFD_PRESENT_BUSY);
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    assert(kosdec_sfd_pvr_retire_surface(f.present) == KOSDEC_SFD_PRESENT_RETRY);
    pvr.complete = 3;
    assert(kosdec_sfd_pvr_retire_surface(f.present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_retire(f.present) == KOSDEC_SFD_PRESENT_RETRY);
    assert(kosdec_sfd_present_stop_render(f.present) == KOSDEC_SFD_PRESENT_BUSY);
    pvr.displayed = 3;
    assert(kosdec_sfd_present_retire(f.present) == KOSDEC_SFD_PRESENT_OK);
    assert(shown(&f) == 1);
    assert(kosdec_sfd_present_stop_render(f.present) == KOSDEC_SFD_PRESENT_OK);
    struct kosdec_sfd_pvr_renderer stopped;
    assert(kosdec_sfd_pvr_get_renderer(f.present, KOSDEC_SFD_PVR_IMAGE, &stopped));
    assert(stopped.binding == image.binding && stopped.present == image.present &&
           stopped.plane == image.plane && kosdec_sfd_pvr_renderer_get_info(&image, &info));
    assert(kosdec_sfd_pvr_renderer_borrow(&image, &view) == KOSDEC_SFD_PRESENT_INVALID);
    assert(kosdec_sfd_present_restart_render(f.present));
    assert(kosdec_sfd_pvr_scene_open(&scene));
    assert(kosdec_sfd_pvr_renderer_borrow(&image, &view) == KOSDEC_SFD_PRESENT_EMPTY);
    assert(!view.width && !view.texture);
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    assert(kosdec_sfd_present_stop_render(f.present) == KOSDEC_SFD_PRESENT_OK);
    free(f.present);
    puts("SFD PVR IMAGE RENDERER PASS identity, layout, foreign binding, stop and restart");
    puts("SFD PVR SURFACE PASS current hidden movie geometry and checked reader retirement");
}

static void managed_movie(void) {
    memset(&pvr, 0, sizeof(pvr));
    memset(&vram, 0, sizeof(vram));
    const struct kosdec_sfd_title_config config = {
        .video_coded_bytes = 65536, .input_queue_bytes = 4096, .picture_slots = 2,
        .external_decoder = true
    };
    struct kosdec_sfd_workspace_requirements work, ordinary;
    assert(kosdec_sfd_title_measure(&config, &ordinary));
    assert(kosdec_sfd_pvr_movie_measure(&config, &work));
    assert(work.bytes > ordinary.bytes && work.alignment >= 32);
    assert(work.decoder_bytes == ordinary.decoder_bytes &&
        work.decoder_alignment == ordinary.decoder_alignment);
    struct kosdec_sfd_title_storage storage = {
        .bytes = work.bytes, .decoder_bytes = work.decoder_bytes
    };
    assert(!posix_memalign(&storage.memory, work.alignment, work.bytes));
    assert(!posix_memalign(&storage.decoder_memory, work.decoder_alignment, work.decoder_bytes));
    memset(storage.memory, 0x5a, work.bytes);
    struct kosdec_sfd_pvr_scene scene = {0};
    struct kosdec_sfd_pvr_movie *movie = storage.memory;

    --storage.bytes;
    assert(kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &movie) == -1);
    assert(errno == EINVAL && movie == storage.memory && !vram.alloc_calls);
    ++storage.bytes;
    vram.fail_alloc = 2;
    assert(kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &movie) == -1);
    assert(errno == ENOMEM && movie == storage.memory && !vram.live && vram.releases == 1);
    vram.fail_address = vram.address_calls + 2;
    assert(kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &movie) == -1);
    assert(errno == EFAULT && movie == storage.memory && !vram.live && vram.releases == 3);

    assert(!kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &movie));
    const struct kosdec_sfd_title_parts *parts = kosdec_sfd_pvr_movie_parts(movie);
    assert(parts && parts->player && parts->present && vram.live == 2);
    struct kosdec_sfd_present *present = parts->present;
    assert(kosdec_sfd_present_set_immediate(present));
    assert(kosdec_sfd_present_set_draw_mode(present, KOSDEC_SFD_DRAW_WINDOW, 640, 480));
    assert(kosdec_sfd_present_enable_redraw(present));
    assert(kosdec_sfd_pvr_movie_set_blend(movie, KOSDEC_SFD_BLEND_ADDITIVE));

    static uint8_t y[IMAGE_WIDTH * IMAGE_HEIGHT], cb[IMAGE_WIDTH * IMAGE_HEIGHT / 4],
        cr[IMAGE_WIDTH * IMAGE_HEIGHT / 4];
    memset(y, 16, sizeof(y));
    memset(cb, 128, sizeof(cb));
    memset(cr, 128, sizeof(cr));
    y[IMAGE_WIDTH - 1] = 235;
    y[IMAGE_WIDTH] = 235;
    y[sizeof(y) - 1] = 235;
    struct kosdec_sfd_mpeg_frame frame = {.y = y, .cb = cb, .cr = cr, .index = 17};
    assert(kosdec_sfd_present_stage(present, &frame) == KOSDEC_SFD_PRESENT_OK);
    vram.dma_busy = true;
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_RETRY && !vram.uploads);
    vram.dma_busy = false;
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_OK && vram.uploads == 1);
    assert(vram.pixels[0] == 0 && vram.pixels[IMAGE_WIDTH - 1] == 0xffff &&
        vram.pixels[IMAGE_WIDTH] == 0 && vram.pixels[TEX_WIDTH] == 0xffff &&
        vram.pixels[(IMAGE_HEIGHT - 1) * TEX_WIDTH + IMAGE_WIDTH - 1] == 0xffff &&
        vram.pixels[IMAGE_HEIGHT * TEX_WIDTH] == 0 && vram.pixels[TEX_WORDS - 1] == 0);

    assert(kosdec_sfd_pvr_scene_open(&scene));
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_OK);
    assert(pvr.draws == 1 && pvr.draw[0].header.texture == vram.uploaded &&
        pvr.draw[0].list == PVR_LIST_TR_POLY && pvr.draw[0].header.dst == PVR_BLEND_ONE);
    struct kosdec_sfd_pvr_surface view = {.width = 99};
    assert(kosdec_sfd_pvr_borrow_mask(present, &view, NULL) == KOSDEC_SFD_PRESENT_EMPTY);
    assert(!view.width && !view.texture);
    assert(!kosdec_sfd_pvr_movie_set_blend(movie, KOSDEC_SFD_BLEND_LUMA));
    assert(!kosdec_sfd_pvr_movie_set_luma_table(movie, NULL));
    assert(kosdec_sfd_pvr_borrow_surface(present, &view) == KOSDEC_SFD_PRESENT_OK);
    assert(view.texture == vram.uploaded && view.picture_index == 17);
    emit_movie_object(&view);
    assert(kosdec_sfd_pvr_movie_destroy(movie) == KOSDEC_SFD_PLAYER_BUSY);
    assert(vram.live == 2 && vram.releases == 3 && kosdec_sfd_pvr_movie_parts(movie) == parts);
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    pvr.complete = pvr.next_ticket;
    assert(kosdec_sfd_pvr_retire_surface(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_pvr_movie_destroy(movie) == KOSDEC_SFD_PLAYER_BUSY && vram.live == 2);
    pvr.displayed = pvr.next_ticket;
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_pvr_movie_destroy(movie) == KOSDEC_SFD_PLAYER_OK);
    assert(kosdec_sfd_pvr_movie_destroy(movie) == KOSDEC_SFD_PLAYER_OK);
    assert(!kosdec_sfd_pvr_movie_parts(movie) && !vram.live && vram.releases == 5);
    free(storage.decoder_memory);
    free(storage.memory);
    puts("SFD PVR CREATE PASS allocation rollback, RGB565 stride and checked release");
}

static size_t mask_index(unsigned x, unsigned y) {
    size_t byte = 0;
    for(unsigned bit = 0; bit < 9; ++bit) {
        byte |= (x & 1u) << (2u * bit + 1);
        byte |= (y & 1u) << (2u * bit);
        x >>= 1;
        y >>= 1;
    }
    return byte;
}

static void luma_movie(void) {
    memset(&pvr, 0, sizeof(pvr));
    memset(&vram, 0, sizeof(vram));
    struct kosdec_sfd_pvr_scene scene = {0};
    assert(kosdec_sfd_pvr_scene_enable_luma(&scene, 4) == -1 && errno == EINVAL);
    pvr.palette_fail = true;
    assert(kosdec_sfd_pvr_scene_enable_luma(&scene, 3) == -1 && errno == ENODEV &&
        !scene.luma_enabled);
    pvr.palette_fail = false;
    assert(!kosdec_sfd_pvr_scene_enable_luma(&scene, 3) && pvr.palette_calls == 1);
    assert(pvr.palette_first == 768);
    assert(kosdec_sfd_pvr_scene_enable_luma(&scene, 2) == -1 && errno == EBUSY);
    for(unsigned alpha = 0; alpha < 256; ++alpha)
        assert(pvr.palette[alpha] == (uint32_t)alpha << 24);

    const struct kosdec_sfd_title_config config = {
        .video_coded_bytes = 65536, .picture_slots = 2
    };
    struct kosdec_sfd_workspace_requirements work;
    assert(kosdec_sfd_pvr_movie_measure(&config, &work));
    struct kosdec_sfd_title_storage storage = {.bytes = work.bytes};
    assert(!posix_memalign(&storage.memory, work.alignment, work.bytes));
    struct kosdec_sfd_pvr_movie *movie = NULL;
    vram.fail_alloc = 4;
    assert(kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &movie) == -1);
    assert(errno == ENOMEM && !movie && !vram.live && vram.releases == 3);
    assert(!kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &movie));
    assert(vram.live == 4);
    struct kosdec_sfd_present *present = kosdec_sfd_pvr_movie_parts(movie)->present;
    struct kosdec_sfd_pvr_renderer image, opacity;
    struct kosdec_sfd_pvr_renderer_info info;
    assert(kosdec_sfd_pvr_get_renderer(present, KOSDEC_SFD_PVR_IMAGE, &image));
    assert(kosdec_sfd_pvr_get_renderer(present, KOSDEC_SFD_PVR_MASK, &opacity));
    assert(image.binding == opacity.binding && image.plane != opacity.plane &&
           kosdec_sfd_pvr_renderer_get_info(&opacity, &info));
    assert(info.slots == 2 && info.width == 320 && info.height == 240 &&
           info.texture_width == 512 && info.texture_height == 512 &&
           info.format == (PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_8BPP_PAL(3)));
    assert(!scene.sample_count && !vram.uploads && !vram.mask_uploads);
    assert(kosdec_sfd_pvr_movie_set_blend(movie, KOSDEC_SFD_BLEND_LUMA));
    assert(kosdec_sfd_present_set_immediate(present));
    assert(kosdec_sfd_present_set_draw_mode(present, KOSDEC_SFD_DRAW_WINDOW, 640, 480));
    assert(kosdec_sfd_present_enable_redraw(present));

    static uint8_t y[IMAGE_WIDTH * IMAGE_HEIGHT], c[IMAGE_WIDTH * IMAGE_HEIGHT / 4];
    memset(c, 128, sizeof(c));
    for(size_t offset = 0; offset < sizeof(y); ++offset)
        y[offset] = (uint8_t)offset;
    const struct kosdec_sfd_mpeg_frame frame = {.y = y, .cb = c, .cr = c, .index = 0};
    assert(kosdec_sfd_present_stage(present, &frame) == KOSDEC_SFD_PRESENT_OK);
    vram.mask_busy = true;
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_RETRY &&
        vram.uploads == 1 && !vram.mask_uploads);
    assert(kosdec_sfd_pvr_scene_open(&scene));
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_EMPTY && !pvr.draws);
    struct kosdec_sfd_pvr_surface unready = {.width = 99};
    assert(kosdec_sfd_pvr_renderer_borrow(&opacity, &unready) == KOSDEC_SFD_PRESENT_EMPTY);
    assert(!unready.width && !unready.texture);
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    vram.mask_busy = false;
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_OK && vram.mask_uploads == 1);
    for(unsigned row = 0; row < IMAGE_HEIGHT; ++row) {
        for(unsigned column = 0; column < IMAGE_WIDTH; ++column) {
            unsigned level = y[row * IMAGE_WIDTH + column];
            unsigned expected = level <= 16 ? 0 : level > 100 ? 255 : 3 * (level - 16);
            assert(vram.mask[mask_index(column, row)] == expected);
        }
    }
    assert(vram.mask[mask_index(IMAGE_WIDTH, 0)] == 0 &&
        vram.mask[mask_index(0, IMAGE_HEIGHT)] == 0 && vram.mask[sizeof(vram.mask) - 1] == 0);
    assert(vram.pixels[IMAGE_WIDTH] == 0 && vram.pixels[IMAGE_HEIGHT * TEX_WIDTH] == 0);

    assert(kosdec_sfd_pvr_scene_open(&scene));
    pvr.fail_call = pvr.calls + 1;
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_RENDER_ERROR &&
        !pvr.draws && !scene.count);
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_OK &&
        pvr.draws == 2 && scene.count == 1 && pvr.calls == pvr.fail_call + 1);
    const struct draw *mask_draw = &pvr.draw[0], *color_draw = &pvr.draw[1];
    assert(mask_draw->list == PVR_LIST_TR_POLY && color_draw->list == PVR_LIST_TR_POLY);
    assert(mask_draw->header.texture == vram.uploaded_mask &&
        color_draw->header.texture == vram.uploaded);
    assert(mask_draw->header.format == (PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_8BPP_PAL(3)) &&
        mask_draw->header.src == PVR_BLEND_ZERO && mask_draw->header.dst == PVR_BLEND_INVSRCALPHA &&
        !mask_draw->header.depth_write && color_draw->header.depth_write &&
        color_draw->header.dst == PVR_BLEND_ONE);
    assert(mask_draw->vertices[3].v * 2 == color_draw->vertices[3].v &&
        mask_draw->vertices[3].z == color_draw->vertices[3].z);

    struct kosdec_sfd_pvr_surface mask, color;
    assert(kosdec_sfd_pvr_borrow_mask(present, &mask, &mask) == KOSDEC_SFD_PRESENT_INVALID);
    assert(kosdec_sfd_pvr_borrow_mask(present, &mask, &color) == KOSDEC_SFD_PRESENT_OK);
    assert(mask.texture == mask_draw->header.texture && color.texture == color_draw->header.texture &&
        mask.format == mask_draw->header.format && mask.picture_index == color.picture_index &&
        mask.texture_width == 512 && mask.texture_height == 512 && color.texture_height == 256);
    assert(kosdec_sfd_pvr_borrow_surface(present, &color) == KOSDEC_SFD_PRESENT_BUSY);

    float table[256] = {0};
    table[200] = 0.5f;
    assert(kosdec_sfd_pvr_movie_set_luma_table(movie, table) && vram.mask_uploads == 1);
    assert(vram.mask[mask_index(200, 0)] == 255);
    table[200] = 1.0f;
    table[255] = NAN;
    assert(!kosdec_sfd_pvr_movie_set_luma_table(movie, table));
    assert(!kosdec_sfd_pvr_scene_finish(&scene) && scene.luma_enabled && scene.luma_bank == 3);
    pvr.complete = pvr.displayed = pvr.next_ticket;
    assert(kosdec_sfd_pvr_retire_surface(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);

    struct kosdec_sfd_mpeg_frame next = frame;
    next.index = 1;
    assert(kosdec_sfd_present_stage(present, &next) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_OK && vram.mask_uploads == 2);
    assert(vram.mask[mask_index(200, 0)] == 127 && vram.mask[mask_index(255, 0)] == 0);
    assert(vram.pixels[IMAGE_WIDTH] == 0 && vram.pixels[IMAGE_HEIGHT * TEX_WIDTH] == 0);
    assert(kosdec_sfd_pvr_movie_set_luma_table(movie, NULL) && pvr.palette_calls == 1);

    assert(kosdec_sfd_pvr_scene_open(&scene));
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_pvr_renderer_borrow(&opacity, &mask) == KOSDEC_SFD_PRESENT_OK &&
        mask.picture_index == 1 && mask.texture == vram.uploaded_mask);
    assert(kosdec_sfd_pvr_renderer_borrow(&image, &color) == KOSDEC_SFD_PRESENT_BUSY);
    assert(kosdec_sfd_pvr_movie_destroy(movie) == KOSDEC_SFD_PLAYER_BUSY && vram.live == 4);
    assert(!kosdec_sfd_pvr_renderer_get_info(&opacity, &info) && info.slots == 2);
    assert(kosdec_sfd_pvr_renderer_borrow(&opacity, &mask) == KOSDEC_SFD_PRESENT_INVALID);
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    pvr.complete = pvr.next_ticket;
    assert(kosdec_sfd_pvr_retire_surface(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_pvr_movie_destroy(movie) == KOSDEC_SFD_PLAYER_BUSY && vram.live == 4);
    pvr.displayed = pvr.next_ticket;
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_pvr_movie_destroy(movie) == KOSDEC_SFD_PLAYER_OK && !vram.live);
    assert(vram.releases == 7);
    assert(!kosdec_sfd_pvr_get_renderer(present, KOSDEC_SFD_PVR_MASK, &opacity));
    free(storage.memory);
    puts("SFD PVR MASK RENDERER PASS PAL8 layout, shared loan and checked destruction");
    puts("SFD LUMA PASS PAL8 ramp, custom table, atomic draw pair and mask retirement");
}

struct effect_probe {
    struct kosdec_sfd_pvr_movie *movie;
    struct kosdec_sfd_present *present;
    struct kosdec_sfd_effect_frame events[3];
    size_t calls;
};

static void choose_effect(void *context, const struct kosdec_sfd_effect_frame *frame) {
    struct effect_probe *probe = context;
    assert(probe->calls < 3);
    probe->events[probe->calls++] = *frame;
    assert(kosdec_sfd_present_upload(probe->present) == KOSDEC_SFD_PRESENT_BUSY);
    assert(kosdec_sfd_present_draw(probe->present) == KOSDEC_SFD_PRESENT_BUSY);
    assert(kosdec_sfd_present_retire(probe->present) == KOSDEC_SFD_PRESENT_BUSY);
    assert(kosdec_sfd_present_stop_render(probe->present) == KOSDEC_SFD_PRESENT_BUSY);
    assert(kosdec_sfd_pvr_movie_destroy(probe->movie) == KOSDEC_SFD_PLAYER_BUSY);
    assert(!kosdec_sfd_pvr_set_frame_effect(probe->present, NULL, NULL));

    bool first = frame->frame_number == 0;
    struct kosdec_sfd_display display;
    assert(kosdec_sfd_present_get_display(probe->present, &display));
    display.brightness = first ? 32 : 96;
    display.brightness_offset = first ? 4 : 8;
    assert(kosdec_sfd_present_set_display(probe->present, &display));
    assert(kosdec_sfd_pvr_movie_set_blend(probe->movie,
        first ? KOSDEC_SFD_BLEND_ALPHA3 : KOSDEC_SFD_BLEND_ADDITIVE));
}

static void effect_movie(void) {
    memset(&pvr, 0, sizeof(pvr));
    memset(&vram, 0, sizeof(vram));
    struct kosdec_sfd_pvr_scene scene = {0};
    assert(!kosdec_sfd_pvr_scene_enable_luma(&scene, 2));
    const struct kosdec_sfd_title_config config = {.video_coded_bytes = 65536, .picture_slots = 2};
    struct kosdec_sfd_workspace_requirements work;
    assert(kosdec_sfd_pvr_movie_measure(&config, &work));
    struct kosdec_sfd_title_storage storage = {.bytes = work.bytes};
    assert(!posix_memalign(&storage.memory, work.alignment, work.bytes));
    struct effect_probe probe = {0};
    assert(!kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &probe.movie));
    struct kosdec_sfd_present *present = kosdec_sfd_pvr_movie_parts(probe.movie)->present;
    probe.present = present;
    assert(kosdec_sfd_present_set_immediate(present));
    assert(kosdec_sfd_present_set_draw_mode(present, KOSDEC_SFD_DRAW_WINDOW, 640, 480));
    assert(kosdec_sfd_present_enable_redraw(present));
    assert(kosdec_sfd_pvr_set_frame_effect(present, choose_effect, &probe));
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_EMPTY && !probe.calls);

    static uint8_t y[IMAGE_WIDTH * IMAGE_HEIGHT], c[IMAGE_WIDTH * IMAGE_HEIGHT / 4];
    memset(y, 50, sizeof(y));
    memset(c, 128, sizeof(c));
    struct kosdec_sfd_mpeg_frame video = {.y = y, .cb = c, .cr = c, .index = 7,
        .timing = {.has_pts = true, .pts = (UINT64_C(1) << 33) - 3000}};
    assert(kosdec_sfd_present_stage(present, &video) == KOSDEC_SFD_PRESENT_OK);
    vram.mask_busy = true;
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_RETRY);
    assert(probe.calls == 1 && vram.uploads == 1 && !vram.mask_uploads);
    assert(kosdec_sfd_pvr_movie_set_blend(probe.movie, KOSDEC_SFD_BLEND_OPAQUE));
    vram.mask_busy = false;
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.calls == 1 && vram.mask[0] == 128);

    video.index = 42;
    video.timing.pts = 0;
    assert(kosdec_sfd_present_stage(present, &video) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.calls == 2 && vram.mask[0] == 102);
    assert(probe.events[0].frame_number == 0 && probe.events[0].picture_index == 7 &&
           probe.events[0].time == 0 && probe.events[0].units_per_second == 90000);
    assert(probe.events[1].frame_number == 1 && probe.events[1].picture_index == 42 &&
           probe.events[1].time == 3000 && probe.events[1].units_per_second == 90000);

    assert(kosdec_sfd_pvr_movie_set_blend(probe.movie, KOSDEC_SFD_BLEND_OPAQUE));
    assert(kosdec_sfd_pvr_scene_open(&scene));
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_OK);
    assert(pvr.draws == 3 && pvr.draw[0].header.format == (PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_8BPP_PAL(2)));
    assert(pvr.draw[1].vertices[0].argb == UINT32_C(0xff202020) &&
           pvr.draw[1].vertices[0].oargb == UINT32_C(0xff040404));
    assert(pvr.draw[2].list == PVR_LIST_TR_POLY && pvr.draw[2].header.dst == PVR_BLEND_ONE &&
           pvr.draw[2].vertices[0].argb == UINT32_C(0xff606060));
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    pvr.complete = pvr.displayed = pvr.next_ticket;
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);

    assert(kosdec_sfd_pvr_scene_open(&scene));
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.calls == 2 && pvr.draws == 4 && pvr.draw[3].list == PVR_LIST_TR_POLY &&
           pvr.draw[3].vertices[0].argb == UINT32_C(0xff606060));
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    pvr.complete = pvr.displayed = pvr.next_ticket;
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);

    assert(kosdec_sfd_present_stop_render(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_restart_render(present));
    video.timing.has_pts = false;
    assert(kosdec_sfd_present_stage(present, &video) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_OK && probe.calls == 3);
    assert(probe.events[2].frame_number == 0 && probe.events[2].picture_index == 42 &&
           probe.events[2].units_per_second == 0);
    assert(kosdec_sfd_pvr_set_frame_effect(present, NULL, NULL));
    assert(kosdec_sfd_present_stage(present, &video) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_OK && probe.calls == 3);
    assert(kosdec_sfd_pvr_movie_destroy(probe.movie) == KOSDEC_SFD_PLAYER_OK && !vram.live);
    free(storage.memory);
    puts("SFD FRAME EFFECT PASS upload retry, two queued modes, retained redraw, timestamp wrap and restart");
}

static void packed_banks(void) {
    struct sfd_pvr_alpha_curves three, five;
    sfd_pvr_alpha_init(&three, &five);
    uint8_t original[256];
    memcpy(original, three.opacity, sizeof(original));
    float submitted[256];
    for(size_t i = 0; i < 256; ++i)
        submitted[i] = (float)i / 256.0f;

    assert(sfd_pvr_alpha_update_three(three.opacity, 0, submitted));
    assert(three.opacity[0] == 0 && three.opacity[1] == 31 && three.opacity[7] == 223);
    assert(!memcmp(three.opacity + 8, original + 8, 248));
    assert(sfd_pvr_alpha_update_three(three.opacity, 1, submitted));
    assert(three.opacity[7] == 223 && three.opacity[8] == 0 && three.opacity[15] == 0 &&
        three.opacity[16] == 0 && three.opacity[17] == 1 && three.opacity[127] == 252 &&
        three.opacity[128] == 254 && three.opacity[135] == 254);
    assert(!memcmp(three.opacity + 136, original + 136, 120));
    assert(sfd_pvr_alpha_update_three(three.opacity, 2, submitted));
    assert(three.opacity[136] == 254 && three.opacity[143] == 254 &&
        three.opacity[144] == 252 && three.opacity[145] == 250 &&
        three.opacity[254] == 1 && three.opacity[255] == 0);
    assert(sfd_pvr_alpha_update_three(three.opacity, 1, NULL));
    assert(!memcmp(three.opacity + 8, original + 8, 128) &&
        three.opacity[7] == 223 && three.opacity[136] == 254);
    uint8_t snapshot[256];
    memcpy(snapshot, three.opacity, sizeof(snapshot));
    submitted[255] = NAN;
    assert(!sfd_pvr_alpha_update_three(three.opacity, 0, submitted));
    assert(!sfd_pvr_alpha_update_three(three.opacity, 3, NULL));
    assert(!memcmp(three.opacity, snapshot, sizeof(snapshot)));
}

static uint16_t gray565(uint8_t y) {
    unsigned gray = y > 16 ? ((y - 16) * 298u + 128u) / 256u : 0;
    if(gray > 255)
        gray = 255;
    return (uint16_t)((gray >> 3) << 11 | (gray >> 2) << 5 | (gray >> 3));
}

static void check_packed_upload(bool five) {
    /* These codes sample the rising, flat and descending regions rather
       than only the ideal authored opacity levels. */
    static const struct {
        unsigned code;
        uint8_t alpha3, y3, alpha5, y5;
    } samples[] = {
        {  8,   0,   0,   0,   0}, { 16,  64,   2,  64,   0},
        { 24, 128,  20,  64,  32}, { 63, 128, 108, 128,  60},
        {111, 128, 217, 192,  45}, {127, 255, 253, 192,  93},
        {136, 255, 255, 192, 120}, {145, 255, 253, 192, 147},
        {175, 255, 185, 255,   0}, {200, 255, 127, 255,  80},
        {255, 255,   2, 255, 245},
    };
    for(size_t i = 0; i < sizeof(samples) / sizeof(*samples); ++i) {
        unsigned code = samples[i].code;
        assert(vram.mask[mask_index(code, 0)] == (five ? samples[i].alpha5 : samples[i].alpha3));
        assert(vram.pixels[code] == gray565(five ? samples[i].y5 : samples[i].y3));
    }
}

static void packed_movie(void) {
    memset(&pvr, 0, sizeof(pvr));
    memset(&vram, 0, sizeof(vram));
    struct kosdec_sfd_pvr_scene scene = {0};
    assert(!kosdec_sfd_pvr_scene_enable_luma(&scene, 2));
    const struct kosdec_sfd_title_config config = {
        .video_coded_bytes = 65536, .picture_slots = 2
    };
    struct kosdec_sfd_workspace_requirements work;
    assert(kosdec_sfd_pvr_movie_measure(&config, &work));
    struct kosdec_sfd_title_storage storage = {.bytes = work.bytes};
    assert(!posix_memalign(&storage.memory, work.alignment, work.bytes));
    struct kosdec_sfd_pvr_movie *movie;
    assert(!kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &movie));
    struct kosdec_sfd_present *present = kosdec_sfd_pvr_movie_parts(movie)->present;
    assert(kosdec_sfd_present_set_immediate(present));
    assert(kosdec_sfd_present_enable_redraw(present));
    assert(kosdec_sfd_present_set_draw_mode(present, KOSDEC_SFD_DRAW_WINDOW, 640, 480));
    static uint8_t y[IMAGE_WIDTH * IMAGE_HEIGHT], c[IMAGE_WIDTH * IMAGE_HEIGHT / 4];
    for(size_t i = 0; i < sizeof(y); ++i)
        y[i] = (uint8_t)i;
    memset(c, 128, sizeof(c));
    struct kosdec_sfd_mpeg_frame frame = {.y = y, .cb = c, .cr = c};
    const enum kosdec_sfd_blend modes[] = {
        KOSDEC_SFD_BLEND_ALPHA3, KOSDEC_SFD_BLEND_ALPHA5, KOSDEC_SFD_BLEND_OPAQUE
    };
    for(size_t cycle = 0; cycle < 3; ++cycle) {
        assert(kosdec_sfd_pvr_movie_set_blend(movie, modes[cycle]));
        frame.index = cycle;
        assert(kosdec_sfd_present_stage(present, &frame) == KOSDEC_SFD_PRESENT_OK);
        assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_OK);
        if(cycle < 2)
            check_packed_upload(cycle == 1);
        else
            assert(vram.pixels[63] == gray565(63) && vram.mask[mask_index(63, 0)] == 141);

        /* Request a different mode before draw. This picture was already uploaded. */
        assert(kosdec_sfd_pvr_movie_set_blend(movie,
            cycle < 2 ? KOSDEC_SFD_BLEND_OPAQUE : KOSDEC_SFD_BLEND_ALPHA3));
        size_t iterations = cycle == 0 ? 2 : 1;
        for(size_t pass = 0; pass < iterations; ++pass) {
            size_t first = pvr.draws;
            assert(kosdec_sfd_pvr_scene_open(&scene));
            assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_OK);
            if(cycle < 2) {
                assert(pvr.draws == first + 2 && pvr.draw[first].header.texture == vram.uploaded_mask &&
                    pvr.draw[first + 1].header.texture == vram.uploaded);
            } else {
                assert(pvr.draws == first + 1 && pvr.draw[first].list == PVR_LIST_OP_POLY);
            }
            assert(!kosdec_sfd_pvr_scene_finish(&scene));
            pvr.displayed = pvr.next_ticket;
            assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);
        }
    }

    float table[256] = {0};
    table[255] = 0.5f;
    assert(kosdec_sfd_pvr_movie_set_alpha3_table(movie, 1, table));
    frame.index = 3;
    assert(kosdec_sfd_present_stage(present, &frame) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_OK);
    assert(vram.mask[mask_index(135, 0)] == 127 &&
        vram.mask[mask_index(136, 0)] == 255 && vram.pixels[135] == gray565(255));
    assert(kosdec_sfd_pvr_movie_destroy(movie) == KOSDEC_SFD_PLAYER_OK && !vram.live);
    free(storage.memory);
    puts("SFD PACKED ALPHA PASS curve boundaries, bank isolation and queued mode changes");
}

static void matte_movie(enum kosdec_sfd_picture_profile profile) {
    bool full_alpha = profile == KOSDEC_SFD_PICTURE_FULL_ALPHA;
    unsigned width = full_alpha ? 256 : IMAGE_WIDTH;
    unsigned height = full_alpha ? 256 : IMAGE_HEIGHT;
    unsigned side = full_alpha ? 256 : 512;
    memset(&pvr, 0, sizeof(pvr));
    memset(&vram, 0, sizeof(vram));
    struct kosdec_sfd_pvr_scene scene = {0};
    struct kosdec_sfd_title_config config = {
        .video_coded_bytes = 65536, .picture_slots = 2, .profile = profile
    };
    struct kosdec_sfd_workspace_requirements plain, work;
    assert(kosdec_sfd_pvr_movie_measure(&config, &plain));
    config.reserve_matte = true;
    config.reserve_held_mask = true;
    assert(kosdec_sfd_pvr_movie_measure(&config, &work));
    size_t bytes = kosdec_sfd_pvr_matte_bytes(width, height);
    assert(work.bytes == plain.bytes + 2 * bytes && work.alignment >= 32);
    struct kosdec_sfd_title_storage storage = {.bytes = work.bytes};
    assert(!posix_memalign(&storage.memory, work.alignment, work.bytes));
    struct kosdec_sfd_pvr_movie *movie = NULL;
    assert(kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &movie) == -1 &&
        errno == EINVAL && !movie && !vram.alloc_calls);
    assert(!kosdec_sfd_pvr_scene_enable_luma(&scene, 1));
    storage.bytes = plain.bytes;
    assert(kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &movie) == -1 &&
        errno == EINVAL && !vram.alloc_calls);
    storage.bytes = work.bytes;
    assert(!kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &movie));
    assert(!kosdec_sfd_pvr_movie_set_blend(movie, KOSDEC_SFD_BLEND_MATTE));
    assert(!kosdec_sfd_pvr_movie_set_blend(movie, KOSDEC_SFD_BLEND_HELD_MASK));
    assert(!kosdec_sfd_pvr_movie_set_matte(movie, NULL, bytes));

    static uint8_t input[512 * 512], first[512 * 512], second[512 * 512];
    for(unsigned y = 0; y < side; ++y) {
        for(unsigned x = 0; x < side; ++x) {
            unsigned offset = mask_index(x, y);
            first[offset] = (uint8_t)(x ^ (3 * y));
            second[offset] = (uint8_t)(255 - first[offset]);
        }
    }
    memcpy(input, first, bytes);
    assert(!kosdec_sfd_pvr_movie_set_matte(movie, input, bytes - 1));
    assert(kosdec_sfd_pvr_movie_set_matte(movie, input, bytes));
    assert(kosdec_sfd_pvr_movie_set_blend(movie, KOSDEC_SFD_BLEND_MATTE));
    memset(input, 0, bytes);
    struct kosdec_sfd_present *present = kosdec_sfd_pvr_movie_parts(movie)->present;
    assert(kosdec_sfd_present_set_immediate(present));
    assert(kosdec_sfd_present_set_draw_mode(present, KOSDEC_SFD_DRAW_WINDOW, 640, 480));
    static uint8_t y[IMAGE_WIDTH * IMAGE_HEIGHT], chroma[IMAGE_WIDTH * IMAGE_HEIGHT / 4];
    memset(y, 81, sizeof(y));
    memset(chroma, 128, sizeof(chroma));
    struct kosdec_sfd_mpeg_frame frame = {
        .y = y, .cb = chroma, .cr = chroma, .profile = profile,
        .alpha = full_alpha ? y : NULL
    };
    assert(kosdec_sfd_present_stage(present, &frame) == KOSDEC_SFD_PRESENT_OK);
    vram.mask_busy = true;
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_RETRY && !vram.mask_uploads);
    assert(!kosdec_sfd_pvr_movie_set_blend(movie, KOSDEC_SFD_BLEND_HELD_MASK));
    vram.mask_busy = false;
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_OK);
    assert(!memcmp(vram.mask, first, bytes) && vram.pixels[0] == gray565(81));
    assert(kosdec_sfd_pvr_movie_set_matte(movie, second, bytes));
    assert(!memcmp(vram.mask, first, bytes));
    assert(kosdec_sfd_pvr_scene_open(&scene));
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_OK);
    assert(pvr.draws == 2 && pvr.draw[0].header.texture == vram.uploaded_mask &&
        pvr.draw[1].header.texture == vram.uploaded);
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    pvr.displayed = pvr.next_ticket;
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);

    assert(kosdec_sfd_pvr_movie_set_blend(movie, KOSDEC_SFD_BLEND_HELD_MASK));
    memset(y, 166, sizeof(y));
    ++frame.index;
    assert(kosdec_sfd_present_stage(present, &frame) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_OK);
    assert(!memcmp(vram.mask, first, bytes) && vram.pixels[0] == gray565(166));
    assert(kosdec_sfd_pvr_movie_set_blend(movie, KOSDEC_SFD_BLEND_OPAQUE));
    assert(kosdec_sfd_pvr_scene_open(&scene));
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_OK);
    assert(pvr.draws == 4 && pvr.draw[2].header.texture == vram.uploaded_mask &&
        pvr.draw[3].header.texture == vram.uploaded);
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    pvr.displayed = pvr.next_ticket;
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);

    assert(kosdec_sfd_pvr_movie_set_blend(movie, KOSDEC_SFD_BLEND_HELD_MASK));
    ++frame.index;
    assert(kosdec_sfd_present_stage(present, &frame) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_OK);
    assert(!memcmp(vram.mask, input, bytes));
    assert(kosdec_sfd_pvr_scene_open(&scene));
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_OK);
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    pvr.displayed = pvr.next_ticket;
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);

    assert(kosdec_sfd_pvr_movie_set_blend(movie, KOSDEC_SFD_BLEND_MATTE));
    assert(!kosdec_sfd_pvr_movie_set_matte(movie, input, bytes + 1));
    ++frame.index;
    assert(kosdec_sfd_present_stage(present, &frame) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_OK &&
        !memcmp(vram.mask, second, bytes));
    assert(kosdec_sfd_pvr_scene_open(&scene));
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_OK);
    struct kosdec_sfd_pvr_surface mask;
    assert(kosdec_sfd_pvr_borrow_mask(present, &mask, NULL) == KOSDEC_SFD_PRESENT_OK);
    assert(mask.picture_index == 3 && mask.texture == vram.uploaded_mask &&
        mask.width == width && mask.height == height);
    assert(kosdec_sfd_pvr_movie_destroy(movie) == KOSDEC_SFD_PLAYER_BUSY && vram.live == 4);
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    pvr.complete = pvr.displayed = pvr.next_ticket;
    assert(kosdec_sfd_pvr_retire_surface(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_pvr_movie_destroy(movie) == KOSDEC_SFD_PLAYER_OK && !vram.live);
    assert(!kosdec_sfd_pvr_movie_set_matte(movie, input, bytes));
    free(storage.memory);
    printf("SFD MATTE PASS %ux%u authored and held mask snapshots, color advance and checked retirement\n",
        width, height);
}

static void full_alpha_pes_tail(void) {
    const enum kosdec_sfd_picture_profile profile = KOSDEC_SFD_PICTURE_FULL_ALPHA;
    size_t bytes = kosdec_sfd_mpeg_stream_workspace_size_for_profile(profile);
    void *work = NULL;
    assert(!posix_memalign(&work, kosdec_sfd_mpeg_stream_workspace_alignment(), bytes));
    uint8_t coded[256];
    static const uint8_t payload[] = {
        0, 0, 1, 0xb3, 0x10, 0x02, 0x00, 0x14, 0x08, 0xca, 0x23, 0x80,
        0, 0, 1, 0x00, 0x00, 0x08,
        0, 0, 1, 0xb7, 0
    };
    for(unsigned scenario = 0; scenario < 6; ++scenario) {
        struct kosdec_sfd_mpeg_stream *stream = kosdec_sfd_mpeg_stream_init_profile(work,
            bytes, coded, sizeof(coded), profile);
        assert(stream);
        struct kosdec_sfd_packet packet = {
            .data = payload, .bytes = sizeof(payload), .payload_bytes = sizeof(payload) + 1
        };
        uint8_t first[sizeof(payload)];
        memcpy(first, payload, sizeof(first));
        if(scenario >= 4)
            first[sizeof(first) - 1] = 0xff;
        packet.data = first;
        size_t used;
        assert(kosdec_sfd_private_mpeg_write_packet(stream, &packet, &used) ==
            KOSDEC_SFD_MPEG_STREAM_OK && used == sizeof(payload));
        if(scenario == 3) {
            assert(kosdec_sfd_mpeg_stream_finish(stream) == KOSDEC_SFD_MPEG_STREAM_TRUNCATED);
            continue;
        }
        uint8_t suffix = scenario == 1 ? 1 : scenario == 4 ? 0xff : 0;
        packet.data = &suffix;
        packet.offset = scenario == 2 ? 0 : sizeof(payload);
        packet.bytes = 1;
        enum kosdec_sfd_mpeg_stream_result result =
            kosdec_sfd_private_mpeg_write_packet(stream, &packet, &used);
        if(scenario == 0 || scenario == 4) {
            assert(result == KOSDEC_SFD_MPEG_STREAM_OK && used == 1);
            assert(kosdec_sfd_mpeg_stream_finish(stream) == KOSDEC_SFD_MPEG_STREAM_OK);
        } else {
            assert(result == KOSDEC_SFD_MPEG_STREAM_INVALID);
        }
    }
    free(work);
}

static void full_alpha_movie(void) {
    memset(&pvr, 0, sizeof(pvr));
    memset(&vram, 0, sizeof(vram));
    struct kosdec_sfd_pvr_scene scene = {0};
    const enum kosdec_sfd_picture_profile profile = KOSDEC_SFD_PICTURE_FULL_ALPHA;
    struct kosdec_sfd_title_config config = {
        .video_coded_bytes = 65536, .picture_slots = 2,
        .external_decoder = true, .profile = profile, .external_composition = true
    };
    struct kosdec_sfd_workspace_requirements work;
    assert(kosdec_sfd_pvr_movie_measure(&config, &work));
    assert(work.composition_bytes == TEX_WORDS * sizeof(uint16_t) && work.composition_alignment == 32);
    struct kosdec_sfd_title_config embedded = config;
    embedded.external_composition = false;
    struct kosdec_sfd_workspace_requirements built_in;
    assert(kosdec_sfd_pvr_movie_measure(&embedded, &built_in));
    assert(!built_in.composition_bytes && built_in.bytes - work.bytes == work.composition_bytes);
    size_t ordinary = kosdec_sfd_mpeg_stream_workspace_size();
    assert(work.decoder_bytes == kosdec_sfd_mpeg_stream_workspace_size_for_profile(profile));
    assert(work.decoder_bytes - ordinary == 3 * (256u * 512u * 3u / 2u - KOSDEC_SFD_MPEG_FRAME_BYTES));
    assert(!kosdec_sfd_mpeg_stream_workspace_size_for_profile(-1));
    assert(!kosdec_sfd_present_workspace_size_for_profile(SIZE_MAX, profile));

    struct kosdec_sfd_title_storage storage = {
        .bytes = work.bytes, .decoder_bytes = work.decoder_bytes
    };
    assert(!posix_memalign(&storage.memory, work.alignment, work.bytes));
    assert(!posix_memalign(&storage.decoder_memory, work.decoder_alignment, work.decoder_bytes));
    struct kosdec_sfd_pvr_movie *movie = NULL;
    assert(kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &movie) < 0 &&
        errno == EINVAL && !movie && !vram.alloc_calls);
    assert(!kosdec_sfd_pvr_scene_enable_luma(&scene, 0));
    assert(kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &movie) < 0 &&
        errno == EINVAL && !movie && !vram.alloc_calls);
    void *composition;
    assert(!posix_memalign(&composition, work.composition_alignment, work.composition_bytes));
    storage.composition_bytes = work.composition_bytes;
    storage.composition_memory = storage.memory;
    assert(kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &movie) < 0 &&
        errno == EINVAL && !movie && !vram.alloc_calls);
    storage.composition_memory = storage.decoder_memory;
    assert(kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &movie) < 0 &&
        errno == EINVAL && !movie && !vram.alloc_calls);
    storage.composition_memory = (uint8_t *)composition + 1;
    assert(kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &movie) < 0 &&
        errno == EINVAL && !movie && !vram.alloc_calls);
    storage.composition_memory = composition;
    --storage.composition_bytes;
    assert(kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &movie) < 0 &&
        errno == EINVAL && !movie && !vram.alloc_calls);
    ++storage.composition_bytes;
    --storage.decoder_bytes;
    assert(kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &movie) < 0 &&
        errno == EINVAL && !vram.alloc_calls);
    ++storage.decoder_bytes;
    assert(!kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &movie));

    const struct kosdec_sfd_title_parts *parts = kosdec_sfd_pvr_movie_parts(movie);
    struct kosdec_sfd_image_size size;
    assert(kosdec_sfd_player_get_image_size(parts->player, &size));
    assert(size.width == 256 && size.height == 256);
    const struct kosdec_sfd_decode_controls controls = {.adjust_y16 = true};
    assert(!kosdec_sfd_player_set_decode_controls(parts->player, &controls));
    assert(!kosdec_sfd_pvr_movie_set_blend(movie, KOSDEC_SFD_BLEND_ALPHA5));
    struct kosdec_sfd_present *present = parts->present;
    assert(kosdec_sfd_present_set_immediate(present));
    assert(kosdec_sfd_present_set_draw_mode(present, KOSDEC_SFD_DRAW_WINDOW, 640, 480));

    static uint8_t y[256 * 256], c[128 * 128], alpha[256 * 256];
    memset(y, 235, sizeof(y));
    memset(c, 128, sizeof(c));
    for(unsigned row = 0; row < 256; ++row)
        for(unsigned col = 0; col < 256; ++col)
            alpha[row * 256 + col] = (uint8_t)(row ^ col);
    struct kosdec_sfd_mpeg_frame frame = {
        .y = y, .cb = c, .cr = c, .profile = profile, .index = 19
    };
    assert(kosdec_sfd_present_stage(present, &frame) == KOSDEC_SFD_PRESENT_INVALID);
    frame.alpha = alpha;
    assert(kosdec_sfd_present_stage(present, &frame) == KOSDEC_SFD_PRESENT_OK);
    memset(alpha, 0, sizeof(alpha));
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_OK);
    assert(vram.upload_source == composition && vram.mask_source == composition);
    for(unsigned row = 0; row < 256; ++row)
        for(unsigned col = 0; col < 256; ++col) {
            assert(vram.mask[mask_index(col, row)] == (row ^ col));
            assert(vram.pixels[row * 256 + col] == 0xffff);
        }

    assert(kosdec_sfd_pvr_scene_open(&scene));
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_OK);
    assert(pvr.draws == 2 && pvr.draw[0].header.clamped && pvr.draw[1].header.clamped);
    for(size_t i = 0; i < 2; ++i)
        assert(pvr.draw[i].vertices[3].u == 1 && pvr.draw[i].vertices[3].v == 1);
    struct kosdec_sfd_pvr_surface mask, color;
    assert(kosdec_sfd_pvr_borrow_mask(present, &mask, &color) == KOSDEC_SFD_PRESENT_OK);
    assert(mask.picture_index == 19 && color.picture_index == 19 &&
        mask.width == 256 && mask.height == 256 && color.width == 256 && color.height == 256 &&
        mask.texture_width == 256 && color.texture_width == 256 && mask.texture_height == 256);
    assert(kosdec_sfd_pvr_movie_destroy(movie) == KOSDEC_SFD_PLAYER_BUSY && vram.live == 4);
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    pvr.complete = pvr.displayed = pvr.next_ticket;
    assert(kosdec_sfd_pvr_retire_surface(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_pvr_movie_destroy(movie) == KOSDEC_SFD_PLAYER_OK && !vram.live);
    free(storage.memory);
    free(storage.decoder_memory);
    free(composition);
    puts("SFD FULL ALPHA PASS external composition, split planes, square PVR draws and retirement");
}

static void put_bits(uint8_t *data, size_t *position, uint32_t word, unsigned width) {
    while(width--) {
        data[*position / 8] |= (uint8_t)(((word >> width) & 1u) << (7 - *position % 8));
        ++*position;
    }
}

static void custom_matrices(enum kosdec_sfd_picture_profile profile, unsigned width,
    unsigned height, unsigned rate) {
    uint8_t video[65536] = {
        0, 0, 1, 0xb3, 0x0a, 0x00, 0x80, 0x11, 0x08, 0xca, 0x23, 0x80
    };
    video[4] = (uint8_t)(width >> 4);
    video[5] = (uint8_t)((width << 4) | (height >> 8));
    video[6] = (uint8_t)height;
    video[7] = (uint8_t)(0x10 | rate);
    size_t position = 12 * 8 - 2;
    put_bits(video, &position, 1, 1);
    for(unsigned i = 0; i < 64; ++i)
        put_bits(video, &position, 128, 8);
    put_bits(video, &position, 1, 1);
    for(unsigned i = 0; i < 64; ++i)
        put_bits(video, &position, 64, 8);
    for(unsigned frame = 0; frame < 5; ++frame) {
        bool inter = frame == 1;
        put_bits(video, &position, 0x100, 32);
        put_bits(video, &position, frame, 10);
        put_bits(video, &position, inter ? 2 : 1, 3);
        put_bits(video, &position, 0xffff, 16);
        if(inter)
            put_bits(video, &position, 1, 4);
        put_bits(video, &position, 0, 1);
        position = (position + 7) & ~(size_t)7;
        for(unsigned row = 0; row < height / 16; ++row) {
            put_bits(video, &position, 0x101 + row, 32);
            put_bits(video, &position, 24, 6); /* Scale 12. */
            for(unsigned col = 0; col < width / 16; ++col) {
                put_bits(video, &position, 1, 1); /* Address increment. */
                if(inter) {
                    put_bits(video, &position, 1, 2); /* Pattern-only P macroblock. */
                    put_bits(video, &position, 10, 4); /* First luma block. */
                    put_bits(video, &position, 2, 2); /* Positive first coefficient. */
                    put_bits(video, &position, 2, 2); /* End of block. */
                } else {
                    put_bits(video, &position, 1, 1); /* Intra macroblock. */
                    for(unsigned block = 0; block < 6; ++block) {
                        put_bits(video, &position, block < 4 ? 4 : 0, block < 4 ? 3 : 2);
                        if(block == 0)
                            put_bits(video, &position, 6, 3); /* Positive first AC. */
                        put_bits(video, &position, 2, 2);
                    }
                }
            }
            position = (position + 7) & ~(size_t)7;
        }
    }
    put_bits(video, &position, 0x1b7, 32);
    size_t bytes = kosdec_sfd_mpeg_stream_workspace_size_for_profile(profile);
    void *work = NULL;
    assert(!posix_memalign(&work, kosdec_sfd_mpeg_stream_workspace_alignment(), bytes));
    uint8_t coded[sizeof(video)];
    struct kosdec_sfd_mpeg_stream *stream = kosdec_sfd_mpeg_stream_init_profile(
        work, bytes, coded, sizeof(coded), profile);
    assert(stream);
    kosdec_sfd_private_mpv_timeline(stream, 0);
    size_t offset = 0, shown = 0;
    bool sealed = false;
    const unsigned fps_num = rate == 1 ? 24000 : rate == 2 ? 24 : rate == 4 ? 30000 : 30;
    const unsigned fps_den = rate == 1 || rate == 4 ? 1001 : 1;
    struct kosdec_sfd_mpeg_frame frame;
    unsigned intra = 0;
    for(;;) {
        size_t used = 0;
        if(!sealed) {
            size_t offered = position / 8 - offset;
            if(offered > 13)
                offered = 13;
            enum kosdec_sfd_mpeg_stream_result write = kosdec_sfd_mpeg_stream_write(
                stream, video + offset, offered, &used);
            assert(write == KOSDEC_SFD_MPEG_STREAM_OK || write == KOSDEC_SFD_MPEG_STREAM_FULL);
            offset += used;
            if(offset == position / 8) {
                assert(kosdec_sfd_mpeg_stream_finish(stream) == KOSDEC_SFD_MPEG_STREAM_OK);
                sealed = true;
            }
        }

        enum kosdec_sfd_mpeg_stream_result pull = kosdec_sfd_mpeg_stream_pull(stream, &frame);
        if(pull == KOSDEC_SFD_MPEG_STREAM_DONE)
            break;
        if(pull == KOSDEC_SFD_MPEG_STREAM_NEED_INPUT) {
            assert(!sealed && used);
            continue;
        }
        assert(pull == KOSDEC_SFD_MPEG_STREAM_FRAME && shown < 5);
        assert(frame.timing.has_pts && frame.timing.pts ==
            shown * UINT64_C(90000) * fps_den / fps_num && frame.index == shown);
        assert(frame.y[(height - 16) * width + width - 16] == frame.y[0]);
        if(!shown) {
            intra = frame.y[0];
            assert(intra > 150 && intra < 170);
        } else if(shown == 1) {
            assert(frame.y[0] >= intra + 16 && frame.y[0] <= intra + 19);
        } else {
            assert(frame.y[0] == intra);
        }
        assert(kosdec_sfd_mpeg_stream_release(stream) == KOSDEC_SFD_MPEG_STREAM_OK);
        ++shown;
    }
    assert(shown == 5);
    assert(kosdec_sfd_private_mpv_next_pts(stream) == shown * UINT64_C(90000) * fps_den / fps_num);
    free(work);
    printf("SFD MPEG PASS %ux%u rate code %u: reconstructed I/P pictures and PTS\n",
        width, height, rate);
}

static void rejected_sequence(enum kosdec_sfd_picture_profile profile,
    unsigned width, unsigned height, unsigned rate) {
    uint8_t video[] = {0, 0, 1, 0xb3, (uint8_t)(width >> 4),
        (uint8_t)((width << 4) | (height >> 8)), (uint8_t)height, (uint8_t)(0x10 | rate),
        0x08, 0xca, 0x23, 0x80, 0, 0, 1, 0xb7};
    uint8_t coded[256];
    void *work = NULL;
    const size_t bytes = kosdec_sfd_mpeg_stream_workspace_size_for_profile(profile);
    assert(!posix_memalign(&work, kosdec_sfd_mpeg_stream_workspace_alignment(), bytes));
    struct kosdec_sfd_mpeg_stream *s = kosdec_sfd_mpeg_stream_init_profile(
        work, bytes, coded, sizeof(coded), profile);
    size_t used = 0;
    assert(s && kosdec_sfd_mpeg_stream_write(s, video, sizeof(video), &used) ==
        KOSDEC_SFD_MPEG_STREAM_INVALID);
    free(work);
}

static void color_profiles(void) {
    const struct {
        enum kosdec_sfd_picture_profile profile;
        unsigned width, height, texture_width;
    } cases[] = {
        {KOSDEC_SFD_PICTURE_160X128, 160, 128, 256},
        {KOSDEC_SFD_PICTURE_288X160, 288, 160, 512},
        {KOSDEC_SFD_PICTURE_256X256, 256, 256, 256},
        {KOSDEC_SFD_PICTURE_320X224, 320, 224, 512},
        {KOSDEC_SFD_PICTURE_352X240, 352, 240, 512},
        {KOSDEC_SFD_PICTURE_320X448, 320, 448, 512},
        {KOSDEC_SFD_PICTURE_320X480, 320, 480, 512},
        {KOSDEC_SFD_PICTURE_640X448, 640, 448, 1024},
        {KOSDEC_SFD_PICTURE_352X480, 352, 480, 512},
    };
    static uint8_t y[640 * 480], chroma[640 * 480 / 4];
    static uint8_t matte[1024 * 1024];

    uint64_t ticks = 0;
    const uint32_t valid_gop = UINT32_C(1) << 19;
    assert(sfd_mpeg_timecode_ticks(valid_gop, 1, 1, &ticks) && ticks == 3753);
    assert(sfd_mpeg_timecode_ticks(valid_gop, 4, 1, &ticks) && ticks == 15015);
    assert(sfd_mpeg_timecode_ticks(valid_gop | (1u << 13), 0, 1, &ticks) && ticks == 90090);
    assert(!sfd_mpeg_timecode_ticks(valid_gop | (24u << 7), 0, 1, &ticks) && ticks == 90090);
    assert(!sfd_mpeg_timecode_ticks(valid_gop | (UINT32_C(1) << 31), 0, 1, &ticks));
    assert(sfd_mpeg_timecode_ticks(valid_gop | (1u << 13), 1, 2, &ticks) && ticks == 93750);
    assert(!sfd_mpeg_timecode_ticks(valid_gop | (24u << 7), 0, 2, &ticks));
    assert(!sfd_mpeg_timecode_ticks(valid_gop | (UINT32_C(1) << 31), 0, 2, &ticks));

    memset(y, 81, sizeof(y));
    memset(chroma, 128, sizeof(chroma));
    memset(matte, 107, sizeof(matte));
    for(size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        memset(&pvr, 0, sizeof(pvr));
        memset(&vram, 0, sizeof(vram));
        struct kosdec_sfd_pvr_scene scene = {0};
        const struct kosdec_sfd_title_config config = {
            .video_coded_bytes = 256, .picture_slots = 2, .reserve_matte = true,
            .profile = cases[i].profile
        };
        struct kosdec_sfd_workspace_requirements work;
        assert(kosdec_sfd_pvr_movie_measure(&config, &work));
        struct kosdec_sfd_title_storage storage = {.bytes = work.bytes};
        assert(!posix_memalign(&storage.memory, work.alignment, work.bytes));
        assert(!kosdec_sfd_pvr_scene_enable_luma(&scene, 0));
        struct kosdec_sfd_pvr_movie *movie;
        assert(!kosdec_sfd_pvr_movie_create(&storage, &config, &scene, &movie));

        const struct kosdec_sfd_title_parts *parts = kosdec_sfd_pvr_movie_parts(movie);
        struct kosdec_sfd_image_size size;
        assert(kosdec_sfd_player_get_image_size(parts->player, &size));
        assert(size.width == cases[i].width && size.height == cases[i].height);
        assert(kosdec_sfd_pvr_movie_set_matte(movie, matte,
            kosdec_sfd_pvr_matte_bytes(size.width, size.height)));
        assert(kosdec_sfd_pvr_movie_set_blend(movie, KOSDEC_SFD_BLEND_MATTE));
        assert(kosdec_sfd_present_set_immediate(parts->present));
        assert(kosdec_sfd_present_set_draw_mode(parts->present, KOSDEC_SFD_DRAW_WINDOW, 640, 480));
        const struct kosdec_sfd_mpeg_frame frame = {
            .y = y, .cb = chroma, .cr = chroma, .profile = cases[i].profile
        };
        assert(kosdec_sfd_present_stage(parts->present, &frame) == KOSDEC_SFD_PRESENT_OK);
        assert(kosdec_sfd_present_upload(parts->present) == KOSDEC_SFD_PRESENT_OK);
        unsigned stride = cases[i].texture_width;
        assert(vram.pixels[(size.height - 1) * stride + size.width - 1] == gray565(81));
        assert(vram.mask[0] == 107);
        if(size.width < stride)
            assert(!vram.pixels[(size.height - 1) * stride + size.width]);
        const unsigned texture_height = size.height <= 256 ? 256 : 512;
        if(size.height < texture_height)
            assert(!vram.pixels[size.height * stride]);

        assert(kosdec_sfd_pvr_scene_open(&scene));
        assert(kosdec_sfd_present_draw(parts->present) == KOSDEC_SFD_PRESENT_OK);
        assert(pvr.draws == 2);
        const struct draw *color = &pvr.draw[1];
        assert(color->vertices[3].u == (float)size.width / stride &&
               color->vertices[3].v == (float)size.height / texture_height);
        assert(color->header.clamped == (size.width == 256));
        assert(!kosdec_sfd_pvr_scene_finish(&scene));
        pvr.displayed = pvr.next_ticket;
        assert(kosdec_sfd_present_retire(parts->present) == KOSDEC_SFD_PRESENT_OK);
        assert(kosdec_sfd_pvr_movie_destroy(movie) == KOSDEC_SFD_PLAYER_OK && !vram.live);
        free(storage.memory);
    }
    puts("SFD COLOR PROFILES PASS 23.976 timing, managed geometry, matte and checked draw");
}

static void scene_tests(void) {
    repeat_count();
    vertex_buffer_binding();
    shared_scene();
    partial_quad();
    surface_readback();
    managed_movie();
    luma_movie();
    effect_movie();
    packed_banks();
    packed_movie();
    assert(kosdec_sfd_pvr_matte_bytes(320, 240) == 512u * 512);
    assert(kosdec_sfd_pvr_matte_bytes(256, 256) == 256u * 256);
    assert(kosdec_sfd_pvr_matte_bytes(240, 257) == 512u * 512);
    assert(kosdec_sfd_pvr_matte_bytes(0, 0) == 0);
    assert(kosdec_sfd_pvr_matte_bytes(UINT_MAX, 1) == 0);
    matte_movie(KOSDEC_SFD_PICTURE_320X240);
    matte_movie(KOSDEC_SFD_PICTURE_FULL_ALPHA);
    full_alpha_movie();
    full_alpha_pes_tail();
    color_profiles();
    custom_matrices(KOSDEC_SFD_PICTURE_160X128, 160, 128, 1);
    custom_matrices(KOSDEC_SFD_PICTURE_320X224, 320, 224, 4);
    custom_matrices(KOSDEC_SFD_PICTURE_352X240, 352, 240, 5);
    custom_matrices(KOSDEC_SFD_PICTURE_320X448, 320, 448, 2);
    custom_matrices(KOSDEC_SFD_PICTURE_320X480, 320, 480, 4);
    custom_matrices(KOSDEC_SFD_PICTURE_640X448, 640, 448, 2);
    custom_matrices(KOSDEC_SFD_PICTURE_352X480, 352, 480, 5);
    custom_matrices(KOSDEC_SFD_PICTURE_640X448, 640, 448, 1);
    rejected_sequence(KOSDEC_SFD_PICTURE_320X224, 320, 240, 5);
    rejected_sequence(KOSDEC_SFD_PICTURE_640X480, 640, 448, 5);
    rejected_sequence(KOSDEC_SFD_PICTURE_320X224, 320, 224, 2);
    rejected_sequence(KOSDEC_SFD_PICTURE_640X448, 640, 448, 3);
    puts("SFD PVR scene PASS");
}

#ifdef MEDIA_SFD_PVR_PLAYBACK_TEST
struct av_effect_probe {
    struct kosdec_sfd_pvr_playback *owner;
    struct kosdec_sfd_playback *playback;
    uint64_t calls;
};

static void observe_av_effect(void *context, const struct kosdec_sfd_effect_frame *frame) {
    struct av_effect_probe *effect = context;
    assert(frame->frame_number == effect->calls++);
    assert(kosdec_sfd_playback_service(effect->playback, true, 1234) == EBUSY);
    assert(kosdec_sfd_playback_stop(effect->playback, 2000) == EBUSY);
    assert(kosdec_sfd_pvr_playback_destroy(effect->owner, 2000) == EBUSY);
}

void sfd_test_managed_playback(const uint8_t *source, size_t source_bytes,
    enum kosdec_sfd_picture_profile profile) {
    bool full_alpha = profile == KOSDEC_SFD_PICTURE_FULL_ALPHA;
    if(!full_alpha)
        scene_tests();
    memset(&pvr, 0, sizeof(pvr));
    memset(&vram, 0, sizeof(vram));
    struct kosdec_sfd_pvr_scene scene = {0};
    assert(!kosdec_sfd_pvr_scene_enable_luma(&scene, 1));
    const struct kosdec_sfd_playback_config config = {
        .title = {
            .video_coded_bytes = 65536, .picture_slots = 6, .expose_audio = true,
            .profile = profile, .reserve_matte = !full_alpha, .external_composition = true
        },
        .audio_coded_bytes = 83, .pcm_frames = 9001, .ring_frames = 8192,
        .cadence = KOSDEC_SFD_VSYNC_VGA
    };
    struct kosdec_sfd_workspace_requirements work;
    assert(kosdec_sfd_pvr_playback_measure(&config, &work) && work.alignment >= 32);
    struct kosdec_sfd_title_storage storage = {.bytes = work.bytes};
    assert(!posix_memalign(&storage.memory, work.alignment, work.bytes));
    struct kosdec_sfd_pvr_playback *owner = NULL;
    assert(kosdec_sfd_pvr_playback_create(&storage, &config, &scene, &owner) == -1 &&
        errno == EINVAL && !owner && !vram.alloc_calls);
    storage.composition_bytes = work.composition_bytes;
    assert(!posix_memalign(&storage.composition_memory, work.composition_alignment,
        work.composition_bytes));
    size_t slots = 2 * config.title.picture_slots;
    unsigned opens = mock.opens, stops = mock.stops;
    vram.fail_alloc = slots;
    assert(kosdec_sfd_pvr_playback_create(&storage, &config, &scene, &owner) == -1);
    assert(errno == ENOMEM && !owner && !vram.live && vram.releases == slots - 1);
    assert(mock.opens == opens);
    assert(!kosdec_sfd_pvr_playback_create(&storage, &config, &scene, &owner));
    const struct kosdec_sfd_playback_parts *parts = kosdec_sfd_pvr_playback_parts(owner);
    assert(parts && vram.live == slots && mock.opens == opens);
    struct av_effect_probe effect = {.owner = owner, .playback = parts->playback};
    assert(kosdec_sfd_pvr_set_frame_effect(parts->title.present, observe_av_effect, &effect));
    if(full_alpha) {
        assert(kosdec_sfd_pvr_playback_set_blend(owner, KOSDEC_SFD_BLEND_ALPHA256));
        assert(!kosdec_sfd_pvr_playback_set_luma_table(owner, NULL));
    } else {
        size_t bytes = kosdec_sfd_pvr_matte_bytes(IMAGE_WIDTH, IMAGE_HEIGHT);
        uint8_t *input = malloc(bytes);
        assert(input && !kosdec_sfd_pvr_playback_set_blend(owner, KOSDEC_SFD_BLEND_MATTE));
        memset(input, 0x5a, bytes);
        assert(kosdec_sfd_pvr_playback_set_matte(owner, input, bytes));
        free(input);
        assert(kosdec_sfd_pvr_playback_set_blend(owner, KOSDEC_SFD_BLEND_MATTE));
        assert(kosdec_sfd_pvr_playback_set_alpha3_table(owner, 2, NULL));
        assert(kosdec_sfd_pvr_playback_set_luma_table(owner, NULL));
    }
    struct kosdec_sfd_present *present = parts->title.present;
    struct kosdec_sfd_pvr_renderer opacity;
    struct kosdec_sfd_pvr_renderer_info opacity_info;
    assert(kosdec_sfd_pvr_get_renderer(present, KOSDEC_SFD_PVR_MASK, &opacity));
    assert(kosdec_sfd_pvr_renderer_get_info(&opacity, &opacity_info));
    assert(opacity_info.slots == config.title.picture_slots &&
           opacity_info.texture_width == (full_alpha ? 256 : 512));
    assert(kosdec_sfd_present_set_draw_mode(present, KOSDEC_SFD_DRAW_WINDOW, 640, 480));
    const struct kosdec_sfd_display_mode mode = {
        .cadence = config.cadence, .format = KOSDEC_SFD_SCANOUT_RGB565,
        .width = 320, .height = 240, .update_count = 2, .latency = 2
    };
    assert(kosdec_sfd_present_set_display_mode(present, &mode));
    assert(kosdec_sfd_player_start_memory(parts->title.player, source, source_bytes) ==
        KOSDEC_SFD_PLAYER_OK);

    /* Run until the sink has admitted real PCM and a video draw is pending. */
    for(unsigned tick = 0; !pvr.draws; ++tick) {
        assert(tick < 1000);
        assert(!kosdec_sfd_playback_service(parts->playback, true, tick));
        enum kosdec_sfd_present_result uploaded = kosdec_sfd_present_upload(present);
        assert(uploaded == KOSDEC_SFD_PRESENT_OK || uploaded == KOSDEC_SFD_PRESENT_EMPTY ||
            uploaded == KOSDEC_SFD_PRESENT_RETRY || uploaded == KOSDEC_SFD_PRESENT_BUSY);
        if(!vram.uploads || mock.opens == opens)
            continue;
        assert(kosdec_sfd_pvr_scene_open(&scene));
        enum kosdec_sfd_present_result draw = kosdec_sfd_present_draw(present);
        if(pvr.draws)
            assert(draw == KOSDEC_SFD_PRESENT_OK && scene.count == 1);
        else
            assert(!kosdec_sfd_pvr_scene_finish(&scene));
    }
    assert(mock.opens == opens + 1 && mock.fills && vram.uploads && effect.calls);
    assert(scene.open && pvr.draws == 2 && vram.mask_uploads);
    for(size_t i = 0; i < pvr.draws; ++i)
        assert(pvr.draw[i].vertices[3].x == mode.width &&
               pvr.draw[i].vertices[3].y == mode.height);
    struct kosdec_sfd_pvr_surface mask;
    assert(kosdec_sfd_pvr_renderer_borrow(&opacity, &mask) == KOSDEC_SFD_PRESENT_OK);
    assert(pvr.draw[0].header.texture == mask.texture && mask.format == opacity_info.format);
    if(full_alpha)
        assert(mask.width == 256 && mask.height == 256);
    else {
        /* The mock also fits larger profiles. Only the selected matte is
           uploaded; the unused storage must retain its initial zeroes. */
        size_t bytes = kosdec_sfd_pvr_matte_bytes(IMAGE_WIDTH, IMAGE_HEIGHT);
        assert(bytes == 512u * 512u);
        for(size_t i = 0; i < sizeof(vram.mask); ++i)
            assert(vram.mask[i] == (i < bytes ? 0x5a : 0));
    }
    mock.stop_timeout = true;
    assert(kosdec_sfd_pvr_playback_destroy(owner, 2000) == ETIMEDOUT && mock.stops == stops + 1);
    assert(kosdec_sfd_pvr_playback_parts(owner) == parts && vram.live == slots);
    assert(kosdec_sfd_pvr_playback_destroy(owner, 2000) == EAGAIN && mock.stops == stops + 2);
    assert(vram.live == slots);
    assert(!kosdec_sfd_pvr_scene_finish(&scene));
    pvr.complete = pvr.displayed = pvr.next_ticket;
    assert(kosdec_sfd_pvr_retire_surface(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);
    assert(!kosdec_sfd_pvr_playback_destroy(owner, 2000) && !vram.live);
    assert(!kosdec_sfd_pvr_playback_parts(owner) && vram.releases == slots * 2 - 1);
    assert(!kosdec_sfd_pvr_renderer_get_info(&opacity, &opacity_info));
    assert(!kosdec_sfd_pvr_playback_destroy(owner, 2000) && mock.stops == stops + 2);
    assert(vram.upload_source == storage.composition_memory);
    if(full_alpha)
        assert(vram.mask_source == storage.composition_memory);
    free(storage.composition_memory);
    free(storage.memory);
    printf("SFD MANAGED AV PASS full_alpha=%u decoder output, partial allocation, audio STOP timeout and draw retirement\n",
        full_alpha);
}
#else
int main(void) {
    scene_tests();
    return 0;
}
#endif
