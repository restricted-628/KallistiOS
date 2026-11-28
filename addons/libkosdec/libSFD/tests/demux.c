#include <kosdec/sfd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SECTOR = 2048 };
static const uint64_t clock_max = (UINT64_C(1) << 33) - 1;

#define CHECK(test) do { \
    if(!(test)) { fprintf(stderr, "demux:%d: %s\n", __LINE__, #test); exit(1); } \
} while(0)

struct fixture {
    uint8_t data[2 * SECTOR];
    size_t bytes, video_header, audio_time, program_end;
};

static void emit(struct fixture *f, const uint8_t *data, size_t bytes) {
    CHECK(bytes <= sizeof(f->data) - f->bytes);
    memcpy(f->data + f->bytes, data, bytes);
    f->bytes += bytes;
}

static void code(struct fixture *f, uint8_t id) {
    const uint8_t start[] = { 0, 0, 1, id };
    emit(f, start, sizeof(start));
}

static void length(struct fixture *f, uint16_t bytes) {
    const uint8_t field[] = { bytes >> 8, bytes };
    emit(f, field, sizeof(field));
}

static void time_field(struct fixture *f, unsigned prefix, uint64_t ticks) {
    const uint8_t field[] = {
        (prefix << 4) | (((ticks >> 30) & 7) << 1) | 1,
        ticks >> 22, (((ticks >> 15) & 127) << 1) | 1,
        ticks >> 7, ((ticks & 127) << 1) | 1
    };
    emit(f, field, sizeof(field));
}

static void pack(struct fixture *f, uint64_t scr) {
    code(f, 0xba);
    time_field(f, 2, scr);
    const uint8_t mux_rate[] = { 0x80, 0x01, 0x01 };
    emit(f, mux_rate, sizeof(mux_rate));
}

static const uint8_t video[] = { 0x10, 0, 0, 1, 0xb9, 0xff };
static const uint8_t audio[] = { 0x80, 0, 0xff, 0x7b, 0x00 };
static const uint8_t audio_next[] = { 0x31, 0x32 };

static struct fixture make_fixture(void) {
    struct fixture f = {0};
    const uint8_t system[6] = { 0x80, 0x01, 0x01, 0x00, 0x21, 0xff };
    const uint8_t std[] = { 0xff, 0x40, 0x00 };
    static uint8_t ignored[SECTOR];
    const uint8_t no_time[] = { 0x0f };
    pack(&f, clock_max - 2);
    code(&f, 0xbb);
    length(&f, sizeof(system));
    emit(&f, system, sizeof(system));
    code(&f, 0xbf);
    length(&f, sizeof(ignored));
    emit(&f, ignored, sizeof(ignored));

    code(&f, 0xe0);
    f.video_header = f.bytes;
    length(&f, sizeof(std) + 10 + sizeof(video));
    emit(&f, std, sizeof(std));
    time_field(&f, 3, 4);
    time_field(&f, 1, clock_max - 1);
    emit(&f, video, sizeof(video));

    code(&f, 0xc0);
    length(&f, 5 + sizeof(audio));
    f.audio_time = f.bytes;
    time_field(&f, 2, 0);
    emit(&f, audio, sizeof(audio));

    pack(&f, 3);
    code(&f, 0xe0);
    length(&f, sizeof(no_time));
    emit(&f, no_time, sizeof(no_time));
    code(&f, 0xc0);
    length(&f, 5 + sizeof(audio_next));
    time_field(&f, 2, 5);
    emit(&f, audio_next, sizeof(audio_next));
    code(&f, 0xbe);
    length(&f, 0);
    code(&f, 0xb9);
    f.program_end = f.bytes;
    memset(f.data + f.bytes, 0xff, sizeof(f.data) - f.bytes);
    f.bytes = sizeof(f.data);
    return f;
}

struct expected {
    uint8_t stream;
    uint16_t bytes;
    bool has_pts, has_dts;
    uint64_t scr, pts, dts;
    const uint8_t *data;
};

static const struct expected packets[] = {
    { 0xe0, sizeof(video), true, true, (UINT64_C(1) << 33) - 3, 4,
      (UINT64_C(1) << 33) - 2, video },
    { 0xc0, sizeof(audio), true, false, (UINT64_C(1) << 33) - 3, 0, 0, audio },
    { 0xe0, 0, false, false, 3, 0, 0, NULL },
    { 0xc0, sizeof(audio_next), true, false, 3, 5, 0, audio_next }
};

static void verify(const uint8_t *data, size_t bytes, size_t split, size_t chunk, bool final) {
    struct kosdec_sfd_demux d;
    kosdec_sfd_demux_init(&d);
    size_t pos = 0, index = 0, offset = 0;
    for(;;) {
        size_t end = pos < split ? split : bytes;
        size_t offered = end - pos < chunk ? end - pos : chunk;
        size_t used;
        struct kosdec_sfd_packet event = { .stream_id = 0x11 };
        enum kosdec_sfd_demux_result result = kosdec_sfd_demux_feed(&d, data + pos,
            offered, final && pos + offered == bytes, &used, &event);
        CHECK(used <= offered);
        if(result == KOSDEC_SFD_DEMUX_PACKET) {
            CHECK(index < sizeof(packets) / sizeof(packets[0]));
            const struct expected *p = &packets[index];
            CHECK(event.stream_id == p->stream && event.payload_bytes == p->bytes);
            CHECK(event.has_pts == p->has_pts && event.has_dts == p->has_dts);
            CHECK(event.scr == p->scr && event.pts == p->pts && event.dts == p->dts);
            CHECK(event.offset == offset && event.bytes <= p->bytes - offset);
            if(event.bytes) {
                CHECK(event.bytes <= used);
                CHECK(event.data == data + pos + used - event.bytes);
                CHECK(!memcmp(event.data, p->data + offset, event.bytes));
            } else {
                CHECK(!event.data && !p->bytes);
            }
            offset += event.bytes;
            if(offset == p->bytes) {
                ++index;
                offset = 0;
            }
        } else {
            CHECK(event.stream_id == 0x11 && used == offered);
            CHECK(result == KOSDEC_SFD_DEMUX_NEED_INPUT || result == KOSDEC_SFD_DEMUX_DONE);
        }
        pos += used;
        if(pos == bytes && result != KOSDEC_SFD_DEMUX_PACKET) {
            CHECK(result == (final ? KOSDEC_SFD_DEMUX_DONE : KOSDEC_SFD_DEMUX_NEED_INPUT));
            break;
        }
        CHECK(used || result == KOSDEC_SFD_DEMUX_PACKET);
    }
    CHECK(index == sizeof(packets) / sizeof(packets[0]) && !offset);
    size_t used;
    struct kosdec_sfd_packet event;
    CHECK(kosdec_sfd_demux_feed(&d, NULL, 0, true, &used, &event) == KOSDEC_SFD_DEMUX_DONE);
    CHECK(!used);
}

static void finishes_as(const uint8_t *data, size_t bytes, enum kosdec_sfd_demux_result expected) {
    struct kosdec_sfd_demux d;
    kosdec_sfd_demux_init(&d);
    struct kosdec_sfd_packet event = {0};
    size_t used, pos = 0;
    enum kosdec_sfd_demux_result result;
    do {
        result = kosdec_sfd_demux_feed(&d, data + pos, bytes - pos, true, &used, &event);
        CHECK(used <= bytes - pos);
        pos += used;
    } while(result == KOSDEC_SFD_DEMUX_PACKET);
    CHECK(result == expected);
    CHECK(kosdec_sfd_demux_feed(&d, NULL, 0, true, &used, &event) == expected);
    CHECK(!used);
}

static void maximum_packet(void) {
    struct fixture head = {0};
    const uint8_t system[6] = { 0x80, 1, 1, 0, 0x21, 0xff };
    const uint8_t no_time = 0x0f;
    pack(&head, 42);
    code(&head, 0xbb);
    length(&head, sizeof(system));
    emit(&head, system, sizeof(system));
    code(&head, 0xe0);
    length(&head, UINT16_MAX);
    emit(&head, &no_time, 1);

    size_t payload_end = head.bytes + UINT16_MAX - 1;
    size_t bytes = (payload_end + 4 + SECTOR - 1) / SECTOR * SECTOR;
    uint8_t *data = malloc(bytes + 1);
    CHECK(data);
    memcpy(data, head.data, head.bytes);
    memset(data + head.bytes, 0x4a, UINT16_MAX - 1);
    memcpy(data + payload_end, "\0\0\1\xb9", 4);
    memset(data + payload_end + 4, 0xff, bytes + 1 - payload_end - 4);

    struct kosdec_sfd_demux d;
    kosdec_sfd_demux_init(&d);
    size_t pos = 0, total = 0;
    while(pos < bytes) {
        size_t offered = bytes - pos < 4093 ? bytes - pos : 4093;
        size_t used;
        struct kosdec_sfd_packet event;
        enum kosdec_sfd_demux_result result = kosdec_sfd_demux_feed(&d, data + pos,
            offered, pos + offered == bytes, &used, &event);
        CHECK(used && used <= offered);
        pos += used;
        if(result == KOSDEC_SFD_DEMUX_PACKET) {
            CHECK(event.offset == total && event.payload_bytes == UINT16_MAX - 1);
            CHECK(event.data == data + head.bytes + total && event.stream_id == 0xe0);
            CHECK(event.scr == 42 && !event.has_pts && !event.has_dts);
            total += event.bytes;
        } else {
            CHECK(result == (pos == bytes ? KOSDEC_SFD_DEMUX_DONE : KOSDEC_SFD_DEMUX_NEED_INPUT));
        }
    }
    CHECK(total == UINT16_MAX - 1);
    finishes_as(data, bytes + 1, KOSDEC_SFD_DEMUX_INVALID);
    free(data);
}

static void check_outer_header(const struct fixture *f) {
    enum { OUTER_BYTES = 8192 };
    static const char marker[] = "Sofdec Stream                   ";
    size_t bytes = OUTER_BYTES + f->bytes;
    uint8_t *wrapped = calloc(1, bytes);
    CHECK(wrapped);
    memcpy(wrapped, marker, sizeof(marker) - 1);
    /* A start code in the opaque wrapper must not select an earlier pack. */
    memcpy(wrapped + 80, f->data, 12);
    memcpy(wrapped + OUTER_BYTES, f->data, f->bytes);

    for(size_t split = 1; split < sizeof(marker); ++split)
        verify(wrapped, bytes, split, bytes, true);
    verify(wrapped, bytes, OUTER_BYTES - 1, bytes, true);
    verify(wrapped, bytes, OUTER_BYTES + 2, bytes, true);
    verify(wrapped, bytes, 0, 1, true);

    struct kosdec_sfd_info info;
    uint8_t output[sizeof(video)];
    CHECK(kosdec_sfd_video_extract(wrapped, bytes, output, sizeof(output), &info) == KOSDEC_SFD_OK);
    CHECK(info.video_bytes == sizeof(output) && !memcmp(output, video, sizeof(output)));
    CHECK(kosdec_sfd_video_extract(f->data, f->bytes, NULL, 0, &info) == KOSDEC_SFD_INVALID);
    finishes_as(wrapped, 31, KOSDEC_SFD_DEMUX_TRUNCATED);
    finishes_as(wrapped, OUTER_BYTES - 1, KOSDEC_SFD_DEMUX_TRUNCATED);
    finishes_as(wrapped, OUTER_BYTES + 3, KOSDEC_SFD_DEMUX_TRUNCATED);
    CHECK(kosdec_sfd_video_extract(wrapped, OUTER_BYTES - 1, NULL, 0, &info) == KOSDEC_SFD_TRUNCATED);
    wrapped[31] = 0;
    finishes_as(wrapped, bytes, KOSDEC_SFD_DEMUX_INVALID);
    CHECK(kosdec_sfd_video_extract(wrapped, bytes, NULL, 0, &info) == KOSDEC_SFD_INVALID);
    wrapped[31] = ' ';
    wrapped[OUTER_BYTES + 3] = 0xbb;
    finishes_as(wrapped, bytes, KOSDEC_SFD_DEMUX_INVALID);
    CHECK(kosdec_sfd_video_extract(wrapped, bytes, NULL, 0, &info) == KOSDEC_SFD_INVALID);
    free(wrapped);
    puts("SFD OUTER HEADER PASS exact framing, one-byte input and packet identity");
}

int main(void) {
    struct fixture f = make_fixture();
    for(size_t split = 1; split <= f.bytes; ++split)
        verify(f.data, f.bytes, split, f.bytes, true);
    verify(f.data, f.bytes, 0, 1, true);
    verify(f.data, f.bytes, 0, 23, false);
    check_outer_header(&f);

    for(size_t end = 0; end < f.bytes; ++end)
        finishes_as(f.data, end, KOSDEC_SFD_DEMUX_TRUNCATED);
    f.data[f.program_end] = 0;
    finishes_as(f.data, f.bytes, KOSDEC_SFD_DEMUX_INVALID);
    f.data[f.program_end] = 0xff;
    f.data[f.audio_time + 2] &= 0xfe;
    finishes_as(f.data, f.bytes, KOSDEC_SFD_DEMUX_INVALID);
    f.data[f.audio_time + 2] |= 1;
    f.data[f.video_header + 1] = 4;
    finishes_as(f.data, f.bytes, KOSDEC_SFD_DEMUX_INVALID);
    f.data[f.video_header + 1] = 19;
    f.data[f.video_header - 1] = 0xe1;
    finishes_as(f.data, f.bytes, KOSDEC_SFD_DEMUX_UNSUPPORTED);
    f.data[f.video_header - 1] = 0xe0;
    f.data[0] = 1;
    finishes_as(f.data, f.bytes, KOSDEC_SFD_DEMUX_INVALID);
    maximum_packet();

    puts("KOSDEC_SFD_DEMUX fragmented payloads, timestamps, and EOF PASS");
    return 0;
}
