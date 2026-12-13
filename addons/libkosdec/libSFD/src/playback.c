/* Copyright (C) 2026 Joseph Black */

#include <kosdec/sfd_playback.h>
#include <kos/timer.h>
#include <errno.h>
#include <stdalign.h>

#include "audio_link_internal.h"
#include "mpeg_internal.h"
#include "present_internal.h"
#include "title_internal.h"

#define PTS_MASK ((UINT64_C(1) << 33) - 1)

struct kosdec_sfd_playback {
    struct kosdec_sfd_player *player;
    struct kosdec_sfd_audio *audio;
    struct kosdec_sfd_audio_stream *stream;
    struct kosdec_sfd_present *present;
    union kosdec_sfd_player_output output;
    enum kosdec_sfd_player_result loan;
    enum kosdec_sfd_vsync_cadence cadence;
    enum kosdec_sfd_sync_mode requested_sync, applied_sync;
    uint64_t field_pts, elapsed_fields, segment_anchor, pts_shift, previous_pts_shift;
    size_t audio_segment;
    uint32_t field_counter, decode_lead;
    uint32_t audio_field, audio_ms, audio_period_ms, decode_ms;
    bool adaptive_sync, audio_disabled;
    bool has_field_pts, field_seen, field_valid;
    bool linked, read_ahead, boundary_pending, need_anchor;
    struct kosdec_sfd_audio_output held_output;
    uint64_t stop_count;
    uint32_t stop_scale;
    bool eof, started, tail, output_stopped, stopping, closing_audio, stopped, destroying;
    bool paused, pause_pending;
    int fault;
};

size_t kosdec_sfd_playback_workspace_size(void) {
    return sizeof(struct kosdec_sfd_playback);
}

size_t kosdec_sfd_playback_workspace_alignment(void) {
    return alignof(struct kosdec_sfd_playback);
}

static bool bind_playback(struct kosdec_sfd_playback *p,
    struct kosdec_sfd_player *player, struct kosdec_sfd_audio *audio,
    struct kosdec_sfd_audio_stream *stream, struct kosdec_sfd_present *present,
    enum kosdec_sfd_vsync_cadence cadence, bool audio_disabled,
    const struct kosdec_sfd_audio_output *previous) {
    if(!player || !audio || !stream || !present || (unsigned)cadence > KOSDEC_SFD_VSYNC_VGA)
        return false;
    if(previous && !kosdec_sfd_audio_set_volume(audio, previous->tenths_db))
        return false;
    if(!kosdec_sfd_player_set_audio_enabled(player, !audio_disabled))
        return false;

    *p = (struct kosdec_sfd_playback) {
        .player = player, .audio = audio, .stream = stream, .present = present, .cadence = cadence,
        .requested_sync = KOSDEC_SFD_SYNC_AUDIO, .applied_sync = KOSDEC_SFD_SYNC_AUDIO,
        .audio_disabled = audio_disabled, .output_stopped = audio_disabled,
        .held_output = previous ? *previous :
            (struct kosdec_sfd_audio_output){.channels = 2, .pan = {-15, 15}}
    };
    return true;
}

struct kosdec_sfd_playback *kosdec_sfd_playback_init(void *workspace, size_t bytes,
    struct kosdec_sfd_player *player, struct kosdec_sfd_audio *audio,
    struct kosdec_sfd_audio_stream *stream, struct kosdec_sfd_present *present,
    enum kosdec_sfd_vsync_cadence cadence) {
    if(!workspace || bytes < sizeof(struct kosdec_sfd_playback) ||
       (uintptr_t)workspace % alignof(struct kosdec_sfd_playback))
        return NULL;
    struct kosdec_sfd_playback *p = workspace;
    return bind_playback(p, player, audio, stream, present, cadence,
        !kosdec_sfd_player_audio_enabled(player), NULL) ? p : NULL;
}

bool kosdec_sfd_playback_restart(struct kosdec_sfd_playback *p,
    struct kosdec_sfd_player *player, struct kosdec_sfd_audio *audio,
    struct kosdec_sfd_audio_stream *stream, struct kosdec_sfd_present *present,
    enum kosdec_sfd_vsync_cadence cadence) {
    if(!p || !p->stopped || p->destroying)
        return false;
    enum kosdec_sfd_sync_mode mode = p->requested_sync;
    bool adaptive = p->adaptive_sync;
    uint32_t lead = p->decode_lead;
    if(!bind_playback(p, player, audio, stream, present, cadence, p->audio_disabled, &p->held_output))
        return false;
    p->requested_sync = mode;
    p->adaptive_sync = adaptive;
    p->decode_lead = lead;
    return true;
}

bool kosdec_sfd_playback_set_audio_enabled(struct kosdec_sfd_playback *p, bool enabled) {
    if(!p || p->destroying || (p->stopping && !p->stopped))
        return false;

    if(!p->stopped) {
        struct kosdec_sfd_player_info info;
        kosdec_sfd_player_get_info(p->player, &info);
        if(p->fault || sfd_present_in_effect(p->present) ||
           info.state != KOSDEC_SFD_PLAYER_STOPPED ||
           !kosdec_sfd_player_set_audio_enabled(p->player, enabled))
            return false;
        p->output_stopped = !enabled;
    }
    p->audio_disabled = !enabled;
    return true;
}

bool kosdec_sfd_playback_request_sync(struct kosdec_sfd_playback *p,
    enum kosdec_sfd_sync_mode mode) {
    if(!p || p->destroying || (p->stopping && !p->stopped) || p->paused || p->pause_pending ||
       (unsigned)mode > KOSDEC_SFD_SYNC_AUDIO)
        return false;
    p->requested_sync = mode;
    return true;
}

int kosdec_sfd_playback_set_paused(struct kosdec_sfd_playback *p, bool paused,
    uint32_t timeout_ms) {
    if(!p || !timeout_ms)
        return EINVAL;
    if(sfd_present_in_effect(p->present))
        return EBUSY;
    if(!paused && sfd_present_audio_step_pending(p->present))
        return EBUSY;
    if(p->fault)
        return p->fault;
    if(!p->started || p->tail || p->stopping || p->applied_sync != KOSDEC_SFD_SYNC_AUDIO ||
       p->requested_sync != KOSDEC_SFD_SYNC_AUDIO)
        return ENOTSUP;
    int result = sfd_audio_stream_pause(p->stream, paused, timeout_ms, &p->fault);
    if(result == ETIMEDOUT && paused)
        p->pause_pending = true;
    if(!result) {
        p->pause_pending = false;
        p->paused = paused;
        kosdec_sfd_present_pause(p->present, paused);
        struct kosdec_sfd_player_info info;
        kosdec_sfd_player_get_info(p->player, &info);
        if(info.state == KOSDEC_SFD_PLAYER_PREPARING || info.state == KOSDEC_SFD_PLAYER_PLAYING)
            (void)kosdec_sfd_player_pause(p->player, paused);
    }
    return result;
}

bool kosdec_sfd_playback_set_synchronized(struct kosdec_sfd_playback *p, bool enabled) {
    return kosdec_sfd_playback_request_sync(p,
        enabled ? KOSDEC_SFD_SYNC_AUDIO : KOSDEC_SFD_SYNC_IMMEDIATE);
}

bool kosdec_sfd_playback_set_adaptive_sync(struct kosdec_sfd_playback *p,
    bool enabled, uint32_t lead_ticks) {
    if(!p || p->destroying || (p->stopping && !p->stopped))
        return false;
    if(p->adaptive_sync && !enabled)
        (void)sfd_player_set_clock_skip(p->player, false, 0);
    p->adaptive_sync = enabled;
    p->decode_lead = lead_ticks;
    return true;
}

bool kosdec_sfd_playback_request_volume(struct kosdec_sfd_playback *p, int tenths_db) {
    if(!p || p->destroying || (p->stopping && !p->stopped))
        return false;
    if(!p->stopped)
        return kosdec_sfd_audio_set_volume(p->audio, tenths_db);

    p->held_output.tenths_db = tenths_db < -999 ? -999 : tenths_db > 0 ? 0 : tenths_db;
    return true;
}

bool kosdec_sfd_playback_request_pan(struct kosdec_sfd_playback *p, unsigned channel, int pan) {
    if(!p || p->destroying || (p->stopping && !p->stopped))
        return false;
    if(!p->stopped) {
        struct kosdec_sfd_audio_output requested;
        if(!kosdec_sfd_audio_get_requested_output(p->audio, &requested))
            return false;
        if(requested.channels)
            return kosdec_sfd_audio_set_pan(p->audio, channel, pan);
    }
    if(channel >= p->held_output.channels)
        return false;

    p->held_output.pan[channel] = pan < -15 ? -15 : pan > 15 ? 15 : pan;
    return true;
}

bool kosdec_sfd_playback_get_requested_output(const struct kosdec_sfd_playback *p,
    struct kosdec_sfd_audio_output *out) {
    if(!p || !out)
        return false;
    if(p->closing_audio) {
        *out = p->held_output;
        return true;
    }

    struct kosdec_sfd_audio_output requested;
    if(!kosdec_sfd_audio_get_requested_output(p->audio, &requested))
        return false;
    if(!requested.channels) {
        const int16_t volume = requested.tenths_db;
        requested = p->held_output;
        requested.tenths_db = volume;
    }
    *out = requested;
    return true;
}

static int release_title(struct kosdec_sfd_playback *p) {
    if(p->loan == KOSDEC_SFD_PLAYER_OK)
        return 0;
    if(kosdec_sfd_player_release(p->player) != KOSDEC_SFD_PLAYER_OK)
        return EIO;
    p->loan = KOSDEC_SFD_PLAYER_OK;
    return 0;
}

static bool video_timeline(const struct kosdec_sfd_playback *p, uint64_t *shift) {
    if(p->read_ahead) {
        size_t video = sfd_player_linked_video_segment(p->player);
        if(video < p->audio_segment) {
            *shift = p->previous_pts_shift;
            return true;
        }
        if(video > p->audio_segment)
            return false;
    }
    if(p->need_anchor)
        return false;
    *shift = p->pts_shift;
    return true;
}

static int pump_title(struct kosdec_sfd_playback *p, bool input_only,
    const struct sfd_checkpoint *checkpoint) {
    if(p->eof || (input_only && p->loan == KOSDEC_SFD_PLAYER_VIDEO))
        return input_only ? EAGAIN : 0;
    if(p->boundary_pending) {
        struct kosdec_sfd_audio_stream_status audio;
        (void)kosdec_sfd_audio_stream_get_status(p->stream, &audio);
        if(!audio.codec_end)
            return input_only ? EAGAIN : 0;
    }
    if(p->loan == KOSDEC_SFD_PLAYER_OK) {
        enum kosdec_sfd_player_result r = input_only
            ? sfd_player_service_linked_input(p->player, &p->output)
            : sfd_player_service_checked(p->player, &p->output, checkpoint);
        if(p->fault) {
            /* An audio checkpoint failed inside this pull. Keep any returned
               loan for checked stop, without publishing the picture. */
            if(r == KOSDEC_SFD_PLAYER_VIDEO || r == KOSDEC_SFD_PLAYER_AUDIO)
                p->loan = r;
            return p->fault;
        }
        if(p->read_ahead && sfd_player_linked_input_end(p->player))
            sfd_audio_stream_link_finish(p->stream);
        switch(r) {
            case KOSDEC_SFD_PLAYER_AUDIO:
            case KOSDEC_SFD_PLAYER_VIDEO:
                p->loan = r;
                if(p->boundary_pending && (!p->read_ahead || r == KOSDEC_SFD_PLAYER_AUDIO)) {
                    int result = sfd_audio_stream_next_record(p->stream, &p->segment_anchor);
                    if(result)
                        return result;
                    p->boundary_pending = false;
                    p->need_anchor = true;
                    p->previous_pts_shift = p->pts_shift;
                    ++p->audio_segment;
                }
                break;
            case KOSDEC_SFD_PLAYER_PROGRESS:
                return 0;
            case KOSDEC_SFD_PLAYER_NEED_INPUT:
                return input_only ? EAGAIN : 0;
            case KOSDEC_SFD_PLAYER_SEGMENT_END:
                if(!p->linked)
                    return EPROTO;
                if(p->boundary_pending)
                    return p->read_ahead ? EBADMSG : EPROTO;
                if(p->need_anchor)
                    return EBADMSG;
                if(kosdec_sfd_audio_finish(p->audio) != KOSDEC_ADX_JOINT_OK)
                    return EIO;
                p->boundary_pending = true;
                return 0;
            case KOSDEC_SFD_PLAYER_DONE:
                if(p->linked)
                    sfd_audio_stream_link_finish(p->stream);
                else if(!p->audio_disabled && kosdec_sfd_audio_finish(p->audio) != KOSDEC_ADX_JOINT_OK)
                    return EIO;
                p->eof = true;
                return 0;
            case KOSDEC_SFD_PLAYER_ERROR: {
                struct kosdec_sfd_player_info info;
                kosdec_sfd_player_get_info(p->player, &info);
                return info.source_error ? info.source_error : EIO;
            }
            default:
                return EIO;
        }
    }
    if(p->loan == KOSDEC_SFD_PLAYER_VIDEO) {
        struct kosdec_sfd_mpeg_frame frame = p->output.video;
        uint64_t shift;
        bool anchored = video_timeline(p, &shift);
        if(anchored && shift)
            sfd_present_shift_timing(&frame.timing, shift);
        if(anchored && !p->has_field_pts && frame.timing.has_pts) {
            p->field_pts = frame.timing.pts;
            p->has_field_pts = true;
        }
        enum kosdec_sfd_present_result r = p->need_anchor
            ? sfd_present_stage_unanchored(p->present, &frame)
            : kosdec_sfd_present_stage(p->present, &frame);
        if(r == KOSDEC_SFD_PRESENT_FULL)
            return p->need_anchor && sfd_present_waiting_for_anchor(p->present) ? ENOBUFS : EAGAIN;
        return r == KOSDEC_SFD_PRESENT_OK ? release_title(p) : EIO;
    }
    if(p->audio_disabled)
        return release_title(p);
    struct kosdec_sfd_packet *packet = &p->output.audio;
    size_t used;
    if(kosdec_sfd_audio_write(p->audio, packet, &used) != KOSDEC_ADX_JOINT_OK)
        return EIO;
    uint64_t pts;
    if(p->need_anchor && sfd_audio_first_pts(p->audio, &pts)) {
        p->pts_shift = (p->segment_anchor - pts) & PTS_MASK;
        sfd_present_anchor_pictures(p->present, p->pts_shift);
        p->need_anchor = false;
    }
    if(used == packet->bytes)
        return release_title(p);
    packet->bytes -= used;
    packet->offset += used;
    packet->data += used;
    return 0;
}

static int stop_at_tail(struct kosdec_sfd_playback *p) {
    if(p->output_stopped)
        return 0;
    int r = kosdec_sfd_audio_stream_stop(p->stream, 10);
    if(r == ETIMEDOUT || r == EAGAIN)
        return 0;
    p->output_stopped = r == 0;
    return r;
}

static void sample_fields(struct kosdec_sfd_playback *p, bool qualified, uint32_t counter) {
    if(!p->has_field_pts && !p->audio_disabled) {
        uint32_t rate;
        struct kosdec_sfd_audio_info info;
        if(sfd_audio_stream_origin(p->stream, &p->field_pts, &rate)) {
            p->has_field_pts = true;
        } else if(kosdec_sfd_audio_get_info(p->audio, &info) == KOSDEC_ADX_DONE && info.has_first_pts) {
            p->field_pts = info.first_pts;
            p->has_field_pts = true;
        }
    }
    uint32_t delta = p->field_seen ? counter - p->field_counter : 0;
    p->field_valid = p->has_field_pts && qualified && delta < UINT32_C(0x80000000) &&
        delta <= UINT64_MAX - p->elapsed_fields;
    if(p->field_valid) {
        p->elapsed_fields += delta;
        p->field_counter = counter;
        p->field_seen = true;
    }
}

static void select_sync(struct kosdec_sfd_playback *p,
    const struct kosdec_sfd_audio_stream_status *audio) {
    enum kosdec_sfd_sync_mode mode = p->requested_sync;
    /* Keep a natural audio tail on its original published clock. Once
       the player has left that mode, audio cannot be selected again. */
    if(mode == KOSDEC_SFD_SYNC_AUDIO && (p->audio_disabled || (p->tail && p->applied_sync != mode)))
        mode = KOSDEC_SFD_SYNC_VSYNC;
    if(p->applied_sync == KOSDEC_SFD_SYNC_VSYNC ||
       (p->tail && p->applied_sync == KOSDEC_SFD_SYNC_AUDIO))
        (void)kosdec_sfd_present_observe_vsync(p->present, p->field_valid, p->field_counter);
    if(mode == p->applied_sync)
        return;
    if(mode == KOSDEC_SFD_SYNC_IMMEDIATE) {
        if(kosdec_sfd_present_set_sync_mode(p->present, mode, NULL))
            p->applied_sync = mode;
        return;
    }

    struct kosdec_sfd_sync_clock clock = {0};
    if(mode == KOSDEC_SFD_SYNC_VSYNC) {
        if(!p->field_valid)
            return;
        clock = (struct kosdec_sfd_sync_clock) {
            .first_pts = p->field_pts, .elapsed_fields = p->elapsed_fields,
            .field_counter = p->field_counter, .cadence = p->cadence, .field_valid = true
        };
    } else {
        uint64_t pts;
        uint32_t rate;
        if(!audio || !audio->clock_valid ||
           !sfd_audio_stream_origin(p->stream, &pts, &rate))
            return;
        clock = (struct kosdec_sfd_sync_clock) {
            .first_pts = pts, .audio_hz = rate,
            .source_frames = audio->source_frames, .audio_valid = true
        };
    }
    if(kosdec_sfd_present_set_sync_mode(p->present, mode, &clock))
        p->applied_sync = mode;
}

static void update_decode_clock(struct kosdec_sfd_playback *p) {
    uint64_t pts = 0, shift = 0;
    bool qualified = (p->read_ahead || !p->boundary_pending) && video_timeline(p, &shift) &&
        sfd_present_decode_cutoff(p->present, p->decode_lead, &pts);
    (void)sfd_player_set_clock_skip(p->player, qualified, (pts - shift) & PTS_MASK);
}

static int decode_audio(struct kosdec_sfd_playback *p, unsigned groups) {
    for(unsigned group = 0; group < groups; ++group) {
        struct kosdec_sfd_audio_stream_status status;
        (void)kosdec_sfd_audio_stream_get_status(p->stream, &status);
        if(status.codec_end)
            break;
        int result = kosdec_sfd_audio_stream_decode(p->stream);
        if(result == EAGAIN)
            break;
        if(result)
            return result;
    }
    return 0;
}

/* The interrupt only increments the field counter. The existing sound owner
   services buffered C0 here, never the player, its demux or the source. */
static int audio_due(struct kosdec_sfd_playback *p, uint32_t field, bool *polled) {
    if(!p)
        return EINVAL;
    if(p->stopping)
        return ECANCELED;
    if(p->fault || !p->started || p->tail || p->paused || p->pause_pending)
        return p->fault;
    if(sfd_present_in_effect(p->present))
        return EBUSY;
    uint32_t now = (uint32_t)timer_ms_gettime64();
    /* Return to a pending sample promptly, independently of the ADX
       production budget. Never issue a new challenge just to poll it. */
    bool pending = sfd_audio_refill_pending(p->stream);
    if(field == p->audio_field && now - p->audio_ms < (pending ? 1u : p->audio_period_ms))
        return 0;
    p->audio_field = field;
    p->audio_ms = now;
    int r = pending && now - p->decode_ms < p->audio_period_ms ? 0 :
        decode_audio(p, SFD_AUDIO_CHECK_GROUPS);
    if(!pending || now - p->decode_ms >= p->audio_period_ms)
        p->decode_ms = now;
    if(!r) {
        if(polled)
            *polled = true;
        r = kosdec_sfd_audio_stream_poll(p->stream);
    }
    if(r && r != EAGAIN)
        p->fault = r;
    return p->fault;
}

int sfd_playback_audio_due(struct kosdec_sfd_playback *p, uint32_t field) {
    return audio_due(p, field, NULL);
}

struct audio_watch {
    struct kosdec_sfd_playback *playback;
    const volatile uint32_t *field;
    bool polled;
};

static void service_during_picture(void *context) {
    struct audio_watch *watch = context;
    (void)audio_due(watch->playback, *watch->field, &watch->polled);
}

/* Advance the decoder and input by one bounded turn.
   In read-ahead mode audio can refill from adjacent PES windows without
   entering picture reconstruction a second time. */
static int feed(struct kosdec_sfd_playback *p, int *input, size_t *video_frames,
    const struct sfd_checkpoint *checkpoint) {
    *input = pump_title(p, false, checkpoint);
    if(*input && *input != EAGAIN)
        return *input;
    struct kosdec_sfd_player_info info = {0};
    if(p->read_ahead)
        kosdec_sfd_player_get_info(p->player, &info);
    *video_frames = info.video_frames;
    if(p->read_ahead && info.video_frames && !*input) {
        for(unsigned i = 0; i < 7; ++i) {
            int result = pump_title(p, true, NULL);
            if(result == EAGAIN)
                break;
            if(result)
                return result;
        }
    }
    /* Start consumes the entire initial ring. A running direct source
       needs the same bounded catch-up budget as linked read-ahead. */
    return decode_audio(p, p->started || p->read_ahead ? SFD_AUDIO_CHECK_GROUPS : 8);
}

enum kosdec_sfd_present_result kosdec_sfd_playback_step(struct kosdec_sfd_playback *p,
    uint32_t samples_per_picture, struct kosdec_sfd_mpeg_frame *out) {
    if(!p || !p->paused || p->stopping || p->destroying || p->fault || !samples_per_picture)
        return KOSDEC_SFD_PRESENT_INVALID;
    if(p->pause_pending || sfd_present_in_effect(p->present) ||
       sfd_present_audio_step_pending(p->present))
        return KOSDEC_SFD_PRESENT_BUSY;
    enum kosdec_sfd_present_result result = KOSDEC_SFD_PRESENT_RETRY;
    if(sfd_audio_stream_can_step(p->stream, samples_per_picture))
        result = sfd_present_audio_step(p->present, samples_per_picture, out,
            sfd_audio_stream_commit_step, p->stream);
    if(p->eof || (result != KOSDEC_SFD_PRESENT_EMPTY && result != KOSDEC_SFD_PRESENT_RETRY &&
       !(result == KOSDEC_SFD_PRESENT_NO_CLOCK && p->need_anchor)))
        return result;

    /* Only the producer takes a turn. The held cursor, draw, and device
       remain stationary until the caller retries and gets a receipt. */
    if(kosdec_sfd_player_pause(p->player, false) != KOSDEC_SFD_PLAYER_OK)
        return result;
    (void)sfd_player_set_clock_skip(p->player, false, 0);
    size_t video_frames;
    int input;
    p->fault = feed(p, &input, &video_frames, NULL);
    (void)kosdec_sfd_player_pause(p->player, true);
    return p->fault ? KOSDEC_SFD_PRESENT_RENDER_ERROR : KOSDEC_SFD_PRESENT_RETRY;
}

static int service(struct kosdec_sfd_playback *p, bool field_valid, uint32_t field_counter,
    const volatile uint32_t *live_field) {
    if(p->tail || p->audio_disabled) {
        int stop = stop_at_tail(p);
        if(stop)
            return stop;
        sample_fields(p, field_valid, field_counter);
        select_sync(p, NULL);
        if(p->adaptive_sync)
            update_decode_clock(p);
        bool had_origin = p->has_field_pts;
        int r = pump_title(p, false, NULL);
        if(p->audio_disabled && !had_origin && p->has_field_pts && !r) {
            sample_fields(p, field_valid, field_counter);
            select_sync(p, NULL);
        }
        return r == EAGAIN ? 0 : r;
    }

    int r = 0;
    struct audio_watch watch = {p, live_field, p->adaptive_sync && p->started};
    const struct sfd_checkpoint checkpoint = {service_during_picture, &watch};
    if(watch.polled) {
        p->audio_ms = (uint32_t)timer_ms_gettime64();
        p->audio_field = field_counter;
        r = kosdec_sfd_audio_stream_poll(p->stream);
        if(r && r != EAGAIN)
            return r;
    }
    if(p->adaptive_sync) {
        struct kosdec_sfd_audio_stream_status audio;
        (void)kosdec_sfd_audio_stream_get_status(p->stream, &audio);
        sample_fields(p, field_valid, field_counter);
        select_sync(p, &audio);
        update_decode_clock(p);
    }

    int input;
    size_t video_frames;
    int feed_error = feed(p, &input, &video_frames, p->started ? &checkpoint : NULL);
    if(feed_error)
        return feed_error;

    sample_fields(p, field_valid, field_counter);
    if(p->read_ahead && !p->started && !video_frames)
        return 0;
    if(!watch.polled) {
        p->audio_ms = (uint32_t)timer_ms_gettime64();
        p->audio_field = *live_field;
        r = p->started ? kosdec_sfd_audio_stream_poll(p->stream) :
                         kosdec_sfd_audio_stream_start(p->stream);
    }
    if(r && r != EAGAIN)
        return r;
    if(!p->started) {
        if(r == EAGAIN) {
            select_sync(p, NULL);
            /* The owner can drain the full picture queue while PCM prefills,
               including after the first qualified field is supplied. */
            bool can_present = p->applied_sync != KOSDEC_SFD_SYNC_AUDIO ||
                (p->requested_sync == KOSDEC_SFD_SYNC_VSYNC && p->has_field_pts);
            return input == EAGAIN && !can_present ? ENOBUFS : 0;
        }
        p->started = true;
        p->audio_period_ms = sfd_audio_poll_period_ms(p->stream);
    }
    struct kosdec_sfd_audio_stream_status status;
    (void)kosdec_sfd_audio_stream_get_status(p->stream, &status);
    select_sync(p, &status);
    if(status.source_output_end && p->field_valid) {
        if(p->applied_sync == KOSDEC_SFD_SYNC_AUDIO &&
           !kosdec_sfd_present_end_audio(p->present, status.source_frames, p->cadence, field_counter))
            return EPROTO;
        p->tail = true;
        return stop_at_tail(p);
    }
    return 0;
}

int kosdec_sfd_playback_service(struct kosdec_sfd_playback *p, bool field_valid, uint32_t field_counter) {
    return sfd_playback_service_clocked(p, field_valid, field_counter, &field_counter);
}

int sfd_playback_service_clocked(struct kosdec_sfd_playback *p, bool field_valid,
    uint32_t field_counter, const volatile uint32_t *live_field) {
    if(!p)
        return EINVAL;
    if(sfd_present_in_effect(p->present))
        return EBUSY;
    if(p->stopping)
        return ECANCELED;
    if(!p->fault && !p->linked && sfd_player_is_linked_program(p->player)) {
        if(p->audio_disabled)
            p->fault = ENOTSUP;
        else {
            p->linked = true;
            p->read_ahead = sfd_player_enable_linked_read_ahead(p->player);
            sfd_audio_stream_link(p->stream, p->read_ahead);
        }
    }
    if(!p->fault) {
        (void)kosdec_sfd_present_observe_display_field(p->present, field_valid, field_counter);
        if(!p->paused && !p->pause_pending) {
            p->fault = service(p, field_valid, field_counter, live_field);
            if(!p->fault && !p->eof)
                (void)kosdec_sfd_present_note_display_opportunity(p->present);
        }
    }
    return p->fault;
}

bool kosdec_sfd_playback_get_time(const struct kosdec_sfd_playback *p,
    uint64_t *count, uint32_t *units_per_second) {
    if(!p || !count || !units_per_second)
        return false;
    if(p->fault || (p->stopped && !p->destroying)) {
        *count = 0;
        *units_per_second = 1;
        return true;
    }
    if(p->stopping) {
        *count = p->stop_count;
        *units_per_second = p->stop_scale;
        return true;
    }
    return kosdec_sfd_title_get_time(p->player, p->present, count, units_per_second);
}

bool kosdec_sfd_playback_get_status(const struct kosdec_sfd_playback *p,
    enum kosdec_sfd_player_state *state) {
    if(!p || !state)
        return false;

    if(p->destroying)
        *state = KOSDEC_SFD_PLAYER_STOPPING;
    else if(p->stopped)
        *state = KOSDEC_SFD_PLAYER_STOPPED;
    else if(p->stopping)
        *state = KOSDEC_SFD_PLAYER_STOPPING;
    else if(p->fault)
        *state = KOSDEC_SFD_PLAYER_FAILED;
    else {
        (void)kosdec_sfd_title_get_status(p->player, p->present, state);
        if((*state == KOSDEC_SFD_PLAYER_PREPARING && p->started) ||
           (*state == KOSDEC_SFD_PLAYER_PLAYEND && (!p->eof || !p->output_stopped)))
            *state = KOSDEC_SFD_PLAYER_PLAYING;
    }
    return true;
}

bool kosdec_sfd_playback_finished(const struct kosdec_sfd_playback *p) {
    enum kosdec_sfd_player_state state;
    return kosdec_sfd_playback_get_status(p, &state) && state == KOSDEC_SFD_PLAYER_PLAYEND;
}

int kosdec_sfd_playback_stop(struct kosdec_sfd_playback *p, uint32_t timeout) {
    if(!p || !timeout)
        return EINVAL;
    if(sfd_present_in_effect(p->present))
        return EBUSY;
    if(p->stopped)
        return 0;
    if(!p->stopping) {
        (void)kosdec_sfd_playback_get_time(p, &p->stop_count, &p->stop_scale);
        p->stopping = true;
    }
    enum kosdec_sfd_present_result pictures = sfd_present_stop(p->present, true);
    int r = kosdec_sfd_audio_stream_stop(p->stream, timeout);
    if(r)
        return r;
    r = release_title(p);
    if(r)
        return r;
    enum kosdec_sfd_player_result retired = kosdec_sfd_player_stop(p->player);
    if(retired == KOSDEC_SFD_PLAYER_BUSY)
        return EAGAIN;
    if(retired != KOSDEC_SFD_PLAYER_OK)
        return retired == KOSDEC_SFD_PLAYER_ERROR && errno ? errno : EIO;
    if(pictures == KOSDEC_SFD_PRESENT_BUSY)
        return EAGAIN;
    if(!p->closing_audio) {
        (void)kosdec_sfd_playback_get_requested_output(p, &p->held_output);
        p->closing_audio = true;
    }
    if(kosdec_sfd_audio_close(p->audio) != KOSDEC_ADX_JOINT_OK)
        return EIO;
    p->paused = p->pause_pending = false;
    p->stopped = true;
    return 0;
}

int kosdec_sfd_playback_destroy(struct kosdec_sfd_playback_parts *parts, uint32_t timeout) {
    if(!parts || !timeout)
        return EINVAL;
    struct kosdec_sfd_playback *p = parts->playback;
    if(!p)
        return parts->title.player || parts->title.present || parts->audio || parts->stream ?
            EINVAL : 0;
    if(p->player != parts->title.player || p->present != parts->title.present ||
       p->audio != parts->audio || p->stream != parts->stream)
        return EINVAL;

    if(sfd_present_in_effect(parts->title.present))
        return EBUSY;
    p->destroying = true;
    sfd_player_begin_destroy(p->player);
    sfd_present_begin_destroy(p->present);
    int error = kosdec_sfd_playback_stop(p, timeout);
    if(error)
        return error;

    enum kosdec_sfd_player_result result = kosdec_sfd_title_destroy(&parts->title);
    if(result == KOSDEC_SFD_PLAYER_BUSY)
        return EAGAIN;
    if(result != KOSDEC_SFD_PLAYER_OK)
        return result == KOSDEC_SFD_PLAYER_ERROR && errno ? errno : EIO;
    *parts = (struct kosdec_sfd_playback_parts){0};
    return 0;
}
