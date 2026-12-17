#ifndef KVX_SCREEN_H
#define KVX_SCREEN_H
#include "wire.h"
#include <kos.h>

typedef struct {
    _Alignas(32) pvr_poly_hdr_t header;
    pvr_vertex_t v[4];
} quad;
typedef struct {
    pvr_poly_cxt_t context;
    quad layer[3], bars[2];
    unsigned flags;
} kvx_screen;

static inline void prepare(kvx_screen *s, pvr_ptr_t texture, unsigned flags) {
    s->flags = flags;
    for(unsigned i = 0; i < 3; ++i) {
        pvr_poly_cxt_t c;
        pvr_poly_cxt_txr(&c, i ? PVR_LIST_TR_POLY : PVR_LIST_OP_POLY,
                         PVR_TXRFMT_YUV422 | PVR_TXRFMT_VQ_ENABLE | PVR_TXRFMT_TWIDDLED,
                         1024, 512, texture, PVR_FILTER_BILINEAR);
        c.gen.culling = PVR_CULLING_NONE;
        c.txr.uv_clamp = PVR_UVCLAMP_UV;
        if(i) {
            c.depth.write = PVR_DEPTHWRITE_DISABLE;
            c.txr.alpha = true; /* Ignore texture alpha; weight by vertex alpha only. */
        }
        else s->context = c;
        quad *q = &s->layer[i];
        pvr_poly_compile(&q->header,&c);
        /* Ordered source-over: 36/255 then 32/255, nearly 1:6:1.
           Half-texel offsets are along Y; no read beyond the coded rows. */
        uint32_t alpha = i == 1 ? 36 : i == 2 ? 32 : 255;
        float shift = i == 1 ? -.5f : i == 2 ? .5f : 0;
        for(int j = 0; j < 4; ++j) {
            q->v[j] = (pvr_vertex_t){
                .flags = j == 3 ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX,
                .x = j&1 ? WIDTH : 0, .y = j&2 ? 464 : 16, .z = 1.f+i,
                .u = (j&1 ? WIDTH-.5f : .5f) / 1024.f,
                .v = ((j&2 ? HEIGHT-.5f : .5f) + shift) / 512.f,
                .argb = alpha<<24 | 0xffffff
            };
        }
    }
    if(flags & KVX_BACKGROUND) {
        /* The plane extends over the scanout; explicitly mask both margins. */
        pvr_poly_cxt_t c;
        pvr_poly_cxt_col(&c,PVR_LIST_OP_POLY);
        c.gen.culling = PVR_CULLING_NONE;
        for(int i=0; i<2; i++) {
            pvr_poly_compile(&s->bars[i].header,&c);
            for(int j=0; j<4; j++) {
                s->bars[i].v[j] = (pvr_vertex_t){
                    .flags = j==3 ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX,
                    .x = j&1 ? WIDTH : 0, .y = 464*i + (j&2 ? 16 : 0),
                    .z = 4, .argb = 0xff000000
                };
            }
        }
    }
}

static inline int draw(kvx_screen *s, pvr_render_ticket_t *ticket) {
    int bg = s->flags & KVX_BACKGROUND;
    pvr_scene_begin();
    if(bg && pvr_scene_set_background_texture(&s->context,s->layer[0].v,1.f))
        return -1;
    if(pvr_list_begin(PVR_LIST_OP_POLY) ||
       (bg ? pvr_prim(s->bars,sizeof(s->bars)) : pvr_prim(s->layer,sizeof(quad))) ||
       pvr_list_finish())
        return -1;
    if((s->flags & KVX_SOFT) && (pvr_list_begin(PVR_LIST_TR_POLY) ||
       pvr_prim(s->layer+1,2*sizeof(quad)) || pvr_list_finish()))
        return -1;
    return pvr_scene_finish_tracked(ticket);
}
#endif
