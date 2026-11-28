/* Copyright (C) 2026 Joseph Black */

#include <kosdec/sfd_display_filter.h>
#include <errno.h>

#ifdef MEDIA_SFD_DISPLAY_FILTER_TEST
#include "display_filter_mock.h"
#else
#include <dc/pvr.h>
#include <dc/pvr/pvr_regs.h>
#include <dc/video.h>
#include <kos/irq.h>
#endif

/* The caller holds the IRQ scope through both validation and the write. */
static int render_idle(void) {
    pvr_pipeline_status_t status;
    if(pvr_get_pipeline_status(&status) < 0)
        return -1;
    if(status.scene_active || status.ta_busy || status.render_busy || status.dma_busy ||
       status.display_pending || status.queued_render_id > status.completed_render_id) {
        errno = EBUSY;
        return -1;
    }
    return 0;
}

int kosdec_sfd_display_set_filter(enum kosdec_sfd_display_filter mode) {
    if((unsigned)mode > KOSDEC_SFD_DISPLAY_FILTER_SQUARE_PIXEL) {
        errno = EINVAL;
        return -1;
    }
    if(irq_inside_int()) {
        errno = EPERM;
        return -1;
    }

    irq_disable_scoped();
    if(render_idle() < 0)
        return -1;
    if(!vid_mode) {
        errno = ENOTSUP;
        return -1;
    }

    const unsigned flags = vid_mode->flags;
    const bool vga = vid_mode->cable_type == CT_VGA;
    const bool interlaced = (flags & VID_INTERLACE) != 0;
    const bool standard = vid_mode->width == 640 && vid_mode->height == 480 &&
        (vga != interlaced) && !(flags & (VID_PIXELDOUBLE | VID_LINEDOUBLE));
    const bool low_res = vid_mode->width == 320 && vid_mode->height == 240 &&
        !interlaced && (flags & (VID_PIXELDOUBLE | VID_LINEDOUBLE)) ==
        (VID_PIXELDOUBLE | VID_LINEDOUBLE);
    const bool pal_full_height = vid_mode->width == 768 && vid_mode->height == 576 &&
        !vga && interlaced && (flags & VID_PAL) &&
        !(flags & (VID_PIXELDOUBLE | VID_LINEDOUBLE));
    if(!(standard || low_res || pal_full_height)) {
        errno = ENOTSUP;
        return -1;
    }
    if(mode == KOSDEC_SFD_DISPLAY_FILTER_SQUARE_PIXEL &&
       !(standard && interlaced && !(flags & VID_PAL)))
        return 0;

    vid_display_filter_t filter;
    if(vid_get_display_filter(&filter) < 0)
        return -1;
    /* Double-scan and full-height PAL scanout already use native-sized
       framebuffers. Use the normal PVR initialization scale for this mode. */
    filter.vertical_scale = 0x400;
    if(mode == KOSDEC_SFD_DISPLAY_FILTER_NORMAL && interlaced)
        filter.vertical_scale = 0x401;
    if(mode == KOSDEC_SFD_DISPLAY_FILTER_SQUARE_PIXEL)
        filter.vertical_scale = 0x472;
    return vid_set_display_filter(&filter);
}

static uint32_t clamp_weight(uint32_t signed_word) {
    if(signed_word & UINT32_C(0x80000000))
        return 0;
    return signed_word > 255 ? 255 : signed_word;
}

int kosdec_sfd_display_set_filter_weights(int32_t brightness, float strength) {
    if(irq_inside_int()) {
        errno = EPERM;
        return -1;
    }
    float rate = (float)brightness * strength;
    float weight = rate * 0.25f;
    if(!(weight >= -0x1p31f && weight < 0x1p31f)) {
        errno = ERANGE;
        return -1;
    }

    uint32_t outer = (uint32_t)(int32_t)weight;
    /* Compute the center using the signed hardware word before either clamp. */
    uint32_t center = (uint32_t)brightness - (outer + outer);
    uint32_t packed = clamp_weight(outer) | (clamp_weight(center) << 8);

    irq_disable_scoped();
    if(render_idle() < 0)
        return -1;
    PVR_SET(PVR_Y_COEFF, packed);
    return 0;
}
