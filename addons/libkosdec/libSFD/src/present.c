/* Copyright (C) 2026 Joseph Black */

#include "present_internal.h"
#include "mpeg_internal.h"
#include "plane_copy.h"
#include "title_internal.h"
#include <math.h>
#include <stdalign.h>
#include <string.h>

#define PTS_WRAP (UINT64_C(1) << 33)
#define PTS_RATE UINT64_C(90000)

struct present_slot {
    struct kosdec_sfd_mpeg_timing timing;
    size_t index;
    uint64_t due;
    uint8_t effect_brightness, effect_offset;
    bool resolved, timed, skipped, displayed, refresh, load_acquired, effect_bound, unanchored;
};

enum clock_mode { CLOCK_UNBOUND, CLOCK_IMMEDIATE, CLOCK_AUDIO, CLOCK_VSYNC, CLOCK_AUDIO_TAIL };
enum render_state { RENDER_OPEN, RENDER_CLOSING, RENDER_STOPPED };

struct kosdec_sfd_present {
    size_t capacity, head, tail, count;
    struct sfd_picture_layout layout;
    enum kosdec_sfd_picture_profile profile;
    size_t frame_bytes;
    uint64_t first_pts, elapsed;
    uint64_t tail_frames, tail_num;
    uint32_t tail_den, tail_remainder;
    uint32_t rate_num, rate_den;
    uint32_t field_counter, step_ticks;
    sfd_present_step_commit_fn step_commit;
    void *step_context;
    enum clock_mode clock;
    bool observed, valid, paused, borrowed, reanchor, explicit_sync;
    struct kosdec_sfd_render_backend renderer;
    struct kosdec_sfd_display display;
    struct kosdec_sfd_display_mode display_mode;
    uint32_t display_field, display_wait_fields;
    bool display_field_seen, display_field_valid;
    uint32_t drop_field;
    bool drop_field_seen;
    uint64_t dropped;
    kosdec_sfd_frame_effect_fn effect;
    void *effect_context;
    sfd_present_effect_latch_fn effect_latch;
    uint64_t picture_origin;
    bool display_configured, has_picture_origin, in_effect;
    enum kosdec_sfd_draw_mode draw_mode;
    uint16_t viewport_width, viewport_height;
    struct kosdec_sfd_surface_point *surface_points;
    size_t surface_count;
    size_t display_waiting, rendering;
    uint64_t uploaded, displayed, load_count;
    enum render_state render_state;
    enum sfd_present_abort abort_reason;
    size_t sampled_slot;
    bool redraw_enabled, current_idle, sampled, title_stopping, destroying;
    struct present_slot slots[];
};

static size_t frame_bytes(struct sfd_picture_layout layout) {
    unsigned planes = layout.height == layout.coded_height ? 3u : 5u;
    return (size_t)layout.width * layout.height * planes / 2;
}

size_t kosdec_sfd_present_workspace_size(size_t slots) {
    return kosdec_sfd_present_workspace_size_for_profile(slots, KOSDEC_SFD_PICTURE_320X240);
}

size_t kosdec_sfd_present_workspace_size_for_profile(size_t slots,
    enum kosdec_sfd_picture_profile profile) {
    const struct sfd_picture_layout layout = sfd_picture_layout(profile);
    size_t per_slot = sizeof(struct present_slot) + frame_bytes(layout);
    if(!slots || !layout.width ||
       slots > (SIZE_MAX - sizeof(struct kosdec_sfd_present)) / per_slot)
        return 0;
    return sizeof(struct kosdec_sfd_present) + slots * per_slot;
}

size_t kosdec_sfd_present_workspace_alignment(void) {
    return alignof(struct kosdec_sfd_present);
}

struct kosdec_sfd_present *kosdec_sfd_present_init(void *workspace, size_t bytes, size_t slots) {
    return kosdec_sfd_present_init_profile(workspace, bytes, slots, KOSDEC_SFD_PICTURE_320X240);
}

struct kosdec_sfd_present *kosdec_sfd_present_init_profile(void *workspace, size_t bytes,
    size_t slots, enum kosdec_sfd_picture_profile profile) {
    size_t required = kosdec_sfd_present_workspace_size_for_profile(slots, profile);
    if(!workspace || !required || bytes < required ||
       (uintptr_t)workspace % kosdec_sfd_present_workspace_alignment())
        return NULL;
    const struct sfd_picture_layout layout = sfd_picture_layout(profile);
    struct kosdec_sfd_present *p = workspace;
    *p = (struct kosdec_sfd_present){
        .capacity = slots, .layout = layout, .profile = profile, .frame_bytes = frame_bytes(layout),
        .display = {.width = -1, .height = -1, .depth = 65536,
                    .brightness = 224, .brightness_offset = 6, .visible = true}
    };
    return p;
}

static uint8_t *slot_pixels(struct kosdec_sfd_present *p, size_t slot) {
    uint8_t *planes = (uint8_t *)(p->slots + p->capacity);
    return planes + slot * p->frame_bytes;
}

static size_t next_slot(size_t slot, size_t capacity) {
    return slot + 1 == capacity ? 0 : slot + 1;
}

static void release_head(struct kosdec_sfd_present *p) {
    p->head = next_slot(p->head, p->capacity);
    --p->count;
}

static void remember_picture_origin(struct kosdec_sfd_present *p,
    const struct kosdec_sfd_mpeg_timing *timing) {
    if(timing->has_pts && !p->has_picture_origin) {
        p->picture_origin = timing->pts;
        p->has_picture_origin = true;
    }
}

static enum kosdec_sfd_present_result stage_picture(struct kosdec_sfd_present *p,
    const struct kosdec_sfd_mpeg_frame *frame, bool unanchored) {
    if(!p || !frame || !frame->y || !frame->cb || !frame->cr ||
       frame->profile != p->profile ||
       !!frame->alpha != (p->layout.height != p->layout.coded_height) ||
       (frame->timing.has_pts && frame->timing.pts >= PTS_WRAP))
        return KOSDEC_SFD_PRESENT_INVALID;
    if(p->render_state != RENDER_OPEN || p->in_effect)
        return KOSDEC_SFD_PRESENT_BUSY;
    if(p->count == p->capacity)
        return KOSDEC_SFD_PRESENT_FULL;
    struct present_slot *slot = &p->slots[p->tail];
    slot->timing = frame->timing;
    slot->index = frame->index;
    slot->resolved = false;
    slot->displayed = false;
    slot->load_acquired = false;
    slot->effect_bound = false;
    slot->unanchored = unanchored;
    if(!unanchored)
        remember_picture_origin(p, &slot->timing);
    size_t y = (size_t)p->layout.width * p->layout.height;
    size_t c = y / 4;
    uint8_t *planes = slot_pixels(p, p->tail);
    sfd_copy_plane(planes, frame->y, y);
    sfd_copy_plane(planes + y, frame->cb, c);
    sfd_copy_plane(planes + y + c, frame->cr, c);
    if(frame->alpha)
        sfd_copy_plane(planes + y + 2 * c, frame->alpha, y);
    p->tail = next_slot(p->tail, p->capacity);
    ++p->count;
    return KOSDEC_SFD_PRESENT_OK;
}

enum kosdec_sfd_present_result kosdec_sfd_present_stage(struct kosdec_sfd_present *p,
    const struct kosdec_sfd_mpeg_frame *frame) {
    return stage_picture(p, frame, false);
}

enum kosdec_sfd_present_result sfd_present_stage_unanchored(struct kosdec_sfd_present *p,
    const struct kosdec_sfd_mpeg_frame *frame) {
    return stage_picture(p, frame, true);
}

void sfd_present_shift_timing(struct kosdec_sfd_mpeg_timing *timing, uint64_t shift) {
    if(timing->has_pts)
        timing->pts = (timing->pts + shift) & (PTS_WRAP - 1);
    if(timing->has_dts)
        timing->dts = (timing->dts + shift) & (PTS_WRAP - 1);
}

void sfd_present_anchor_pictures(struct kosdec_sfd_present *p, uint64_t shift) {
    size_t index = p->head;
    for(size_t i = 0; i < p->count; ++i, index = next_slot(index, p->capacity)) {
        struct present_slot *slot = &p->slots[index];
        if(slot->unanchored) {
            sfd_present_shift_timing(&slot->timing, shift);
            slot->unanchored = false;
            remember_picture_origin(p, &slot->timing);
        }
    }
}

bool sfd_present_waiting_for_anchor(const struct kosdec_sfd_present *p) {
    if(p->rendering || p->display_waiting || p->count <= p->current_idle)
        return false;
    size_t next = p->current_idle ? next_slot(p->head, p->capacity) : p->head;
    return p->slots[next].unanchored;
}

size_t kosdec_sfd_present_queued(const struct kosdec_sfd_present *p) {
    return p ? p->count : 0;
}

bool kosdec_sfd_present_drained(const struct kosdec_sfd_present *p) {
    if(!p || p->count > 1)
        return false;
    if(!p->count || p->current_idle)
        return true;
    return p->abort_reason != SFD_PRESENT_FAILED && p->rendering &&
           p->slots[p->head].refresh;
}

enum sfd_present_abort sfd_present_abort_reason(const struct kosdec_sfd_present *p) {
    return p->title_stopping ? SFD_PRESENT_TITLE_STOPPING : p->abort_reason;
}

bool kosdec_sfd_present_set_immediate(struct kosdec_sfd_present *p) {
    if(!p || p->clock != CLOCK_UNBOUND)
        return false;
    p->clock = CLOCK_IMMEDIATE;
    return true;
}

static bool field_rate(enum kosdec_sfd_vsync_cadence cadence, uint32_t *num, uint32_t *den) {
    static const struct { uint32_t num, den; } rates[] = {
        [KOSDEC_SFD_VSYNC_NTSC] = {60000, 1001},
        [KOSDEC_SFD_VSYNC_PAL] = {50, 1},
        [KOSDEC_SFD_VSYNC_VGA] = {60, 1}
    };
    if((unsigned)cadence >= sizeof(rates) / sizeof(rates[0]))
        return false;
    *num = rates[cadence].num;
    *den = rates[cadence].den;
    return true;
}

static size_t texture_limit(const struct kosdec_sfd_display_mode *mode) {
    return mode->latency == 2 ? 2 : 3;
}

bool kosdec_sfd_present_set_display_mode(struct kosdec_sfd_present *p,
    const struct kosdec_sfd_display_mode *mode) {
    if(!p || !mode || (unsigned)mode->cadence > KOSDEC_SFD_VSYNC_VGA ||
       (unsigned)mode->format > KOSDEC_SFD_SCANOUT_RGB0888 || !mode->width ||
       !mode->height || !mode->update_count || !mode->latency || mode->latency > 3 ||
       (mode->cadence == KOSDEC_SFD_VSYNC_VGA && mode->interlaced) ||
       p->render_state != RENDER_OPEN || p->in_effect || p->destroying || p->title_stopping)
        return false;

    if(p->renderer.upload) {
        size_t held = p->rendering + p->current_idle + p->display_waiting;
        size_t limit = texture_limit(mode);
        if(p->capacity < limit || held > limit ||
           (held == limit && held < p->count &&
            p->slots[(p->head + held) % p->capacity].load_acquired))
            return false;
    }
    p->display_mode = *mode;
    p->viewport_width = mode->width;
    p->viewport_height = mode->height;
    p->display_wait_fields = 0;
    p->display_field_seen = p->display_field_valid = false;
    p->drop_field_seen = false;
    return true;
}

bool kosdec_sfd_present_get_display_mode(const struct kosdec_sfd_present *p,
    struct kosdec_sfd_display_mode *mode) {
    if(!p || !mode || !p->display_mode.update_count)
        return false;
    *mode = p->display_mode;
    return true;
}

bool kosdec_sfd_present_observe_display_field(struct kosdec_sfd_present *p,
    bool qualified, uint32_t field_counter) {
    if(!p || !p->display_mode.update_count || p->title_stopping || p->destroying)
        return false;
    uint32_t delta = p->display_field_seen ? field_counter - p->display_field : 0;
    p->display_field_valid = qualified && delta < UINT32_C(0x80000000);
    if(!p->display_field_valid)
        return false;
    p->display_field = field_counter;
    p->display_field_seen = true;
    p->display_wait_fields = delta >= p->display_wait_fields ? 0 : p->display_wait_fields - delta;
    return true;
}

static enum kosdec_sfd_present_result display_update_ready(const struct kosdec_sfd_present *p) {
    if(!p->display_mode.update_count)
        return KOSDEC_SFD_PRESENT_OK;
    if(!p->display_field_valid)
        return KOSDEC_SFD_PRESENT_NO_CLOCK;
    return p->display_wait_fields ? KOSDEC_SFD_PRESENT_EARLY : KOSDEC_SFD_PRESENT_OK;
}

static void display_update_admitted(struct kosdec_sfd_present *p) {
    p->display_wait_fields = (uint32_t)p->display_mode.update_count *
        (p->display_mode.interlaced ? 2u : 1u);
}

static bool drop_count_supported(const struct kosdec_sfd_present *p) {
    return p && p->display_mode.cadence == KOSDEC_SFD_VSYNC_NTSC &&
        p->display_mode.interlaced && p->display_mode.update_count == 1;
}

bool kosdec_sfd_present_note_display_opportunity(struct kosdec_sfd_present *p) {
    if(!drop_count_supported(p) || p->paused || p->title_stopping || p->destroying ||
       p->in_effect || p->render_state != RENDER_OPEN || !p->valid ||
       p->borrowed || p->rendering || p->count != p->current_idle ||
       display_update_ready(p) != KOSDEC_SFD_PRESENT_OK)
        return false;
    if(p->drop_field_seen && p->display_field - p->drop_field < 2)
        return false;
    p->drop_field = p->display_field;
    p->drop_field_seen = true;
    if(p->dropped != UINT64_MAX)
        ++p->dropped;
    return true;
}

bool kosdec_sfd_present_get_starvation_count(const struct kosdec_sfd_present *p, uint64_t *out) {
    if(!drop_count_supported(p) || !out)
        return false;
    *out = p->dropped;
    return true;
}

bool kosdec_sfd_present_set_sync_mode(struct kosdec_sfd_present *p,
    enum kosdec_sfd_sync_mode mode, const struct kosdec_sfd_sync_clock *clock) {
    if(!p || p->paused || p->render_state != RENDER_OPEN || p->title_stopping ||
       p->destroying || (unsigned)mode > KOSDEC_SFD_SYNC_AUDIO)
        return false;

    uint64_t pts = 0, elapsed = 0;
    uint32_t num = 1, den = 1, field_counter = 0;
    enum clock_mode selected = CLOCK_IMMEDIATE;
    if(mode != KOSDEC_SFD_SYNC_IMMEDIATE) {
        if(!clock || clock->first_pts >= PTS_WRAP)
            return false;
        pts = clock->first_pts;
        if(mode == KOSDEC_SFD_SYNC_AUDIO && clock->audio_hz) {
            if(!clock->audio_valid)
                return false;
            selected = CLOCK_AUDIO;
            num = clock->audio_hz;
            elapsed = clock->source_frames;
        } else {
            if(!clock->field_valid || !field_rate(clock->cadence, &num, &den) ||
               clock->elapsed_fields > UINT64_MAX / den)
                return false;
            selected = CLOCK_VSYNC;
            elapsed = clock->elapsed_fields;
            field_counter = clock->field_counter;
        }
    }

    p->clock = selected;
    p->first_pts = pts;
    p->elapsed = elapsed;
    p->rate_num = num;
    p->rate_den = den;
    p->field_counter = field_counter;
    p->tail_frames = p->tail_num = p->tail_den = p->tail_remainder = 0;
    p->valid = p->observed = true;
    p->reanchor = false;
    p->explicit_sync = true;
    size_t slot = p->head;
    for(size_t i = 0; i < p->count; ++i) {
        p->slots[slot].resolved = false;
        if(++slot == p->capacity)
            slot = 0;
    }
    return true;
}

bool kosdec_sfd_present_bind_vsync(struct kosdec_sfd_present *p,
    uint64_t first_pts, enum kosdec_sfd_vsync_cadence cadence, uint32_t field_counter) {
    if(!p || p->clock != CLOCK_UNBOUND || first_pts >= PTS_WRAP ||
       !field_rate(cadence, &p->rate_num, &p->rate_den))
        return false;
    p->clock = CLOCK_VSYNC;
    p->first_pts = first_pts;
    p->field_counter = field_counter;
    p->observed = p->valid = true;
    return true;
}

bool kosdec_sfd_present_observe_vsync(struct kosdec_sfd_present *p,
    bool qualified, uint32_t field_counter) {
    if(!p || (p->clock != CLOCK_VSYNC && p->clock != CLOCK_AUDIO_TAIL) ||
       p->paused || p->title_stopping)
        return false;
    uint32_t delta = field_counter - p->field_counter;
    p->valid = qualified && delta < UINT32_C(0x80000000);
    if(!p->valid)
        return false;

    if(!p->reanchor) {
        if(p->clock == CLOCK_AUDIO_TAIL) {
            /* Split the rational step before multiplying by a wrapped field
               difference. Even a 32-bit source Hz stays in uint64_t. */
            uint64_t fraction = (p->tail_num % p->tail_den) * delta + p->tail_remainder;
            uint64_t frames = (p->tail_num / p->tail_den) * delta + fraction / p->tail_den;
            if(frames > UINT64_MAX - p->elapsed - p->tail_frames) {
                p->valid = false;
                return false;
            }
            p->tail_frames += frames;
            p->tail_remainder = fraction % p->tail_den;
        } else {
            uint64_t limit = UINT64_MAX / p->rate_den;
            if(delta > limit - p->elapsed) {
                p->valid = false;
                return false;
            }
            p->elapsed += delta;
        }
    }
    p->reanchor = false;
    p->field_counter = field_counter;
    return true;
}

bool kosdec_sfd_present_bind_audio(struct kosdec_sfd_present *p, uint64_t first_pts,
    uint32_t source_hz) {
    if(!p || !source_hz || first_pts >= PTS_WRAP || p->clock != CLOCK_UNBOUND)
        return false;
    p->clock = CLOCK_AUDIO;
    p->first_pts = first_pts;
    p->rate_num = source_hz;
    p->rate_den = 1;
    return true;
}

bool sfd_present_start_audio(struct kosdec_sfd_present *p, uint64_t first_pts,
    uint32_t source_hz) {
    if(p->explicit_sync && (p->clock == CLOCK_IMMEDIATE || p->clock == CLOCK_VSYNC))
        return first_pts < PTS_WRAP && source_hz && p->render_state == RENDER_OPEN &&
            !p->title_stopping && !p->destroying;
    return kosdec_sfd_present_bind_audio(p, first_pts, source_hz);
}

bool kosdec_sfd_present_observe(struct kosdec_sfd_present *p, bool qualified,
    uint64_t source_frames) {
    if(!p || p->clock != CLOCK_AUDIO || p->paused || p->title_stopping)
        return false;
    p->valid = qualified && (!p->observed || source_frames >= p->elapsed);
    if(!p->valid)
        return false;
    p->elapsed = source_frames;
    p->observed = true;
    return true;
}

bool kosdec_sfd_present_end_audio(struct kosdec_sfd_present *p, uint64_t final_frames,
    enum kosdec_sfd_vsync_cadence cadence, uint32_t field_counter) {
    uint32_t num, den;
    if(!p || p->clock != CLOCK_AUDIO || p->paused || !p->valid ||
       final_frames != p->elapsed || !field_rate(cadence, &num, &den))
        return false;
    p->clock = CLOCK_AUDIO_TAIL;
    p->tail_num = (uint64_t)p->rate_num * den;
    p->tail_den = num;
    p->field_counter = field_counter;
    return true;
}

static void finish_step(struct kosdec_sfd_present *p, bool displayed) {
    if(displayed) {
        if(p->step_commit)
            p->step_commit(p->step_context, p->step_ticks);
        p->elapsed += p->step_ticks;
    }
    p->step_ticks = 0;
    p->step_commit = NULL;
    p->step_context = NULL;
}

void kosdec_sfd_present_pause(struct kosdec_sfd_present *p, bool paused) {
    if(p && p->paused != paused) {
        if(!paused && p->step_ticks && p->rendering)
            return;
        p->paused = paused;
        if(!paused) {
            finish_step(p, false);
            p->valid = false;
            p->reanchor = p->clock == CLOCK_VSYNC || p->clock == CLOCK_AUDIO_TAIL;
        }
    }
}

bool sfd_present_last_time(const struct kosdec_sfd_present *p, bool preparing,
    uint64_t *count, uint32_t *units_per_second) {
    if(preparing && !p->explicit_sync && p->clock != CLOCK_AUDIO && p->clock != CLOCK_AUDIO_TAIL)
        return false;
    if(p->clock == CLOCK_IMMEDIATE) {
        *count = 0;
        *units_per_second = 1;
        return true;
    }
    if(!p->observed)
        return false;
    *count = p->elapsed * p->rate_den;
    *units_per_second = p->rate_num;
    return true;
}

bool kosdec_sfd_present_get_time(const struct kosdec_sfd_present *p,
    uint64_t *count, uint32_t *units_per_second) {
    if(!p || !count || !units_per_second ||
       (p->clock != CLOCK_IMMEDIATE && !p->paused && !p->valid))
        return false;
    return sfd_present_last_time(p, false, count, units_per_second);
}

bool sfd_present_decode_cutoff(const struct kosdec_sfd_present *p, uint32_t lead_ticks,
    uint64_t *pts) {
    if(!p || !p->valid || p->paused || p->title_stopping || p->destroying ||
       p->clock == CLOCK_IMMEDIATE || p->clock == CLOCK_UNBOUND)
        return false;

    const uint64_t scale = PTS_RATE * p->rate_den;
    uint64_t elapsed = p->elapsed + p->tail_frames;
    uint64_t whole = elapsed / p->rate_num;
    if(whole > (PTS_WRAP / 2 - 1) / scale)
        return false;
    uint64_t part = (elapsed % p->rate_num) * scale;
    uint64_t ticks = whole * scale + part / p->rate_num;
    uint64_t fraction = part % p->rate_num;
    uint64_t denominator = p->rate_num;
    if(p->clock == CLOCK_AUDIO_TAIL) {
        fraction = fraction * p->tail_den + p->tail_remainder * scale;
        denominator *= p->tail_den;
    }
    /* Strict comparison of integer PTS against a rational clock uses
       the next integer when the observation falls between two ticks. */
    ticks += (fraction + denominator - 1) / denominator + lead_ticks;
    if(ticks >= PTS_WRAP / 2)
        return false;
    *pts = (p->first_pts + ticks) & (PTS_WRAP - 1);
    return true;
}

static void resolve_deadline(const struct kosdec_sfd_present *p, struct present_slot *slot) {
    slot->timed = slot->timing.has_pts;
    slot->due = 0;
    slot->resolved = true;
    if(p->clock == CLOCK_IMMEDIATE || !slot->timed)
        return;
    uint64_t delta = (slot->timing.pts - p->first_pts) & (PTS_WRAP - 1);
    if(delta == PTS_WRAP / 2)
        slot->timed = false;
    if(delta < PTS_WRAP / 2) {
        /* The forward delta is below 2^32. Rates with denominator >1 use
           a fixed small numerator, and the audio ceiling bias is 89999. */
        uint64_t scale = PTS_RATE * p->rate_den;
        slot->due = (delta * p->rate_num + scale - 1) / scale;
    }
}

static enum kosdec_sfd_present_result frame_ready(struct kosdec_sfd_present *p,
    struct present_slot *slot, uint64_t elapsed) {
    if(slot->unanchored || (!p->valid && p->clock != CLOCK_IMMEDIATE))
        return KOSDEC_SFD_PRESENT_NO_CLOCK;
    if(!slot->resolved)
        resolve_deadline(p, slot);
    if(slot->due > elapsed + p->tail_frames)
        return KOSDEC_SFD_PRESENT_EARLY;
    enum kosdec_sfd_present_result display = display_update_ready(p);
    if(display != KOSDEC_SFD_PRESENT_OK)
        return display;
    return slot->timed ? KOSDEC_SFD_PRESENT_FRAME : KOSDEC_SFD_PRESENT_UNTIMED;
}

static struct kosdec_sfd_mpeg_frame frame_view(struct kosdec_sfd_present *p, size_t index) {
    const struct present_slot *slot = &p->slots[index];
    const uint8_t *planes = slot_pixels(p, index);
    size_t y = (size_t)p->layout.width * p->layout.height;
    size_t c = y / 4;
    return (struct kosdec_sfd_mpeg_frame) {
        .y = planes, .cb = planes + y, .cr = planes + y + c,
        .index = slot->index, .timing = slot->timing, .profile = p->profile,
        .alpha = p->layout.height == p->layout.coded_height ? NULL : planes + y + 2 * c
    };
}

static enum kosdec_sfd_present_result pull_picture(struct kosdec_sfd_present *p,
    struct kosdec_sfd_mpeg_frame *out, uint32_t step_ticks, bool allow_untimed) {
    if(!p->count)
        return KOSDEC_SFD_PRESENT_EMPTY;
    uint64_t elapsed = p->elapsed + step_ticks;
    struct present_slot *slot = &p->slots[p->head];
    enum kosdec_sfd_present_result ready = frame_ready(p, slot, elapsed);
    if(!allow_untimed && ready == KOSDEC_SFD_PRESENT_UNTIMED)
        return KOSDEC_SFD_PRESENT_NO_CLOCK;
    if(ready == KOSDEC_SFD_PRESENT_FRAME || ready == KOSDEC_SFD_PRESENT_UNTIMED) {
        p->elapsed = elapsed;
        display_update_admitted(p);
        *out = frame_view(p, p->head);
        p->borrowed = true;
    }
    return ready;
}

enum kosdec_sfd_present_result kosdec_sfd_present_pull(struct kosdec_sfd_present *p,
    struct kosdec_sfd_mpeg_frame *out) {
    if(!p || !out || p->renderer.upload)
        return KOSDEC_SFD_PRESENT_INVALID;
    if(p->borrowed || p->render_state != RENDER_OPEN)
        return KOSDEC_SFD_PRESENT_BUSY;
    if(p->paused)
        return KOSDEC_SFD_PRESENT_PAUSED;
    return pull_picture(p, out, 0, true);
}

static enum kosdec_sfd_present_result step_clock(const struct kosdec_sfd_present *p,
    uint32_t ticks, enum clock_mode clock) {
    if(!p || !ticks || !p->paused || p->clock != clock)
        return KOSDEC_SFD_PRESENT_INVALID;
    if(p->borrowed || p->step_ticks || p->rendering || p->in_effect ||
       p->render_state != RENDER_OPEN || p->title_stopping || p->destroying)
        return KOSDEC_SFD_PRESENT_BUSY;
    if(!p->valid)
        return KOSDEC_SFD_PRESENT_NO_CLOCK;
    if(ticks > UINT64_MAX / p->rate_den - p->elapsed)
        return KOSDEC_SFD_PRESENT_INVALID;
    return KOSDEC_SFD_PRESENT_OK;
}

enum kosdec_sfd_present_result kosdec_sfd_present_step(struct kosdec_sfd_present *p,
    uint32_t fields_per_picture, struct kosdec_sfd_mpeg_frame *out) {
    if(!p || !out || p->renderer.upload)
        return KOSDEC_SFD_PRESENT_INVALID;
    enum kosdec_sfd_present_result ready = step_clock(p, fields_per_picture, CLOCK_VSYNC);
    return ready == KOSDEC_SFD_PRESENT_OK ? pull_picture(p, out, fields_per_picture, false) : ready;
}

enum kosdec_sfd_present_result kosdec_sfd_present_release(struct kosdec_sfd_present *p) {
    if(!p || !p->borrowed)
        return KOSDEC_SFD_PRESENT_INVALID;
    p->borrowed = false;
    release_head(p);
    return KOSDEC_SFD_PRESENT_OK;
}

bool kosdec_sfd_present_bind_renderer(struct kosdec_sfd_present *p,
    const struct kosdec_sfd_render_backend *backend) {
    if(!p || p->borrowed || p->render_state != RENDER_OPEN || p->renderer.upload ||
       !sfd_present_backend_valid(backend) ||
       (p->display_mode.update_count && p->capacity < texture_limit(&p->display_mode)))
        return false;
    p->renderer = *backend;
    return true;
}

bool kosdec_sfd_present_enable_redraw(struct kosdec_sfd_present *p) {
    if(!p || !p->renderer.upload || p->render_state != RENDER_OPEN ||
       p->count || p->capacity < 2)
        return false;
    p->redraw_enabled = true;
    return true;
}

bool kosdec_sfd_present_set_display(struct kosdec_sfd_present *p,
    const struct kosdec_sfd_display *display) {
    if(!p || p->renderer.submit || p->render_state != RENDER_OPEN || !display ||
       !isfinite(display->x) || !isfinite(display->y) ||
       !isfinite(display->width) || !isfinite(display->height) ||
       (display->width <= 0 && display->width != -1) ||
       (display->height <= 0 && display->height != -1) ||
       !isfinite(display->x + display->width) ||
       !isfinite(display->y + display->height) ||
       !(display->depth >= 1 && display->depth <= 65536))
        return false;
    p->display = *display;
    p->display_configured = true;
    return true;
}

bool kosdec_sfd_present_get_display(const struct kosdec_sfd_present *p,
    struct kosdec_sfd_display *display) {
    if(!p || !display)
        return false;
    *display = p->display;
    return true;
}

bool kosdec_sfd_present_set_draw_mode(struct kosdec_sfd_present *p,
    enum kosdec_sfd_draw_mode mode, uint16_t viewport_width, uint16_t viewport_height) {
    if(!p || !p->renderer.submit_surfaces || p->render_state == RENDER_CLOSING)
        return false;
    switch(mode) {
        case KOSDEC_SFD_DRAW_SURFACES:
            break;
        case KOSDEC_SFD_DRAW_WINDOW:
        case KOSDEC_SFD_DRAW_AUTO:
            if(!viewport_width || !viewport_height)
                return false;
            break;
        default:
            return false;
    }
    p->draw_mode = mode;
    p->viewport_width = viewport_width;
    p->viewport_height = viewport_height;
    if(!p->display_configured)
        p->display.bilinear = mode != KOSDEC_SFD_DRAW_SURFACES;
    return true;
}

static uint32_t opaque_gray(uint8_t value) {
    return UINT32_C(0xff000000) | (UINT32_C(0x010101) * value);
}

size_t kosdec_sfd_surface_workspace_size(size_t points) {
    if(!points || points % 4 || points > SIZE_MAX / sizeof(struct kosdec_sfd_surface_point))
        return 0;
    return points * sizeof(struct kosdec_sfd_surface_point);
}

bool kosdec_sfd_present_set_surfaces(struct kosdec_sfd_present *p,
    void *workspace, size_t bytes, size_t points) {
    size_t required = kosdec_sfd_surface_workspace_size(points);
    if(!p || !p->renderer.submit_surfaces || p->render_state != RENDER_OPEN || !workspace ||
       !required || required > bytes ||
       (uintptr_t)workspace % alignof(struct kosdec_sfd_surface_point))
        return false;

    const struct kosdec_sfd_display *d = &p->display;
    struct kosdec_sfd_surface_point *surface = workspace;
    for(size_t i = 0; i < points; ++i) {
        float x = (i & 1) ? p->layout.width : 0;
        float y = (i & 2) ? p->layout.height : 0;
        surface[i] = (struct kosdec_sfd_surface_point){
            .x = x, .y = y, .depth = d->depth, .image_x = x, .image_y = y,
            .argb = opaque_gray(d->brightness),
            .offset_argb = opaque_gray(d->brightness_offset)
        };
    }
    p->surface_points = surface;
    p->surface_count = points;
    return true;
}

bool kosdec_sfd_present_set_surface_point(struct kosdec_sfd_present *p, size_t index,
    const struct kosdec_sfd_surface_point *point) {
    if(!p || p->render_state != RENDER_OPEN || index >= p->surface_count || !point ||
       !isfinite(point->x) || !isfinite(point->y) ||
       !isfinite(point->image_x) || !isfinite(point->image_y) ||
       !(point->depth >= 1 && point->depth <= 65536))
        return false;
    p->surface_points[index] = *point;
    return true;
}

bool kosdec_sfd_present_get_surface_point(const struct kosdec_sfd_present *p, size_t index,
    struct kosdec_sfd_surface_point *point) {
    if(!p || index >= p->surface_count || !point)
        return false;
    *point = p->surface_points[index];
    return true;
}

static uint32_t surface_color_byte(float component) {
    return (uint32_t)(int)(component * 255.0f);
}

bool kosdec_sfd_present_set_surface_color(struct kosdec_sfd_present *p, size_t index,
    enum kosdec_sfd_surface_color_kind kind, const struct kosdec_sfd_surface_color *color) {
    struct kosdec_sfd_surface_point point;
    if(!color || (kind != KOSDEC_SFD_SURFACE_MODULATION && kind != KOSDEC_SFD_SURFACE_OFFSET) ||
       !(color->alpha >= 0 && color->alpha <= 1) || !(color->red >= 0 && color->red <= 1) ||
       !(color->green >= 0 && color->green <= 1) || !(color->blue >= 0 && color->blue <= 1) ||
       !kosdec_sfd_present_get_surface_point(p, index, &point))
        return false;

    uint32_t packed = (surface_color_byte(color->alpha) << 24) |
                      (surface_color_byte(color->red) << 16) |
                      (surface_color_byte(color->green) << 8) |
                      surface_color_byte(color->blue);
    if(kind == KOSDEC_SFD_SURFACE_MODULATION)
        point.argb = packed;
    else
        point.offset_argb = packed;
    return kosdec_sfd_present_set_surface_point(p, index, &point);
}

bool kosdec_sfd_present_get_surface_color(const struct kosdec_sfd_present *p, size_t index,
    enum kosdec_sfd_surface_color_kind kind, struct kosdec_sfd_surface_color *color) {
    struct kosdec_sfd_surface_point point;
    if(!color || (kind != KOSDEC_SFD_SURFACE_MODULATION && kind != KOSDEC_SFD_SURFACE_OFFSET) ||
       !kosdec_sfd_present_get_surface_point(p, index, &point))
        return false;

    uint32_t packed = kind == KOSDEC_SFD_SURFACE_MODULATION ? point.argb : point.offset_argb;
    *color = (struct kosdec_sfd_surface_color){
        .alpha = (packed >> 24) / 255.0f,
        .red = ((packed >> 16) & 0xff) / 255.0f,
        .green = ((packed >> 8) & 0xff) / 255.0f,
        .blue = (packed & 0xff) / 255.0f
    };
    return true;
}

bool sfd_present_set_frame_effect(struct kosdec_sfd_present *p,
    kosdec_sfd_frame_effect_fn effect, void *context, sfd_present_effect_latch_fn latch) {
    if(!p || p->in_effect || p->destroying || p->render_state == RENDER_CLOSING)
        return false;
    p->effect = effect;
    p->effect_context = effect ? context : NULL;
    p->effect_latch = latch;
    return true;
}

bool sfd_present_in_effect(const struct kosdec_sfd_present *p) {
    return p && p->in_effect;
}

static enum kosdec_sfd_present_result renderer_ready(const struct kosdec_sfd_present *p) {
    if(!p || !p->renderer.upload)
        return KOSDEC_SFD_PRESENT_INVALID;
    if(p->render_state != RENDER_OPEN || p->in_effect)
        return KOSDEC_SFD_PRESENT_BUSY;
    return p->paused ? KOSDEC_SFD_PRESENT_PAUSED : KOSDEC_SFD_PRESENT_OK;
}

static size_t render_slot(const struct kosdec_sfd_present *p, size_t offset) {
    size_t to_end = p->capacity - p->head;
    return offset < to_end ? p->head + offset : offset - to_end;
}

static enum kosdec_sfd_present_result request_step(struct kosdec_sfd_present *p, uint32_t ticks,
    bool allow_untimed) {
    if(p->count == p->current_idle)
        return KOSDEC_SFD_PRESENT_EMPTY;

    size_t slot = render_slot(p, p->current_idle);
    enum kosdec_sfd_present_result ready = frame_ready(p, &p->slots[slot], p->elapsed + ticks);
    if(ready != KOSDEC_SFD_PRESENT_FRAME && !(allow_untimed && ready == KOSDEC_SFD_PRESENT_UNTIMED))
        return ready == KOSDEC_SFD_PRESENT_UNTIMED ? KOSDEC_SFD_PRESENT_NO_CLOCK : ready;

    p->step_ticks = ticks;
    return KOSDEC_SFD_PRESENT_OK;
}

enum kosdec_sfd_present_result kosdec_sfd_present_request_step(struct kosdec_sfd_present *p,
    uint32_t fields_per_picture) {
    if(!p || !p->renderer.upload)
        return KOSDEC_SFD_PRESENT_INVALID;
    enum kosdec_sfd_present_result ready = step_clock(p, fields_per_picture, CLOCK_VSYNC);
    return ready == KOSDEC_SFD_PRESENT_OK ? request_step(p, fields_per_picture, false) : ready;
}

enum kosdec_sfd_present_result sfd_present_audio_step(struct kosdec_sfd_present *p,
    uint32_t ticks, struct kosdec_sfd_mpeg_frame *out, sfd_present_step_commit_fn commit,
    void *context) {
    if(!p || !commit || !!out == !!p->renderer.upload)
        return KOSDEC_SFD_PRESENT_INVALID;
    enum kosdec_sfd_present_result ready = step_clock(p, ticks, CLOCK_AUDIO);
    if(ready != KOSDEC_SFD_PRESENT_OK)
        return ready;
    if(out) {
        ready = pull_picture(p, out, ticks, true);
        if(ready == KOSDEC_SFD_PRESENT_FRAME || ready == KOSDEC_SFD_PRESENT_UNTIMED)
            commit(context, ticks);
        return ready;
    }
    ready = request_step(p, ticks, true);
    if(ready == KOSDEC_SFD_PRESENT_OK) {
        p->step_commit = commit;
        p->step_context = context;
    }
    return ready;
}

bool sfd_present_audio_step_pending(const struct kosdec_sfd_present *p) {
    return p->step_commit != NULL;
}

const struct kosdec_sfd_render_backend *sfd_present_backend(
    const struct kosdec_sfd_present *p) {
    return p && p->render_state != RENDER_STOPPED ? &p->renderer : NULL;
}

const struct kosdec_sfd_render_backend *sfd_present_bound_renderer(
    const struct kosdec_sfd_present *p) {
    return p && !p->destroying ? &p->renderer : NULL;
}

enum kosdec_sfd_present_result sfd_present_pin_surface(struct kosdec_sfd_present *p,
    size_t *slot, size_t *picture) {
    if(p->render_state != RENDER_OPEN || p->sampled || p->in_effect)
        return KOSDEC_SFD_PRESENT_BUSY;
    if(!p->rendering && !p->current_idle)
        return KOSDEC_SFD_PRESENT_EMPTY;

    p->sampled_slot = p->rendering ? render_slot(p, p->rendering - 1) : p->head;
    p->sampled = true;
    *slot = p->sampled_slot;
    *picture = p->slots[*slot].index;
    return KOSDEC_SFD_PRESENT_OK;
}

void sfd_present_unpin_surface(struct kosdec_sfd_present *p) {
    p->sampled = false;
}

bool kosdec_sfd_layout_auto(uint16_t source_width, uint16_t source_height,
    uint16_t viewport_width, uint16_t viewport_height,
    struct kosdec_sfd_auto_layout *layout) {
    if(!layout || !source_width || !source_height || !viewport_width || !viewport_height)
        return false;

    struct kosdec_sfd_auto_layout result = {
        .width = viewport_width, .height = viewport_height,
        .image_width = source_width, .image_height = source_height
    };
    switch(source_width) {
        case 320:
            result.x = (viewport_width - 640.0f) * 0.5f;
            result.width = 638.0f;
            result.image_x = 0.25f;
            result.image_width = 319.0f;
            break;
        case 352:
            result.image_x = 16.25f;
            result.image_width = 320.0f;
            break;
    }
    switch(source_height) {
        case 224:
        case 240:
            result.image_y = 0.25f;
            result.image_height = source_height - 1.0f;
            result.height = 2.0f * result.image_height;
            result.y = (viewport_height - result.height) * 0.5f;
            break;
        case 320:
        case 336:
            result.height = source_height == 320 ? 320.0f : 448.0f;
            result.y = (viewport_height - result.height) * 0.5f;
            break;
        case 448:
            result.y = 16.0f;
            result.height = 448.0f;
            break;
    }
    *layout = result;
    return true;
}

static enum kosdec_sfd_render_event submit_window(struct kosdec_sfd_present *p,
    size_t slot, size_t index, bool timed, const struct kosdec_sfd_display *d) {
    float x = d->x, y = d->y;
    float width = d->width == -1 ? p->viewport_width : d->width;
    float height = d->height == -1 ? p->viewport_height : d->height;
    float u = 0, v = 0;
    float u_span = p->layout.width, v_span = p->layout.height;
    if(p->draw_mode == KOSDEC_SFD_DRAW_AUTO) {
        struct kosdec_sfd_auto_layout layout;
        if(!kosdec_sfd_layout_auto(p->layout.width, p->layout.height,
           p->viewport_width, p->viewport_height, &layout))
            return KOSDEC_SFD_RENDER_ERROR;
        width = layout.width;
        height = layout.height;
        u = layout.image_x;
        v = layout.image_y;
        u_span = layout.image_width;
        v_span = layout.image_height;
        if(x == 0 && y == 0) {
            x = layout.x;
            y = layout.y;
        }
    }

    struct kosdec_sfd_surface_point points[4];
    const uint32_t argb = opaque_gray(d->brightness);
    const uint32_t offset = opaque_gray(d->brightness_offset);
    for(unsigned i = 0; i < 4; ++i) {
        points[i] = (struct kosdec_sfd_surface_point){
            .x = i & 1 ? x + width : x, .y = i & 2 ? y + height : y,
            .depth = d->depth,
            .image_x = i & 1 ? u + u_span : u, .image_y = i & 2 ? v + v_span : v,
            .argb = argb, .offset_argb = offset
        };
    }
    return p->renderer.submit_surfaces(p->renderer.context, slot, index, timed, d, points, 4);
}

static void acquire_effect(struct kosdec_sfd_present *p, size_t slot) {
    struct present_slot *picture = &p->slots[slot];
    if(p->effect) {
        struct kosdec_sfd_effect_frame frame = {
            .frame_number = p->load_count - 1, .picture_index = picture->index
        };
        if(picture->timing.has_pts) {
            uint64_t relative = (picture->timing.pts - p->picture_origin) & (PTS_WRAP - 1);
            if(relative != PTS_WRAP / 2) {
                frame.time = relative < PTS_WRAP / 2 ? (int64_t)relative :
                    (int64_t)relative - (int64_t)PTS_WRAP;
                frame.units_per_second = PTS_RATE;
            }
        }
        p->in_effect = true;
        p->effect(p->effect_context, &frame);
        p->in_effect = false;
        picture->effect_brightness = p->display.brightness;
        picture->effect_offset = p->display.brightness_offset;
        picture->effect_bound = true;
    }
    p->effect_latch(p->renderer.context, slot, picture->effect_bound);
}

enum kosdec_sfd_present_result kosdec_sfd_present_upload(struct kosdec_sfd_present *p) {
    enum kosdec_sfd_present_result ready = renderer_ready(p);
    if(ready != KOSDEC_SFD_PRESENT_OK &&
       !(ready == KOSDEC_SFD_PRESENT_PAUSED && p->step_ticks &&
         !p->rendering && !p->display_waiting))
        return ready;
    size_t offset = p->rendering + p->current_idle + p->display_waiting;
    if(offset == p->count)
        return KOSDEC_SFD_PRESENT_EMPTY;
    if(p->display_mode.update_count && offset >= texture_limit(&p->display_mode))
        return KOSDEC_SFD_PRESENT_RETRY;
    if(p->uploaded == UINT64_MAX)
        return KOSDEC_SFD_PRESENT_INVALID;

    size_t slot = render_slot(p, offset);
    struct present_slot *picture = &p->slots[slot];
    if(picture->unanchored)
        return KOSDEC_SFD_PRESENT_NO_CLOCK;
    if(!picture->load_acquired) {
        if(p->load_count == UINT64_MAX)
            return KOSDEC_SFD_PRESENT_INVALID;
        picture->load_acquired = true;
        ++p->load_count;
        if(p->effect_latch)
            acquire_effect(p, slot);
    }
    struct kosdec_sfd_mpeg_frame frame = frame_view(p, slot);
    enum kosdec_sfd_render_event event = p->renderer.upload(p->renderer.context, slot, &frame);
    if(event == KOSDEC_SFD_RENDER_RETRY)
        return KOSDEC_SFD_PRESENT_RETRY;
    if(event != KOSDEC_SFD_RENDER_OK) {
        finish_step(p, false);
        return KOSDEC_SFD_PRESENT_RENDER_ERROR;
    }
    ++p->display_waiting;
    ++p->uploaded;
    return KOSDEC_SFD_PRESENT_OK;
}

enum kosdec_sfd_present_result kosdec_sfd_present_draw(struct kosdec_sfd_present *p) {
    enum kosdec_sfd_present_result ready = renderer_ready(p);
    bool stepping = ready == KOSDEC_SFD_PRESENT_PAUSED && p->step_ticks && !p->rendering;
    if(ready != KOSDEC_SFD_PRESENT_OK && !stepping &&
       (ready != KOSDEC_SFD_PRESENT_PAUSED || !p->current_idle))
        return ready;
    if(stepping && !p->display_waiting)
        return KOSDEC_SFD_PRESENT_RETRY;
    if(!p->display_waiting && !p->current_idle)
        return KOSDEC_SFD_PRESENT_EMPTY;
    if(p->renderer.submit_surfaces && p->draw_mode == KOSDEC_SFD_DRAW_SURFACES &&
       !p->surface_count)
        return KOSDEC_SFD_PRESENT_INVALID;

    size_t slot = p->head;
    bool refresh = true;
    if((ready == KOSDEC_SFD_PRESENT_OK || stepping) && p->display_waiting) {
        slot = render_slot(p, p->rendering + p->current_idle);
        ready = frame_ready(p, &p->slots[slot], p->elapsed + (stepping ? p->step_ticks : 0));
        if(stepping && ready != KOSDEC_SFD_PRESENT_FRAME &&
           !(p->step_commit && ready == KOSDEC_SFD_PRESENT_UNTIMED))
            return ready == KOSDEC_SFD_PRESENT_UNTIMED ? KOSDEC_SFD_PRESENT_NO_CLOCK : ready;
        refresh = ready != KOSDEC_SFD_PRESENT_FRAME && ready != KOSDEC_SFD_PRESENT_UNTIMED;
    }
    if(refresh) {
        if(!p->current_idle)
            return ready;
        slot = p->head;
    } else if(p->current_idle && p->sampled && p->sampled_slot == p->head)
        return KOSDEC_SFD_PRESENT_RETRY;
    struct present_slot *picture = &p->slots[slot];

    const struct kosdec_sfd_display *display = &p->display;
    struct kosdec_sfd_display effect_display;
    if(picture->effect_bound) {
        effect_display = p->display;
        effect_display.brightness = picture->effect_brightness;
        effect_display.brightness_offset = picture->effect_offset;
        display = &effect_display;
    }
    enum kosdec_sfd_render_event event;
    if(p->renderer.submit_surfaces && p->draw_mode != KOSDEC_SFD_DRAW_SURFACES)
        event = submit_window(p, slot, picture->index, picture->timed, display);
    else if(p->renderer.submit_surfaces)
        event = p->renderer.submit_surfaces(p->renderer.context, slot, picture->index, picture->timed,
            display, p->surface_points, p->surface_count);
    else if(p->renderer.submit_picture)
        event = p->renderer.submit_picture(p->renderer.context, slot, picture->index,
            picture->timed, display);
    else
        event = p->renderer.submit(p->renderer.context, slot, picture->index, picture->timed);
    if(event == KOSDEC_SFD_RENDER_RETRY)
        return KOSDEC_SFD_PRESENT_RETRY;
    if(event == KOSDEC_SFD_RENDER_ERROR) {
        if(stepping)
            finish_step(p, false);
        return KOSDEC_SFD_PRESENT_RENDER_ERROR;
    }

    if(!refresh) {
        display_update_admitted(p);
        --p->display_waiting;
        if(p->current_idle)
            release_head(p);
    }
    p->current_idle = false;
    ++p->rendering;
    picture->refresh = refresh;
    picture->skipped = !p->renderer.submit && event == KOSDEC_SFD_RENDER_DROPPED;
    if(event == KOSDEC_SFD_RENDER_OK || picture->skipped)
        return KOSDEC_SFD_PRESENT_OK;
    p->abort_reason = SFD_PRESENT_FAILED;
    p->render_state = RENDER_CLOSING;
    return KOSDEC_SFD_PRESENT_RENDER_ERROR;
}

enum kosdec_sfd_present_result kosdec_sfd_present_retire(struct kosdec_sfd_present *p) {
    if(!p || !p->renderer.upload)
        return KOSDEC_SFD_PRESENT_INVALID;
    if(p->in_effect)
        return KOSDEC_SFD_PRESENT_BUSY;
    if(!p->rendering)
        return KOSDEC_SFD_PRESENT_EMPTY;
    if(p->sampled && p->sampled_slot == p->head)
        return KOSDEC_SFD_PRESENT_RETRY;

    struct present_slot *picture = &p->slots[p->head];
    enum kosdec_sfd_render_event event = picture->skipped
        ? KOSDEC_SFD_RENDER_DROPPED : p->renderer.retire(p->renderer.context, p->head);
    if(event == KOSDEC_SFD_RENDER_RETRY)
        return KOSDEC_SFD_PRESENT_RETRY;
    if(event != KOSDEC_SFD_RENDER_OK && event != KOSDEC_SFD_RENDER_DROPPED)
        return KOSDEC_SFD_PRESENT_RENDER_ERROR;
    if(event == KOSDEC_SFD_RENDER_OK && !picture->displayed) {
        ++p->displayed;
        picture->displayed = true;
    }
    bool dropped_step = p->step_ticks && event == KOSDEC_SFD_RENDER_DROPPED;
    if(p->step_ticks)
        finish_step(p, event == KOSDEC_SFD_RENDER_OK && p->render_state == RENDER_OPEN &&
            !p->destroying);
    --p->rendering;
    /* A reusable current picture is the sole completed head. Older
       receipts release their slots when a newer draw is already admitted.
       A dropped step cannot become the paused redraw picture. */
    if(p->redraw_enabled && p->render_state == RENDER_OPEN && !p->rendering && !dropped_step)
        p->current_idle = true;
    else
        release_head(p);
    return KOSDEC_SFD_PRESENT_OK;
}

static bool present_pass_valid(struct kosdec_sfd_present *const *members,
    size_t count, size_t capacity, const void *results) {
    if(count > capacity || (count && (!members || !results)))
        return false;
    for(size_t slot = 0; slot < count; ++slot) {
        if(!members[slot])
            continue;
        for(size_t previous = 0; previous < slot; ++previous)
            if(members[slot] == members[previous])
                return false;
    }
    return true;
}

bool kosdec_sfd_present_vsync_pass(struct kosdec_sfd_present *const *titles,
    size_t count, bool qualified, uint32_t field_counter,
    const struct kosdec_sfd_vsync_audio_sample *audio, bool *updated) {
    if(!present_pass_valid(titles, count, KOSDEC_SFD_PRESENT_UPLOAD_SLOTS, updated))
        return false;

    for(size_t slot = 0; slot < count; ++slot) {
        struct kosdec_sfd_present *present = titles[slot];
        (void)kosdec_sfd_present_observe_display_field(present, qualified, field_counter);
        if(present && present->clock == CLOCK_AUDIO)
            updated[slot] = qualified && audio &&
                kosdec_sfd_present_observe(present, audio[slot].qualified, audio[slot].source_frames);
        else
            updated[slot] = kosdec_sfd_present_observe_vsync(present, qualified, field_counter);
    }
    return true;
}

static void upload_pass(struct kosdec_sfd_present *const *titles,
    size_t count, enum kosdec_sfd_present_result *results) {
    for(size_t slot = 0; slot < count; ++slot)
        results[slot] = titles[slot] ? kosdec_sfd_present_upload(titles[slot]) : KOSDEC_SFD_PRESENT_EMPTY;
}

static void draw_pass(struct kosdec_sfd_present *const *renderers,
    size_t count, struct kosdec_sfd_draw_pass_result *results) {
    while(count) {
        size_t slot = --count;
        struct kosdec_sfd_present *present = renderers[slot];
        struct kosdec_sfd_draw_pass_result result = {KOSDEC_SFD_PRESENT_EMPTY, KOSDEC_SFD_PRESENT_EMPTY};
        if(present) {
            result.retire = kosdec_sfd_present_retire(present);
            result.draw = result.retire == KOSDEC_SFD_PRESENT_RENDER_ERROR ?
                KOSDEC_SFD_PRESENT_BUSY : kosdec_sfd_present_draw(present);
        }
        results[slot] = result;
    }
}

bool kosdec_sfd_present_upload_pass(struct kosdec_sfd_present *const *titles,
    size_t count, enum kosdec_sfd_present_result *results) {
    if(!present_pass_valid(titles, count, KOSDEC_SFD_PRESENT_UPLOAD_SLOTS, results))
        return false;
    upload_pass(titles, count, results);
    return true;
}

bool kosdec_sfd_present_draw_pass(struct kosdec_sfd_present *const *renderers,
    size_t count, struct kosdec_sfd_draw_pass_result *results) {
    if(!present_pass_valid(renderers, count, KOSDEC_SFD_PRESENT_DRAW_SLOTS, results))
        return false;
    draw_pass(renderers, count, results);
    return true;
}

bool kosdec_sfd_present_service_pass(struct kosdec_sfd_present *const *titles,
    size_t title_count, enum kosdec_sfd_present_result *uploads,
    struct kosdec_sfd_present *const *renderers, size_t renderer_count,
    struct kosdec_sfd_draw_pass_result *draws) {
    if(!present_pass_valid(titles, title_count, KOSDEC_SFD_PRESENT_UPLOAD_SLOTS, uploads) ||
       !present_pass_valid(renderers, renderer_count, KOSDEC_SFD_PRESENT_DRAW_SLOTS, draws))
        return false;
    upload_pass(titles, title_count, uploads);
    draw_pass(renderers, renderer_count, draws);
    return true;
}

enum kosdec_sfd_present_result sfd_present_stop(struct kosdec_sfd_present *p, bool title_stop) {
    if(p->in_effect)
        return KOSDEC_SFD_PRESENT_BUSY;
    if(title_stop) {
        p->title_stopping = true;
        p->valid = false;
    }
    if(p->render_state == RENDER_OPEN && !kosdec_sfd_present_drained(p))
        p->abort_reason = SFD_PRESENT_CANCELLED;
    p->render_state = RENDER_CLOSING;
    if(p->borrowed || p->rendering || p->sampled)
        return KOSDEC_SFD_PRESENT_BUSY;
    p->head = p->tail;
    p->count = p->display_waiting = 0;
    finish_step(p, false);
    p->current_idle = false;
    p->surface_points = NULL;
    p->surface_count = 0;
    p->render_state = RENDER_STOPPED;
    return KOSDEC_SFD_PRESENT_OK;
}

enum kosdec_sfd_present_result kosdec_sfd_present_stop_render(struct kosdec_sfd_present *p) {
    return p && p->renderer.upload ? sfd_present_stop(p, false) : KOSDEC_SFD_PRESENT_INVALID;
}

void sfd_present_begin_destroy(struct kosdec_sfd_present *p) {
    p->destroying = true;
}

bool kosdec_sfd_present_restart_render(struct kosdec_sfd_present *p) {
    if(!p || p->destroying || p->render_state != RENDER_STOPPED)
        return false;
    *p = (struct kosdec_sfd_present){
        .capacity = p->capacity, .layout = p->layout, .profile = p->profile,
        .frame_bytes = p->frame_bytes, .renderer = p->renderer, .display = p->display,
        .effect = p->effect, .effect_context = p->effect_context, .effect_latch = p->effect_latch,
        .display_configured = p->display_configured, .display_mode = p->display_mode,
        .draw_mode = p->draw_mode,
        .viewport_width = p->viewport_width, .viewport_height = p->viewport_height,
        .redraw_enabled = p->redraw_enabled
    };
    return true;
}

bool kosdec_sfd_present_get_render_counts(const struct kosdec_sfd_present *p,
    struct kosdec_sfd_render_counts *counts) {
    if(!p || !p->renderer.upload || !counts)
        return false;
    size_t held = p->rendering + p->current_idle;
    *counts = (struct kosdec_sfd_render_counts) {
        .decoded_waiting = p->count - p->display_waiting - held,
        .display_waiting = p->display_waiting,
        .rendering = held,
        .uploaded = p->uploaded, .displayed = p->displayed
    };
    return true;
}

bool kosdec_sfd_present_get_load_count(const struct kosdec_sfd_present *p, uint64_t *count) {
    if(!p || !p->renderer.upload || !count)
        return false;
    *count = p->load_count;
    return true;
}
