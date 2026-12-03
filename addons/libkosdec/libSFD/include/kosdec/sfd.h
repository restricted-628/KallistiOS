/* Copyright (C) 2026 Joseph Black */
/* Original bounded MPEG-1 program-stream and SFD input. */
#ifndef KOSDEC_SFD_H
#define KOSDEC_SFD_H
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
#define KOSDEC_SFD_MAX_BYTES (4u * 1024u * 1024u)
enum kosdec_sfd_result { KOSDEC_SFD_OK, KOSDEC_SFD_INVALID, KOSDEC_SFD_TRUNCATED, KOSDEC_SFD_LIMIT, KOSDEC_SFD_UNSUPPORTED };
struct kosdec_sfd_info {
    size_t packs, video_packets, audio_packets, video_bytes, timestamps;
    uint64_t first_pts, last_pts;
};
/* NULL output performs validated sizing only. Otherwise capacity is checked
   before every write. Accepts the fixed outer Sofdec header or a program
   with the private Sofdec metadata marker. Input/output must not overlap.
   No retained pointers. */
enum kosdec_sfd_result kosdec_sfd_video_extract(const uint8_t *input, size_t bytes,
                                  uint8_t *output, size_t capacity,
                                  struct kosdec_sfd_info *info);

struct kosdec_sfd_packet {
    const uint8_t *data;
    size_t bytes;
    uint16_t offset, payload_bytes;
    uint8_t stream_id;
    bool has_pts, has_dts;
    uint64_t scr, pts, dts; /* Raw 33-bit values in 90 kHz ticks. */
};

enum kosdec_sfd_demux_result {
    KOSDEC_SFD_DEMUX_NEED_INPUT, KOSDEC_SFD_DEMUX_PACKET, KOSDEC_SFD_DEMUX_DONE,
    KOSDEC_SFD_DEMUX_INVALID, KOSDEC_SFD_DEMUX_TRUNCATED, KOSDEC_SFD_DEMUX_UNSUPPORTED
};

/* Caller-owned parser. Serialize each instance and use init to reset it.
   Fields are parser state, private to the implementation. */
struct kosdec_sfd_demux {
    uint64_t scr, pts, dts;
    enum kosdec_sfd_demux_result terminal;
    uint16_t sector_offset, remaining, payload_bytes;
    uint8_t header[10], have, code, state;
    bool has_pack, has_system, has_video, has_std, has_pts, has_dts;
};

void kosdec_sfd_demux_init(struct kosdec_sfd_demux *demux);

/* Feed a sequential MPEG-1 program starting at its first pack or its
   fixed 8192-byte outer Sofdec header. E0 and MPEG audio stream IDs
   C0 through DF yield PACKET. The returned span borrows this call's input. offset and
   payload_bytes locate it in the packet, including an event for empty payload.
   Consume or retain the input until the event is handled. Pass only the
   unconsumed suffix to the next call. Reassert final_input through that suffix.
   NEED_INPUT consumes the offered bytes. DONE requires program end, its exact
   0xff sector padding, and final_input. Stream errors are sticky until reset.
   Input, parser, consumed and packet must be disjoint. packet changes only
   on PACKET. Offer a bounded span to bound work per call. */
enum kosdec_sfd_demux_result kosdec_sfd_demux_feed(struct kosdec_sfd_demux *demux,
    const uint8_t *input, size_t bytes, bool final_input, size_t *consumed,
    struct kosdec_sfd_packet *packet);
#ifdef __cplusplus
}
#endif
#endif
