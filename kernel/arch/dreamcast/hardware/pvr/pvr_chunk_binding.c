/* KallistiOS ##version##

   pvr_chunk_binding.c
   Copyright (C) 2026 Joseph Black
*/

#include <dc/pvr_chunk_binding.h>
#include <dc/sh4zam.h>

#include <errno.h>
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "pvr_lighting_internal.h"
#include "pvr_chunk_layer_internal.h"

_Static_assert(PVR_FILTER_BILINEAR == 1, "layer filter encoding");
_Static_assert(PVR_UVFLIP_UV == 3, "layer flip encoding");
_Static_assert(PVR_UVCLAMP_UV == 3, "layer clamp encoding");
_Static_assert(PVR_MIPBIAS_0_25 == 1, "layer minimum bias encoding");
_Static_assert(PVR_MIPBIAS_3_75 == 15, "layer maximum bias encoding");

#define PVR_CHUNK_RENDER_STATE_ALL \
    (PVR_CHUNK_RENDER_BLEND | PVR_CHUNK_RENDER_MIPMAP_ADJUST | \
     PVR_CHUNK_RENDER_SPECULAR_EXPONENT | PVR_CHUNK_RENDER_TEXTURE | \
     PVR_CHUNK_RENDER_DIFFUSE | PVR_CHUNK_RENDER_AMBIENT | \
     PVR_CHUNK_RENDER_SPECULAR | PVR_CHUNK_RENDER_BUMP_BASIS)

#define PVR_CHUNK_RENDER_SECONDARY_STATE_ALL \
    (PVR_CHUNK_RENDER_SPECULAR_EXPONENT | PVR_CHUNK_RENDER_TEXTURE | \
     PVR_CHUNK_RENDER_DIFFUSE | PVR_CHUNK_RENDER_AMBIENT | \
     PVR_CHUNK_RENDER_SPECULAR)

#define PVR_CHUNK_RENDER_POLICY_FEATURES_ALL \
    (PVR_CHUNK_RENDER_POLICY_ENVIRONMENT_MAP | \
     PVR_CHUNK_RENDER_POLICY_DEPTH_CUE_ALPHA)

typedef struct resolved_texture {
    pvr_ptr_t base;
    int format;
    int width;
    int height;
    pvr_filter_mode_t filter;
    pvr_mip_bias_t mip_bias;
    pvr_uv_flip_t uv_flip;
    pvr_uv_clamp_t uv_clamp;
    int mipmapped;
    uint32_t compile_flag;
} resolved_texture_t;

static int checked_range(const void *pointer, size_t count,
                         size_t element_size, uintptr_t *start,
                         size_t *byte_size) {
    if(!pointer || !count || count > SIZE_MAX / element_size) {
        errno = !pointer || !count ? EINVAL : ERANGE;
        return -1;
    }

    *start = (uintptr_t)pointer;
    *byte_size = count * element_size;
    if(*byte_size > UINTPTR_MAX - *start) {
        errno = ERANGE;
        return -1;
    }
    return 0;
}

static int ranges_overlap(uintptr_t lhs, size_t lhs_size,
                          uintptr_t rhs, size_t rhs_size) {
    return lhs < rhs + rhs_size && rhs < lhs + lhs_size;
}

static int vertex_requires_application_policy(
        const pvr_chunk_render_state_t *state,
        const pvr_chunk_vertex_attributes_t *attributes) {
    return (attributes->present &
            (PVR_CHUNK_VERTEX_ATTR_DIFFUSE_INTENSITY |
             PVR_CHUNK_VERTEX_ATTR_SPECULAR_INTENSITY)) ||
           attributes->position.w != 1.0f ||
           (state->present & PVR_CHUNK_RENDER_BUMP_BASIS);
}

static int table_view_valid(const pvr_chunk_texture_table_view_t *view) {
    uintptr_t start;
    size_t bytes;

    if(!view || (view->table.binding_count && !view->table.bindings)) {
        errno = EINVAL;
        return 0;
    }
    if(view->table.binding_count >
       SIZE_MAX / sizeof(*view->table.bindings)) {
        errno = ERANGE;
        return 0;
    }
    bytes = view->table.binding_count * sizeof(*view->table.bindings);
    start = (uintptr_t)view->table.bindings;
    if(bytes > UINTPTR_MAX - start) {
        errno = ERANGE;
        return 0;
    }
    return 1;
}

static int binding_surface_format(
    const pvr_chunk_texture_binding_t *binding, uint32_t *format) {
    const pvr_txr_surface_t *surface;
    pvr_txr_level_info_t level;
    uintptr_t address;
    uint32_t value;

    if(!binding || !format || !binding->surface) {
        errno = EINVAL;
        return -1;
    }
    surface = binding->surface;
    if(pvr_txr_surface_get_level(surface, 0, &level) < 0)
        return -1;
    /* Surface descriptors are caller-owned, so revalidate the complete VRAM
       binding whenever it is admitted or resolved. */
    if(!surface->vram) {
        errno = ENODEV;
        return -1;
    }
    if((uintptr_t)surface->vram & 7u) {
        errno = EINVAL;
        return -1;
    }
    address = (uintptr_t)surface->vram;
    if(address < PVR_RAM_INT_BASE || address >= PVR_RAM_INT_TOP) {
        errno = EFAULT;
        return -1;
    }
    if(surface->capacity < surface->byte_size ||
       surface->capacity > PVR_RAM_INT_TOP - address) {
        errno = ENOSPC;
        return -1;
    }

    value = pvr_txr_surface_pvr_format(surface);
    if(value == UINT32_MAX)
        return -1;
    switch(surface->format) {
        case PVR_TXR_SURFACE_PAL4BPP:
            if(binding->palette > 63u) {
                errno = ERANGE;
                return -1;
            }
            value |= PVR_TXRFMT_4BPP_PAL(binding->palette);
            break;
        case PVR_TXR_SURFACE_PAL8BPP:
            if(binding->palette > 3u) {
                errno = ERANGE;
                return -1;
            }
            value |= PVR_TXRFMT_8BPP_PAL(binding->palette);
            break;
        default:
            if(binding->palette) {
                errno = EINVAL;
                return -1;
            }
            break;
    }
    *format = value;
    return 0;
}

static int residency_binding_layout_valid(
        const pvr_chunk_residency_binding_t *binding) {
    uintptr_t texture_start;
    uintptr_t handle_start;
    size_t texture_bytes;
    size_t handle_bytes;

    if(!binding || !binding->residency || !binding->residency->slots
       || !binding->residency->surfaces || !binding->residency->slot_count
       || !binding->textures || !binding->handles || !binding->capacity
       || binding->count > binding->capacity
       || (binding->destination != PVR_GEOMETRY_SINK_CURRENT_LIST
           && binding->destination != PVR_GEOMETRY_SINK_BUFFERED_LIST)) {
        errno = EINVAL;
        return 0;
    }
    if(checked_range(binding->textures, binding->capacity,
                     sizeof(*binding->textures), &texture_start,
                     &texture_bytes) < 0
       || checked_range(binding->handles, binding->capacity,
                        sizeof(*binding->handles), &handle_start,
                        &handle_bytes) < 0)
        return 0;
    if(ranges_overlap(texture_start, texture_bytes,
                      handle_start, handle_bytes)) {
        errno = EINVAL;
        return 0;
    }
    return 1;
}

static int residency_binding_structural_valid(
        const pvr_chunk_residency_binding_t *binding) {
    pvr_txr_residency_status_t status;

    return residency_binding_layout_valid(binding)
        && pvr_txr_residency_get_status(binding->residency, &status) == 0;
}

static int residency_binding_entries_valid(
        const pvr_chunk_residency_binding_t *binding) {
    uint16_t previous = 0;
    size_t i;

    if(!residency_binding_structural_valid(binding))
        return 0;
    for(i = 0; i < binding->count; ++i) {
        const pvr_chunk_texture_binding_t *texture = &binding->textures[i];
        const pvr_txr_residency_handle_t *handle = &binding->handles[i];
        uint32_t format;

        if(texture->identifier > PVR_CHUNK_TEXTURE_IDENTIFIER_MAX
           || (i && texture->identifier <= previous)
           || !texture->surface || !handle->generation
           || handle->slot >= binding->residency->slot_count) {
            errno = EINVAL;
            return 0;
        }
        if(binding->residency->slots[handle->slot].generation
           != handle->generation) {
            errno = ESTALE;
            return 0;
        }
        if(binding->residency->slots[handle->slot].state
           != PVR_TXR_RESIDENCY_READY
           || binding->residency->slots[handle->slot].pin_count == 0
           || binding->residency->slots[handle->slot].identifier
              != texture->identifier
           || texture->surface != &binding->residency->surfaces[handle->slot]) {
            errno = EINVAL;
            return 0;
        }
        if(binding_surface_format(texture, &format) < 0)
            return 0;
        previous = texture->identifier;
    }
    return 1;
}

static size_t residency_binding_lower_bound(
        const pvr_chunk_residency_binding_t *binding, uint16_t identifier) {
    size_t lower = 0;
    size_t upper = binding->count;

    while(lower < upper) {
        size_t middle = lower + (upper - lower) / 2u;

        if(binding->textures[middle].identifier < identifier)
            lower = middle + 1u;
        else
            upper = middle;
    }
    return lower;
}

static int residency_binding_identifier_valid(
        const pvr_chunk_residency_binding_t *binding, uint16_t identifier) {
    const pvr_chunk_texture_binding_t *texture;
    const pvr_txr_residency_handle_t *handle;
    size_t position = residency_binding_lower_bound(binding, identifier);

    if(position == binding->count
       || binding->textures[position].identifier != identifier) {
        errno = ENOENT;
        return 0;
    }
    texture = &binding->textures[position];
    handle = &binding->handles[position];
    if(!handle->generation
       || handle->slot >= binding->residency->slot_count) {
        errno = EINVAL;
        return 0;
    }
    if(binding->residency->slots[handle->slot].generation
       != handle->generation) {
        errno = ESTALE;
        return 0;
    }
    if(binding->residency->slots[handle->slot].state
       != PVR_TXR_RESIDENCY_READY
       || !binding->residency->slots[handle->slot].pin_count
       || binding->residency->slots[handle->slot].identifier != identifier
       || texture->surface != &binding->residency->surfaces[handle->slot]) {
        errno = EINVAL;
        return 0;
    }
    return 1;
}

static int residency_binding_acquire(
        pvr_chunk_residency_binding_t *binding, uint16_t identifier) {
    pvr_chunk_texture_binding_t texture;
    pvr_txr_residency_handle_t handle;
    pvr_txr_surface_t *surface;
    size_t position = residency_binding_lower_bound(binding, identifier);
    uint32_t format;
    uint8_t palette = 0;

    if(position < binding->count
       && binding->textures[position].identifier == identifier)
        return 0;
    if(binding->count == binding->capacity) {
        errno = ENOSPC;
        return -1;
    }
    if(binding->palette_resolver
       && binding->palette_resolver(identifier, &palette,
                                    binding->palette_data) < 0)
        return -1;
    if(pvr_txr_residency_acquire(binding->residency, identifier, &handle,
                                 &surface) < 0)
        return -1;

    texture.identifier = identifier;
    texture.palette = palette;
    texture.surface = surface;
    if(binding_surface_format(&texture, &format) < 0) {
        int saved_errno = errno;

        (void)pvr_txr_residency_unpin(binding->residency, handle);
        errno = saved_errno;
        return -1;
    }

    if(position < binding->count) {
        memmove(&binding->textures[position + 1u],
                &binding->textures[position],
                (binding->count - position) * sizeof(*binding->textures));
        memmove(&binding->handles[position + 1u],
                &binding->handles[position],
                (binding->count - position) * sizeof(*binding->handles));
    }
    binding->textures[position] = texture;
    binding->handles[position] = handle;
    ++binding->count;
    return 0;
}

int pvr_chunk_texture_table_open(
        const pvr_chunk_texture_table_t *table,
        pvr_chunk_texture_table_view_t *view) {
    pvr_chunk_texture_table_view_t candidate;
    uint16_t previous = 0;
    size_t i;

    if(!view || !table || (table->binding_count && !table->bindings)) {
        errno = EINVAL;
        return -1;
    }
    if(table->binding_count > SIZE_MAX / sizeof(*table->bindings) ||
       table->binding_count * sizeof(*table->bindings) >
       UINTPTR_MAX - (uintptr_t)table->bindings) {
        errno = ERANGE;
        return -1;
    }

    for(i = 0; i < table->binding_count; ++i) {
        const pvr_chunk_texture_binding_t *binding = &table->bindings[i];
        uint32_t format;

        if(binding->identifier > PVR_CHUNK_TEXTURE_IDENTIFIER_MAX) {
            errno = ERANGE;
            return -1;
        }
        if(i && binding->identifier <= previous) {
            errno = binding->identifier == previous ? EEXIST : EINVAL;
            return -1;
        }
        if(binding_surface_format(binding, &format) < 0)
            return -1;
        previous = binding->identifier;
    }

    candidate.table = *table;
    *view = candidate;
    return 0;
}

int pvr_chunk_texture_table_find(
        const pvr_chunk_texture_table_view_t *view, uint16_t identifier,
        const pvr_chunk_texture_binding_t **binding) {
    size_t lower = 0;
    size_t upper;

    if(!binding) {
        errno = EINVAL;
        return -1;
    }
    *binding = NULL;
    if(identifier > PVR_CHUNK_TEXTURE_IDENTIFIER_MAX) {
        errno = ERANGE;
        return -1;
    }
    if(!table_view_valid(view))
        return -1;

    /* Use a lower-bound search so the result is deterministic for every table
       size and never reads outside the admitted array. */
    upper = view->table.binding_count;
    while(lower < upper) {
        size_t middle = lower + (upper - lower) / 2u;
        uint16_t candidate = view->table.bindings[middle].identifier;

        if(candidate < identifier)
            lower = middle + 1u;
        else
            upper = middle;
    }
    if(lower == view->table.binding_count ||
       view->table.bindings[lower].identifier != identifier) {
        errno = ENOENT;
        return -1;
    }
    *binding = &view->table.bindings[lower];
    return 0;
}

static int resolve_texture(
    const pvr_chunk_texture_table_view_t *textures,
    const pvr_chunk_render_state_t *state,
    const pvr_chunk_texture_state_t *texture,
    uint32_t compile_flag, resolved_texture_t *resolved) {
    const pvr_chunk_texture_binding_t *binding;
    const pvr_txr_surface_t *surface;
    uint32_t format;
    uint8_t mip_bias;

    if(texture->filter > PVR_FILTER_TRILINEAR2 || texture->supersample > 1u ||
       texture->uv_flip > PVR_UVFLIP_UV ||
       texture->uv_clamp > PVR_UVCLAMP_UV) {
        errno = EILSEQ;
        return -1;
    }
    if(pvr_chunk_texture_table_find(textures, texture->identifier,
                                    &binding) < 0 ||
       binding_surface_format(binding, &format) < 0)
        return -1;
    surface = binding->surface;
    mip_bias = state->present & PVR_CHUNK_RENDER_MIPMAP_ADJUST ?
               state->mipmap_adjust : texture->mipmap_adjust;
    if(surface->mipmapped &&
       (mip_bias < PVR_MIPBIAS_0_25 || mip_bias > PVR_MIPBIAS_3_75)) {
        errno = EILSEQ;
        return -1;
    }

    if(pvr_txr_surface_get_texture_address(surface, &resolved->base) < 0)
        return -1;
    resolved->format = (int)format;
    resolved->width = (int)surface->width;
    resolved->height = (int)surface->height;
    resolved->filter = (pvr_filter_mode_t)texture->filter;
    resolved->mip_bias = surface->mipmapped ?
                         (pvr_mip_bias_t)mip_bias : PVR_MIPBIAS_NORMAL;
    resolved->uv_flip = (pvr_uv_flip_t)texture->uv_flip;
    resolved->uv_clamp = (pvr_uv_clamp_t)texture->uv_clamp;
    resolved->mipmapped = surface->mipmapped;
    resolved->compile_flag = texture->supersample ? compile_flag : 0;
    return 0;
}

static void apply_primary_texture(pvr_poly_cxt_t *context,
                                  const resolved_texture_t *texture) {
    context->txr.enable = true;
    context->txr.filter = texture->filter;
    context->txr.mipmap = texture->mipmapped;
    context->txr.mipmap_bias = texture->mip_bias;
    context->txr.uv_flip = texture->uv_flip;
    context->txr.uv_clamp = texture->uv_clamp;
    context->txr.width = texture->width;
    context->txr.height = texture->height;
    context->txr.format = texture->format;
    context->txr.base = texture->base;
}

static void apply_secondary_texture(pvr_poly_cxt_t *context,
                                    const resolved_texture_t *texture) {
    context->txr2.enable = true;
    context->txr2.filter = texture->filter;
    context->txr2.mipmap = texture->mipmapped;
    context->txr2.mipmap_bias = texture->mip_bias;
    context->txr2.uv_flip = texture->uv_flip;
    context->txr2.uv_clamp = texture->uv_clamp;
    context->txr2.width = texture->width;
    context->txr2.height = texture->height;
    context->txr2.format = texture->format;
    context->txr2.base = texture->base;
}

static int strip_is_two_volume(uint8_t type) {
    return type == PVR_CHUNK_STRIP_TWO_VOLUME ||
           type == PVR_CHUNK_STRIP_UV8_TWO_VOLUME ||
           type == PVR_CHUNK_STRIP_UV10_TWO_VOLUME ||
           type == PVR_CHUNK_STRIP_UV8_FIXED_TWO_VOLUME ||
           type == PVR_CHUNK_STRIP_UV10_FIXED_TWO_VOLUME ||
           type == PVR_CHUNK_STRIP_UV_FLOAT_TWO_VOLUME;
}

static int render_state_valid(const pvr_chunk_render_state_t *state,
                              const pvr_chunk_strip_view_t *strip) {
    if(!state || !strip || strip->type < PVR_CHUNK_STRIP_INDEX ||
       strip->type > PVR_CHUNK_STRIP_UV_FLOAT_TWO_VOLUME ||
       (strip->flags & ~PVR_CHUNK_STRIP_FLAGS_MASK) ||
       /* The callback state and view must describe the same decoded strip. */
       state->strip_flags != strip->flags ||
       (state->present & ~PVR_CHUNK_RENDER_STATE_ALL) ||
       (state->secondary_present & ~PVR_CHUNK_RENDER_SECONDARY_STATE_ALL) ||
       state->blend_source < PVR_BLEND_ZERO ||
       state->blend_source > PVR_BLEND_INVDESTALPHA ||
       state->blend_destination < PVR_BLEND_ZERO ||
       state->blend_destination > PVR_BLEND_INVDESTALPHA) {
        errno = EILSEQ;
        return 0;
    }
    return 1;
}

static int resolve_material(
        pvr_material_t *material, pvr_chunk_material_context_t *resolved,
        const pvr_poly_cxt_t *base_context,
        const pvr_chunk_texture_table_view_t *textures,
        const pvr_chunk_render_state_t *state,
        const pvr_chunk_strip_view_t *strip) {
    pvr_poly_cxt_t context;
    pvr_material_t candidate;
    resolved_texture_t primary;
    resolved_texture_t secondary;
    uint32_t compile_flags = 0;
    int two_volume;

    if(!material || !base_context || !table_view_valid(textures) ||
       !render_state_valid(state, strip)) {
        if(!material || !base_context)
            errno = EINVAL;
        return -1;
    }
    two_volume = strip_is_two_volume(strip->type);
    if((two_volume && !base_context->fmt.modifier) ||
       (!two_volume && base_context->fmt.modifier) ||
       (!two_volume && state->secondary_present)) {
        errno = EINVAL;
        return -1;
    }

    context = *base_context;
    context.gen.alpha = !!(strip->flags & PVR_CHUNK_STRIP_USE_ALPHA);
    context.gen.shading = !(strip->flags & PVR_CHUNK_STRIP_FLAT_SHADED) &&
                          base_context->gen.shading;
    context.gen.culling = strip->flags & PVR_CHUNK_STRIP_DOUBLE_SIDED ?
                          PVR_CULLING_NONE : base_context->gen.culling;
    context.gen.specular =
        !(strip->flags & (PVR_CHUNK_STRIP_IGNORE_SPECULAR |
                          PVR_CHUNK_STRIP_UNLIT)) &&
        (base_context->gen.specular ||
         (state->present & PVR_CHUNK_RENDER_SPECULAR));
    if(two_volume)
        context.gen.alpha2 = context.gen.alpha;

    if(state->present & PVR_CHUNK_RENDER_BLEND) {
        context.blend.src = state->blend_source;
        context.blend.dst = state->blend_destination;
        if(two_volume) {
            context.blend.src2 = state->blend_source;
            context.blend.dst2 = state->blend_destination;
        }
    }

    context.txr.enable = false;
    context.txr2.enable = false;
    if(state->present & PVR_CHUNK_RENDER_TEXTURE) {
        if(resolve_texture(textures, state, &state->texture,
                           PVR_COMPILE_SUPERSAMPLE, &primary) < 0)
            return -1;
        apply_primary_texture(&context, &primary);
        compile_flags |= primary.compile_flag;
    }
    if(state->secondary_present & PVR_CHUNK_RENDER_TEXTURE) {
        if(!two_volume ||
           resolve_texture(textures, state, &state->secondary_texture,
                           PVR_COMPILE_SUPERSAMPLE_2, &secondary) < 0)
            return -1;
        apply_secondary_texture(&context, &secondary);
        compile_flags |= secondary.compile_flag;
    }

    /* Compile into a local candidate so every validation or compiler failure
       leaves the caller's material byte-for-byte unchanged. */
    if(two_volume) {
        if(pvr_material_compile_two_volume(&candidate, &context,
                                           compile_flags) < 0)
            return -1;
    }
    else if(pvr_material_compile_polygon(&candidate, &context,
                                         compile_flags) < 0) {
        return -1;
    }
    *material = candidate;
    if(resolved) {
        resolved->context = context;
        resolved->compile_flags = compile_flags;
    }
    return 0;
}

int pvr_chunk_material_resolve(
        pvr_material_t *material, const pvr_poly_cxt_t *base_context,
        const pvr_chunk_texture_table_view_t *textures,
        const pvr_chunk_render_state_t *state,
        const pvr_chunk_strip_view_t *strip) {
    return resolve_material(material, NULL, base_context, textures, state,
                            strip);
}

int pvr_chunk_material_resolve_context(
        pvr_chunk_material_context_t *resolved,
        const pvr_poly_cxt_t *base_context,
        const pvr_chunk_texture_table_view_t *textures,
        const pvr_chunk_render_state_t *state,
        const pvr_chunk_strip_view_t *strip) {
    pvr_material_t material;

    if(!resolved) {
        errno = EINVAL;
        return -1;
    }
    /* Keep one authoritative mapping and validation path. Ordinary draws do
       not pay for a second context copy or a second header compilation. */
    return resolve_material(&material, resolved, base_context, textures, state,
                            strip);
}

int pvr_chunk_material_resolve_layer(
        pvr_material_recipe_t *recipe,
        const pvr_chunk_material_context_t *surface,
        const pvr_chunk_texture_table_view_t *textures,
        const pvr_chunk_material_layer_t *layer) {
    pvr_chunk_render_state_t state = { 0 };
    resolved_texture_t texture;
    pvr_poly_cxt_t auxiliary;

    if(!recipe || !surface) {
        errno = EINVAL;
        return -1;
    }
    if(material_layer_valid(layer) < 0 ||
       resolve_texture(textures, &state, &layer->texture,
                       PVR_COMPILE_SUPERSAMPLE, &texture) < 0)
        return -1;
    /* No stream mip override: each input owns its sampling. The recipe keeps
       surface geometry policy and supplies the layer's neutral alpha state. */
    auxiliary = surface->context;
    apply_primary_texture(&auxiliary, &texture);
    if(layer->role == PVR_MATERIAL_PASS_LIGHTMAP)
        return pvr_material_compile_lightmap(recipe, &surface->context,
                                             &auxiliary,
                                             surface->compile_flags,
                                             texture.compile_flag);
    return pvr_material_compile_emissive(recipe, &surface->context, &auxiliary,
                                         surface->compile_flags,
                                         texture.compile_flag);
}

int pvr_chunk_material_layer_prepare_vertex(
        const pvr_chunk_material_layer_t *layer,
        const pvr_vertex_t *source, pvr_vertex_t *output) {
    pvr_vertex_t candidate;

    if(!source || !output) {
        errno = EINVAL;
        return -1;
    }
    if(material_layer_valid(layer) < 0)
        return -1;
    if(!isfinite(source->u) || !isfinite(source->v)) {
        errno = EDOM;
        return -1;
    }
    candidate = *source;
    candidate.u = layer->uv[0][0] * source->u +
                  layer->uv[0][1] * source->v + layer->uv[0][2];
    candidate.v = layer->uv[1][0] * source->u +
                  layer->uv[1][1] * source->v + layer->uv[1][2];
    if(!isfinite(candidate.u) || !isfinite(candidate.v)) {
        errno = ERANGE;
        return -1;
    }
    candidate.argb = layer->rgb |
        (layer->role == PVR_MATERIAL_PASS_LIGHTMAP ? UINT32_C(0xff000000) : 0);
    candidate.oargb = 0;
    *output = candidate;
    return 0;
}

int pvr_chunk_material_binding_init(
        pvr_chunk_material_binding_t *binding,
        const pvr_poly_cxt_t *base_context,
        const pvr_chunk_texture_table_view_t *textures,
        pvr_geometry_sink_kind_t destination) {
    pvr_chunk_material_binding_t candidate;
    pvr_material_t material;

    if(!binding || !base_context || !table_view_valid(textures) ||
       (destination != PVR_GEOMETRY_SINK_CURRENT_LIST &&
        destination != PVR_GEOMETRY_SINK_BUFFERED_LIST)) {
        if(!binding || !base_context ||
           (destination != PVR_GEOMETRY_SINK_CURRENT_LIST &&
            destination != PVR_GEOMETRY_SINK_BUFFERED_LIST))
            errno = EINVAL;
        return -1;
    }
    if(base_context->fmt.modifier) {
        if(pvr_material_compile_two_volume(&material, base_context, 0) < 0)
            return -1;
    }
    else if(pvr_material_compile_polygon(&material, base_context, 0) < 0) {
        return -1;
    }

    candidate.textures = *textures;
    candidate.context = *base_context;
    candidate.destination = destination;
    *binding = candidate;
    return 0;
}

static int context_list_matches(const pvr_poly_cxt_t *context,
                                const pvr_chunk_render_state_t *state) {
    pvr_list_t list;

    if(!context || !state) {
        errno = EINVAL;
        return -1;
    }
    if(pvr_chunk_render_state_list(state, &list) < 0)
        return -1;
    return list == context->list_type;
}

static int context_list_filter(const pvr_poly_cxt_t *context,
                               const pvr_chunk_render_state_t *state,
                               const pvr_chunk_strip_view_t *strip) {
    if(!strip || !state || state->strip_flags != strip->flags) {
        errno = EINVAL;
        return -1;
    }
    return context_list_matches(context, state);
}

int pvr_chunk_material_binding_filter_strip(
        const pvr_chunk_render_state_t *state,
        const pvr_chunk_strip_view_t *strip, void *data) {
    const pvr_chunk_material_binding_t *binding = data;

    if(!binding) {
        errno = EINVAL;
        return -1;
    }
    return context_list_filter(&binding->context, state, strip);
}

int pvr_chunk_material_binding_filter_cached_strip(
        const pvr_chunk_cached_strip_t *strip, void *data) {
    const pvr_chunk_material_binding_t *binding = data;

    if(!binding || !strip ||
       strip->source_flags != strip->state.strip_flags) {
        errno = EINVAL;
        return -1;
    }
    return context_list_matches(&binding->context, &strip->state);
}

int pvr_chunk_material_binding_begin_strip(
        const pvr_chunk_render_state_t *state,
        const pvr_chunk_strip_view_t *strip, void *data) {
    const pvr_chunk_material_binding_t *binding = data;
    pvr_material_t material;

    if(!binding) {
        errno = EINVAL;
        return -1;
    }
    {
        int selected = context_list_filter(
            &binding->context, state, strip);

        if(selected <= 0) {
            if(!selected)
                errno = EPROTOTYPE;
            return -1;
        }
    }
    if(pvr_chunk_material_resolve(&material, &binding->context,
                                  &binding->textures, state, strip) < 0)
        return -1;
    /* This adapter deliberately retains no material cache: each strip's
       persistent model state is resolved at the callback boundary. */
    if(binding->destination == PVR_GEOMETRY_SINK_CURRENT_LIST)
        return pvr_material_submit(&material);
    if(binding->destination == PVR_GEOMETRY_SINK_BUFFERED_LIST)
        return pvr_material_submit_list(&material, binding->context.list_type);

    errno = EINVAL;
    return -1;
}

static int cached_strip_view_init(const pvr_chunk_cached_strip_t *cached,
                                  pvr_chunk_strip_view_t *strip) {
    if(!cached || !strip || cached->reserved ||
       cached->source_type < PVR_CHUNK_STRIP_INDEX ||
       cached->source_type > PVR_CHUNK_STRIP_UV_FLOAT_TWO_VOLUME ||
       (cached->source_flags & ~PVR_CHUNK_STRIP_FLAGS_MASK) ||
       cached->source_flags != cached->state.strip_flags) {
        errno = EINVAL;
        return -1;
    }

    memset(strip, 0, sizeof(*strip));
    strip->type = cached->source_type;
    strip->flags = cached->source_flags;
    return 0;
}

int pvr_chunk_material_binding_begin_cached_strip(
        const pvr_chunk_cached_strip_t *cached, void *data) {
    pvr_chunk_strip_view_t strip;

    if(cached_strip_view_init(cached, &strip) < 0)
        return -1;
    return pvr_chunk_material_binding_begin_strip(&cached->state, &strip,
                                                  data);
}

static const vector_t *vertex_normal_select(
        const pvr_chunk_vertex_attributes_t *vertex_attributes,
        const pvr_chunk_strip_attributes_t *strip_attributes) {
    if(strip_attributes->present & PVR_CHUNK_STRIP_ATTR_NORMAL)
        return &strip_attributes->normal;
    if(vertex_attributes->present & PVR_CHUNK_VERTEX_ATTR_NORMAL)
        return &vertex_attributes->normal;
    return NULL;
}

static int environment_map_normal_apply(
        const pvr_normal_matrix_t *normal_matrix, const vector_t *source,
        pvr_vertex_t *vertex) {
    pvr_normal_stream_t stream;
    pvr_normal_result_t result;
    vector_t view_normal;
    float uv[2];

    if(!normal_matrix || !source || !vertex) {
        errno = EINVAL;
        return -1;
    }
    stream.normals = source;
    stream.normal_count = 1;
    stream.stride = sizeof(*source);
    if(pvr_normal_transform(&view_normal, 1, &stream, normal_matrix,
                            &result) < 0 ||
       pvr_environment_map_uv(uv, &view_normal) < 0)
        return -1;
    vertex->u = uv[0];
    vertex->v = uv[1];
    return 0;
}

static int environment_map_apply(
        const pvr_normal_matrix_t *normal_matrix,
        const pvr_chunk_vertex_attributes_t *vertex_attributes,
        const pvr_chunk_strip_attributes_t *strip_attributes,
        pvr_vertex_t *vertex) {
    const vector_t *source = vertex_normal_select(vertex_attributes,
                                                   strip_attributes);

    if(!source) {
        errno = ENOTSUP;
        return -1;
    }
    return environment_map_normal_apply(normal_matrix, source, vertex);
}

int pvr_chunk_environment_map_binding_init(
        pvr_chunk_environment_map_binding_t *binding,
        const matrix_t *object_to_view,
        pvr_chunk_render_begin_strip_t begin_strip, void *begin_strip_data,
        pvr_chunk_render_prepare_vertex_t prepare_vertex,
        void *prepare_vertex_data) {
    pvr_chunk_environment_map_binding_t candidate;

    if(!binding || !object_to_view || !begin_strip) {
        errno = EINVAL;
        return -1;
    }

    memset(&candidate, 0, sizeof(candidate));
    if(pvr_normal_matrix_build(&candidate.normal_matrix, object_to_view) < 0)
        return -1;
    candidate.begin_strip = begin_strip;
    candidate.prepare_vertex = prepare_vertex;
    candidate.begin_strip_data = begin_strip_data;
    candidate.prepare_vertex_data = prepare_vertex_data;
    memcpy(binding, &candidate, sizeof(candidate));
    return 0;
}

int pvr_chunk_environment_map_binding_begin_strip(
        const pvr_chunk_render_state_t *state,
        const pvr_chunk_strip_view_t *strip, void *data) {
    pvr_chunk_environment_map_binding_t *binding = data;

    if(!state || !strip || !binding || !binding->begin_strip) {
        errno = EINVAL;
        return -1;
    }
    return binding->begin_strip(state, strip, binding->begin_strip_data);
}

int pvr_chunk_environment_map_binding_prepare_vertex(
        const pvr_chunk_render_state_t *state,
        const pvr_chunk_vertex_attributes_t *vertex_attributes,
        const pvr_chunk_strip_attributes_t *strip_attributes,
        pvr_vertex_t *vertex, void *data) {
    pvr_chunk_environment_map_binding_t *binding = data;

    if(!state || !vertex_attributes || !strip_attributes || !vertex ||
       !binding || !binding->begin_strip) {
        errno = EINVAL;
        return -1;
    }

    /* Supplying the adapter makes the generic emitter regard vertex policy as
       present. Refuse fields this adapter does not resolve unless a chained
       application callback is available to do so. */
    if(!binding->prepare_vertex &&
       vertex_requires_application_policy(state, vertex_attributes)) {
        errno = ENOTSUP;
        return -1;
    }

    if(state->strip_flags & PVR_CHUNK_STRIP_ENVIRONMENT) {
        if(environment_map_apply(&binding->normal_matrix, vertex_attributes,
                                 strip_attributes, vertex) < 0)
            return -1;
    }

    if(binding->prepare_vertex)
        return binding->prepare_vertex(state, vertex_attributes,
                                       strip_attributes, vertex,
                                       binding->prepare_vertex_data);
    return 0;
}

static int render_policy_lit(pvr_chunk_render_policy_t policy) {
    return policy == PVR_CHUNK_RENDER_POLICY_DIFFUSE ||
           policy == PVR_CHUNK_RENDER_POLICY_DIFFUSE_SPECULAR;
}

static void unpack_argb(uint32_t color, float components[4]) {
    components[0] = (float)((color >> 16) & UINT32_C(0xff)) / 255.0f;
    components[1] = (float)((color >> 8) & UINT32_C(0xff)) / 255.0f;
    components[2] = (float)(color & UINT32_C(0xff)) / 255.0f;
    components[3] = (float)(color >> 24) / 255.0f;
}

static int canonical_position_apply(
        const pvr_chunk_vertex_attributes_t *attributes,
        pvr_vertex_t *vertex, point_t *position) {
    float reciprocal_w;

    if(!isfinite(attributes->position.x) ||
       !isfinite(attributes->position.y) ||
       !isfinite(attributes->position.z) ||
       !isfinite(attributes->position.w) ||
       shz_fabsf(attributes->position.w) <= FLT_MIN) {
        errno = EDOM;
        return -1;
    }
    reciprocal_w = 1.0f / attributes->position.w;
    position->x = attributes->position.x * reciprocal_w;
    position->y = attributes->position.y * reciprocal_w;
    position->z = attributes->position.z * reciprocal_w;
    position->w = 1.0f;
    if(!isfinite(position->x) || !isfinite(position->y) ||
       !isfinite(position->z)) {
        errno = ERANGE;
        return -1;
    }
    vertex->x = position->x;
    vertex->y = position->y;
    vertex->z = position->z;
    return 0;
}

static int point_transform(const matrix_t *matrix, const point_t *source,
                           point_t *destination) {
    float x;
    float y;
    float z;
    float w;
    shz_mat4x4_t transform;
    shz_vec4_t transformed;

    /* FIPR keeps this callback independent of application XMTRX state. The
       binding stores the established matrix representation, so import through
       the alias-safe bridge before the optimized transform. */
    shz_kos_matrix_import(&transform, matrix);
    transformed = shz_mat4x4_transform_vec4(
        &transform, shz_vec4_init(source->x, source->y, source->z, 1.0f));
    x = transformed.x;
    y = transformed.y;
    z = transformed.z;
    w = transformed.w;
    if(!isfinite(x) || !isfinite(y) || !isfinite(z) || !isfinite(w) ||
       shz_fabsf(w) <= FLT_MIN) {
        errno = EDOM;
        return -1;
    }
    w = 1.0f / w;
    destination->x = x * w;
    destination->y = y * w;
    destination->z = z * w;
    destination->w = 1.0f;
    if(!isfinite(destination->x) || !isfinite(destination->y) ||
       !isfinite(destination->z)) {
        errno = ERANGE;
        return -1;
    }
    return 0;
}

static int intensity_apply(
        const pvr_chunk_vertex_attributes_t *attributes,
        pvr_vertex_t *vertex) {
    float color[4];

    if(attributes->present & PVR_CHUNK_VERTEX_ATTR_DIFFUSE_INTENSITY) {
        if(!isfinite(attributes->diffuse_intensity) ||
           attributes->diffuse_intensity < 0.0f ||
           attributes->diffuse_intensity > 1.0f) {
            errno = EDOM;
            return -1;
        }
        unpack_argb(vertex->argb, color);
        if(pvr_color_pack_argb(&vertex->argb, color[3],
                               color[0] * attributes->diffuse_intensity,
                               color[1] * attributes->diffuse_intensity,
                               color[2] * attributes->diffuse_intensity) < 0)
            return -1;
    }
    if(attributes->present & PVR_CHUNK_VERTEX_ATTR_SPECULAR_INTENSITY) {
        if(!isfinite(attributes->specular_intensity) ||
           attributes->specular_intensity < 0.0f ||
           attributes->specular_intensity > 1.0f) {
            errno = EDOM;
            return -1;
        }
        unpack_argb(vertex->oargb, color);
        if(pvr_color_pack_argb(&vertex->oargb, color[3],
                               color[0] * attributes->specular_intensity,
                               color[1] * attributes->specular_intensity,
                               color[2] * attributes->specular_intensity) < 0)
            return -1;
    }
    return 0;
}

static int lighting_context_admit(
        const pvr_lighting_extended_context_t *context) {
    pvr_lighting_extended_sample_t sample;
    pvr_lighting_extended_stream_t stream;
    pvr_lighting_output_t output;

    memset(&sample, 0, sizeof(sample));
    sample.normal.z = 1.0f;
    sample.diffuse[0] = sample.diffuse[1] = sample.diffuse[2] = 1.0f;
    sample.diffuse[3] = 1.0f;
    sample.specular[0] = sample.specular[1] = sample.specular[2] = 1.0f;
    sample.specular_intensity = 1.0f;
    stream.samples = &sample;
    stream.sample_count = 1;
    stream.stride = sizeof(sample);
    return pvr_lighting_apply_extended(&output, 1, &stream, context, NULL);
}

int pvr_chunk_render_policy_binding_init(
        pvr_chunk_render_policy_binding_t *binding,
        const pvr_chunk_render_policy_config_t *config) {
    pvr_chunk_render_policy_binding_t candidate;
    int lit;

    if(!binding || !config || !config->begin_strip ||
       config->policy < PVR_CHUNK_RENDER_POLICY_UNLIT ||
       config->policy > PVR_CHUNK_RENDER_POLICY_DIFFUSE_SPECULAR ||
       (config->features & ~PVR_CHUNK_RENDER_POLICY_FEATURES_ALL)) {
        errno = EINVAL;
        return -1;
    }
    lit = render_policy_lit(config->policy);
    if((lit && (!config->object_to_world || !config->lighting)) ||
       ((config->features & PVR_CHUNK_RENDER_POLICY_ENVIRONMENT_MAP) &&
        !config->object_to_view) ||
       ((config->features & PVR_CHUNK_RENDER_POLICY_DEPTH_CUE_ALPHA) &&
        !lit)) {
        errno = EINVAL;
        return -1;
    }

    memset(&candidate, 0, sizeof(candidate));
    candidate.policy = config->policy;
    candidate.features = config->features;
    candidate.begin_strip = config->begin_strip;
    candidate.prepare_vertex = config->prepare_vertex;
    candidate.begin_strip_data = config->begin_strip_data;
    candidate.prepare_vertex_data = config->prepare_vertex_data;

    if(config->features & PVR_CHUNK_RENDER_POLICY_ENVIRONMENT_MAP) {
        if(pvr_normal_matrix_build(&candidate.view_normal_matrix,
                                   config->object_to_view) < 0)
            return -1;
    }
    if(lit) {
        if(pvr_normal_matrix_build(&candidate.world_normal_matrix,
                                   config->object_to_world) < 0)
            return -1;
        memcpy(&candidate.object_to_world, config->object_to_world,
               sizeof(candidate.object_to_world));
        candidate.lighting = *config->lighting;
        /* The selected policy owns these two calculations. Ignore the source
           context flags so configuration has one unambiguous authority. */
        candidate.lighting.flags = 0;
        if(config->policy == PVR_CHUNK_RENDER_POLICY_DIFFUSE_SPECULAR)
            candidate.lighting.flags |= PVR_LIGHTING_EXTENDED_SPECULAR;
        if(config->features & PVR_CHUNK_RENDER_POLICY_DEPTH_CUE_ALPHA)
            candidate.lighting.flags |=
                PVR_LIGHTING_EXTENDED_DEPTH_CUE_ALPHA;
        if(lighting_context_admit(&candidate.lighting) < 0)
            return -1;
    }

    memcpy(binding, &candidate, sizeof(candidate));
    return 0;
}

int pvr_chunk_render_policy_binding_init_intensity(
        pvr_chunk_render_policy_binding_t *binding,
        const pvr_chunk_render_policy_config_t *config,
        const pvr_intensity_pass_t *pass) {
    if(!config || !render_policy_lit(config->policy) || !pass ||
       !pass->context.light_count || pass->context.light_count > 8) {
        errno = EINVAL;
        return -1;
    }
    pvr_lighting_extended_context_t context = pass->context;
    pvr_chunk_render_policy_config_t local = *config;
    context.lights = pass->lights;
    local.lighting = &context;
    if(pvr_chunk_render_policy_binding_init(binding, &local) < 0)
        return -1;
    binding->intensity = pass;
    return 0;
}

static int intensity_environment(const pvr_intensity_pass_t *pass,
                                 pvr_vertex_t *vertex) {
    if(pass) {
        vertex->u = 0.5f + (vertex->u - 0.5f) * pass->environment_u;
        vertex->v = 0.5f + (vertex->v - 0.5f) * pass->environment_v;
        if(!isfinite(vertex->u) || !isfinite(vertex->v)) {
            errno = ERANGE;
            return -1;
        }
    }
    return 0;
}

int pvr_chunk_render_policy_binding_begin_strip(
        const pvr_chunk_render_state_t *state,
        const pvr_chunk_strip_view_t *strip, void *data) {
    pvr_chunk_render_policy_binding_t *binding = data;

    if(!state || !strip || !binding || !binding->begin_strip) {
        errno = EINVAL;
        return -1;
    }
    return binding->begin_strip(state, strip, binding->begin_strip_data);
}

int pvr_chunk_render_policy_binding_begin_cached_strip(
        const pvr_chunk_cached_strip_t *cached, void *data) {
    pvr_chunk_render_policy_binding_t *binding = data;
    pvr_chunk_strip_view_t strip;

    if(!binding || !binding->begin_strip ||
       cached_strip_view_init(cached, &strip) < 0) {
        if(!binding || !binding->begin_strip)
            errno = EINVAL;
        return -1;
    }
    return binding->begin_strip(&cached->state, &strip,
                                binding->begin_strip_data);
}

static int lit_vertex_apply_common(
        const pvr_chunk_render_state_t *state,
        const vector_t *source_normal,
        pvr_vertex_t *vertex, const point_t *object_position,
        float diffuse_intensity,
        float specular_intensity,
        const pvr_chunk_render_policy_binding_t *binding) {
    pvr_lighting_extended_context_t context = binding->lighting;
    pvr_lighting_extended_sample_t sample;
    pvr_lighting_extended_stream_t stream;
    pvr_lighting_output_t output;
    pvr_normal_stream_t normal_stream;
    pvr_normal_result_t normal_result;
    float ambient[4];

    if(!source_normal) {
        errno = ENOTSUP;
        return -1;
    }

    memset(&sample, 0, sizeof(sample));
    normal_stream.normals = source_normal;
    normal_stream.normal_count = 1;
    normal_stream.stride = sizeof(*source_normal);
    if(pvr_normal_transform(&sample.normal, 1, &normal_stream,
                            &binding->world_normal_matrix,
                            &normal_result) < 0 ||
       point_transform(&binding->object_to_world, object_position,
                       &sample.position) < 0)
        return -1;

    /* The generic emitter has already applied strip, vertex, material, and
       fallback color precedence. The policy starts from that canonical color
       instead of reconstructing a second material hierarchy. */
    unpack_argb(vertex->argb, sample.diffuse);
    sample.diffuse[0] *= diffuse_intensity;
    sample.diffuse[1] *= diffuse_intensity;
    sample.diffuse[2] *= diffuse_intensity;
    unpack_argb(vertex->oargb, ambient);
    sample.specular[0] = ambient[0];
    sample.specular[1] = ambient[1];
    sample.specular[2] = ambient[2];
    sample.specular_intensity = specular_intensity;

    /* Ignore-light suppresses direct lights but remains distinct from the
       independently encoded ambient and specular controls. */
    if(state->strip_flags & PVR_CHUNK_STRIP_IGNORE_LIGHT) {
        context.lights = NULL;
        context.light_count = 0;
    }
    if(state->strip_flags & PVR_CHUNK_STRIP_IGNORE_AMBIENT) {
        context.ambient[0] = context.ambient[1] =
            context.ambient[2] = 0.0f;
    }
    else if(state->present & PVR_CHUNK_RENDER_AMBIENT) {
        unpack_argb(state->ambient_argb, ambient);
        context.ambient[0] *= ambient[0];
        context.ambient[1] *= ambient[1];
        context.ambient[2] *= ambient[2];
    }
    if(state->strip_flags & PVR_CHUNK_STRIP_IGNORE_SPECULAR)
        context.flags &= ~PVR_LIGHTING_EXTENDED_SPECULAR;
    if((context.flags & PVR_LIGHTING_EXTENDED_SPECULAR) &&
       (state->present & PVR_CHUNK_RENDER_SPECULAR_EXPONENT))
        context.specular_exponent = 1.0f + state->specular_exponent;

    stream.samples = &sample;
    stream.sample_count = 1;
    stream.stride = sizeof(sample);
    if(pvr_lighting_apply_extended_admitted(
           &output, 1, &stream, &context, NULL,
           binding->intensity ? binding->intensity->controls : NULL) < 0)
        return -1;
    vertex->argb = output.argb;
    vertex->oargb = output.oargb;
    return 0;
}

static int lit_vertex_apply(
        const pvr_chunk_render_state_t *state,
        const pvr_chunk_vertex_attributes_t *vertex_attributes,
        const pvr_chunk_strip_attributes_t *strip_attributes,
        pvr_vertex_t *vertex, const point_t *object_position,
        const pvr_chunk_render_policy_binding_t *binding) {
    const vector_t *source_normal = vertex_normal_select(vertex_attributes,
                                                          strip_attributes);
    float diffuse_intensity;
    float specular_intensity;

    if(!source_normal) {
        errno = ENOTSUP;
        return -1;
    }
    diffuse_intensity =
        vertex_attributes->present &
        PVR_CHUNK_VERTEX_ATTR_DIFFUSE_INTENSITY ?
        vertex_attributes->diffuse_intensity : 1.0f;
    specular_intensity =
        vertex_attributes->present &
        PVR_CHUNK_VERTEX_ATTR_SPECULAR_INTENSITY ?
        vertex_attributes->specular_intensity : 1.0f;
    if(!isfinite(diffuse_intensity) || diffuse_intensity < 0.0f ||
       diffuse_intensity > 1.0f || !isfinite(specular_intensity) ||
       specular_intensity < 0.0f ||
       specular_intensity > 1.0f) {
        errno = EDOM;
        return -1;
    }
    return lit_vertex_apply_common(state, source_normal, vertex,
                                   object_position, diffuse_intensity,
                                   specular_intensity, binding);
}

int pvr_chunk_render_policy_binding_prepare_vertex(
        const pvr_chunk_render_state_t *state,
        const pvr_chunk_vertex_attributes_t *vertex_attributes,
        const pvr_chunk_strip_attributes_t *strip_attributes,
        pvr_vertex_t *vertex, void *data) {
    pvr_chunk_render_policy_binding_t *binding = data;
    point_t object_position;

    if(!state || !vertex_attributes || !strip_attributes || !vertex ||
       !binding || !binding->begin_strip ||
       binding->policy < PVR_CHUNK_RENDER_POLICY_UNLIT ||
       binding->policy > PVR_CHUNK_RENDER_POLICY_DIFFUSE_SPECULAR ||
       (binding->features & ~PVR_CHUNK_RENDER_POLICY_FEATURES_ALL)) {
        errno = EINVAL;
        return -1;
    }
    if(canonical_position_apply(vertex_attributes, vertex,
                                &object_position) < 0)
        return -1;

    if(state->strip_flags & PVR_CHUNK_STRIP_ENVIRONMENT) {
        if(binding->features & PVR_CHUNK_RENDER_POLICY_ENVIRONMENT_MAP) {
            if(environment_map_apply(&binding->view_normal_matrix,
                                     vertex_attributes, strip_attributes,
                                     vertex) < 0 ||
               intensity_environment(binding->intensity, vertex) < 0)
                return -1;
        }
        else if(!binding->prepare_vertex) {
            errno = ENOTSUP;
            return -1;
        }
    }

    if(render_policy_lit(binding->policy) &&
       !(state->strip_flags & PVR_CHUNK_STRIP_UNLIT)) {
        if(lit_vertex_apply(state, vertex_attributes, strip_attributes,
                            vertex, &object_position, binding) < 0)
            return -1;
    }
    else if(intensity_apply(vertex_attributes, vertex) < 0) {
        return -1;
    }

    /* Authored unlit overrides even a lit scene policy. Do not reinterpret
       IGNORE_LIGHT: that older flag still permits ambient illumination. */
    if(state->strip_flags & PVR_CHUNK_STRIP_UNLIT)
        vertex->oargb = 0;

    if((state->present & PVR_CHUNK_RENDER_BUMP_BASIS) &&
       !binding->prepare_vertex) {
        errno = ENOTSUP;
        return -1;
    }
    if(binding->prepare_vertex)
        return binding->prepare_vertex(state, vertex_attributes,
                                       strip_attributes, vertex,
                                       binding->prepare_vertex_data);
    return 0;
}

int pvr_chunk_render_policy_binding_prepare_cached_vertex(
        const pvr_chunk_render_state_t *state, uint16_t source_index,
        const pvr_deform_vertex_t *deformation, pvr_vertex_t *vertex,
        void *data) {
    pvr_chunk_render_policy_binding_t *binding = data;

    (void)source_index;
    if(!state || !deformation || !vertex || !binding ||
       !binding->begin_strip ||
       binding->policy < PVR_CHUNK_RENDER_POLICY_UNLIT ||
       binding->policy > PVR_CHUNK_RENDER_POLICY_DIFFUSE_SPECULAR ||
       (binding->features & ~PVR_CHUNK_RENDER_POLICY_FEATURES_ALL)) {
        errno = EINVAL;
        return -1;
    }
    if(!isfinite(deformation->position.x) ||
       !isfinite(deformation->position.y) ||
       !isfinite(deformation->position.z) ||
       deformation->position.w != 1.0f ||
       !isfinite(deformation->normal.x) ||
       !isfinite(deformation->normal.y) ||
       !isfinite(deformation->normal.z) ||
       deformation->normal.w != 0.0f) {
        errno = EILSEQ;
        return -1;
    }
    if(binding->prepare_vertex ||
       (state->present & PVR_CHUNK_RENDER_BUMP_BASIS)) {
        errno = ENOTSUP;
        return -1;
    }

    vertex->x = deformation->position.x;
    vertex->y = deformation->position.y;
    vertex->z = deformation->position.z;
    if(state->strip_flags & PVR_CHUNK_STRIP_ENVIRONMENT) {
        if(!(binding->features & PVR_CHUNK_RENDER_POLICY_ENVIRONMENT_MAP)) {
            errno = ENOTSUP;
            return -1;
        }
        if(environment_map_normal_apply(&binding->view_normal_matrix,
                                        &deformation->normal, vertex) < 0 ||
           intensity_environment(binding->intensity, vertex) < 0)
            return -1;
    }

    if(render_policy_lit(binding->policy) &&
       !(state->strip_flags & PVR_CHUNK_STRIP_UNLIT))
        return lit_vertex_apply_common(state, &deformation->normal, vertex,
                                       &deformation->position, 1.0f, 1.0f,
                                       binding);
    if(state->strip_flags & PVR_CHUNK_STRIP_UNLIT)
        vertex->oargb = 0;
    return 0;
}

int pvr_chunk_residency_binding_init(
        pvr_chunk_residency_binding_t *binding,
        pvr_txr_residency_t *residency,
        pvr_chunk_texture_binding_t *textures,
        pvr_txr_residency_handle_t *handles, size_t capacity,
        pvr_chunk_residency_palette_resolver_t palette_resolver,
        void *palette_data, const pvr_poly_cxt_t *base_context,
        pvr_geometry_sink_kind_t destination) {
    pvr_chunk_residency_binding_t candidate;
    pvr_txr_residency_status_t status;
    pvr_material_t material;
    uintptr_t binding_start = (uintptr_t)binding;
    uintptr_t residency_start = (uintptr_t)residency;
    uintptr_t context_start = (uintptr_t)base_context;
    uintptr_t texture_start;
    uintptr_t handle_start;
    size_t texture_bytes;
    size_t handle_bytes;

    if(!binding || !residency || !base_context
       || (destination != PVR_GEOMETRY_SINK_CURRENT_LIST
           && destination != PVR_GEOMETRY_SINK_BUFFERED_LIST)) {
        errno = EINVAL;
        return -1;
    }
    if(checked_range(textures, capacity, sizeof(*textures), &texture_start,
                     &texture_bytes) < 0
       || checked_range(handles, capacity, sizeof(*handles), &handle_start,
                        &handle_bytes) < 0)
        return -1;
    if(ranges_overlap(binding_start, sizeof(*binding), texture_start,
                      texture_bytes)
       || ranges_overlap(binding_start, sizeof(*binding), residency_start,
                         sizeof(*residency))
       || ranges_overlap(binding_start, sizeof(*binding), context_start,
                         sizeof(*base_context))
       || ranges_overlap(residency_start, sizeof(*residency), context_start,
                         sizeof(*base_context))
       || ranges_overlap(binding_start, sizeof(*binding), handle_start,
                         handle_bytes)
       || ranges_overlap(residency_start, sizeof(*residency), texture_start,
                         texture_bytes)
       || ranges_overlap(residency_start, sizeof(*residency), handle_start,
                         handle_bytes)
       || ranges_overlap(context_start, sizeof(*base_context), texture_start,
                         texture_bytes)
       || ranges_overlap(context_start, sizeof(*base_context), handle_start,
                         handle_bytes)
       || ranges_overlap(texture_start, texture_bytes, handle_start,
                         handle_bytes)) {
        errno = EINVAL;
        return -1;
    }
    if(pvr_txr_residency_get_status(residency, &status) < 0)
        return -1;
    if(base_context->fmt.modifier) {
        if(pvr_material_compile_two_volume(&material, base_context, 0) < 0)
            return -1;
    }
    else if(pvr_material_compile_polygon(&material, base_context, 0) < 0) {
        return -1;
    }

    memset(textures, 0, texture_bytes);
    memset(handles, 0, handle_bytes);
    memset(&candidate, 0, sizeof(candidate));
    candidate.residency = residency;
    candidate.textures = textures;
    candidate.handles = handles;
    candidate.capacity = capacity;
    candidate.context = *base_context;
    candidate.destination = destination;
    candidate.palette_resolver = palette_resolver;
    candidate.palette_data = palette_data;
    *binding = candidate;
    return 0;
}

int pvr_chunk_residency_binding_prepare_model(
        pvr_chunk_residency_binding_t *binding,
        const pvr_chunk_model_view_t *view) {
    pvr_chunk_iterator_t iterator;
    pvr_chunk_record_t record;
    int rv;

    if(!view || !residency_binding_entries_valid(binding)) {
        if(!view)
            errno = EINVAL;
        return -1;
    }
    if(pvr_chunk_polygon_iterator_init(&iterator,
                                       view->model.polygon_words,
                                       view->model.polygon_word_count) < 0)
        return -1;

    while((rv = pvr_chunk_iterator_next(&iterator, &record)) > 0) {
        uint16_t identifier;

        if(record.record_class != PVR_CHUNK_RECORD_TEXTURE)
            continue;
        if(record.payload_word_count != 1u || !record.payload) {
            errno = EILSEQ;
            return -1;
        }
        identifier = *(const uint16_t *)record.payload
                   & PVR_CHUNK_TEXTURE_IDENTIFIER_MAX;
        if(residency_binding_acquire(binding, identifier) < 0)
            return -1;
    }
    return rv < 0 ? -1 : 0;
}

int pvr_chunk_residency_binding_prepare_identifier(
        pvr_chunk_residency_binding_t *binding, uint16_t identifier) {
    if(identifier > PVR_CHUNK_TEXTURE_IDENTIFIER_MAX) {
        errno = ERANGE;
        return -1;
    }
    if(!residency_binding_entries_valid(binding))
        return -1;
    return residency_binding_acquire(binding, identifier);
}

int pvr_chunk_residency_binding_filter_strip(
        const pvr_chunk_render_state_t *state,
        const pvr_chunk_strip_view_t *strip, void *data) {
    const pvr_chunk_residency_binding_t *binding = data;

    if(!residency_binding_layout_valid(binding))
        return -1;
    return context_list_filter(&binding->context, state, strip);
}

int pvr_chunk_residency_binding_filter_cached_strip(
        const pvr_chunk_cached_strip_t *strip, void *data) {
    const pvr_chunk_residency_binding_t *binding = data;

    if(!residency_binding_layout_valid(binding))
        return -1;
    if(!strip || strip->source_flags != strip->state.strip_flags) {
        errno = EINVAL;
        return -1;
    }
    return context_list_matches(&binding->context, &strip->state);
}

int pvr_chunk_residency_binding_begin_strip(
        const pvr_chunk_render_state_t *state,
        const pvr_chunk_strip_view_t *strip, void *data) {
    pvr_chunk_residency_binding_t *binding = data;
    pvr_chunk_texture_table_view_t view;
    pvr_material_t material;

    /* Preparation admitted the sorted pin set. Keep the per-strip path
       proportional to the referenced texture lookup rather than rescanning
       every resident entry for every strip. */
    if(!residency_binding_layout_valid(binding))
        return -1;
    {
        int selected = context_list_filter(
            &binding->context, state, strip);

        if(selected <= 0) {
            if(!selected)
                errno = EPROTOTYPE;
            return -1;
        }
    }
    if(state && (state->present & PVR_CHUNK_RENDER_TEXTURE)
       && !residency_binding_identifier_valid(binding,
                                               state->texture.identifier))
        return -1;
    if(state && (state->secondary_present & PVR_CHUNK_RENDER_TEXTURE)
       && !residency_binding_identifier_valid(
              binding, state->secondary_texture.identifier))
        return -1;
    view.table.bindings = binding->textures;
    view.table.binding_count = binding->count;
    if(pvr_chunk_material_resolve(&material, &binding->context, &view,
                                  state, strip) < 0)
        return -1;
    if(binding->destination == PVR_GEOMETRY_SINK_CURRENT_LIST)
        return pvr_material_submit(&material);
    if(binding->destination == PVR_GEOMETRY_SINK_BUFFERED_LIST)
        return pvr_material_submit_list(&material,
                                        binding->context.list_type);

    errno = EINVAL;
    return -1;
}

int pvr_chunk_residency_binding_begin_cached_strip(
        const pvr_chunk_cached_strip_t *cached, void *data) {
    pvr_chunk_strip_view_t strip;

    if(cached_strip_view_init(cached, &strip) < 0)
        return -1;
    return pvr_chunk_residency_binding_begin_strip(&cached->state, &strip,
                                                   data);
}

int pvr_chunk_residency_binding_release(
        pvr_chunk_residency_binding_t *binding) {
    size_t retained = 0;
    size_t i;
    int saved_errno = 0;

    if(!residency_binding_structural_valid(binding))
        return -1;
    for(i = 0; i < binding->count; ++i) {
        if(pvr_txr_residency_unpin(binding->residency,
                                   binding->handles[i]) < 0) {
            if(!saved_errno)
                saved_errno = errno;
            if(retained != i) {
                binding->textures[retained] = binding->textures[i];
                binding->handles[retained] = binding->handles[i];
            }
            ++retained;
        }
    }
    memset(&binding->textures[retained], 0,
           (binding->capacity - retained) * sizeof(*binding->textures));
    memset(&binding->handles[retained], 0,
           (binding->capacity - retained) * sizeof(*binding->handles));
    binding->count = retained;
    if(saved_errno) {
        errno = saved_errno;
        return -1;
    }
    return 0;
}
