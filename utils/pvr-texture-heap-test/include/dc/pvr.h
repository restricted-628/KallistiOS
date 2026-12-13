#ifndef __DC_PVR_H
#define __DC_PVR_H
#include <stdint.h>
typedef void *pvr_ptr_t;
extern unsigned char host_vram[];
#define PVR_RAM_SIZE (512u * 1024u)
#define PVR_RAM_INT_BASE ((uintptr_t)host_vram)
#define PVR_RAM_INT_TOP (PVR_RAM_INT_BASE + PVR_RAM_SIZE)
#include <dc/pvr/pvr_txr.h>
typedef struct {
    uint64_t id;
    pvr_ptr_t target;
    uint32_t width, height, stride, to_texture;
} pvr_render_ticket_t;
typedef enum {PVR_RENDER_STAGE_RENDERING, PVR_RENDER_STAGE_COMPLETE} pvr_render_stage_t;
int pvr_render_ticket_get_stage(const pvr_render_ticket_t *, pvr_render_stage_t *);
#ifdef TEST_SH4DER_TRANSFER
#include "../../../sh4der-screen-test/include/dc/pvr.h"
typedef uint64_t pvr_render_id_t;
typedef struct {
    bool scene_active, ta_busy, render_busy, dma_busy;
    uint64_t queued_render_id, completed_render_id;
} pvr_pipeline_status_t;
int pvr_get_pipeline_status(pvr_pipeline_status_t *);
#endif
#endif
