/* KallistiOS ##version##
   Copyright (C) 2026 Joseph Black. See libsh4der/README.md for dependencies. */
#include <sh4der_kos_chunk.h>
#include <ksma_strips.h>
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
static unsigned near_fan(const ksma_strips_t *s, float z, pvr_vertex_t *out) {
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
        walk.budget -= emitted;
        cursor = (pvr_vertex_t *)cursor + emitted;
    }
    return (pvr_vertex_t *)cursor - out;
}
