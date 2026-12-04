/* KallistiOS ##version## */
#include <sh4der_kos_scene.h>
#include <sh4der/sh4der_sqsend.h>
#include <errno.h>
#include <string.h>

uint32_t sh4der_kos_receiver_rgb(const sh4der_colour_pal_t *material, uint8_t ambient, uint8_t sun,
                                 const sh4der_psm_raster_t *raster, const float position[3], float bias,
                                 bool pcf) {
    if(raster) {
        float lit = sh4der_psm_raster_lit(raster, position, bias, pcf);
        sun = (uint8_t)(sun * lit + 0.5f);
    }
    return sh4der_colour_eval_one(material, ambient, sun) & 0xffffff;
}

int sh4der_kos_receiver_vertex(const pvr_chunk_render_state_t *state,
                               const pvr_chunk_vertex_attributes_t *attr,
                               const pvr_chunk_strip_attributes_t *strip, pvr_vertex_t *v, void *data) {
    (void)state;
    (void)strip;
    const sh4der_kos_receiver_t *r = data;
    if(!r || !r->rgb || !v || !attr || attr->index >= r->count) {
        errno = EINVAL;
        return -1;
    }
    v->argb = (v->argb & 0xff000000u) | (r->rgb[attr->index] & 0xffffffu);
    return 0;
}

void sh4der_kos_view_shake(sh4der_spark_view_t *view, const sh4der_shake_t *shake) {
    const float cs = shz_cosf(shake->roll), sn = shz_sinf(shake->roll);
    for(unsigned i = 0; i < 3; ++i) {
        float right = view->right[i], up = view->up[i];
        view->eye[i] +=
            right * shake->offset[0] + up * shake->offset[1] + view->fwd[i] * shake->offset[2];
        view->right[i] = right * cs + up * sn;
        view->up[i] = up * cs - right * sn;
    }
}

#define CHECK_FIELD(f) _Static_assert(offsetof(sh4der_sqsend_rec_t, f) == offsetof(pvr_vertex_t, f), #f)
CHECK_FIELD(flags);
CHECK_FIELD(x);
CHECK_FIELD(y);
CHECK_FIELD(z);
CHECK_FIELD(u);
CHECK_FIELD(v);
CHECK_FIELD(argb);
CHECK_FIELD(oargb);
_Static_assert(sizeof(sh4der_sqsend_rec_t) == sizeof(pvr_vertex_t), "TA record");

int sh4der_kos_impact_emit(const sh4der_impact_t *events, const sh4der_spark_view_t *view,
                           const sh4der_spark_screen_t *screen, sh4der_impact_budget_t *budget,
                           unsigned blend, unsigned flat, pvr_geometry_sink_t *sink) {
    if(!events || !view || !screen || !budget || !sink || blend > SH4DER_IMPACT_PUNCH || flat > 2 ||
       !(view->near_z > 0) || !(view->focal_px > 0) || !(screen->focal_y_px > 0)) {
        errno = EINVAL;
        return -1;
    }
    sh4der_impact_iter_t iter = {.blend = blend, .flat = flat};
    sh4der_spark_vtx_t quad[4];
    int count = 0;
    while(sh4der_impact_next(events, view, budget, &iter, quad)) {
        float camera[4][3], xyz[12], uv[8];
        uint32_t argb[4];
        for(unsigned i = 0; i < 4; ++i) {
            camera[i][0] = quad[i].x;
            camera[i][1] = quad[i].y;
            camera[i][2] = quad[i].z;
        }
        if(!sh4der_tri_area_ok(camera[0], camera[1], camera[2], view->near_z, SH4DER_GUARD_MIN_AREA2) ||
           !sh4der_tri_area_ok(camera[1], camera[2], camera[3], view->near_z, SH4DER_GUARD_MIN_AREA2))
            continue;
        for(unsigned i = 0; i < 4; ++i) {
            float iz = shz_invf(quad[i].z);
            xyz[3 * i] = shz_fmaf(quad[i].x * iz, view->focal_px, screen->cx);
            xyz[3 * i + 1] = shz_fmaf(-quad[i].y * iz, screen->focal_y_px, screen->cy);
            xyz[3 * i + 2] = sh4der_spark_depth(screen, iz);
            uv[2 * i] = quad[i].u;
            uv[2 * i + 1] = quad[i].v;
            argb[i] = quad[i].argb;
        }
        sh4der_sqsend_rec_t records[4];
        pvr_vertex_t vertices[4];
        sh4der_sqsend_pack_ground_rec(records, xyz, uv, argb, 4);
        records[3].flags = PVR_CMD_VERTEX_EOL;
        memcpy(vertices, records, sizeof(vertices));
        if(pvr_geometry_sink_emit(sink, vertices, 4) < 0)
            return -1;
        ++count;
    }
    return count;
}
