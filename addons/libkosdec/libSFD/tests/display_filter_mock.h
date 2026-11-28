#ifndef SFD_DISPLAY_FILTER_MOCK_H
#define SFD_DISPLAY_FILTER_MOCK_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    unsigned scene_active, ta_busy, render_busy, dma_busy, display_pending;
    uint64_t queued_render_id, completed_render_id;
} pvr_pipeline_status_t;

typedef struct {
    unsigned width, height, flags;
    int cable_type;
} vid_mode_t;

typedef struct {
    bool dithering, antialiasing;
    uint16_t vertical_scale;
} vid_display_filter_t;

enum {
    CT_VGA = 0, VID_INTERLACE = 1, VID_LINEDOUBLE = 2,
    VID_PIXELDOUBLE = 4, VID_PAL = 8, PVR_Y_COEFF = 0x118
};

extern vid_mode_t *vid_mode;
int pvr_get_pipeline_status(pvr_pipeline_status_t *status);
int vid_get_display_filter(vid_display_filter_t *filter);
int vid_set_display_filter(const vid_display_filter_t *filter);
bool irq_inside_int(void);
unsigned mock_irq_disable(void);
void mock_irq_restore(unsigned *saved);
void mock_pvr_set(unsigned reg, uint32_t value);

#define irq_disable_scoped() \
    unsigned irq_guard __attribute__((cleanup(mock_irq_restore))) = mock_irq_disable()
#define PVR_SET(reg, value) mock_pvr_set((reg), (value))
#endif
