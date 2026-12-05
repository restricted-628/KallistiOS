/* KallistiOS ##version## */
#include <sh4der_kos_geometry.h>
#include <sh4der/sh4der_guard.h>

#include <errno.h>
#include <limits.h>
#include <math.h>

static const pvr_vertex_t *strip_vertex(const pvr_vertex_t *row0,
                                        const pvr_vertex_t *row1, unsigned i) {
    return (i & 1u ? row1 : row0) + i / 2u;
}

int sh4der_kos_water_strip(const pvr_vertex_t *row0, const pvr_vertex_t *row1,
                           unsigned columns, float min_area2_px,
                           uint8_t *keep, size_t keep_capacity,
                           pvr_vertex_t *out, size_t capacity) {
    if(columns < 2u)
        return 0;
    /* The final vertex index is 2 * columns - 1. */
    if(!row0 || !row1 || !keep || !out || columns > UINT_MAX / 2u ||
       !(min_area2_px > 0.f) || !isfinite(min_area2_px)) {
        errno = EINVAL;
        return -1;
    }
    unsigned triangles = 2u * (columns - 1u);
    if(keep_capacity < triangles) {
        errno = ENOSPC;
        return -1;
    }
    for(unsigned i = 0; i < triangles; ++i) {
        const pvr_vertex_t *a = strip_vertex(row0, row1, i);
        const pvr_vertex_t *b = strip_vertex(row0, row1, i + 1u);
        const pvr_vertex_t *c = strip_vertex(row0, row1, i + 2u);
        keep[i] = sh4der_tri_area_px_ok(a->x, a->y, b->x, b->y, c->x, c->y,
                                        min_area2_px);
    }

    size_t needed = 0;
    unsigned t = 0, first, count;
    while((count = sh4der_strip_run(keep, triangles, &t, &first))) {
        size_t run_vertices = (size_t)count + 2u;
        if(run_vertices > capacity - needed) {
            errno = ENOSPC;
            return -1;
        }
        if(run_vertices > (size_t)INT_MAX - needed) {
            errno = EOVERFLOW;
            return -1;
        }
        needed += run_vertices;
    }

    t = 0;
    size_t n = 0;
    while((count = sh4der_strip_run(keep, triangles, &t, &first))) {
        for(unsigned i = 0; i < count + 2u; ++i) {
            out[n] = *strip_vertex(row0, row1, first + i);
            out[n++].flags = i == count + 1u ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
        }
    }
    return (int)n;
}
