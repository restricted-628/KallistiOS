/* KallistiOS ##version##
   Copyright (C) 2026 Joseph Black. */
#ifndef KOS_SH4DER_GEOMETRY_H
#define KOS_SH4DER_GEOMETRY_H
#include <dc/pvr_geometry.h>
#include <sh4der/sh4der_bloom.h>
#ifdef __cplusplus
extern "C" {
#endif
#define SH4DER_KOS_BLOOM_VERTICES (SH4DER_BLOOM_TRIS * 3u)
/* All geometry builders require input objects/vectors and output storage to
   be disjoint. No overlap scan is performed on admitted caller buffers.
   Output is unprojected, caller-owned. Use KOS projection/clipping and one
   geometry sink; no headers, submissions, allocations or matrix mutations.
   Return vertex count, or -1/errno without changing output. Mesh is prepared
   by sh4der_bloom_blade; edge/core are finite [0,1] colors. */
int sh4der_kos_bloom_vertices(const sh4der_bloom_mesh_t *mesh,
    const float edge[3], const float core[3], uint8_t alpha,
    pvr_vertex_t *out, size_t capacity);

/* Same posed world space for foot/plane/up/forward. Up is unit length;
   params and vectors meet sh4dow_foot_cone's finite domain. Plane comes from
   the caller's current receiver query, never a stale cached hit. Return 4,
   0 for a rejected surface/height (output untouched), or -1 on capacity/error.
   UVs cover a linear ARGB4444 alpha-mask texture from foot_alpha4444 below.
   Use black RGB, MODULATEALPHA, SRCALPHA/INVSRCALPHA, no depth writes, and
   caller-owned texture lifetime. Plane lift is controlled by params. */
int sh4der_kos_foot_vertices(const sh4dow_foot_t *foot,
    const sh4dow_foot_params_t *params, const float plane[3],
    const float normal[3], const float up[3], const float forward[3],
    uint8_t opacity, pvr_vertex_t *out, size_t capacity);

/* Host/load-time alpha texture bake, row-major black ARGB4444. Side must be
   nonzero; output capacity is in texels. PVR size/layout admission and upload
   are caller responsibilities. Failure leaves output untouched. */
int sh4der_kos_foot_alpha4444(uint16_t *out, size_t capacity, unsigned side);

/* Build guarded strips between two rows of already clipped/projected PVR
   vertices. Each row has columns vertices. min_area2_px is twice the
   minimum screen area (0.5 for the SH4DER water default). Caller buffers
   are disjoint; keep holds 2 * (columns - 1) bytes of scratch. Output
   keeps all vertex attributes except strip commands, and is untouched on
   failure. Returns the vertex count (zero if empty), or -1 with errno.
   Submit with culling disabled: a retained run can start at odd parity.
   This does not compile a header or change any PVR state. */
int sh4der_kos_water_strip(const pvr_vertex_t *row0, const pvr_vertex_t *row1,
                           unsigned columns, float min_area2_px,
                           uint8_t *keep, size_t keep_capacity,
                           pvr_vertex_t *out, size_t capacity);
#ifdef __cplusplus
}
#endif
#endif
