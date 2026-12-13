/* Copyright (C) 2026 Joseph Black */
/* One native ADX record in a Sofdec audio stream. This object is opt-in at link time. */
#include <kosdec/sfd_audio.h>

#include "audio_workspace_internal.h"
#include "audio_link_internal.h"
#include "demux_internal.h"
#include <errno.h>
#include <stdalign.h>
#include <string.h>

struct kosdec_sfd_audio {
    struct kosdec_adx_joint joint;
    struct kosdec_adx_joint_reader reader;
    struct kosdec_adx_chunk free_chunk;
    enum kosdec_adx_status terminal;
    uint64_t first_pts;
    struct kosdec_sfd_audio_output applied;
    kosdec_sfd_audio_apply_fn sink_apply;
    void *sink_context;
    int output_fault;
    int16_t tenths_db;
    int8_t pan[2];
    uint8_t linked_channels, stream_id;
    bool joint_open, reader_open, sealed, began, has_first_pts;
};

size_t kosdec_sfd_audio_workspace_size(void) {
    return sizeof(struct kosdec_sfd_audio);
}

size_t kosdec_sfd_audio_workspace_alignment(void) {
    return alignof(struct kosdec_sfd_audio);
}

static bool open_record(struct kosdec_sfd_audio *a) {
    if(kosdec_adx_joint_reader_init(&a->reader, &a->joint) != KOSDEC_ADX_JOINT_OK)
        return false;
    a->reader_open = true;
    /* Stop at the record footer even when its C0 payload has mux suffix bytes. */
    return kosdec_adx_joint_reader_enable_linked(&a->reader) == KOSDEC_ADX_DONE &&
           kosdec_adx_joint_reader_release_link(&a->reader) == KOSDEC_ADX_MORE;
}

struct kosdec_sfd_audio *kosdec_sfd_audio_init(void *workspace, size_t workspace_bytes,
    uint8_t *coded, size_t coded_bytes) {
    if(!workspace || workspace_bytes < sizeof(struct kosdec_sfd_audio) ||
       (uintptr_t)workspace % alignof(struct kosdec_sfd_audio) ||
       !coded || !sfd_audio_coded_capacity_valid(coded_bytes))
        return NULL;

    struct kosdec_sfd_audio *a = workspace;
    *a = (struct kosdec_sfd_audio){.pan = {INT8_MIN, INT8_MIN}};
    if(kosdec_adx_joint_ring_init(&a->joint, coded, coded_bytes, 0) != KOSDEC_ADX_JOINT_OK)
        return NULL;
    a->joint_open = true;
    if(!open_record(a)) {
        (void)kosdec_sfd_audio_close(a);
        return NULL;
    }
    return a;
}

int sfd_audio_next_record(struct kosdec_sfd_audio *a) {
    if(!a->reader_open || !a->sealed || a->terminal != KOSDEC_ADX_DONE ||
       a->free_chunk.bytes)
        return EBUSY;
    struct kosdec_adx_info previous;
    if(kosdec_adx_get_info(&a->reader.decoder, &previous) != KOSDEC_ADX_DONE ||
       kosdec_adx_joint_reader_close(&a->reader) != KOSDEC_ADX_JOINT_OK)
        return EIO;
    a->reader_open = false;
    if(kosdec_adx_joint_reset(&a->joint) != KOSDEC_ADX_JOINT_OK || !open_record(a))
        return EIO;
    a->sealed = a->began = a->has_first_pts = false;
    a->first_pts = 0;
    a->terminal = KOSDEC_ADX_NEED_INPUT;
    a->linked_channels = previous.channels;
    return 0;
}

bool sfd_audio_first_pts(const struct kosdec_sfd_audio *a, uint64_t *pts) {
    if(!a->has_first_pts)
        return false;
    *pts = a->first_pts;
    return true;
}

static enum kosdec_adx_joint_status return_free(struct kosdec_sfd_audio *a) {
    enum kosdec_adx_joint_status result = kosdec_adx_joint_unget(&a->joint, &a->free_chunk);
    if(result == KOSDEC_ADX_JOINT_OK)
        a->free_chunk = (struct kosdec_adx_chunk){0};
    return result;
}

enum kosdec_adx_joint_status kosdec_sfd_audio_write(struct kosdec_sfd_audio *a,
    const struct kosdec_sfd_packet *p, size_t *consumed) {
    if(!consumed)
        return KOSDEC_ADX_JOINT_BAD_ARGUMENT;
    *consumed = 0;
    if(!a || !a->reader_open || !p || !sfd_audio_stream_id(p->stream_id) ||
       (a->stream_id && a->stream_id != p->stream_id) ||
       p->offset > p->payload_bytes || p->bytes > (size_t)(p->payload_bytes - p->offset) ||
       (!p->data && p->bytes))
        return KOSDEC_ADX_JOINT_BAD_ARGUMENT;
    if(a->sealed || a->terminal > KOSDEC_ADX_DONE)
        return KOSDEC_ADX_JOINT_SEALED;
    if(a->terminal == KOSDEC_ADX_DONE) {
        *consumed = p->bytes;
        return KOSDEC_ADX_JOINT_OK;
    }
    if(!p->bytes)
        return KOSDEC_ADX_JOINT_OK;
    if(a->free_chunk.bytes)
        return KOSDEC_ADX_JOINT_BUSY;

    size_t request = p->bytes < KOSDEC_ADX_HEADER_BUDGET ? p->bytes : KOSDEC_ADX_HEADER_BUDGET;
    enum kosdec_adx_joint_status s = kosdec_adx_joint_get(
        &a->joint, KOSDEC_ADX_JOINT_FREE, request, &a->free_chunk);
    if(s != KOSDEC_ADX_JOINT_OK || !a->free_chunk.bytes)
        return s;

    size_t bytes = a->free_chunk.bytes;
    memcpy(a->free_chunk.data, p->data, bytes);
    s = kosdec_adx_joint_put(&a->joint, &a->free_chunk);
    if(s != KOSDEC_ADX_JOINT_OK) {
        (void)return_free(a);
        return s;
    }

    a->free_chunk = (struct kosdec_adx_chunk){0};
    *consumed = bytes;
    if(!a->began) {
        a->stream_id = p->stream_id;
        a->began = true;
        a->has_first_pts = !p->offset && p->has_pts;
        if(a->has_first_pts)
            a->first_pts = p->pts;
    }
    return KOSDEC_ADX_JOINT_OK;
}

enum kosdec_adx_joint_status kosdec_sfd_audio_finish(struct kosdec_sfd_audio *a) {
    if(!a || !a->reader_open)
        return KOSDEC_ADX_JOINT_BAD_ARGUMENT;
    enum kosdec_adx_joint_status s = kosdec_adx_joint_finish(&a->joint);
    if(s == KOSDEC_ADX_JOINT_OK)
        a->sealed = true;
    return s;
}

struct kosdec_adx_joint_read_result kosdec_sfd_audio_read(struct kosdec_sfd_audio *a,
    int16_t *pcm, size_t frames) {
    if(!a || !a->reader_open)
        return (struct kosdec_adx_joint_read_result) {
            .status = KOSDEC_ADX_BAD_ARGUMENT, .joint_status = KOSDEC_ADX_JOINT_BAD_ARGUMENT
        };
    uint64_t before = a->reader.consumed_bytes;
    struct kosdec_adx_joint_read_result result = kosdec_adx_joint_reader_read(&a->reader, pcm, frames);
    /* A group may straddle adjacent joint chunks. Consuming the first
       fragment isn't an input stall if the next one is already buffered. */
    if(result.status == KOSDEC_ADX_NEED_INPUT && !result.frames &&
       a->reader.consumed_bytes != before) {
        struct kosdec_adx_joint_info info;
        result.joint_status = kosdec_adx_joint_query(&a->joint, &info);
        if(result.joint_status != KOSDEC_ADX_JOINT_OK)
            result.status = KOSDEC_ADX_IO_ERROR;
        else if(info.available[KOSDEC_ADX_JOINT_DATA])
            result.status = KOSDEC_ADX_MORE;
    }
    if(result.status >= KOSDEC_ADX_DONE && result.status != KOSDEC_ADX_BAD_ARGUMENT)
        a->terminal = result.status;
    return result;
}

enum kosdec_adx_status kosdec_sfd_audio_get_info(const struct kosdec_sfd_audio *a,
    struct kosdec_sfd_audio_info *info) {
    if(!a || !a->reader_open || !info)
        return KOSDEC_ADX_BAD_ARGUMENT;
    struct kosdec_adx_info adx;
    enum kosdec_adx_status status = kosdec_adx_get_info(&a->reader.decoder, &adx);
    if(status != KOSDEC_ADX_DONE)
        return status;
    *info = (struct kosdec_sfd_audio_info) {
        .adx = adx, .record_bytes = a->reader.consumed_bytes,
        .frames_decoded = a->reader.decoder.frames_done,
        .has_first_pts = a->has_first_pts, .first_pts = a->first_pts
    };
    return KOSDEC_ADX_DONE;
}

static unsigned output_channels(const struct kosdec_sfd_audio *a) {
    struct kosdec_adx_info info;
    if(!a || !a->reader_open)
        return 0;
    if(a->linked_channels)
        return a->linked_channels;
    if(kosdec_adx_get_info(&a->reader.decoder, &info) != KOSDEC_ADX_DONE)
        return 0;
    return info.channels;
}

static int output_pan(const struct kosdec_sfd_audio *a, unsigned channel, unsigned channels) {
    if(a->pan[channel] != INT8_MIN)
        return a->pan[channel];
    return channels == 1 ? 0 : channel == 0 ? -15 : 15;
}

bool kosdec_sfd_audio_set_volume(struct kosdec_sfd_audio *a, int tenths_db) {
    if(!a || !a->reader_open)
        return false;
    a->tenths_db = tenths_db < -999 ? -999 : tenths_db > 0 ? 0 : tenths_db;
    return true;
}

bool kosdec_sfd_audio_get_volume(const struct kosdec_sfd_audio *a, int *tenths_db) {
    if(!a || !a->reader_open || !tenths_db)
        return false;
    *tenths_db = a->tenths_db;
    return true;
}

bool kosdec_sfd_audio_set_pan(struct kosdec_sfd_audio *a, unsigned channel, int pan) {
    if(channel >= output_channels(a))
        return false;
    a->pan[channel] = pan < -15 ? -15 : pan > 15 ? 15 : pan;
    return true;
}

bool kosdec_sfd_audio_get_pan(const struct kosdec_sfd_audio *a, unsigned channel, int *pan) {
    unsigned channels = output_channels(a);
    if(!pan || channel >= channels)
        return false;
    *pan = output_pan(a, channel, channels);
    return true;
}

static struct kosdec_sfd_audio_output requested_output(const struct kosdec_sfd_audio *a,
    unsigned channels) {
    struct kosdec_sfd_audio_output requested = {.tenths_db = a->tenths_db, .channels = channels};
    if(channels) {
        requested.pan[0] = output_pan(a, 0, channels);
        if(channels == 2)
            requested.pan[1] = output_pan(a, 1, channels);
    }
    return requested;
}

bool kosdec_sfd_audio_get_requested_output(const struct kosdec_sfd_audio *a,
    struct kosdec_sfd_audio_output *out) {
    if(!out || (a && !a->reader_open))
        return false;
    *out = a ? requested_output(a, output_channels(a)) : (struct kosdec_sfd_audio_output){0};
    return true;
}

int kosdec_sfd_audio_service_output(struct kosdec_sfd_audio *a,
    kosdec_sfd_audio_apply_fn apply, void *context) {
    if(!a || !a->reader_open || !apply)
        return EINVAL;
    if(a->sink_apply && (apply != a->sink_apply || context != a->sink_context))
        return EBUSY;
    if(a->output_fault)
        return a->output_fault;
    if(a->terminal > KOSDEC_ADX_DONE)
        return EIO;
    unsigned channels = output_channels(a);
    if(!channels)
        return EAGAIN;
    struct kosdec_sfd_audio_output requested = requested_output(a, channels);
    if(a->applied.channels == requested.channels && a->applied.tenths_db == requested.tenths_db &&
       a->applied.pan[0] == requested.pan[0] && a->applied.pan[1] == requested.pan[1])
        return 0;

    a->sink_apply = apply;
    a->sink_context = context;
    int error = apply(context, &requested);
    if(!error)
        a->applied = requested;
    else if(error != EAGAIN) {
        a->applied.channels = 0;
        a->output_fault = error > 0 ? error : EIO;
        return a->output_fault;
    }
    return error;
}

bool kosdec_sfd_audio_get_applied_output(const struct kosdec_sfd_audio *a,
    struct kosdec_sfd_audio_output *out) {
    if(!a || !a->reader_open || !a->applied.channels || !out)
        return false;
    *out = a->applied;
    return true;
}

enum kosdec_adx_joint_status kosdec_sfd_audio_close(struct kosdec_sfd_audio *a) {
    if(!a)
        return KOSDEC_ADX_JOINT_BAD_ARGUMENT;
    if(a->free_chunk.bytes) {
        enum kosdec_adx_joint_status s = return_free(a);
        if(s != KOSDEC_ADX_JOINT_OK)
            return s;
    }
    if(a->reader_open) {
        enum kosdec_adx_joint_status s = kosdec_adx_joint_reader_close(&a->reader);
        if(s != KOSDEC_ADX_JOINT_OK)
            return s;
        a->reader_open = false;
    }
    if(a->joint_open) {
        enum kosdec_adx_joint_status s = kosdec_adx_joint_close(&a->joint);
        if(s != KOSDEC_ADX_JOINT_OK)
            return s;
        a->joint_open = false;
    }
    return KOSDEC_ADX_JOINT_OK;
}
