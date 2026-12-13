/* Copyright (C) 2026 Joseph Black */

#include <kosdec/sfd_audio_stream.h>
#include "snd_retained_pcm.h"
#include "snd_retained_gain.h"
#include "snd_retained_pan.h"
#include "snd_retained_start_tl.h"
#include "adx_gain_internal.h"
#include "audio_workspace_internal.h"
#include "audio_link_internal.h"
#include "present_internal.h"
#ifdef MEDIA_SFD_FLYCAST_PAUSE
#include "snd_flycast_pcm16_pause.h"
#endif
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
    uint64_t discarded_before_submit;
    uint32_t ring, session, sample_rate;
    uint64_t epoch, gain_request, pan_request, first_pts;
    int gain_requested, gain_applied;
    uint8_t gain_tl;
    int8_t pan_requested[2], pan_applied[2];
    unsigned channels;
    int fault;
    bool sealed, started, stopping, gain_enabled, gain_valid, close_pending;
    bool refill_pending;
    bool pan_enabled, pan_valid;
    bool linked, read_ahead, final_record, record_format_checked, has_first_pts;
#ifdef MEDIA_SFD_FLYCAST_PAUSE
    snd_ordinary_pcm16_t *ordinary;
    int16_t *history, *resume_pcm;
    uint64_t source_base, local_written, real_end, cut, last_local;
    uint32_t preroll;
    bool cut_pending, held, drained_at_cut;
#endif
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
    s->pan_valid = false;
    return s->fault;
}

static size_t advance(const struct kosdec_sfd_audio_stream *s, size_t frames) {
    size_t index = s->head + frames;
    return index < s->capacity ? index : index - s->capacity;
}

static bool final_audio(const struct kosdec_sfd_audio_stream *s) {
    return s->status.codec_end && (!s->linked || s->final_record);
}

/* Called after successful START. Leave another service opportunity before
   a half-ring expires, even for small rings or a missing VBlank. */
uint32_t sfd_audio_poll_period_ms(const struct kosdec_sfd_audio_stream *s) {
    uint32_t frames = s->ring / 4u;
    /* Allow for partial ADX groups at chunk boundaries. */
    const uint32_t budget = SFD_AUDIO_CHECK_GROUPS * ADX_GROUP_FRAMES / 2u;
    if(frames > budget)
        frames = budget;
    uint32_t period = frames * 1000u / s->sample_rate;
    return period ? period : 1;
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
    uint64_t frames = s->status.committed_frames + s->discarded_before_submit +
        s->status.queued_frames;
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
        if(r.frames > UINT64_MAX - s->status.committed_frames - s->discarded_before_submit -
           s->status.queued_frames)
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

static void copy_fifo(const struct kosdec_sfd_audio_stream *s, int16_t *pcm,
    size_t offset, size_t frames) {
    size_t head = advance(s, offset);
    size_t first = s->capacity - head;
    if(first > frames)
        first = frames;
    const size_t stride = s->channels;
    memcpy(pcm, s->pcm + head * stride, first * stride * sizeof(*pcm));
    memcpy(pcm + first * stride, s->pcm, (frames - first) * stride * sizeof(*pcm));
}

static void consume_fifo(struct kosdec_sfd_audio_stream *s, size_t frames) {
    s->head = advance(s, frames);
    s->status.queued_frames -= frames;
    s->status.committed_frames += frames;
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
        copy_fifo(s, pcm, s->copied, real);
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
    consume_fifo(s, s->copied);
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
#ifdef MEDIA_SFD_FLYCAST_PAUSE
    if(s->history)
        return ENOTSUP;
#endif
    if(s->ring != 20480 && (s->ring != 8192 || s->channels > 1))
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
    if(!s->gain_enabled || s->gain_request || s->pan_request || !s->status.clock_valid ||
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
    bool stereo = s->channels == 2;
    unsigned mask = SND_RETAINED_GAIN_LEFT | (stereo ? SND_RETAINED_GAIN_RIGHT : 0);
    uint8_t right_tl = stereo ? tl : 0;
    if(gain.state != SND_RETAINED_GAIN_APPLIED || gain.error ||
       gain.admitted != mask || gain.applied != mask || gain.acknowledged != mask ||
       gain.rejected || gain.unknown ||
       gain.requested_tl[0] != tl || gain.acknowledged_tl[0] != tl ||
       gain.requested_tl[1] != right_tl || gain.acknowledged_tl[1] != right_tl)
        return EPROTO;
    s->gain_request = 0;
    s->gain_tl = tl;
    s->gain_applied = s->gain_requested;
    return 0;
}

int kosdec_sfd_audio_stream_enable_pan(struct kosdec_sfd_audio_stream *s) {
    if(!s)
        return EINVAL;
    if(s->device || s->stopping || s->fault)
        return EBUSY;
#ifdef MEDIA_SFD_FLYCAST_PAUSE
    if(s->history)
        return ENOTSUP;
#endif
    if(s->ring != 20480 && (s->ring != 8192 || s->channels > 1))
        return ENOTSUP;
    s->pan_enabled = true;
    return 0;
}

bool kosdec_sfd_audio_stream_get_applied_pan(const struct kosdec_sfd_audio_stream *s,
    unsigned channel, int *pan) {
    if(!s || !s->pan_valid || channel >= s->channels || !pan)
        return false;
    *pan = s->pan_applied[channel];
    return true;
}

/* Final device values for the 31 clamped title requests. */
static uint8_t pan_register_value(int pan) {
    static const uint8_t by_request[31] = {
        31, 31, 31, 31, 31, 31, 31, 31, 26, 22, 20, 19, 18, 0, 0,
        0,
        0, 1, 2, 3, 4, 6, 11, 15, 15, 15, 15, 15, 15, 15, 15
    };
    return by_request[pan + 15];
}

static int get_pan(const struct kosdec_sfd_audio_stream *s,
    struct kosdec_sfd_audio_output *settings) {
    return kosdec_sfd_audio_get_requested_output(s->audio, settings) &&
        settings->channels == s->channels ? 0 : EPROTO;
}

static int begin_pan(struct kosdec_sfd_audio_stream *s) {
    if(!s->pan_enabled || s->pan_request || s->gain_request || !s->status.clock_valid ||
       s->status.source_output_end)
        return 0;

    struct kosdec_sfd_audio_output settings;
    int error = get_pan(s, &settings);
    if(error)
        return error;
    uint8_t left = pan_register_value(settings.pan[0]);
    uint8_t right = pan_register_value(settings.pan[1]);
    if(left == pan_register_value(s->pan_applied[0]) &&
       right == pan_register_value(s->pan_applied[1])) {
        memcpy(s->pan_applied, settings.pan, sizeof(s->pan_applied));
        return 0;
    }
    if(snd_retained_pcm_pan_begin(s->device, left, right, &s->pan_request) < 0)
        return errno == EAGAIN ? 0 : (errno ? errno : EIO);
    memcpy(s->pan_requested, settings.pan, sizeof(s->pan_requested));
    return 0;
}

static int settle_pan(struct kosdec_sfd_audio_stream *s) {
    if(!s->pan_request)
        return 0;
    snd_retained_pan_status_t pan;
    if(snd_retained_pcm_pan_status(s->device, s->pan_request, &pan) < 0)
        return errno ? errno : EIO;
    if(pan.epoch != s->epoch || pan.session != s->session ||
       pan.request != s->pan_request)
        return ESTALE;
    if(pan.state == SND_RETAINED_PAN_PENDING)
        return 0;
    if(pan.state == SND_RETAINED_PAN_FAILED)
        return pan.error ? pan.error : EIO;
    unsigned mask = SND_RETAINED_PAN_LEFT | (s->channels == 2 ? SND_RETAINED_PAN_RIGHT : 0);
    uint8_t left = pan_register_value(s->pan_requested[0]);
    uint8_t right = pan_register_value(s->pan_requested[1]);
    if(pan.state != SND_RETAINED_PAN_APPLIED || pan.error ||
       pan.admitted != mask || pan.applied != mask || pan.acknowledged != mask ||
       pan.rejected || pan.unknown ||
       pan.requested_pan[0] != left || pan.acknowledged_pan[0] != left ||
       pan.requested_pan[1] != right || pan.acknowledged_pan[1] != right)
        return EPROTO;
    s->pan_request = 0;
    memcpy(s->pan_applied, s->pan_requested, sizeof(s->pan_applied));
    return 0;
}

#ifdef MEDIA_SFD_FLYCAST_PAUSE
static int ordinary_fill(void *context, int16_t *pcm, uint32_t frames) {
    struct kosdec_sfd_audio_stream *s = context;
    size_t real = s->status.queued_frames - s->copied;
    if(frames != s->ring / 2 || (real < frames && !final_audio(s))) {
        errno = frames != s->ring / 2 ? EPROTO : EPIPE;
        return -1;
    }
    if(real > frames)
        real = frames;
    if(real) {
        copy_fifo(s, pcm, s->copied, real);
        size_t index = (size_t)(s->local_written % s->ring);
        memcpy(s->history + index * s->channels, pcm, real * s->channels * sizeof(*pcm));
        s->real_end = s->local_written + real;
    }
    s->copied += real;
    s->local_written += frames;
    return (int)real;
}

static int ordinary_observe(struct kosdec_sfd_audio_stream *s, uint64_t local) {
    if(local < s->last_local || local > s->local_written)
        return fail(s, EPROTO);
    s->last_local = local;
    uint64_t real = local < s->real_end ? local : s->real_end;
    s->status.source_frames = s->source_base + (real > s->preroll ? real - s->preroll : 0);
    s->status.source_output_end = final_audio(s) && !s->status.queued_frames &&
        local >= s->real_end && !s->held;
    s->status.clock_valid = true;
    if(s->present)
        (void)kosdec_sfd_present_observe(s->present, true, s->status.source_frames);
    return 0;
}

static int ordinary_status(struct kosdec_sfd_audio_stream *s, uint64_t *local) {
    snd_ordinary_pcm16_status_t state;
    if(snd_ordinary_pcm16_status(s->ordinary, &state) < 0)
        return fail(s, errno);
    if(state.error || state.committed_frames != s->local_written)
        return fail(s, state.error ? state.error : EPROTO);
    *local = s->channels == 2 && state.frames[1] < state.frames[0] ? state.frames[1] : state.frames[0];
    return 0;
}

static int ordinary_start(struct kosdec_sfd_audio_stream *s) {
    if(s->sample_rate != 44100)
        return fail(s, ENOTSUP);
    snd_stream_config_t config;
    if(snd_stream_config_init(&config) < 0)
        return fail(s, errno);
    config.channels = s->channels;
    config.sample_rate = s->sample_rate;
    if(s->channels == 2) {
        config.channel[0].pan = 0;
        config.channel[1].pan = 255;
    }
    if(snd_ordinary_pcm16_open(&s->ordinary, &config, s->ring, ordinary_fill, s) < 0)
        return fail(s, errno);
    s->close_pending = true;
    if(snd_flycast_pcm16_pause_enable(s->ordinary) < 0)
        return fail(s, errno);
    s->close_pending = false;
    if(snd_ordinary_pcm16_start(s->ordinary) < 0)
        return fail(s, errno);
    consume_fifo(s, s->copied);
    s->copied = 0;
    uint64_t local;
    int error = ordinary_status(s, &local);
    if(error)
        return error;
    if(s->present && !sfd_present_start_audio(s->present, s->first_pts, s->sample_rate))
        return fail(s, EBUSY);
    s->started = true;
    return ordinary_observe(s, local);
}

static int ordinary_poll(struct kosdec_sfd_audio_stream *s) {
    if(s->drained_at_cut) {
        if(s->present)
            (void)kosdec_sfd_present_observe(s->present, true, s->status.source_frames);
        return 0;
    }
    if(s->cut_pending || s->held)
        return 0;
    if(s->status.queued_frames < s->ring / 2 && !final_audio(s))
        return EAGAIN;
    if(snd_ordinary_pcm16_poll(s->ordinary) < 0)
        return fail(s, errno);
    consume_fifo(s, s->copied);
    s->copied = 0;
    uint64_t local;
    const int error = ordinary_status(s, &local);
    return error ? error : ordinary_observe(s, local);
}

static int ordinary_pause(struct kosdec_sfd_audio_stream *s, uint32_t timeout) {
    const uint32_t prefill = s->ring - SND_FLYCAST_PCM16_PAUSE_PREROLL;
    if(!s->cut_pending &&
       (s->last_local < s->preroll || s->last_local >= s->real_end ||
        s->real_end - s->last_local > prefill ||
        (!final_audio(s) && s->status.queued_frames < prefill)))
        return EAGAIN;
    uint64_t cut;
    if(snd_flycast_pcm16_pause(s->ordinary, timeout, &cut) < 0) {
        if(errno == ETIMEDOUT) {
            s->cut_pending = true;
            return ETIMEDOUT;
        }
        return errno == EAGAIN ? EAGAIN : fail(s, errno);
    }
    if(cut < s->last_local || cut > s->local_written ||
       s->local_written - cut > s->ring ||
       (cut < s->real_end && s->real_end - cut > prefill))
        return fail(s, EPROTO);
    s->cut = cut;
    s->held = true;
    s->cut_pending = false;
    return ordinary_observe(s, cut);
}

static int ordinary_resume(struct kosdec_sfd_audio_stream *s) {
    const unsigned stride = s->channels;
    const uint32_t lead = SND_FLYCAST_PCM16_PAUSE_PREROLL;
    const size_t prefill = s->ring - lead;
    const size_t survivor = s->cut < s->real_end ? s->real_end - s->cut : 0;
    size_t continuation = prefill - survivor;
    if(continuation > s->status.queued_frames) {
        if(!final_audio(s))
            return EAGAIN;
        continuation = s->status.queued_frames;
    }
    const size_t real = survivor + continuation;
    if(!real) {
        s->held = false;
        s->drained_at_cut = true;
        s->status.source_output_end = true;
        return 0;
    }

    size_t index = (size_t)(s->cut % s->ring);
    size_t first = s->ring - index;
    if(first > survivor)
        first = survivor;
    memcpy(s->resume_pcm, s->history + index * stride, first * stride * sizeof(int16_t));
    memcpy(s->resume_pcm + first * stride, s->history,
        (survivor - first) * stride * sizeof(int16_t));
    copy_fifo(s, s->resume_pcm + survivor * stride, 0, continuation);
    memset(s->resume_pcm + real * stride, 0, (prefill - real) * stride * sizeof(int16_t));
    if(snd_flycast_pcm16_resume(s->ordinary, s->resume_pcm, prefill) < 0)
        return fail(s, errno);

    memcpy(s->history + lead * stride, s->resume_pcm, real * stride * sizeof(int16_t));
    consume_fifo(s, continuation);
    s->source_base = s->status.source_frames;
    s->last_local = 0;
    s->preroll = lead;
    s->real_end = lead + real;
    s->local_written = s->ring;
    s->held = false;
    return 0;
}
#endif

int kosdec_sfd_audio_stream_enable_flycast_pause(struct kosdec_sfd_audio_stream *s,
    int16_t *scratch, size_t samples) {
    if(!s || !scratch || (uintptr_t)scratch % alignof(int16_t))
        return EINVAL;
#ifdef MEDIA_SFD_FLYCAST_PAUSE
    if(s->device || s->ordinary || s->stopping || s->fault)
        return EBUSY;
    if(s->ring != SND_FLYCAST_PCM16_PAUSE_RING || s->gain_enabled || s->pan_enabled)
        return ENOTSUP;
    if(samples < 4u * s->ring)
        return ENOSPC;
    uintptr_t journal = (uintptr_t)scratch, fifo = (uintptr_t)s->pcm;
    if(journal <= fifo ? fifo - journal < 4u * s->ring * sizeof(*scratch) :
       journal - fifo < s->capacity * 2 * sizeof(*s->pcm))
        return EINVAL;
    s->history = scratch;
    s->resume_pcm = scratch + 2u * s->ring;
    return 0;
#else
    (void)samples;
    return ENOTSUP;
#endif
}

int sfd_audio_stream_pause(struct kosdec_sfd_audio_stream *s, bool paused, uint32_t timeout,
    int *fault) {
    *fault = 0;
#ifdef MEDIA_SFD_FLYCAST_PAUSE
    if(!timeout)
        return EINVAL;
    if(!s->ordinary || !s->started || s->drained_at_cut)
        return ENOTSUP;
    if(s->fault) {
        *fault = s->fault;
        return s->fault;
    }
    if(s->stopping)
        return ECANCELED;
    if(s->cut_pending && !paused)
        return EBUSY;
    if(!s->cut_pending && s->held == paused)
        return 0;
    int result = paused ? ordinary_pause(s, timeout) : ordinary_resume(s);
    *fault = s->fault;
    return result;
#else
    (void)s;
    (void)paused;
    (void)timeout;
    return ENOTSUP;
#endif
}

bool sfd_audio_stream_can_step(const struct kosdec_sfd_audio_stream *s, uint32_t frames) {
#ifdef MEDIA_SFD_FLYCAST_PAUSE
    if(!s->held || s->cut_pending || s->stopping || s->fault || !frames)
        return false;
    uint64_t unread = (s->cut < s->real_end ? s->real_end - s->cut : 0) +
        s->status.queued_frames;
    return unread >= frames && (final_audio(s) ||
        unread - frames >= s->ring - SND_FLYCAST_PCM16_PAUSE_PREROLL);
#else
    (void)s;
    (void)frames;
    return false;
#endif
}

/* The playback owner has reserved this interval while decoder and device
   are held. The presentation receipt is the sole commit point. */
void sfd_audio_stream_commit_step(void *context, uint32_t frames) {
#ifdef MEDIA_SFD_FLYCAST_PAUSE
    struct kosdec_sfd_audio_stream *s = context;
    uint64_t submitted = s->cut < s->real_end ? s->real_end - s->cut : 0;
    if(submitted > frames)
        submitted = frames;
    size_t queued = frames - (size_t)submitted;
    s->cut += submitted;
    s->head = advance(s, queued);
    s->status.queued_frames -= queued;
    s->discarded_before_submit += queued;
    s->status.source_frames += frames;
    s->status.discarded_frames += frames;
#else
    (void)context;
    (void)frames;
#endif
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
#ifdef MEDIA_SFD_FLYCAST_PAUSE
    if(s->ordinary)
        return EBUSY;
    if(s->history)
        return ordinary_start(s);
#endif
    if((s->gain_enabled || s->pan_enabled) &&
       (s->sample_rate != 44100 || (s->channels == 2 && s->ring != 20480)))
        return fail(s, ENOTSUP);
    int volume = 0;
    if(s->gain_enabled && !kosdec_sfd_audio_get_volume(s->audio, &volume))
        return fail(s, EPROTO);
    struct kosdec_sfd_audio_output settings;
    if(s->pan_enabled && get_pan(s, &settings))
        return fail(s, EPROTO);
    if(snd_retained_pcm_open(&s->device, s->channels, s->sample_rate, s->ring,
        fill, s) < 0)
        return errno ? errno : EIO;
    if(snd_retained_pcm_enable_split_refill(s->device) < 0) {
        s->close_pending = true;
        return fail(s, errno);
    }
    if(s->pan_enabled &&
       snd_retained_pcm_stage_pan(s->device, pan_register_value(settings.pan[0]),
           pan_register_value(settings.pan[1])) < 0) {
        s->close_pending = true;
        return fail(s, errno);
    }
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
    if(!s->fault && s->pan_enabled) {
        memcpy(s->pan_applied, settings.pan, sizeof(s->pan_applied));
        s->pan_valid = true;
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
#ifdef MEDIA_SFD_FLYCAST_PAUSE
    if(s->ordinary)
        return ordinary_poll(s);
#endif

    snd_retained_pcm_snapshot_t clock;
    if(!s->refill_pending && s->read_ahead && !final_audio(s) &&
       s->status.queued_frames < s->ring / 2) {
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

    int error = 0;
    if(!s->refill_pending) {
        error = begin_gain(s);
        if(!error)
            error = begin_pan(s);
        if(error)
            return fail(s, error);
    }
    /* A staged fill is still in the FIFO until both device observations
       and DMA complete. Decode may append to its tail in the meantime. */
    int progress = snd_retained_pcm_step_split_refill(s->device);
    s->refill_pending = progress > 0;
    int retry = 0;
    if(s->refill_pending)
        retry = EAGAIN;
    else if(progress < 0) {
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
    if(!error)
        error = settle_pan(s);
    if(error)
        return fail(s, error);
    error = observe(s, &clock);
    return error ? error : retry;
}

bool sfd_audio_refill_pending(const struct kosdec_sfd_audio_stream *s) {
    return s->refill_pending;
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
    s->pan_valid = false;
#ifdef MEDIA_SFD_FLYCAST_PAUSE
    if(s->ordinary) {
        const int result = s->close_pending ? snd_ordinary_pcm16_close(s->ordinary) :
            snd_ordinary_pcm16_stop(s->ordinary, timeout);
        if(result < 0)
            return errno ? errno : EIO;
        s->ordinary = NULL;
        return 0;
    }
#endif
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
