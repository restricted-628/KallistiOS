/* Copyright (C) 2026 Joseph Black */

#include <kosdec/sfd_playback.h>
#include <errno.h>
#include <stdalign.h>

#include "present_internal.h"
#include "title_internal.h"

struct kosdec_sfd_playback {
    struct kosdec_sfd_player *player;
    struct kosdec_sfd_audio *audio;
    struct kosdec_sfd_audio_stream *stream;
    struct kosdec_sfd_present *present;
    union kosdec_sfd_player_output output;
    enum kosdec_sfd_player_result loan;
    enum kosdec_sfd_vsync_cadence cadence;
    enum kosdec_sfd_sync_mode requested_sync, applied_sync;
    uint64_t field_pts, elapsed_fields;
    uint32_t field_counter, decode_lead;
    bool adaptive_sync, audio_disabled;
    bool has_field_pts, field_seen, field_valid;
    struct kosdec_sfd_audio_output held_output;
    uint64_t stop_count;
    uint32_t stop_scale;
    bool eof, started, tail, output_stopped, stopping, closing_audio, stopped, destroying;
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
    if(!p || p->destroying || (p->stopping && !p->stopped) ||
       (unsigned)mode > KOSDEC_SFD_SYNC_AUDIO)
        return false;
    p->requested_sync = mode;
    return true;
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

static int pump_title(struct kosdec_sfd_playback *p) {
    if(p->eof)
        return 0;
    if(p->loan == KOSDEC_SFD_PLAYER_OK) {
        enum kosdec_sfd_player_result r = kosdec_sfd_player_service(p->player, &p->output);
        switch(r) {
            case KOSDEC_SFD_PLAYER_AUDIO:
            case KOSDEC_SFD_PLAYER_VIDEO:
                p->loan = r;
                break;
            case KOSDEC_SFD_PLAYER_PROGRESS:
            case KOSDEC_SFD_PLAYER_NEED_INPUT:
                return 0;
            case KOSDEC_SFD_PLAYER_DONE:
                if(!p->audio_disabled && kosdec_sfd_audio_finish(p->audio) != KOSDEC_ADX_JOINT_OK)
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
        const struct kosdec_sfd_mpeg_frame *frame = &p->output.video;
        if(!p->has_field_pts && frame->timing.has_pts) {
            p->field_pts = frame->timing.pts;
            p->has_field_pts = true;
        }
        enum kosdec_sfd_present_result r = kosdec_sfd_present_stage(p->present, frame);
        if(r == KOSDEC_SFD_PRESENT_FULL)
            return EAGAIN;
        return r == KOSDEC_SFD_PRESENT_OK ? release_title(p) : EIO;
    }
    if(p->audio_disabled)
        return release_title(p);
    struct kosdec_sfd_packet *packet = &p->output.audio;
    size_t used;
    if(kosdec_sfd_audio_write(p->audio, packet, &used) != KOSDEC_ADX_JOINT_OK)
        return EIO;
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
    if(!p->has_field_pts) {
        struct kosdec_sfd_audio_info info;
        if(!p->audio_disabled && kosdec_sfd_audio_get_info(p->audio, &info) == KOSDEC_ADX_DONE &&
           info.has_first_pts) {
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
        struct kosdec_sfd_audio_info info;
        if(!audio || !audio->clock_valid ||
           kosdec_sfd_audio_get_info(p->audio, &info) != KOSDEC_ADX_DONE || !info.has_first_pts)
            return;
        clock = (struct kosdec_sfd_sync_clock) {
            .first_pts = info.first_pts, .audio_hz = info.adx.sample_rate,
            .source_frames = audio->source_frames, .audio_valid = true
        };
    }
    if(kosdec_sfd_present_set_sync_mode(p->present, mode, &clock))
        p->applied_sync = mode;
}

static int service(struct kosdec_sfd_playback *p, bool field_valid, uint32_t field_counter) {
    if(p->tail || p->audio_disabled) {
        int stop = stop_at_tail(p);
        if(stop)
            return stop;
        sample_fields(p, field_valid, field_counter);
        select_sync(p, NULL);
        if(p->adaptive_sync)
            (void)kosdec_sfd_title_observe_decode_clock(p->player, p->present, p->decode_lead);
        bool had_origin = p->has_field_pts;
        int r = pump_title(p);
        if(p->audio_disabled && !had_origin && p->has_field_pts && !r) {
            sample_fields(p, field_valid, field_counter);
            select_sync(p, NULL);
        }
        return r == EAGAIN ? 0 : r;
    }

    int r = 0;
    const bool polled = p->adaptive_sync && p->started;
    if(polled) {
        r = kosdec_sfd_audio_stream_poll(p->stream);
        if(r && r != EAGAIN)
            return r;
    }
    if(p->adaptive_sync) {
        struct kosdec_sfd_audio_stream_status audio;
        (void)kosdec_sfd_audio_stream_get_status(p->stream, &audio);
        sample_fields(p, field_valid, field_counter);
        select_sync(p, &audio);
        (void)kosdec_sfd_title_observe_decode_clock(p->player, p->present, p->decode_lead);
    }

    int input = pump_title(p);
    if(input && input != EAGAIN)
        return input;
    /* Bound one owner turn independently of FIFO or input capacity. */
    for(unsigned group = 0; group < 8; ++group) {
        struct kosdec_sfd_audio_stream_status status;
        (void)kosdec_sfd_audio_stream_get_status(p->stream, &status);
        if(status.codec_end)
            break;
        int r = kosdec_sfd_audio_stream_decode(p->stream);
        if(r == EAGAIN)
            break;
        if(r)
            return r;
    }

    sample_fields(p, field_valid, field_counter);
    if(!polled)
        r = p->started ? kosdec_sfd_audio_stream_poll(p->stream) :
                         kosdec_sfd_audio_stream_start(p->stream);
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
    if(!p)
        return EINVAL;
    if(sfd_present_in_effect(p->present))
        return EBUSY;
    if(p->stopping)
        return ECANCELED;
    if(!p->fault) {
        (void)kosdec_sfd_present_observe_display_field(p->present, field_valid, field_counter);
        p->fault = service(p, field_valid, field_counter);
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
