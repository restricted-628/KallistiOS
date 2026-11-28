/* Host declarations for the subset used by the buffered scene adapter. */
#ifndef SFD_TEST_PVR_H
#define SFD_TEST_PVR_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef void *pvr_ptr_t;
typedef enum { PVR_LIST_OP_POLY = 0, PVR_LIST_TR_POLY = 2 } pvr_list_t;
typedef enum { PVR_FILTER_NONE, PVR_FILTER_BILINEAR } pvr_filter_mode_t;
typedef enum {
    PVR_BLEND_ZERO = 0, PVR_BLEND_ONE = 1,
    PVR_BLEND_SRCALPHA = 4, PVR_BLEND_INVSRCALPHA = 5
} pvr_blend_mode_t;
typedef enum {
    PVR_RENDER_STAGE_QUEUED, PVR_RENDER_STAGE_REGISTERED,
    PVR_RENDER_STAGE_RENDERING, PVR_RENDER_STAGE_COMPLETE, PVR_RENDER_STAGE_DISPLAYED
} pvr_render_stage_t;

#define PVR_CULLING_NONE 0u
#define PVR_TXRFMT_RGB565 (1u << 27)
#define PVR_TXRFMT_NONTWIDDLED (1u << 26)
#define PVR_TXRFMT_PAL8BPP (6u << 27)
#define PVR_TXRFMT_8BPP_PAL(x) ((x) << 25)
enum { PVR_DEPTHWRITE_DISABLE, PVR_DEPTHWRITE_ENABLE };
enum { PVR_UVCLAMP_NONE, PVR_UVCLAMP_UV };
#define PVR_CMD_VERTEX UINT32_C(0xe0000000)
#define PVR_CMD_VERTEX_EOL UINT32_C(0xf0000000)

typedef struct { uint64_t id; } pvr_render_ticket_t;
typedef struct {
    pvr_list_t list;
    pvr_ptr_t texture;
    pvr_filter_mode_t filter;
    uint32_t format;
    struct { unsigned write; } depth;
    struct { unsigned uv_clamp; } txr;
    struct { unsigned culling; bool specular; } gen;
    struct { pvr_blend_mode_t src, dst; } blend;
} pvr_poly_cxt_t;

typedef struct __attribute__((aligned(32))) {
    pvr_ptr_t texture;
    pvr_blend_mode_t src, dst;
    pvr_filter_mode_t filter;
    uint32_t format;
    bool depth_write, clamped;
} pvr_poly_hdr_t;

typedef struct {
    uint32_t flags;
    float x, y, z, u, v;
    uint32_t argb, oargb;
} pvr_vertex_t;

typedef enum { PVR_TXR_SURFACE_RGB565, PVR_TXR_SURFACE_PAL8BPP } pvr_txr_surface_format_t;
typedef enum { PVR_TXR_SURFACE_LINEAR, PVR_TXR_SURFACE_TWIDDLED } pvr_txr_surface_layout_t;
typedef enum { PVR_TXR_TRANSFER_DMA } pvr_txr_transfer_t;
typedef struct {
    pvr_ptr_t vram;
    pvr_txr_surface_format_t format;
    uint32_t width, height;
} pvr_txr_surface_t;

int pvr_txr_surface_alloc(pvr_txr_surface_t *, uint32_t, uint32_t,
    pvr_txr_surface_format_t, pvr_txr_surface_layout_t, bool);
int pvr_txr_surface_get_texture_address(const pvr_txr_surface_t *, pvr_ptr_t *);
int pvr_txr_surface_upload(const pvr_txr_surface_t *, const void *, size_t, pvr_txr_transfer_t);
void pvr_txr_surface_release(pvr_txr_surface_t *);

void pvr_poly_cxt_txr(pvr_poly_cxt_t *, pvr_list_t, int, int, int, pvr_ptr_t,
    pvr_filter_mode_t);
void pvr_poly_compile(pvr_poly_hdr_t *, const pvr_poly_cxt_t *);
int pvr_list_prim(pvr_list_t, const void *, size_t);
int pvr_set_vertbuf_checked(pvr_list_t, void *, size_t, void **);
int pvr_set_pal_entries(uint32_t, const uint32_t *, size_t);
int pvr_scene_finish_tracked(pvr_render_ticket_t *);
int pvr_render_ticket_get_stage(const pvr_render_ticket_t *, pvr_render_stage_t *);
#endif
