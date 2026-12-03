/* Copyright (C) 2026 Joseph Black */

#include <kosdec/sfd_pvr_scene.h>

#include "present_internal.h"
#include "pvr_internal.h"
#include "pvr_alpha_internal.h"

#include <errno.h>
#include <string.h>

static enum kosdec_sfd_render_event upload_picture(void *context, size_t slot,
    const struct kosdec_sfd_mpeg_frame *frame) {
    struct kosdec_sfd_pvr_title *title = context;
    if(slot >= title->count)
        return KOSDEC_SFD_RENDER_ERROR;
    if(title->slots[slot].pending || title->slots[slot].ticket.id)
        return KOSDEC_SFD_RENDER_RETRY;
    if(!frame || frame->profile != title->profile ||
       !!frame->alpha != (title->profile == KOSDEC_SFD_PICTURE_FULL_ALPHA))
        return KOSDEC_SFD_RENDER_ERROR;
    struct kosdec_sfd_pvr_slot *state = &title->slots[slot];
    const enum kosdec_sfd_blend requested = title->blend;
    if(state->effect_bound)
        title->blend = state->uploaded_blend;
    const enum kosdec_sfd_blend blend = title->blend;
    enum kosdec_sfd_render_event result = title->upload(title->upload_context, slot, frame);
    if(state->effect_bound)
        title->blend = requested;
    if(result == KOSDEC_SFD_RENDER_OK)
        state->uploaded_blend = blend;
    return result;
}

struct movie_quad {
    pvr_poly_hdr_t header;
    pvr_vertex_t vertices[4];
};
_Static_assert(sizeof(struct movie_quad) == 160, "PVR header and four vertices");

static uint32_t mask_format(const struct kosdec_sfd_pvr_title *title) {
    return PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_8BPP_PAL(title->scene->luma_bank);
}

static void note_selection(struct kosdec_sfd_pvr_scene *scene, size_t index) {
    if(!index)
        scene->repeat_count = 0;
    else if(index == scene->last_picture_index)
        ++scene->repeat_count;
    scene->last_picture_index = index;
}

uint32_t kosdec_sfd_pvr_scene_get_repeat_count(const struct kosdec_sfd_pvr_scene *scene) {
    return scene ? scene->repeat_count : 0;
}

static enum kosdec_sfd_render_event submit_surfaces(void *context, size_t slot,
    size_t index, bool timed, const struct kosdec_sfd_display *display,
    const struct kosdec_sfd_surface_point *points, size_t count) {
    (void)timed;
    struct kosdec_sfd_pvr_title *title = context;
    struct kosdec_sfd_pvr_scene *scene = title->scene;

    if(slot >= title->count || !count || count % 4)
        return KOSDEC_SFD_RENDER_ERROR;
    if(!display->visible) {
        if(scene->open && !scene->finishing)
            note_selection(scene, index);
        return KOSDEC_SFD_RENDER_DROPPED;
    }
    struct kosdec_sfd_pvr_slot *state = &title->slots[slot];
    if(!scene->open || scene->finishing ||
       scene->count == KOSDEC_SFD_PRESENT_DRAW_SLOTS ||
       state->pending || state->ticket.id)
        return KOSDEC_SFD_RENDER_RETRY;
    note_selection(scene, index);

    enum kosdec_sfd_blend blend = title->blend;
    if(state->effect_bound || sfd_pvr_picture_blend(blend) ||
       sfd_pvr_picture_blend(state->uploaded_blend))
        blend = state->uploaded_blend;

    bool masked = sfd_pvr_masked_blend(blend);
    bool square = title->profile == KOSDEC_SFD_PICTURE_FULL_ALPHA ||
        title->profile == KOSDEC_SFD_PICTURE_256X256;
    unsigned color_width = sfd_pvr_texture_width(title->profile);
    unsigned color_height = sfd_pvr_texture_height(title->profile);
    unsigned mask_width = sfd_pvr_mask_width(title->profile);
    pvr_list_t list = blend == KOSDEC_SFD_BLEND_OPAQUE
        ? PVR_LIST_OP_POLY : PVR_LIST_TR_POLY;
    pvr_filter_mode_t filter = display->bilinear ? PVR_FILTER_BILINEAR : PVR_FILTER_NONE;
    struct movie_quad packets[2];
    struct movie_quad *color = &packets[masked ? 1 : 0];
    pvr_poly_cxt_t polygon;
    pvr_poly_cxt_txr(&polygon, list, PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED,
        color_width, color_height, title->textures[slot], filter);
    polygon.gen.culling = PVR_CULLING_NONE;
    polygon.gen.specular = true;
    if(masked || blend == KOSDEC_SFD_BLEND_ADDITIVE)
        polygon.blend.dst = PVR_BLEND_ONE;
    if(square)
        polygon.txr.uv_clamp = PVR_UVCLAMP_UV;
    pvr_poly_compile(&color->header, &polygon);
    if(masked) {
        pvr_poly_cxt_txr(&polygon, list, mask_format(title), mask_width,
            mask_width, title->masks[slot], filter);
        polygon.gen.culling = PVR_CULLING_NONE;
        polygon.depth.write = PVR_DEPTHWRITE_DISABLE;
        polygon.blend.src = PVR_BLEND_ZERO;
        if(square)
            polygon.txr.uv_clamp = PVR_UVCLAMP_UV;
        pvr_poly_compile(&packets[0].header, &polygon);
    }

    for(size_t q = 0; q < count; q += 4) {
        for(size_t i = 0; i < 4; ++i) {
            const struct kosdec_sfd_surface_point *point = &points[q + i];
            color->vertices[i] = (pvr_vertex_t){
                .flags = i == 3 ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX,
                .x = point->x, .y = point->y, .z = 1.0f / point->depth,
                .u = point->image_x / color_width,
                .v = point->image_y / color_height,
                .argb = point->argb, .oargb = point->offset_argb
            };
            if(masked) {
                packets[0].vertices[i] = color->vertices[i];
                packets[0].vertices[i].u = point->image_x / mask_width;
                packets[0].vertices[i].v = point->image_y / mask_width;
                packets[0].vertices[i].oargb = 0;
            }
        }

        /* The mask and color pass must both fit, or neither can be admitted. */
        const void *data = !masked && q ? (const void *)color->vertices : packets;
        size_t bytes = masked ? sizeof(packets) : q ? sizeof(color->vertices) : sizeof(*color);
        if(pvr_list_prim(list, data, bytes) < 0) {
            if(!q)
                return KOSDEC_SFD_RENDER_ERROR;
            state->incomplete = true;
            return KOSDEC_SFD_RENDER_OWNED_ERROR;
        }
        if(!q) {
            state->pending = true;
            scene->pending[scene->count++] = state;
        }
    }
    return KOSDEC_SFD_RENDER_OK;
}

static enum kosdec_sfd_render_event retire_picture(void *context, size_t slot) {
    struct kosdec_sfd_pvr_title *title = context;
    if(slot >= title->count)
        return KOSDEC_SFD_RENDER_ERROR;
    struct kosdec_sfd_pvr_slot *state = &title->slots[slot];
    if(state->pending)
        return KOSDEC_SFD_RENDER_RETRY;
    if(!state->ticket.id)
        return KOSDEC_SFD_RENDER_ERROR;

    pvr_render_stage_t stage;
    if(pvr_render_ticket_get_stage(&state->ticket, &stage) < 0)
        return KOSDEC_SFD_RENDER_ERROR;
    if(stage != PVR_RENDER_STAGE_DISPLAYED)
        return KOSDEC_SFD_RENDER_RETRY;

    enum kosdec_sfd_render_event result = state->incomplete
        ? KOSDEC_SFD_RENDER_DROPPED : KOSDEC_SFD_RENDER_OK;
    *state = (struct kosdec_sfd_pvr_slot){.uploaded_blend = state->uploaded_blend,
                                         .effect_bound = state->effect_bound};
    return result;
}

bool kosdec_sfd_pvr_title_init(struct kosdec_sfd_pvr_title *title,
    struct kosdec_sfd_pvr_scene *scene, const pvr_ptr_t *textures,
    struct kosdec_sfd_pvr_slot *slots, size_t count,
    enum kosdec_sfd_render_event (*upload)(void *, size_t,
        const struct kosdec_sfd_mpeg_frame *), void *upload_context,
    struct kosdec_sfd_render_backend *backend) {
    if(!title || !scene || !textures || !slots || !count ||
       count > SIZE_MAX / sizeof(*slots) || !upload || !backend)
        return false;
    for(size_t i = 0; i < count; ++i) {
        /* The first VRAM allocation can have offset zero. */
        for(size_t j = 0; j < i; ++j) {
            if(textures[i] == textures[j])
                return false;
        }
    }

    memset(slots, 0, count * sizeof(*slots));
    *title = (struct kosdec_sfd_pvr_title){
        .scene = scene, .textures = textures, .slots = slots, .count = count,
        .upload_context = upload_context, .upload = upload
    };
    *backend = (struct kosdec_sfd_render_backend){
        .context = title, .upload = upload_picture, .retire = retire_picture,
        .submit_surfaces = submit_surfaces
    };
    return true;
}

bool kosdec_sfd_pvr_set_blend(struct kosdec_sfd_pvr_title *title,
    enum kosdec_sfd_blend blend) {
    if(!title || !title->scene)
        return false;
    if(sfd_pvr_masked_blend(blend)) {
        bool full_alpha = title->profile == KOSDEC_SFD_PICTURE_FULL_ALPHA;
        if(!title->masks || (blend != KOSDEC_SFD_BLEND_MATTE &&
           blend != KOSDEC_SFD_BLEND_HELD_MASK &&
           (blend == KOSDEC_SFD_BLEND_ALPHA256) != full_alpha))
            return false;
    } else if(blend != KOSDEC_SFD_BLEND_OPAQUE &&
              blend != KOSDEC_SFD_BLEND_TRANSLUCENT && blend != KOSDEC_SFD_BLEND_ADDITIVE) {
        return false;
    }
    title->blend = blend;
    return true;
}

static struct kosdec_sfd_pvr_title *pvr_title(const struct kosdec_sfd_render_backend *backend) {
    return backend && backend->submit_surfaces == submit_surfaces ? backend->context : NULL;
}

static void latch_effect(void *renderer, size_t slot, bool effect) {
    struct kosdec_sfd_pvr_title *title = renderer;
    if(slot < title->count) {
        title->slots[slot].effect_bound = effect;
        if(effect)
            title->slots[slot].uploaded_blend = title->blend;
    }
}

bool kosdec_sfd_pvr_set_frame_effect(struct kosdec_sfd_present *present,
    kosdec_sfd_frame_effect_fn effect, void *context) {
    return pvr_title(sfd_present_bound_renderer(present)) &&
        sfd_present_set_frame_effect(present, effect, context, latch_effect);
}

static bool has_plane(const struct kosdec_sfd_pvr_title *title, enum kosdec_sfd_pvr_plane plane) {
    return title && (plane == KOSDEC_SFD_PVR_IMAGE ||
        (plane == KOSDEC_SFD_PVR_MASK && title->masks));
}

static struct kosdec_sfd_pvr_renderer_info plane_info(const struct kosdec_sfd_pvr_title *title,
    enum kosdec_sfd_pvr_plane plane) {
    const struct sfd_picture_layout layout = sfd_picture_layout(title->profile);
    bool mask = plane == KOSDEC_SFD_PVR_MASK;
    unsigned width = mask ? sfd_pvr_mask_width(title->profile) : sfd_pvr_texture_width(title->profile);
    return (struct kosdec_sfd_pvr_renderer_info){
        .slots = title->count, .width = layout.width, .height = layout.height,
        .texture_width = width, .texture_height = mask ? width : sfd_pvr_texture_height(title->profile),
        .format = mask ? mask_format(title) : PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED
    };
}

bool kosdec_sfd_pvr_get_renderer(struct kosdec_sfd_present *present,
    enum kosdec_sfd_pvr_plane plane, struct kosdec_sfd_pvr_renderer *out) {
    const struct kosdec_sfd_pvr_title *title = pvr_title(sfd_present_bound_renderer(present));
    if(!out || !has_plane(title, plane))
        return false;
    *out = (struct kosdec_sfd_pvr_renderer){.present = present, .binding = title, .plane = plane};
    return true;
}

static const struct kosdec_sfd_pvr_title *renderer_title(const struct kosdec_sfd_pvr_renderer *view) {
    if(!view)
        return NULL;
    const struct kosdec_sfd_pvr_title *title = pvr_title(sfd_present_bound_renderer(view->present));
    return title == view->binding && has_plane(title, view->plane) ? title : NULL;
}

bool kosdec_sfd_pvr_renderer_get_info(const struct kosdec_sfd_pvr_renderer *renderer,
    struct kosdec_sfd_pvr_renderer_info *out) {
    const struct kosdec_sfd_pvr_title *title = renderer_title(renderer);
    if(!out || !title)
        return false;
    *out = plane_info(title, renderer->plane);
    return true;
}

static struct kosdec_sfd_pvr_surface surface_view(const struct kosdec_sfd_pvr_title *title,
    enum kosdec_sfd_pvr_plane plane, size_t slot, size_t picture) {
    const struct kosdec_sfd_pvr_renderer_info info = plane_info(title, plane);
    return (struct kosdec_sfd_pvr_surface){
        .texture = plane == KOSDEC_SFD_PVR_MASK ? title->masks[slot] : title->textures[slot],
        .picture_index = picture, .width = info.width, .height = info.height,
        .texture_width = info.texture_width, .texture_height = info.texture_height,
        .format = info.format
    };
}

static enum kosdec_sfd_present_result borrow_surfaces(struct kosdec_sfd_present *present,
    struct kosdec_sfd_pvr_surface *color, struct kosdec_sfd_pvr_surface *mask) {
    struct kosdec_sfd_pvr_title *title = pvr_title(sfd_present_backend(present));
    if(!title || (!color && !mask) || (color && color == mask))
        return KOSDEC_SFD_PRESENT_INVALID;
    struct kosdec_sfd_pvr_scene *scene = title->scene;
    if(!scene->open || scene->finishing || title->sample_owner ||
       scene->sample_count == KOSDEC_SFD_PRESENT_DRAW_SLOTS)
        return KOSDEC_SFD_PRESENT_BUSY;

    size_t slot, picture;
    enum kosdec_sfd_present_result result = mask && !title->masks
        ? KOSDEC_SFD_PRESENT_EMPTY : sfd_present_pin_surface(present, &slot, &picture);
    if(result == KOSDEC_SFD_PRESENT_EMPTY) {
        if(color)
            *color = (struct kosdec_sfd_pvr_surface){0};
        if(mask)
            *mask = (struct kosdec_sfd_pvr_surface){0};
    }
    if(result != KOSDEC_SFD_PRESENT_OK)
        return result;

    title->sample.pending = true;
    title->sample_owner = present;
    scene->sampled[scene->sample_count++] = &title->sample;
    if(color)
        *color = surface_view(title, KOSDEC_SFD_PVR_IMAGE, slot, picture);
    if(mask)
        *mask = surface_view(title, KOSDEC_SFD_PVR_MASK, slot, picture);
    return KOSDEC_SFD_PRESENT_OK;
}

enum kosdec_sfd_present_result kosdec_sfd_pvr_borrow_surface(
    struct kosdec_sfd_present *present, struct kosdec_sfd_pvr_surface *out) {
    return borrow_surfaces(present, out, NULL);
}

enum kosdec_sfd_present_result kosdec_sfd_pvr_borrow_mask(
    struct kosdec_sfd_present *present, struct kosdec_sfd_pvr_surface *mask,
    struct kosdec_sfd_pvr_surface *color) {
    if(!mask)
        return KOSDEC_SFD_PRESENT_INVALID;
    return borrow_surfaces(present, color, mask);
}

enum kosdec_sfd_present_result kosdec_sfd_pvr_renderer_borrow(
    const struct kosdec_sfd_pvr_renderer *renderer, struct kosdec_sfd_pvr_surface *out) {
    if(!out || !renderer_title(renderer))
        return KOSDEC_SFD_PRESENT_INVALID;
    return renderer->plane == KOSDEC_SFD_PVR_MASK ?
        kosdec_sfd_pvr_borrow_mask(renderer->present, out, NULL) :
        kosdec_sfd_pvr_borrow_surface(renderer->present, out);
}

enum kosdec_sfd_present_result kosdec_sfd_pvr_retire_surface(struct kosdec_sfd_present *present) {
    struct kosdec_sfd_pvr_title *title = pvr_title(sfd_present_backend(present));
    if(!title)
        return KOSDEC_SFD_PRESENT_INVALID;
    if(title->sample_owner != present)
        return KOSDEC_SFD_PRESENT_EMPTY;
    struct kosdec_sfd_pvr_slot *sample = &title->sample;
    if(sample->pending)
        return KOSDEC_SFD_PRESENT_RETRY;
    if(!sample->ticket.id)
        return KOSDEC_SFD_PRESENT_EMPTY;

    pvr_render_stage_t stage;
    if(pvr_render_ticket_get_stage(&sample->ticket, &stage) < 0)
        return KOSDEC_SFD_PRESENT_RENDER_ERROR;
    if(stage < PVR_RENDER_STAGE_COMPLETE)
        return KOSDEC_SFD_PRESENT_RETRY;

    *sample = (struct kosdec_sfd_pvr_slot){0};
    title->sample_owner = NULL;
    sfd_present_unpin_surface(present);
    return KOSDEC_SFD_PRESENT_OK;
}

int kosdec_sfd_pvr_set_vertex_buffer(pvr_list_t list, void *buffer, size_t bytes,
    void **previous) {
    if(list != PVR_LIST_OP_POLY && list != PVR_LIST_TR_POLY) {
        errno = EINVAL;
        return -1;
    }
    return pvr_set_vertbuf_checked(list, buffer, bytes, previous);
}

int kosdec_sfd_pvr_scene_enable_luma(struct kosdec_sfd_pvr_scene *scene, unsigned bank) {
    if(!scene || bank >= 4) {
        errno = EINVAL;
        return -1;
    }
    if(scene->luma_enabled || scene->open) {
        errno = EBUSY;
        return -1;
    }

    uint32_t palette[SFD_PVR_LUMA_LEVELS];
    for(unsigned i = 0; i < SFD_PVR_LUMA_LEVELS; ++i)
        palette[i] = (uint32_t)i << 24;
    if(pvr_set_pal_entries(bank * SFD_PVR_LUMA_LEVELS, palette, SFD_PVR_LUMA_LEVELS) < 0)
        return -1;
    scene->luma_enabled = true;
    scene->luma_bank = (uint8_t)bank;
    return 0;
}

bool kosdec_sfd_pvr_scene_open(struct kosdec_sfd_pvr_scene *scene) {
    if(!scene || scene->open)
        return false;
    scene->open = true;
    return true;
}

static void bind_scene_ticket(struct kosdec_sfd_pvr_slot *const *slots, size_t count,
    const pvr_render_ticket_t *ticket) {
    for(size_t i = 0; i < count; ++i) {
        slots[i]->ticket = *ticket;
        slots[i]->pending = false;
    }
}

int kosdec_sfd_pvr_scene_finish(struct kosdec_sfd_pvr_scene *scene) {
    if(!scene || !scene->open) {
        errno = EINVAL;
        return -1;
    }

    scene->finishing = true;
    pvr_render_ticket_t ticket;
    if(pvr_scene_finish_tracked(&ticket) < 0)
        return -1;

    bind_scene_ticket(scene->pending, scene->count, &ticket);
    bind_scene_ticket(scene->sampled, scene->sample_count, &ticket);
    *scene = (struct kosdec_sfd_pvr_scene){
        .last_picture_index = scene->last_picture_index, .repeat_count = scene->repeat_count,
        .luma_enabled = scene->luma_enabled, .luma_bank = scene->luma_bank
    };
    return 0;
}
