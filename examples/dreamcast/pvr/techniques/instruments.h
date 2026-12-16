/* KallistiOS ##version##
   Procedural geometry for the PVR technique gallery.
   Copyright (C) 2026 Joseph Black
*/
#ifndef EXAMPLE_INSTRUMENTS_H
#define EXAMPLE_INSTRUMENTS_H

#include "../showcase_common.h"

static void header(const pvr_poly_hdr_t *h) {
    assert(pvr_prim(h, sizeof(*h)) == 0);
}

static float saturate(float x) {
    return shz_saturatef(x);
}

static uint32_t rgb(float r, float g, float b) {
    return PVR_PACK_COLOR(1, saturate(r), saturate(g), saturate(b));
}

/* A contiguous strip avoids double blending at subdivision boundaries.
   Split long spans into equal pieces with varying width and opacity. */
static void stroke(float ax, float ay, float bx, float by, float depth,
                   float start, float end, uint32_t tint) {
    shz_vec2_t origin = shz_vec2_init(ax, ay);
    shz_vec2_t delta = shz_vec2_sub(shz_vec2_init(bx, by), origin);
    float length = shz_vec2_magnitude(delta);
    if(length < 0.5f)
        return;

    /* All endpoints are inside the 640x480 canvas. */
    unsigned pieces = 1 + (unsigned)(length / 48);
    alignas(32) pvr_vertex_t strip[2 * 18];
    assert(pieces < 18);
    for(unsigned i = 0; i <= pieces; ++i) {
        float f = (float)i / pieces;
        float k = (start + f * (end - start)) * 0.5f / length;
        shz_vec2_t center = shz_vec2_add(origin, shz_vec2_scale(delta, f));
        shz_vec2_t offset = shz_vec2_scale(shz_vec2_perp_neg(delta), k);
        shz_vec2_t left = shz_vec2_add(center, offset);
        shz_vec2_t right = shz_vec2_sub(center, offset);
        strip[2 * i] = (pvr_vertex_t) {
            .flags = PVR_CMD_VERTEX, .x = left.x, .y = left.y, .z = depth, .argb = tint
        };
        strip[2 * i + 1] = (pvr_vertex_t) {
            .flags = PVR_CMD_VERTEX, .x = right.x, .y = right.y, .z = depth, .argb = tint
        };
    }
    strip[2 * pieces + 1].flags = PVR_CMD_VERTEX_EOL;
    assert(pvr_prim(strip, 2 * (pieces + 1) * sizeof(*strip)) == 0);
}

/* Each object-space point carries its own normal. A retained mesh can
   be instanced repeatedly without evaluating the surface again. */
enum { RINGS = 48, SIDES = 12 };
typedef struct {
    float x, y, z, nx, ny, nz;
} mesh_point_t;

typedef struct {
    mesh_point_t ring[RINGS][SIDES];
} mesh_t;

static mesh_t retained, animated;

static void build_mesh(mesh_t *mesh, float fold) {
    shz_sincos_t section[SIDES];
    for(unsigned j = 0; j < SIDES; ++j)
        section[j] = shz_sincosf(SHZ_F_TAU * j / SIDES);

    for(unsigned i = 0; i < RINGS; ++i) {
        float u = SHZ_F_TAU * i / RINGS;
        shz_sincos_t a = shz_sincosf(u), b = shz_sincosf(3 * u);
        float radius = .67f + .11f * b.cos;
        for(unsigned j = 0; j < SIDES; ++j) {
            shz_sincos_t v = section[j];
            float r = radius + .21f * v.cos;
            /* The centerline moves both radially and along the axis.
               Compensate the normal for both derivatives. */
            float tangent = (.33f * b.sin * v.cos - 3 * fold * b.cos * v.sin) / r;
            float k = shz_inv_sqrtf(1 + tangent * tangent);
            mesh->ring[i][j] = (mesh_point_t) {
                r * a.cos, r * a.sin, fold * b.sin + .21f * v.sin,
                (a.cos * v.cos - a.sin * tangent) * k,
                (a.sin * v.cos + a.cos * tangent) * k, v.sin * k
            };
        }
    }
}

static pvr_poly_hdr_t reflection;
static bool environment;

static void instrument(const mesh_t *m, float x, float y, float size,
                       float spin, float tilt, float light, bool warm) {
    shz_sincos_t a = shz_sincosf(spin), b = shz_sincosf(tilt);
    shz_vec2_t direction = shz_vec2_from_angle(light);
    alignas(32) pvr_vertex_t row[2 * (SIDES + 1)];
    pvr_vertex_t first[SIDES];
    header(environment ? &reflection : &demo_color_header);

    /* Adjacent strips share a ring. Keep the previous ring in the even
       slots and save the first one for the closing strip. */
    for(unsigned i = 0; i <= RINGS; ++i) {
        for(unsigned j = 0; j < SIDES; ++j) {
            if(i)
                row[2 * j] = row[2 * j + 1];
            if(i == RINGS) {
                row[2 * j + 1] = first[j];
                continue;
            }

            const mesh_point_t *p = &m->ring[i][j];
            float py = p->y * b.cos - p->z * b.sin;
            float z = p->z * b.cos + p->y * b.sin;
            float ny = p->ny * b.cos - p->nz * b.sin;
            float nz = p->nz * b.cos + p->ny * b.sin;
            float nx = p->nx * a.cos - ny * a.sin;
            ny = p->nx * a.sin + ny * a.cos;
            float d = shz_vec2_dot(direction, shz_vec2_init(nx, ny));
            float diffuse = .12f + .85f * saturate(.8f * d + .6f * nz);
            float spec = saturate(.447214f * d + .894427f * nz);
            spec *= spec;
            spec *= spec;
            spec *= spec;
            spec *= spec;
            float rim = saturate(.32f - nz);
            float r = (warm ? 1.0f : .06f) * diffuse + spec + rim * .54f;
            float g = (warm ? .45f : .82f) * diffuse + spec;
            float blue = (warm ? .12f : 1.0f) * diffuse + spec + rim;
            float w = 1 / (3.6f - z);
            row[2 * j + 1] = (pvr_vertex_t) {
                .flags = PVR_CMD_VERTEX,
                .x = x + size * 3.6f * w * (p->x * a.cos - py * a.sin),
                .y = y + size * 3.6f * w * (p->x * a.sin + py * a.cos),
                .z = w, .argb = rgb(r, g, blue),
                .u = .5f + .49f * nx, .v = .5f - .49f * ny
            };
        }
        if(!i) {
            for(unsigned j = 0; j < SIDES; ++j)
                first[j] = row[2 * j + 1];
            continue;
        }
        row[2 * SIDES] = row[0];
        row[2 * SIDES + 1] = row[1];
        row[2 * SIDES + 1].flags = PVR_CMD_VERTEX_EOL;
        assert(pvr_prim(row, sizeof(row)) == 0);
    }
}
#endif
