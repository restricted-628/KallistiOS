/* Copyright (C) 2026 Joseph Black */

#include <kosdec/sfd_audio_stream.h>
#include "snd_retained_pcm.h"
#include "snd_retained_gain.h"
#include "snd_retained_start_tl.h"
#include "adx_gain_internal.h"
#include "audio_workspace_internal.h"
#include "audio_link_internal.h"
#include "present_internal.h"
#include <errno.h>
#include <stdalign.h>
#include <string.h>

#define SOURCE_GENERATION UINT64_C(1)
#define ADX_GROUP_FRAMES 32u
#define PTS_WRAP (UINT64_C(1) << 33)
#define PTS_RATE UINT64_C(90000)

struct kosdec_sfd_audio_stream {
    struct kosdec_sfd_audio *audio;
    struct kosdec_sfd_present *present;
    snd_retained_pcm_t *device;
    int16_t *pcm;
    size_t capacity, head, copied;
    uint32_t ring, session, sample_rate;
    uint64_t epoch, gain_request, first_pts;
    int gain_requested, gain_applied;
    uint8_t gain_tl;
    unsigned channels;
    int fault;
    bool sealed, started, stopping, gain_enabled, gain_valid, close_pending;
    bool linked, read_ahead, final_record, record_format_checked, has_first_pts;
    struct kosdec_sfd_audio_stream_status status;
};

size_t kosdec_sfd_audio_stream_workspace_size(void) {
    return sizeof(struct kosdec_sfd_audio_stream);
}

size_t kosdec_sfd_audio_stream_workspace_alignment(void) {
    return alignof(struct kosdec_sfd_audio_stream);
}

bool sfd_audio_stream_capacity_valid(size_t capacity, uint32_t ring) {
    return capacity <= SIZE_MAX / (2 * sizeof(int16_t)) &&
           ring >= 1024 && ring <= 32768 && !(ring % ADX_GROUP_FRAMES) && capacity >= ring;
}

struct kosdec_sfd_audio_stream *kosdec_sfd_audio_stream_init(
    void *workspace, size_t bytes, struct kosdec_sfd_audio *audio,
    struct kosdec_sfd_present *present, int16_t *pcm, size_t capacity,
    uint32_t ring) {
    if(!workspace || bytes < sizeof(struct kosdec_sfd_audio_stream) ||
       (uintptr_t)workspace % alignof(struct kosdec_sfd_audio_stream) ||
       !audio || !pcm || (uintptr_t)pcm % alignof(int16_t) ||
       !sfd_audio_stream_capacity_valid(capacity, ring))
        return NULL;
    struct kosdec_sfd_audio_stream *s = workspace;
    *s = (struct kosdec_sfd_audio_stream) {
        .audio = audio, .present = present, .pcm = pcm, .capacity = capacity, .ring = ring
    };
    return s;
}

static void invalidate_clock(struct kosdec_sfd_audio_stream *s) {
    s->status.clock_valid = false;
    s->status.source_output_end = false;
    if(s->present && s->started)
        (void)kosdec_sfd_present_observe(s->present, false, 0);
}

static int fail(struct kosdec_sfd_audio_stream *s, int error) {
    if(!s->fault)
        s->fault = error > 0 && error != EAGAIN ? error : EIO;
    invalidate_clock(s);
    s->gain_valid = false;
    return s->fault;
}

static size_t advance(const struct kosdec_sfd_audio_stream *s, size_t frames) {
    size_t index = s->head + frames;
    return index < s->capacity ? index : index - s->capacity;
}

static bool final_audio(const struct kosdec_sfd_audio_stream *s) {
    return s->status.codec_end && (!s->linked || s->final_record);
}

void sfd_audio_stream_link(struct kosdec_sfd_audio_stream *s, bool read_ahead) {
    s->linked = true;
    s->read_ahead = read_ahead;
}

void sfd_audio_stream_link_finish(struct kosdec_sfd_audio_stream *s) {
    s->final_record = true;
}

bool sfd_audio_stream_origin(const struct kosdec_sfd_audio_stream *s,
    uint64_t *pts, uint32_t *hz) {
    if(!s->has_first_pts)
        return false;
    *pts = s->first_pts;
    *hz = s->sample_rate;
    return true;
}

int sfd_audio_stream_next_record(struct kosdec_sfd_audio_stream *s, uint64_t *anchor) {
    if(!s->linked || s->final_record || !s->status.codec_end)
        return EBUSY;
    if(!s->has_first_pts)
        return EBADMSG;
    uint64_t frames = s->status.committed_frames + s->status.queued_frames;
    uint64_t whole = frames / s->sample_rate;
    if(whole > (PTS_WRAP / 2 - 1) / PTS_RATE)
        return ERANGE;
    uint64_t ticks = whole * PTS_RATE + (frames % s->sample_rate) * PTS_RATE / s->sample_rate;
    if(ticks >= PTS_WRAP / 2)
        return ERANGE;
    int result = sfd_audio_next_record(s->audio);
    if(result)
        return result;
    s->record_format_checked = s->status.codec_end = false;
    *anchor = (s->first_pts + ticks) & (PTS_WRAP - 1);
    return 0;
}

int kosdec_sfd_audio_stream_decode(struct kosdec_sfd_audio_stream *s) {
    if(!s)
        return EINVAL;
    if(s->stopping)
        return ECANCELED;
    if(s->fault)
        return s->fault;
    if(s->status.codec_end)
        return 0;
    if(s->capacity - s->status.queued_frames < ADX_GROUP_FRAMES)
        return EAGAIN;

    int16_t group[2 * ADX_GROUP_FRAMES];
    struct kosdec_adx_joint_read_result r = kosdec_sfd_audio_read(s->audio, group, ADX_GROUP_FRAMES);
    if(r.joint_status != KOSDEC_ADX_JOINT_OK)
        return fail(s, EIO);
    if(r.status > KOSDEC_ADX_DONE)
        return fail(s, r.status == KOSDEC_ADX_UNSUPPORTED ? ENOTSUP :
                       r.status == KOSDEC_ADX_IO_ERROR ? EIO : EBADMSG);
    if(!s->record_format_checked && (r.frames || r.status == KOSDEC_ADX_DONE)) {
        struct kosdec_sfd_audio_info info;
        if(kosdec_sfd_audio_get_info(s->audio, &info) != KOSDEC_ADX_DONE ||
           info.adx.channels < 1 || info.adx.channels > 2 || !info.adx.sample_rate)
            return fail(s, EPROTO);
        if(s->channels) {
            if(s->channels != info.adx.channels || s->sample_rate != info.adx.sample_rate)
                return fail(s, ENOTSUP);
        } else {
            s->channels = info.adx.channels;
            s->sample_rate = info.adx.sample_rate;
            s->has_first_pts = info.has_first_pts;
            s->first_pts = info.first_pts;
        }
        s->record_format_checked = true;
    }
    if(r.frames) {
        if(r.frames > UINT64_MAX - s->status.committed_frames - s->status.queued_frames)
            return fail(s, EOVERFLOW);
        size_t tail = advance(s, s->status.queued_frames);
        size_t first = s->capacity - tail;
        if(first > r.frames)
            first = r.frames;
        size_t stride = s->channels;
        memcpy(s->pcm + tail * stride, group, first * stride * sizeof(*group));
        memcpy(s->pcm, group + first * stride, (r.frames - first) * stride * sizeof(*group));
        s->status.queued_frames += r.frames;
    }
    s->status.codec_end = r.status == KOSDEC_ADX_DONE;
    return !r.frames && r.status != KOSDEC_ADX_MORE && !s->status.codec_end ? EAGAIN : 0;
}

static int fill(void *context, int16_t *pcm, uint32_t frames,
    snd_retained_pcm_span_t *spans, unsigned capacity) {
    struct kosdec_sfd_audio_stream *s = context;
    size_t real = s->status.queued_frames - s->copied;
    if(real > frames)
        real = frames;
    unsigned count = (real != 0) + (real < frames);
    if(capacity < count) {
        errno = ENOSPC;
        return -1;
    }

    unsigned n = 0;
    if(real) {
        size_t head = advance(s, s->copied);
        size_t first = s->capacity - head;
        if(first > real)
            first = real;
        size_t stride = s->channels;
        memcpy(pcm, s->pcm + head * stride, first * stride * sizeof(*pcm));
        memcpy(pcm + first * stride, s->pcm, (real - first) * stride * sizeof(*pcm));
        spans[n++] = (snd_retained_pcm_span_t) {
            .generation = SOURCE_GENERATION, .first_frame = s->status.committed_frames + s->copied,
            .frames = real, .kind = SND_RETAINED_PCM_SOURCE
        };
        s->copied += real;
    }
    if(real < frames)
        spans[n++] = (snd_retained_pcm_span_t) {
            .frames = frames - real, .kind = final_audio(s)
                ? SND_RETAINED_PCM_TERMINAL_SILENCE : SND_RETAINED_PCM_STARVATION
        };
    return n;
}

static int commit_fill(struct kosdec_sfd_audio_stream *s) {
    s->head = advance(s, s->copied);
    s->status.queued_frames -= s->copied;
    s->status.committed_frames += s->copied;
    s->copied = 0;
    if(!s->sealed && final_audio(s) && !s->status.queued_frames) {
        if(snd_retained_pcm_seal(s->device, SOURCE_GENERATION, s->status.committed_frames) < 0)
            return fail(s, errno);
        s->sealed = true;
    }
    return 0;
}

static int observe(struct kosdec_sfd_audio_stream *s, const snd_retained_pcm_snapshot_t *clock) {
    if(clock->first_error)
        return fail(s, clock->first_error);
    if(clock->epoch != s->epoch || clock->session != s->session ||
       clock->software_stopped)
        return fail(s, ESTALE);
    if(!clock->valid) {
        invalidate_clock(s);
        return EAGAIN;
    }
    if(clock->source_frames < s->status.source_frames ||
       clock->source_frames > s->status.committed_frames ||
       clock->source_frames != clock->next_source_frame ||
       clock->generation != (s->sealed || s->status.committed_frames ? SOURCE_GENERATION : 0) ||
       (clock->source_output_end && (!s->sealed || clock->source_frames != s->status.committed_frames)))
        return fail(s, EPROTO);

    s->status.source_frames = clock->source_frames;
    s->status.source_output_end = clock->source_output_end;
    s->status.clock_valid = true;
    if(s->present)
        (void)kosdec_sfd_present_observe(s->present, true, clock->source_frames);
    return 0;
}

int kosdec_sfd_audio_stream_enable_gain(struct kosdec_sfd_audio_stream *s) {
    if(!s)
        return EINVAL;
    if(s->device || s->stopping || s->fault)
        return EBUSY;
    if((s->ring != 8192 && s->ring != 20480) ||
       (s->channels && s->channels != 1))
        return ENOTSUP;
    s->gain_enabled = true;
    return 0;
}

bool kosdec_sfd_audio_stream_get_applied_volume(const struct kosdec_sfd_audio_stream *s,
    int *tenths_db) {
    if(!s || !s->gain_valid || !tenths_db)
        return false;
    *tenths_db = s->gain_applied;
    return true;
}

static int begin_gain(struct kosdec_sfd_audio_stream *s) {
    if(!s->gain_enabled || s->gain_request || !s->status.clock_valid ||
       s->status.source_output_end)
        return 0;
    int requested;
    if(!kosdec_sfd_audio_get_volume(s->audio, &requested))
        return EPROTO;
    if(requested == s->gain_applied)
        return 0;
    uint8_t tl = legacy_gain_tl(requested);
    if(tl == s->gain_tl) {
        s->gain_applied = requested;
        return 0;
    }
    if(snd_retained_pcm_gain_begin(s->device, tl, tl, &s->gain_request) < 0)
        return errno == EAGAIN ? 0 : (errno ? errno : EIO);
    s->gain_requested = requested;
    return 0;
}

static int settle_gain(struct kosdec_sfd_audio_stream *s) {
    if(!s->gain_request)
        return 0;
    snd_retained_gain_status_t gain;
    if(snd_retained_pcm_gain_status(s->device, s->gain_request, &gain) < 0)
        return errno ? errno : EIO;
    if(gain.epoch != s->epoch || gain.session != s->session ||
       gain.request != s->gain_request)
        return ESTALE;
    if(gain.state == SND_RETAINED_GAIN_PENDING)
        return 0;
    if(gain.state == SND_RETAINED_GAIN_FAILED)
        return gain.error ? gain.error : EIO;
    uint8_t tl = legacy_gain_tl(s->gain_requested);
    if(gain.state != SND_RETAINED_GAIN_APPLIED || gain.error ||
       gain.admitted != SND_RETAINED_GAIN_LEFT ||
       gain.applied != SND_RETAINED_GAIN_LEFT ||
       gain.acknowledged != SND_RETAINED_GAIN_LEFT || gain.rejected || gain.unknown ||
       gain.requested_tl[0] != tl || gain.acknowledged_tl[0] != tl ||
       gain.requested_tl[1] || gain.acknowledged_tl[1])
        return EPROTO;
    s->gain_request = 0;
    s->gain_tl = tl;
    s->gain_applied = s->gain_requested;
    return 0;
}

int kosdec_sfd_audio_stream_start(struct kosdec_sfd_audio_stream *s) {
    if(!s)
        return EINVAL;
    if(s->stopping)
        return ECANCELED;
    if(s->fault)
        return s->fault;
    if(s->device)
        return EBUSY;
    if(!final_audio(s) && s->status.queued_frames < s->ring)
        return EAGAIN;

    if(!s->sample_rate || (s->present && !s->has_first_pts))
        return fail(s, EINVAL);
    int volume = 0;
    if(s->gain_enabled) {
        if(s->channels != 1 || s->sample_rate != 44100)
            return fail(s, ENOTSUP);
        if(!kosdec_sfd_audio_get_volume(s->audio, &volume))
            return fail(s, EPROTO);
    }
    if(snd_retained_pcm_open(&s->device, s->channels, s->sample_rate, s->ring,
        fill, s) < 0)
        return errno ? errno : EIO;
    uint8_t tl = s->gain_enabled ? legacy_gain_tl(volume) : 0;
    int started = s->gain_enabled ? snd_retained_pcm_start_with_tl(s->device, tl, tl) :
        snd_retained_pcm_start(s->device);
    if(started < 0) {
        s->close_pending = s->gain_enabled;
        return fail(s, errno);
    }
    int error = commit_fill(s);
    if(error)
        return error;
    snd_retained_pcm_snapshot_t clock;
    if(snd_retained_pcm_query(s->device, s->sealed || s->status.committed_frames ?
        SOURCE_GENERATION : 0, &clock) < 0)
        return fail(s, errno);
    s->epoch = clock.epoch;
    s->session = clock.session;
    if(s->present && !sfd_present_start_audio(s->present, s->first_pts, s->sample_rate))
        return fail(s, EBUSY);
    s->started = true;

    error = observe(s, &clock);
    if(!s->fault && s->gain_enabled) {
        s->gain_tl = tl;
        s->gain_applied = volume;
        s->gain_valid = true;
    }
    return error == EAGAIN && !s->fault ? 0 : error;
}

int kosdec_sfd_audio_stream_poll(struct kosdec_sfd_audio_stream *s) {
    if(!s)
        return EINVAL;
    if(s->stopping)
        return ECANCELED;
    if(s->fault)
        return s->fault;
    if(!s->started)
        return EINVAL;

    snd_retained_pcm_snapshot_t clock;
    if(s->read_ahead && !final_audio(s) && s->status.queued_frames < s->ring / 2) {
        /* A retained poll can immediately write a half-ring. Leave that
           write pending until the producer has a whole half or true EOF.
           The query has no device I/O and detects an expired cursor proof. */
        if(snd_retained_pcm_query(s->device, SOURCE_GENERATION, &clock) < 0)
            return fail(s, errno);
        int result = observe(s, &clock);
        if(result == EAGAIN && clock.clock_error == ETIMEDOUT)
            return fail(s, EOVERFLOW);
        return result ? result : EAGAIN;
    }

    int error = begin_gain(s);
    if(error)
        return fail(s, error);
    int retry = 0;
    if(snd_retained_pcm_poll(s->device) < 0) {
        if(errno != EAGAIN || s->copied)
            return fail(s, errno);
        retry = EAGAIN;
    } else {
        int error = commit_fill(s);
        if(error)
            return error;
    }
    if(snd_retained_pcm_query(s->device, s->sealed || s->status.committed_frames ?
        SOURCE_GENERATION : 0, &clock) < 0)
        return fail(s, errno);
    error = settle_gain(s);
    if(error)
        return fail(s, error);
    error = observe(s, &clock);
    return error ? error : retry;
}

bool kosdec_sfd_audio_stream_get_status(const struct kosdec_sfd_audio_stream *s,
    struct kosdec_sfd_audio_stream_status *status) {
    if(!s || !status)
        return false;
    *status = s->status;
    return true;
}

int kosdec_sfd_audio_stream_stop(struct kosdec_sfd_audio_stream *s, uint32_t timeout) {
    if(!s || !timeout)
        return EINVAL;
    s->stopping = true;
    invalidate_clock(s);
    s->gain_valid = false;
    if(s->close_pending) {
        if(snd_retained_pcm_close(s->device) == 0)
            s->device = NULL;
        else if(errno != EBUSY)
            return errno ? errno : EIO;
        s->close_pending = false;
    }
    if(s->device && snd_retained_pcm_stop(s->device, timeout) < 0)
        return errno ? errno : EIO;
    s->device = NULL;
    return 0;
}
