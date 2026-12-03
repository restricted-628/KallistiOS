/* Copyright (C) 2026 Joseph Black */
#include <kosdec/mp2_stream.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SAMPLES = 2 * KOSDEC_MP2_FRAME_SAMPLES, FRAME_BYTES = 1253 };

static void put(uint8_t *dst, unsigned *pos, unsigned value, unsigned count) {
    while(count) {
        unsigned bit = (value >> --count) & 1u;
        dst[*pos >> 3] |= bit << (7u - (*pos & 7u));
        ++*pos;
    }
}

static void make_frame(uint8_t *frame, bool bad_group) {
    /* Joint stereo with bound 4, a shared grouped band and independent scales. */
    memset(frame, 0, FRAME_BYTES);
    frame[0] = 0xff;
    frame[1] = 0xfd;
    frame[2] = 0xe0;
    frame[3] = 0x40;
    unsigned pos = 32;
    for(unsigned band = 0; band < 30; ++band) {
        unsigned width = band < 11 ? 4 : band < 23 ? 3 : 2;
        put(frame, &pos, band == 4 ? 1 : 0, width);
        if(band < 4)
            put(frame, &pos, 0, width);
    }
    put(frame, &pos, 2, 2);
    put(frame, &pos, 2, 2);
    put(frame, &pos, 3, 6);
    put(frame, &pos, 6, 6);
    for(unsigned i = 0; i < 12; ++i)
        put(frame, &pos, bad_group && i == 11 ? 31 : 21, 5);
}

static void check_stream(const uint8_t *good, const int16_t *first) {
    size_t n = kosdec_mp2_stream_workspace_size();
    void *mem = malloc(n);
    struct kosdec_mp2_stream *stream = kosdec_mp2_stream_init(mem, n);
    assert(stream && (uintptr_t)stream % kosdec_mp2_stream_workspace_alignment() == 0);
    for(size_t i = 0; i < FRAME_BYTES; ++i) {
        bool final = i == FRAME_BYTES - 1;
        struct kosdec_mp2_progress r = kosdec_mp2_stream_decode(stream, good + i, 1,
            final, NULL, 0);
        assert(r.consumed == 1 && !r.frames);
        assert(r.result == (final ? KOSDEC_MP2_NEED_OUTPUT : KOSDEC_MP2_NEED_INPUT));
    }
    int16_t audio[SAMPLES];
    struct kosdec_mp2_progress r = kosdec_mp2_stream_decode(stream, NULL, 0, true, audio, SAMPLES);
    assert(r.result == KOSDEC_MP2_OK && r.frames == KOSDEC_MP2_FRAME_SAMPLES && !r.consumed);
    assert(!memcmp(first, audio, sizeof(audio)));
    assert(kosdec_mp2_stream_decode(stream, NULL, 0, true, NULL, 0).result == KOSDEC_MP2_DONE);
    assert(kosdec_mp2_stream_decode(stream, good, FRAME_BYTES, false, audio, SAMPLES).result == KOSDEC_MP2_DONE);
    stream = kosdec_mp2_stream_init(mem, n);
    r = kosdec_mp2_stream_decode(stream, good, FRAME_BYTES - 1, true, audio, SAMPLES);
    assert(r.result == KOSDEC_MP2_TRUNCATED && r.consumed == FRAME_BYTES - 1 && !r.frames);
    free(mem);
}

int main(void) {
    uint8_t good[FRAME_BYTES], bad[FRAME_BYTES];
    make_frame(good, false);
    make_frame(bad, true);
    struct kosdec_mp2_frame info = {.bytes = 123};
    assert(kosdec_mp2_probe(good, 3, &info) == KOSDEC_MP2_NEED_INPUT && info.bytes == 123);
    assert(kosdec_mp2_probe(good, 4, &info) == KOSDEC_MP2_OK);
    assert(info.sample_rate == 44100 && info.bitrate_kbps == 384 && info.channels == 2 &&
        info.mode == KOSDEC_MP2_JOINT_STEREO && info.bytes == FRAME_BYTES);
    const uint8_t bad_header[] = {0xff, 0xfd, 0xec, 0};
    assert(kosdec_mp2_probe(bad_header, 4, &info) == KOSDEC_MP2_INVALID);
    const uint8_t other_codec[] = {0xff, 0xfb, 0xe0, 0};
    assert(kosdec_mp2_probe(other_codec, 4, &info) == KOSDEC_MP2_UNSUPPORTED);

    size_t bytes = kosdec_mp2_workspace_size();
    void *mem = malloc(bytes), *ref_mem = malloc(bytes);
    assert(mem && ref_mem);
    assert(!kosdec_mp2_init(mem, bytes - 1) && !kosdec_mp2_init((uint8_t *)mem + 1, bytes));
    struct kosdec_mp2_decoder *d = kosdec_mp2_init(mem, bytes);
    struct kosdec_mp2_decoder *reference = kosdec_mp2_init(ref_mem, bytes);
    assert(d && reference);
    int16_t first[SAMPLES], actual[SAMPLES], expected[SAMPLES];
    assert(kosdec_mp2_decode(d, good, sizeof(good), first, SAMPLES, &info) == KOSDEC_MP2_OK);
    assert(kosdec_mp2_decode(reference, good, sizeof(good), expected, SAMPLES, &info) == KOSDEC_MP2_OK);
    assert(!memcmp(first, expected, sizeof(first)));

    unsigned nonzero = 0;
    for(unsigned i = 0; i < SAMPLES; i += 2) {
        nonzero += first[i] != 0;
        int diff = (int)first[i] - 2 * (int)first[i + 1];
        assert(diff >= -1 && diff <= 1);
    }
    assert(nonzero > 100);

    memset(actual, 0x55, sizeof(actual));
    assert(kosdec_mp2_decode(d, bad, sizeof(bad), actual, SAMPLES, &info) == KOSDEC_MP2_INVALID);
    const uint8_t protected_frame[FRAME_BYTES] = {0xff, 0xfc, 0xe0, 0x40};
    assert(kosdec_mp2_decode(d, protected_frame, sizeof(protected_frame), actual, SAMPLES, &info) ==
           KOSDEC_MP2_BAD_CRC);
    assert(kosdec_mp2_decode(d, good, sizeof(good) - 1, actual, SAMPLES, &info) == KOSDEC_MP2_NEED_INPUT);
    assert(kosdec_mp2_decode(d, good, sizeof(good), actual, SAMPLES - 1, &info) == KOSDEC_MP2_NEED_OUTPUT);
    const uint8_t rate_change[FRAME_BYTES] = {0xff, 0xfd, 0xe4, 0x40};
    assert(kosdec_mp2_decode(d, rate_change, sizeof(rate_change), actual, SAMPLES, &info) ==
           KOSDEC_MP2_FORMAT_CHANGE);
    for(unsigned i = 0; i < SAMPLES; ++i)
        assert(actual[i] == 0x5555);
    assert(kosdec_mp2_decode(d, good, sizeof(good), actual, SAMPLES, &info) == KOSDEC_MP2_OK);
    assert(kosdec_mp2_decode(reference, good, sizeof(good), expected, SAMPLES, &info) == KOSDEC_MP2_OK);
    assert(!memcmp(actual, expected, sizeof(actual)));
    free(ref_mem);
    free(mem);

    check_stream(good, first);
    puts("libMP2 PASS MPEG-1 framing, joint stereo PCM, transactional errors and bytewise streaming");
}
