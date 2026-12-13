/* Copyright (C) 2026 Joseph Black */
/* Bounded resident and incremental MPEG-1 picture decoding. */
#include <kosdec/sfd_mpeg.h>
#include "idct.h"
#include "mpeg_internal.h"
#include <setjmp.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdalign.h>

/* Escape level -256..255, five-bit scale, byte weight: the product is
   bounded by 513*31*255. Floor negatives before oddifying (zero maps
   to +1). Convert once at the SH4ZAM coefficient boundary. */
static float media_mpeg_dequantize(int level, unsigned scale, unsigned weight, int intra) {
    int value = level * 2;
    if(!intra) value += level < 0 ? -1 : 1;
    value *= (int)(scale * weight);
    value = value < 0 ? -((15 - value) / 16) : value / 16;
    if(value % 2 == 0) value += value > 0 ? -1 : 1;
    if(value < -2048) value = -2048;
    if(value > 2047) value = 2047;
    return (float)value;
}
static unsigned media_mpeg_average2(unsigned a, unsigned b) {
    return (a + b + 1) >> 1;
}
static unsigned media_mpeg_average4(unsigned a, unsigned b, unsigned c, unsigned d) {
    return (a + b + c + d + 2) >> 2;
}
static int media_mpeg_dc_coefficient(float predictor, int differential, float *out) {
    float value = (predictor + (float)differential) * 8.0f;
    if(!(value >= -2048.0f && value <= 2047.0f)) return -1;
    *out = value;
    return 0;
}
#ifdef MEDIA_MPEG_NUMERIC_TEST
float kosdec_sfd_mpeg_test_dequant(float level, unsigned scale, unsigned weight, int intra) {
    return media_mpeg_dequantize(level, scale, weight, intra);
}
float kosdec_sfd_mpeg_test_average2(float a, float b) { return media_mpeg_average2(a, b); }
float kosdec_sfd_mpeg_test_average4(float a, float b, float c, float d) { return media_mpeg_average4(a, b, c, d); }
int kosdec_sfd_mpeg_test_dc(float p, int d, float *out) { return media_mpeg_dc_coefficient(p, d, out); }
#endif

enum { TIMING_LOOKAHEAD = 4, PES_HISTORY = 4 };

enum sfd_reference_recovery {
    SFD_REFS_VALID, SFD_REFS_NEED_INTRA, SFD_REFS_NEED_SECOND
};

struct context {
    jmp_buf escape;
    struct kosdec_sfd_mpeg_stats stats;
    kosdec_sfd_mpeg_block_fn block;
    const struct sfd_checkpoint *checkpoint;
    void *user;
    size_t frame_limit, work_limit, block_limit;
    size_t decoded_pictures, skipped_pictures;
    bool skip_before_enabled, skip_empty_b;
    uint64_t skip_before_pts, adaptive_cutoff;
    uint64_t last_intra_pts, intra_interval, shortest_intra_interval;
    bool forecast_references, seen_intra;
    unsigned timed_skip_limit, timed_skip_streak;
    enum sfd_reference_recovery recovery;
    const bool *closed_group_starts;
    struct kosdec_sfd_decode_controls controls;
    const struct kosdec_sfd_mpeg_timing *timing;
    const uint64_t *temporal_pts;
    uint64_t temporal_offset;
    bool has_temporal_offset;
    unsigned char *arena;
    size_t arena_size;
};

struct resident_context {
    struct context decoder;
    alignas(max_align_t) unsigned char arena[512 * 1024];
    uint8_t pixels[KOSDEC_SFD_MPEG_FRAME_BYTES];
};
static struct context *active;
static void media_mpeg_fail(struct context *ctx, enum kosdec_sfd_mpeg_status status) {
    ctx->stats.status = status;
    longjmp(ctx->escape, 1);
}
static void media_mpeg_tick(struct context *ctx) {
    if(ctx->stats.work == ctx->work_limit)
        media_mpeg_fail(ctx, KOSDEC_SFD_MPEG_LIMIT);
    ++ctx->stats.work;
}
static void *arena_alloc(struct context *ctx, size_t n) {
    const size_t a = alignof(max_align_t);
    size_t start = (ctx->stats.allocated + a - 1) & ~(a - 1);
    if(start > ctx->arena_size || n > ctx->arena_size - start)
        media_mpeg_fail(ctx, KOSDEC_SFD_MPEG_LIMIT);
    ctx->stats.allocated = start + n;
    return ctx->arena + start;
}
static void media_mpeg_transform(struct context *ctx, const float *values,
                                 unsigned next, int16_t *residual) {
    if(ctx->stats.blocks == ctx->block_limit)
        media_mpeg_fail(ctx, KOSDEC_SFD_MPEG_LIMIT);
    ++ctx->stats.blocks;
    if(next > 1) {
        ++ctx->stats.general_blocks;
#ifndef MEDIA_MPEG_IDCT_TEST
        /* The same SH4ZAM transform and signed half bias, but keep the
           truncated result in integer form for prediction and saturation. */
        if(kosdec_sfd_private_idct_batch(values, residual, 1))
            media_mpeg_fail(ctx, KOSDEC_SFD_MPEG_COEFFICIENT);
#else
        /* Preserve the float kernel substitution used by comparison builds. */
        float output[64];
        if(kosdec_sfd_private_idct_block_f32(values, output, KOSDEC_SFD_IDCT_DENSE))
            media_mpeg_fail(ctx, KOSDEC_SFD_MPEG_COEFFICIENT);
        for(unsigned i = 0; i < 64; ++i)
            residual[i] = (int16_t)output[i];
#endif
    }
    else {
        if(values[0])
            ++ctx->stats.dc_blocks;
        else
            ++ctx->stats.zero_blocks;
        /* Integral DC in [-2048,2047]: division by eight and half bias
           are exact. A uniform block needs just one sample until observed. */
        float dc = values[0] * 0.125f;
        residual[0] = (int16_t)(dc + (dc < 0.0f ? -0.5f : 0.5f));
        if(ctx->block)
            for(unsigned i = 1; i < 64; ++i)
                residual[i] = residual[0];
    }
    if(ctx->block && ctx->block(values, residual, ctx->user))
        media_mpeg_fail(ctx, KOSDEC_SFD_MPEG_CALLBACK);
}
#define SFD_PTS_WRAP (UINT64_C(1) << 33)

static size_t processed_pictures(const struct context *ctx) {
    return ctx->decoded_pictures + ctx->skipped_pictures;
}

static const struct kosdec_sfd_mpeg_timing *next_picture_timing(const struct context *ctx) {
    return &ctx->timing[processed_pictures(ctx) % TIMING_LOOKAHEAD];
}

static bool pts_before(uint64_t pts, uint64_t cutoff) {
    uint64_t distance = (cutoff - pts) & (SFD_PTS_WRAP - 1);
    return distance && distance < SFD_PTS_WRAP / 2;
}

static bool picture_before(const struct context *ctx, uint64_t cutoff) {
    if(!ctx->timing)
        return false;
    const struct kosdec_sfd_mpeg_timing *timing = next_picture_timing(ctx);
    return timing->has_pts && pts_before(timing->pts, cutoff);
}

static void observe_intra_time(struct context *ctx, uint64_t pts) {
    if(ctx->seen_intra) {
        uint64_t step = (pts - ctx->last_intra_pts) & (SFD_PTS_WRAP - 1);
        if(step >= SFD_PTS_WRAP / 2) {
            ctx->intra_interval = ctx->shortest_intra_interval = 0;
        } else if(step) {
            uint64_t drop = ctx->intra_interval > step ? (ctx->intra_interval - step) / 8 : 0;
            ctx->intra_interval = drop ? ctx->intra_interval - drop : step;
            if(!ctx->shortest_intra_interval || step < ctx->shortest_intra_interval)
                ctx->shortest_intra_interval = step;
        }
    }
    ctx->last_intra_pts = pts;
    ctx->seen_intra = true;
}

static bool forecast_before(const struct context *ctx, uint64_t picture_pts) {
    if(!ctx->intra_interval)
        return false;
    uint64_t deadline = (ctx->last_intra_pts + ctx->intra_interval) & (SFD_PTS_WRAP - 1);
    if(!pts_before(picture_pts, deadline))
        deadline = (ctx->last_intra_pts + ctx->shortest_intra_interval) & (SFD_PTS_WRAP - 1);
    return pts_before(picture_pts, deadline) && pts_before(deadline, ctx->adaptive_cutoff);
}

static struct kosdec_sfd_mpeg_timing picture_timing(struct context *ctx) {
    if(!ctx->timing)
        return (struct kosdec_sfd_mpeg_timing){0};
    struct kosdec_sfd_mpeg_timing time = *next_picture_timing(ctx);
    if(!ctx->forecast_references)
        return time;
    uint64_t coded_time = ctx->temporal_pts[processed_pictures(ctx) % TIMING_LOOKAHEAD];
    if(coded_time == UINT64_MAX)
        return time;

    if(time.has_pts || !ctx->has_temporal_offset) {
        uint64_t anchor = time.has_pts ? time.pts : 0;
        ctx->temporal_offset = (anchor - coded_time) & (SFD_PTS_WRAP - 1);
        ctx->has_temporal_offset = true;
    }
    if(!time.has_pts) {
        time.has_pts = true;
        time.pts = (coded_time + ctx->temporal_offset) & (SFD_PTS_WRAP - 1);
    }
    return time;
}

static bool adaptive_skip(struct context *ctx, bool intra, bool b_picture,
    const struct kosdec_sfd_mpeg_timing *time) {
    if(ctx->recovery == SFD_REFS_NEED_INTRA && !intra)
        return true;
    if(ctx->recovery == SFD_REFS_NEED_SECOND && b_picture)
        return true;
    if(!time->has_pts || (!ctx->forecast_references && !ctx->timed_skip_limit))
        return false;
    if(ctx->forecast_references && intra)
        observe_intra_time(ctx, time->pts);
    if(ctx->timed_skip_streak >= ctx->timed_skip_limit)
        return false;
    bool late = !b_picture && ctx->forecast_references
        ? forecast_before(ctx, time->pts) : pts_before(time->pts, ctx->adaptive_cutoff);
    if(!late)
        return false;
    ++ctx->timed_skip_streak;
    if(!b_picture)
        ctx->recovery = SFD_REFS_NEED_INTRA;
    return true;
}

static void decoded_reference(struct context *ctx) {
    if(ctx->recovery == SFD_REFS_NEED_INTRA && ctx->closed_group_starts &&
       !ctx->closed_group_starts[processed_pictures(ctx) % TIMING_LOOKAHEAD])
        ctx->recovery = SFD_REFS_NEED_SECOND;
    else
        ctx->recovery = SFD_REFS_VALID;
}

#include "picture_decoder.h"

#ifdef MEDIA_MPEG_NUMERIC_TEST
unsigned kosdec_sfd_mpeg_test_predict(bool fast, bool backward, bool blend,
    int motion_x, int motion_y) {
    uint8_t reference[16 * 16] = {4, 60, [16] = 110, [17] = 12};
    uint8_t destination[16 * 16] = {31};
    sfd_motion_plane(reference, destination, 16, 16, 0, 0, 8,
        motion_x, motion_y, fast && backward, blend);
    return destination[0];
}
#endif

static bool supported_sequence(const uint8_t *h, bool mpv,
    enum kosdec_sfd_picture_profile profile) {
    unsigned width = h[0] * 16u + (h[1] >> 4);
    unsigned height = (h[1] & 15u) * 256u + h[2];
    const struct sfd_picture_layout layout = sfd_picture_layout(profile);
    unsigned rate = h[3] & 15u;
    bool supported_rate = rate == 5 ||
        (rate == 4 && (mpv || profile != KOSDEC_SFD_PICTURE_320X240)) ||
        (rate == 1 && profile == KOSDEC_SFD_PICTURE_160X128) ||
        ((rate == 1 || rate == 2) && (profile == KOSDEC_SFD_PICTURE_320X448 ||
                                      profile == KOSDEC_SFD_PICTURE_640X448));
    return width == layout.width && height == layout.coded_height && supported_rate;
}

/* Header admission happens before picture allocation. This is a fixed
   fixture profile, not a general MPEG validator. Repeated identical sequence
   headers are allowed; altered headers and MPEG-2 extensions are rejected. */
static enum kosdec_sfd_mpeg_status admit(const uint8_t *p, size_t n, size_t expected,
                              struct kosdec_sfd_mpeg_stats *s, size_t byte_limit,
                              size_t frame_limit) {
    if(!p || !n || !expected) return KOSDEC_SFD_MPEG_INVALID;
    if(n > byte_limit || expected > frame_limit) return KOSDEC_SFD_MPEG_LIMIT;
    if(n < 16 || memcmp(p, "\0\0\1\xb3", 4)) return KOSDEC_SFD_MPEG_INVALID;
    if(memcmp(p + n - 4, "\0\0\1\xb7", 4)) return KOSDEC_SFD_MPEG_TRUNCATED;
    uint8_t sequence[136];
    size_t sequence_len = 0, pictures = 0;
    for(size_t i = 0; i + 4 <= n; ++i) {
        if(p[i] || p[i + 1] || p[i + 2] != 1) continue;
        unsigned code = p[i + 3];
        if(code == 0xb3) {
            if(i + 12 > n) return KOSDEC_SFD_MPEG_TRUNCATED;
            const uint8_t *h = p + i + 4;
            /* Fixed default matrices, bitrate/VBV may repeat identically. */
            if(!supported_sequence(h, false, KOSDEC_SFD_PICTURE_320X240) ||
               (h[7] & 3u)) return KOSDEC_SFD_MPEG_INVALID;
            if(!sequence_len) { memcpy(sequence, h, 8); sequence_len = 8; }
            else if(memcmp(sequence, h, sequence_len)) return KOSDEC_SFD_MPEG_INVALID;
        }
        else if(code == 0) {
            if(i + 6 > n) return KOSDEC_SFD_MPEG_TRUNCATED;
            unsigned type = (p[i + 5] >> 3) & 7;
            if(type < 1 || type > 3) return KOSDEC_SFD_MPEG_INVALID;
            ++s->pictures[type];
            if(++pictures > frame_limit) return KOSDEC_SFD_MPEG_LIMIT;
        }
        else if(code == 0xb5) return KOSDEC_SFD_MPEG_INVALID;
        else if(code == 0xb7 && i + 4 != n) return KOSDEC_SFD_MPEG_INVALID;
    }
    if(pictures != expected) return KOSDEC_SFD_MPEG_TRUNCATED;
    return KOSDEC_SFD_MPEG_OK;
}

static enum kosdec_sfd_mpeg_status decode_profile(const uint8_t *input, size_t bytes,
                            size_t expected_frames, kosdec_sfd_mpeg_block_fn block,
                            kosdec_sfd_mpeg_frame_fn frame, void *user,
                            struct kosdec_sfd_mpeg_stats *stats, size_t byte_limit,
                            size_t frame_limit, size_t work_limit, void *workspace) {
    if(!stats) return KOSDEC_SFD_MPEG_INVALID;
    memset(stats, 0, sizeof(*stats));
    if(active) return stats->status = KOSDEC_SFD_MPEG_BUSY;
    enum kosdec_sfd_mpeg_status status = admit(input, bytes, expected_frames, stats,
                                    byte_limit, frame_limit);
    if(status != KOSDEC_SFD_MPEG_OK) return stats->status = status;
    struct resident_context *resident = workspace ? workspace : calloc(1, sizeof(*resident));
    if(!resident) return stats->status = KOSDEC_SFD_MPEG_LIMIT;
    if(workspace) memset(resident, 0, sizeof(*resident));
    struct context *ctx = &resident->decoder;
    ctx->stats = *stats; ctx->block = block; ctx->user = user;
    ctx->frame_limit = frame_limit; ctx->work_limit = work_limit;
    ctx->block_limit = frame_limit * (KOSDEC_SFD_MPEG_WIDTH / 16u) *
        (KOSDEC_SFD_MPEG_HEIGHT / 16u) * 6u;
    ctx->arena = resident->arena; ctx->arena_size = sizeof(resident->arena);
    active = ctx;
    if(!setjmp(ctx->escape)) {
        struct sfd_coded_buffer buffer = {.data = input, .length = bytes, .sealed = true};
        struct sfd_picture_decoder video = {0};
        struct sfd_picture *f;
        while((f = sfd_picture_next(ctx, &video, &buffer))) {
            if(ctx->stats.frames >= expected_frames) media_mpeg_fail(ctx, KOSDEC_SFD_MPEG_INVALID);
            if(video.width != 320 || video.height != 240) media_mpeg_fail(ctx, KOSDEC_SFD_MPEG_INVALID);
            if(frame) {
                memcpy(resident->pixels, f->plane[0], 320 * 240);
                memcpy(resident->pixels + 320 * 240, f->plane[1], 160 * 120);
                memcpy(resident->pixels + 320 * 240 + 160 * 120, f->plane[2], 160 * 120);
                if(frame(resident->pixels, ctx->stats.frames, user))
                    media_mpeg_fail(ctx, KOSDEC_SFD_MPEG_CALLBACK);
            }
            ++ctx->stats.frames;
        }
        if(ctx->stats.frames != expected_frames || buffer.consumed != bytes)
            media_mpeg_fail(ctx, KOSDEC_SFD_MPEG_TRUNCATED);
    }
    *stats = ctx->stats;
    active = NULL;
    if(!workspace) free(resident);
    return stats->status;
}

enum kosdec_sfd_mpeg_status kosdec_sfd_mpeg_decode(const uint8_t *input, size_t bytes,
                            size_t frames, kosdec_sfd_mpeg_block_fn block,
                            kosdec_sfd_mpeg_frame_fn frame, void *user,
                            struct kosdec_sfd_mpeg_stats *stats) {
    return decode_profile(input, bytes, frames, block, frame, user, stats,
                          KOSDEC_SFD_MPEG_MAX_BYTES, KOSDEC_SFD_MPEG_MAX_FRAMES, 32u * KOSDEC_SFD_MPEG_MAX_BYTES, NULL);
}

enum kosdec_sfd_mpeg_status kosdec_sfd_mpeg_decode_movie(const uint8_t *input, size_t bytes,
                                  size_t frames, kosdec_sfd_mpeg_block_fn block,
                                  kosdec_sfd_mpeg_frame_fn frame, void *user,
                                  struct kosdec_sfd_mpeg_stats *stats) {
    return decode_profile(input, bytes, frames, block, frame, user, stats,
                          4u * 1024u * 1024u, 360, 384u * 1024u * 1024u, NULL);
}

size_t kosdec_sfd_mpeg_movie_workspace_size(void) { return sizeof(struct resident_context); }
size_t kosdec_sfd_mpeg_movie_workspace_alignment(void) { return alignof(struct resident_context); }
enum kosdec_sfd_mpeg_status kosdec_sfd_mpeg_decode_movie_workspace(const uint8_t *input, size_t bytes,
    size_t frames, void *workspace, size_t workspace_bytes,
    kosdec_sfd_mpeg_block_fn block, kosdec_sfd_mpeg_frame_fn frame, void *user, struct kosdec_sfd_mpeg_stats *stats) {
    if(!stats) return KOSDEC_SFD_MPEG_INVALID;
    if(!workspace || workspace_bytes < sizeof(struct resident_context) ||
       (uintptr_t)workspace % alignof(struct resident_context)) {
        memset(stats, 0, sizeof(*stats));
        return stats->status = KOSDEC_SFD_MPEG_INVALID;
    }
    return decode_profile(input, bytes, frames, block, frame, user, stats,
                          4u * 1024u * 1024u, 360, 384u * 1024u * 1024u, workspace);
}

struct pes_marker {
    uint64_t offset;
    struct kosdec_sfd_mpeg_timing timing;
};

struct kosdec_sfd_mpeg_stream {
    struct context picture;
    struct sfd_coded_buffer buffer;
    struct sfd_picture_decoder video;
    uint8_t *coded;
    size_t coded_capacity;
    size_t admitted_pictures;
    uint64_t elementary_bytes;
    uint64_t mpv_start, mpv_origin, mpv_duration, mpv_next_output;
    struct pes_marker pes[PES_HISTORY];
    struct kosdec_sfd_mpeg_timing picture_timing[TIMING_LOOKAHEAD];
    uint64_t temporal_pts[TIMING_LOOKAHEAD];
    bool closed_group_starts[TIMING_LOOKAHEAD];
    bool closed_group_pending, mpv_has_origin, mpv_has_untimed;
    unsigned pes_next, pes_count;
    uint32_t window, gop_timecode;
    uint8_t prefix_bytes, header_bytes, header_needed, references;
    uint8_t header[SFD_MPEG_SEQUENCE_MAX_BYTES], sequence[SFD_MPEG_SEQUENCE_MAX_BYTES];
    uint16_t padding_offset, padding_end;
    uint8_t padding_value;
    bool has_sequence, saw_end, padding_seen, sealed, borrowed, mpv_rates;
    enum kosdec_sfd_mpeg_stream_result terminal;
    enum kosdec_sfd_picture_profile profile;
    alignas(max_align_t) unsigned char pictures[];
};

size_t kosdec_sfd_mpeg_stream_workspace_size(void) {
    return kosdec_sfd_mpeg_stream_workspace_size_for_profile(KOSDEC_SFD_PICTURE_320X240);
}

size_t kosdec_sfd_mpeg_stream_workspace_size_for_profile(enum kosdec_sfd_picture_profile profile) {
    const struct sfd_picture_layout layout = sfd_picture_layout(profile);
    return layout.width ? sizeof(struct kosdec_sfd_mpeg_stream) +
        3 * (size_t)layout.width * layout.coded_height * 3 / 2 : 0;
}

size_t kosdec_sfd_mpeg_stream_workspace_alignment(void) {
    return alignof(struct kosdec_sfd_mpeg_stream);
}

struct kosdec_sfd_mpeg_stream *kosdec_sfd_mpeg_stream_init(void *workspace,
    size_t workspace_bytes, uint8_t *coded, size_t coded_bytes) {
    return kosdec_sfd_mpeg_stream_init_profile(workspace, workspace_bytes, coded,
        coded_bytes, KOSDEC_SFD_PICTURE_320X240);
}

struct kosdec_sfd_mpeg_stream *kosdec_sfd_mpeg_stream_init_profile(void *workspace,
    size_t workspace_bytes, uint8_t *coded, size_t coded_bytes,
    enum kosdec_sfd_picture_profile profile) {
    const size_t required = kosdec_sfd_mpeg_stream_workspace_size_for_profile(profile);
    if(!workspace || !required || workspace_bytes < required ||
       (uintptr_t)workspace % alignof(struct kosdec_sfd_mpeg_stream) ||
       !coded || !sfd_mpeg_coded_capacity_valid(coded_bytes))
        return NULL;

    struct kosdec_sfd_mpeg_stream *s = workspace;
    memset(s, 0, required);
    s->profile = profile;
    s->window = UINT32_MAX;
    const struct sfd_picture_layout layout = sfd_picture_layout(profile);
    size_t macroblocks = (layout.width / 16u) * (layout.coded_height / 16u);
    s->picture.frame_limit = SIZE_MAX / (macroblocks * 6);
    s->picture.block_limit = s->picture.frame_limit * (macroblocks * 6);
    s->picture.closed_group_starts = s->closed_group_starts;
    s->picture.temporal_pts = s->temporal_pts;
    s->picture.arena = s->pictures;
    s->picture.arena_size = required - sizeof(*s);
    s->buffer.data = s->coded = coded;
    s->coded_capacity = coded_bytes;
    return s;
}

void kosdec_sfd_private_mpv_timeline(struct kosdec_sfd_mpeg_stream *s, uint64_t start) {
    s->mpv_rates = true;
    s->picture.timing = s->picture_timing;
    s->mpv_start = s->mpv_next_output = start;
}

static uint64_t mpv_nominal_ticks(const struct kosdec_sfd_mpeg_stream *s, uint64_t frames) {
    const unsigned rate = s->sequence[3] & 15u;
    if(rate == 1)
        return 3753 * frames + 3 * (frames / 4) + 3 * (frames % 4) / 4;
    return frames * (rate == 2 ? 3750 : rate == 4 ? 3003 : 3000);
}

uint64_t kosdec_sfd_private_mpv_next_pts(const struct kosdec_sfd_mpeg_stream *s) {
    uint64_t duration = s->mpv_duration;
    if(s->mpv_has_untimed) {
        uint64_t nominal = mpv_nominal_ticks(s, s->admitted_pictures);
        if(duration < nominal)
            duration = nominal;
    }
    return (s->mpv_start + duration) & (SFD_PTS_WRAP - 1);
}

/* The latest coded presentation position can precede a B picture in
   byte order. Account for the whole clip before applying decode skips. */
static struct kosdec_sfd_mpeg_timing mpv_picture_time(struct kosdec_sfd_mpeg_stream *s,
    unsigned temporal_ref, uint64_t coded_pts) {
    if(coded_pts != UINT64_MAX) {
        if(!s->admitted_pictures) {
            s->mpv_origin = coded_pts;
            if(temporal_ref)
                (void)sfd_mpeg_timecode_ticks(s->gop_timecode, 0, s->sequence[3] & 15u, &s->mpv_origin);
            s->mpv_has_origin = true;
        }
        if(s->mpv_has_origin && coded_pts >= s->mpv_origin) {
            uint64_t end;
            if(sfd_mpeg_timecode_ticks(s->gop_timecode, temporal_ref + 1,
                s->sequence[3] & 15u, &end) && end - s->mpv_origin > s->mpv_duration)
                s->mpv_duration = end - s->mpv_origin;
            return (struct kosdec_sfd_mpeg_timing){.has_pts = true,
                .pts = (s->mpv_start + coded_pts - s->mpv_origin) & (SFD_PTS_WRAP - 1)};
        }
    }
    s->mpv_has_untimed = true;
    return (struct kosdec_sfd_mpeg_timing){0};
}

static void mark_pes(struct kosdec_sfd_mpeg_stream *s, const struct kosdec_sfd_packet *packet) {
    s->pes[s->pes_next] = (struct pes_marker) {
        .offset = s->elementary_bytes,
        .timing = { .pts = packet->pts, .dts = packet->dts,
                    .has_pts = packet->has_pts, .has_dts = packet->has_dts }
    };
    s->pes_next = (s->pes_next + 1) % PES_HISTORY;
    if(s->pes_count < PES_HISTORY)
        ++s->pes_count;
}

static void mark_picture(struct kosdec_sfd_mpeg_stream *s) {
    struct kosdec_sfd_mpeg_timing *timing =
        &s->picture_timing[s->admitted_pictures % TIMING_LOOKAHEAD];
    *timing = (struct kosdec_sfd_mpeg_timing){0};
    uint64_t prefix = s->elementary_bytes - 4;
    /* A four-byte start code can straddle up to four nonempty packets.
       Its first byte determines the packet, even when recognized later. */
    for(unsigned i = 0; i < s->pes_count; ++i) {
        struct pes_marker *pes = &s->pes[(s->pes_next + PES_HISTORY - 1 - i) % PES_HISTORY];
        if(pes->offset <= prefix) {
            *timing = pes->timing;
            pes->timing = (struct kosdec_sfd_mpeg_timing){0};
            break;
        }
    }
}

static enum kosdec_sfd_mpeg_stream_result admit_byte(struct kosdec_sfd_mpeg_stream *s,
                                                     uint8_t byte, bool segment) {
    if(s->saw_end)
        return KOSDEC_SFD_MPEG_STREAM_INVALID;
    if(s->header_needed) {
        s->header[s->header_bytes++] = byte;
        if(s->header_bytes < s->header_needed)
            return KOSDEC_SFD_MPEG_STREAM_OK;
        unsigned header_size = s->header_needed;
        if(header_size >= 8) {
            if(!supported_sequence(s->header, s->mpv_rates, s->profile))
                return KOSDEC_SFD_MPEG_STREAM_INVALID;
            /* VBV size is advisory for a decoder using caller-owned coded
               storage. Preserve all picture, timing and matrix parameters. */
            if(s->has_sequence &&
               (memcmp(s->sequence, s->header, 6) ||
                ((s->sequence[6] ^ s->header[6]) & 0xe0) ||
                ((s->sequence[7] ^ s->header[7]) & 0x07) ||
                memcmp(s->sequence + 8, s->header + 8, header_size - 8)))
                return KOSDEC_SFD_MPEG_STREAM_INVALID;
            unsigned needed = sfd_mpeg_sequence_bytes(s->header, header_size);
            if(needed > header_size) {
                s->header_needed = (uint8_t)needed;
                return KOSDEC_SFD_MPEG_STREAM_OK;
            }
        }
        s->header_needed = s->header_bytes = 0;
        s->window = UINT32_MAX;
        if(header_size >= 8) {
            memcpy(s->sequence, s->header, header_size);
            s->has_sequence = true;
        } else if(header_size == 4) {
            s->gop_timecode = (uint32_t)s->header[0] << 24 | (uint32_t)s->header[1] << 16 |
                (uint32_t)s->header[2] << 8 | s->header[3];
            s->closed_group_pending = (s->header[3] & 0x40u) != 0;
        } else {
            unsigned type = (s->header[1] >> 3) & 7;
            if(!type || type > 3 || (type == 2 && !s->references) ||
               (type == 3 && s->references < 2))
                return KOSDEC_SFD_MPEG_STREAM_INVALID;
            if(s->admitted_pictures == s->picture.frame_limit)
                return KOSDEC_SFD_MPEG_STREAM_LIMIT;
            const size_t slot = s->admitted_pictures % TIMING_LOOKAHEAD;
            if(s->picture.timing) {
                unsigned temporal_ref = s->header[0] * 4u + (s->header[1] >> 6);
                uint64_t coded_pts = UINT64_MAX;
                (void)sfd_mpeg_timecode_ticks(s->gop_timecode, temporal_ref,
                    s->sequence[3] & 15u, &coded_pts);
                s->temporal_pts[slot] = s->mpv_rates ? UINT64_MAX : coded_pts;
                if(s->mpv_rates)
                    s->picture_timing[slot] = mpv_picture_time(s, temporal_ref, coded_pts);
            }
            s->closed_group_starts[slot] = s->closed_group_pending;
            s->closed_group_pending = false;
            ++s->admitted_pictures;
            if(type != 3 && s->references < 2)
                ++s->references;
        }
        return KOSDEC_SFD_MPEG_STREAM_OK;
    }

    s->window = (s->window << 8) | byte;
    if(s->prefix_bytes < 4 && ++s->prefix_bytes == 4 && s->window != 0x000001b3u)
        return KOSDEC_SFD_MPEG_STREAM_INVALID;
    switch(s->window) {
    case 0x000001b3u:
        s->gop_timecode = 0;
        s->closed_group_pending = false;
        s->header_needed = 8;
        break;
    case 0x000001b8u:
        s->header_needed = 4;
        break;
    case 0x00000100u:
        if(s->picture.timing && !s->mpv_rates)
            mark_picture(s);
        s->header_needed = 2;
        break;
    case 0x000001b5u:
        return KOSDEC_SFD_MPEG_STREAM_INVALID;
    case 0x000001b7u:
        s->saw_end = true;
        return segment ? KOSDEC_SFD_MPEG_STREAM_DONE : KOSDEC_SFD_MPEG_STREAM_OK;
    }
    return KOSDEC_SFD_MPEG_STREAM_OK;
}

/* A final video PES can fill the rest of its payload with 0x00 or 0xff.
   Keep the fill value and packet extent across fragmented input. */
static enum kosdec_sfd_mpeg_stream_result consume_end_padding(
    struct kosdec_sfd_mpeg_stream *s, const struct kosdec_sfd_packet *packet,
    size_t start, size_t *consumed) {
    size_t count = packet->bytes - start;
    if(!count)
        return KOSDEC_SFD_MPEG_STREAM_OK;
    if(packet->offset + start != s->padding_offset ||
       packet->payload_bytes != s->padding_end ||
       count > (size_t)(s->padding_end - s->padding_offset))
        return s->terminal = KOSDEC_SFD_MPEG_STREAM_INVALID;
    if(!s->padding_seen) {
        s->padding_value = packet->data[start];
        if(s->padding_value != 0 && s->padding_value != 0xff)
            return s->terminal = KOSDEC_SFD_MPEG_STREAM_INVALID;
        s->padding_seen = true;
    }
    for(size_t i = start; i < packet->bytes; ++i) {
        if(packet->data[i] != s->padding_value)
            return s->terminal = KOSDEC_SFD_MPEG_STREAM_INVALID;
    }
    s->padding_offset += (uint16_t)count;
    *consumed = packet->bytes;
    return KOSDEC_SFD_MPEG_STREAM_OK;
}

static enum kosdec_sfd_mpeg_stream_result write_coded(
    struct kosdec_sfd_mpeg_stream *s, const uint8_t *input, size_t bytes,
    const struct kosdec_sfd_packet *packet, bool segment, size_t *consumed) {
    if(!consumed)
        return KOSDEC_SFD_MPEG_STREAM_INVALID;
    *consumed = 0;
    if(!s || (!input && bytes))
        return KOSDEC_SFD_MPEG_STREAM_INVALID;
    if(s->terminal != KOSDEC_SFD_MPEG_STREAM_OK)
        return s->terminal;
    if(s->sealed)
        return bytes ? KOSDEC_SFD_MPEG_STREAM_INVALID : KOSDEC_SFD_MPEG_STREAM_OK;
    if(packet && s->saw_end)
        return consume_end_padding(s, packet, 0, consumed);

    /* Keep the consumed prefix while the incoming fragment fits. Only
       slide the unread suffix when the writer actually needs the room. */
    if(s->buffer.consumed && bytes > s->coded_capacity - s->buffer.length) {
        s->buffer.length -= s->buffer.consumed;
        memmove(s->coded, s->coded + s->buffer.consumed, s->buffer.length);
        s->buffer.consumed = 0;
    }
    size_t room = s->coded_capacity - s->buffer.length;
    size_t copy = bytes < room ? bytes : room;
    if(packet && copy) {
        if(copy > UINT64_MAX - s->elementary_bytes)
            return s->terminal = KOSDEC_SFD_MPEG_STREAM_LIMIT;
        s->picture.timing = s->picture_timing;
    }
    size_t i = 0;
    for(; i < copy; ++i) {
        if(s->picture.timing &&
           s->admitted_pictures - processed_pictures(&s->picture) >= TIMING_LOOKAHEAD)
            break;
        if(packet) {
            if(i == 0 && packet->offset == 0)
                mark_pes(s, packet);
            ++s->elementary_bytes;
        }
        enum kosdec_sfd_mpeg_stream_result result = admit_byte(s, input[i], segment);
        if(result != KOSDEC_SFD_MPEG_STREAM_OK) {
            ++i;
            if(result == KOSDEC_SFD_MPEG_STREAM_DONE)
                break;  /* Include the end code; the suffix still belongs to the caller. */
            *consumed = i;
            return s->terminal = result;
        }
        if(packet && s->saw_end) {
            ++i;
            if(packet->offset + i > packet->payload_bytes) {
                *consumed = i;
                return s->terminal = KOSDEC_SFD_MPEG_STREAM_INVALID;
            }
            s->padding_offset = (uint16_t)(packet->offset + i);
            s->padding_end = packet->payload_bytes;
            break;
        }
    }
    if(i)
        memcpy(s->coded + s->buffer.length, input, i);
    s->buffer.length += i;
    *consumed = i;
    if(packet && s->saw_end)
        return consume_end_padding(s, packet, i, consumed);
    if(segment && s->saw_end)
        return kosdec_sfd_mpeg_stream_finish(s);
    return i < bytes ? KOSDEC_SFD_MPEG_STREAM_FULL : KOSDEC_SFD_MPEG_STREAM_OK;
}

enum kosdec_sfd_mpeg_stream_result kosdec_sfd_mpeg_stream_write(
    struct kosdec_sfd_mpeg_stream *s, const uint8_t *input, size_t bytes, size_t *consumed) {
    return write_coded(s, input, bytes, NULL, false, consumed);
}

enum kosdec_sfd_mpeg_stream_result kosdec_sfd_private_mpv_write_segment(
    struct kosdec_sfd_mpeg_stream *s, const uint8_t *input, size_t bytes, size_t *consumed) {
    return write_coded(s, input, bytes, NULL, true, consumed);
}

bool kosdec_sfd_mpeg_stream_set_controls(struct kosdec_sfd_mpeg_stream *s,
    const struct kosdec_sfd_decode_controls *controls) {
    if(!s || !controls || s->terminal != KOSDEC_SFD_MPEG_STREAM_OK ||
       (s->profile == KOSDEC_SFD_PICTURE_FULL_ALPHA && controls->adjust_y16))
        return false;
    s->picture.controls = *controls;
    return true;
}

bool kosdec_sfd_private_mpeg_set_skip_before_pts(struct kosdec_sfd_mpeg_stream *s,
    bool enabled, uint64_t pts) {
    if(!s || s->terminal != KOSDEC_SFD_MPEG_STREAM_OK || (enabled && pts >= SFD_PTS_WRAP))
        return false;
    s->picture.skip_before_enabled = enabled;
    s->picture.skip_before_pts = enabled ? pts : 0;
    return true;
}

bool kosdec_sfd_private_mpeg_set_adaptive_skip(struct kosdec_sfd_mpeg_stream *s,
    bool qualified, uint64_t pts, unsigned max_consecutive, bool forecast) {
    /* A linked owner may publish a new cutoff while waiting for the
       next clip. The player carries it into the fresh decoder. */
    if(!s || (qualified && pts >= SFD_PTS_WRAP) ||
       (s->terminal != KOSDEC_SFD_MPEG_STREAM_OK &&
        !(s->mpv_rates && s->terminal == KOSDEC_SFD_MPEG_STREAM_DONE)))
        return false;
    s->picture.forecast_references = forecast;
    s->picture.adaptive_cutoff = qualified ? pts : 0;
    s->picture.timed_skip_limit = qualified ? max_consecutive : 0;
    return true;
}

bool kosdec_sfd_private_mpeg_set_skip_empty_b(struct kosdec_sfd_mpeg_stream *s, bool enabled) {
    if(!s || s->terminal != KOSDEC_SFD_MPEG_STREAM_OK)
        return false;
    s->picture.skip_empty_b = enabled;
    return true;
}

size_t kosdec_sfd_private_mpeg_skipped_pictures(const struct kosdec_sfd_mpeg_stream *s) {
    return s ? s->picture.skipped_pictures : 0;
}

enum kosdec_sfd_mpeg_stream_result kosdec_sfd_private_mpeg_write_packet(
    struct kosdec_sfd_mpeg_stream *s, const struct kosdec_sfd_packet *packet, size_t *consumed) {
    return write_coded(s, packet->data, packet->bytes, packet, false, consumed);
}

enum kosdec_sfd_mpeg_stream_result kosdec_sfd_mpeg_stream_finish(
    struct kosdec_sfd_mpeg_stream *s) {
    if(!s)
        return KOSDEC_SFD_MPEG_STREAM_INVALID;
    if(s->terminal != KOSDEC_SFD_MPEG_STREAM_OK)
        return s->terminal;
    if(!s->has_sequence || !s->admitted_pictures || !s->saw_end ||
       s->padding_offset != s->padding_end)
        return s->terminal = KOSDEC_SFD_MPEG_STREAM_TRUNCATED;
    s->sealed = true;
    s->buffer.sealed = true;
    return KOSDEC_SFD_MPEG_STREAM_OK;
}

static enum kosdec_sfd_mpeg_stream_result need_coded_input(struct kosdec_sfd_mpeg_stream *s) {
    if(s->buffer.length == s->coded_capacity && !s->buffer.consumed)
        return s->terminal = KOSDEC_SFD_MPEG_STREAM_LIMIT;
    return KOSDEC_SFD_MPEG_STREAM_NEED_INPUT;
}

enum kosdec_sfd_mpeg_stream_result sfd_mpeg_pull_checked(
    struct kosdec_sfd_mpeg_stream *s, struct kosdec_sfd_mpeg_frame *frame,
    const struct sfd_checkpoint *checkpoint) {
    if(!s || !checkpoint)
        return kosdec_sfd_mpeg_stream_pull(s, frame);
    /* Keep the borrow outside the parser's setjmp/longjmp scope. */
    s->picture.checkpoint = checkpoint;
    enum kosdec_sfd_mpeg_stream_result result = kosdec_sfd_mpeg_stream_pull(s, frame);
    s->picture.checkpoint = NULL;
    return result;
}

enum kosdec_sfd_mpeg_stream_result kosdec_sfd_mpeg_stream_pull(
    struct kosdec_sfd_mpeg_stream *s, struct kosdec_sfd_mpeg_frame *frame) {
    if(!s || !frame)
        return KOSDEC_SFD_MPEG_STREAM_INVALID;
    if(s->borrowed)
        return KOSDEC_SFD_MPEG_STREAM_BUSY;
    if(s->terminal != KOSDEC_SFD_MPEG_STREAM_OK)
        return s->terminal;
    /* Avoid scanning the same incomplete picture on every small write.
       The next admitted picture establishes the previous picture boundary. */
    if(!s->sealed && s->admitted_pictures <= processed_pictures(&s->picture) + 1)
        return need_coded_input(s);

    const size_t step_budget = 4u * 1024u * 1024u;
    size_t work = s->picture.stats.work;
    s->picture.work_limit = work > SIZE_MAX - step_budget ? SIZE_MAX : work + step_budget;
    if(setjmp(s->picture.escape)) {
        switch(s->picture.stats.status) {
        case KOSDEC_SFD_MPEG_TRUNCATED:
            return s->terminal = KOSDEC_SFD_MPEG_STREAM_TRUNCATED;
        case KOSDEC_SFD_MPEG_LIMIT:
            return s->terminal = KOSDEC_SFD_MPEG_STREAM_LIMIT;
        case KOSDEC_SFD_MPEG_COEFFICIENT:
            return s->terminal = KOSDEC_SFD_MPEG_STREAM_COEFFICIENT;
        default:
            return s->terminal = KOSDEC_SFD_MPEG_STREAM_INVALID;
        }
    }
    struct sfd_picture *decoded = sfd_picture_next(&s->picture, &s->video, &s->buffer);
    if(!decoded) {
        if(!s->sealed)
            return need_coded_input(s);
        if(s->picture.stats.frames + s->picture.skipped_pictures != s->admitted_pictures)
            return s->terminal = KOSDEC_SFD_MPEG_STREAM_TRUNCATED;
        return s->terminal = KOSDEC_SFD_MPEG_STREAM_DONE;
    }
    const struct sfd_picture_layout layout = sfd_picture_layout(s->profile);
    if(s->video.width != layout.width || s->video.height != layout.coded_height ||
       s->picture.stats.frames + s->picture.skipped_pictures == s->admitted_pictures)
        return s->terminal = KOSDEC_SFD_MPEG_STREAM_INVALID;

    *frame = (struct kosdec_sfd_mpeg_frame) {
        .y = decoded->plane[0], .cb = decoded->plane[1], .cr = decoded->plane[2],
        .index = s->picture.stats.frames++, .timing = decoded->timing,
        .profile = s->profile,
        .alpha = layout.height == layout.coded_height ? NULL :
            decoded->plane[0] + (size_t)layout.width * layout.height
    };
    if(s->mpv_rates) {
        if(!frame->timing.has_pts)
            frame->timing = (struct kosdec_sfd_mpeg_timing){.has_pts = true, .pts = s->mpv_next_output};
        uint64_t period = mpv_nominal_ticks(s, s->picture.stats.frames) -
            mpv_nominal_ticks(s, s->picture.stats.frames - 1);
        s->mpv_next_output = (frame->timing.pts + period) & (SFD_PTS_WRAP - 1);
    }
    s->borrowed = true;
    return KOSDEC_SFD_MPEG_STREAM_FRAME;
}

enum kosdec_sfd_mpeg_stream_result kosdec_sfd_mpeg_stream_release(
    struct kosdec_sfd_mpeg_stream *s) {
    if(!s || !s->borrowed)
        return KOSDEC_SFD_MPEG_STREAM_INVALID;
    s->borrowed = false;
    return KOSDEC_SFD_MPEG_STREAM_OK;
}

size_t kosdec_sfd_mpeg_stream_decoded_pictures(const struct kosdec_sfd_mpeg_stream *s) {
    return s ? s->picture.decoded_pictures : 0;
}
