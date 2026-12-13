/* Controlled output transport for the same adapter linked against Audio on SH-4. */
#include "audio_stream_mock.h"
#include "snd_retained_pcm.h"
#include "snd_retained_gain.h"
#include "snd_retained_pan.h"
#include "snd_retained_start_tl.h"
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

struct sfd_stream_mock mock;

static struct snd_retained_pcm {
    snd_retained_pcm_fill_t fill;
    void *context;
    unsigned channels, half, bank, real[2];
    uint64_t played, written;
    int first_error;
    bool sealed, attempted;
    snd_retained_gain_status_t gain;
    snd_retained_pan_status_t pan;
} device;

static int error(int code) {
    errno = code;
    return -1;
}

int snd_retained_pcm_open(snd_retained_pcm_t **out, unsigned channels,
    uint32_t rate, uint32_t ring, snd_retained_pcm_fill_t fill, void *context) {
    unsigned expected_ring = mock.expected_ring ? mock.expected_ring : 8192;
    assert(channels == mock.channels && rate == 44100 && ring == expected_ring);
    ++mock.opens;
    device = (struct snd_retained_pcm) {
        .fill = fill, .context = context, .channels = channels, .half = ring / 2
    };
    *out = &device;
    return 0;
}

static void stage(snd_retained_pcm_t *pcm, unsigned bank, bool accept) {
    size_t count = pcm->half * pcm->channels;
    int16_t *samples = malloc(count * sizeof(*samples));
    assert(samples);
    snd_retained_pcm_span_t spans[2];
    int n = pcm->fill(pcm->context, samples, pcm->half, spans, 2);
    assert(n > 0 && n <= 2);
    unsigned real = 0, frames = 0;
    for(int i = 0; i < n; ++i) {
        const snd_retained_pcm_span_t *span = &spans[i];
        if(span->kind == SND_RETAINED_PCM_SOURCE) {
            assert(i == 0 && !pcm->sealed && span->generation == 1 && span->first_frame == pcm->written);
            size_t start = pcm->written * pcm->channels;
            size_t length = span->frames * pcm->channels;
            assert(start + length <= mock.samples);
            assert(!memcmp(samples, mock.expected + start, length * sizeof(*samples)));
            real = span->frames;
        } else {
            assert(span->generation == 0 && span->first_frame == 0 && i == n - 1);
            if(span->kind == SND_RETAINED_PCM_TERMINAL_SILENCE)
                mock.terminal += span->frames;
            else {
                assert(span->kind == SND_RETAINED_PCM_STARVATION);
                mock.starvation += span->frames;
            }
        }
        frames += span->frames;
    }
    assert(frames == pcm->half);
    ++mock.fills;
    if(accept) {
        pcm->written += real;
        pcm->real[bank] = real;
    }
    free(samples);
}

int snd_retained_pcm_start(snd_retained_pcm_t *pcm) {
    assert(pcm == &device);
    pcm->attempted = true;
    stage(pcm, 0, true);
    stage(pcm, 1, !mock.start_error);
    if(mock.start_error)
        return error(pcm->first_error = EIO);
    return 0;
}

int snd_retained_pcm_start_with_tl(snd_retained_pcm_t *pcm, unsigned left, unsigned right) {
    assert(left == right && left <= 255);
    if(mock.gain_unsupported)
        return error(ENOTSUP);
    mock.start_tl = left;
    return snd_retained_pcm_start(pcm);
}

int snd_retained_pcm_gain_begin(snd_retained_pcm_t *pcm, unsigned left,
    unsigned right, uint64_t *request) {
    assert(pcm == &device && pcm->attempted && left == right && left <= 255);
    assert(pcm->pan.state != SND_RETAINED_PAN_PENDING || !pcm->pan.request);
    if(mock.gain_defer) {
        mock.gain_defer = false;
        return error(EAGAIN);
    }
    ++mock.gain_begins;
    *request = pcm->gain.request + 1;
    pcm->gain = (snd_retained_gain_status_t) {
        .request = *request, .epoch = 71, .session = 17,
        .state = SND_RETAINED_GAIN_PENDING, .requested_tl = {left, pcm->channels == 2 ? right : 0}
    };
    return 0;
}

int snd_retained_pcm_stage_pan(snd_retained_pcm_t *pcm, unsigned left, unsigned right) {
    assert(pcm == &device && !pcm->attempted && left <= 31 && right <= 31);
    if(mock.pan_stage_unsupported)
        return error(ENOTSUP);
    mock.start_pan[0] = left;
    mock.start_pan[1] = pcm->channels == 2 ? right : 0;
    return 0;
}

int snd_retained_pcm_pan_begin(snd_retained_pcm_t *pcm, unsigned left,
    unsigned right, uint64_t *request) {
    assert(pcm == &device && pcm->attempted && left <= 31 && right <= 31);
    assert(pcm->gain.state != SND_RETAINED_GAIN_PENDING || !pcm->gain.request);
    if(mock.pan_defer) {
        mock.pan_defer = false;
        return error(EAGAIN);
    }
    ++mock.pan_begins;
    *request = pcm->pan.request + 1;
    pcm->pan = (snd_retained_pan_status_t) {
        .request = *request, .epoch = 71, .session = 17,
        .state = SND_RETAINED_PAN_PENDING, .requested_pan = {left, pcm->channels == 2 ? right : 0}
    };
    return 0;
}

int snd_retained_pcm_pan_status(const snd_retained_pcm_t *pcm, uint64_t request,
    snd_retained_pan_status_t *out) {
    assert(pcm == &device && pcm->pan.request == request);
    *out = pcm->pan;
    return 0;
}

int snd_retained_pcm_gain_status(const snd_retained_pcm_t *pcm, uint64_t request,
    snd_retained_gain_status_t *out) {
    assert(pcm == &device && pcm->gain.request == request);
    *out = pcm->gain;
    if(mock.gain_stale)
        ++out->epoch;
    return 0;
}

int snd_retained_pcm_close(snd_retained_pcm_t *pcm) {
    assert(pcm == &device && pcm->fill);
    ++mock.gain_closes;
    if(pcm->attempted)
        return error(EBUSY);
    if(mock.gain_close_retry) {
        mock.gain_close_retry = false;
        return error(ETIMEDOUT);
    }
    pcm->fill = NULL;
    return 0;
}

int snd_retained_pcm_enable_split_refill(snd_retained_pcm_t *pcm) {
    assert(pcm == &device);
    return 0;
}

int snd_retained_pcm_step_split_refill(snd_retained_pcm_t *pcm) {
    if(mock.fill_pending) {
        mock.fill_pending = false;
        return 0;
    }
    int rc = snd_retained_pcm_poll(pcm);
    if(!rc && mock.defer_fill) {
        mock.defer_fill = false;
        mock.fill_pending = true;
        return 1;
    }
    return rc;
}

int snd_retained_pcm_poll(snd_retained_pcm_t *pcm) {
    assert(pcm == &device);
    ++mock.polls;
    if(mock.next_poll_error) {
        int code = mock.next_poll_error;
        mock.next_poll_error = 0;
        if(mock.fill_before_error) {
            stage(pcm, pcm->bank, false);
            pcm->first_error = code;
        }
        return error(code);
    }
    if(pcm->gain.request && pcm->gain.state == SND_RETAINED_GAIN_PENDING) {
        if(mock.gain_delay) {
            --mock.gain_delay;
            return 0;
        }
        pcm->gain.state = SND_RETAINED_GAIN_APPLIED;
        unsigned mask = SND_RETAINED_GAIN_LEFT;
        if(pcm->channels == 2 && !mock.gain_left_only)
            mask |= SND_RETAINED_GAIN_RIGHT;
        pcm->gain.applied = pcm->gain.admitted = pcm->gain.acknowledged = mask;
        mock.live_tl = pcm->gain.acknowledged_tl[0] = pcm->gain.requested_tl[0];
        if(mask & SND_RETAINED_GAIN_RIGHT)
            pcm->gain.acknowledged_tl[1] = pcm->gain.requested_tl[1] + mock.gain_wrong_right_tl;
    }
    if(pcm->pan.request && pcm->pan.state == SND_RETAINED_PAN_PENDING) {
        if(mock.pan_delay) {
            --mock.pan_delay;
            return 0;
        }
        unsigned mask = SND_RETAINED_PAN_LEFT;
        if(pcm->channels == 2 && !mock.pan_partial)
            mask |= SND_RETAINED_PAN_RIGHT;
        pcm->pan.state = SND_RETAINED_PAN_APPLIED;
        pcm->pan.applied = pcm->pan.admitted = pcm->pan.acknowledged = mask;
        mock.live_pan[0] = pcm->pan.acknowledged_pan[0] = pcm->pan.requested_pan[0];
        if(mask & SND_RETAINED_PAN_RIGHT)
            mock.live_pan[1] = pcm->pan.acknowledged_pan[1] =
                pcm->pan.requested_pan[1] + mock.pan_wrong_right;
    }
    if(mock.hold_playback)
        return 0;
    pcm->played += pcm->real[pcm->bank];
    stage(pcm, pcm->bank, true);
    pcm->bank = 1 - pcm->bank;
    return 0;
}

int snd_retained_pcm_seal(snd_retained_pcm_t *pcm, uint64_t generation, uint64_t total) {
    assert(pcm == &device && generation == 1 && total == pcm->written && !pcm->sealed);
    pcm->sealed = true;
    ++mock.seals;
    return 0;
}

int snd_retained_pcm_query(const snd_retained_pcm_t *pcm, uint64_t generation,
    snd_retained_pcm_snapshot_t *out) {
    assert(pcm == &device && generation == (!!pcm->written || pcm->sealed));
    *out = (snd_retained_pcm_snapshot_t) {
        .epoch = mock.wrong_identity ? 72 : 71, .session = 17, .generation = generation,
        .source_frames = pcm->played, .next_source_frame = pcm->played,
        .valid = !pcm->first_error && !mock.clock_unqualified &&
            (!pcm->gain.request || pcm->gain.state != SND_RETAINED_GAIN_PENDING) &&
            (!pcm->pan.request || pcm->pan.state != SND_RETAINED_PAN_PENDING),
        .first_error = pcm->first_error, .source_output_end = pcm->sealed && pcm->played == pcm->written
    };
    return 0;
}

int snd_retained_pcm_stop(snd_retained_pcm_t *pcm, uint32_t timeout) {
    assert(pcm == &device && timeout);
    ++mock.stops;
    if(mock.stop_timeout) {
        mock.stop_timeout = false;
        return error(ETIMEDOUT);
    }
    pcm->fill = NULL;
    pcm->context = NULL;
    return 0;
}
