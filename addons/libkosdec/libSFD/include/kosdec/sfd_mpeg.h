/* Copyright (C) 2026 Joseph Black */
/* Experimental bounded MPEG-1 video decoder; see libSFD/README.md. */
#ifndef KOSDEC_SFD_MPEG_H
#define KOSDEC_SFD_MPEG_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
#define KOSDEC_SFD_MPEG_MAX_BYTES (2u * 1024u * 1024u)
#define KOSDEC_SFD_MPEG_MAX_FRAMES 12u
#define KOSDEC_SFD_MPEG_WIDTH 320u
#define KOSDEC_SFD_MPEG_HEIGHT 240u
#define KOSDEC_SFD_MPEG_FRAME_BYTES (KOSDEC_SFD_MPEG_WIDTH * KOSDEC_SFD_MPEG_HEIGHT * 3u / 2u)
/* The full-alpha profile decodes 256x512. The top 256x256 is color
   and the bottom luma plane is an 8-bit opacity image. */
enum kosdec_sfd_picture_profile {
    KOSDEC_SFD_PICTURE_320X240,
    KOSDEC_SFD_PICTURE_FULL_ALPHA,
    KOSDEC_SFD_PICTURE_160X128,
    KOSDEC_SFD_PICTURE_288X160,
    KOSDEC_SFD_PICTURE_256X256,
    KOSDEC_SFD_PICTURE_480X336,
    KOSDEC_SFD_PICTURE_640X480,
    KOSDEC_SFD_PICTURE_320X224,
    KOSDEC_SFD_PICTURE_352X240,
    KOSDEC_SFD_PICTURE_320X448,
    KOSDEC_SFD_PICTURE_320X480,
    KOSDEC_SFD_PICTURE_640X448,
    KOSDEC_SFD_PICTURE_352X480
};

enum kosdec_sfd_mpeg_status { KOSDEC_SFD_MPEG_OK, KOSDEC_SFD_MPEG_INVALID, KOSDEC_SFD_MPEG_TRUNCATED, KOSDEC_SFD_MPEG_LIMIT,
                   KOSDEC_SFD_MPEG_COEFFICIENT, KOSDEC_SFD_MPEG_CALLBACK, KOSDEC_SFD_MPEG_BUSY };
struct kosdec_sfd_mpeg_stats {
    size_t frames, pictures[4], blocks, zero_blocks, dc_blocks, general_blocks;
    size_t allocated, work;
    enum kosdec_sfd_mpeg_status status;
};
typedef int (*kosdec_sfd_mpeg_block_fn)(const float *, const int16_t *, void *);
typedef int (*kosdec_sfd_mpeg_frame_fn)(const uint8_t *, size_t, void *);
/* Complete immutable input, synchronous callbacks, no reentry/thread sharing.
   expected_frames must equal the elementary stream's picture count. */
enum kosdec_sfd_mpeg_status kosdec_sfd_mpeg_decode(const uint8_t *input, size_t bytes,
                            size_t expected_frames, kosdec_sfd_mpeg_block_fn block,
                            kosdec_sfd_mpeg_frame_fn frame, void *user,
                            struct kosdec_sfd_mpeg_stats *stats);
/* Explicit video-only example profile: <=4MiB, <=360 pictures. Same format,
   synchronous ownership and numerical contract; does not change kosdec_sfd_mpeg_decode. */
enum kosdec_sfd_mpeg_status kosdec_sfd_mpeg_decode_movie(const uint8_t *input, size_t bytes,
                                  size_t expected_frames, kosdec_sfd_mpeg_block_fn block,
                                  kosdec_sfd_mpeg_frame_fn frame, void *user,
                                  struct kosdec_sfd_mpeg_stats *stats);
size_t kosdec_sfd_mpeg_movie_workspace_size(void);
size_t kosdec_sfd_mpeg_movie_workspace_alignment(void);
#ifdef MEDIA_MPEG_NUMERIC_TEST
/* Test access to the actual producer helpers, not separate model code. */
float kosdec_sfd_mpeg_test_dequant(float level, unsigned scale, unsigned weight, int intra);
float kosdec_sfd_mpeg_test_average2(float a, float b);
float kosdec_sfd_mpeg_test_average4(float a, float b, float c, float d);
int kosdec_sfd_mpeg_test_dc(float p, int d, float *out);
unsigned kosdec_sfd_mpeg_test_predict(bool fast, bool backward, bool blend,
    int motion_x, int motion_y);
#endif
/* Caller owns the whole aligned writable span through return. The decoder
   initializes it, never frees/remaps it, and retains no pointer after ordinary
   return (including callback failure). Input, stats and callback-owned objects
   must be disjoint from it: opaque callback spans are a caller obligation,
   not runtime overlap validation. No foreign longjmp or concurrent callers.
   Platform mapping, OIX and context lifetime remain entirely caller-owned. */
enum kosdec_sfd_mpeg_status kosdec_sfd_mpeg_decode_movie_workspace(const uint8_t *input, size_t bytes,
    size_t expected_frames, void *workspace, size_t workspace_bytes,
    kosdec_sfd_mpeg_block_fn block, kosdec_sfd_mpeg_frame_fn frame, void *user, struct kosdec_sfd_mpeg_stats *stats);

struct kosdec_sfd_mpeg_stream;
enum kosdec_sfd_mpeg_stream_result {
    KOSDEC_SFD_MPEG_STREAM_OK, KOSDEC_SFD_MPEG_STREAM_NEED_INPUT,
    KOSDEC_SFD_MPEG_STREAM_FRAME, KOSDEC_SFD_MPEG_STREAM_DONE,
    KOSDEC_SFD_MPEG_STREAM_FULL, KOSDEC_SFD_MPEG_STREAM_BUSY,
    KOSDEC_SFD_MPEG_STREAM_INVALID, KOSDEC_SFD_MPEG_STREAM_TRUNCATED,
    KOSDEC_SFD_MPEG_STREAM_LIMIT, KOSDEC_SFD_MPEG_STREAM_COEFFICIENT
};

/* Raw 33-bit ticks at 90 kHz. A flag distinguishes missing time from zero. */
struct kosdec_sfd_mpeg_timing {
    uint64_t pts, dts;
    bool has_pts, has_dts;
};

struct kosdec_sfd_mpeg_frame {
    const uint8_t *y, *cb, *cr;
    size_t index; /* Display order. */
    struct kosdec_sfd_mpeg_timing timing; /* Absent for raw elementary-stream input. */
    enum kosdec_sfd_picture_profile profile;
    const uint8_t *alpha; /* Full-alpha only, 256x256, same lifetime as y. */
};

struct kosdec_sfd_decode_controls {
    /* Diagonal half-pixel motion in bidirectional B macroblocks uses
       a rounded two-sample average instead of four samples. */
    bool fast_halfpel;
    /* Subtract 16 from new intra luma before clipping and reference
       storage. Existing references and outstanding loans retain their
       original samples. Full-alpha rejects this reference-domain transform. */
    bool adjust_y16;
};

/* New stream instances default to both controls off. Updates take effect
   at the next picture decode. They do not mutate any borrowed picture. */
bool kosdec_sfd_mpeg_stream_set_controls(struct kosdec_sfd_mpeg_stream *stream,
    const struct kosdec_sfd_decode_controls *controls);

size_t kosdec_sfd_mpeg_stream_workspace_size(void);
size_t kosdec_sfd_mpeg_stream_workspace_alignment(void);

/* Fixed 320x240 MPEG-1 profile. Both disjoint writable buffers belong to
   the caller for the stream lifetime. Keep all arguments disjoint from
   those buffers and serialize each instance. Reinitializing discards the
   old stream and requires all frame users to have released their borrows. */
struct kosdec_sfd_mpeg_stream *kosdec_sfd_mpeg_stream_init(void *workspace,
    size_t workspace_bytes, uint8_t *coded, size_t coded_bytes);

/* Explicit geometry. Uses the same alignment and buffer ownership
   as stream_init. Size is zero for an unknown profile. */
size_t kosdec_sfd_mpeg_stream_workspace_size_for_profile(enum kosdec_sfd_picture_profile profile);
struct kosdec_sfd_mpeg_stream *kosdec_sfd_mpeg_stream_init_profile(void *workspace,
    size_t workspace_bytes, uint8_t *coded, size_t coded_bytes,
    enum kosdec_sfd_picture_profile profile);

/* Copies an input prefix. FULL means some bytes remain to be written.
   Pull and release frames before retrying that suffix. The coded buffer
   must hold the initial headers, a complete picture and the next picture
   start plus its two initial header bytes. */
enum kosdec_sfd_mpeg_stream_result kosdec_sfd_mpeg_stream_write(
    struct kosdec_sfd_mpeg_stream *stream, const uint8_t *input, size_t bytes,
    size_t *consumed);

/* Seal at elementary-stream end code. Call only after writing all bytes. */
enum kosdec_sfd_mpeg_stream_result kosdec_sfd_mpeg_stream_finish(
    struct kosdec_sfd_mpeg_stream *stream);

/* FRAME borrows display-size Y and half-width, half-height Cb/Cr through
   release. Full-alpha supplies a display-size opacity plane as well.
   Writes can continue while held. A second pull returns BUSY until release.
   DONE follows the last display-order frame after finish. */
enum kosdec_sfd_mpeg_stream_result kosdec_sfd_mpeg_stream_pull(
    struct kosdec_sfd_mpeg_stream *stream, struct kosdec_sfd_mpeg_frame *frame);
enum kosdec_sfd_mpeg_stream_result kosdec_sfd_mpeg_stream_release(
    struct kosdec_sfd_mpeg_stream *stream);

/* Successfully decoded pictures since init, including reference pictures
   held for display reordering. The read is valid while a frame is borrowed. */
size_t kosdec_sfd_mpeg_stream_decoded_pictures(const struct kosdec_sfd_mpeg_stream *stream);
#ifdef __cplusplus
}
#endif
#endif
