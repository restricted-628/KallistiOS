/* Copyright (C) 2026 Joseph Black */

#include <kosdec/sfd_pvr_scene.h>

#include "convert_internal.h"
#include "pvr_internal.h"
#include "pvr_alpha_internal.h"
#include "workspace_internal.h"

#include <errno.h>
#include <stdalign.h>
#include <string.h>

enum held_mask_state { MASK_UNSET, MASK_CAPTURED, MASK_CLEAR };

struct sfd_pvr_resources {
    struct kosdec_sfd_pvr_title renderer;
    pvr_txr_surface_t *surfaces;
    size_t allocated;
    uint8_t *matte, *held_mask;
    size_t mask_bytes;
    bool matte_valid;
    enum held_mask_state held_mask_state;
    uint8_t luma[SFD_PVR_LUMA_LEVELS];
    struct sfd_pvr_alpha_curves alpha3, alpha5;
    uint16_t *pixels;
};

struct kosdec_sfd_pvr_movie {
    struct kosdec_sfd_title_parts parts;
    struct sfd_pvr_resources *resources;
};

struct movie_layout {
    struct kosdec_sfd_workspace_requirements work;
    struct sfd_pvr_resource_layout resource;
    size_t owner;
};

size_t kosdec_sfd_pvr_matte_bytes(unsigned width, unsigned height) {
    unsigned extent = width > height ? width : height;
    if(!extent)
        return 0;
    size_t side = 1;
    while(side < extent) {
        if(side > SIZE_MAX / 2)
            return 0;
        side *= 2;
    }
    return side <= SIZE_MAX / side ? side * side : 0;
}

bool sfd_pvr_resource_layout(struct kosdec_sfd_workspace_requirements *work,
    const struct kosdec_sfd_title_config *config, struct sfd_pvr_resource_layout *layout) {
    size_t count = config->picture_slots;
    size_t composition_bytes = sfd_pvr_composition_bytes(config->profile);
    unsigned side = sfd_pvr_mask_width(config->profile);
    layout->mask_bytes = (size_t)side * side;
    layout->reserve_matte = config->reserve_matte;
    layout->reserve_held_mask = config->reserve_held_mask;
    layout->external_pixels = config->external_composition;
    if(layout->external_pixels) {
        work->composition_bytes = composition_bytes;
        work->composition_alignment = 32;
    }
    size_t end;
    return count <= SIZE_MAX / 2 / sizeof(pvr_txr_surface_t) &&
           count <= SIZE_MAX / 2 / sizeof(pvr_ptr_t) &&
           count <= SIZE_MAX / sizeof(struct kosdec_sfd_pvr_slot) &&
           sfd_workspace_take(work, sizeof(struct sfd_pvr_resources),
               alignof(struct sfd_pvr_resources), &layout->state) &&
           sfd_workspace_take(work, layout->external_pixels ? 0 : composition_bytes,
               32, &layout->pixels) &&
           sfd_workspace_take(work, 2 * count * sizeof(pvr_txr_surface_t),
               alignof(pvr_txr_surface_t), &layout->surfaces) &&
           sfd_workspace_take(work, 2 * count * sizeof(pvr_ptr_t),
               alignof(pvr_ptr_t), &layout->textures) &&
           sfd_workspace_take(work, count * sizeof(struct kosdec_sfd_pvr_slot),
               alignof(struct kosdec_sfd_pvr_slot), &layout->slots) &&
           sfd_workspace_take(work, config->reserve_matte ? layout->mask_bytes : 0,
               32, &layout->matte) &&
           sfd_workspace_take(work, config->reserve_held_mask ? layout->mask_bytes : 0,
               32, &layout->held_mask) &&
           sfd_workspace_take(work, 0, work->alignment, &end);
}

static bool disjoint_composition(const struct kosdec_sfd_title_storage *storage,
    size_t bytes, const void *other, size_t other_bytes) {
    uintptr_t composition = (uintptr_t)storage->composition_memory;
    uintptr_t base = (uintptr_t)other;
    return !other_bytes || (composition < base ? base - composition >= bytes :
        composition - base >= other_bytes);
}

bool sfd_pvr_composition_valid(const struct kosdec_sfd_title_storage *storage,
    const struct kosdec_sfd_workspace_requirements *work) {
    if(!work->composition_bytes)
        return !storage->composition_memory && !storage->composition_bytes;
    return sfd_workspace_span_valid(storage->composition_memory, storage->composition_bytes,
               work->composition_bytes, work->composition_alignment) &&
           disjoint_composition(storage, work->composition_bytes, storage->memory, work->bytes) &&
           disjoint_composition(storage, work->composition_bytes, storage->decoder_memory, work->decoder_bytes);
}

static bool movie_layout(const struct kosdec_sfd_title_config *config,
    struct movie_layout *layout) {
    return kosdec_sfd_title_measure(config, &layout->work) &&
           sfd_workspace_take(&layout->work, sizeof(struct kosdec_sfd_pvr_movie),
               alignof(struct kosdec_sfd_pvr_movie), &layout->owner) &&
           sfd_pvr_resource_layout(&layout->work, config, &layout->resource);
}

bool kosdec_sfd_pvr_movie_measure(const struct kosdec_sfd_title_config *config,
    struct kosdec_sfd_workspace_requirements *requirements) {
    struct movie_layout layout;
    if(!requirements || !movie_layout(config, &layout))
        return false;
    *requirements = layout.work;
    return true;
}

static void default_luma(uint8_t *table) {
    for(unsigned i = 0; i < SFD_PVR_LUMA_LEVELS; ++i)
        table[i] = i <= 16 ? 0 : i >= 101 ? 255 : (uint8_t)((i - 16) * 3);
}

bool sfd_pvr_resource_set_luma_table(struct sfd_pvr_resources *resources, const float *alpha) {
    if(!resources || !resources->renderer.masks ||
       resources->renderer.profile == KOSDEC_SFD_PICTURE_FULL_ALPHA)
        return false;
    if(!alpha) {
        default_luma(resources->luma);
        return true;
    }
    uint8_t table[SFD_PVR_LUMA_LEVELS];
    if(!sfd_pvr_alpha_quantize(alpha, table))
        return false;
    memcpy(resources->luma, table, sizeof(table));
    return true;
}

bool sfd_pvr_resource_set_alpha3_table(struct sfd_pvr_resources *resources,
    unsigned bank, const float *alpha) {
    return resources && resources->renderer.masks &&
        resources->renderer.profile != KOSDEC_SFD_PICTURE_FULL_ALPHA &&
        sfd_pvr_alpha_update_three(resources->alpha3.opacity, bank, alpha);
}

bool sfd_pvr_resource_set_matte(struct sfd_pvr_resources *resources,
    const void *pixels, size_t bytes) {
    if(!resources || !resources->matte || !pixels || bytes != resources->mask_bytes)
        return false;
    memmove(resources->matte, pixels, bytes);
    resources->matte_valid = true;
    return true;
}

static unsigned spread_bits(unsigned bits) {
    bits = (bits | bits << 8) & 0x00ff00ff;
    bits = (bits | bits << 4) & 0x0f0f0f0f;
    bits = (bits | bits << 2) & 0x33333333;
    return (bits | bits << 1) & 0x55555555;
}

static void pack_mask(uint8_t *mask, const uint8_t *source, const uint8_t *opacity,
    struct sfd_picture_layout layout, unsigned mask_width) {
    if(layout.width != mask_width || layout.height != mask_width)
        memset(mask, 0, (size_t)mask_width * mask_width);
    for(unsigned y = 0; y < layout.height; ++y) {
        unsigned row = spread_bits(y);
        unsigned column = 0;
        /* Advance only X's Morton bits (the odd bits in the byte index). */
        for(unsigned x = 0; x < layout.width; ++x) {
            unsigned sample = *source++;
            mask[row | column] = opacity ? opacity[sample] : sample;
            column = (column - 0xaaaaaaaau) & 0xaaaaaaaau;
        }
    }
}

static enum kosdec_sfd_render_event movie_upload(void *context, size_t slot,
    const struct kosdec_sfd_mpeg_frame *frame) {
    struct sfd_pvr_resources *resources = context;
    const struct sfd_picture_layout layout = sfd_picture_layout(frame->profile);
    enum kosdec_sfd_blend blend = resources->renderer.blend;
    unsigned width = sfd_pvr_texture_width(frame->profile);
    unsigned height = sfd_pvr_texture_height(frame->profile);
    size_t color_bytes = (size_t)width * height * sizeof(uint16_t);
    bool masked = resources->renderer.masks != NULL;
    const struct sfd_pvr_alpha_curves *curves = NULL;
    if(layout.width < width || layout.height < height)
        memset(resources->pixels, 0, color_bytes);
    if(masked && !frame->alpha) {
        if(blend == KOSDEC_SFD_BLEND_ALPHA3)
            curves = &resources->alpha3;
        else if(blend == KOSDEC_SFD_BLEND_ALPHA5)
            curves = &resources->alpha5;
    }
    sfd_rgb565_frame(frame, resources->pixels, width, curves ? curves->display_y : NULL);
    if(pvr_txr_surface_upload(&resources->surfaces[slot], resources->pixels,
       color_bytes, PVR_TXR_TRANSFER_DMA) < 0)
        return errno == EINPROGRESS ? KOSDEC_SFD_RENDER_RETRY : KOSDEC_SFD_RENDER_ERROR;
    if(masked) {
        unsigned mask_width = sfd_pvr_mask_width(frame->profile);
        const uint8_t *mask;
        if(blend == KOSDEC_SFD_BLEND_HELD_MASK) {
            mask = resources->held_mask;
            if(resources->held_mask_state == MASK_CLEAR) {
                memset(resources->pixels, 0, resources->mask_bytes);
                mask = (uint8_t *)resources->pixels;
            }
        } else if(blend == KOSDEC_SFD_BLEND_MATTE)
            mask = resources->matte;
        else {
            const uint8_t *opacity = curves ? curves->opacity : resources->luma;
            mask = (uint8_t *)resources->pixels;
            pack_mask((uint8_t *)resources->pixels, frame->alpha ? frame->alpha : frame->y,
                frame->alpha ? NULL : opacity, layout, mask_width);
        }
        if(pvr_txr_surface_upload(&resources->surfaces[resources->renderer.count + slot],
           mask, resources->mask_bytes, PVR_TXR_TRANSFER_DMA) < 0)
            return errno == EINPROGRESS ? KOSDEC_SFD_RENDER_RETRY : KOSDEC_SFD_RENDER_ERROR;
        if(resources->held_mask && blend != KOSDEC_SFD_BLEND_HELD_MASK &&
           sfd_pvr_masked_blend(blend)) {
            memcpy(resources->held_mask, mask, resources->mask_bytes);
            resources->held_mask_state = MASK_CAPTURED;
        }
    }
    return KOSDEC_SFD_RENDER_OK;
}

void sfd_pvr_resource_release(struct sfd_pvr_resources *resources) {
    while(resources->allocated)
        pvr_txr_surface_release(&resources->surfaces[--resources->allocated]);
}

struct sfd_pvr_resources *sfd_pvr_resource_create(const struct kosdec_sfd_title_storage *storage,
    const struct sfd_pvr_resource_layout *layout, struct kosdec_sfd_pvr_scene *scene,
    size_t count, enum kosdec_sfd_picture_profile profile, struct kosdec_sfd_render_backend *backend) {
    bool full_alpha = profile == KOSDEC_SFD_PICTURE_FULL_ALPHA;
    if((full_alpha || layout->reserve_matte || layout->reserve_held_mask) &&
       !scene->luma_enabled) {
        errno = EINVAL;
        return NULL;
    }
    uint8_t *base = storage->memory;
    struct sfd_pvr_resources *resources = (void *)(base + layout->state);
    pvr_ptr_t *textures = (void *)(base + layout->textures);
    struct kosdec_sfd_pvr_slot *slots = (void *)(base + layout->slots);
    resources->surfaces = (void *)(base + layout->surfaces);
    resources->allocated = 0;
    resources->matte = layout->reserve_matte ? base + layout->matte : NULL;
    resources->held_mask = layout->reserve_held_mask ? base + layout->held_mask : NULL;
    resources->mask_bytes = layout->mask_bytes;
    resources->matte_valid = false;
    resources->held_mask_state = MASK_UNSET;
    resources->pixels = layout->external_pixels ? storage->composition_memory :
        (void *)(base + layout->pixels);
    memset(resources->pixels, 0, sfd_pvr_composition_bytes(profile));

    unsigned color_width = sfd_pvr_texture_width(profile);
    unsigned mask_width = sfd_pvr_mask_width(profile);
    size_t surface_count = scene->luma_enabled ? 2 * count : count;
    for(size_t i = 0; i < surface_count; ++i) {
        bool mask = i >= count;
        if(pvr_txr_surface_alloc(&resources->surfaces[i], mask ? mask_width : color_width,
           mask ? mask_width : sfd_pvr_texture_height(profile),
           mask ? PVR_TXR_SURFACE_PAL8BPP : PVR_TXR_SURFACE_RGB565,
           mask ? PVR_TXR_SURFACE_TWIDDLED : PVR_TXR_SURFACE_LINEAR, false) < 0)
            goto fail;
        ++resources->allocated;
        if(pvr_txr_surface_get_texture_address(&resources->surfaces[i], &textures[i]) < 0)
            goto fail;
    }
    if(!kosdec_sfd_pvr_title_init(&resources->renderer, scene, textures, slots, count,
       movie_upload, resources, backend)) {
        errno = EINVAL;
        goto fail;
    }
    resources->renderer.profile = profile;
    if(scene->luma_enabled) {
        resources->renderer.masks = textures + count;
        if(full_alpha)
            resources->renderer.blend = KOSDEC_SFD_BLEND_ALPHA256;
        else {
            default_luma(resources->luma);
            sfd_pvr_alpha_init(&resources->alpha3, &resources->alpha5);
        }
    }
    return resources;

fail:
    {
        int saved = errno;
        sfd_pvr_resource_release(resources);
        errno = saved;
        return NULL;
    }
}

bool sfd_pvr_resource_set_blend(struct sfd_pvr_resources *resources, enum kosdec_sfd_blend blend) {
    if(!resources || (blend == KOSDEC_SFD_BLEND_MATTE && !resources->matte_valid) ||
       (blend == KOSDEC_SFD_BLEND_HELD_MASK && resources->held_mask_state == MASK_UNSET) ||
       !kosdec_sfd_pvr_set_blend(&resources->renderer, blend))
        return false;
    if(resources->held_mask && !sfd_pvr_masked_blend(blend))
        resources->held_mask_state = MASK_CLEAR;
    return true;
}

int kosdec_sfd_pvr_movie_create(const struct kosdec_sfd_title_storage *storage,
    const struct kosdec_sfd_title_config *config, struct kosdec_sfd_pvr_scene *scene,
    struct kosdec_sfd_pvr_movie **out) {
    struct movie_layout layout;
    if(!scene || !out || !movie_layout(config, &layout) ||
       !sfd_workspace_storage_valid(storage, &layout.work) ||
       !sfd_pvr_composition_valid(storage, &layout.work)) {
        errno = EINVAL;
        return -1;
    }

    struct kosdec_sfd_render_backend backend;
    struct sfd_pvr_resources *resources = sfd_pvr_resource_create(storage,
        &layout.resource, scene, config->picture_slots, config->profile, &backend);
    if(!resources)
        return -1;
    struct kosdec_sfd_pvr_movie *movie = (void *)((uint8_t *)storage->memory + layout.owner);
    if(!kosdec_sfd_title_init(storage, config, &backend, &movie->parts)) {
        sfd_pvr_resource_release(resources);
        errno = EINVAL;
        return -1;
    }
    movie->resources = resources;
    *out = movie;
    return 0;
}

const struct kosdec_sfd_title_parts *kosdec_sfd_pvr_movie_parts(
    const struct kosdec_sfd_pvr_movie *movie) {
    return movie && movie->resources ? &movie->parts : NULL;
}

bool kosdec_sfd_pvr_movie_set_blend(struct kosdec_sfd_pvr_movie *movie,
    enum kosdec_sfd_blend blend) {
    return movie && sfd_pvr_resource_set_blend(movie->resources, blend);
}

bool kosdec_sfd_pvr_movie_set_luma_table(struct kosdec_sfd_pvr_movie *movie,
    const float *alpha) {
    return movie && sfd_pvr_resource_set_luma_table(movie->resources, alpha);
}

bool kosdec_sfd_pvr_movie_set_alpha3_table(struct kosdec_sfd_pvr_movie *movie,
    unsigned bank, const float *alpha) {
    return movie && sfd_pvr_resource_set_alpha3_table(movie->resources, bank, alpha);
}

bool kosdec_sfd_pvr_movie_set_matte(struct kosdec_sfd_pvr_movie *movie,
    const void *pixels, size_t bytes) {
    return movie && sfd_pvr_resource_set_matte(movie->resources, pixels, bytes);
}

enum kosdec_sfd_player_result kosdec_sfd_pvr_movie_destroy(struct kosdec_sfd_pvr_movie *movie) {
    if(!movie)
        return KOSDEC_SFD_PLAYER_INVALID;
    if(!movie->resources)
        return KOSDEC_SFD_PLAYER_OK;
    enum kosdec_sfd_player_result result = kosdec_sfd_title_destroy(&movie->parts);
    if(result == KOSDEC_SFD_PLAYER_OK) {
        sfd_pvr_resource_release(movie->resources);
        movie->resources = NULL;
    }
    return result;
}
