/* KallistiOS ##version## */
#ifndef SH4DER_KOS_SCENE_H
#define SH4DER_KOS_SCENE_H
#include <dc/pvr_chunk_render.h>
#include <sh4der/sh4der_colour.h>
#include <sh4der/sh4der_impact.h>
#include <sh4der/sh4der_psm_raster.h>
#include <sh4der/sh4der_viewcull.h>

__BEGIN_DECLS

/* Calculate RGB at preparation time in the shadow map's world coordinates.
   Keep static results with the mesh. Pass NULL for an unshadowed receiver. */
uint32_t sh4der_kos_receiver_rgb(const sh4der_colour_pal_t *material, uint8_t ambient, uint8_t sun,
                                 const sh4der_psm_raster_t *raster, const float position[3], float bias,
                                 bool pcf);

/* Model-indexed colours borrowed for a Compact draw. Only base RGB changes. */
typedef struct sh4der_kos_receiver {
    const uint32_t *rgb;
    size_t count;
} sh4der_kos_receiver_t;
int sh4der_kos_receiver_vertex(const pvr_chunk_render_state_t *state,
                               const pvr_chunk_vertex_attributes_t *attr,
                               const pvr_chunk_strip_attributes_t *strip, pvr_vertex_t *vertex,
                               void *receiver);

/* Apply camera-local translation and roll to a caller-owned copy of an
   orthonormal camera. Use this same view for culling, projection and effects. */
void sh4der_kos_view_shake(sh4der_spark_view_t *view, const sh4der_shake_t *shake);

/* Emit one selected blend/form after the caller has installed its material on
   the corresponding KOS list. Share one budget across all passes of a frame.
   A sink failure can leave earlier quads submitted. Returns quads or -1. */
int sh4der_kos_impact_emit(const sh4der_impact_t *events, const sh4der_spark_view_t *view,
                           const sh4der_spark_screen_t *screen, sh4der_impact_budget_t *budget,
                           unsigned blend, unsigned flat, pvr_geometry_sink_t *sink);
__END_DECLS
#endif
