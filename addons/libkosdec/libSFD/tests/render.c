#include "../src/present_internal.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SLOTS = 3, Y_BYTES = 320 * 240, CHROMA_BYTES = 160 * 120 };

enum slot_state { FREE, LOADED, DRAWING };

struct pass_trace {
    char calls[48];
    size_t length;
};

struct probe {
    enum slot_state state[SLOTS];
    size_t picture[SLOTS];
    size_t submitted[8], submitted_count;
    size_t upload_calls, submit_calls, retire_calls;
    enum kosdec_sfd_render_event upload_result, submit_result, retire_result;
    struct kosdec_sfd_display submitted_display[16];
    size_t display_count;
    struct kosdec_sfd_surface_point drawn_corner[8], first_quad[4];
    size_t drawn_points[8];
    size_t surface_count;
    struct pass_trace *trace;
    char title;
    bool retain_contents;
};

static void trace_call(struct probe *probe, char operation) {
    struct pass_trace *trace = probe->trace;
    if(trace) {
        assert(trace->length + 2 < sizeof(trace->calls));
        trace->calls[trace->length++] = operation;
        trace->calls[trace->length++] = probe->title;
        trace->calls[trace->length] = '\0';
    }
}

static enum kosdec_sfd_render_event upload(void *context, size_t slot,
    const struct kosdec_sfd_mpeg_frame *frame) {
    struct probe *probe = context;
    trace_call(probe, 'U');
    ++probe->upload_calls;
    assert(slot < SLOTS && (probe->state[slot] == FREE ||
           (probe->retain_contents && probe->state[slot] == LOADED)));
    assert(frame->y[0] == frame->index && frame->cb[0] == frame->index + 1 &&
           frame->cr[0] == frame->index + 2);
    if(probe->upload_result == KOSDEC_SFD_RENDER_OK) {
        probe->state[slot] = LOADED;
        probe->picture[slot] = frame->index;
    }
    return probe->upload_result;
}

static enum kosdec_sfd_render_event submit(void *context, size_t slot,
    size_t index, bool timed) {
    struct probe *probe = context;
    trace_call(probe, 'D');
    ++probe->submit_calls;
    assert(slot < SLOTS && probe->state[slot] == LOADED);
    assert(probe->picture[slot] == index && timed == (index != 2));
    if(probe->submit_result == KOSDEC_SFD_RENDER_OK ||
       probe->submit_result == KOSDEC_SFD_RENDER_OWNED_ERROR) {
        probe->state[slot] = DRAWING;
        assert(probe->submitted_count < sizeof(probe->submitted) / sizeof(probe->submitted[0]));
        probe->submitted[probe->submitted_count++] = slot;
    }
    return probe->submit_result;
}

static enum kosdec_sfd_render_event retire(void *context, size_t slot) {
    struct probe *probe = context;
    trace_call(probe, 'R');
    ++probe->retire_calls;
    assert(slot < SLOTS && probe->state[slot] == DRAWING);
    if(probe->retire_result == KOSDEC_SFD_RENDER_OK ||
       probe->retire_result == KOSDEC_SFD_RENDER_DROPPED)
        probe->state[slot] = probe->retain_contents ? LOADED : FREE;
    return probe->retire_result;
}

static enum kosdec_sfd_render_event submit_picture(void *context, size_t slot,
    size_t index, bool timed, const struct kosdec_sfd_display *display) {
    struct probe *probe = context;
    assert(probe->display_count < sizeof(probe->submitted_display) /
                                    sizeof(probe->submitted_display[0]));
    probe->submitted_display[probe->display_count++] = *display;
    if(display->visible)
        return submit(context, slot, index, timed);
    assert(probe->state[slot] == LOADED && probe->picture[slot] == index);
    if(!probe->retain_contents)
        probe->state[slot] = FREE;
    return KOSDEC_SFD_RENDER_DROPPED;
}

static enum kosdec_sfd_render_event submit_surfaces(void *context, size_t slot,
    size_t index, bool timed, const struct kosdec_sfd_display *display,
    const struct kosdec_sfd_surface_point *points, size_t count) {
    struct probe *probe = context;
    assert(count >= 4 && count % 4 == 0);
    assert(probe->surface_count < sizeof(probe->drawn_points) / sizeof(probe->drawn_points[0]));
    probe->drawn_points[probe->surface_count] = count;
    probe->drawn_corner[probe->surface_count++] = points[count - 1];
    for(unsigned i = 0; i < 4; ++i)
        probe->first_quad[i] = points[i];
    return submit_picture(context, slot, index, timed, display);
}

static void check_counts(const struct kosdec_sfd_present *present,
    struct kosdec_sfd_render_counts expected) {
    struct kosdec_sfd_render_counts actual;
    assert(kosdec_sfd_present_get_render_counts(present, &actual));
    assert(actual.decoded_waiting == expected.decoded_waiting);
    assert(actual.display_waiting == expected.display_waiting);
    assert(actual.rendering == expected.rendering);
    assert(actual.uploaded == expected.uploaded);
    assert(actual.displayed == expected.displayed);
    assert(kosdec_sfd_present_queued(present) ==
           actual.decoded_waiting + actual.display_waiting + actual.rendering);
}

static enum kosdec_sfd_present_result stage(struct kosdec_sfd_present *present,
    size_t index, bool timed, uint64_t pts) {
    static uint8_t pixels[KOSDEC_SFD_MPEG_FRAME_BYTES];
    pixels[0] = (uint8_t)index;
    pixels[Y_BYTES] = (uint8_t)(index + 1);
    pixels[Y_BYTES + CHROMA_BYTES] = (uint8_t)(index + 2);
    struct kosdec_sfd_mpeg_frame frame = {
        .y = pixels, .cb = pixels + Y_BYTES, .cr = pixels + Y_BYTES + CHROMA_BYTES,
        .index = index, .timing = {.has_pts = timed, .pts = pts}
    };
    return kosdec_sfd_present_stage(present, &frame);
}

static void exercise_queue(void *storage, size_t size) {
    struct kosdec_sfd_present *p = kosdec_sfd_present_init(storage, size, SLOTS);
    struct probe probe = {0};
    struct kosdec_sfd_render_backend backend = {
        .context = &probe, .upload = upload, .submit = submit, .retire = retire
    };
    struct kosdec_sfd_render_counts counts = {.uploaded = 123};
    assert(!kosdec_sfd_present_get_render_counts(p, &counts) && counts.uploaded == 123);
    uint64_t loads = 31;
    assert(!kosdec_sfd_present_get_load_count(p, &loads) && loads == 31);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_INVALID);
    assert(stage(p, 0, true, 0) == KOSDEC_SFD_PRESENT_OK);
    assert(stage(p, 1, true, 3001) == KOSDEC_SFD_PRESENT_OK);
    assert(stage(p, 2, false, 0) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_bind_renderer(p, &backend));
    assert(!kosdec_sfd_present_bind_renderer(p, &backend));
    assert(!kosdec_sfd_present_restart_render(p));
    struct kosdec_sfd_mpeg_frame out = {.index = 111};
    assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_INVALID && out.index == 111);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_INVALID);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_EMPTY);
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_EMPTY);

    assert(kosdec_sfd_present_get_load_count(p, &loads) && loads == 0);
    probe.upload_result = KOSDEC_SFD_RENDER_RETRY;
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_RETRY);
    assert(kosdec_sfd_present_get_load_count(p, &loads) && loads == 1);
    probe.upload_result = KOSDEC_SFD_RENDER_ERROR;
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_RENDER_ERROR);
    assert(kosdec_sfd_present_get_load_count(p, &loads) && loads == 1);
    check_counts(p, (struct kosdec_sfd_render_counts){3, 0, 0, 0, 0});
    probe.upload_result = KOSDEC_SFD_RENDER_OK;
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    check_counts(p, (struct kosdec_sfd_render_counts){1, 2, 0, 2, 0});
    assert(kosdec_sfd_present_get_load_count(p, &loads) && loads == 2);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_NO_CLOCK);
    assert(!probe.submit_calls);
    assert(kosdec_sfd_present_bind_vsync(p, 0, KOSDEC_SFD_VSYNC_VGA, 0));

    probe.submit_result = KOSDEC_SFD_RENDER_RETRY;
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_RETRY);
    probe.submit_result = KOSDEC_SFD_RENDER_ERROR;
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_RENDER_ERROR);
    check_counts(p, (struct kosdec_sfd_render_counts){1, 2, 0, 2, 0});
    probe.submit_result = KOSDEC_SFD_RENDER_OK;
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_observe_vsync(p, true, 2));
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_EARLY);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_EMPTY);

    assert(kosdec_sfd_present_observe_vsync(p, true, 3));
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    check_counts(p, (struct kosdec_sfd_render_counts){0, 1, 2, 3, 0});
    assert(stage(p, 3, true, 0) == KOSDEC_SFD_PRESENT_FULL);
    kosdec_sfd_present_pause(p, true);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_PAUSED);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_PAUSED);

    probe.retire_result = KOSDEC_SFD_RENDER_RETRY;
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_RETRY);
    probe.retire_result = KOSDEC_SFD_RENDER_ERROR;
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_RENDER_ERROR);
    assert(stage(p, 3, true, 0) == KOSDEC_SFD_PRESENT_FULL);
    check_counts(p, (struct kosdec_sfd_render_counts){0, 1, 2, 3, 0});
    probe.retire_result = KOSDEC_SFD_RENDER_OK;
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    check_counts(p, (struct kosdec_sfd_render_counts){0, 1, 1, 3, 1});
    assert(stage(p, 3, true, 0) == KOSDEC_SFD_PRESENT_OK);

    kosdec_sfd_present_pause(p, false);
    assert(kosdec_sfd_present_observe_vsync(p, true, 10));
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.picture[0] == 3);
    assert(kosdec_sfd_present_get_load_count(p, &loads) && loads == 4);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.submitted_count == 3 && probe.submitted[0] == 0 &&
           probe.submitted[1] == 1 && probe.submitted[2] == 2);
    check_counts(p, (struct kosdec_sfd_render_counts){0, 1, 2, 4, 1});

    kosdec_sfd_present_pause(p, true);
    assert(kosdec_sfd_present_stop_render(p) == KOSDEC_SFD_PRESENT_BUSY);
    assert(!kosdec_sfd_present_restart_render(p));
    assert(stage(p, 4, true, 0) == KOSDEC_SFD_PRESENT_BUSY);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_BUSY);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_BUSY);
    probe.retire_result = KOSDEC_SFD_RENDER_DROPPED;
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_stop_render(p) == KOSDEC_SFD_PRESENT_BUSY);
    check_counts(p, (struct kosdec_sfd_render_counts){0, 1, 1, 4, 1});
    probe.retire_result = KOSDEC_SFD_RENDER_OK;
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(!kosdec_sfd_present_restart_render(p));
    check_counts(p, (struct kosdec_sfd_render_counts){0, 1, 0, 4, 2});
    assert(kosdec_sfd_present_stop_render(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_stop_render(p) == KOSDEC_SFD_PRESENT_OK);
    check_counts(p, (struct kosdec_sfd_render_counts){0, 0, 0, 4, 2});

    assert(kosdec_sfd_present_get_load_count(p, &loads) && loads == 4);

    /* The application can now recycle the sole discarded texture. */
    assert(probe.state[0] == LOADED && probe.picture[0] == 3);
    probe.state[0] = FREE;
    assert(kosdec_sfd_present_restart_render(p));
    assert(!kosdec_sfd_present_restart_render(p));
    check_counts(p, (struct kosdec_sfd_render_counts){0, 0, 0, 0, 0});
    assert(kosdec_sfd_present_get_load_count(p, &loads) && loads == 0);
    uint64_t count = 17;
    uint32_t scale = 33;
    assert(!kosdec_sfd_present_get_time(p, &count, &scale) && count == 17 && scale == 33);
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_EMPTY);
    assert(stage(p, 0, true, 39001) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.state[0] == LOADED && probe.picture[0] == 0);
    assert(kosdec_sfd_present_get_load_count(p, &loads) && loads == 1);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_NO_CLOCK);
    assert(kosdec_sfd_present_bind_vsync(p, 36000, KOSDEC_SFD_VSYNC_VGA, 900));
    assert(kosdec_sfd_present_observe_vsync(p, true, 902));
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_EARLY);
    check_counts(p, (struct kosdec_sfd_render_counts){0, 1, 0, 1, 0});
    assert(kosdec_sfd_present_observe_vsync(p, true, 903));
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    check_counts(p, (struct kosdec_sfd_render_counts){0, 0, 1, 1, 0});
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_stop_render(p) == KOSDEC_SFD_PRESENT_OK);
    check_counts(p, (struct kosdec_sfd_render_counts){0, 0, 0, 1, 1});
}

static void exercise_uncertain_submit(void *storage, size_t size) {
    struct kosdec_sfd_present *p = kosdec_sfd_present_init(storage, size, SLOTS);
    struct probe probe = {
        .submit_result = KOSDEC_SFD_RENDER_OWNED_ERROR, .retire_result = KOSDEC_SFD_RENDER_ERROR
    };
    const struct kosdec_sfd_render_backend backend = {
        .context = &probe, .upload = upload, .submit = submit, .retire = retire
    };
    assert(kosdec_sfd_present_set_immediate(p));
    assert(stage(p, 0, true, 999999) == KOSDEC_SFD_PRESENT_OK);
    struct kosdec_sfd_mpeg_frame out;
    assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_FRAME);
    assert(!kosdec_sfd_present_bind_renderer(p, &backend));
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);

    assert(kosdec_sfd_present_bind_renderer(p, &backend));
    assert(stage(p, 1, true, 999999) == KOSDEC_SFD_PRESENT_OK);
    assert(stage(p, 2, false, 0) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_RENDER_ERROR);
    check_counts(p, (struct kosdec_sfd_render_counts){1, 0, 1, 1, 0});
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_BUSY);
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_RENDER_ERROR);
    assert(kosdec_sfd_present_stop_render(p) == KOSDEC_SFD_PRESENT_BUSY);
    probe.retire_result = KOSDEC_SFD_RENDER_DROPPED;
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_stop_render(p) == KOSDEC_SFD_PRESENT_OK);
    check_counts(p, (struct kosdec_sfd_render_counts){0, 0, 0, 1, 0});
    assert(sfd_present_abort_reason(p) == SFD_PRESENT_FAILED);
    assert(kosdec_sfd_present_restart_render(p));
    assert(sfd_present_abort_reason(p) == SFD_PRESENT_NO_ABORT);
    assert(stage(p, 0, false, 0) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_stop_render(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_drained(p));
    assert(sfd_present_abort_reason(p) == SFD_PRESENT_CANCELLED);
}

static void exercise_display(void *storage, size_t size) {
    struct kosdec_sfd_present *p = kosdec_sfd_present_init(storage, size, SLOTS);
    struct probe probe = {0};
    struct kosdec_sfd_render_backend backend = {
        .context = &probe, .upload = upload, .submit = submit, .retire = retire,
        .submit_picture = submit_picture
    };
    struct kosdec_sfd_display display;
    assert(kosdec_sfd_present_get_display(p, &display));
    assert(display.x == 0 && display.y == 0 && display.width == -1 &&
           display.height == -1 && display.depth == 65536 &&
           display.brightness == 224 && display.brightness_offset == 6 &&
           display.visible && !display.bilinear);
    assert(!kosdec_sfd_present_bind_renderer(p, &backend));
    display.brightness = 200;
    assert(kosdec_sfd_present_set_display(p, &display));
    backend.submit = NULL;
    assert(kosdec_sfd_present_bind_renderer(p, &backend));
    assert(kosdec_sfd_present_set_immediate(p));
    for(size_t index = 0; index < SLOTS; ++index) {
        assert(stage(p, index, index != 2, 0) == KOSDEC_SFD_PRESENT_OK);
        assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    }
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    display.visible = false;
    assert(kosdec_sfd_present_set_display(p, &display));
    assert(kosdec_sfd_present_get_display(p, &display) && !display.visible);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.submitted_count == 1 && !probe.submitted_display[1].visible);
    assert(probe.state[0] == DRAWING && probe.state[1] == FREE);

    display = (struct kosdec_sfd_display){
        .x = -16.5f, .y = 20, .width = 192, .height = 144, .depth = 2,
        .brightness = 47, .brightness_offset = 20, .visible = true, .bilinear = true
    };
    assert(kosdec_sfd_present_set_display(p, &display));
    display.width = NAN;
    display.visible = false;
    assert(!kosdec_sfd_present_set_display(p, &display));
    assert(kosdec_sfd_present_get_display(p, &display));
    assert(display.width == 192 && display.visible && display.depth == 2 &&
           display.brightness == 47 && display.brightness_offset == 20);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.display_count == 3 && probe.submitted_count == 2);
    assert(probe.submitted_display[0].depth == 65536 &&
           probe.submitted_display[0].brightness == 200);
    struct kosdec_sfd_display sent = probe.submitted_display[2];
    assert(sent.x == -16.5f && sent.y == 20 && sent.width == 192 && sent.height == 144 &&
           sent.depth == 2 && sent.brightness == 47 && sent.brightness_offset == 20 &&
           sent.visible && sent.bilinear);
    check_counts(p, (struct kosdec_sfd_render_counts){0, 0, 3, 3, 0});
    assert(stage(p, 3, true, 0) == KOSDEC_SFD_PRESENT_FULL);

    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.retire_calls == 1);
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.retire_calls == 1);
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.retire_calls == 2);
    check_counts(p, (struct kosdec_sfd_render_counts){0, 0, 0, 3, 2});
    assert(kosdec_sfd_present_stop_render(p) == KOSDEC_SFD_PRESENT_OK);
    assert(!kosdec_sfd_present_set_display(p, &display));
}

static void check_quantized_surface_color(struct kosdec_sfd_present *p,
    enum kosdec_sfd_surface_color_kind kind) {
    for(unsigned i = 0; i < 256; ++i) {
        const float inside = i == 255 ? 1.0f : (i + 0.5f) / 255.0f;
        const float other = i == 0 ? 1.0f : (255 - i + 0.5f) / 255.0f;
        const struct kosdec_sfd_surface_color input = {inside, other, 1.0f, 0.0f};
        struct kosdec_sfd_surface_point point;
        struct kosdec_sfd_surface_color output;
        const uint32_t packed = (i << 24) | ((255 - i) << 16) | 0xff00u;
        assert(kosdec_sfd_present_set_surface_color(p, 99, kind, &input));
        assert(kosdec_sfd_present_get_surface_point(p, 99, &point));
        assert((kind == KOSDEC_SFD_SURFACE_MODULATION ? point.argb : point.offset_argb) == packed);
        assert(kosdec_sfd_present_get_surface_color(p, 99, kind, &output));
        assert(output.alpha == i / 255.0f && output.red == (255 - i) / 255.0f &&
               output.green == 1.0f && output.blue == 0.0f);
    }
}

static void exercise_surfaces(void *storage, size_t size) {
    struct kosdec_sfd_present *p = kosdec_sfd_present_init(storage, size, SLOTS);
    struct probe probe = {0};
    struct kosdec_sfd_surface_point points[100], replacement[4], point;
    const struct kosdec_sfd_render_backend backend = {
        .context = &probe, .upload = upload, .submit_surfaces = submit_surfaces,
        .retire = retire
    };
    assert(!kosdec_sfd_present_set_surfaces(p, points, sizeof(points), 100));
    assert(kosdec_sfd_present_bind_renderer(p, &backend));
    assert(kosdec_sfd_present_set_immediate(p));
    assert(stage(p, 0, true, 0) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_INVALID);
    assert(!probe.submit_calls);
    assert(!kosdec_sfd_surface_workspace_size(0));
    assert(!kosdec_sfd_surface_workspace_size(6));
    assert(!kosdec_sfd_surface_workspace_size(SIZE_MAX - 3));
    assert(kosdec_sfd_surface_workspace_size(100) == sizeof(points));
    assert(!kosdec_sfd_present_set_surfaces(p, points, sizeof(points) - 1, 100));
    assert(!kosdec_sfd_present_set_surfaces(p, (char *)points + 1, sizeof(points) - 1, 4));
    assert(kosdec_sfd_present_set_surfaces(p, points, sizeof(points), 100));

    struct kosdec_sfd_display display;
    assert(kosdec_sfd_present_get_display(p, &display));
    display.bilinear = true;
    assert(kosdec_sfd_present_set_display(p, &display));
    assert(kosdec_sfd_present_get_surface_point(p, 96, &point));
    assert(point.x == 0 && point.y == 0 && point.image_x == 0 && point.image_y == 0);
    assert(kosdec_sfd_present_get_surface_point(p, 99, &point));
    assert(point.x == 320 && point.y == 240 && point.image_x == 320 && point.image_y == 240);
    assert(point.depth == 65536 && point.argb == 0xffe0e0e0 && point.offset_argb == 0xff060606);

    point = (struct kosdec_sfd_surface_point){
        .x = 455, .y = 190, .depth = 4, .image_x = 283.5f, .image_y = 87.5f,
        .argb = 0x80c0a060, .offset_argb = 0x00204080
    };
    assert(kosdec_sfd_present_set_surface_point(p, 99, &point));
    check_quantized_surface_color(p, KOSDEC_SFD_SURFACE_MODULATION);
    check_quantized_surface_color(p, KOSDEC_SFD_SURFACE_OFFSET);
    assert(kosdec_sfd_present_set_surface_color(p, 99, KOSDEC_SFD_SURFACE_MODULATION,
        &(const struct kosdec_sfd_surface_color){0.5f, 1.0f, 0.0f, 0.75f}));
    assert(kosdec_sfd_present_set_surface_color(p, 99, KOSDEC_SFD_SURFACE_OFFSET,
        &(const struct kosdec_sfd_surface_color){0.0f, 0.25f, 0.5f, 1.0f}));
    const struct kosdec_sfd_surface_color invalid = {0.5f, NAN, 0, 1};
    assert(!kosdec_sfd_present_set_surface_color(p, 99, KOSDEC_SFD_SURFACE_MODULATION, &invalid));
    assert(!kosdec_sfd_present_set_surface_color(p, 99, KOSDEC_SFD_SURFACE_OFFSET,
        &(const struct kosdec_sfd_surface_color){0, 0, 0, 1.01f}));
    assert(!kosdec_sfd_present_set_surface_color(p, 99, 2, &invalid));
    struct kosdec_sfd_surface_color color = {-1, -2, -3, -4};
    assert(!kosdec_sfd_present_get_surface_color(p, 100, KOSDEC_SFD_SURFACE_MODULATION, &color));
    assert(color.alpha == -1 && color.red == -2 && color.green == -3 && color.blue == -4);
    assert(kosdec_sfd_present_get_surface_point(p, 98, &point));
    assert(point.argb == 0xffe0e0e0 && point.offset_argb == 0xff060606);
    assert(kosdec_sfd_present_get_surface_point(p, 99, &point));
    assert(point.x == 455 && point.y == 190 && point.depth == 4 &&
           point.image_x == 283.5f && point.image_y == 87.5f);
    point.depth = INFINITY;
    assert(!kosdec_sfd_present_set_surface_point(p, 99, &point));
    assert(!kosdec_sfd_present_get_surface_point(p, 100, &point) && isinf(point.depth));
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.surface_count == 1 && probe.drawn_points[0] == 100 &&
           probe.drawn_corner[0].depth == 4);
    assert(probe.drawn_corner[0].x == 455 && probe.drawn_corner[0].y == 190 &&
           probe.drawn_corner[0].image_x == 283.5f && probe.drawn_corner[0].image_y == 87.5f);
    assert(probe.drawn_corner[0].argb == 0x7fff00bf && probe.drawn_corner[0].offset_argb == 0x003f7fff);

    assert(!kosdec_sfd_present_set_surfaces(p, replacement, sizeof(replacement), 8));
    assert(kosdec_sfd_present_get_surface_point(p, 99, &point) && point.depth == 4);
    assert(kosdec_sfd_present_set_surfaces(p, replacement, sizeof(replacement), 4));
    assert(!kosdec_sfd_present_get_surface_point(p, 99, &point));
    assert(stage(p, 1, true, 0) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.surface_count == 2 && probe.drawn_points[1] == 4 &&
           probe.drawn_corner[1].image_x == 320 &&
           probe.drawn_corner[1].depth == 65536 && probe.drawn_corner[0].depth == 4);
    assert(kosdec_sfd_present_stop_render(p) == KOSDEC_SFD_PRESENT_BUSY);
    assert(!kosdec_sfd_present_set_surface_point(p, 3, &point));
    assert(!kosdec_sfd_present_set_surface_color(p, 3, KOSDEC_SFD_SURFACE_OFFSET,
        &(const struct kosdec_sfd_surface_color){1, 1, 1, 1}));
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_stop_render(p) == KOSDEC_SFD_PRESENT_OK);
    assert(!kosdec_sfd_present_get_surface_point(p, 3, &point));
    assert(!kosdec_sfd_present_get_surface_color(p, 3, KOSDEC_SFD_SURFACE_OFFSET, &color));
    check_counts(p, (struct kosdec_sfd_render_counts){0, 0, 0, 2, 2});
}

static void exercise_auto_layout(void) {
    static const struct {
        uint16_t width, height, viewport_width, viewport_height;
        struct kosdec_sfd_auto_layout layout;
    } cases[] = {
        {320, 224, 640, 480, {0, 17, 638, 446, 0.25f, 0.25f, 319, 223}},
        {320, 240, 640, 480, {0, 1, 638, 478, 0.25f, 0.25f, 319, 239}},
        {352, 320, 640, 480, {0, 80, 640, 320, 16.25f, 0, 320, 320}},
        {480, 336, 640, 480, {0, 16, 640, 448, 0, 0, 480, 336}},
        {640, 448, 640, 576, {0, 16, 640, 448, 0, 0, 640, 448}},
        {640, 480, 640, 480, {0, 0, 640, 480, 0, 0, 640, 480}},
        {400, 300, 640, 576, {0, 0, 640, 576, 0, 0, 400, 300}},
        {320, 240, 641, 577, {0.5f, 49.5f, 638, 478, 0.25f, 0.25f, 319, 239}},
        {320, 240, 320, 240, {-160, -119, 638, 478, 0.25f, 0.25f, 319, 239}}
    };
    for(size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        struct kosdec_sfd_auto_layout actual;
        assert(kosdec_sfd_layout_auto(cases[i].width, cases[i].height,
            cases[i].viewport_width, cases[i].viewport_height, &actual));
        const struct kosdec_sfd_auto_layout *expected = &cases[i].layout;
        assert(actual.x == expected->x && actual.y == expected->y &&
            actual.width == expected->width && actual.height == expected->height &&
            actual.image_x == expected->image_x && actual.image_y == expected->image_y &&
            actual.image_width == expected->image_width &&
            actual.image_height == expected->image_height);
    }

    struct kosdec_sfd_auto_layout untouched = {.width = 91};
    assert(!kosdec_sfd_layout_auto(0, 240, 640, 480, &untouched));
    assert(!kosdec_sfd_layout_auto(320, 0, 640, 480, &untouched));
    assert(!kosdec_sfd_layout_auto(320, 240, 0, 480, &untouched));
    assert(!kosdec_sfd_layout_auto(320, 240, 640, 0, &untouched));
    assert(!kosdec_sfd_layout_auto(320, 240, 640, 480, NULL));
    assert(untouched.width == 91 && untouched.image_width == 0);
}

static void exercise_draw_modes(void *storage, size_t size) {
    struct kosdec_sfd_present *p = kosdec_sfd_present_init(storage, size, SLOTS);
    struct probe probe = {0};
    const struct kosdec_sfd_render_backend backend = {
        .context = &probe, .upload = upload, .submit_surfaces = submit_surfaces,
        .retire = retire
    };
    struct kosdec_sfd_display display = {
        .x = -12, .y = 16, .width = -1, .height = 92.5f, .depth = 2,
        .brightness = 0, .brightness_offset = 255, .visible = true, .bilinear = true
    };
    assert(!kosdec_sfd_present_set_draw_mode(p, KOSDEC_SFD_DRAW_WINDOW, 640, 480));
    assert(kosdec_sfd_present_bind_renderer(p, &backend));
    assert(kosdec_sfd_present_set_immediate(p));
    assert(kosdec_sfd_present_set_draw_mode(p, KOSDEC_SFD_DRAW_WINDOW, 640, 480));
    struct kosdec_sfd_display defaults;
    assert(kosdec_sfd_present_get_display(p, &defaults) && defaults.bilinear);
    assert(kosdec_sfd_present_set_display(p, &display));
    assert(!kosdec_sfd_present_set_draw_mode(p, KOSDEC_SFD_DRAW_AUTO, 640, 0));
    assert(!kosdec_sfd_present_set_draw_mode(p, KOSDEC_SFD_DRAW_WINDOW, 0, 480));
    assert(!kosdec_sfd_present_set_draw_mode(p, 3, 640, 480));
    assert(stage(p, 0, true, 0) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.drawn_points[0] == 4 && probe.submitted_display[0].bilinear);
    const struct kosdec_sfd_surface_point *q = probe.first_quad;
    assert(q[0].x == -12 && q[0].y == 16 && q[0].image_x == 0 && q[0].image_y == 0);
    assert(q[1].x == 628 && q[1].y == 16 && q[1].image_x == 320 && q[1].image_y == 0);
    assert(q[2].x == -12 && q[2].y == 108.5f && q[2].image_x == 0 && q[2].image_y == 240);
    assert(q[3].x == 628 && q[3].y == 108.5f && q[3].image_x == 320 && q[3].image_y == 240);
    for(unsigned i = 0; i < 4; ++i)
        assert(q[i].depth == 2 && q[i].argb == 0xff000000 && q[i].offset_argb == 0xffffffff);

    struct kosdec_sfd_surface_point custom[4], point;
    assert(kosdec_sfd_present_set_surfaces(p, custom, sizeof(custom), 4));
    assert(kosdec_sfd_present_get_surface_point(p, 3, &point));
    point.x = 123;
    assert(kosdec_sfd_present_set_surface_point(p, 3, &point));
    assert(stage(p, 1, true, 0) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_set_draw_mode(p, KOSDEC_SFD_DRAW_AUTO, 640, 480));
    display.x = display.y = 0;
    display.width = 99;
    display.bilinear = false;
    assert(kosdec_sfd_present_set_display(p, &display));
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    assert(!probe.submitted_display[1].bilinear);
    assert(q[0].x == 0 && q[0].y == 1 && q[0].image_x == 0.25f && q[0].image_y == 0.25f);
    assert(q[3].x == 638 && q[3].y == 479 && q[3].image_x == 319.25f && q[3].image_y == 239.25f);

    assert(stage(p, 2, true, 0) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    display.x = 3;
    display.visible = false;
    assert(kosdec_sfd_present_set_display(p, &display));
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    assert(q[0].x == 3 && q[0].y == 0 && q[3].x == 641 && q[3].y == 478);
    assert(probe.submitted_count == 2 && !probe.submitted_display[2].visible);

    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(stage(p, 3, true, 0) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_set_draw_mode(p, KOSDEC_SFD_DRAW_SURFACES, 0, 0));
    display.visible = true;
    display.brightness = 93;
    assert(kosdec_sfd_present_set_display(p, &display));
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    assert(q[3].x == 123 && q[3].argb == 0xff000000);
    assert(kosdec_sfd_present_get_display(p, &display) && display.brightness == 93);
    assert(kosdec_sfd_present_stop_render(p) == KOSDEC_SFD_PRESENT_BUSY);
    assert(!kosdec_sfd_present_set_draw_mode(p, KOSDEC_SFD_DRAW_WINDOW, 640, 480));
    for(unsigned i = 0; i < 3; ++i)
        assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_stop_render(p) == KOSDEC_SFD_PRESENT_OK);
    check_counts(p, (struct kosdec_sfd_render_counts){0, 0, 0, 4, 3});

    assert(kosdec_sfd_present_restart_render(p));
    assert(kosdec_sfd_present_get_display(p, &display) && display.brightness == 93 &&
           display.x == 3 && display.visible && !display.bilinear);
    assert(!kosdec_sfd_present_get_surface_point(p, 3, &point));
    assert(kosdec_sfd_present_set_immediate(p));
    assert(stage(p, 0, true, 0) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_INVALID);
    check_counts(p, (struct kosdec_sfd_render_counts){0, 1, 0, 1, 0});
    assert(kosdec_sfd_present_set_surfaces(p, custom, sizeof(custom), 4));
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    assert(q[3].x == 320 && q[3].argb == 0xff5d5d5d);
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_stop_render(p) == KOSDEC_SFD_PRESENT_OK);
    check_counts(p, (struct kosdec_sfd_render_counts){0, 0, 0, 1, 1});
}

static void exercise_render_passes(size_t size) {
    struct pass_trace trace = {0};
    struct probe probes[3] = {0};
    struct kosdec_sfd_present *present[3];
    void *storage[3];
    for(unsigned i = 0; i < 3; ++i) {
        storage[i] = malloc(size);
        assert(storage[i]);
        present[i] = kosdec_sfd_present_init(storage[i], size, SLOTS);
        probes[i].trace = &trace;
        probes[i].title = "abc"[i];
        const struct kosdec_sfd_render_backend backend = {
            .context = &probes[i], .upload = upload, .submit = submit, .retire = retire
        };
        assert(kosdec_sfd_present_bind_renderer(present[i], &backend));
        assert(kosdec_sfd_present_set_immediate(present[i]));
        assert(stage(present[i], 0, true, 0) == KOSDEC_SFD_PRESENT_OK);
    }
    struct kosdec_sfd_present *titles[] = {present[0], NULL, present[2], present[1]};
    struct kosdec_sfd_present *renderers[] = {present[2], present[0], NULL, present[1]};
    struct kosdec_sfd_present *duplicate[] = {present[0], NULL, present[0]};
    enum kosdec_sfd_present_result uploads[4] = {KOSDEC_SFD_PRESENT_FRAME};
    struct kosdec_sfd_draw_pass_result draws[4] = {{KOSDEC_SFD_PRESENT_FRAME, KOSDEC_SFD_PRESENT_UNTIMED}};

    assert(kosdec_sfd_present_upload_pass(NULL, 0, NULL));
    assert(kosdec_sfd_present_draw_pass(NULL, 0, NULL));
    assert(!kosdec_sfd_present_upload_pass(titles, KOSDEC_SFD_PRESENT_UPLOAD_SLOTS + 1, uploads));
    assert(!kosdec_sfd_present_draw_pass(renderers, KOSDEC_SFD_PRESENT_DRAW_SLOTS + 1, draws));
    assert(!kosdec_sfd_present_upload_pass(duplicate, 3, uploads));
    assert(!kosdec_sfd_present_draw_pass(duplicate, 3, draws));
    assert(!kosdec_sfd_present_upload_pass(titles, 4, NULL));
    assert(!kosdec_sfd_present_draw_pass(NULL, 4, draws));
    assert(kosdec_sfd_present_service_pass(NULL, 0, NULL, NULL, 0, NULL));
    assert(!kosdec_sfd_present_service_pass(titles, 4, uploads, duplicate, 3, draws));
    assert(!kosdec_sfd_present_service_pass(duplicate, 3, uploads, renderers, 4, draws));
    assert(!kosdec_sfd_present_service_pass(titles, 4, uploads, renderers, 4, NULL));
    assert(!trace.length && uploads[0] == KOSDEC_SFD_PRESENT_FRAME &&
           draws[0].retire == KOSDEC_SFD_PRESENT_FRAME && draws[0].draw == KOSDEC_SFD_PRESENT_UNTIMED);

    probes[2].upload_result = KOSDEC_SFD_RENDER_RETRY;
    probes[0].submit_result = KOSDEC_SFD_RENDER_OWNED_ERROR;
    assert(kosdec_sfd_present_service_pass(titles, 4, uploads, renderers, 4, draws));
    assert(!strcmp(trace.calls, "UaUcUbDbDa"));
    assert(uploads[0] == KOSDEC_SFD_PRESENT_OK && uploads[1] == KOSDEC_SFD_PRESENT_EMPTY &&
           uploads[2] == KOSDEC_SFD_PRESENT_RETRY && uploads[3] == KOSDEC_SFD_PRESENT_OK);
    assert(draws[3].retire == KOSDEC_SFD_PRESENT_EMPTY && draws[3].draw == KOSDEC_SFD_PRESENT_OK);
    assert(draws[2].retire == KOSDEC_SFD_PRESENT_EMPTY && draws[2].draw == KOSDEC_SFD_PRESENT_EMPTY);
    assert(draws[1].retire == KOSDEC_SFD_PRESENT_EMPTY && draws[1].draw == KOSDEC_SFD_PRESENT_RENDER_ERROR);
    assert(draws[0].retire == KOSDEC_SFD_PRESENT_EMPTY && draws[0].draw == KOSDEC_SFD_PRESENT_EMPTY);
    check_counts(present[0], (struct kosdec_sfd_render_counts){0, 0, 1, 1, 0});

    probes[2].upload_result = KOSDEC_SFD_RENDER_OK;
    assert(stage(present[1], 1, true, 0) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload_pass(titles, 4, uploads));
    assert(uploads[0] == KOSDEC_SFD_PRESENT_BUSY && uploads[2] == KOSDEC_SFD_PRESENT_OK &&
           uploads[3] == KOSDEC_SFD_PRESENT_OK);
    probes[1].retire_result = KOSDEC_SFD_RENDER_RETRY;
    probes[0].retire_result = KOSDEC_SFD_RENDER_ERROR;
    assert(kosdec_sfd_present_draw_pass(renderers, 4, draws));
    assert(!strcmp(trace.calls, "UaUcUbDbDaUcUbRbDbRaDc"));
    assert(draws[3].retire == KOSDEC_SFD_PRESENT_RETRY && draws[3].draw == KOSDEC_SFD_PRESENT_OK);
    assert(draws[1].retire == KOSDEC_SFD_PRESENT_RENDER_ERROR && draws[1].draw == KOSDEC_SFD_PRESENT_BUSY);
    assert(draws[0].retire == KOSDEC_SFD_PRESENT_EMPTY && draws[0].draw == KOSDEC_SFD_PRESENT_OK);
    check_counts(present[1], (struct kosdec_sfd_render_counts){0, 0, 2, 2, 0});

    assert(kosdec_sfd_present_stop_render(present[0]) == KOSDEC_SFD_PRESENT_BUSY);
    probes[0].retire_result = KOSDEC_SFD_RENDER_DROPPED;
    probes[1].retire_result = KOSDEC_SFD_RENDER_OK;
    kosdec_sfd_present_pause(present[1], true);
    assert(kosdec_sfd_present_draw_pass(renderers, 4, draws));
    assert(!strcmp(trace.calls, "UaUcUbDbDaUcUbRbDbRaDcRbRaRc"));
    assert(draws[3].retire == KOSDEC_SFD_PRESENT_OK && draws[3].draw == KOSDEC_SFD_PRESENT_PAUSED);
    assert(draws[1].retire == KOSDEC_SFD_PRESENT_OK && draws[1].draw == KOSDEC_SFD_PRESENT_BUSY);
    assert(draws[0].retire == KOSDEC_SFD_PRESENT_OK && draws[0].draw == KOSDEC_SFD_PRESENT_EMPTY);
    check_counts(present[0], (struct kosdec_sfd_render_counts){0, 0, 0, 1, 0});
    check_counts(present[1], (struct kosdec_sfd_render_counts){0, 0, 1, 2, 1});
    assert(kosdec_sfd_present_draw_pass(renderers, 4, draws));
    assert(!strcmp(trace.calls, "UaUcUbDbDaUcUbRbDbRaDcRbRaRcRb"));

    for(unsigned i = 0; i < 3; ++i) {
        assert(kosdec_sfd_present_stop_render(present[i]) == KOSDEC_SFD_PRESENT_OK);
        free(storage[i]);
    }
}

static void exercise_redraw(void *storage, size_t size) {
    struct probe probe = {.retain_contents = true};
    const struct kosdec_sfd_render_backend backend = {
        .context = &probe, .upload = upload, .submit_picture = submit_picture, .retire = retire
    };
    struct kosdec_sfd_present *present = kosdec_sfd_present_init(storage, size, 1);
    assert(kosdec_sfd_present_bind_renderer(present, &backend));
    assert(!kosdec_sfd_present_enable_redraw(present));
    present = kosdec_sfd_present_init(storage, size, SLOTS);
    assert(!kosdec_sfd_present_enable_redraw(present));
    assert(kosdec_sfd_present_bind_renderer(present, &backend));
    assert(kosdec_sfd_present_enable_redraw(present));
    assert(kosdec_sfd_present_bind_vsync(present, 0, KOSDEC_SFD_VSYNC_VGA, 0));
    assert(kosdec_sfd_present_drained(present));

    assert(stage(present, 0, true, 0) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_OK);
    assert(!kosdec_sfd_present_drained(present));
    struct kosdec_sfd_draw_pass_result pass;
    assert(kosdec_sfd_present_draw_pass(&present, 1, &pass));
    assert(pass.retire == KOSDEC_SFD_PRESENT_OK && pass.draw == KOSDEC_SFD_PRESENT_OK);
    assert(probe.submitted_count == 2 && probe.submitted[0] == 0 && probe.submitted[1] == 0);
    assert(kosdec_sfd_present_drained(present) && kosdec_sfd_present_queued(present) == 1);
    check_counts(present, (struct kosdec_sfd_render_counts){0, 0, 1, 1, 1});

    assert(stage(present, 1, true, 9000) == KOSDEC_SFD_PRESENT_OK);
    assert(!kosdec_sfd_present_drained(present));
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_OK);
    probe.retire_result = KOSDEC_SFD_RENDER_RETRY;
    assert(kosdec_sfd_present_draw_pass(&present, 1, &pass));
    assert(pass.retire == KOSDEC_SFD_PRESENT_RETRY && pass.draw == KOSDEC_SFD_PRESENT_EARLY);
    probe.retire_result = KOSDEC_SFD_RENDER_OK;
    assert(kosdec_sfd_present_draw_pass(&present, 1, &pass));
    assert(pass.retire == KOSDEC_SFD_PRESENT_OK && pass.draw == KOSDEC_SFD_PRESENT_OK);
    assert(probe.submitted_count == 3 && probe.submitted[2] == 0 && probe.picture[1] == 1);
    check_counts(present, (struct kosdec_sfd_render_counts){0, 1, 1, 2, 1});

    assert(kosdec_sfd_present_observe_vsync(present, true, 6));
    probe.submit_result = KOSDEC_SFD_RENDER_RETRY;
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_RETRY);
    check_counts(present, (struct kosdec_sfd_render_counts){0, 1, 1, 2, 1});
    probe.submit_result = KOSDEC_SFD_RENDER_OK;
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.submitted[3] == 1);
    check_counts(present, (struct kosdec_sfd_render_counts){0, 0, 2, 2, 1});
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);
    check_counts(present, (struct kosdec_sfd_render_counts){0, 0, 1, 2, 1});
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);
    check_counts(present, (struct kosdec_sfd_render_counts){0, 0, 1, 2, 2});

    struct kosdec_sfd_display display;
    assert(kosdec_sfd_present_get_display(present, &display));
    display.visible = false;
    assert(kosdec_sfd_present_set_display(present, &display));
    assert(stage(present, 2, false, 0) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.submitted_count == 4 && probe.state[2] == LOADED);
    check_counts(present, (struct kosdec_sfd_render_counts){0, 0, 1, 3, 2});

    display.visible = true;
    display.x = 23.0f;
    assert(kosdec_sfd_present_set_display(present, &display));
    kosdec_sfd_present_pause(present, true);
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_PAUSED);
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.submitted_count == 5 && probe.submitted[4] == 2);
    assert(probe.submitted_display[probe.display_count - 1].x == 23.0f);
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);
    check_counts(present, (struct kosdec_sfd_render_counts){0, 0, 1, 3, 3});

    kosdec_sfd_present_pause(present, false);
    assert(kosdec_sfd_present_observe_vsync(present, true, 100));
    assert(stage(present, 3, true, 0) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.picture[0] == 3 && probe.state[2] == LOADED);
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);
    probe.submit_result = KOSDEC_SFD_RENDER_OWNED_ERROR;
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_RENDER_ERROR);
    assert(!kosdec_sfd_present_drained(present));
    assert(kosdec_sfd_present_stop_render(present) == KOSDEC_SFD_PRESENT_BUSY);
    probe.retire_result = KOSDEC_SFD_RENDER_RETRY;
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_RETRY);
    assert(kosdec_sfd_present_stop_render(present) == KOSDEC_SFD_PRESENT_BUSY);
    probe.retire_result = KOSDEC_SFD_RENDER_DROPPED;
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_stop_render(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_drained(present));
    check_counts(present, (struct kosdec_sfd_render_counts){0, 0, 0, 4, 4});
    assert(kosdec_sfd_present_restart_render(present));
    assert(kosdec_sfd_present_set_immediate(present));
    probe.submit_result = probe.retire_result = KOSDEC_SFD_RENDER_OK;
    assert(stage(present, 0, true, 0) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_drained(present) && kosdec_sfd_present_queued(present) == 1);
    assert(kosdec_sfd_present_stop_render(present) == KOSDEC_SFD_PRESENT_OK);
    check_counts(present, (struct kosdec_sfd_render_counts){0, 0, 0, 1, 1});
}

static void exercise_live_clock(void *storage, size_t size) {
    struct kosdec_sfd_present *p = kosdec_sfd_present_init(storage, size, SLOTS);
    struct probe probe = {0};
    const struct kosdec_sfd_render_backend backend = {
        .context = &probe, .upload = upload, .submit = submit, .retire = retire
    };
    struct kosdec_sfd_sync_clock clock = {
        .audio_hz = 44100, .audio_valid = true, .source_frames = 2000,
        .field_valid = true, .field_counter = 16, .elapsed_fields = 4,
        .cadence = KOSDEC_SFD_VSYNC_PAL
    };
    assert(p && kosdec_sfd_present_bind_renderer(p, &backend));
    assert(kosdec_sfd_present_set_sync_mode(p, KOSDEC_SFD_SYNC_AUDIO, &clock));
    assert(stage(p, 0, true, 0) == KOSDEC_SFD_PRESENT_OK);
    assert(stage(p, 1, true, 9000) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_EARLY);
    assert(probe.state[0] == DRAWING && probe.state[1] == LOADED);

    assert(kosdec_sfd_present_set_sync_mode(p, KOSDEC_SFD_SYNC_VSYNC, &clock));
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_EARLY);
    assert(kosdec_sfd_present_observe_vsync(p, true, 17));
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.upload_calls == 2 && probe.submit_calls == 2 && !probe.retire_calls);
    assert(probe.state[0] == DRAWING && probe.state[1] == DRAWING);
    assert(kosdec_sfd_present_stop_render(p) == KOSDEC_SFD_PRESENT_BUSY);
    assert(!kosdec_sfd_present_set_sync_mode(p, KOSDEC_SFD_SYNC_IMMEDIATE, NULL));
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_stop_render(p) == KOSDEC_SFD_PRESENT_OK);
    puts("SFD RENDER LIVE CLOCK PASS queued deadlines and admitted draw ownership");
}

static void exercise_display_latency(void *storage, size_t bytes) {
    struct kosdec_sfd_present *p = kosdec_sfd_present_init(storage, bytes, SLOTS);
    struct probe probe = {0};
    const struct kosdec_sfd_render_backend backend = {
        .context = &probe, .upload = upload, .submit = submit, .retire = retire
    };
    struct kosdec_sfd_display_mode mode = {
        .cadence = KOSDEC_SFD_VSYNC_VGA, .format = KOSDEC_SFD_SCANOUT_RGB565,
        .width = 640, .height = 480, .update_count = 1, .latency = 1
    };
    assert(kosdec_sfd_present_set_immediate(p));
    assert(kosdec_sfd_present_bind_renderer(p, &backend));
    assert(kosdec_sfd_present_set_display_mode(p, &mode));
    for(size_t i = 0; i < SLOTS; ++i)
        assert(stage(p, i, i != 2, i * 1000) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);

    probe.upload_result = KOSDEC_SFD_RENDER_RETRY;
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_RETRY);
    mode.latency = 2;
    assert(!kosdec_sfd_present_set_display_mode(p, &mode));
    probe.upload_result = KOSDEC_SFD_RENDER_OK;
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(!kosdec_sfd_present_set_display_mode(p, &mode));
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_NO_CLOCK);
    assert(kosdec_sfd_present_observe_display_field(p, true, 1));
    probe.submit_result = KOSDEC_SFD_RENDER_RETRY;
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_RETRY);
    probe.submit_result = KOSDEC_SFD_RENDER_OK;
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    assert(probe.submitted_count == 1 && probe.submitted[0] == 0);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_EARLY);
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_set_display_mode(p, &mode));

    assert(stage(p, 3, true, 3000) == KOSDEC_SFD_PRESENT_OK);
    size_t calls = probe.upload_calls;
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_RETRY && probe.upload_calls == calls);
    assert(kosdec_sfd_present_observe_display_field(p, true, 10));
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK && probe.upload_calls == calls + 1);
    for(uint32_t field = 11; field <= 12; ++field) {
        assert(kosdec_sfd_present_observe_display_field(p, true, field));
        assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
        assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    }
    assert(probe.submitted_count == 4 &&
           probe.submitted[1] == 1 && probe.submitted[2] == 2 && probe.submitted[3] == 0);
    assert(kosdec_sfd_present_stop_render(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_restart_render(p));
    struct kosdec_sfd_display_mode current;
    assert(kosdec_sfd_present_get_display_mode(p, &current) && current.latency == 2);
    puts("SFD DISPLAY LATENCY PASS three and two textures ordered receipt retry restart");
}

static void exercise_held_step(void *storage, size_t bytes) {
    struct kosdec_sfd_present *p = kosdec_sfd_present_init(storage, bytes, SLOTS);
    struct probe probe = {.retain_contents = true};
    const struct kosdec_sfd_render_backend backend = {
        .context = &probe, .upload = upload, .submit = submit, .retire = retire
    };
    uint64_t time;
    uint32_t hz;
    assert(p && kosdec_sfd_present_bind_renderer(p, &backend));
    assert(kosdec_sfd_present_enable_redraw(p));
    assert(kosdec_sfd_present_bind_vsync(p, 0, KOSDEC_SFD_VSYNC_NTSC, 2));
    assert(stage(p, 0, true, 0) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(stage(p, 1, true, 3003) == KOSDEC_SFD_PRESENT_OK);
    assert(stage(p, 3, true, 6006) == KOSDEC_SFD_PRESENT_OK);
    kosdec_sfd_present_pause(p, true);
    assert(kosdec_sfd_present_request_step(p, 1) == KOSDEC_SFD_PRESENT_EARLY);
    assert(kosdec_sfd_present_request_step(p, 2) == KOSDEC_SFD_PRESENT_OK);
    kosdec_sfd_present_pause(p, false);
    kosdec_sfd_present_pause(p, true);
    assert(kosdec_sfd_present_request_step(p, 2) == KOSDEC_SFD_PRESENT_NO_CLOCK);
    kosdec_sfd_present_pause(p, false);
    assert(kosdec_sfd_present_observe_vsync(p, true, 100));
    kosdec_sfd_present_pause(p, true);

    assert(kosdec_sfd_present_request_step(p, 2) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_request_step(p, 2) == KOSDEC_SFD_PRESENT_BUSY);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_RETRY);
    probe.upload_result = KOSDEC_SFD_RENDER_RETRY;
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_RETRY);
    probe.upload_result = KOSDEC_SFD_RENDER_OK;
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_PAUSED);
    probe.submit_result = KOSDEC_SFD_RENDER_RETRY;
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_RETRY);
    probe.submit_result = KOSDEC_SFD_RENDER_OK;
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK && probe.submitted[1] == 1);
    kosdec_sfd_present_pause(p, false);
    assert(!kosdec_sfd_present_observe_vsync(p, true, 200));
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_PAUSED);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_PAUSED);
    probe.retire_result = KOSDEC_SFD_RENDER_RETRY;
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_RETRY);
    assert(kosdec_sfd_present_get_time(p, &time, &hz) && time == 0 && hz == 60000);
    check_counts(p, (struct kosdec_sfd_render_counts){1, 0, 1, 2, 1});
    probe.retire_result = KOSDEC_SFD_RENDER_OK;
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_get_time(p, &time, &hz) && time == 2002 && hz == 60000);
    check_counts(p, (struct kosdec_sfd_render_counts){1, 0, 1, 2, 2});

    kosdec_sfd_present_pause(p, false);
    assert(kosdec_sfd_present_observe_vsync(p, true, 200));
    assert(kosdec_sfd_present_get_time(p, &time, &hz) && time == 2002);
    assert(kosdec_sfd_present_observe_vsync(p, true, 202));
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK && probe.submitted[2] == 2);
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_get_time(p, &time, &hz) && time == 4004);

    assert(stage(p, 4, true, 9009) == KOSDEC_SFD_PRESENT_OK);
    kosdec_sfd_present_pause(p, true);
    assert(kosdec_sfd_present_request_step(p, 2) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    probe.retire_result = KOSDEC_SFD_RENDER_DROPPED;
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_get_time(p, &time, &hz) && time == 4004);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_PAUSED);
    check_counts(p, (struct kosdec_sfd_render_counts){0, 0, 0, 4, 3});

    assert(stage(p, 5, true, 9009) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_request_step(p, 2) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_stop_render(p) == KOSDEC_SFD_PRESENT_BUSY);
    probe.retire_result = KOSDEC_SFD_RENDER_OK;
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_get_time(p, &time, &hz) && time == 4004);
    assert(kosdec_sfd_present_stop_render(p) == KOSDEC_SFD_PRESENT_OK);
    puts("SFD RENDER STEP PASS retry, display receipt, drop, stop and resume");
}

static void record_step(void *context, uint32_t samples) {
    *(uint32_t *)context += samples;
}

static void exercise_audio_step(void *storage, size_t bytes) {
    struct kosdec_sfd_present *p = kosdec_sfd_present_init(storage, bytes, SLOTS);
    struct probe probe = {0};
    const struct kosdec_sfd_render_backend backend = {
        .context = &probe, .upload = upload, .submit = submit, .retire = retire
    };
    uint32_t skipped = 0, hz;
    uint64_t time;
    assert(p && kosdec_sfd_present_bind_renderer(p, &backend));
    assert(kosdec_sfd_present_bind_audio(p, 0, 44100));
    assert(kosdec_sfd_present_observe(p, true, 0));
    kosdec_sfd_present_pause(p, true);
    assert(stage(p, 0, true, 3000) == KOSDEC_SFD_PRESENT_OK);
    assert(stage(p, 1, true, 3000) == KOSDEC_SFD_PRESENT_OK);
    assert(stage(p, 3, true, 6000) == KOSDEC_SFD_PRESENT_OK);
    assert(sfd_present_audio_step(p, 1469, NULL, record_step, &skipped) == KOSDEC_SFD_PRESENT_EARLY);
    assert(sfd_present_audio_step(p, 1470, NULL, record_step, &skipped) == KOSDEC_SFD_PRESENT_OK);
    assert(sfd_present_audio_step_pending(p));
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    probe.retire_result = KOSDEC_SFD_RENDER_RETRY;
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_RETRY);
    assert(!skipped && sfd_present_audio_step_pending(p));
    probe.retire_result = KOSDEC_SFD_RENDER_DROPPED;
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(!skipped && !sfd_present_audio_step_pending(p));

    assert(sfd_present_audio_step(p, 1470, NULL, record_step, &skipped) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    probe.retire_result = KOSDEC_SFD_RENDER_OK;
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(skipped == 1470 && !sfd_present_audio_step_pending(p));
    assert(kosdec_sfd_present_get_time(p, &time, &hz) && time == 1470 && hz == 44100);

    assert(sfd_present_audio_step(p, 1470, NULL, record_step, &skipped) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_upload(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(p) == KOSDEC_SFD_PRESENT_OK);
    assert(sfd_present_stop(p, true) == KOSDEC_SFD_PRESENT_BUSY);
    assert(kosdec_sfd_present_retire(p) == KOSDEC_SFD_PRESENT_OK);
    assert(skipped == 1470 && !sfd_present_audio_step_pending(p));
    assert(sfd_present_stop(p, true) == KOSDEC_SFD_PRESENT_OK);
    puts("SFD AUDIO STEP RECEIPT PASS drop, retry, commit and stop");
}

int main(void) {
    size_t size = kosdec_sfd_present_workspace_size(SLOTS);
    void *storage = malloc(size);
    assert(storage);
    exercise_queue(storage, size);
    exercise_uncertain_submit(storage, size);
    exercise_display(storage, size);
    exercise_surfaces(storage, size);
    exercise_auto_layout();
    exercise_draw_modes(storage, size);
    exercise_redraw(storage, size);
    exercise_live_clock(storage, size);
    exercise_display_latency(storage, size);
    exercise_held_step(storage, size);
    exercise_audio_step(storage, size);
    free(storage);
    exercise_render_passes(size);
    puts("SFD RENDER PASS queue wrap pause checked retirement window auto surfaces restart ordered passes redraw");
    return 0;
}
