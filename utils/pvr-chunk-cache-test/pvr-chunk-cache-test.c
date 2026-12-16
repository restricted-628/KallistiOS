/* KallistiOS ##version##

   Host-side compact-model draw-cache tests.
   Copyright (C) 2026 Joseph Black
*/

#include <dc/pvr_chunk_cache.h>
#include <dc/pvr_chunk_cache_asset.h>
#include <dc/pvr_chunk_toon.h>
#include <dc/pvr_chunk_wire.h>
#include "wire-draw-fixtures.h"
#include <dc/pvr_chunk_uv.h>

#include <assert.h>
#include <errno.h>
#include <math.h>
#include <stdalign.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "toon-draw-fixtures.h"
#include "two-volume-toon-fixtures.h"

#define VERTEX_HEADER(type, size) ((uint32_t)(type) | \
                                   ((uint32_t)(size) << 16))
#define POLYGON_HEADER(type, flags) \
    ((uint16_t)(type) | ((uint16_t)(flags) << 8))

static const uint32_t vertices[] = {
    VERTEX_HEADER(PVR_CHUNK_VERTEX_XYZ_NORMAL, 19),
    UINT32_C(0x00030000),
    UINT32_C(0x00000000), UINT32_C(0x00000000),
    UINT32_C(0x00000000), UINT32_C(0x00000000),
    UINT32_C(0x00000000), UINT32_C(0x3f800000),
    UINT32_C(0x3f800000), UINT32_C(0x00000000),
    UINT32_C(0x00000000), UINT32_C(0x00000000),
    UINT32_C(0x00000000), UINT32_C(0x3f800000),
    UINT32_C(0x40000000), UINT32_C(0x00000000),
    UINT32_C(0x00000000), UINT32_C(0x00000000),
    UINT32_C(0x00000000), UINT32_C(0x3f800000),
    UINT32_C(0x000000ff)
};

static const uint32_t modifier_vertices[] = {
    VERTEX_HEADER(PVR_CHUNK_VERTEX_XYZ_NORMAL, 25),
    UINT32_C(0x00040000),
    UINT32_C(0), UINT32_C(0), UINT32_C(0),
    UINT32_C(0), UINT32_C(0), UINT32_C(0x3f800000),
    UINT32_C(0x3f800000), UINT32_C(0), UINT32_C(0),
    UINT32_C(0), UINT32_C(0), UINT32_C(0x3f800000),
    UINT32_C(0), UINT32_C(0x3f800000), UINT32_C(0),
    UINT32_C(0), UINT32_C(0), UINT32_C(0x3f800000),
    UINT32_C(0x3f800000), UINT32_C(0x3f800000), UINT32_C(0),
    UINT32_C(0), UINT32_C(0), UINT32_C(0x3f800000),
    UINT32_C(0x000000ff)
};

static const uint16_t polygons[] = {
    PVR_CHUNK_MATERIAL_DIFFUSE, UINT16_C(2),
    UINT16_C(0x3344), UINT16_C(0xff22),
    PVR_CHUNK_STRIP_INDEX, UINT16_C(5), UINT16_C(1),
    UINT16_C(3), UINT16_C(0), UINT16_C(1), UINT16_C(2),
    UINT16_C(0x00ff)
};

static const uint16_t reference_normal_polygons[] = {
    PVR_CHUNK_STRIP_NORMAL, UINT16_C(14), UINT16_C(1), UINT16_C(3),
    UINT16_C(0), UINT16_C(0x7fff), UINT16_C(0), UINT16_C(0),
    UINT16_C(1), UINT16_C(0), UINT16_C(0x7fff), UINT16_C(0),
    UINT16_C(2), UINT16_C(0), UINT16_C(0), UINT16_C(0x8000),
    UINT16_C(0x00ff)
};

static const uint16_t float_uv_polygons[] = {
    PVR_CHUNK_STRIP_UV_FLOAT, UINT16_C(17), UINT16_C(1), UINT16_C(3),
    UINT16_C(0), UINT16_C(0x4000), UINT16_C(0x4348),
    UINT16_C(0x0000), UINT16_C(0xc28d),
    UINT16_C(1), UINT16_C(0x0000), UINT16_C(0x3fc0),
    UINT16_C(0x0000), UINT16_C(0xc010),
    UINT16_C(2), UINT16_C(0x0000), UINT16_C(0x0000),
    UINT16_C(0x0000), UINT16_C(0x3f80),
    UINT16_C(0x00ff)
};

static const uint16_t float_two_volume_polygons[] = {
    PVR_CHUNK_STRIP_UV_FLOAT_TWO_VOLUME, UINT16_C(29), UINT16_C(1),
    UINT16_C(3),
    UINT16_C(0), UINT16_C(0x4000), UINT16_C(0x4348),
    UINT16_C(0x0000), UINT16_C(0xc28d),
    UINT16_C(0x0000), UINT16_C(0x3fc0),
    UINT16_C(0x0000), UINT16_C(0xc010),
    UINT16_C(1), 0, 0, 0, 0, 0, 0, 0, 0,
    UINT16_C(2), 0, 0, 0, 0, 0, 0, 0, 0,
    UINT16_C(0x00ff)
};

static const uint16_t wire_quad_polygons[] = {
    PVR_CHUNK_MATERIAL_DIFFUSE, UINT16_C(2),
    UINT16_C(0x3344), UINT16_C(0xff22),
    PVR_CHUNK_STRIP_INDEX, UINT16_C(6), UINT16_C(1),
    UINT16_C(4), UINT16_C(0), UINT16_C(1), UINT16_C(2), UINT16_C(3),
    UINT16_C(0x00ff)
};

static const uint16_t unsupported_polygons[] = {
    PVR_CHUNK_STRIP_TWO_VOLUME, UINT16_C(5), UINT16_C(1),
    UINT16_C(3), UINT16_C(0), UINT16_C(1), UINT16_C(2),
    UINT16_C(0x00ff)
};

static const uint16_t two_volume_textured_polygons[] = {
    POLYGON_HEADER(PVR_CHUNK_TEXTURE, 0x94), UINT16_C(0xa123),
    POLYGON_HEADER(PVR_CHUNK_TEXTURE_TWO_VOLUME, 0x41), UINT16_C(0x4567),
    POLYGON_HEADER(PVR_CHUNK_MATERIAL_DIFFUSE_SPECULAR, 0x25), UINT16_C(4),
    UINT16_C(0x6699), UINT16_C(0xff33),
    UINT16_C(0x0203), UINT16_C(0x0801),
    POLYGON_HEADER(PVR_CHUNK_MATERIAL_DIFFUSE_SPECULAR_TWO_VOLUME, 0x25),
    UINT16_C(4), UINT16_C(0xbbcc), UINT16_C(0xffaa),
    UINT16_C(0x0506), UINT16_C(0x0404),
    POLYGON_HEADER(PVR_CHUNK_STRIP_UV8_FIXED_TWO_VOLUME,
                   PVR_CHUNK_STRIP_USE_ALPHA),
    UINT16_C(17), UINT16_C(1), UINT16_C(0x8003),
    UINT16_C(0), UINT16_C(0), UINT16_C(0), UINT16_C(256), UINT16_C(256),
    UINT16_C(1), UINT16_C(128), UINT16_C(0), UINT16_C(64), UINT16_C(128),
    UINT16_C(2), UINT16_C(256), UINT16_C(128), UINT16_C(0), UINT16_C(64),
    UINT16_C(0x00ff)
};

static const uint16_t two_volume_color_polygons[] = {
    POLYGON_HEADER(PVR_CHUNK_MATERIAL_DIFFUSE, 0x25), UINT16_C(2),
    UINT16_C(0x2233), UINT16_C(0xff11),
    POLYGON_HEADER(PVR_CHUNK_MATERIAL_DIFFUSE_TWO_VOLUME, 0x25),
    UINT16_C(2), UINT16_C(0x5566), UINT16_C(0xff44),
    PVR_CHUNK_STRIP_TWO_VOLUME, UINT16_C(5), UINT16_C(1), UINT16_C(3),
    UINT16_C(0), UINT16_C(1), UINT16_C(2), UINT16_C(0x00ff)
};

static const uint16_t modifier_polygons[] = {
    PVR_CHUNK_VOLUME_TRIANGLES, UINT16_C(9), UINT16_C(0x4002),
    UINT16_C(0), UINT16_C(1), UINT16_C(2), UINT16_C(0x00aa),
    UINT16_C(0), UINT16_C(2), UINT16_C(1), UINT16_C(0x00bb),
    PVR_CHUNK_VOLUME_QUADS, UINT16_C(5), UINT16_C(1),
    UINT16_C(0), UINT16_C(1), UINT16_C(2), UINT16_C(3),
    PVR_CHUNK_VOLUME_STRIPS, UINT16_C(8), UINT16_C(0x4001),
    UINT16_C(4), UINT16_C(0), UINT16_C(1), UINT16_C(2),
    UINT16_C(0x00cc), UINT16_C(3), UINT16_C(0x00dd),
    UINT16_C(0x00ff)
};

typedef struct callback_state {
    size_t begins;
    size_t filters;
    size_t resolves;
    size_t prepares;
    size_t modifier_calls;
    uint16_t modifier_user_words[8];
    uint16_t fail_index;
    int filter_result;
} callback_state_t;

#ifndef __DREAMCAST__
static uint32_t submitted_modifier_modes[8];
static size_t submitted_modifier_count;

void pvr_mod_compile(pvr_mod_hdr_t *dst, pvr_list_t list, uint32_t mode,
                     uint32_t cull) {
    memset(dst, 0, sizeof(*dst));
    dst->cmd = (uint32_t)list;
    dst->mode1 = mode | (cull << 8);
}

int pvr_prim(const void *data, size_t size) {
    if(size == sizeof(pvr_mod_hdr_t) + sizeof(pvr_modifier_vol_t) &&
       submitted_modifier_count < 8u) {
        const pvr_mod_hdr_t *header = data;

        submitted_modifier_modes[submitted_modifier_count++] =
            header->mode1 & 255u;
    }
    return 0;
}

int pvr_list_prim(pvr_list_t list, const void *data, size_t size) {
    (void)list;
    return pvr_prim(data, size);
}
#endif

static void identity(matrix_t *matrix) {
    const matrix_t value = {
        { 1.0f, 0.0f, 0.0f, 0.0f },
        { 0.0f, 1.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 1.0f, 0.0f },
        { 0.0f, 0.0f, 0.0f, 1.0f }
    };

    memcpy(matrix, &value, sizeof(value));
}

static int begin_strip(const pvr_chunk_cached_strip_t *strip, void *data) {
    callback_state_t *state = data;

    assert(strip->vertex_count == 3);
    assert(strip->state.diffuse_argb == UINT32_C(0xff223344));
    ++state->begins;
    return 0;
}

static int filter_strip(const pvr_chunk_cached_strip_t *strip, void *data) {
    callback_state_t *state = data;

    assert(strip->minimum.x == 0.0f && strip->maximum.x == 2.0f);
    ++state->filters;
    if(state->filter_result < 0)
        errno = ECANCELED;
    return state->filter_result;
}

static int resolve_vertex(uint16_t source_index,
                          pvr_deform_vertex_t *vertex, void *data) {
    callback_state_t *state = data;

    ++state->resolves;
    if(source_index == state->fail_index) {
        errno = ECANCELED;
        return -1;
    }
    vertex->position.x += 10.0f;
    return 0;
}

static int resolve_toon_vertex(uint16_t source_index,
                               pvr_deform_vertex_t *vertex, void *data) {
    callback_state_t *state = data;

    ++state->resolves;
    vertex->normal.x = 0.0f;
    vertex->normal.y = 0.0f;
    vertex->normal.z = source_index ? 1.0f : -1.0f;
    vertex->normal.w = 0.0f;
    return 0;
}

static int resolve_wire_vertex(uint16_t source_index,
                               pvr_deform_vertex_t *vertex, void *data) {
    callback_state_t *state = data;

    ++state->resolves;
    if(!source_index)
        vertex->position.x = -2.0f;
    return 0;
}

static int resolve_outline_vertex(uint16_t source_index,
                                  pvr_deform_vertex_t *vertex, void *data) {
    callback_state_t *state = data;

    (void)source_index;
    ++state->resolves;
    vertex->normal.x = 0.0f;
    vertex->normal.y = 2.0f;
    vertex->normal.z = 0.0f;
    vertex->normal.w = 0.0f;
    return 0;
}

static int prepare_vertex(const pvr_chunk_render_state_t *state,
                          uint16_t source_index,
                          const pvr_deform_vertex_t *deformation,
                          pvr_vertex_t *vertex, void *data) {
    callback_state_t *callback = data;

    assert(state->diffuse_argb == UINT32_C(0xff223344));
    assert(deformation->normal.z == 1.0f);
    vertex->argb = UINT32_C(0xff000000) | source_index;
    ++callback->prepares;
    return 0;
}

static int resolve_invalid(uint16_t index, pvr_deform_vertex_t *vertex,
                           void *data) {
    (void)index;
    (void)data;
    vertex->normal.x = NAN;
    return 0;
}

static int prepare_invalid(const pvr_chunk_render_state_t *state,
                           uint16_t index,
                           const pvr_deform_vertex_t *deformation,
                           pvr_vertex_t *vertex, void *data) {
    (void)state;
    (void)index;
    (void)deformation;
    (void)data;
    vertex->x = NAN;
    return 0;
}

static void test_admitted_draw(const pvr_chunk_model_cache_t *cache) {
    pvr_chunk_cache_draw_t draw, unchanged;
    pvr_chunk_model_cache_t malformed = *cache;
    alignas(32) pvr_vertex_t checked[3], admitted[3], workspace[3];
    alignas(32) matrix_t matrix;
    pvr_geometry_sink_t sink;
    pvr_chunk_cache_result_t result, expected;
    callback_state_t callbacks, expected_callbacks;

    memset(&draw, 0x5a, sizeof(draw));
    memcpy(&unchanged, &draw, sizeof(draw));
    malformed.maximum_strip_vertices++;
    assert(pvr_chunk_model_cache_draw_prepare(&malformed, &draw) == -1);
    assert(!memcmp(&draw, &unchanged, sizeof(draw)));
    assert(pvr_chunk_model_cache_draw_prepare(cache, NULL) == -1);
    assert(pvr_chunk_model_cache_draw_prepare(
        cache, (pvr_chunk_cache_draw_t *)(void *)cache->storage) == -1);
    assert(pvr_chunk_model_cache_draw_prepare(cache, &draw) == 0);

    identity(&matrix);
    matrix[0][0] = 2.0f;
    matrix[3][0] = 3.0f;
    matrix[0][3] = 0.25f;
    const pvr_screen_uv_t map = {2, -1, 1, 0};
    for(unsigned mask = 0; mask < 8; ++mask) {
        pvr_chunk_cache_begin_strip_t begin = mask & 1 ? begin_strip : NULL;
        pvr_chunk_cache_resolve_vertex_t resolve = mask & 2 ? resolve_vertex : NULL;
        pvr_chunk_cache_prepare_vertex_t prepare = mask & 4 ? prepare_vertex : NULL;
        memset(&expected_callbacks, 0, sizeof(expected_callbacks));
        expected_callbacks.fail_index = UINT16_MAX;
        callbacks = expected_callbacks;
        assert(pvr_geometry_sink_init_memory(&sink, checked, 3) == 0);
        sink.screen_uv = mask == 7 ? &map : NULL;
        assert(pvr_chunk_model_cache_emit(cache, &matrix, &sink, workspace, 3,
            begin, resolve, prepare, &expected_callbacks, &expected) == 0);
        assert(pvr_geometry_sink_init_memory(&sink, admitted, 3) == 0);
        sink.screen_uv = mask == 7 ? &map : NULL;
        assert(pvr_chunk_model_cache_draw_emit(&draw, &matrix, &sink, workspace, 3,
            NULL, begin, resolve, prepare, &callbacks, &result) == 0);
        if(mask == 7) {
            assert(checked[0].u == checked[0].x * 2 + 1);
            assert(checked[0].v == -checked[0].y);
        }
        assert(!memcmp(checked, admitted, sizeof(checked)));
        assert(!memcmp(&expected, &result, sizeof(result)));
        assert(!memcmp(&expected_callbacks, &callbacks, sizeof(callbacks)));
    }
    for(int decision = -1; decision <= 0; ++decision) {
        memset(&callbacks, 0, sizeof(callbacks));
        callbacks.filter_result = decision;
        callbacks.fail_index = UINT16_MAX;
        assert(pvr_geometry_sink_init_memory(&sink, admitted, 3) == 0);
        assert(pvr_chunk_model_cache_draw_emit(&draw, &matrix, &sink, workspace, 3,
            filter_strip, begin_strip, resolve_vertex, prepare_vertex,
            &callbacks, &result) == decision);
        assert(!sink.emitted_vertices && !callbacks.begins &&
               !callbacks.resolves && !callbacks.prepares);
        assert(result.skipped_strips == (decision == 0 ? 1u : 0u));
    }
    /* Rejected dynamic data never reaches the sink or begin callback. */
    for(unsigned failure = 0; failure < 6; ++failure) {
        memset(admitted, 0x5a, sizeof(admitted));
        memcpy(checked, admitted, sizeof(checked));
        memset(&callbacks, 0, sizeof(callbacks));
        callbacks.fail_index = 1;
        identity(&matrix);
        if(failure == 2)
            matrix[3][3] = 0; /* Invalid homogeneous W. */
        if(failure == 3)
            matrix[0][0] = NAN;
        assert(pvr_geometry_sink_init_memory(&sink, admitted, 3) == 0);
        errno = 0;
        assert(pvr_chunk_model_cache_draw_emit(&draw, &matrix, &sink,
            workspace, failure == 4 ? 2 : 3, NULL, begin_strip,
            failure == 0 ? resolve_invalid : failure == 5 ? resolve_vertex : NULL,
            failure == 1 ? prepare_invalid : NULL, &callbacks, &result) == -1);
        assert(errno == (failure == 4 ? ENOSPC : failure == 5 ? ECANCELED : EDOM));
        assert(!sink.emitted_vertices && !result.emitted_vertices && !callbacks.begins);
        assert(!memcmp(checked, admitted, sizeof(checked)));
    }
    identity(&matrix);
    assert(pvr_geometry_sink_init_memory(&sink, workspace, 3) == 0);
    assert(pvr_chunk_model_cache_draw_emit(&draw, &matrix, &sink, workspace, 3,
        NULL, NULL, NULL, NULL, NULL, &result) == -1 && errno == EINVAL);
    assert(pvr_chunk_model_cache_draw_emit(NULL, &matrix, &sink, workspace, 3,
        NULL, NULL, NULL, NULL, NULL, &result) == -1 && errno == EINVAL);

    /* Corrupt only a private copy, before admission, to check the one-time
       numerical scan. Never mutate a live admitted cache. */
    {
        alignas(32) unsigned char storage[2048];
        pvr_chunk_model_cache_t bad = *cache;
        assert(cache->storage_bytes <= sizeof(storage));
        memcpy(storage, cache->storage, cache->storage_bytes);
        bad.storage = storage;
#define REBASE(member, type) bad.member = (const type *)(const void *)(storage + \
            ((const unsigned char *)cache->member - (const unsigned char *)cache->storage))
        REBASE(strips, pvr_chunk_cached_strip_t);
        REBASE(vertices, pvr_vertex_t);
        REBASE(deform_vertices, pvr_deform_vertex_t);
        REBASE(source_indices, uint16_t);
#undef REBASE
        pvr_deform_vertex_t *deformation = (pvr_deform_vertex_t *)(void *)bad.deform_vertices;
        deformation[1].normal.x = NAN;
        unchanged = draw;
        assert(pvr_chunk_model_cache_draw_prepare(&bad, &draw) == -1 && errno == EDOM);
        assert(!memcmp(&draw, &unchanged, sizeof(draw)));
    }
}

static int prepare_outline_vertex(
        const pvr_chunk_render_state_t *state, uint16_t source_index,
        const pvr_deform_vertex_t *deformation,
        pvr_vertex_t *vertex, void *data) {
    callback_state_t *callback = data;

    assert(state->diffuse_argb == UINT32_C(0xff223344));
    assert(deformation->normal.y == 2.0f);
    vertex->argb = UINT32_C(0xff800000) | source_index;
    vertex->oargb = UINT32_C(0xff008000) | source_index;
    ++callback->prepares;
    return 0;
}

static int begin_two_volume(const pvr_chunk_cached_strip_t *strip,
                            void *data) {
    callback_state_t *state = data;

    assert(strip->vertex_count == 3);
    assert(strip->state.secondary_present & PVR_CHUNK_RENDER_DIFFUSE);
    ++state->begins;
    return 0;
}

static int build_two_volume_vertex(
    const pvr_chunk_render_state_t *state,
    const pvr_chunk_vertex_attributes_t *vertex_attributes,
    const pvr_chunk_strip_attributes_t *strip_attributes,
    pvr_geometry_vertex_format_t format,
    pvr_chunk_two_volume_vertex_t *vertex, void *data) {
    callback_state_t *callback = data;

    assert(state && strip_attributes->index == vertex_attributes->index);
    assert(format == PVR_GEOMETRY_VERTEX_TWO_VOLUME_TEXTURED);
    vertex->textured.oargb1 ^= vertex_attributes->index;
    ++callback->prepares;
    return 0;
}

static int prepare_cached_two_volume_vertex(
    const pvr_chunk_render_state_t *state, uint16_t source_index,
    const pvr_deform_vertex_t *deformation,
    pvr_geometry_vertex_format_t format,
    pvr_chunk_two_volume_vertex_t *vertex, void *data) {
    callback_state_t *callback = data;

    assert(state->secondary_present & PVR_CHUNK_RENDER_DIFFUSE);
    assert(deformation->normal.z == 1.0f);
    assert(format == PVR_GEOMETRY_VERTEX_TWO_VOLUME_TEXTURED);
    vertex->textured.argb0 = UINT32_C(0xff000000) | source_index;
    ++callback->prepares;
    return 0;
}

static int build_modifier_triangle(
    const pvr_chunk_vertex_attributes_t vertices[3],
    const uint16_t *user_words, size_t user_word_count,
    pvr_modifier_vol_t *triangle, void *data) {
    callback_state_t *callback = data;

    assert(vertices && triangle);
    if(user_word_count)
        callback->modifier_user_words[callback->modifier_calls] =
            user_words[0];
    triangle->d1 = (uint32_t)callback->modifier_calls;
    ++callback->modifier_calls;
    return 0;
}

static int prepare_cached_modifier_triangle(
    const uint16_t source_indices[3],
    const pvr_deform_vertex_t deformations[3],
    const uint16_t *user_words, size_t user_word_count,
    pvr_modifier_vol_t *triangle, void *data) {
    callback_state_t *callback = data;

    assert(source_indices && deformations && triangle);
    assert(deformations[0].normal.z == 1.0f);
    if(user_word_count)
        callback->modifier_user_words[callback->modifier_calls] =
            user_words[0];
    triangle->d2 = UINT32_C(0x100) | source_indices[2];
    ++callback->modifier_calls;
    return 0;
}

static pvr_chunk_model_t make_model(const uint16_t *polygon_words,
                                    size_t polygon_word_count) {
    pvr_chunk_model_t model = {
        vertices, sizeof(vertices) / sizeof(vertices[0]),
        polygon_words, polygon_word_count,
        { 1.0f, 0.0f, 0.0f }, 2.0f
    };

    return model;
}

alignas(32) static uint8_t cooked_section_bytes[16384];
alignas(32) static uint8_t cooked_cache_storage[8192];
alignas(32) static uint8_t loaded_cache_storage[8192];
#ifdef PVR_CHUNK_CACHE_ASSET_TEST
size_t pvr_chunk_cache_asset_test_counts[5];
#endif

static uint32_t cooked_crc(const uint8_t *data, size_t bytes) {
    uint32_t crc = UINT32_MAX;
    for(size_t i = 0; i < bytes; ++i) {
        crc ^= data[i];
        for(unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (UINT32_C(0xedb88320) & (0u - (crc & 1u)));
    }
    return ~crc;
}

static void cooked_write32(uint8_t *where, uint32_t value) {
    for(unsigned i = 0; i < 4; ++i)
        where[i] = (uint8_t)(value >> (i * 8));
}

static void cooked_reseal(size_t bytes) {
    cooked_write32(cooked_section_bytes + 84,
                   cooked_crc(cooked_section_bytes + 128, bytes - 128));
    cooked_write32(cooked_section_bytes + 124,
                   cooked_crc(cooked_section_bytes, 124));
}

static void test_ordinary_load(const pvr_chunk_model_cache_t *cache,
                              size_t bytes) {
    pvr_chunk_cache_draw_t draw, before;
    pvr_chunk_cache_section_requirements_t req, sentinel;
    uint8_t saved_wire[sizeof(cooked_section_bytes)];
    uint8_t saved_native[sizeof(loaded_cache_storage)];
    memcpy(saved_wire, cooked_section_bytes, bytes);
    memset(&req, 0x55, sizeof(req));
    sentinel = req;
    assert(pvr_chunk_cache_section_ordinary_query(cooked_section_bytes,
                                                  bytes - 1, &req) == -1);
    assert(memcmp(&req, &sentinel, sizeof(req)) == 0);
    errno = 0;
    assert(pvr_chunk_cache_section_ordinary_query(cooked_section_bytes, bytes,
        (pvr_chunk_cache_section_requirements_t *)cooked_section_bytes) == -1);
    assert(errno == EINVAL);
    assert(memcmp(saved_wire, cooked_section_bytes, bytes) == 0);
#ifdef PVR_CHUNK_CACHE_ASSET_TEST
    memset(pvr_chunk_cache_asset_test_counts, 0,
           sizeof(pvr_chunk_cache_asset_test_counts));
#endif
    assert(pvr_chunk_cache_section_ordinary_query(cooked_section_bytes,
                                                  bytes, &req) == 0);
    assert(req.bytes == cache->storage_bytes && req.alignment == 32);
    printf("PCC1 memory: wire=%zu native=%zu library_allocations=0\n", bytes, req.bytes);
    assert(pvr_chunk_cache_section_load_ordinary(cooked_section_bytes, bytes,
        loaded_cache_storage, req.bytes, &draw) == 0);
#ifdef PVR_CHUNK_CACHE_ASSET_TEST
    assert(pvr_chunk_cache_asset_test_counts[0] == 2);
    assert(pvr_chunk_cache_asset_test_counts[1] == bytes - 128);
    assert(pvr_chunk_cache_asset_test_counts[2] == cache->strip_count);
    assert(pvr_chunk_cache_asset_test_counts[3] == cache->vertex_count);
    assert(pvr_chunk_cache_asset_test_counts[4] == cache->vertex_count);
    printf("PCC1 new: headers=2 payload_bytes=%zu strips=%zu packets=%zu deform=%zu\n",
           bytes - 128, cache->strip_count, cache->vertex_count, cache->vertex_count);
#endif
    assert(memcmp(loaded_cache_storage, cache->storage, req.bytes) == 0);
    assert(draw.cache.strip_count == cache->strip_count);
    assert(draw.cache.vertex_count == cache->vertex_count);
    assert(draw.cache.maximum_strip_vertices == cache->maximum_strip_vertices);
    assert(memcmp(draw.cache.center, cache->center, sizeof(cache->center)) == 0);
    assert(draw.cache.radius == cache->radius);
    /* Independently check the constructor against the original admission. */
    assert(pvr_chunk_model_cache_draw_prepare(&draw.cache, &before) == 0);
    assert(memcmp(&draw, &before, sizeof(draw)) == 0);
    memcpy(saved_native, loaded_cache_storage, sizeof(saved_native));

#define LOAD_REJECT(input, length, storage, capacity, output, error) do { \
    errno = 0; \
    assert(pvr_chunk_cache_section_load_ordinary(input, length, storage, capacity, output) == -1); \
    assert(errno == (error)); \
    assert(memcmp(&draw, &before, sizeof(draw)) == 0); \
    assert(memcmp(saved_native, loaded_cache_storage, sizeof(saved_native)) == 0); \
} while(0)
    LOAD_REJECT(cooked_section_bytes, bytes - 1, loaded_cache_storage,
                req.bytes, &draw, EILSEQ);
    LOAD_REJECT(cooked_section_bytes, bytes, loaded_cache_storage,
                req.bytes - 1, &draw, ENOSPC);
    LOAD_REJECT(cooked_section_bytes, bytes, loaded_cache_storage + 1,
                req.bytes, &draw, EINVAL);
    LOAD_REJECT(cooked_section_bytes, bytes, cooked_section_bytes,
                req.bytes, &draw, EINVAL);
    LOAD_REJECT(cooked_section_bytes, bytes, loaded_cache_storage,
                req.bytes, (pvr_chunk_cache_draw_t *)loaded_cache_storage, EINVAL);
    LOAD_REJECT(cooked_section_bytes, bytes, loaded_cache_storage,
                req.bytes, (pvr_chunk_cache_draw_t *)cooked_section_bytes, EINVAL);
    LOAD_REJECT(NULL, bytes, loaded_cache_storage, req.bytes, &draw, EINVAL);
    LOAD_REJECT(cooked_section_bytes, SIZE_MAX, loaded_cache_storage,
                req.bytes, &draw, EINVAL);
    LOAD_REJECT(cooked_section_bytes, bytes, loaded_cache_storage,
                req.bytes, NULL, EINVAL);
    /* Corrupt payload with intact header: sizing is intentionally not admission. */
    cooked_section_bytes[bytes - 1] ^= 1;
    assert(pvr_chunk_cache_section_ordinary_query(cooked_section_bytes, bytes, &req) == 0);
    LOAD_REJECT(cooked_section_bytes, bytes, loaded_cache_storage,
                req.bytes, &draw, EILSEQ);
    memcpy(cooked_section_bytes, saved_wire, bytes);
    /* Recomputed CRC must not bypass semantic checks. */
    pvr_chunk_cache_section_view_t wire;
    assert(pvr_chunk_cache_section_open(cooked_section_bytes, bytes, &wire) == 0);
    size_t offsets[] = {128 + 96,
        (const uint8_t *)wire.vertices - cooked_section_bytes,
        (const uint8_t *)wire.deform_vertices - cooked_section_bytes};
    uint32_t invalid[] = {1, 0, UINT32_C(0x7fc00000)};
    for(size_t i = 0; i < 3; ++i) {
        cooked_write32(cooked_section_bytes + offsets[i], invalid[i]);
        cooked_reseal(bytes);
        assert(pvr_chunk_cache_section_open(cooked_section_bytes, bytes, &wire) == -1);
        LOAD_REJECT(cooked_section_bytes, bytes, loaded_cache_storage,
                    req.bytes, &draw, EILSEQ);
        memcpy(cooked_section_bytes, saved_wire, bytes);
    }
#undef LOAD_REJECT
    /* Same-address reload must admit current bytes, not remember the query. */
    cooked_write32(cooked_section_bytes + 56, UINT32_C(0x40a00000));
    cooked_reseal(bytes);
#ifdef PVR_CHUNK_CACHE_ASSET_TEST
    memset(pvr_chunk_cache_asset_test_counts, 0,
           sizeof(pvr_chunk_cache_asset_test_counts));
#endif
    assert(pvr_chunk_cache_section_load_ordinary(cooked_section_bytes, bytes,
        loaded_cache_storage, req.bytes, &draw) == 0);
    assert(draw.cache.center[0] == 5.0f);
#ifdef PVR_CHUNK_CACHE_ASSET_TEST
    assert(pvr_chunk_cache_asset_test_counts[1] == bytes - 128);
#endif
    /* The isolated PCC1 bytes are no longer borrowed after success. */
    memset(cooked_section_bytes, 0, bytes);
    assert(pvr_chunk_model_cache_draw_prepare(&draw.cache, &before) == 0);
    assert(memcmp(loaded_cache_storage, cache->storage, req.bytes) == 0);
    memcpy(cooked_section_bytes, saved_wire, bytes);
}

static void test_cooked_mutations(size_t bytes) {
    uint8_t saved[sizeof(cooked_section_bytes)];
    memcpy(saved, cooked_section_bytes, bytes);
    for(size_t offset = 0; offset < bytes; ++offset) {
        pvr_chunk_cache_section_view_t view;
        pvr_chunk_model_cache_t cache;
        pvr_chunk_cache_draw_t old_draw, new_draw, sentinel;
        uint8_t before[sizeof(loaded_cache_storage)];
        memcpy(cooked_section_bytes, saved, bytes);
        cooked_section_bytes[offset] ^= 0x80;
        cooked_reseal(bytes);
        errno = 0;
        int old_status = pvr_chunk_cache_section_open(cooked_section_bytes,
                                                      bytes, &view);
        if(!old_status)
            old_status = pvr_chunk_cache_section_materialize_ordinary(&view,
                cooked_cache_storage, sizeof(cooked_cache_storage), &cache);
        if(!old_status)
            old_status = pvr_chunk_model_cache_draw_prepare(&cache, &old_draw);
        int old_errno = errno;
        memset(&new_draw, 0x5a, sizeof(new_draw));
        sentinel = new_draw;
        memcpy(before, loaded_cache_storage, sizeof(before));
        errno = 0;
        int new_status = pvr_chunk_cache_section_load_ordinary(cooked_section_bytes,
            bytes, loaded_cache_storage, sizeof(loaded_cache_storage), &new_draw);
        assert(old_status == new_status);
        if(old_status) {
            assert(errno == old_errno);
            assert(memcmp(&new_draw, &sentinel, sizeof(new_draw)) == 0);
            assert(memcmp(before, loaded_cache_storage, sizeof(before)) == 0);
        }
        else {
            assert(new_draw.cache.storage_bytes == cache.storage_bytes);
            assert(memcmp(loaded_cache_storage, cooked_cache_storage,
                          cache.storage_bytes) == 0);
        }
    }
    memcpy(cooked_section_bytes, saved, bytes);
    printf("PCC1 resealed-byte parity: %zu mutations PASS\n", bytes);
}

static void test_ordinary_cooked_section(
    const pvr_chunk_model_cache_t *source) {
    pvr_chunk_cache_section_view_t view;
    pvr_chunk_cache_section_requirements_t requirements;
    pvr_chunk_model_cache_t cache;
    size_t bytes;

    assert(pvr_chunk_model_cache_section_query(source, &bytes) == 0);
    assert(bytes <= sizeof(cooked_section_bytes));
    errno = 0;
    assert(pvr_chunk_model_cache_section_serialize(
        source, (void *)source->storage, source->storage_bytes) == -1);
    assert(errno == EINVAL);
    assert(pvr_chunk_model_cache_section_serialize(
        source, cooked_section_bytes, sizeof(cooked_section_bytes)) == 0);
#ifdef PVR_CHUNK_CACHE_ASSET_TEST
    memset(pvr_chunk_cache_asset_test_counts, 0,
           sizeof(pvr_chunk_cache_asset_test_counts));
#endif
    assert(pvr_chunk_cache_section_open(
        cooked_section_bytes, bytes, &view) == 0);
    assert(view.kind == PVR_CHUNK_CACHE_SECTION_ORDINARY);
    assert(pvr_chunk_cache_section_workspace_query(
        &view, &requirements) == 0);
    assert(requirements.bytes <= sizeof(cooked_cache_storage));
    assert(pvr_chunk_cache_section_materialize_ordinary(
        &view, cooked_cache_storage, sizeof(cooked_cache_storage),
        &cache) == 0);
    pvr_chunk_cache_draw_t old_draw;
    assert(pvr_chunk_model_cache_draw_prepare(&cache, &old_draw) == 0);
#ifdef PVR_CHUNK_CACHE_ASSET_TEST
    assert(pvr_chunk_cache_asset_test_counts[0] == 3);
    assert(pvr_chunk_cache_asset_test_counts[1] == 3 * (bytes - 128));
    assert(pvr_chunk_cache_asset_test_counts[2] == 3 * cache.strip_count);
    assert(pvr_chunk_cache_asset_test_counts[3] == 3 * cache.vertex_count);
    assert(pvr_chunk_cache_asset_test_counts[4] == 3 * cache.vertex_count);
    printf("PCC1 old: headers=3 payload_bytes=%zu strips=%zu packets=%zu deform=%zu\n",
           3 * (bytes - 128), 3 * cache.strip_count, 3 * cache.vertex_count, 3 * cache.vertex_count);
#endif
    test_ordinary_load(&cache, bytes);
    assert(cache.strip_count == source->strip_count);
    assert(cache.vertex_count == source->vertex_count);
    for(size_t i = 0; i < cache.strip_count; ++i) {
        assert(cache.strips[i].source_flags == source->strips[i].source_flags);
        assert(cache.strips[i].state.strip_flags ==
               source->strips[i].state.strip_flags);
    }
    assert(memcmp(cache.vertices, source->vertices,
                  cache.vertex_count * sizeof(*cache.vertices)) == 0);
    assert(memcmp(cache.deform_vertices, source->deform_vertices,
                  cache.vertex_count * sizeof(*cache.deform_vertices)) == 0);

    cooked_section_bytes[bytes - 1u] ^= 1u;
    errno = 0;
    assert(pvr_chunk_cache_section_open(
        cooked_section_bytes, bytes, &view) == -1);
    assert(errno == EILSEQ);
    cooked_section_bytes[bytes - 1u] ^= 1u;
    test_cooked_mutations(bytes);
}

static void test_unlit_cooked_section(void) {
    uint16_t authored[sizeof(polygons) / sizeof(polygons[0])];
    pvr_chunk_model_t model;
    pvr_chunk_model_view_t view;
    pvr_chunk_vertex_index_entry_t entries[256];
    pvr_chunk_model_plan_t plan;
    alignas(32) uint8_t storage[1024];
    pvr_chunk_model_cache_t cache;

    memcpy(authored, polygons, sizeof(authored));
    authored[4] = POLYGON_HEADER(PVR_CHUNK_STRIP_INDEX,
                                  PVR_CHUNK_STRIP_UNLIT);
    model = make_model(authored, sizeof(authored) / sizeof(authored[0]));
    assert(pvr_chunk_model_open(&model, &view) == 0);
    assert(pvr_chunk_model_plan_build(&view, entries, 256, &plan) == 0);
    assert(pvr_chunk_model_cache_build(&plan, storage, sizeof(storage),
                                      NULL, NULL, &cache) == 0);
    assert(cache.strips[0].source_flags == PVR_CHUNK_STRIP_UNLIT);
    assert(cache.strips[0].state.strip_flags == PVR_CHUNK_STRIP_UNLIT);
    assert(pvr_chunk_model_cache_validate(&cache) == 0);
    test_admitted_draw(&cache);
    test_ordinary_cooked_section(&cache);
}

static void test_cooked_query_replacement(void) {
    static const uint16_t twice[] = {
        PVR_CHUNK_STRIP_INDEX, 9, 2, 3, 0, 1, 2, 3, 0, 1, 2, 0xff
    };
    pvr_chunk_model_t model = make_model(twice, sizeof(twice) / sizeof(twice[0]));
    pvr_chunk_model_view_t view;
    pvr_chunk_vertex_index_entry_t entries[256];
    pvr_chunk_model_plan_t plan;
    alignas(32) uint8_t storage[2048];
    pvr_chunk_model_cache_t cache;
    pvr_chunk_cache_section_requirements_t small, large;
    pvr_chunk_cache_draw_t draw, sentinel;
    size_t bytes = 512; /* Previous one-strip fixture. */
    assert(pvr_chunk_cache_section_ordinary_query(cooked_section_bytes, bytes, &small) == 0);
    assert(pvr_chunk_model_open(&model, &view) == 0);
    assert(pvr_chunk_model_plan_build(&view, entries, 256, &plan) == 0);
    assert(pvr_chunk_model_cache_build(&plan, storage, sizeof(storage),
                                      NULL, NULL, &cache) == 0);
    assert(pvr_chunk_model_cache_section_query(&cache, &bytes) == 0);
    assert(pvr_chunk_model_cache_section_serialize(&cache, cooked_section_bytes,
                                                  sizeof(cooked_section_bytes)) == 0);
    assert(pvr_chunk_cache_section_ordinary_query(cooked_section_bytes, bytes, &large) == 0);
    assert(large.bytes > small.bytes);
    memset(&draw, 0x5a, sizeof(draw));
    sentinel = draw;
    memset(loaded_cache_storage, 0x77, sizeof(loaded_cache_storage));
    errno = 0;
    assert(pvr_chunk_cache_section_load_ordinary(cooked_section_bytes, bytes,
        loaded_cache_storage, small.bytes, &draw) == -1);
    assert(errno == ENOSPC);
    assert(memcmp(&draw, &sentinel, sizeof(draw)) == 0);
    for(size_t i = 0; i < sizeof(loaded_cache_storage); ++i)
        assert(loaded_cache_storage[i] == 0x77);
    assert(pvr_chunk_cache_section_load_ordinary(cooked_section_bytes, bytes,
        loaded_cache_storage, large.bytes, &draw) == 0);
    assert(draw.cache.strip_count == 2 && draw.cache.vertex_count == 6);
    test_ordinary_cooked_section(&cache);
}

static void test_two_volume_cooked_section(
    const pvr_chunk_two_volume_cache_t *source) {
    pvr_chunk_cache_section_view_t view;
    pvr_chunk_cache_section_requirements_t requirements;
    pvr_chunk_two_volume_cache_t cache;
    size_t bytes;

    assert(pvr_chunk_two_volume_cache_section_query(source, &bytes) == 0);
    assert(bytes <= sizeof(cooked_section_bytes));
    assert(pvr_chunk_two_volume_cache_section_serialize(
        source, cooked_section_bytes, sizeof(cooked_section_bytes)) == 0);
    assert(pvr_chunk_cache_section_open(
        cooked_section_bytes, bytes, &view) == 0);
    assert(view.kind == PVR_CHUNK_CACHE_SECTION_TWO_VOLUME);
    assert(pvr_chunk_cache_section_workspace_query(
        &view, &requirements) == 0);
    assert(requirements.bytes <= sizeof(cooked_cache_storage));
    assert(pvr_chunk_cache_section_materialize_two_volume(
        &view, cooked_cache_storage, sizeof(cooked_cache_storage),
        &cache) == 0);
    assert(cache.format == source->format);
    assert(cache.vertex_count == source->vertex_count);
    assert(memcmp(cache.vertices, source->vertices,
                  cache.vertex_count * cache.vertex_size) == 0);
}

static void test_modifier_cooked_section(
    const pvr_chunk_modifier_cache_t *source) {
    pvr_chunk_cache_section_view_t view;
    pvr_chunk_cache_section_requirements_t requirements;
    pvr_chunk_modifier_cache_t cache;
    size_t bytes;

    assert(pvr_chunk_modifier_cache_section_query(source, &bytes) == 0);
    assert(bytes <= sizeof(cooked_section_bytes));
    assert(pvr_chunk_modifier_cache_section_serialize(
        source, cooked_section_bytes, sizeof(cooked_section_bytes)) == 0);
    assert(pvr_chunk_cache_section_open(
        cooked_section_bytes, bytes, &view) == 0);
    assert(view.kind == PVR_CHUNK_CACHE_SECTION_MODIFIER);
    assert(pvr_chunk_cache_section_workspace_query(
        &view, &requirements) == 0);
    assert(requirements.bytes <= sizeof(cooked_cache_storage));
    assert(pvr_chunk_cache_section_materialize_modifier(
        &view, cooked_cache_storage, sizeof(cooked_cache_storage),
        &cache) == 0);
    assert(cache.volume_count == source->volume_count);
    assert(cache.triangle_count == source->triangle_count);
    assert(memcmp(cache.packets, source->packets,
                  cache.triangle_count * sizeof(*cache.packets)) == 0);
    assert(memcmp(cache.user_words, source->user_words,
                  cache.user_word_count * sizeof(*cache.user_words)) == 0);
}

static void test_float_uv_caches(void) {
    pvr_chunk_model_t model = make_model(
        float_uv_polygons,
        sizeof(float_uv_polygons) / sizeof(float_uv_polygons[0]));
    pvr_chunk_model_view_t view;
    pvr_chunk_vertex_index_entry_t plan_entries[256];
    pvr_chunk_model_plan_t plan;
    pvr_chunk_cache_requirements_t requirements;
    pvr_chunk_two_volume_cache_requirements_t two_volume_requirements;
    alignas(32) uint8_t storage[2048];
    pvr_chunk_model_cache_t cache;
    pvr_chunk_two_volume_cache_t two_volume_cache;
    const pvr_vertex_tpcm_t *two_volume_vertices;

    assert(pvr_chunk_model_open(&model, &view) == 0);
    assert(pvr_chunk_model_plan_build(&view, plan_entries, 256, &plan) == 0);
    assert(pvr_chunk_model_cache_query(&plan, &requirements) == 0);
    assert(requirements.bytes <= sizeof(storage));
    assert(pvr_chunk_model_cache_build(&plan, storage, sizeof(storage),
                                       NULL, NULL, &cache) == 0);
    assert(cache.strips[0].source_type == PVR_CHUNK_STRIP_UV_FLOAT);
    assert(fabsf(cache.vertices[0].u - 200.25f) < 1.0e-6f);
    assert(fabsf(cache.vertices[0].v + 70.5f) < 1.0e-6f);
    assert(fabsf(cache.vertices[1].u - 1.5f) < 1.0e-6f);
    assert(fabsf(cache.vertices[1].v + 2.25f) < 1.0e-6f);

    model = make_model(
        float_two_volume_polygons,
        sizeof(float_two_volume_polygons) /
        sizeof(float_two_volume_polygons[0]));
    assert(pvr_chunk_model_open(&model, &view) == 0);
    assert(pvr_chunk_model_plan_build(&view, plan_entries, 256, &plan) == 0);
    assert(pvr_chunk_model_two_volume_cache_query(
        &plan, &two_volume_requirements) == 0);
    assert(two_volume_requirements.format ==
           PVR_GEOMETRY_VERTEX_TWO_VOLUME_TEXTURED);
    assert(two_volume_requirements.bytes <= sizeof(storage));
    assert(pvr_chunk_model_two_volume_cache_build(
        &plan, storage, sizeof(storage), NULL, NULL, &two_volume_cache) == 0);
    assert(two_volume_cache.strips[0].source_type ==
           PVR_CHUNK_STRIP_UV_FLOAT_TWO_VOLUME);
    two_volume_vertices = two_volume_cache.vertices;
    assert(fabsf(two_volume_vertices[0].u0 - 200.25f) < 1.0e-6f);
    assert(fabsf(two_volume_vertices[0].v0 + 70.5f) < 1.0e-6f);
    assert(fabsf(two_volume_vertices[0].u1 - 1.5f) < 1.0e-6f);
    assert(fabsf(two_volume_vertices[0].v1 + 2.25f) < 1.0e-6f);
}

static void test_toon_cache(const pvr_chunk_model_cache_t *cache) {
    const float thresholds[] = { 0.0f };
    const uint32_t colors[] = {
        UINT32_C(0xff404040), UINT32_C(0xffffffff)
    };
    vector_t direction = { 0.0f, 0.0f, 1.0f, 0.0f };
    pvr_chunk_toon_profile_t profile;
    alignas(8) matrix_t matrix;
    pvr_normal_matrix_t normal_matrix;
    pvr_frustum_t frustum;
    alignas(32) pvr_vertex_t vertices[3];
    alignas(32) pvr_deform_vertex_t deformations[3];
    vector_t normals[3];
    float shades[3];
    pvr_toon_triangle_t toon_triangles[3];
    alignas(32) pvr_vertex_t clip_vertices[PVR_FRUSTUM_CLIP_MAX_VERTICES];
    pvr_chunk_toon_workspace_t workspace = {
        vertices, deformations, normals, shades, 3,
        toon_triangles, 3, clip_vertices, PVR_FRUSTUM_CLIP_MAX_VERTICES
    };
    pvr_chunk_toon_workspace_t overlapping_workspace;
    alignas(32) pvr_vertex_t output[9];
    pvr_geometry_sink_t sink;
    pvr_chunk_toon_result_t result;
    callback_state_t callbacks = { 0 };
    uint32_t dark;
    size_t index;
    size_t dark_vertices = 0;
    size_t light_vertices = 0;
    int rv;

    identity(&matrix);
    assert(pvr_normal_matrix_build(&normal_matrix, &matrix) == 0);
    assert(pvr_frustum_init(&frustum, &matrix, -1.0f, -1.0f,
                            3.0f, 1.0f, 0.5f, 2.0f) == 0);
    memset(&profile, 0, sizeof(profile));
    assert(pvr_toon_light_init(&profile.light, &direction,
                               1.0f, 0.0f) == 0);
    profile.equation = PVR_TOON_SHADE_DOT;
    profile.thresholds = thresholds;
    profile.argb_modulation = colors;
    profile.threshold_count = 1;
    profile.epsilon = 1.0e-6f;
    assert(pvr_chunk_toon_profile_validate(&profile) == 0);
    assert(pvr_geometry_sink_init_memory(&sink, output, 9) == 0);
    rv = pvr_chunk_model_cache_emit_toon(
        cache, &normal_matrix, &frustum, PVR_CHUNK_CLIP_ASSUME_VISIBLE,
        &profile, &sink, &workspace, NULL, begin_strip,
        resolve_toon_vertex, NULL, NULL, &callbacks, &result);
    if(rv < 0)
        perror("pvr_chunk_model_cache_emit_toon");
    assert(rv == 0);
    assert(result.visited_strips == 1 && result.source_triangles == 1);
    assert(result.emitted_strips == 1 && result.emitted_triangles == 3 &&
           result.emitted_vertices == 9 && result.generated_vertices == 5);
    assert(callbacks.begins == 1 && callbacks.resolves == 3);
    assert(sink.emitted_vertices == 9);

    overlapping_workspace = workspace;
    overlapping_workspace.shades = (float *)normals;
    assert(pvr_geometry_sink_init_memory(&sink, output, 9) == 0);
    errno = 0;
    assert(pvr_chunk_model_cache_emit_toon(
        cache, &normal_matrix, &frustum, PVR_CHUNK_CLIP_ASSUME_VISIBLE,
        &profile, &sink, &overlapping_workspace, NULL, begin_strip,
        resolve_toon_vertex, NULL, NULL, &callbacks, &result) == -1);
    assert(errno == EINVAL && sink.emitted_vertices == 0);

    assert(pvr_toon_color_modulate(&dark, UINT32_C(0xff223344),
                                   colors[0]) == 0);
    for(index = 0; index < 9; ++index) {
        if(output[index].argb == dark)
            ++dark_vertices;
        else if(output[index].argb == UINT32_C(0xff223344))
            ++light_vertices;
        assert(output[index].flags == (index % 3u == 2u ?
                                       PVR_CMD_VERTEX_EOL :
                                       PVR_CMD_VERTEX));
    }
    assert(dark_vertices && light_vertices);
}

static void test_outline_cache(const pvr_chunk_model_cache_t *cache) {
    pvr_chunk_outline_profile_t profile = {
        0.5f, UINT32_C(0xff102030), UINT32_C(0xff010203)
    };
    alignas(8) matrix_t matrix;
    pvr_frustum_t frustum;
    alignas(32) pvr_vertex_t vertices[3];
    alignas(32) pvr_deform_vertex_t deformations[3];
    alignas(32) pvr_vertex_t clip_vertices[
        PVR_FRUSTUM_CLIP_MAX_VERTICES];
    pvr_chunk_outline_workspace_t workspace = {
        vertices, deformations, 3,
        clip_vertices, PVR_FRUSTUM_CLIP_MAX_VERTICES
    };
    alignas(32) pvr_vertex_t output[3];
    pvr_geometry_sink_t sink;
    pvr_chunk_outline_result_t result;
    callback_state_t callbacks = { 0 };
    size_t index;

    identity(&matrix);
    assert(pvr_frustum_init(&frustum, &matrix, -1.0f, -1.0f,
                            3.0f, 1.0f, 0.5f, 2.0f) == 0);
    assert(pvr_chunk_outline_profile_validate(&profile) == 0);
    assert(pvr_geometry_sink_init_memory(&sink, output, 3) == 0);
    assert(pvr_chunk_model_cache_emit_outline(
        cache, &frustum, PVR_CHUNK_CLIP_ASSUME_VISIBLE, &profile,
        &sink, &workspace, NULL, begin_strip, resolve_outline_vertex,
        prepare_outline_vertex, NULL, &callbacks, &result) == 0);
    assert(result.visited_strips == 1 && result.skipped_strips == 0);
    assert(result.source_triangles == 1 && result.dropped_triangles == 0);
    assert(result.emitted_strips == 1 && result.emitted_triangles == 1 &&
           result.emitted_vertices == 3);
    assert(callbacks.begins == 1 && callbacks.resolves == 3 &&
           callbacks.prepares == 3);
    assert(sink.emitted_vertices == 3);
    for(index = 0; index < 3u; ++index) {
        assert(output[index].y == 0.5f);
        assert(output[index].argb == profile.argb);
        assert(output[index].oargb == profile.oargb);
        assert(output[index].flags == (index == 2u ? PVR_CMD_VERTEX_EOL :
                                                    PVR_CMD_VERTEX));
    }

    profile.distance = 0.0f;
    errno = 0;
    assert(pvr_chunk_model_cache_emit_outline(
        cache, &frustum, PVR_CHUNK_CLIP_ASSUME_VISIBLE, &profile,
        &sink, &workspace, NULL, NULL, NULL, NULL, NULL, NULL,
        &result) == -1);
    assert(errno == EINVAL && result.visited_strips == 0);
}

static void test_wire_cache(const pvr_chunk_model_cache_t *cache) {
    alignas(8) matrix_t matrix;
    pvr_frustum_t frustum;
    pvr_chunk_wire_profile_t profile = {
        2.0f, UINT32_C(0xff80c0ff), UINT32_C(0),
        PVR_CHUNK_WIRE_MESH, PVR_CHUNK_WIRE_COLOR_PROFILE
    };
    alignas(32) pvr_vertex_t vertices[3];
    alignas(32) pvr_deform_vertex_t deformations[3];
    pvr_chunk_wire_workspace_t workspace = {
        vertices, deformations, 3
    };
    pvr_chunk_wire_workspace_t overlapping_workspace;
    alignas(32) pvr_vertex_t output[12];
    pvr_geometry_sink_t sink;
    pvr_chunk_wire_result_t result;
    callback_state_t callbacks = { 0 };
    size_t capacity;
    size_t index;

    identity(&matrix);
    assert(pvr_frustum_init(&frustum, &matrix, -1.0f, -2.0f,
                            3.0f, 2.0f, 0.5f, 2.0f) == 0);
    assert(pvr_chunk_wire_profile_validate(&profile) == 0);
    assert(pvr_chunk_model_cache_wire_capacity(cache, &capacity) == 0 &&
           capacity == 12);

    assert(pvr_geometry_sink_init_memory(&sink, output, 12) == 0);
    assert(pvr_chunk_model_cache_emit_wire(
        cache, &frustum, PVR_CHUNK_CLIP_ASSUME_VISIBLE, &profile,
        &sink, &workspace, NULL, NULL, NULL, NULL, NULL, NULL,
        &result) == 0);
    assert(result.visited_strips == 1 && result.source_edges == 3 &&
           result.emitted_edges == 3 && result.emitted_vertices == 12 &&
           result.clipped_edges == 0 && result.dropped_edges == 0);
    assert(sink.emitted_vertices == 12);
    assert(output[0].x == 0.0f && output[0].y == 1.0f &&
           output[1].x == 0.0f && output[1].y == -1.0f &&
           output[2].x == 1.0f && output[2].y == 1.0f &&
           output[3].x == 1.0f && output[3].y == -1.0f);
    for(index = 0; index < 12u; ++index) {
        assert(output[index].argb == profile.argb);
        assert(output[index].flags == (index % 4u == 3u ?
                                       PVR_CMD_VERTEX_EOL :
                                       PVR_CMD_VERTEX));
    }

    memset(&callbacks, 0, sizeof(callbacks));
    assert(pvr_geometry_sink_init_current(&sink) == 0);
#ifdef __DREAMCAST__
    /* Unlike the host submission stub, real KOS requires an active scene.
       This numerical fixture intentionally never initializes the PVR. */
    errno = 0;
    assert(pvr_chunk_model_cache_emit_wire(
        cache, &frustum, PVR_CHUNK_CLIP_ASSUME_VISIBLE, &profile,
        &sink, &workspace, NULL, begin_strip, NULL, NULL, NULL,
        &callbacks, &result) == -1);
    assert(errno == EPERM && sink.emitted_vertices == 0);
#else
    assert(pvr_chunk_model_cache_emit_wire(
        cache, &frustum, PVR_CHUNK_CLIP_ASSUME_VISIBLE, &profile,
        &sink, &workspace, NULL, begin_strip, NULL, NULL, NULL,
        &callbacks, &result) == 0);
    assert(callbacks.begins == 1 && sink.emitted_vertices == 12 &&
           result.emitted_edges == 3 && result.emitted_vertices == 12);
#endif

    memset(&callbacks, 0, sizeof(callbacks));
    assert(pvr_geometry_sink_init_memory(&sink, output, 12) == 0);
    assert(pvr_chunk_model_cache_emit_wire(
        cache, &frustum, PVR_CHUNK_CLIP_SPLIT, &profile,
        &sink, &workspace, NULL, NULL, resolve_wire_vertex, NULL,
        NULL, &callbacks, &result) == 0);
    assert(callbacks.resolves == 3 && result.source_edges == 3 &&
           result.clipped_edges == 2 && result.dropped_edges == 0 &&
           result.emitted_edges == 3 && result.emitted_vertices == 12);

    memset(&callbacks, 0, sizeof(callbacks));
    assert(pvr_geometry_sink_init_memory(&sink, output, 12) == 0);
    assert(pvr_chunk_model_cache_emit_wire(
        cache, &frustum, PVR_CHUNK_CLIP_DROP, &profile,
        &sink, &workspace, NULL, NULL, resolve_wire_vertex, NULL,
        NULL, &callbacks, &result) == 0);
    assert(callbacks.resolves == 3 && result.source_edges == 3 &&
           result.clipped_edges == 2 && result.dropped_edges == 2 &&
           result.emitted_edges == 1 && result.emitted_vertices == 4);

    assert(pvr_geometry_sink_init_memory(&sink, output, 11) == 0);
    errno = 0;
    assert(pvr_chunk_model_cache_emit_wire(
        cache, &frustum, PVR_CHUNK_CLIP_ASSUME_VISIBLE, &profile,
        &sink, &workspace, NULL, NULL, NULL, NULL, NULL, NULL,
        &result) == -1);
    assert(errno == ENOSPC && sink.emitted_vertices == 0 &&
           result.source_edges == 0);

    overlapping_workspace = workspace;
    overlapping_workspace.deformations =
        (pvr_deform_vertex_t *)(void *)vertices;
    assert(pvr_geometry_sink_init_memory(&sink, output, 12) == 0);
    errno = 0;
    assert(pvr_chunk_model_cache_emit_wire(
        cache, &frustum, PVR_CHUNK_CLIP_ASSUME_VISIBLE, &profile,
        &sink, &overlapping_workspace, NULL, NULL, NULL, NULL,
        NULL, NULL, &result) == -1);
    assert(errno == EINVAL && sink.emitted_vertices == 0);

    profile.width = 0.0f;
    errno = 0;
    assert(pvr_chunk_wire_profile_validate(&profile) == -1);
    assert(errno == EINVAL);
}

static void test_wire_topologies(void) {
    const pvr_chunk_model_t model = {
        modifier_vertices,
        sizeof(modifier_vertices) / sizeof(modifier_vertices[0]),
        wire_quad_polygons,
        sizeof(wire_quad_polygons) / sizeof(wire_quad_polygons[0]),
        { 0.5f, 0.5f, 0.0f }, 1.0f
    };
    pvr_chunk_model_view_t view;
    pvr_chunk_vertex_index_entry_t plan_entries[256];
    pvr_chunk_model_plan_t plan;
    pvr_chunk_cache_requirements_t requirements;
    alignas(32) uint8_t storage[2048];
    pvr_chunk_model_cache_t cache;
    alignas(8) matrix_t matrix;
    pvr_frustum_t frustum;
    alignas(32) pvr_vertex_t vertices[4];
    alignas(32) pvr_deform_vertex_t deformations[4];
    pvr_chunk_wire_workspace_t workspace = {
        vertices, deformations, 4
    };
    pvr_chunk_wire_profile_t profile = {
        1.0f, UINT32_C(0xffffffff), UINT32_C(0),
        PVR_CHUNK_WIRE_BOUNDARY, PVR_CHUNK_WIRE_COLOR_VERTEX
    };
    alignas(32) pvr_vertex_t output[20];
    pvr_geometry_sink_t sink;
    pvr_chunk_wire_result_t result;
    size_t capacity;

    assert(pvr_chunk_model_open(&model, &view) == 0);
    assert(pvr_chunk_model_plan_build(&view, plan_entries, 256, &plan) == 0);
    assert(pvr_chunk_model_cache_query(&plan, &requirements) == 0);
    assert(requirements.bytes <= sizeof(storage));
    assert(pvr_chunk_model_cache_build(&plan, storage, sizeof(storage),
                                       NULL, NULL, &cache) == 0);
    assert(pvr_chunk_model_cache_wire_capacity(&cache, &capacity) == 0 &&
           capacity == 20);
    assert(wire_draw_fixtures(&cache));
    identity(&matrix);
    assert(pvr_frustum_init(&frustum, &matrix, -2.0f, -2.0f,
                            2.0f, 2.0f, 0.5f, 2.0f) == 0);

    assert(pvr_geometry_sink_init_memory(&sink, output, 20) == 0);
    assert(pvr_chunk_model_cache_emit_wire(
        &cache, &frustum, PVR_CHUNK_CLIP_ASSUME_VISIBLE, &profile,
        &sink, &workspace, NULL, NULL, NULL, NULL, NULL, NULL,
        &result) == 0);
    assert(result.source_edges == 4 && result.emitted_edges == 4 &&
           result.emitted_vertices == 16);
    assert(output[0].argb == UINT32_C(0xff223344));

    profile.topology = PVR_CHUNK_WIRE_PATH;
    assert(pvr_geometry_sink_init_memory(&sink, output, 20) == 0);
    assert(pvr_chunk_model_cache_emit_wire(
        &cache, &frustum, PVR_CHUNK_CLIP_ASSUME_VISIBLE, &profile,
        &sink, &workspace, NULL, NULL, NULL, NULL, NULL, NULL,
        &result) == 0);
    assert(result.source_edges == 3 && result.emitted_edges == 3 &&
           result.emitted_vertices == 12);

    profile.topology = PVR_CHUNK_WIRE_MESH;
    assert(pvr_geometry_sink_init_memory(&sink, output, 20) == 0);
    assert(pvr_chunk_model_cache_emit_wire(
        &cache, &frustum, PVR_CHUNK_CLIP_ASSUME_VISIBLE, &profile,
        &sink, &workspace, NULL, NULL, NULL, NULL, NULL, NULL,
        &result) == 0);
    assert(result.source_edges == 5 && result.emitted_edges == 5 &&
           result.emitted_vertices == 20);
}

static void test_two_volume_toon(
    const pvr_chunk_two_volume_cache_t *cache) {
    const float thresholds[] = { 0.0f };
    const uint32_t outside[] = {
        UINT32_C(0xff808080), UINT32_C(0xffffffff)
    };
    const uint32_t inside[] = {
        UINT32_C(0xffffffff), UINT32_C(0xff404040)
    };
    vector_t direction = { 0.0f, 0.0f, 1.0f, 0.0f };
    pvr_chunk_toon_profile_t profile;
    pvr_chunk_two_volume_toon_modulation_t secondary = {
        inside, inside
    };
    alignas(8) matrix_t matrix;
    pvr_normal_matrix_t normal_matrix;
    pvr_frustum_t frustum;
    alignas(32) pvr_chunk_two_volume_vertex_t vertices[3];
    alignas(32) pvr_deform_vertex_t deformations[3];
    vector_t normals[3];
    float shades[3];
    pvr_toon_triangle_t toon_triangles[3];
    pvr_toon_triangle_t secondary_toon_triangles[3];
    alignas(32) pvr_vertex_t clip_primary[PVR_FRUSTUM_CLIP_MAX_VERTICES];
    alignas(32) pvr_vertex_t clip_secondary[PVR_FRUSTUM_CLIP_MAX_VERTICES];
    alignas(32) pvr_chunk_two_volume_vertex_t
        clip_vertices[PVR_FRUSTUM_CLIP_MAX_VERTICES];
    pvr_chunk_two_volume_toon_workspace_t workspace = {
        vertices, deformations, normals, shades, 3,
        toon_triangles, secondary_toon_triangles, 3,
        clip_primary, clip_secondary, clip_vertices,
        PVR_FRUSTUM_CLIP_MAX_VERTICES
    };
    alignas(32) pvr_vertex_tpcm_t output[63];
    pvr_geometry_vertex_sink_t sink;
    pvr_chunk_toon_result_t result;
    callback_state_t callbacks = { 0 };
    size_t index;
    size_t distinct_sets = 0;

    identity(&matrix);
    assert(pvr_normal_matrix_build(&normal_matrix, &matrix) == 0);
    /* The left plane crosses the source triangle, exercising the parallel
       two-attribute clipping path after the shade boundary is generated. */
    assert(pvr_frustum_init(&frustum, &matrix, 0.5f, -1.0f,
                            3.0f, 1.0f, 0.5f, 2.0f) == 0);
    memset(&profile, 0, sizeof(profile));
    assert(pvr_toon_light_init(&profile.light, &direction,
                               1.0f, 0.0f) == 0);
    profile.equation = PVR_TOON_SHADE_DOT;
    profile.thresholds = thresholds;
    profile.argb_modulation = outside;
    profile.oargb_modulation = outside;
    profile.threshold_count = 1;
    profile.epsilon = 1.0e-6f;
    assert(pvr_geometry_vertex_sink_init_memory(
        &sink, cache->format, output, 63) == 0);
    assert(pvr_chunk_model_two_volume_cache_emit_toon(
        cache, &normal_matrix, &frustum, PVR_CHUNK_CLIP_SPLIT,
        &profile, &secondary, &sink, &workspace, NULL,
        begin_two_volume, resolve_toon_vertex, NULL,
        &callbacks, &result) == 0);
    assert(result.visited_strips == 1 && result.source_triangles == 1);
    assert(result.emitted_strips == 1 && result.generated_vertices == 5);
    assert(result.emitted_vertices == sink.emitted_vertices &&
           result.emitted_vertices >= 3);
    assert(callbacks.begins == 1 && callbacks.resolves == 3);
    for(index = 0; index < sink.emitted_vertices; ++index) {
        assert(output[index].flags == (index % 3u == 2u ?
                                       PVR_CMD_VERTEX_EOL :
                                       PVR_CMD_VERTEX));
        assert(isfinite(output[index].u0) && isfinite(output[index].v0) &&
               isfinite(output[index].u1) && isfinite(output[index].v1));
        if(output[index].argb0 != output[index].argb1 ||
           output[index].oargb0 != output[index].oargb1 ||
           output[index].u0 != output[index].u1 ||
           output[index].v0 != output[index].v1)
            ++distinct_sets;
    }
    assert(distinct_sets == sink.emitted_vertices);
}

static int prepare_admitted_two(const pvr_chunk_render_state_t *state,
    uint16_t index, const pvr_deform_vertex_t *deformation,
    pvr_geometry_vertex_format_t format, pvr_chunk_two_volume_vertex_t *vertex,
    void *data) {
    callback_state_t *callbacks = data;
    (void)state;
    assert(isfinite(deformation->position.x));
    ++callbacks->prepares;
    if(format == PVR_GEOMETRY_VERTEX_TWO_VOLUME_COLOR) {
        /* A full union must be supplied even for tightly packed color data. */
        unsigned char *bytes = (unsigned char *)vertex;
        for(size_t i = 32; i < sizeof(*vertex); ++i)
            assert(bytes[i] == 0);
        memset(bytes + 32, 0xcc, sizeof(*vertex) - 32);
        vertex->color.argb1 ^= index;
    }
    else {
        vertex->textured.argb1 ^= index;
        vertex->textured.u1 += 0.25f;
    }
    return 0;
}

static int prepare_invalid_two(const pvr_chunk_render_state_t *state,
    uint16_t index, const pvr_deform_vertex_t *deformation,
    pvr_geometry_vertex_format_t format, pvr_chunk_two_volume_vertex_t *vertex,
    void *data) {
    (void)state; (void)index; (void)deformation; (void)format; (void)data;
    vertex->color.x = NAN;
    return 0;
}

static void test_admitted_two(const pvr_chunk_two_volume_cache_t *cache) {
    pvr_chunk_two_volume_cache_draw_t draw, unchanged;
    pvr_chunk_two_volume_cache_t malformed = *cache;
    alignas(32) unsigned char checked[3 * 64 + 32], admitted[3 * 64 + 32];
    alignas(32) pvr_chunk_two_volume_vertex_t workspace[3];
    alignas(32) matrix_t matrix;
    pvr_geometry_vertex_sink_t sink;
    pvr_chunk_cache_result_t expected, result;
    callback_state_t callbacks, expected_callbacks;

    memset(&draw, 0x5a, sizeof(draw));
    memcpy(&unchanged, &draw, sizeof(draw));
    malformed.vertex_size = cache->vertex_size == 32 ? 64 : 32;
    assert(pvr_chunk_model_two_volume_cache_draw_prepare(&malformed, &draw) == -1);
    assert(!memcmp(&draw, &unchanged, sizeof(draw)));
    assert(pvr_chunk_model_two_volume_cache_draw_prepare(cache, NULL) == -1);
    assert(pvr_chunk_model_two_volume_cache_draw_prepare(cache,
        (pvr_chunk_two_volume_cache_draw_t *)(void *)cache->storage) == -1);
    assert(pvr_chunk_model_two_volume_cache_draw_prepare(cache, &draw) == 0);
    identity(&matrix);
    matrix[0][0] = 2;
    matrix[3][0] = 3;
    matrix[0][3] = 0.25f;
    for(unsigned mask = 0; mask < 8; ++mask) {
        pvr_chunk_cache_begin_strip_t begin = mask & 1 ? begin_two_volume : NULL;
        pvr_chunk_cache_resolve_vertex_t resolve = mask & 2 ? resolve_vertex : NULL;
        pvr_chunk_cache_prepare_two_volume_vertex_t prepare =
            mask & 4 ? prepare_admitted_two : NULL;
        memset(checked, 0x5a, sizeof(checked));
        memset(admitted, 0x5a, sizeof(admitted));
        memset(workspace, 0x6b, sizeof(workspace));
        memset(&callbacks, 0, sizeof(callbacks));
        callbacks.fail_index = UINT16_MAX;
        expected_callbacks = callbacks;
        assert(pvr_geometry_vertex_sink_init_memory(&sink, cache->format,
                                                     checked, 3) == 0);
        assert(pvr_chunk_model_two_volume_cache_emit(cache, &matrix, &sink,
            workspace, 3, begin, resolve, prepare, &expected_callbacks, &expected) == 0);
        assert(pvr_geometry_vertex_sink_init_memory(&sink, cache->format,
                                                     admitted, 3) == 0);
        assert(pvr_chunk_model_two_volume_cache_draw_emit(&draw, &matrix, &sink,
            workspace, 3, NULL, begin, resolve, prepare, &callbacks, &result) == 0);
        assert(!memcmp(checked, admitted, sizeof(checked)));
        assert(!memcmp(&expected, &result, sizeof(result)));
        assert(!memcmp(&callbacks, &expected_callbacks, sizeof(callbacks)));
        for(size_t i = 3 * cache->vertex_size; i < sizeof(admitted); ++i)
            assert(admitted[i] == 0x5a);
        for(size_t i = 3 * cache->vertex_size; i < sizeof(workspace); ++i)
            assert(((unsigned char *)workspace)[i] == 0x6b);
    }
    for(int decision = -1; decision <= 0; ++decision) {
        memset(&callbacks, 0, sizeof(callbacks));
        callbacks.filter_result = decision;
        assert(pvr_geometry_vertex_sink_init_memory(&sink, cache->format,
                                                     admitted, 3) == 0);
        assert(pvr_chunk_model_two_volume_cache_draw_emit(&draw, &matrix, &sink,
            workspace, 3, filter_strip, begin_two_volume, resolve_vertex,
            prepare_admitted_two, &callbacks, &result) == decision);
        assert(!sink.emitted_vertices && !callbacks.begins &&
               !callbacks.resolves && !callbacks.prepares);
        assert(result.skipped_strips == (decision == 0 ? 1u : 0u));
    }
    for(unsigned failure = 0; failure < 7; ++failure) {
        memset(admitted, 0x5a, sizeof(admitted));
        memcpy(checked, admitted, sizeof(checked));
        memset(&callbacks, 0, sizeof(callbacks));
        callbacks.fail_index = 1;
        identity(&matrix);
        if(failure == 2) matrix[3][3] = 0;
        if(failure == 3) matrix[0][0] = NAN;
        assert(pvr_geometry_vertex_sink_init_memory(&sink, cache->format,
                                                     admitted, 3) == 0);
        if(failure == 6)
            sink.format = cache->format == PVR_GEOMETRY_VERTEX_TWO_VOLUME_COLOR ?
                PVR_GEOMETRY_VERTEX_TWO_VOLUME_TEXTURED : PVR_GEOMETRY_VERTEX_TWO_VOLUME_COLOR;
        errno = 0;
        assert(pvr_chunk_model_two_volume_cache_draw_emit(&draw, &matrix, &sink,
            workspace, failure == 4 ? 2 : 3, NULL, begin_two_volume,
            failure == 0 ? resolve_invalid : failure == 5 ? resolve_vertex : NULL,
            failure == 1 ? prepare_invalid_two : NULL, &callbacks, &result) == -1);
        assert(errno == (failure == 4 ? ENOSPC : failure == 5 ? ECANCELED :
                        failure == 6 ? EINVAL : EDOM));
        assert(!sink.emitted_vertices && !result.emitted_vertices && !callbacks.begins);
        assert(!memcmp(checked, admitted, sizeof(checked)));
    }
    identity(&matrix);
    assert(pvr_geometry_vertex_sink_init_memory(&sink, cache->format, workspace, 3) == 0);
    assert(pvr_chunk_model_two_volume_cache_draw_emit(&draw, &matrix, &sink,
        workspace, 3, NULL, NULL, NULL, NULL, NULL, &result) == -1 && errno == EINVAL);
    assert(pvr_chunk_model_two_volume_cache_draw_emit(NULL, &matrix, &sink,
        workspace, 3, NULL, NULL, NULL, NULL, NULL, &result) == -1 && errno == EINVAL);
    {
        alignas(32) unsigned char storage[2048];
        pvr_chunk_two_volume_cache_t bad = *cache;
        assert(cache->storage_bytes <= sizeof(storage));
        memcpy(storage, cache->storage, cache->storage_bytes);
        bad.storage = storage;
#define REBASE_TWO(member, type) bad.member = (const type *)(const void *)(storage + \
            ((const unsigned char *)cache->member - (const unsigned char *)cache->storage))
        REBASE_TWO(strips, pvr_chunk_cached_strip_t);
        REBASE_TWO(vertices, void);
        REBASE_TWO(deform_vertices, pvr_deform_vertex_t);
        REBASE_TWO(source_indices, uint16_t);
#undef REBASE_TWO
        pvr_deform_vertex_t *deformation = (pvr_deform_vertex_t *)(void *)bad.deform_vertices;
        deformation[1].normal.x = NAN;
        unchanged = draw;
        assert(pvr_chunk_model_two_volume_cache_draw_prepare(&bad, &draw) == -1 && errno == EDOM);
        assert(!memcmp(&draw, &unchanged, sizeof(draw)));
    }
}

static void test_two_volume_cache(void) {
    pvr_chunk_model_t model = make_model(
        two_volume_textured_polygons,
        sizeof(two_volume_textured_polygons) /
        sizeof(two_volume_textured_polygons[0]));
    pvr_chunk_model_view_t view;
    pvr_chunk_vertex_index_entry_t plan_entries[256];
    pvr_chunk_model_plan_t plan;
    pvr_chunk_two_volume_cache_requirements_t requirements;
    alignas(32) uint8_t storage[2048];
    pvr_chunk_two_volume_cache_t cache;
    alignas(8) matrix_t matrix;
    alignas(32) pvr_chunk_two_volume_vertex_t workspace[3];
    alignas(32) pvr_vertex_tpcm_t output[3];
    alignas(32) pvr_vertex_pcm_t color_output[3];
    pvr_geometry_vertex_sink_t sink;
    pvr_chunk_cache_result_t result;
    callback_state_t callbacks = { 0 };

    assert(pvr_chunk_model_open(&model, &view) == 0);
    assert(pvr_chunk_model_plan_build(&view, plan_entries, 256, &plan) == 0);
    assert(pvr_chunk_model_two_volume_cache_query(
        &plan, &requirements) == 0);
    assert(requirements.alignment == 32);
    assert(requirements.format ==
           PVR_GEOMETRY_VERTEX_TWO_VOLUME_TEXTURED);
    assert(requirements.vertex_size == sizeof(pvr_vertex_tpcm_t));
    assert(requirements.strip_count == 1 &&
           requirements.vertex_count == 3);
    assert(requirements.bytes <= sizeof(storage));

    assert(pvr_chunk_model_two_volume_cache_build(
        &plan, storage, sizeof(storage), build_two_volume_vertex,
        &callbacks, &cache) == 0);
    assert(callbacks.prepares == 3);
    assert(cache.vertex_size == sizeof(pvr_vertex_tpcm_t));
    assert(cache.strips[0].minimum.x == 0.0f &&
           cache.strips[0].maximum.x == 2.0f);
    assert(cache.source_indices[0] == 1 && cache.source_indices[1] == 0 &&
           cache.source_indices[2] == 2);
    test_two_volume_cooked_section(&cache);

    test_admitted_two(&cache);

    identity(&matrix);
    memset(&callbacks, 0, sizeof(callbacks));
    callbacks.fail_index = UINT16_MAX;
    callbacks.filter_result = 0;
    assert(pvr_geometry_vertex_sink_init_memory(
        &sink, cache.format, output, 3) == 0);
    assert(pvr_chunk_model_two_volume_cache_emit_filtered(
        &cache, &matrix, &sink, workspace, 3, filter_strip,
        begin_two_volume, resolve_vertex,
        prepare_cached_two_volume_vertex, &callbacks, &result) == 0);
    assert(result.emitted_vertices == 0 && result.skipped_vertices == 3);
    assert(callbacks.filters == 1 && callbacks.begins == 0 &&
           callbacks.resolves == 0 && callbacks.prepares == 0);

    memset(&callbacks, 0, sizeof(callbacks));
    callbacks.fail_index = UINT16_MAX;
    assert(pvr_geometry_vertex_sink_init_memory(
        &sink, cache.format, output, 3) == 0);
    assert(pvr_chunk_model_two_volume_cache_emit(
        &cache, &matrix, &sink, workspace, 3, begin_two_volume,
        resolve_vertex, prepare_cached_two_volume_vertex,
        &callbacks, &result) == 0);
    assert(result.emitted_strips == 1 && result.emitted_vertices == 3);
    assert(callbacks.begins == 1 && callbacks.resolves == 3 &&
           callbacks.prepares == 3);
    assert(output[0].x == 11.0f && output[1].x == 10.0f &&
           output[2].x == 12.0f);
    assert(output[0].u0 == 0.5f);
    assert(output[0].u1 == 0.25f);
    assert(output[0].argb0 == UINT32_C(0xff000001));
    assert(output[0].oargb1 == (UINT32_C(0xff040506) ^ 1u));
    assert(output[2].flags == PVR_CMD_VERTEX_EOL);

    test_two_volume_toon(&cache);

    model = make_model(two_volume_color_polygons,
                       sizeof(two_volume_color_polygons) /
                       sizeof(two_volume_color_polygons[0]));
    assert(pvr_chunk_model_open(&model, &view) == 0);
    assert(pvr_chunk_model_plan_build(&view, plan_entries, 256, &plan) == 0);
    assert(pvr_chunk_model_two_volume_cache_query(
        &plan, &requirements) == 0);
    assert(requirements.format == PVR_GEOMETRY_VERTEX_TWO_VOLUME_COLOR);
    assert(requirements.vertex_size == sizeof(pvr_vertex_pcm_t));
    assert(pvr_chunk_model_two_volume_cache_build(
        &plan, storage, sizeof(storage), NULL, NULL, &cache) == 0);
    assert(cache.vertex_size == sizeof(pvr_vertex_pcm_t));
    test_admitted_two(&cache);
    memset(&callbacks, 0, sizeof(callbacks));
    callbacks.fail_index = UINT16_MAX;
    assert(pvr_geometry_vertex_sink_init_memory(
        &sink, cache.format, color_output, 3) == 0);
    assert(pvr_chunk_model_two_volume_cache_emit(
        &cache, &matrix, &sink, workspace, 3, begin_two_volume,
        resolve_vertex, NULL, &callbacks, &result) == 0);
    assert(color_output[0].x == 10.0f && color_output[1].x == 11.0f &&
           color_output[2].x == 12.0f);
    assert(color_output[0].argb0 == UINT32_C(0xff112233));
    assert(color_output[0].argb1 == UINT32_C(0xff445566));
    assert(color_output[2].flags == PVR_CMD_VERTEX_EOL);
}

typedef struct modifier_failure {
    size_t calls, fail_at;
    unsigned mode;
} modifier_failure_t;

static int prepare_modifier_failure(
    const uint16_t indices[3], const pvr_deform_vertex_t deformations[3],
    const uint16_t *words, size_t word_count,
    pvr_modifier_vol_t *triangle, void *data) {
    modifier_failure_t *failure = data;
    (void)indices;
    (void)deformations;
    (void)words;
    (void)word_count;
    if(failure->calls++ != failure->fail_at)
        return 0;
    switch(failure->mode) {
        case 0: triangle->ax = NAN; break;
        case 1: triangle->by = NAN; break;
        case 2: triangle->cz = NAN; break;
        case 3: triangle->az = -1.0f; break;
        case 4: triangle->bz = -1.0f; break;
        case 5: triangle->cz = -1.0f; break;
        default: errno = ECANCELED; return -1;
    }
    return 0;
}

static void test_admitted_modifier_cache(pvr_chunk_modifier_cache_t *cache) {
    pvr_chunk_modifier_cache_draw_t draw, untouched;
    pvr_chunk_modifier_config_t config = {
        PVR_LIST_OP_MOD, PVR_CULLING_NONE, PVR_MODIFIER_INCLUDE_LAST_POLY
    };
    alignas(8) matrix_t matrix;
    alignas(32) pvr_modifier_vol_t workspace[2];
    alignas(32) pvr_modifier_vol_t output[2][7];
    pvr_chunk_modifier_cache_result_t result[2];
    pvr_geometry_vertex_sink_t sink;
    pvr_deform_vertex_t *mutable_vertices =
        (pvr_deform_vertex_t *)cache->deform_vertices;
    pvr_chunk_cached_modifier_triangle_t *mutable_triangles =
        (pvr_chunk_cached_modifier_triangle_t *)cache->triangles;

    memset(&draw, 0xa5, sizeof(draw));
    memcpy(&untouched, &draw, sizeof(draw));
    mutable_vertices[17].normal.x = NAN;
    assert(pvr_chunk_model_modifier_cache_draw_prepare(cache, &draw) == -1);
    assert(errno == EDOM && !memcmp(&draw, &untouched, sizeof(draw)));
    mutable_vertices[17].normal.x = 0.0f;
    mutable_triangles[5].final_in_volume = 0;
    assert(pvr_chunk_model_modifier_cache_draw_prepare(cache, &draw) == -1);
    assert(errno == EILSEQ && !memcmp(&draw, &untouched, sizeof(draw)));
    mutable_triangles[5].final_in_volume = 1;
    assert(pvr_chunk_model_modifier_cache_draw_prepare(cache,
        (pvr_chunk_modifier_cache_draw_t *)cache) == -1 && errno == EINVAL);
    assert(pvr_chunk_model_modifier_cache_draw_prepare(cache,
        (pvr_chunk_modifier_cache_draw_t *)cache->storage) == -1 &&
        errno == EINVAL);
    assert(pvr_chunk_model_modifier_cache_draw_prepare(cache, &draw) == 0);

    identity(&matrix);
    matrix[0][0] = 2.0f;
    matrix[1][1] = 3.0f;
    matrix[3][0] = 4.0f;
    matrix[3][1] = 5.0f;
    for(unsigned mask = 0; mask < 4; ++mask) {
        callback_state_t callbacks[2] = { { 0 }, { 0 } };
        memset(output, 0xa5, sizeof(output));
        for(unsigned admitted = 0; admitted < 2; ++admitted) {
            callbacks[admitted].fail_index = UINT16_MAX;
            assert(pvr_geometry_vertex_sink_init_memory(&sink,
                PVR_GEOMETRY_VERTEX_MODIFIER, output[admitted], 6) == 0);
            assert((admitted ? pvr_chunk_model_modifier_cache_draw_emit(
                &draw, &matrix, &config, &sink, workspace + admitted,
                mask & 1 ? resolve_vertex : NULL,
                mask & 2 ? prepare_cached_modifier_triangle : NULL,
                callbacks + admitted, result + admitted) :
                pvr_chunk_model_modifier_cache_emit(cache, &matrix, &config,
                &sink, workspace + admitted,
                mask & 1 ? resolve_vertex : NULL,
                mask & 2 ? prepare_cached_modifier_triangle : NULL,
                callbacks + admitted, result + admitted)) == 0);
            assert(result[admitted].emitted_triangles == 6 &&
                   result[admitted].emitted_volumes == 3);
            assert(callbacks[admitted].resolves == (mask & 1 ? 18u : 0u));
            assert(callbacks[admitted].modifier_calls == (mask & 2 ? 6u : 0u));
            for(size_t i = 0; i < sizeof(output[admitted][6]); ++i)
                assert(((uint8_t *)&output[admitted][6])[i] == 0xa5);
        }
        assert(!memcmp(output[0], output[1], sizeof(output[0])));
        assert(!memcmp(callbacks, callbacks + 1, sizeof(callbacks[0])));
        assert(output[1][0].ax == (mask & 1 ? 24.0f : 4.0f));
        assert(output[1][0].by == 5.0f && output[1][0].cy == 8.0f);
    }

    /* Every corner is independently checked; failing triangles never publish.
       Check both mid-volume and post-volume failure progress and workspace. */
    matrix[2][3] = 1.0f;
    for(size_t fail_at = 0; fail_at < 4; ++fail_at) {
        for(unsigned mode = 0; mode < 7; ++mode) {
            memset(output, 0xa5, sizeof(output));
            for(unsigned admitted = 0; admitted < 2; ++admitted) {
                modifier_failure_t failure = { 0, fail_at, mode };
                assert(pvr_geometry_vertex_sink_init_memory(&sink,
                    PVR_GEOMETRY_VERTEX_MODIFIER, output[admitted], 6) == 0);
                errno = 0;
                assert((admitted ? pvr_chunk_model_modifier_cache_draw_emit(
                    &draw, &matrix, &config, &sink, workspace + admitted,
                    NULL, prepare_modifier_failure, &failure,
                    result + admitted) : pvr_chunk_model_modifier_cache_emit(
                    cache, &matrix, &config, &sink, workspace + admitted,
                    NULL, prepare_modifier_failure, &failure,
                    result + admitted)) == -1);
                assert(errno == (mode == 6 ? ECANCELED : EDOM));
                assert(sink.emitted_vertices == fail_at &&
                       result[admitted].emitted_triangles == fail_at &&
                       result[admitted].emitted_volumes == fail_at / 2);
            }
            assert(!memcmp(output[0], output[1], sizeof(output[0])));
            assert(!memcmp(workspace, workspace + 1, sizeof(workspace[0])));
        }
    }
    identity(&matrix);
    for(unsigned failure = 0; failure < 6; ++failure) {
        callback_state_t callbacks = { 0 };
        assert(pvr_geometry_vertex_sink_init_memory(&sink,
            PVR_GEOMETRY_VERTEX_MODIFIER, output[0], failure == 0 ? 5 : 6) == 0);
        if(failure == 1)
            matrix[0][0] = NAN;
        if(failure == 2)
            config.final_mode = UINT32_MAX;
        errno = 0;
        assert(pvr_chunk_model_modifier_cache_draw_emit(
            failure == 5 ? NULL : &draw, &matrix, &config, &sink,
            failure == 3 ? output[0] : failure == 4 ?
            (pvr_modifier_vol_t *)cache->storage : workspace,
            resolve_vertex, NULL, &callbacks, result) == -1);
        assert(callbacks.resolves == 0 && sink.emitted_vertices == 0 &&
               result[0].emitted_triangles == 0);
        assert(errno == (failure == 0 ? ENOSPC :
                         failure == 1 ? EDOM : EINVAL));
        identity(&matrix);
        config.final_mode = PVR_MODIFIER_INCLUDE_LAST_POLY;
    }
    assert(pvr_geometry_vertex_sink_init_memory(&sink,
        PVR_GEOMETRY_VERTEX_MODIFIER, output[0], 6) == 0);
    assert(pvr_chunk_model_modifier_cache_draw_emit(&draw, &matrix, &config,
        &sink, workspace, resolve_invalid, NULL, NULL, result) == -1);
    assert(errno == EDOM && sink.emitted_vertices == 0);

#ifndef __DREAMCAST__
    for(unsigned exclude = 0; exclude < 2; ++exclude) {
        config.final_mode = exclude ? PVR_MODIFIER_EXCLUDE_LAST_POLY :
                                     PVR_MODIFIER_INCLUDE_LAST_POLY;
        submitted_modifier_count = 0;
        assert(pvr_geometry_vertex_sink_init_current(&sink,
            PVR_GEOMETRY_VERTEX_MODIFIER) == 0);
        assert(pvr_chunk_model_modifier_cache_draw_emit(&draw, &matrix, &config,
            &sink, workspace, NULL, NULL, NULL, result) == 0);
        assert(submitted_modifier_count == 6);
        for(size_t i = 0; i < 6; ++i)
            assert(submitted_modifier_modes[i] ==
                (i & 1 ? config.final_mode : PVR_MODIFIER_OTHER_POLY));
    }
#endif
}

static void test_modifier_cache(void) {
    pvr_chunk_model_t model = {
        modifier_vertices,
        sizeof(modifier_vertices) / sizeof(modifier_vertices[0]),
        modifier_polygons,
        sizeof(modifier_polygons) / sizeof(modifier_polygons[0]),
        { 0.5f, 0.5f, 0.0f }, 1.0f
    };
    pvr_chunk_model_view_t view;
    pvr_chunk_vertex_index_entry_t plan_entries[256];
    pvr_chunk_model_plan_t plan;
    pvr_chunk_modifier_cache_requirements_t requirements;
    alignas(32) uint8_t storage[4096];
    pvr_chunk_modifier_cache_t cache;
    alignas(8) matrix_t matrix;
    pvr_chunk_modifier_config_t config = {
        PVR_LIST_OP_MOD, PVR_CULLING_NONE,
        PVR_MODIFIER_INCLUDE_LAST_POLY
    };
    alignas(32) pvr_modifier_vol_t workspace;
    alignas(32) pvr_modifier_vol_t output[6];
    pvr_geometry_vertex_sink_t sink;
    pvr_chunk_modifier_cache_result_t result;
    callback_state_t callbacks = { 0 };
    pvr_chunk_cached_modifier_triangle_t *mutable_triangles;

    assert(pvr_chunk_model_open(&model, &view) == 0);
    assert(pvr_chunk_model_plan_build(&view, plan_entries, 256, &plan) == 0);
    assert(pvr_chunk_model_modifier_cache_query(
        &plan, &requirements) == 0);
    assert(requirements.alignment == 32);
    assert(requirements.volume_count == 3);
    assert(requirements.triangle_count == 6);
    assert(requirements.corner_count == 18);
    assert(requirements.user_word_count == 4);
    assert(requirements.bytes <= sizeof(storage));

    errno = 0;
    assert(pvr_chunk_model_modifier_cache_build(
        &plan, storage, requirements.bytes - 1u, build_modifier_triangle,
        &callbacks, &cache) == -1);
    assert(errno == ENOSPC && cache.version == 0);
    assert(pvr_chunk_model_modifier_cache_build(
        &plan, storage, sizeof(storage), build_modifier_triangle,
        &callbacks, &cache) == 0);
    assert(callbacks.modifier_calls == 6);
    assert(cache.volume_count == 3 && cache.triangle_count == 6);
    assert(cache.triangles[0].final_in_volume == 0);
    assert(cache.triangles[1].final_in_volume == 1);
    assert(cache.triangles[2].final_in_volume == 0);
    assert(cache.triangles[3].final_in_volume == 1);
    assert(cache.triangles[4].final_in_volume == 0);
    assert(cache.triangles[5].final_in_volume == 1);
    assert(cache.user_words[0] == UINT16_C(0x00aa));
    assert(cache.user_words[1] == UINT16_C(0x00bb));
    assert(cache.user_words[2] == UINT16_C(0x00cc));
    assert(cache.user_words[3] == UINT16_C(0x00dd));
    assert(cache.source_indices[6] == 0 && cache.source_indices[7] == 1 &&
           cache.source_indices[8] == 2);
    assert(cache.source_indices[9] == 2 && cache.source_indices[10] == 1 &&
           cache.source_indices[11] == 3);
    test_modifier_cooked_section(&cache);
    test_admitted_modifier_cache(&cache);

    identity(&matrix);
    memset(&callbacks, 0, sizeof(callbacks));
    callbacks.fail_index = UINT16_MAX;
    assert(pvr_geometry_vertex_sink_init_memory(
        &sink, PVR_GEOMETRY_VERTEX_MODIFIER, output, 6) == 0);
    assert(pvr_chunk_model_modifier_cache_emit(
        &cache, &matrix, &config, &sink, &workspace, resolve_vertex,
        prepare_cached_modifier_triangle, &callbacks, &result) == 0);
    assert(result.emitted_volumes == 3 && result.emitted_triangles == 6);
    assert(callbacks.resolves == 18 && callbacks.modifier_calls == 6);
    assert(output[0].ax == 10.0f && output[0].bx == 11.0f &&
           output[0].cx == 10.0f);
    assert(output[2].ax == 10.0f && output[2].bx == 11.0f &&
           output[2].cy == 1.0f);
    assert(output[3].ax == 10.0f && output[3].ay == 1.0f &&
           output[3].bx == 11.0f && output[3].by == 0.0f);
    assert(output[5].d1 == 5u && output[5].d2 == UINT32_C(0x103));
    assert(output[5].flags == PVR_CMD_VERTEX_EOL);

#ifndef __DREAMCAST__
    submitted_modifier_count = 0;
    assert(pvr_geometry_vertex_sink_init_current(
        &sink, PVR_GEOMETRY_VERTEX_MODIFIER) == 0);
    assert(pvr_chunk_model_modifier_cache_emit(
        &cache, &matrix, &config, &sink, &workspace, NULL,
        NULL, NULL, &result) == 0);
    assert(submitted_modifier_count == 6);
    assert(submitted_modifier_modes[0] == PVR_MODIFIER_OTHER_POLY);
    assert(submitted_modifier_modes[1] == PVR_MODIFIER_INCLUDE_LAST_POLY);
    assert(submitted_modifier_modes[2] == PVR_MODIFIER_OTHER_POLY);
    assert(submitted_modifier_modes[3] == PVR_MODIFIER_INCLUDE_LAST_POLY);
    assert(submitted_modifier_modes[4] == PVR_MODIFIER_OTHER_POLY);
    assert(submitted_modifier_modes[5] == PVR_MODIFIER_INCLUDE_LAST_POLY);
#endif

    memset(&callbacks, 0, sizeof(callbacks));
    callbacks.fail_index = UINT16_MAX;
    assert(pvr_geometry_vertex_sink_init_memory(
        &sink, PVR_GEOMETRY_VERTEX_MODIFIER, output, 5) == 0);
    errno = 0;
    assert(pvr_chunk_model_modifier_cache_emit(
        &cache, &matrix, &config, &sink, &workspace, resolve_vertex,
        NULL, &callbacks, &result) == -1);
    assert(errno == ENOSPC && callbacks.resolves == 0 &&
           result.emitted_triangles == 0 && sink.emitted_vertices == 0);

    memset(&callbacks, 0, sizeof(callbacks));
    callbacks.fail_index = 2;
    assert(pvr_geometry_vertex_sink_init_memory(
        &sink, PVR_GEOMETRY_VERTEX_MODIFIER, output, 6) == 0);
    errno = 0;
    assert(pvr_chunk_model_modifier_cache_emit(
        &cache, &matrix, &config, &sink, &workspace, resolve_vertex,
        NULL, &callbacks, &result) == -1);
    assert(errno == ECANCELED && result.emitted_triangles == 0 &&
           sink.emitted_vertices == 0);

    mutable_triangles =
        (pvr_chunk_cached_modifier_triangle_t *)cache.triangles;
    mutable_triangles[0].final_in_volume = 2;
    assert(pvr_geometry_vertex_sink_init_memory(
        &sink, PVR_GEOMETRY_VERTEX_MODIFIER, output, 6) == 0);
    errno = 0;
    assert(pvr_chunk_model_modifier_cache_emit(
        &cache, &matrix, &config, &sink, &workspace, NULL,
        NULL, NULL, &result) == -1);
    assert(errno == EILSEQ && sink.emitted_vertices == 0);
    mutable_triangles[0].final_in_volume = 0;
}

static void test_reference_normal_cache(void) {
    pvr_chunk_model_t model = make_model(
        reference_normal_polygons,
        sizeof(reference_normal_polygons) /
        sizeof(reference_normal_polygons[0]));
    pvr_chunk_model_view_t view;
    pvr_chunk_model_plan_requirements_t plan_requirements;
    pvr_chunk_vertex_index_entry_t plan_entries[256];
    pvr_chunk_model_plan_t plan;
    pvr_chunk_cache_requirements_t requirements;
    alignas(32) uint8_t storage[1024];
    pvr_chunk_model_cache_t cache;

    assert(pvr_chunk_model_open(&model, &view) == 0);
    assert(pvr_chunk_model_plan_query(&view, &plan_requirements) == 0);
    assert(plan_requirements.vertex_index_entries == 256);
    assert(pvr_chunk_model_plan_build(&view, plan_entries, 256, &plan) == 0);
    assert(pvr_chunk_model_cache_query(&plan, &requirements) == 0);
    assert(requirements.bytes <= sizeof(storage));
    assert(pvr_chunk_model_cache_build(&plan, storage, sizeof(storage),
                                       NULL, NULL, &cache) == 0);
    assert(cache.vertex_count == 3);
    assert(cache.deform_vertices[0].normal.x == 1.0f);
    assert(cache.deform_vertices[0].normal.y == 0.0f);
    assert(cache.deform_vertices[1].normal.y == 1.0f);
    assert(cache.deform_vertices[1].normal.z == 0.0f);
    assert(cache.deform_vertices[2].normal.z == -1.0f);
}

static int uv_skip_first(const pvr_chunk_render_state_t *state,
                         const pvr_chunk_strip_view_t *strip, void *data) {
    (void)state;
    return strip->words != *(const uint16_t **)data;
}

static int uv_policy(const pvr_chunk_render_state_t *state,
                      const pvr_chunk_vertex_attributes_t *va,
                      const pvr_chunk_strip_attributes_t *sa,
                      pvr_vertex_t *vertex, void *data) {
    (void)state;
    (void)va;
    (void)data;
    assert(sa->present & PVR_CHUNK_STRIP_ATTR_UV0);
    assert(sa->uv[0][0] == vertex->u && sa->uv[0][1] == vertex->v);
    vertex->u += 2; /* Stand-in for the layer's affine UV preparation. */
    return 0;
}

static void test_independent_uv(void) {
    static const uint16_t seams[] = {
        PVR_CHUNK_STRIP_INDEX, 9, 2,
        3, 0, 1, 2, 0x8003, 0, 1, 2, 255
    };
    pvr_chunk_model_t model = make_model(seams, sizeof(seams) / sizeof(*seams));
    pvr_chunk_model_view_t view;
    pvr_chunk_vertex_index_entry_t plan_entries[256];
    pvr_chunk_model_plan_t plan;
    pvr_chunk_uv_t uv[] = {{-1, 2}, {3, 4}, {5, 6},
                           {10, 20}, {30, 40}, {50, 60}};
    pvr_chunk_uv_strip_t index[2], saved_index[2];
    pvr_chunk_uv_source_t source, saved_source;
    alignas(32) uint8_t storage[2048];
    pvr_chunk_model_cache_t cache;
    alignas(32) pvr_vertex_t output[6], cached[6], work[3];
    pvr_geometry_sink_t sink;
    alignas(8) matrix_t matrix;
    pvr_frustum_t frustum;
    size_t strips = 77, coordinates = 88;
    assert(pvr_chunk_model_open(&model, &view) == 0);
    assert(pvr_chunk_model_plan_build(&view, plan_entries, 256, &plan) == 0);
    assert(pvr_chunk_uv_source_query(&view, &strips, &coordinates) == 0);
    assert(strips == 2 && coordinates == 6);
    memset(index, 0x5a, sizeof(index));
    memset(&source, 0x5a, sizeof(source));
    memcpy(saved_index, index, sizeof(index));
    memcpy(&saved_source, &source, sizeof(source));
    assert(pvr_chunk_uv_source_init(&view, uv, 5, index, 2, &source) == -1);
    assert(!memcmp(index, saved_index, sizeof(index)));
    assert(!memcmp(&source, &saved_source, sizeof(source)));
    assert(pvr_chunk_uv_source_init(&view, uv, 6, index, 1, &source) == -1);
    assert(errno == ENOSPC);
    uv[5].v = NAN;
    assert(pvr_chunk_uv_source_init(&view, uv, 6, index, 2, &source) == -1);
    assert(errno == EDOM && !memcmp(index, saved_index, sizeof(index)));
    assert(!memcmp(&source, &saved_source, sizeof(source)));
    uv[5].v = 60;
    assert(pvr_chunk_uv_source_init(&view, uv, 6,
        (pvr_chunk_uv_strip_t *)(void *)uv, 2, &source) == -1);
    assert(pvr_chunk_uv_source_init(&view, uv, 6, index, 2,
        (pvr_chunk_uv_source_t *)(void *)index) == -1);
    assert(!memcmp(index, saved_index, sizeof(index)));
    assert(pvr_chunk_uv_source_init(&view, uv, 6, index, 2, &source) == 0);
    assert(index[0].first_uv == 0 && index[1].first_uv == 3);
    identity(&matrix);
    assert(pvr_frustum_init(&frustum, &matrix, -2, -2, 4, 2, .5f, 2) == 0);
    assert(pvr_geometry_sink_init_memory(&sink, output, 6) == 0);
    assert(pvr_chunk_model_emit_uv(&source, NULL, &frustum,
        PVR_CHUNK_CLIP_ASSUME_VISIBLE, &sink, work, 3, NULL, 0,
        NULL, NULL, uv_policy, NULL, NULL) == 0);
    const float expected_u[] = {1, 5, 7, 32, 12, 52};
    const float expected_v[] = {2, 4, 6, 40, 20, 60};
    for(size_t i = 0; i < 6; ++i) {
        assert(output[i].u == expected_u[i] && output[i].v == expected_v[i]);
    }
    assert(output[0].x == output[4].x); /* Same ID, distinct seam UVs. */
    assert(pvr_chunk_model_cache_build_uv(&plan, &source, storage,
        sizeof(storage), uv_policy, NULL, &cache) == 0);
    assert(pvr_geometry_sink_init_memory(&sink, cached, 6) == 0);
    assert(pvr_chunk_model_cache_emit(&cache, &matrix, &sink, work, 3,
        NULL, NULL, NULL, NULL, NULL) == 0);
    assert(!memcmp(output, cached, sizeof(output)));
    /* Filtering must not shift the auxiliary attribute cursor. */
    const uint16_t *first = seams + index[0].word_offset;
    assert(pvr_geometry_sink_init_memory(&sink, cached, 6) == 0);
    assert(pvr_chunk_model_emit_uv(&source, &plan, &frustum,
        PVR_CHUNK_CLIP_ASSUME_VISIBLE, &sink, work, 3, NULL, 0,
        uv_skip_first, NULL, uv_policy, &first, NULL) == 0);
    assert(sink.emitted_vertices == 3);
    assert(!memcmp(output + 3, cached, 3 * sizeof(*cached)));
    assert(pvr_chunk_model_emit_uv(&source, NULL, &frustum,
        PVR_CHUNK_CLIP_ASSUME_VISIBLE, &sink, work, 3, NULL, 0,
        NULL, NULL, NULL, NULL, (pvr_chunk_render_result_t *)(void *)uv) == -1);
    pvr_chunk_model_cache_t before = cache;
    assert(pvr_chunk_model_cache_build_uv(&plan, &source, uv, sizeof(uv),
        NULL, NULL, &cache) == -1);
    assert(!memcmp(&cache, &before, sizeof(cache)));
    /* Ending the binding lifetime cannot invalidate the baked cache. */
    memset(uv, 0, sizeof(uv));
    assert(pvr_geometry_sink_init_memory(&sink, cached, 6) == 0);
    assert(pvr_chunk_model_cache_emit(&cache, &matrix, &sink, work, 3,
        NULL, NULL, NULL, NULL, NULL) == 0);
    assert(!memcmp(output, cached, sizeof(output)));
}

static void test_independent_uv_near_clip(void) {
    static const uint32_t xyz[] = {
        VERTEX_HEADER(PVR_CHUNK_VERTEX_XYZ, 10), 0x00030000,
        0xbe800000, 0, 0x3e800000,
        0x3e800000, 0, 0x3f800000,
        0, 0x3e800000, 0x3f800000, 255
    };
    pvr_chunk_model_t model = make_model(polygons, sizeof(polygons) / 2);
    model.vertex_words = xyz;
    model.vertex_word_count = sizeof(xyz) / 4;
    pvr_chunk_model_view_t view;
    pvr_chunk_uv_t uv[] = {{0, 0}, {3, 0}, {0, 6}};
    pvr_chunk_uv_strip_t index;
    pvr_chunk_uv_source_t source;
    alignas(8) matrix_t matrix;
    pvr_frustum_t frustum;
    alignas(32) pvr_vertex_t work[3], clipped[PVR_FRUSTUM_CLIP_MAX_VERTICES];
    alignas(32) pvr_vertex_t output[PVR_FRUSTUM_CLIP_MAX_VERTICES];
    pvr_geometry_sink_t sink;
    assert(pvr_chunk_model_open(&model, &view) == 0);
    assert(pvr_chunk_uv_source_init(&view, uv, 3, &index, 1, &source) == 0);
    identity(&matrix);
    matrix[2][3] = 1;
    matrix[3][3] = 0; /* Homogeneous W = object Z. */
    assert(pvr_frustum_init(&frustum, &matrix, -4, -4, 4, 4, .5f, 2) == 0);
    assert(pvr_geometry_sink_init_memory(&sink, output,
        PVR_FRUSTUM_CLIP_MAX_VERTICES) == 0);
    assert(pvr_chunk_model_emit_uv(&source, NULL, &frustum, PVR_CHUNK_CLIP_SPLIT,
        &sink, work, 3, clipped, PVR_FRUSTUM_CLIP_MAX_VERTICES,
        NULL, NULL, NULL, NULL, NULL) == 0);
    assert(sink.emitted_vertices > 3);
    unsigned ab = 0, ac = 0;
    for(size_t i = 0; i < sink.emitted_vertices; ++i) {
        if(fabsf(output[i].z - 2) < .0001f) {
            if(fabsf(output[i].u - 1) < .0001f && fabsf(output[i].v) < .0001f)
                ++ab;
            else if(fabsf(output[i].u) < .0001f &&
                    fabsf(output[i].v - 2) < .0001f)
                ++ac;
            else
                assert(0 && "wrong interpolated auxiliary UV");
        }
    }
    assert(ab && ac);
    assert(pvr_geometry_sink_init_memory(&sink, output,
        PVR_FRUSTUM_CLIP_MAX_VERTICES) == 0);
    assert(pvr_chunk_model_emit_uv(&source, NULL, &frustum, PVR_CHUNK_CLIP_DROP,
        &sink, work, 3, NULL, 0, NULL, NULL, NULL, NULL, NULL) == 0);
    assert(sink.emitted_vertices == 0);
}

static int resolve_second_strip_invalid(uint16_t index,
                                        pvr_deform_vertex_t *vertex, void *data) {
    callback_state_t *state = data;
    (void)index;
    if(++state->resolves == 4)
        vertex->normal.z = NAN;
    return 0;
}

static void test_admitted_multistrip(void) {
    uint16_t commands[19];
    pvr_chunk_model_t model;
    pvr_chunk_model_view_t view;
    pvr_chunk_vertex_index_entry_t entries[256];
    pvr_chunk_model_plan_t plan;
    pvr_chunk_model_cache_t cache;
    pvr_chunk_cache_draw_t draw;
    alignas(32) unsigned char storage[2048];
    alignas(32) pvr_vertex_t checked[6], admitted[6], workspace[3];
    alignas(32) matrix_t matrix;
    pvr_geometry_sink_t sink;
    pvr_chunk_cache_result_t expected, result;
    callback_state_t callbacks;

    memcpy(commands, polygons, 11 * sizeof(uint16_t));
    memcpy(commands + 11, polygons + 4, 7 * sizeof(uint16_t));
    commands[18] = 0xff;
    model = make_model(commands, 19);
    assert(pvr_chunk_model_open(&model, &view) == 0);
    assert(pvr_chunk_model_plan_build(&view, entries, 256, &plan) == 0);
    assert(pvr_chunk_model_cache_build(&plan, storage, sizeof(storage),
                                      NULL, NULL, &cache) == 0);
    assert(cache.strip_count == 2);
    assert(pvr_chunk_model_cache_draw_prepare(&cache, &draw) == 0);
    identity(&matrix);
    for(unsigned fail = 0; fail < 2; ++fail) {
        pvr_chunk_cache_resolve_vertex_t resolve = fail ? resolve_second_strip_invalid : NULL;
        memset(checked, 0x5a, sizeof(checked));
        memset(admitted, 0x5a, sizeof(admitted));
        memset(&callbacks, 0, sizeof(callbacks));
        assert(pvr_geometry_sink_init_memory(&sink, checked, 6) == 0);
        assert(pvr_chunk_model_cache_emit(&cache, &matrix, &sink, workspace, 3,
            begin_strip, resolve, NULL, &callbacks, &expected) == (fail ? -1 : 0));
        memset(&callbacks, 0, sizeof(callbacks));
        assert(pvr_geometry_sink_init_memory(&sink, admitted, 6) == 0);
        assert(pvr_chunk_model_cache_draw_emit(&draw, &matrix, &sink, workspace, 3,
            NULL, begin_strip, resolve, NULL, &callbacks, &result) == (fail ? -1 : 0));
        assert(!memcmp(checked, admitted, sizeof(checked)));
        assert(!memcmp(&expected, &result, sizeof(result)));
        assert(result.emitted_strips == (fail ? 1u : 2u));
        assert(sink.emitted_vertices == (fail ? 3u : 6u));
        assert(callbacks.begins == (fail ? 1u : 2u));
    }
}

static void test_admitted_two_multistrip(void) {
    uint16_t commands[100];
    pvr_chunk_model_view_t view;
    pvr_chunk_vertex_index_entry_t entries[256];
    pvr_chunk_model_plan_t plan;
    pvr_chunk_two_volume_cache_t cache;
    pvr_chunk_two_volume_cache_draw_t draw;
    alignas(32) unsigned char storage[4096];
    alignas(32) unsigned char checked[6 * 64 + 32], admitted[6 * 64 + 32];
    alignas(32) pvr_chunk_two_volume_vertex_t workspace[3];
    alignas(32) matrix_t matrix;
    pvr_geometry_vertex_sink_t sink;
    pvr_chunk_cache_result_t expected, result;
    callback_state_t callbacks;

    for(unsigned kind = 0; kind < 2; ++kind) {
        const uint16_t *polys = kind ? two_volume_textured_polygons : two_volume_color_polygons;
        size_t count = kind ? sizeof(two_volume_textured_polygons) / sizeof(*polys) :
                              sizeof(two_volume_color_polygons) / sizeof(*polys);
        assert(2 * count - 1 <= sizeof(commands) / sizeof(*commands));
        memcpy(commands, polys, (count - 1) * sizeof(*polys));
        memcpy(commands + count - 1, polys, count * sizeof(*polys));
        pvr_chunk_model_t model = make_model(commands, 2 * count - 1);
        assert(pvr_chunk_model_open(&model, &view) == 0);
        assert(pvr_chunk_model_plan_build(&view, entries, 256, &plan) == 0);
        assert(pvr_chunk_model_two_volume_cache_build(&plan, storage, sizeof(storage),
                                                      NULL, NULL, &cache) == 0);
        assert(cache.strip_count == 2);
        assert(pvr_chunk_model_two_volume_cache_draw_prepare(&cache, &draw) == 0);
        identity(&matrix);
        for(unsigned fail = 0; fail < 2; ++fail) {
            pvr_chunk_cache_resolve_vertex_t resolve = fail ? resolve_second_strip_invalid : NULL;
            memset(checked, 0x5a, sizeof(checked));
            memset(admitted, 0x5a, sizeof(admitted));
            memset(&callbacks, 0, sizeof(callbacks));
            assert(pvr_geometry_vertex_sink_init_memory(&sink, cache.format, checked, 6) == 0);
            assert(pvr_chunk_model_two_volume_cache_emit(&cache, &matrix, &sink,
                workspace, 3, begin_two_volume, resolve, prepare_admitted_two,
                &callbacks, &expected) == (fail ? -1 : 0));
            memset(&callbacks, 0, sizeof(callbacks));
            assert(pvr_geometry_vertex_sink_init_memory(&sink, cache.format, admitted, 6) == 0);
            assert(pvr_chunk_model_two_volume_cache_draw_emit(&draw, &matrix, &sink,
                workspace, 3, NULL, begin_two_volume, resolve, prepare_admitted_two,
                &callbacks, &result) == (fail ? -1 : 0));
            assert(!memcmp(checked, admitted, sizeof(checked)));
            assert(!memcmp(&expected, &result, sizeof(result)));
            assert(result.emitted_strips == (fail ? 1u : 2u));
            assert(sink.emitted_vertices == (fail ? 3u : 6u));
            assert(callbacks.begins == (fail ? 1u : 2u));
        }
    }
}

int main(void) {
    test_independent_uv();
    test_independent_uv_near_clip();
    pvr_chunk_model_t model =
        make_model(polygons, sizeof(polygons) / sizeof(polygons[0]));
    pvr_chunk_model_view_t view;
    pvr_chunk_model_plan_requirements_t plan_requirements;
    pvr_chunk_vertex_index_entry_t plan_entries[256];
    pvr_chunk_model_plan_t plan;
    pvr_chunk_cache_requirements_t requirements;
    alignas(32) uint8_t storage[1024];
    pvr_chunk_model_cache_t cache;
    alignas(8) matrix_t matrix;
    alignas(32) pvr_vertex_t workspace[3];
    alignas(32) pvr_vertex_t output[3];
    pvr_geometry_sink_t sink;
    pvr_chunk_cache_result_t result;
    callback_state_t callbacks;
    pvr_chunk_model_cache_t malformed;
    pvr_frustum_t frustum;
    pvr_frustum_classification_t classification;

    test_admitted_multistrip();
    test_admitted_two_multistrip();
    assert(pvr_chunk_model_open(&model, &view) == 0);
    assert(pvr_chunk_model_plan_query(&view, &plan_requirements) == 0);
    assert(plan_requirements.vertex_index_entries == 256);
    assert(pvr_chunk_model_plan_build(&view, plan_entries, 256, &plan) == 0);

    assert(pvr_chunk_model_cache_query(&plan, &requirements) == 0);
    assert(requirements.alignment == 32);
    assert(requirements.strip_count == 1);
    assert(requirements.vertex_count == 3);
    assert(requirements.maximum_strip_vertices == 3);
    assert(requirements.vertices_offset % 32u == 0);
    assert(requirements.deform_vertices_offset % 32u == 0);
    assert(requirements.bytes <= sizeof(storage));

    memset(&cache, 0x5a, sizeof(cache));
    errno = 0;
    assert(pvr_chunk_model_cache_build(&plan, storage,
                                       requirements.bytes - 1u,
                                       NULL, NULL, &cache) == -1);
    assert(errno == ENOSPC && cache.version == 0);

    assert(pvr_chunk_model_cache_build(&plan, storage, sizeof(storage),
                                       NULL, NULL, &cache) == 0);
    assert(cache.version == PVR_CHUNK_CACHE_VERSION);
    assert(cache.strip_count == 1 && cache.vertex_count == 3);
    assert(cache.vertices[0].x == 0.0f);
    assert(cache.vertices[1].x == 1.0f);
    assert(cache.vertices[2].x == 2.0f);
    assert(cache.deform_vertices[2].normal.z == 1.0f);
    assert(cache.source_indices[0] == 0);
    assert(cache.source_indices[1] == 1);
    assert(cache.source_indices[2] == 2);
    assert(cache.strips[0].minimum.x == 0.0f);
    assert(cache.strips[0].minimum.y == 0.0f);
    assert(cache.strips[0].minimum.z == 0.0f);
    assert(cache.strips[0].maximum.x == 2.0f);
    assert(cache.strips[0].maximum.y == 0.0f);
    assert(cache.strips[0].maximum.z == 0.0f);

    assert(pvr_chunk_model_cache_validate(&cache) == 0);
    test_ordinary_cooked_section(&cache);
    test_unlit_cooked_section();
    test_cooked_query_replacement();
    assert(toon_draw_fixtures());
    assert(two_volume_toon_fixtures());
    test_toon_cache(&cache);
    test_outline_cache(&cache);
    test_wire_cache(&cache);
    assert(wire_draw_fixtures(&cache));

    identity(&matrix);
    assert(pvr_frustum_init(&frustum, &matrix, -1.0f, -1.0f,
                            3.0f, 1.0f, 0.5f, 2.0f) == 0);
    assert(pvr_chunk_cached_strip_classify(
        cache.strips, &frustum, &classification) == 0);
    assert(classification == PVR_FRUSTUM_INSIDE);
    assert(pvr_frustum_init(&frustum, &matrix, 3.0f, -1.0f,
                            5.0f, 1.0f, 0.5f, 2.0f) == 0);
    assert(pvr_chunk_cached_strip_classify(
        cache.strips, &frustum, &classification) == 0);
    assert(classification == PVR_FRUSTUM_OUTSIDE);

    memset(&callbacks, 0, sizeof(callbacks));
    callbacks.fail_index = UINT16_MAX;
    callbacks.filter_result = 0;
    assert(pvr_geometry_sink_init_memory(&sink, output, 3) == 0);
    assert(pvr_chunk_model_cache_emit_filtered(
        &cache, &matrix, &sink, workspace, 3, filter_strip, begin_strip,
        resolve_vertex, prepare_vertex, &callbacks, &result) == 0);
    assert(result.emitted_strips == 0 && result.emitted_vertices == 0);
    assert(result.skipped_strips == 1 && result.skipped_vertices == 3);
    assert(sink.emitted_vertices == 0);
    assert(callbacks.filters == 1 && callbacks.begins == 0 &&
           callbacks.resolves == 0 && callbacks.prepares == 0);

    memset(&callbacks, 0, sizeof(callbacks));
    callbacks.fail_index = UINT16_MAX;
    callbacks.filter_result = -1;
    assert(pvr_geometry_sink_init_memory(&sink, output, 3) == 0);
    errno = 0;
    assert(pvr_chunk_model_cache_emit_filtered(
        &cache, &matrix, &sink, workspace, 3, filter_strip, NULL,
        resolve_vertex, NULL, &callbacks, &result) == -1);
    assert(errno == ECANCELED && result.emitted_vertices == 0 &&
           result.skipped_vertices == 0 && callbacks.filters == 1 &&
           callbacks.resolves == 0 && sink.emitted_vertices == 0);

    memset(&callbacks, 0, sizeof(callbacks));
    callbacks.fail_index = UINT16_MAX;
    assert(pvr_geometry_sink_init_memory(&sink, output, 3) == 0);
    assert(pvr_chunk_model_cache_emit(&cache, &matrix, &sink,
                                      workspace, 3, begin_strip,
                                      resolve_vertex, prepare_vertex,
                                      &callbacks, &result) == 0);
    assert(result.emitted_strips == 1 && result.emitted_vertices == 3);
    assert(sink.emitted_vertices == 3);
    assert(callbacks.begins == 1 && callbacks.resolves == 3 &&
           callbacks.prepares == 3);
    assert(output[0].x == 10.0f && output[1].x == 11.0f &&
           output[2].x == 12.0f);
    assert(output[0].z == 1.0f);
    assert(output[2].flags == PVR_CMD_VERTEX_EOL);
    assert(output[2].argb == UINT32_C(0xff000002));

    memset(&callbacks, 0, sizeof(callbacks));
    callbacks.fail_index = 1;
    assert(pvr_geometry_sink_init_memory(&sink, output, 3) == 0);
    errno = 0;
    assert(pvr_chunk_model_cache_emit(&cache, &matrix, &sink,
                                      workspace, 3, NULL,
                                      resolve_vertex, NULL,
                                      &callbacks, &result) == -1);
    assert(errno == ECANCELED && result.emitted_vertices == 0 &&
           sink.emitted_vertices == 0);

    malformed = cache;
    ((pvr_chunk_cached_strip_t *)malformed.strips)->reserved = 1;
    errno = 0;
    assert(pvr_geometry_sink_init_memory(&sink, output, 3) == 0);
    assert(pvr_chunk_model_cache_emit(&malformed, &matrix, &sink,
                                      workspace, 3, NULL, NULL, NULL,
                                      NULL, &result) == -1);
    assert(errno == EILSEQ && result.emitted_vertices == 0);
    ((pvr_chunk_cached_strip_t *)malformed.strips)->reserved = 0;

    ((pvr_chunk_cached_strip_t *)malformed.strips)->minimum.x = 3.0f;
    errno = 0;
    assert(pvr_geometry_sink_init_memory(&sink, output, 3) == 0);
    assert(pvr_chunk_model_cache_emit(&malformed, &matrix, &sink,
                                      workspace, 3, NULL, NULL, NULL,
                                      NULL, &result) == -1);
    assert(errno == EILSEQ && result.emitted_vertices == 0);
    ((pvr_chunk_cached_strip_t *)malformed.strips)->minimum.x = 0.0f;

    model = make_model(unsupported_polygons,
                       sizeof(unsupported_polygons) /
                       sizeof(unsupported_polygons[0]));
    assert(pvr_chunk_model_open(&model, &view) == 0);
    assert(pvr_chunk_model_plan_query(&view, &plan_requirements) == 0);
    assert(pvr_chunk_model_plan_build(&view, plan_entries, 256, &plan) == 0);
    errno = 0;
    assert(pvr_chunk_model_cache_query(&plan, &requirements) == -1);
    assert(errno == ENOTSUP && requirements.bytes == 0);

    test_two_volume_cache();
    test_float_uv_caches();
    test_modifier_cache();
    test_reference_normal_cache();
    test_wire_topologies();
    assert(wire_long_draw_fixtures());
    puts("pvr-chunk-cache-test: PASS");
    return 0;
}
