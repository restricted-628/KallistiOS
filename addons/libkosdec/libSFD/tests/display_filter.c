#include <kosdec/sfd_display_filter.h>
#include "display_filter_mock.h"
#include <assert.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>

static vid_mode_t signal_mode = {640, 480, VID_INTERLACE, 2};
vid_mode_t *vid_mode = &signal_mode;
static pvr_pipeline_status_t pipeline;
static vid_display_filter_t hardware = {.dithering = true, .antialiasing = true, .vertical_scale = 0x403};
static unsigned irq_depth, writes, scale_calls;
static bool interrupts, ready = true, reject_update;
static uint32_t weights;

unsigned mock_irq_disable(void) {
    return irq_depth++;
}

void mock_irq_restore(unsigned *saved) {
    assert(irq_depth == *saved + 1);
    irq_depth = *saved;
}

bool irq_inside_int(void) {
    return interrupts;
}

int pvr_get_pipeline_status(pvr_pipeline_status_t *status) {
    assert(irq_depth == 1);
    if(!ready) {
        errno = ENODEV;
        return -1;
    }
    *status = pipeline;
    return 0;
}

int vid_get_display_filter(vid_display_filter_t *filter) {
    assert(irq_depth == 1);
    *filter = hardware;
    return 0;
}

int vid_set_display_filter(const vid_display_filter_t *filter) {
    assert(irq_depth == 1 && filter->dithering == hardware.dithering &&
        filter->antialiasing == hardware.antialiasing);
    if(reject_update) {
        errno = ENOTSUP;
        return -1;
    }
    hardware = *filter;
    ++scale_calls;
    return 0;
}

void mock_pvr_set(unsigned reg, uint32_t value) {
    assert(irq_depth == 1 && reg == PVR_Y_COEFF && value <= UINT16_MAX);
    weights = value;
    ++writes;
}

static void check_modes(void) {
    assert(kosdec_sfd_display_set_filter(KOSDEC_SFD_DISPLAY_FILTER_OFF) == 0);
    assert(hardware.vertical_scale == 0x400 && !irq_depth);
    assert(kosdec_sfd_display_set_filter(KOSDEC_SFD_DISPLAY_FILTER_NORMAL) == 0);
    assert(hardware.vertical_scale == 0x401);
    assert(kosdec_sfd_display_set_filter(KOSDEC_SFD_DISPLAY_FILTER_SQUARE_PIXEL) == 0);
    assert(hardware.vertical_scale == 0x472 && scale_calls == 3);

    signal_mode.flags |= VID_PAL;
    assert(kosdec_sfd_display_set_filter(KOSDEC_SFD_DISPLAY_FILTER_NORMAL) == 0);
    assert(hardware.vertical_scale == 0x401 && scale_calls == 4);
    assert(kosdec_sfd_display_set_filter(KOSDEC_SFD_DISPLAY_FILTER_SQUARE_PIXEL) == 0);
    assert(hardware.vertical_scale == 0x401 && !irq_depth && scale_calls == 4);

    signal_mode.flags = 0;
    assert(kosdec_sfd_display_set_filter(KOSDEC_SFD_DISPLAY_FILTER_OFF) == -1 && errno == ENOTSUP);
    signal_mode.flags = VID_INTERLACE;
    signal_mode.height = 576;
    assert(kosdec_sfd_display_set_filter(KOSDEC_SFD_DISPLAY_FILTER_OFF) == -1 && errno == ENOTSUP);
    signal_mode.height = 480;
    signal_mode.cable_type = CT_VGA;
    assert(kosdec_sfd_display_set_filter(KOSDEC_SFD_DISPLAY_FILTER_OFF) == -1 && errno == ENOTSUP);
    signal_mode.cable_type = 2;
    assert(kosdec_sfd_display_set_filter((enum kosdec_sfd_display_filter)99) == -1 && errno == EINVAL);
    reject_update = true;
    assert(kosdec_sfd_display_set_filter(KOSDEC_SFD_DISPLAY_FILTER_OFF) == -1 && errno == ENOTSUP);
    reject_update = false;
    assert(hardware.vertical_scale == 0x401 && scale_calls == 4 && !irq_depth);
}

static void check_rejected(void) {
    static const pvr_pipeline_status_t busy[] = {
        {.scene_active = 1}, {.render_busy = 1}, {.ta_busy = 1}, {.dma_busy = 1},
        {.display_pending = 1}, {.queued_render_id = 3, .completed_render_id = 2}
    };
    for(unsigned i = 0; i < sizeof(busy) / sizeof(busy[0]); ++i) {
        pipeline = busy[i];
        assert(kosdec_sfd_display_set_filter(KOSDEC_SFD_DISPLAY_FILTER_OFF) == -1 && errno == EBUSY);
        assert(kosdec_sfd_display_set_filter_weights(256, 1.0f) == -1 && errno == EBUSY);
        assert(!irq_depth);
    }
    pipeline = (pvr_pipeline_status_t){.queued_render_id = 8, .completed_render_id = 8};
    ready = false;
    assert(kosdec_sfd_display_set_filter(KOSDEC_SFD_DISPLAY_FILTER_OFF) == -1 && errno == ENODEV);
    ready = true;
    interrupts = true;
    assert(kosdec_sfd_display_set_filter(KOSDEC_SFD_DISPLAY_FILTER_OFF) == -1 && errno == EPERM);
    assert(kosdec_sfd_display_set_filter_weights(256, 1.0f) == -1 && errno == EPERM);
    interrupts = false;

    assert(kosdec_sfd_display_set_filter_weights(0, NAN) == -1 && errno == ERANGE);
    assert(kosdec_sfd_display_set_filter_weights(256, INFINITY) == -1 && errno == ERANGE);
    assert(kosdec_sfd_display_set_filter_weights(INT32_MAX, 4.0f) == -1 && errno == ERANGE);
    assert(kosdec_sfd_display_set_filter_weights(INT32_MIN, 4.001f) == -1 && errno == ERANGE);
    assert(!irq_depth && scale_calls == 4 && !writes);
}

static void check_native_timings(void) {
    static const struct {
        vid_mode_t mode;
        uint16_t normal_scale;
    } cases[] = {
        {{320, 240, VID_PIXELDOUBLE | VID_LINEDOUBLE, 2}, 0x400},
        {{320, 240, VID_PIXELDOUBLE | VID_LINEDOUBLE | VID_PAL, 2}, 0x400},
        {{320, 240, VID_PIXELDOUBLE | VID_LINEDOUBLE, CT_VGA}, 0x400},
        {{640, 480, 0, CT_VGA}, 0x400},
        {{768, 576, VID_INTERLACE | VID_PAL, 2}, 0x401},
    };
    assert(kosdec_sfd_display_set_filter_weights(128, 2.0f) == 0);
    for(unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        signal_mode = cases[i].mode;
        unsigned previous_updates = scale_calls;
        hardware.vertical_scale = 0x403;
        assert(kosdec_sfd_display_set_filter(KOSDEC_SFD_DISPLAY_FILTER_SQUARE_PIXEL) == 0);
        assert(hardware.vertical_scale == 0x403 && scale_calls == previous_updates);
        assert(kosdec_sfd_display_set_filter(KOSDEC_SFD_DISPLAY_FILTER_NORMAL) == 0);
        assert(hardware.vertical_scale == cases[i].normal_scale);
        assert(kosdec_sfd_display_set_filter(KOSDEC_SFD_DISPLAY_FILTER_OFF) == 0);
        assert(hardware.vertical_scale == 0x400 && scale_calls == previous_updates + 2);
        assert(weights == 0x0040 && writes == 1 && !irq_depth);
    }

    unsigned previous_updates = scale_calls;
    signal_mode = (vid_mode_t){320, 240, VID_PIXELDOUBLE, 2};
    assert(kosdec_sfd_display_set_filter(KOSDEC_SFD_DISPLAY_FILTER_NORMAL) == -1 && errno == ENOTSUP);
    signal_mode = (vid_mode_t){768, 576, VID_INTERLACE, 2};
    assert(kosdec_sfd_display_set_filter(KOSDEC_SFD_DISPLAY_FILTER_NORMAL) == -1 && errno == ENOTSUP);
    assert(scale_calls == previous_updates && weights == 0x0040 && writes == 1 && !irq_depth);
}

static unsigned clip(int value) {
    return value < 0 ? 0u : value > 255 ? 255u : (unsigned)value;
}

int main(void) {
    check_modes();
    check_rejected();
    check_native_timings();
    assert(kosdec_sfd_display_set_filter_weights(256, 1.0f) == 0 && weights == 0x8040);
    assert(kosdec_sfd_display_set_filter_weights(128, 2.0f) == 0 && weights == 0x0040);
    assert(kosdec_sfd_display_set_filter_weights(256, -1.0f) == 0 && weights == 0xff00);
    assert(kosdec_sfd_display_set_filter_weights(256, 5.0f) == 0 && weights == 0x00ff);
    assert(kosdec_sfd_display_set_filter_weights(INT32_MAX, -4.0f) == 0 && weights == 0xff00);
    for(int bright = -255; bright <= 256; ++bright) {
        for(int step = -768; step <= 768; ++step) {
            /* These dyadic products are exact in binary32. Validate with integer arithmetic. */
            int outer = (bright * step) / 1024;
            unsigned expected = clip(outer) | (clip(bright - 2 * outer) << 8);
            assert(kosdec_sfd_display_set_filter_weights(bright, (float)step / 256.0f) == 0);
            assert(weights == expected && !irq_depth);
        }
    }
    assert(writes == 6 + 512 * 1537);
    puts("SFD DISPLAY FILTER PASS mode, ownership, packed weights and parameter bounds");
    return 0;
}
