#include <kosdec/sfd_audio_stream.h>
#include "snd_retained_pcm.h"
#include "audio_workspace_internal.h"
#include "present_internal.h"
#include <errno.h>
#include <stdalign.h>
#include <string.h>

#define SOURCE_GENERATION UINT64_C(1)
#define ADX_GROUP_FRAMES 32u

struct kosdec_sfd_audio_stream {
    struct kosdec_sfd_audio *audio;
    struct kosdec_sfd_present *present;
    snd_retained_pcm_t *device;
    int16_t *pcm;
    size_t capacity, head, copied;
    uint32_t ring, session;
    uint64_t epoch;
    unsigned channels;
    int fault;
    bool sealed, started, stopping;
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
    return s->fault;
}

static size_t advance(const struct kosdec_sfd_audio_stream *s, size_t frames) {
    size_t index = s->head + frames;
    return index < s->capacity ? index : index - s->capacity;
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
    if(!s->channels && (r.frames || r.status == KOSDEC_ADX_DONE)) {
        struct kosdec_sfd_audio_info info;
        if(kosdec_sfd_audio_get_info(s->audio, &info) != KOSDEC_ADX_DONE ||
           info.adx.channels < 1 || info.adx.channels > 2)
            return fail(s, EPROTO);
        s->channels = info.adx.channels;
    }
    if(r.frames) {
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
            .frames = frames - real, .kind = s->status.codec_end
                ? SND_RETAINED_PCM_TERMINAL_SILENCE : SND_RETAINED_PCM_STARVATION
        };
    return n;
}

static int commit_fill(struct kosdec_sfd_audio_stream *s) {
    s->head = advance(s, s->copied);
    s->status.queued_frames -= s->copied;
    s->status.committed_frames += s->copied;
    s->copied = 0;
    if(!s->sealed && s->status.codec_end && !s->status.queued_frames) {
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

int kosdec_sfd_audio_stream_start(struct kosdec_sfd_audio_stream *s) {
    if(!s)
        return EINVAL;
    if(s->stopping)
        return ECANCELED;
    if(s->fault)
        return s->fault;
    if(s->device)
        return EBUSY;
    if(!s->status.codec_end && s->status.queued_frames < s->ring)
        return EAGAIN;

    struct kosdec_sfd_audio_info info;
    if(kosdec_sfd_audio_get_info(s->audio, &info) != KOSDEC_ADX_DONE ||
       (s->present && !info.has_first_pts))
        return fail(s, EINVAL);
    if(snd_retained_pcm_open(&s->device, s->channels, info.adx.sample_rate, s->ring,
        fill, s) < 0)
        return errno ? errno : EIO;
    if(snd_retained_pcm_start(s->device) < 0)
        return fail(s, errno);
    int error = commit_fill(s);
    if(error)
        return error;
    snd_retained_pcm_snapshot_t clock;
    if(snd_retained_pcm_query(s->device, s->sealed || s->status.committed_frames ?
        SOURCE_GENERATION : 0, &clock) < 0)
        return fail(s, errno);
    s->epoch = clock.epoch;
    s->session = clock.session;
    if(s->present && !sfd_present_start_audio(s->present, info.first_pts, info.adx.sample_rate))
        return fail(s, EBUSY);
    s->started = true;

    error = observe(s, &clock);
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
    snd_retained_pcm_snapshot_t clock;
    if(snd_retained_pcm_query(s->device, s->sealed || s->status.committed_frames ?
        SOURCE_GENERATION : 0, &clock) < 0)
        return fail(s, errno);
    int error = observe(s, &clock);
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
    if(s->device && snd_retained_pcm_stop(s->device, timeout) < 0)
        return errno ? errno : EIO;
    s->device = NULL;
    return 0;
}
