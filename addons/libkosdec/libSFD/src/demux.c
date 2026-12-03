/* Copyright (C) 2026 Joseph Black */
/* Source-defined packet walker. No proprietary implementation or tables. */
#include "demux_internal.h"
#include <string.h>

static const char outer_marker[] = "Sofdec Stream                   ";
enum { OUTER_BYTES = 8192 };

static int timestamp(const uint8_t *p, unsigned prefix, uint64_t *value) {
    if((p[0] >> 4) != prefix || !(p[0] & 1) || !(p[2] & 1) || !(p[4] & 1))
        return -1;
    *value = ((uint64_t)(p[0] & 14) << 29) | ((uint64_t)p[1] << 22)
           | ((uint64_t)(p[2] & 254) << 14) | ((uint64_t)p[3] << 7) | (p[4] >> 1);
    return 0;
}

static bool pack_timestamp(const uint8_t *p, uint64_t *scr) {
    return !timestamp(p, 2, scr) && (p[5] & 128) && (p[7] & 1);
}

enum kosdec_sfd_result kosdec_sfd_video_extract(const uint8_t *input, size_t bytes,
                                  uint8_t *output, size_t capacity,
                                  struct kosdec_sfd_info *info) {
    if(!info) return KOSDEC_SFD_INVALID;
    memset(info, 0, sizeof(*info));
    if(!input) return KOSDEC_SFD_INVALID;
    if(bytes > KOSDEC_SFD_MAX_BYTES) return KOSDEC_SFD_LIMIT;
    size_t pos = 0;
    if(bytes >= 4 && !memcmp(input, outer_marker, 4)) {
        size_t prefix = bytes < sizeof(outer_marker) - 1 ? bytes : sizeof(outer_marker) - 1;
        if(memcmp(input, outer_marker, prefix)) return KOSDEC_SFD_INVALID;
        if(bytes < OUTER_BYTES) return KOSDEC_SFD_TRUNCATED;
        pos = OUTER_BYTES;
    }
    if(bytes - pos < 12) return KOSDEC_SFD_TRUNCATED;
    if(memcmp(input + pos, "\0\0\1\xba", 4)) return KOSDEC_SFD_INVALID;
    int metadata = pos != 0, system = 0;
    while(pos < bytes) {
        if(bytes - pos < 4) return KOSDEC_SFD_TRUNCATED;
        if(memcmp(input + pos, "\0\0\1", 3)) return KOSDEC_SFD_INVALID;
        unsigned code = input[pos + 3];
        if(code == 0xb9) {
            size_t tail = bytes - pos - 4;
            size_t padding = (2048 - ((pos + 4) % 2048)) % 2048;
            if(tail < padding) return KOSDEC_SFD_TRUNCATED;
            if(tail != padding) return KOSDEC_SFD_INVALID;
            for(size_t i = pos + 4; i < bytes; ++i)
                if(input[i] != 255) return KOSDEC_SFD_INVALID;
            return metadata && system && info->video_bytes ? KOSDEC_SFD_OK : KOSDEC_SFD_INVALID;
        }
        if(code == 0xba) {
            if(bytes - pos < 12) return KOSDEC_SFD_TRUNCATED;
            const uint8_t *h = input + pos + 4;
            uint64_t scr;
            if(!pack_timestamp(h, &scr))
                return KOSDEC_SFD_UNSUPPORTED;
            ++info->packs; pos += 12; continue;
        }
        if(bytes - pos < 6) return KOSDEC_SFD_TRUNCATED;
        size_t length = ((size_t)input[pos + 4] << 8) | input[pos + 5];
        pos += 6;
        if(length > bytes - pos) return KOSDEC_SFD_TRUNCATED;
        size_t end = pos + length;
        if(code == 0xbb) {
            if(length < 6) return KOSDEC_SFD_INVALID;
            system = 1;
        }
        else if(code == 0xbf) {
            /* Bounded profile identification, not a general metadata parser. */
            static const char marker[] = "SofdecStream";
            for(size_t i = pos; i + sizeof(marker) - 1 <= end; ++i)
                if(!memcmp(input + i, marker, sizeof(marker) - 1)) metadata = 1;
        }
        else if(sfd_audio_stream_id(code)) ++info->audio_packets; /* Audio deliberately skipped. */
        else if(code == 0xe0) {
            size_t p = pos;
            while(p < end && input[p] == 255) ++p;
            if(p == end) return KOSDEC_SFD_INVALID;
            if((input[p] & 0xc0) == 0x40) {
                if(end - p < 2) return KOSDEC_SFD_TRUNCATED;
                p += 2;
            }
            if(p == end) return KOSDEC_SFD_TRUNCATED;
            unsigned prefix = input[p] >> 4;
            if(prefix == 2 || prefix == 3) {
                size_t size = prefix == 3 ? 10 : 5;
                uint64_t pts, dts;
                if(end - p < size) return KOSDEC_SFD_TRUNCATED;
                if(timestamp(input + p, prefix, &pts) ||
                   (prefix == 3 && timestamp(input + p + 5, 1, &dts))) return KOSDEC_SFD_INVALID;
                if(!info->timestamps) info->first_pts = pts;
                info->last_pts = pts; ++info->timestamps;
                p += size;
            }
            else if(input[p] == 15) ++p;
            else return KOSDEC_SFD_UNSUPPORTED;
            size_t payload = end - p;
            /* The fixture includes a valid header-only E0 packet near EOF. */
            if(payload > KOSDEC_SFD_MAX_BYTES - info->video_bytes) return KOSDEC_SFD_LIMIT;
            if(output) {
                if(info->video_bytes > capacity || payload > capacity - info->video_bytes)
                    return KOSDEC_SFD_LIMIT;
                memcpy(output + info->video_bytes, input + p, payload);
            }
            info->video_bytes += payload;
            ++info->video_packets;
        }
        else if(code != 0xbe) return KOSDEC_SFD_UNSUPPORTED;
        pos = end;
    }
    return KOSDEC_SFD_TRUNCATED; /* Program end is required. */
}

enum demux_state {
    DEMUX_FIRST_CODE, DEMUX_OUTER_MARKER, DEMUX_OUTER_SKIP,
    DEMUX_CODE, DEMUX_PACK, DEMUX_LENGTH, DEMUX_SKIP,
    DEMUX_PES_START, DEMUX_PES_STD, DEMUX_PES_TIME, DEMUX_PAYLOAD,
    DEMUX_PADDING, DEMUX_EOF
};

struct demux_input {
    const uint8_t *data;
    size_t bytes, used;
};

static size_t available(const struct demux_input *in, size_t wanted) {
    size_t left = in->bytes - in->used;
    return left < wanted ? left : wanted;
}

static bool take_header(struct kosdec_sfd_demux *d, struct demux_input *in,
                        unsigned size) {
    size_t bytes = available(in, size - d->have);
    if(bytes) {
        memcpy(d->header + d->have, in->data + in->used, bytes);
        in->used += bytes;
        d->have += bytes;
    }
    return d->have == size;
}

static void begin_payload(struct kosdec_sfd_demux *d) {
    d->payload_bytes = d->remaining;
    d->state = DEMUX_PAYLOAD;
}

static enum kosdec_sfd_demux_result demux_next(struct kosdec_sfd_demux *d,
    struct demux_input *in, struct kosdec_sfd_packet *packet, bool linked) {
    for(;;) {
        switch(d->state) {
        case DEMUX_FIRST_CODE:
            if(!take_header(d, in, 4))
                return KOSDEC_SFD_DEMUX_NEED_INPUT;
            d->state = memcmp(d->header, outer_marker, 4) == 0
                ? DEMUX_OUTER_MARKER : DEMUX_CODE;
            break;
        case DEMUX_OUTER_MARKER: {
            size_t bytes = available(in, sizeof(outer_marker) - 1 - d->have);
            if(bytes && memcmp(in->data + in->used, outer_marker + d->have, bytes))
                return KOSDEC_SFD_DEMUX_INVALID;
            d->have += bytes;
            in->used += bytes;
            if(d->have != sizeof(outer_marker) - 1)
                return KOSDEC_SFD_DEMUX_NEED_INPUT;
            d->remaining = OUTER_BYTES - d->have;
            d->have = 0;
            d->state = DEMUX_OUTER_SKIP;
            break;
        }
        case DEMUX_OUTER_SKIP: {
            size_t bytes = available(in, d->remaining);
            d->remaining -= bytes;
            in->used += bytes;
            if(d->remaining)
                return KOSDEC_SFD_DEMUX_NEED_INPUT;
            d->state = DEMUX_CODE;
            break;
        }
        case DEMUX_CODE:
            if(!take_header(d, in, 4))
                return KOSDEC_SFD_DEMUX_NEED_INPUT;
            if(memcmp(d->header, "\0\0\1", 3))
                return KOSDEC_SFD_DEMUX_INVALID;
            d->code = d->header[3];
            d->have = 0;
            if(!d->has_pack && d->code != 0xba)
                return KOSDEC_SFD_DEMUX_INVALID;
            if(d->code == 0xba)
                d->state = DEMUX_PACK;
            else if(d->code == 0xb9) {
                if(!d->has_system || !d->has_video)
                    return KOSDEC_SFD_DEMUX_INVALID;
                unsigned offset = (d->sector_offset + in->used % 2048) % 2048;
                d->remaining = (2048 - offset) % 2048;
                d->state = DEMUX_PADDING;
            } else if(d->code == 0xbb || d->code == 0xbe || d->code == 0xbf ||
                      sfd_audio_stream_id(d->code) || d->code == 0xe0)
                d->state = DEMUX_LENGTH;
            else
                return KOSDEC_SFD_DEMUX_UNSUPPORTED;
            break;
        case DEMUX_PACK:
            if(!take_header(d, in, 8))
                return KOSDEC_SFD_DEMUX_NEED_INPUT;
            if(!pack_timestamp(d->header, &d->scr))
                return KOSDEC_SFD_DEMUX_UNSUPPORTED;
            d->has_pack = true;
            d->have = 0;
            d->state = DEMUX_CODE;
            break;
        case DEMUX_LENGTH:
            if(!take_header(d, in, 2))
                return KOSDEC_SFD_DEMUX_NEED_INPUT;
            d->remaining = ((unsigned)d->header[0] << 8) | d->header[1];
            d->have = 0;
            if(d->code == 0xbb) {
                if(d->remaining < 6)
                    return KOSDEC_SFD_DEMUX_INVALID;
                d->has_system = true;
            }
            if(sfd_audio_stream_id(d->code) || d->code == 0xe0) {
                d->has_std = d->has_pts = d->has_dts = false;
                d->pts = d->dts = 0;
                d->state = DEMUX_PES_START;
            } else
                d->state = DEMUX_SKIP;
            break;
        case DEMUX_SKIP: {
            size_t bytes = available(in, d->remaining);
            in->used += bytes;
            d->remaining -= bytes;
            if(d->remaining)
                return KOSDEC_SFD_DEMUX_NEED_INPUT;
            d->state = DEMUX_CODE;
            break;
        }
        case DEMUX_PES_START: {
            if(!d->remaining)
                return KOSDEC_SFD_DEMUX_INVALID;
            if(in->used == in->bytes)
                return KOSDEC_SFD_DEMUX_NEED_INPUT;
            uint8_t byte = in->data[in->used++];
            --d->remaining;
            if((byte & 0xc0) == 0x40 && !d->has_std)
                d->state = DEMUX_PES_STD;
            else if(byte == 0x0f)
                begin_payload(d);
            else if((byte >> 4) == 2 || (byte >> 4) == 3) {
                d->has_dts = (byte >> 4) == 3;
                if(d->remaining < (d->has_dts ? 9 : 4))
                    return KOSDEC_SFD_DEMUX_INVALID;
                d->header[0] = byte;
                d->have = 1;
                d->state = DEMUX_PES_TIME;
            } else if(byte != 0xff || d->has_std)
                return KOSDEC_SFD_DEMUX_UNSUPPORTED;
            break;
        }
        case DEMUX_PES_STD:
            if(!d->remaining)
                return KOSDEC_SFD_DEMUX_INVALID;
            if(in->used == in->bytes)
                return KOSDEC_SFD_DEMUX_NEED_INPUT;
            ++in->used;
            --d->remaining;
            d->has_std = true;
            d->state = DEMUX_PES_START;
            break;
        case DEMUX_PES_TIME: {
            unsigned size = d->has_dts ? 10 : 5;
            if(!take_header(d, in, size))
                return KOSDEC_SFD_DEMUX_NEED_INPUT;
            if(timestamp(d->header, d->has_dts ? 3 : 2, &d->pts) ||
               (d->has_dts && timestamp(d->header + 5, 1, &d->dts)))
                return KOSDEC_SFD_DEMUX_INVALID;
            d->has_pts = true;
            d->remaining -= size - 1;
            d->have = 0;
            begin_payload(d);
            break;
        }
        case DEMUX_PAYLOAD: {
            size_t bytes = available(in, d->remaining);
            if(!bytes && d->remaining)
                return KOSDEC_SFD_DEMUX_NEED_INPUT;
            *packet = (struct kosdec_sfd_packet) {
                .data = bytes ? in->data + in->used : NULL,
                .bytes = bytes,
                .offset = d->payload_bytes - d->remaining,
                .payload_bytes = d->payload_bytes,
                .stream_id = d->code,
                .has_pts = d->has_pts, .has_dts = d->has_dts,
                .scr = d->scr, .pts = d->pts, .dts = d->dts
            };
            in->used += bytes;
            d->remaining -= bytes;
            if(d->code == 0xe0 && bytes)
                d->has_video = true;
            if(!d->remaining)
                d->state = DEMUX_CODE;
            return KOSDEC_SFD_DEMUX_PACKET;
        }
        case DEMUX_PADDING:
            while(d->remaining && in->used < in->bytes) {
                if(in->data[in->used++] != 0xff)
                    return KOSDEC_SFD_DEMUX_INVALID;
                --d->remaining;
            }
            if(d->remaining)
                return KOSDEC_SFD_DEMUX_NEED_INPUT;
            d->state = DEMUX_EOF;
            break;
        case DEMUX_EOF:
            if(linked)
                return KOSDEC_SFD_DEMUX_DONE;
            return in->used == in->bytes ? KOSDEC_SFD_DEMUX_NEED_INPUT : KOSDEC_SFD_DEMUX_INVALID;
        default:
            return KOSDEC_SFD_DEMUX_INVALID;
        }
    }
}

void kosdec_sfd_demux_init(struct kosdec_sfd_demux *d) {
    if(d)
        *d = (struct kosdec_sfd_demux){0};
}

static enum kosdec_sfd_demux_result demux_feed(struct kosdec_sfd_demux *d,
    const uint8_t *input, size_t bytes, bool final_input, size_t *consumed,
    struct kosdec_sfd_packet *packet, bool linked) {
    if(!consumed)
        return KOSDEC_SFD_DEMUX_INVALID;
    *consumed = 0;
    if(!d || !packet || (!input && bytes))
        return KOSDEC_SFD_DEMUX_INVALID;
    if(d->terminal != KOSDEC_SFD_DEMUX_NEED_INPUT)
        return d->terminal == KOSDEC_SFD_DEMUX_DONE && bytes ? KOSDEC_SFD_DEMUX_INVALID : d->terminal;

    struct demux_input in = { .data = input, .bytes = bytes };
    enum kosdec_sfd_demux_result result = demux_next(d, &in, packet, linked);
    *consumed = in.used;
    d->sector_offset = (d->sector_offset + in.used % 2048) % 2048;
    if(result == KOSDEC_SFD_DEMUX_NEED_INPUT && final_input)
        result = d->state == DEMUX_EOF ? KOSDEC_SFD_DEMUX_DONE : KOSDEC_SFD_DEMUX_TRUNCATED;
    if(result != KOSDEC_SFD_DEMUX_PACKET && result != KOSDEC_SFD_DEMUX_NEED_INPUT)
        d->terminal = result;
    return result;
}

enum kosdec_sfd_demux_result kosdec_sfd_demux_feed(struct kosdec_sfd_demux *d,
    const uint8_t *input, size_t bytes, bool final_input, size_t *consumed,
    struct kosdec_sfd_packet *packet) {
    return demux_feed(d, input, bytes, final_input, consumed, packet, false);
}

enum kosdec_sfd_demux_result sfd_demux_feed_segment(struct kosdec_sfd_demux *d,
    const uint8_t *input, size_t bytes, bool final_input, size_t *consumed,
    struct kosdec_sfd_packet *packet) {
    return demux_feed(d, input, bytes, final_input, consumed, packet, true);
}
