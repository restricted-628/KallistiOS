/* Copyright (C) 2026 Joseph Black */
/* Compose the native parser and picture decoder under one owner. */
#include <kosdec/sfd_player.h>
#include "demux_internal.h"
#include "mpeg_internal.h"
#include "player_joint_internal.h"
#include "player_file_internal.h"
#include "title_internal.h"
#include <errno.h>
#include <fcntl.h>
#include <stdalign.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct adaptive_cutoff {
    uint64_t pts;
    unsigned max_consecutive;
    bool qualified, forecast;
};

/* The external joint has its own input storage. In managed linked mode
   the otherwise unused title input queue stores E0 fragments and end records. */
enum { LINKED_DEMUX_BYTES = 2048 };

struct linked_video_queue {
    struct kosdec_sfd_packet packet;
    size_t head, bytes, audio_segment, video_segment;
    bool enabled, input_end;
};

struct player_run {
    struct kosdec_sfd_mpeg_stream *decoder;
    struct kosdec_sfd_demux demux;
    struct kosdec_sfd_player_info info;
    const uint8_t *memory;
    size_t memory_left, queue_head, queued;
    struct kosdec_sfd_packet pending_video;
    size_t pending_audio;
    size_t stopped_decoded_pictures, stopped_skipped_pictures;
    struct kosdec_adx_joint *joint;
    const struct kosdec_sfd_joint_ops *joint_ops;
    struct kosdec_adx_chunk chunk;
    size_t joint_consumed;
    void *file;
    const struct kosdec_sfd_file_ops *file_ops;
    int fd;
    enum kosdec_sfd_player_result loan;
    bool streaming, file_source, input_sealed, audio_discarded, owned_joint;
    uint32_t video_left;
    bool program_ended, natural_stop, decode_drained, mpv, linked_mpv, file_input_finished;
    bool probe_file, named_mpv, unlink_pending, mpv_has_input;
    bool linked_program, segment_reported;
    struct linked_video_queue linked_video;
    struct adaptive_cutoff mpv_cutoff;
    size_t prior_pictures, prior_skips;
    uint8_t mpv_prefix[4];
    unsigned mpv_prefix_bytes, mpv_footer_bytes;
};

struct kosdec_sfd_player {
    struct kosdec_sfd_player_config config;
    struct kosdec_sfd_decode_controls decode_controls;
    bool audio_enabled, destroying;
    const struct kosdec_sfd_joint_ops *input_joint_ops;
    struct kosdec_adx_joint input_joint;
    struct player_run run;
};

size_t kosdec_sfd_player_workspace_size(void) {
    return sizeof(struct kosdec_sfd_player);
}

size_t kosdec_sfd_player_workspace_alignment(void) {
    return alignof(struct kosdec_sfd_player);
}

struct kosdec_sfd_player *kosdec_sfd_player_init(void *workspace,
    size_t bytes, const struct kosdec_sfd_player_config *config) {
    if(!workspace || bytes < sizeof(struct kosdec_sfd_player) ||
       (uintptr_t)workspace % alignof(struct kosdec_sfd_player) || !config ||
       !!config->input_queue != !!config->input_queue_bytes ||
       (config->audio_stream_id && !sfd_audio_stream_id(config->audio_stream_id)))
        return NULL;

    if(!kosdec_sfd_mpeg_stream_init_profile(config->picture_workspace,
       config->picture_workspace_bytes, config->coded, config->coded_bytes, config->profile))
        return NULL;

    struct kosdec_sfd_player *p = workspace;
    *p = (struct kosdec_sfd_player){.config = *config, .audio_enabled = config->expose_audio};
    if(!p->config.audio_stream_id)
        p->config.audio_stream_id = 0xc0;
    return p;
}

static bool active(const struct player_run *run) {
    return run->info.state == KOSDEC_SFD_PLAYER_PREPARING ||
           run->info.state == KOSDEC_SFD_PLAYER_PLAYING;
}

bool kosdec_sfd_player_set_decode_controls(struct kosdec_sfd_player *p,
    const struct kosdec_sfd_decode_controls *controls) {
    if(!p || !controls ||
       (p->config.profile == KOSDEC_SFD_PICTURE_FULL_ALPHA && controls->adjust_y16))
        return false;
    if(active(&p->run) && !kosdec_sfd_mpeg_stream_set_controls(p->run.decoder, controls))
        return false;
    p->decode_controls = *controls;
    return true;
}

bool kosdec_sfd_player_set_skip_before_pts(struct kosdec_sfd_player *p,
    bool enabled, uint64_t pts) {
    return p && !p->destroying && active(&p->run) && !p->run.mpv && !p->run.linked_mpv &&
        kosdec_sfd_private_mpeg_set_skip_before_pts(p->run.decoder, enabled, pts);
}

static bool apply_cutoff(struct player_run *run, struct adaptive_cutoff cutoff) {
    if(!kosdec_sfd_private_mpeg_set_adaptive_skip(run->decoder, cutoff.qualified,
        cutoff.pts, cutoff.max_consecutive, cutoff.forecast))
        return false;
    if(run->mpv || run->linked_mpv)
        run->mpv_cutoff = cutoff;
    return true;
}

bool kosdec_sfd_player_set_adaptive_skip(struct kosdec_sfd_player *p,
    bool qualified, uint64_t pts, unsigned max_consecutive) {
    return p && !p->destroying && active(&p->run) &&
        apply_cutoff(&p->run, (struct adaptive_cutoff){.pts = pts,
            .max_consecutive = max_consecutive, .qualified = qualified});
}

bool sfd_player_set_clock_skip(struct kosdec_sfd_player *p, bool qualified, uint64_t pts) {
    return p && !p->destroying && active(&p->run) &&
        apply_cutoff(&p->run, (struct adaptive_cutoff){.pts = pts,
            .max_consecutive = 1, .qualified = qualified, .forecast = true});
}

bool kosdec_sfd_player_set_skip_empty_b(struct kosdec_sfd_player *p, bool enabled) {
    return p && !p->destroying && active(&p->run) &&
        kosdec_sfd_private_mpeg_set_skip_empty_b(p->run.decoder, enabled);
}

bool kosdec_sfd_player_set_audio_enabled(struct kosdec_sfd_player *p, bool enabled) {
    if(!p || (enabled && p->run.audio_discarded))
        return false;
    p->audio_enabled = enabled;
    return true;
}

bool kosdec_sfd_player_audio_enabled(const struct kosdec_sfd_player *p) {
    return p && p->audio_enabled;
}

bool sfd_player_is_linked_program(const struct kosdec_sfd_player *p) {
    return p->run.linked_program;
}

bool sfd_player_enable_linked_read_ahead(struct kosdec_sfd_player *p) {
    struct player_run *run = &p->run;
    if(!run->linked_program || p->input_joint_ops || run->chunk.bytes ||
       run->info.video_frames || p->config.input_queue_bytes < 4096)
        return false;
    run->linked_video.enabled = true;
    return true;
}

size_t sfd_player_linked_video_segment(const struct kosdec_sfd_player *p) {
    return p->run.linked_video.video_segment;
}

bool sfd_player_linked_input_end(const struct kosdec_sfd_player *p) {
    return p->run.linked_video.input_end;
}

static enum kosdec_sfd_player_result source_failed(struct player_run *run, int error) {
    if(!run->info.source_error)
        run->info.source_error = error;
    run->info.state = KOSDEC_SFD_PLAYER_FAILED;
    run->info.paused = false;
    errno = error;
    return KOSDEC_SFD_PLAYER_ERROR;
}

static int settle_joint(struct player_run *run) {
    int error = run->joint_ops->settle(&run->chunk, &run->joint_consumed);
    if(error) {
        errno = error;
        return -1;
    }
    run->joint_consumed = 0;
    return 0;
}

static int close_source(struct player_run *run) {
    if(run->file_ops) {
        int error = run->file_ops->close(run->file);
        if(error) {
            errno = error;
            return -1;
        }
        run->file_ops = NULL;
        run->file = NULL;
    }
    if(run->file_source && run->fd >= 0) {
        int fd = run->fd;
        run->fd = -1;
        if(close(fd) < 0)
            return -1;
    }
    if(run->joint) {
        if(run->owned_joint) {
            int error = run->joint_ops->reset_owned(run->joint, &run->chunk, run->joint_consumed);
            if(error) {
                errno = error;
                return -1;
            }
            run->joint_consumed = 0;
        } else if(settle_joint(run) < 0) {
            return -1;
        }
        run->joint = NULL;
        run->memory = NULL;
        run->memory_left = 0;
    }
    return 0;
}

static enum kosdec_sfd_player_result retire_source(struct player_run *run, bool natural) {
    if(close_source(run) == 0)
        return KOSDEC_SFD_PLAYER_OK;
    if(((run->file_ops || run->joint) && errno == EAGAIN) ||
       (run->joint && run->owned_joint && errno == EBUSY)) {
        run->natural_stop = natural;
        run->info.state = KOSDEC_SFD_PLAYER_STOPPING;
        run->info.paused = false;
        return KOSDEC_SFD_PLAYER_BUSY;
    }
    return source_failed(run, errno);
}

static enum kosdec_sfd_player_result start(struct kosdec_sfd_player *p,
    const uint8_t *input, size_t bytes, bool streaming) {
    if(p->destroying || p->run.loan != KOSDEC_SFD_PLAYER_OK || (streaming && p->input_joint_ops))
        return KOSDEC_SFD_PLAYER_BUSY;
    enum kosdec_sfd_player_result retired = retire_source(&p->run, false);
    if(retired != KOSDEC_SFD_PLAYER_OK)
        return retired;
    struct kosdec_sfd_mpeg_stream *decoder = kosdec_sfd_mpeg_stream_init_profile(
        p->config.picture_workspace, p->config.picture_workspace_bytes,
        p->config.coded, p->config.coded_bytes, p->config.profile);
    if(!decoder)
        return KOSDEC_SFD_PLAYER_INVALID;
    kosdec_sfd_mpeg_stream_set_controls(decoder, &p->decode_controls);

    p->run = (struct player_run) {
        .decoder = decoder, .memory = input, .memory_left = bytes,
        .streaming = streaming, .input_sealed = !streaming,
        .info.state = KOSDEC_SFD_PLAYER_PREPARING
    };
    kosdec_sfd_demux_init(&p->run.demux);
    return KOSDEC_SFD_PLAYER_OK;
}

enum kosdec_sfd_player_result kosdec_sfd_player_start_memory(
    struct kosdec_sfd_player *p, const uint8_t *input, size_t bytes) {
    if(!p || !input || !bytes)
        return KOSDEC_SFD_PLAYER_INVALID;
    return start(p, input, bytes, false);
}

enum kosdec_sfd_player_result kosdec_sfd_player_start_stream(struct kosdec_sfd_player *p) {
    if(!p || !p->config.input_queue)
        return KOSDEC_SFD_PLAYER_INVALID;
    return start(p, NULL, 0, true);
}

static enum kosdec_sfd_player_result file_queue_ready(struct kosdec_sfd_player *p) {
    if(p->destroying || p->run.loan != KOSDEC_SFD_PLAYER_OK)
        return KOSDEC_SFD_PLAYER_BUSY;
    if(p->input_joint_ops) {
        size_t data = p->run.owned_joint && p->run.joint ? p->run.chunk.bytes : 0;
        int error = p->input_joint_ops->owned_ready(&p->input_joint, data);
        if(error == EBUSY)
            return KOSDEC_SFD_PLAYER_BUSY;
        if(error) {
            errno = error;
            return KOSDEC_SFD_PLAYER_ERROR;
        }
    }
    return KOSDEC_SFD_PLAYER_OK;
}

enum kosdec_sfd_player_result kosdec_sfd_private_file_ready(
    struct kosdec_sfd_player *p, const char *path) {
    if(!p || !path || !*path || !p->config.input_queue)
        return KOSDEC_SFD_PLAYER_INVALID;
    return file_queue_ready(p);
}

static enum kosdec_sfd_player_result start_file_input(struct kosdec_sfd_player *p) {
    enum kosdec_sfd_player_result result = file_queue_ready(p);
    if(result != KOSDEC_SFD_PLAYER_OK)
        return result;
    result = start(p, NULL, 0, !p->input_joint_ops);
    if(result != KOSDEC_SFD_PLAYER_OK)
        return result;
    if(p->input_joint_ops) {
        int error = p->input_joint_ops->reset_owned(&p->input_joint, &p->run.chunk, 0);
        if(error)
            return source_failed(&p->run, error);
        p->run.joint = &p->input_joint;
        p->run.joint_ops = p->input_joint_ops;
        p->run.owned_joint = true;
        p->run.input_sealed = false;
    }
    p->run.file_source = p->run.probe_file = true;
    p->run.fd = -1;
    return KOSDEC_SFD_PLAYER_OK;
}

enum kosdec_sfd_player_result kosdec_sfd_private_start_file(
    struct kosdec_sfd_player *p, void *file, const struct kosdec_sfd_file_ops *ops) {
    enum kosdec_sfd_player_result result = start_file_input(p);
    if(result == KOSDEC_SFD_PLAYER_OK) {
        p->run.file = file;
        p->run.file_ops = ops;
    }
    return result;
}

enum kosdec_sfd_player_result kosdec_sfd_private_start_mpv(
    struct kosdec_sfd_player *p, void *file, const struct kosdec_sfd_file_ops *ops,
    uint32_t video_bytes, uint64_t start_pts) {
    struct adaptive_cutoff cutoff = {0};
    if(p->run.mpv && p->run.info.state == KOSDEC_SFD_PLAYER_PLAYEND)
        cutoff = p->run.mpv_cutoff;
    enum kosdec_sfd_player_result result = kosdec_sfd_private_start_file(p, file, ops);
    if(result == KOSDEC_SFD_PLAYER_OK) {
        p->run.mpv = true;
        p->run.probe_file = false;
        p->run.video_left = video_bytes;
        kosdec_sfd_private_mpv_timeline(p->run.decoder, start_pts);
        (void)apply_cutoff(&p->run, cutoff);
    }
    return result;
}

uint64_t kosdec_sfd_private_player_mpv_next_pts(const struct kosdec_sfd_player *p) {
    return kosdec_sfd_private_mpv_next_pts(p->run.decoder);
}

enum kosdec_sfd_player_result kosdec_sfd_player_start_file(
    struct kosdec_sfd_player *p, const char *path) {
    enum kosdec_sfd_player_result ready = kosdec_sfd_private_file_ready(p, path);
    if(ready != KOSDEC_SFD_PLAYER_OK)
        return ready;

    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if(fd < 0)
        return KOSDEC_SFD_PLAYER_ERROR;
    struct stat info;
    int status = fstat(fd, &info);
    if(status < 0 || !S_ISREG(info.st_mode)) {
        int error = status < 0 ? errno : EINVAL;
        close(fd);
        errno = error;
        return KOSDEC_SFD_PLAYER_ERROR;
    }

    enum kosdec_sfd_player_result result = start_file_input(p);
    if(result != KOSDEC_SFD_PLAYER_OK) {
        int error = errno;
        close(fd);
        errno = error;
        return result;
    }
    p->run.fd = fd;
    return KOSDEC_SFD_PLAYER_OK;
}

struct kosdec_adx_joint *kosdec_sfd_private_get_input_joint(
    struct kosdec_sfd_player *p, int (*init)(struct kosdec_adx_joint *, void *, size_t),
    const struct kosdec_sfd_joint_ops *ops) {
    if(!p || !p->config.input_queue) {
        errno = EINVAL;
        return NULL;
    }
    if(p->destroying) {
        errno = EBUSY;
        return NULL;
    }
    if(!p->input_joint_ops) {
        if((p->run.streaming || p->run.linked_video.enabled) &&
           p->run.info.state != KOSDEC_SFD_PLAYER_PLAYEND) {
            errno = EBUSY;
            return NULL;
        }
        int error = init(&p->input_joint, p->config.input_queue, p->config.input_queue_bytes);
        if(error) {
            errno = error;
            return NULL;
        }
        p->input_joint_ops = ops;
    }
    return &p->input_joint;
}

enum kosdec_sfd_player_result kosdec_sfd_player_close_input_joint(struct kosdec_sfd_player *p) {
    if(!p)
        return KOSDEC_SFD_PLAYER_INVALID;
    if(!p->input_joint_ops)
        return KOSDEC_SFD_PLAYER_OK;
    if(p->run.joint == &p->input_joint)
        return KOSDEC_SFD_PLAYER_BUSY;
    int error = p->input_joint_ops->close_owned(&p->input_joint);
    if(error == EBUSY)
        return KOSDEC_SFD_PLAYER_BUSY;
    if(error) {
        errno = error;
        return KOSDEC_SFD_PLAYER_ERROR;
    }
    p->input_joint_ops = NULL;
    return KOSDEC_SFD_PLAYER_OK;
}

enum kosdec_sfd_player_result kosdec_sfd_private_start_joint(
    struct kosdec_sfd_player *p, struct kosdec_adx_joint *joint,
    const struct kosdec_sfd_joint_ops *ops, enum sfd_joint_input input) {
    enum kosdec_sfd_player_result result = start(p, NULL, 0, false);
    if(result == KOSDEC_SFD_PLAYER_OK) {
        p->run.joint = joint;
        p->run.owned_joint = joint == &p->input_joint;
        p->run.joint_ops = ops;
        p->run.input_sealed = false;
        p->run.linked_mpv = input == SFD_JOINT_LINKED_MPV;
        p->run.linked_program = input == SFD_JOINT_LINKED_PROGRAM;
        if(p->run.linked_mpv)
            kosdec_sfd_private_mpv_timeline(p->run.decoder, 0);
    }
    return result;
}

static size_t ring_add(size_t head, size_t count, size_t capacity) {
    size_t end = capacity - head;
    return count < end ? head + count : count - end;
}

enum kosdec_sfd_player_result kosdec_sfd_player_write(
    struct kosdec_sfd_player *p, const uint8_t *data, size_t bytes, size_t *consumed) {
    if(!consumed)
        return KOSDEC_SFD_PLAYER_INVALID;
    *consumed = 0;
    if(!p || (!data && bytes))
        return KOSDEC_SFD_PLAYER_INVALID;
    if(p->destroying)
        return KOSDEC_SFD_PLAYER_BUSY;
    struct player_run *run = &p->run;
    if(run->info.state == KOSDEC_SFD_PLAYER_FAILED)
        return KOSDEC_SFD_PLAYER_ERROR;
    if(!active(run) || !run->streaming || run->file_source || run->input_sealed)
        return KOSDEC_SFD_PLAYER_INVALID;

    size_t capacity = p->config.input_queue_bytes;
    size_t room = capacity - run->queued;
    size_t copy = bytes < room ? bytes : room;
    if(copy) {
        size_t tail = ring_add(run->queue_head, run->queued, capacity);
        size_t first = capacity - tail;
        if(first > copy)
            first = copy;
        memcpy(p->config.input_queue + tail, data, first);
        if(first < copy)
            memcpy(p->config.input_queue, data + first, copy - first);
        run->queued += copy;
        *consumed = copy;
    }
    return copy < bytes ? KOSDEC_SFD_PLAYER_FULL : KOSDEC_SFD_PLAYER_OK;
}

enum kosdec_sfd_player_result kosdec_sfd_player_finish_input(struct kosdec_sfd_player *p) {
    if(!p)
        return KOSDEC_SFD_PLAYER_INVALID;
    if(p->destroying)
        return KOSDEC_SFD_PLAYER_BUSY;
    if(p->run.info.state == KOSDEC_SFD_PLAYER_FAILED)
        return KOSDEC_SFD_PLAYER_ERROR;
    if(!active(&p->run) || !p->run.streaming || p->run.file_source)
        return KOSDEC_SFD_PLAYER_INVALID;
    p->run.input_sealed = true;
    return KOSDEC_SFD_PLAYER_OK;
}

static size_t source_queued(const struct player_run *run) {
    return run->streaming ? run->queued : run->memory_left;
}

static size_t source_contiguous(const struct kosdec_sfd_player *p) {
    const struct player_run *run = &p->run;
    size_t bytes = source_queued(run);
    size_t tail = p->config.input_queue_bytes - run->queue_head;
    return run->streaming && bytes > tail ? tail : bytes;
}

static const uint8_t *source_data(const struct kosdec_sfd_player *p) {
    return p->run.streaming ? p->config.input_queue + p->run.queue_head : p->run.memory;
}

static void consume(struct kosdec_sfd_player *p, size_t bytes) {
    if(!bytes)
        return;
    struct player_run *run = &p->run;
    if(run->streaming) {
        run->queue_head = ring_add(run->queue_head, bytes, p->config.input_queue_bytes);
        run->queued -= bytes;
    } else {
        run->memory += bytes;
        run->memory_left -= bytes;
        if(run->joint)
            run->joint_consumed += bytes;
    }
}

static enum kosdec_sfd_player_result picture_error(struct player_run *run,
    enum kosdec_sfd_mpeg_stream_result error) {
    run->info.picture_error = error;
    run->info.state = KOSDEC_SFD_PLAYER_FAILED;
    run->info.paused = false;
    return KOSDEC_SFD_PLAYER_ERROR;
}

static enum kosdec_sfd_player_result feed_picture(struct kosdec_sfd_player *p) {
    struct player_run *run = &p->run;
    size_t consumed;
    struct kosdec_sfd_packet *packet = &run->pending_video;
    enum kosdec_sfd_mpeg_stream_result result = kosdec_sfd_private_mpeg_write_packet(
        run->decoder, packet, &consumed);
    consume(p, consumed);
    packet->data += consumed;
    packet->offset += consumed;
    packet->bytes -= consumed;
    if(result != KOSDEC_SFD_MPEG_STREAM_OK && result != KOSDEC_SFD_MPEG_STREAM_FULL)
        return picture_error(run, result);
    if(!consumed)
        return picture_error(run, KOSDEC_SFD_MPEG_STREAM_LIMIT);
    return KOSDEC_SFD_PLAYER_PROGRESS;
}

static void linked_video_write(struct kosdec_sfd_player *p, const void *data, size_t bytes) {
    struct linked_video_queue *q = &p->run.linked_video;
    const size_t capacity = p->config.input_queue_bytes;
    const size_t tail = ring_add(q->head, q->bytes, capacity);
    size_t first = capacity - tail;
    if(first > bytes)
        first = bytes;
    memcpy(p->config.input_queue + tail, data, first);
    if(first < bytes)
        memcpy(p->config.input_queue, (const uint8_t *)data + first, bytes - first);
    q->bytes += bytes;
}

static void linked_video_drop(struct kosdec_sfd_player *p, size_t bytes) {
    struct linked_video_queue *q = &p->run.linked_video;
    q->head = ring_add(q->head, bytes, p->config.input_queue_bytes);
    q->bytes -= bytes;
}

static enum kosdec_sfd_player_result linked_video_feed(struct kosdec_sfd_player *p) {
    struct player_run *run = &p->run;
    struct linked_video_queue *q = &run->linked_video;
    struct kosdec_sfd_packet *packet = &q->packet;
    if(!packet->bytes) {
        if(!q->bytes)
            return KOSDEC_SFD_PLAYER_NEED_INPUT;
        size_t first = p->config.input_queue_bytes - q->head;
        if(first > sizeof(*packet))
            first = sizeof(*packet);
        memcpy(packet, p->config.input_queue + q->head, first);
        if(first < sizeof(*packet))
            memcpy((uint8_t *)packet + first, p->config.input_queue, sizeof(*packet) - first);
        linked_video_drop(p, sizeof(*packet));
        if(!packet->bytes) {
            enum kosdec_sfd_mpeg_stream_result r = kosdec_sfd_mpeg_stream_finish(run->decoder);
            return r == KOSDEC_SFD_MPEG_STREAM_OK ? KOSDEC_SFD_PLAYER_PROGRESS :
                picture_error(run, r);
        }
    }

    struct kosdec_sfd_packet span = *packet;
    span.data = p->config.input_queue + q->head;
    size_t contiguous = p->config.input_queue_bytes - q->head;
    if(span.bytes > contiguous)
        span.bytes = contiguous;
    size_t used;
    enum kosdec_sfd_mpeg_stream_result r = kosdec_sfd_private_mpeg_write_packet(
        run->decoder, &span, &used);
    linked_video_drop(p, used);
    packet->bytes -= used;
    packet->offset += used;
    if(r != KOSDEC_SFD_MPEG_STREAM_OK && r != KOSDEC_SFD_MPEG_STREAM_FULL)
        return picture_error(run, r);
    return used ? KOSDEC_SFD_PLAYER_PROGRESS : picture_error(run, KOSDEC_SFD_MPEG_STREAM_LIMIT);
}

static enum kosdec_sfd_player_result demux_window(struct kosdec_sfd_player *p,
    union kosdec_sfd_player_output *output) {
    struct player_run *run = &p->run;
    size_t queued = source_queued(run);
    size_t offered = queued < LINKED_DEMUX_BYTES ? queued : LINKED_DEMUX_BYTES;
    if(run->streaming && offered > p->config.input_queue_bytes - run->queue_head)
        offered = p->config.input_queue_bytes - run->queue_head;

    struct kosdec_sfd_packet packet;
    size_t consumed;
    bool final = run->input_sealed && offered == queued;
    enum kosdec_sfd_demux_result result = run->linked_program
        ? sfd_demux_feed_segment(&run->demux, source_data(p), offered, final, &consumed, &packet)
        : kosdec_sfd_demux_feed(&run->demux, source_data(p), offered, final, &consumed, &packet);
    switch(result) {
    case KOSDEC_SFD_DEMUX_PACKET:
        if(packet.stream_id == 0xe0) {
            if(run->linked_video.enabled) {
                const uint8_t *data = packet.data;
                packet.data = NULL;
                linked_video_write(p, &packet, sizeof(packet));
                linked_video_write(p, data, packet.bytes);
                consume(p, consumed);
            } else {
                consume(p, consumed - packet.bytes);
                run->pending_video = packet;
            }
        } else if(packet.stream_id != p->config.audio_stream_id) {
            consume(p, consumed);
        } else if(p->audio_enabled) {
            consume(p, consumed - packet.bytes);
            run->pending_audio = packet.bytes;
            output->audio = packet;
            return run->loan = KOSDEC_SFD_PLAYER_AUDIO;
        } else {
            run->audio_discarded |= packet.bytes != 0;
            consume(p, consumed);
        }
        return KOSDEC_SFD_PLAYER_PROGRESS;
    case KOSDEC_SFD_DEMUX_NEED_INPUT:
        consume(p, consumed);
        return consumed ? KOSDEC_SFD_PLAYER_PROGRESS : KOSDEC_SFD_PLAYER_NEED_INPUT;
    case KOSDEC_SFD_DEMUX_DONE: {
        consume(p, consumed);
        run->program_ended = true;
        if(run->linked_video.enabled) {
            const struct kosdec_sfd_packet end = {0};
            linked_video_write(p, &end, sizeof(end));
            return KOSDEC_SFD_PLAYER_SEGMENT_END;
        }
        enum kosdec_sfd_mpeg_stream_result sealed =
            kosdec_sfd_mpeg_stream_finish(run->decoder);
        if(sealed != KOSDEC_SFD_MPEG_STREAM_OK)
            return picture_error(run, sealed);
        return KOSDEC_SFD_PLAYER_PROGRESS;
    }
    default:
        consume(p, consumed);
        run->info.demux_error = result;
        run->info.state = KOSDEC_SFD_PLAYER_FAILED;
        return KOSDEC_SFD_PLAYER_ERROR;
    }
}

static enum kosdec_sfd_player_result feed_mpv(struct kosdec_sfd_player *p) {
    struct player_run *run = &p->run;
    size_t queued = source_queued(run);
    if(!queued) {
        if(!run->input_sealed)
            return KOSDEC_SFD_PLAYER_NEED_INPUT;
        if(run->video_left)
            return picture_error(run, KOSDEC_SFD_MPEG_STREAM_TRUNCATED);
        enum kosdec_sfd_mpeg_stream_result r = kosdec_sfd_mpeg_stream_finish(run->decoder);
        return r == KOSDEC_SFD_MPEG_STREAM_OK ? KOSDEC_SFD_PLAYER_PROGRESS : picture_error(run, r);
    }

    size_t bytes = queued;
    if(run->streaming && bytes > p->config.input_queue_bytes - run->queue_head)
        bytes = p->config.input_queue_bytes - run->queue_head;
    if(bytes > 2048)
        bytes = 2048;
    if(run->video_left) {
        if(bytes > run->video_left)
            bytes = run->video_left;
        enum kosdec_sfd_mpeg_stream_result r = kosdec_sfd_mpeg_stream_write(run->decoder,
            source_data(p), bytes, &bytes);
        if(r != KOSDEC_SFD_MPEG_STREAM_OK && r != KOSDEC_SFD_MPEG_STREAM_FULL)
            return picture_error(run, r);
        if(!bytes)
            return picture_error(run, KOSDEC_SFD_MPEG_STREAM_LIMIT);
        run->video_left -= bytes;
    }
    consume(p, bytes);
    return KOSDEC_SFD_PLAYER_PROGRESS;
}

static int read_vfs(void *file, uint8_t *out, size_t room, size_t *bytes, bool *eof) {
    ssize_t count = read(*(int *)file, out, room);
    if(count < 0)
        return errno == EINTR ? EAGAIN : errno;
    *bytes = (size_t)count;
    *eof = count == 0;
    return 0;
}

static enum kosdec_sfd_player_result read_file_window(struct kosdec_sfd_player *p) {
    struct player_run *run = &p->run;
    size_t request = p->config.input_queue_bytes - run->queue_head;
    if(request > 2048)
        request = 2048;
    int error = read_vfs(&run->fd, p->config.input_queue + run->queue_head,
        request, &run->queued, &run->input_sealed);
    if(error)
        return error == EAGAIN ? KOSDEC_SFD_PLAYER_NEED_INPUT : source_failed(run, error);
    return KOSDEC_SFD_PLAYER_PROGRESS;
}

static int read_async_file_window(struct kosdec_sfd_player *p) {
    struct player_run *run = &p->run;
    size_t capacity = p->config.input_queue_bytes;
    if(run->queued == capacity || run->input_sealed || run->program_ended)
        return 0;
    size_t tail = ring_add(run->queue_head, run->queued, capacity);
    size_t room = capacity - run->queued;
    if(room > capacity - tail)
        room = capacity - tail;
    if(room > 2048)
        room = 2048;
    size_t bytes = 0;
    bool eof = false;
    int error = run->file_ops->read(run->file, p->config.input_queue + tail, room, &bytes, &eof);
    if(error && error != EAGAIN)
        return error;
    run->queued += bytes;
    run->input_sealed = eof;
    return 0;
}

static enum kosdec_sfd_player_result finish_playback(struct player_run *run) {
    run->decode_drained = true;
    enum kosdec_sfd_player_result retired = retire_source(run, true);
    if(retired == KOSDEC_SFD_PLAYER_BUSY)
        return KOSDEC_SFD_PLAYER_NEED_INPUT;
    if(retired != KOSDEC_SFD_PLAYER_OK)
        return retired;
    run->info.state = KOSDEC_SFD_PLAYER_PLAYEND;
    return KOSDEC_SFD_PLAYER_DONE;
}

static enum kosdec_sfd_player_result read_joint_window(struct player_run *run) {
    if(settle_joint(run) < 0)
        return source_failed(run, errno);

    int error = run->joint_ops->get(run->joint, &run->chunk, &run->input_sealed);
    if(error)
        return source_failed(run, error);
    run->memory = run->chunk.data;
    run->memory_left = run->chunk.bytes;
    return run->memory_left || run->input_sealed ?
        KOSDEC_SFD_PLAYER_PROGRESS : KOSDEC_SFD_PLAYER_NEED_INPUT;
}

static enum kosdec_sfd_player_result refill_file_or_joint(struct kosdec_sfd_player *p) {
    if(p->run.joint)
        return read_joint_window(&p->run);
    return p->run.file_ops ? KOSDEC_SFD_PLAYER_NEED_INPUT : read_file_window(p);
}

static enum kosdec_sfd_player_result probe_named_file(struct kosdec_sfd_player *p) {
    static const uint8_t sequence[] = {0, 0, 1, 0xb3};
    struct player_run *run = &p->run;
    size_t bytes = source_contiguous(p);
    if(!bytes && !run->input_sealed)
        return refill_file_or_joint(p);

    size_t missing = sizeof(sequence) - run->mpv_prefix_bytes;
    if(bytes > missing)
        bytes = missing;
    if(bytes) {
        memcpy(run->mpv_prefix + run->mpv_prefix_bytes, source_data(p), bytes);
        consume(p, bytes);
        run->mpv_prefix_bytes += bytes;
    }
    if(run->mpv_prefix_bytes < sizeof(sequence) &&
       (!run->input_sealed || source_queued(run)))
        return KOSDEC_SFD_PLAYER_PROGRESS;

    run->probe_file = false;
    size_t prefix_bytes = run->mpv_prefix_bytes;
    run->mpv_prefix_bytes = 0;
    if(prefix_bytes == sizeof(sequence) && !memcmp(run->mpv_prefix, sequence, sizeof(sequence))) {
        run->named_mpv = run->mpv_has_input = true;
        kosdec_sfd_private_mpv_timeline(run->decoder, 0);
        enum kosdec_sfd_mpeg_stream_result r = kosdec_sfd_private_mpv_write_segment(
            run->decoder, sequence, sizeof(sequence), &bytes);
        return r == KOSDEC_SFD_MPEG_STREAM_OK ? KOSDEC_SFD_PLAYER_PROGRESS : picture_error(run, r);
    }

    struct kosdec_sfd_packet packet;
    enum kosdec_sfd_demux_result r = kosdec_sfd_demux_feed(
        &run->demux, run->mpv_prefix, prefix_bytes, false, &bytes, &packet);
    if(r == KOSDEC_SFD_DEMUX_NEED_INPUT)
        return KOSDEC_SFD_PLAYER_PROGRESS;
    run->info.demux_error = r;
    run->info.state = KOSDEC_SFD_PLAYER_FAILED;
    return KOSDEC_SFD_PLAYER_ERROR;
}

bool kosdec_sfd_player_release_linked_mpv(struct kosdec_sfd_player *p) {
    if(!p || p->destroying || !active(&p->run) || !p->run.linked_mpv)
        return false;
    p->run.unlink_pending = true;
    return true;
}

bool kosdec_sfd_player_release_linked_program(struct kosdec_sfd_player *p) {
    if(!p || p->destroying || !active(&p->run) || !p->run.linked_program)
        return false;
    p->run.unlink_pending = true;
    return true;
}

static void reset_linked_decoder(struct kosdec_sfd_player *p) {
    struct player_run *run = &p->run;
    run->prior_pictures = kosdec_sfd_player_decoded_pictures(p);
    run->prior_skips = kosdec_sfd_player_skipped_pictures(p);
    run->decoder = kosdec_sfd_mpeg_stream_init_profile(p->config.picture_workspace,
        p->config.picture_workspace_bytes, p->config.coded, p->config.coded_bytes, p->config.profile);
    kosdec_sfd_mpeg_stream_set_controls(run->decoder, &p->decode_controls);
}

static enum kosdec_sfd_player_result next_linked_program(struct kosdec_sfd_player *p) {
    struct player_run *run = &p->run;
    if(!run->segment_reported) {
        run->segment_reported = true;
        return KOSDEC_SFD_PLAYER_SEGMENT_END;
    }
    if(!run->memory_left) {
        if(run->input_sealed)
            return finish_playback(run);
        enum kosdec_sfd_player_result r = read_joint_window(run);
        if(r == KOSDEC_SFD_PLAYER_NEED_INPUT && run->unlink_pending)
            return finish_playback(run);
        return r;
    }

    reset_linked_decoder(p);
    kosdec_sfd_demux_init(&run->demux);
    run->program_ended = run->segment_reported = false;
    return KOSDEC_SFD_PLAYER_PROGRESS;
}

/* The selected audio stream may run at most one program ahead of the picture decoder. Drain
   queued E0 when the joint needs data or the caller's spool is full. */
static enum kosdec_sfd_player_result linked_read_ahead(struct kosdec_sfd_player *p,
    union kosdec_sfd_player_output *output) {
    struct player_run *run = &p->run;
    struct linked_video_queue *q = &run->linked_video;
    if(q->input_end)
        return KOSDEC_SFD_PLAYER_NEED_INPUT;
    if(run->program_ended) {
        if(!run->memory_left && !run->input_sealed) {
            enum kosdec_sfd_player_result r = read_joint_window(run);
            if(r == KOSDEC_SFD_PLAYER_ERROR ||
               (r == KOSDEC_SFD_PLAYER_NEED_INPUT && !run->unlink_pending))
                return r;
        }
        if(!run->memory_left) {
            q->input_end = true;
            return KOSDEC_SFD_PLAYER_PROGRESS;
        }
        if(q->audio_segment != q->video_segment)
            return KOSDEC_SFD_PLAYER_NEED_INPUT;
        if(q->audio_segment == SIZE_MAX)
            return source_failed(run, EOVERFLOW);
        ++q->audio_segment;
        kosdec_sfd_demux_init(&run->demux);
        run->program_ended = false;
    }
    if(p->config.input_queue_bytes - q->bytes < sizeof(q->packet) + LINKED_DEMUX_BYTES)
        return KOSDEC_SFD_PLAYER_NEED_INPUT;
    if(!run->memory_left && !run->input_sealed)
        return read_joint_window(run);
    return demux_window(p, output);
}

enum kosdec_sfd_player_result sfd_player_service_linked_input(struct kosdec_sfd_player *p,
    union kosdec_sfd_player_output *output) {
    const struct player_run *run = &p->run;
    if(!run->linked_video.enabled || !active(run) || run->info.paused ||
       run->loan != KOSDEC_SFD_PLAYER_OK)
        return KOSDEC_SFD_PLAYER_NEED_INPUT;
    return linked_read_ahead(p, output);
}

static enum kosdec_sfd_player_result linked_video_next(struct kosdec_sfd_player *p) {
    struct player_run *run = &p->run;
    struct linked_video_queue *q = &run->linked_video;
    if(q->input_end && !q->bytes)
        return finish_playback(run);
    if(q->video_segment == q->audio_segment)
        return KOSDEC_SFD_PLAYER_NEED_INPUT;
    ++q->video_segment;
    reset_linked_decoder(p);
    return KOSDEC_SFD_PLAYER_PROGRESS;
}

static enum kosdec_sfd_player_result refill_mpv(struct kosdec_sfd_player *p, bool boundary) {
    struct player_run *run = &p->run;
    enum kosdec_sfd_player_result r = refill_file_or_joint(p);
    if(r == KOSDEC_SFD_PLAYER_NEED_INPUT && run->unlink_pending &&
       (boundary || !run->mpv_has_input))
        return finish_playback(run);
    return r;
}

static enum kosdec_sfd_player_result feed_linked_mpv(struct kosdec_sfd_player *p) {
    struct player_run *run = &p->run;
    size_t span = source_contiguous(p);
    if(!span) {
        if(run->input_sealed)
            return picture_error(run, KOSDEC_SFD_MPEG_STREAM_TRUNCATED);
        return refill_mpv(p, false);
    }

    size_t offer = span < 2048 ? span : 2048;
    size_t bytes;
    enum kosdec_sfd_mpeg_stream_result r = kosdec_sfd_private_mpv_write_segment(
        run->decoder, source_data(p), offer, &bytes);
    run->mpv_has_input |= bytes != 0;
    consume(p, bytes);
    if(r != KOSDEC_SFD_MPEG_STREAM_OK && r != KOSDEC_SFD_MPEG_STREAM_FULL)
        return picture_error(run, r);
    return bytes ? KOSDEC_SFD_PLAYER_PROGRESS : picture_error(run, KOSDEC_SFD_MPEG_STREAM_LIMIT);
}

static enum kosdec_sfd_player_result next_linked_mpv(struct kosdec_sfd_player *p) {
    static const uint8_t start[] = {0, 0, 1, 0xb3};
    static const uint8_t end[] = {0, 0, 1, 0xb7};
    static const char footer_marker[] = KOSDEC_SFD_MPV_METADATA_MARKER;
    enum { FOOTER_COMPLETE = KOSDEC_SFD_MPV_METADATA_BYTES + 1 };
    struct player_run *run = &p->run;
    size_t span = source_contiguous(p);
    if(!span) {
        bool boundary = !run->mpv_prefix_bytes &&
                        (!run->mpv_footer_bytes || run->mpv_footer_bytes == FOOTER_COMPLETE);
        if(!run->input_sealed)
            return refill_mpv(p, boundary);
        return boundary ? finish_playback(run) :
            picture_error(run, KOSDEC_SFD_MPEG_STREAM_TRUNCATED);
    }

    const uint8_t *data = source_data(p);
    if(run->mpv_footer_bytes && run->mpv_footer_bytes < FOOTER_COMPLETE) {
        size_t offset = run->mpv_footer_bytes - 1;
        size_t remaining = KOSDEC_SFD_MPV_METADATA_BYTES - offset;
        size_t bytes = span < remaining ? span : remaining;
        size_t marker_start = KOSDEC_SFD_MPV_METADATA_BYTES - sizeof(footer_marker);
        for(size_t i = 0; i < bytes; ++i, ++offset) {
            if((offset < 4 && data[i] != 0) ||
               (offset >= marker_start && data[i] != (uint8_t)footer_marker[offset - marker_start])) {
                consume(p, i + 1);
                return picture_error(run, KOSDEC_SFD_MPEG_STREAM_INVALID);
            }
        }
        run->mpv_footer_bytes += bytes;
        consume(p, bytes);
        return KOSDEC_SFD_PLAYER_PROGRESS;
    }

    size_t bytes = sizeof(start) - run->mpv_prefix_bytes;
    if(bytes > span)
        bytes = span;
    memcpy(run->mpv_prefix + run->mpv_prefix_bytes, data, bytes);
    consume(p, bytes);
    run->mpv_prefix_bytes += bytes;
    if(run->mpv_prefix_bytes < sizeof(start))
        return KOSDEC_SFD_PLAYER_PROGRESS;
    if(!run->mpv_footer_bytes && !memcmp(run->mpv_prefix, end, sizeof(end))) {
        run->mpv_prefix_bytes = 0;
        run->mpv_footer_bytes = 1;
        return KOSDEC_SFD_PLAYER_PROGRESS;
    }
    if(run->named_mpv || memcmp(run->mpv_prefix, start, sizeof(start)))
        return picture_error(run, KOSDEC_SFD_MPEG_STREAM_INVALID);

    uint64_t next_pts = kosdec_sfd_private_mpv_next_pts(run->decoder);
    reset_linked_decoder(p);
    kosdec_sfd_private_mpv_timeline(run->decoder, next_pts);
    (void)apply_cutoff(run, run->mpv_cutoff);
    run->mpv_prefix_bytes = run->mpv_footer_bytes = 0;
    enum kosdec_sfd_mpeg_stream_result r =
        kosdec_sfd_private_mpv_write_segment(run->decoder, start, sizeof(start), &bytes);
    return r == KOSDEC_SFD_MPEG_STREAM_OK ? KOSDEC_SFD_PLAYER_PROGRESS : picture_error(run, r);
}

enum kosdec_sfd_player_result kosdec_sfd_player_service(struct kosdec_sfd_player *p,
    union kosdec_sfd_player_output *output) {
    return sfd_player_service_checked(p, output, NULL);
}

enum kosdec_sfd_player_result sfd_player_service_checked(struct kosdec_sfd_player *p,
    union kosdec_sfd_player_output *output, const struct sfd_checkpoint *checkpoint) {
    if(!p || !output)
        return KOSDEC_SFD_PLAYER_INVALID;
    struct player_run *run = &p->run;
    if(p->destroying || run->loan != KOSDEC_SFD_PLAYER_OK)
        return KOSDEC_SFD_PLAYER_BUSY;
    switch(run->info.state) {
    case KOSDEC_SFD_PLAYER_STOPPED: return KOSDEC_SFD_PLAYER_INVALID;
    case KOSDEC_SFD_PLAYER_PLAYEND: return KOSDEC_SFD_PLAYER_DONE;
    case KOSDEC_SFD_PLAYER_STOPPING:
        return run->natural_stop ? finish_playback(run) : KOSDEC_SFD_PLAYER_BUSY;
    case KOSDEC_SFD_PLAYER_FAILED: return KOSDEC_SFD_PLAYER_ERROR;
    default: break;
    }
    if(run->info.paused)
        return KOSDEC_SFD_PLAYER_PAUSED;
    if(run->file_source && run->owned_joint) {
        if(!run->file_input_finished && !run->program_ended) {
            kosdec_sfd_file_read read_file = run->file_ops ? run->file_ops->read : read_vfs;
            void *file = run->file_ops ? run->file : &run->fd;
            int error = run->joint_ops->fill_file(run->joint, read_file, file,
                &run->file_input_finished);
            if(error)
                return source_failed(run, error);
        }
    } else if(run->file_ops) {
        int error = read_async_file_window(p);
        if(error)
            return source_failed(run, error);
    }

    if(run->probe_file)
        return probe_named_file(p);
    if(run->linked_video.enabled && run->info.video_frames) {
        enum kosdec_sfd_player_result r = linked_read_ahead(p, output);
        if(r != KOSDEC_SFD_PLAYER_NEED_INPUT)
            return r;
    }

    struct kosdec_sfd_mpeg_frame frame;
    enum kosdec_sfd_mpeg_stream_result result =
        sfd_mpeg_pull_checked(run->decoder, &frame, checkpoint);
    switch(result) {
    case KOSDEC_SFD_MPEG_STREAM_FRAME:
        if(run->linked_mpv || run->linked_program) {
            if(run->info.video_frames == SIZE_MAX) {
                kosdec_sfd_mpeg_stream_release(run->decoder);
                return picture_error(run, KOSDEC_SFD_MPEG_STREAM_LIMIT);
            }
            frame.index = run->info.video_frames;
        }
        output->video = frame;
        run->info.video_frames = frame.index + 1;
        run->info.state = KOSDEC_SFD_PLAYER_PLAYING;
        return run->loan = KOSDEC_SFD_PLAYER_VIDEO;
    case KOSDEC_SFD_MPEG_STREAM_DONE:
        if(run->linked_program)
            return run->linked_video.enabled ? linked_video_next(p) : next_linked_program(p);
        return run->linked_mpv || run->named_mpv ? next_linked_mpv(p) : finish_playback(run);
    case KOSDEC_SFD_MPEG_STREAM_NEED_INPUT:
        if(run->linked_video.enabled) {
            enum kosdec_sfd_player_result r = linked_video_feed(p);
            return r == KOSDEC_SFD_PLAYER_NEED_INPUT && !run->info.video_frames
                ? linked_read_ahead(p, output) : r;
        }
        if(run->linked_mpv || run->named_mpv)
            return feed_linked_mpv(p);
        if(run->joint && !run->memory_left && !run->input_sealed)
            return read_joint_window(run);
        if(run->mpv)
            return feed_mpv(p);
        if(run->pending_video.bytes)
            return feed_picture(p);
        if(run->file_source && run->streaming && !run->file_ops && !run->queued && !run->input_sealed)
            return read_file_window(p);
        return demux_window(p, output);
    default:
        return picture_error(run, result);
    }
}

enum kosdec_sfd_player_result kosdec_sfd_player_release(struct kosdec_sfd_player *p) {
    if(!p)
        return KOSDEC_SFD_PLAYER_INVALID;
    struct player_run *run = &p->run;
    if(run->loan == KOSDEC_SFD_PLAYER_VIDEO) {
        enum kosdec_sfd_mpeg_stream_result result =
            kosdec_sfd_mpeg_stream_release(run->decoder);
        if(result != KOSDEC_SFD_MPEG_STREAM_OK)
            return picture_error(run, result);
    } else if(run->loan == KOSDEC_SFD_PLAYER_AUDIO) {
        consume(p, run->pending_audio);
        run->pending_audio = 0;
    } else {
        return KOSDEC_SFD_PLAYER_INVALID;
    }
    run->loan = KOSDEC_SFD_PLAYER_OK;
    return KOSDEC_SFD_PLAYER_OK;
}

enum kosdec_sfd_player_result kosdec_sfd_player_pause(struct kosdec_sfd_player *p, bool paused) {
    if(!p || !active(&p->run))
        return KOSDEC_SFD_PLAYER_INVALID;
    p->run.info.paused = paused;
    return KOSDEC_SFD_PLAYER_OK;
}

enum kosdec_sfd_player_result kosdec_sfd_player_stop(struct kosdec_sfd_player *p) {
    if(!p)
        return KOSDEC_SFD_PLAYER_INVALID;
    if(p->run.loan != KOSDEC_SFD_PLAYER_OK)
        return KOSDEC_SFD_PLAYER_BUSY;
    enum kosdec_sfd_player_result retired = retire_source(&p->run, false);
    if(retired != KOSDEC_SFD_PLAYER_OK)
        return retired;
    size_t decoded = kosdec_sfd_player_decoded_pictures(p);
    size_t skipped = kosdec_sfd_player_skipped_pictures(p);
    p->run = (struct player_run){
        .stopped_decoded_pictures = decoded, .stopped_skipped_pictures = skipped
    };
    return KOSDEC_SFD_PLAYER_OK;
}

void sfd_player_begin_destroy(struct kosdec_sfd_player *p) {
    p->destroying = true;
}

const struct kosdec_sfd_mpeg_stream *kosdec_sfd_player_get_decoder(
    const struct kosdec_sfd_player *p) {
    return p && !p->destroying ? p->config.picture_workspace : NULL;
}

void kosdec_sfd_player_get_info(const struct kosdec_sfd_player *p,
    struct kosdec_sfd_player_info *info) {
    if(p && info) {
        *info = p->run.info;
        if(p->destroying) {
            info->state = KOSDEC_SFD_PLAYER_STOPPING;
            info->paused = false;
        }
        info->input_queued = source_queued(&p->run);
        if(p->run.streaming && !p->run.file_source)
            info->input_room = p->config.input_queue_bytes - p->run.queued;
    }
}

size_t kosdec_sfd_player_decoded_pictures(const struct kosdec_sfd_player *p) {
    if(!p)
        return 0;
    if(!p->run.decoder)
        return p->run.stopped_decoded_pictures;
    size_t decoded = kosdec_sfd_mpeg_stream_decoded_pictures(p->run.decoder);
    return decoded > SIZE_MAX - p->run.prior_pictures ? SIZE_MAX :
        p->run.prior_pictures + decoded;
}

size_t kosdec_sfd_player_skipped_pictures(const struct kosdec_sfd_player *p) {
    if(!p)
        return 0;
    if(!p->run.decoder)
        return p->run.stopped_skipped_pictures;
    size_t skipped = kosdec_sfd_private_mpeg_skipped_pictures(p->run.decoder);
    return skipped > SIZE_MAX - p->run.prior_skips ? SIZE_MAX :
        p->run.prior_skips + skipped;
}

bool kosdec_sfd_player_get_image_size(const struct kosdec_sfd_player *p,
    struct kosdec_sfd_image_size *size) {
    if(!p || !size)
        return false;
    const struct sfd_picture_layout layout = sfd_picture_layout(p->config.profile);
    *size = (struct kosdec_sfd_image_size){layout.width, layout.height};
    return true;
}

size_t kosdec_sfd_player_pending_pictures(const struct kosdec_sfd_player *p) {
    if(!p || !active(&p->run))
        return 0;
    return kosdec_sfd_player_decoded_pictures(p) - p->run.info.video_frames +
           (p->run.loan == KOSDEC_SFD_PLAYER_VIDEO);
}

bool kosdec_sfd_player_get_decode_pool(const struct kosdec_sfd_player *p,
    size_t *pictures, bool *drained) {
    if(!p || !pictures || !drained)
        return false;
    *pictures = kosdec_sfd_player_pending_pictures(p);
    *drained = p->run.decode_drained;
    return true;
}
