/* KallistiOS ##version##
   Copyright (C) 2026 Joseph Black. See libsh4der/README.md for dependencies. */
#include <sh4der_kos_chunk.h>
#include <ksma_strips.h>
#include <ksma_planes.h>
#include <sh4der/sh4der_tri_split.h>
#include <ksma_twiddle.h>
#include <errno.h>
#include <math.h>
#include <string.h>

int sh4der_kos_chunk_pal4(pvr_chunk_texture_image_t *image, uint16_t id,
                          unsigned width, unsigned height,
                          const void *src, size_t bytes,
                          void *dst, size_t capacity) {
    uintptr_t a = (uintptr_t)src, b = (uintptr_t)dst;

    if(!image || !src || !dst || (b & 31u) ||
       id > PVR_CHUNK_TEXTURE_IDENTIFIER_MAX ||
       width < 8 || width > 1024 || (width & (width - 1)) ||
       height < 8 || height > 1024 || (height & (height - 1)) ||
       bytes != width * height / 2 || a > UINTPTR_MAX - bytes ||
       b > UINTPTR_MAX - bytes || (a < b + bytes && b < a + bytes)) {
        errno = EINVAL;
        return -1;
    }
    if(capacity < bytes) {
        errno = ENOSPC;
        return -1;
    }
    ksma_twiddle_4bpp(dst, src, width, height);
    *image = (pvr_chunk_texture_image_t){
        .identifier = id, .width = width, .height = height,
        .format = PVR_TXR_SURFACE_PAL4BPP, .layout = PVR_TXR_SURFACE_TWIDDLED,
        .data = dst, .data_size = bytes
    };
    return 0;
}

int sh4der_kos_chunk_cull(const shz_mat4x4_t *view, float focal,
    float half_width, float half_height, float near_z, float far_z,
    const float *bounds, size_t stride, size_t count, uint8_t *reject) {
    if(!view || !isfinite(focal) || focal <= 0 || !isfinite(half_width) ||
       half_width <= 0 || !isfinite(half_height) || half_height <= 0 ||
       !isfinite(near_z) || !isfinite(far_z) || near_z <= 0 || far_z <= near_z ||
       (count && (!bounds || !reject || stride < 16 || ((uintptr_t)bounds | stride) % 4 ||
                  count > SIZE_MAX / stride))) {
        errno = EINVAL;
        return -1;
    }
    if(count) {
        _Alignas(32) shz_mat4x4_t saved;
        _Alignas(32) ksma_planes6_t planes;
        shz_xmtrx_store_4x4(&saved);
        ksma_planes6_from_view(&planes, view, focal, half_width, half_height, near_z, far_z);
        ksma_planes6_load(&planes);
        ksma_planes6_cull_batch(reject, &planes, bounds, stride, count);
        shz_xmtrx_load_4x4(&saved);
    }
    return 0;
}

static uint32_t split_color(uint32_t a, uint32_t b, uint32_t c, float x, float y) {
    uint32_t color = 0;
    for(unsigned k = 0; k < 32; k += 8) {
        float first = (a >> k) & 255u;
        float value = first + (((b >> k) & 255u) - first) * x
                            + (((c >> k) & 255u) - first) * y;
        color |= (uint32_t)(shz_clampf(value, 0, 255) + 0.5f) << k;
    }
    return color;
}

int sh4der_kos_chunk_split(const pvr_vertex_t v[3], unsigned n,
    float *scratch, size_t floats, pvr_vertex_t *out, size_t capacity) {
    if(!v || !scratch || !out || !n || n > SH4DER_TRI_SPLIT_MAX) {
        errno = EINVAL;
        return -1;
    }
    unsigned count = 3 * sh4der_tri_split_count(n);
    if(capacity < count || floats < 3 * count) {
        errno = ENOSPC;
        return -1;
    }
    for(unsigned i = 0; i < 3; ++i) {
        if(!isfinite(v[i].x) || !isfinite(v[i].y) || !isfinite(v[i].z) ||
           v[i].z <= 0 || !isfinite(v[i].u) || !isfinite(v[i].v)) {
            errno = EINVAL;
            return -1;
        }
    }
    /* Split the unit basis once. Use screen weights for position and
       reciprocal-depth weights for all varying attributes. */
    static const float basis[9] = {1,0,0, 0,1,0, 0,0,1};
    sh4der_tri_split_xyz(scratch, basis, n);
    for(unsigned i = 0; i < count; ++i) {
        const float *w = scratch + 3 * i;
        float a = shz_clampf(w[0], 0, 1), b = w[1], c = w[2];
        float z = a * v[0].z + b * v[1].z + c * v[2].z;
        float x = b * v[1].z / z, y = c * v[2].z / z;
        out[i] = (pvr_vertex_t){
            .flags = i % 3 == 2 ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX,
            .x = a * v[0].x + b * v[1].x + c * v[2].x,
            .y = a * v[0].y + b * v[1].y + c * v[2].y,
            .z = z,
            .u = v[0].u + x * (v[1].u - v[0].u) + y * (v[2].u - v[0].u),
            .v = v[0].v + x * (v[1].v - v[0].v) + y * (v[2].v - v[0].v),
            .argb = split_color(v[0].argb, v[1].argb, v[2].argb, x, y),
            .oargb = split_color(v[0].oargb, v[1].oargb, v[2].oargb, x, y)
        };
    }
    return (int)count;
}

static uint32_t color_lerp(uint32_t a, uint32_t b, float t) {
    uint32_t color = 0;
    for(unsigned shift = 0; shift < 32; shift += 8) {
        float lhs = (a >> shift) & 255u, rhs = (b >> shift) & 255u;
        color |= (uint32_t)(lhs + (rhs - lhs) * t + 0.5f) << shift;
    }
    return color;
}

/* KSMA returns the three corners in winding order. Traverse crossing edges
   outside-to-inside for identical arithmetic on shared edges. */
static unsigned near_fan(ksma_strips_t *s, float z, pvr_vertex_t *out) {
    /* The upstream cutter emits both endpoints at exact contact. Keep
       our single-copy rule there, and direct division outside the safe
       range for squaring a crossing edge's depth difference. */
    bool ordinary = true;
    for(unsigned i = 0; i < 3; ++i) {
        float a = s->xf[8 * s->clipped[i] + 2];
        float b = s->xf[8 * s->clipped[(i + 1) % 3] + 2];
        float dz = shz_fabsf(a - b);
        if(a == z || ((a < z) != (b < z) && (dz < 0x1p-62f || dz > 0x1p63f)))
            ordinary = false;
    }
    /* Compact starts the fan at the cut on edge 2->0, if present.
       KSMA emits the first inside vertex before its outgoing cut. Start
       at the last outside vertex or keep the original fan diagonal. */
    if(ordinary && (!s->codes[s->clipped[0]] || s->codes[s->clipped[2]])) {
        if(s->codes[s->clipped[2]]) {
            uint32_t last = s->clipped[2];
            s->clipped[2] = s->clipped[1];
            s->clipped[1] = s->clipped[0];
            s->clipped[0] = last;
        }
        uintptr_t cursor = (uintptr_t)out;
        return ksma_strips_near_clip(s, &cursor, 0, z);
    }
    float poly[4 * 5];
    uint32_t colors[4];
    unsigned n = 0;

    for(unsigned i = 0; i < 3; ++i) {
        unsigned a = s->clipped[(i + 2) % 3], b = s->clipped[i];
        const float *v = s->xf + 8 * b;
        if(s->codes[a] != s->codes[b]) {
            unsigned lo = s->codes[a] ? a : b, hi = lo == a ? b : a;
            const float *l = s->xf + 8 * lo, *h = s->xf + 8 * hi;
            /* An endpoint on the plane is already included exactly once. */
            if(h[2] > z) {
                float t = (z - l[2]) / (h[2] - l[2]);
                for(unsigned k = 0; k < 5; ++k)
                    poly[n * 5 + k] = l[k] + (h[k] - l[k]) * t;
                poly[n * 5 + 2] = z;
                colors[n++] = color_lerp(s->argb[lo], s->argb[hi], t);
            }
        }
        if(!s->codes[b]) {
            memcpy(poly + n * 5, v, 5 * sizeof(float));
            colors[n++] = s->argb[b];
        }
    }
    if(n < 3)
        return 0;
    ksma_strips_fan_send(s, (uintptr_t)out, 0, poly, 5, n, colors, (1u << (n - 2)) - 1);
    return 3 * (n - 2);
}

int sh4der_kos_chunk_capture(const pvr_chunk_cache_draw_t *draw, size_t strip,
                             const sh4der_kos_chunk_camera_t *camera,
                             const point_t *xyz, size_t xyz_count,
                             sh4der_kos_chunk_scratch_t *w,
                             pvr_vertex_t *out, size_t capacity) {
    if(!draw || strip >= draw->cache.strip_count || !camera || !xyz || !w ||
       !out || ((uintptr_t)out & 31u) || !isfinite(camera->near_z) ||
       camera->near_z <= 0 || !isfinite(camera->sx) || !isfinite(camera->sy) ||
       !isfinite(camera->cx) || !isfinite(camera->cy) ||
       !isfinite(camera->zs) || camera->zs <= 0) {
        errno = EINVAL;
        return -1;
    }
    const pvr_chunk_model_cache_t *cache = &draw->cache;
    const pvr_chunk_cached_strip_t *run = &cache->strips[strip];
    size_t n = run->vertex_count, outside = 0;
    if(n < 3 || n > SH4DER_KOS_CHUNK_SHORT_MAX) {
        errno = ENOTSUP;
        return -1;
    }
    const pvr_vertex_t *v = cache->vertices + run->first_vertex;
    ksma_strips_t walk = {
        .xf = w->xf, .codes = w->codes, .argb = w->colors, .oargb = v->oargb,
        .sx = camera->sx, .sy = camera->sy, .cx = camera->cx,
        .cy = camera->cy, .zs = camera->zs, .reject_mask = 1, .clip_mask = 1
    };
    w->indices[0] = (uint16_t)n;
    for(size_t i = 0; i < n; ++i) {
        unsigned index = cache->source_indices[run->first_vertex + i];
        if(index >= xyz_count) {
            errno = ERANGE;
            return -1;
        }
        if(v[i].oargb != walk.oargb) {
            errno = ENOTSUP;
            return -1;
        }
        const point_t *p = &xyz[index];
        float *corner = w->xf + 8 * i;
        corner[0] = p->x;
        corner[1] = p->y;
        corner[2] = p->z;
        corner[3] = v[i].u;
        corner[4] = v[i].v;
        w->colors[i] = v[i].argb;
        w->indices[i + 1] = (uint16_t)i;
        w->codes[i] = p->z < camera->near_z;
        outside += w->codes[i];
    }
    if(outside == n)
        return 0;
    unsigned bound = outside ? 6 * (n - 2) : n;
    if(capacity < bound) {
        errno = ENOSPC;
        return -1;
    }
    /* Two guard vertices keep the walk live through the last triangle.
       Only the real output bound is writable. No direct store-queue calls. */
    ksma_strips_begin(&walk, w->indices, n + 1, bound + 2, 2);
    void *cursor = out;
    for(;;) {
        /* The walk restarts intact runs in index order. An odd restart
           after clipping needs a degenerate prefix for hardware culling.
           At most four vertices start a run, inside the six-per-face bound. */
        pvr_vertex_t *first = cursor;
        int odd_start = walk.odd && walk.next < walk.strip_end &&
                        !w->codes[walk.next[-2]] && !w->codes[walk.next[-1]] &&
                        !w->codes[walk.next[0]];
        if(odd_start)
            cursor = first + 1;
        int clipped = ksma_strips_capture(&walk, &cursor);
        if(odd_start) {
            first[0] = first[1];
            --walk.budget;
        }
        if(!clipped)
            break;
        unsigned emitted = near_fan(&walk, camera->near_z, cursor);
        if(emitted == KSMA_STRIPS_NEAR_NO_ROOM) {
            errno = ENOSPC;
            return -1;
        }
        walk.budget -= emitted;
        cursor = (pvr_vertex_t *)cursor + emitted;
    }
    return (pvr_vertex_t *)cursor - out;
}
