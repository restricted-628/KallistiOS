#ifndef KOSDEC_SFD_MPEG_INTERNAL_H
#define KOSDEC_SFD_MPEG_INTERNAL_H

#include <kosdec/sfd.h>
#include <kosdec/sfd_mpeg.h>

/* Borrowed only during a synchronous pull. Never reenter the video owner. */
struct sfd_checkpoint {
    void (*run)(void *);
    void *context;
};

enum kosdec_sfd_mpeg_stream_result sfd_mpeg_pull_checked(
    struct kosdec_sfd_mpeg_stream *stream, struct kosdec_sfd_mpeg_frame *frame,
    const struct sfd_checkpoint *checkpoint);

struct sfd_picture_layout {
    uint16_t width, height, coded_height;
};

static inline struct sfd_picture_layout sfd_picture_layout(enum kosdec_sfd_picture_profile profile) {
    switch(profile) {
    case KOSDEC_SFD_PICTURE_320X240:
        return (struct sfd_picture_layout){KOSDEC_SFD_MPEG_WIDTH,
            KOSDEC_SFD_MPEG_HEIGHT, KOSDEC_SFD_MPEG_HEIGHT};
    case KOSDEC_SFD_PICTURE_FULL_ALPHA:
        return (struct sfd_picture_layout){256, 256, 512};
    case KOSDEC_SFD_PICTURE_160X128:
        return (struct sfd_picture_layout){160, 128, 128};
    case KOSDEC_SFD_PICTURE_288X160:
        return (struct sfd_picture_layout){288, 160, 160};
    case KOSDEC_SFD_PICTURE_256X256:
        return (struct sfd_picture_layout){256, 256, 256};
    case KOSDEC_SFD_PICTURE_480X336:
        return (struct sfd_picture_layout){480, 336, 336};
    case KOSDEC_SFD_PICTURE_640X480:
        return (struct sfd_picture_layout){640, 480, 480};
    case KOSDEC_SFD_PICTURE_320X224:
        return (struct sfd_picture_layout){320, 224, 224};
    case KOSDEC_SFD_PICTURE_352X240:
        return (struct sfd_picture_layout){352, 240, 240};
    case KOSDEC_SFD_PICTURE_320X448:
        return (struct sfd_picture_layout){320, 448, 448};
    case KOSDEC_SFD_PICTURE_320X480:
        return (struct sfd_picture_layout){320, 480, 480};
    case KOSDEC_SFD_PICTURE_640X448:
        return (struct sfd_picture_layout){640, 448, 448};
    case KOSDEC_SFD_PICTURE_352X480:
        return (struct sfd_picture_layout){352, 480, 480};
    }
    return (struct sfd_picture_layout){0};
}

enum { SFD_MPEG_SEQUENCE_MAX_BYTES = 8 + 128 };

/* The base header always fits. With a custom intra matrix the
   non-intra load bit moves to the end of the first 64-byte extension. */
static inline unsigned sfd_mpeg_sequence_bytes(const uint8_t *header, unsigned bytes) {
    unsigned length = (header[7] & 2) ? 72 : 8;
    if(bytes >= length && (header[length - 1] & 1))
        length += 64;
    return length;
}

static inline bool sfd_mpeg_coded_capacity_valid(size_t bytes) {
    return bytes >= 140 && bytes <= SIZE_MAX / 8;
}

/* Convert an MPEG-1 GOP time code and coded temporal reference to
   the native 90 kHz timeline. An invalid or unsupported code leaves pts
   untouched. The 29.97 domain uses the milliframe timing scale. */
static inline bool sfd_mpeg_timecode_ticks(uint32_t gop, unsigned temporal_ref,
    unsigned rate, uint64_t *pts) {
    const unsigned hours = (gop >> 26) & 31u;
    const unsigned minutes = (gop >> 20) & 63u;
    const unsigned seconds = (gop >> 13) & 63u;
    const unsigned picture = (gop >> 7) & 63u;
    const unsigned nominal_fps = rate == 1 || rate == 2 ? 24 : 30;
    if((rate != 1 && rate != 2 && rate != 4 && rate != 5) || !(gop & (UINT32_C(1) << 19)) ||
       hours > 23 || minutes > 59 || seconds > 59 || picture >= nominal_fps ||
       temporal_ref > 1023 || (nominal_fps == 24 && (gop >> 31)))
        return false;

    unsigned minutes_total = 60u * hours + minutes;
    unsigned frames = (60u * minutes_total + seconds) * nominal_fps + picture + temporal_ref;
    if(rate == 1) {
        /* 90000 * 1001 / 24000 = 3753 + 3/4. */
        *pts = UINT64_C(3753) * frames + 3u * frames / 4u;
        return true;
    }
    if(rate == 2) {
        *pts = UINT64_C(3750) * frames;
        return true;
    }
    if(rate == 4 && (gop >> 31))
        frames -= 2u * (minutes_total - minutes_total / 10);
    /* 90000000 / 29970 is exactly 3003 + 1/333 ticks per picture. */
    *pts = rate == 4 ? UINT64_C(3003) * frames + frames / 333 : UINT64_C(3000) * frames;
    return true;
}

/* The player supplies contiguous E0 spans and advances offset by consumed
   bytes on a partial write. Do not mix packet and raw writes on a stream. */
enum kosdec_sfd_mpeg_stream_result kosdec_sfd_private_mpeg_write_packet(
    struct kosdec_sfd_mpeg_stream *stream, const struct kosdec_sfd_packet *packet,
    size_t *consumed);

bool kosdec_sfd_private_mpeg_set_skip_before_pts(struct kosdec_sfd_mpeg_stream *,
    bool enabled, uint64_t pts);
bool kosdec_sfd_private_mpeg_set_adaptive_skip(struct kosdec_sfd_mpeg_stream *,
    bool qualified, uint64_t pts, unsigned max_consecutive, bool forecast);
bool kosdec_sfd_private_mpeg_set_skip_empty_b(struct kosdec_sfd_mpeg_stream *, bool enabled);
size_t kosdec_sfd_private_mpeg_skipped_pictures(const struct kosdec_sfd_mpeg_stream *);

/* Raw MPV clips use coded cadence and a caller-owned timeline base. */
void kosdec_sfd_private_mpv_timeline(struct kosdec_sfd_mpeg_stream *stream, uint64_t start);
uint64_t kosdec_sfd_private_mpv_next_pts(const struct kosdec_sfd_mpeg_stream *stream);

enum kosdec_sfd_mpeg_stream_result kosdec_sfd_private_mpv_write_segment(
    struct kosdec_sfd_mpeg_stream *, const uint8_t *, size_t, size_t *consumed);

enum { KOSDEC_SFD_MPV_METADATA_BYTES = 1028 };
#define KOSDEC_SFD_MPV_METADATA_MARKER "SofdecVideoStream for Dreamcast"

#endif
