/* Host fixture types for the shared VQ owner, not a KOS API header. */
#ifndef VQ_DC_FIXTURE_PVR_H
#define VQ_DC_FIXTURE_PVR_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef void *pvr_ptr_t;
typedef struct { pvr_ptr_t address; } pvr_txr_surface_t;
typedef struct { uint64_t id; } pvr_render_ticket_t;
typedef enum { PVR_RENDER_STAGE_QUEUED, PVR_RENDER_STAGE_REGISTERED,
               PVR_RENDER_STAGE_RENDERING, PVR_RENDER_STAGE_COMPLETE,
               PVR_RENDER_STAGE_DISPLAYED } pvr_render_stage_t;
enum { PVR_TXR_SURFACE_RGB565 = 1 };
pvr_ptr_t pvr_mem_malloc(size_t bytes);
void pvr_mem_free(pvr_ptr_t ptr);
int pvr_txr_surface_bind_vq(pvr_txr_surface_t *, pvr_ptr_t, size_t,
                           uint32_t, uint32_t, int, uint16_t, bool);
int pvr_txr_surface_get_texture_address(const pvr_txr_surface_t *, pvr_ptr_t *);
uint32_t pvr_txr_surface_pvr_format(const pvr_txr_surface_t *);
int pvr_scene_finish_tracked(pvr_render_ticket_t *);
int pvr_render_ticket_get_stage(const pvr_render_ticket_t *, pvr_render_stage_t *);
#endif
