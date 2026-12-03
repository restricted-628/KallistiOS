#include <kosdec/sfd_present.h>
#include "../src/present_internal.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PTS_WRAP (UINT64_C(1) << 33)
enum { Y_BYTES = 320 * 240, CHROMA_BYTES = 160 * 120 };

static void exercise(void *storage, size_t bytes) {
    struct kosdec_sfd_present *p = kosdec_sfd_present_init(storage, bytes, 2);
    assert(p);
    uint8_t image[KOSDEC_SFD_MPEG_FRAME_BYTES];
    memset(image, 1, Y_BYTES);
    memset(image + Y_BYTES, 2, CHROMA_BYTES);
    memset(image + Y_BYTES + CHROMA_BYTES, 3, CHROMA_BYTES);
    struct kosdec_sfd_mpeg_frame input = {
        .y = image, .cb = image + Y_BYTES, .cr = image + Y_BYTES + CHROMA_BYTES,
        .index = 5, .timing = {.pts = 0, .dts = PTS_WRAP - 8, .has_pts = true, .has_dts = true}
    };

    assert(kosdec_sfd_present_stage(p, &input) == KOSDEC_SFD_PRESENT_OK);
    ++input.index;
    input.timing.has_pts = false;
    assert(kosdec_sfd_present_stage(p, &input) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_queued(p) == 2);
    assert(kosdec_sfd_present_stage(p, &input) == KOSDEC_SFD_PRESENT_FULL);
    memset(image, 0, sizeof(image));

    struct kosdec_sfd_mpeg_frame output = {.index = 99};
    uint64_t frames = 99;
    uint32_t hz = 99;
    assert(!kosdec_sfd_present_get_time(p, &frames, &hz) && frames == 99 && hz == 99);
    assert(!kosdec_sfd_present_bind_audio(p, PTS_WRAP, 44100));
    assert(!kosdec_sfd_present_bind_audio(p, 9, 0));
    assert(kosdec_sfd_present_bind_audio(p, PTS_WRAP - 3001, 44100));
    assert(!kosdec_sfd_present_bind_audio(p, 0, 44100));
    assert(kosdec_sfd_present_pull(p, &output) == KOSDEC_SFD_PRESENT_NO_CLOCK && output.index == 99);
    assert(kosdec_sfd_present_observe(p, true, 1470));
    assert(kosdec_sfd_present_get_time(p, &frames, &hz) && frames == 1470 && hz == 44100);
    assert(kosdec_sfd_present_pull(p, &output) == KOSDEC_SFD_PRESENT_EARLY && output.index == 99);
    assert(!kosdec_sfd_present_observe(p, false, 9999));
    assert(!kosdec_sfd_present_get_time(p, &frames, &hz) && frames == 1470 && hz == 44100);
    assert(kosdec_sfd_present_pull(p, &output) == KOSDEC_SFD_PRESENT_NO_CLOCK);
    assert(!kosdec_sfd_present_observe(p, true, 1469));

    kosdec_sfd_present_pause(p, true);
    assert(!kosdec_sfd_present_observe(p, true, 1471));
    assert(kosdec_sfd_present_get_time(p, &frames, &hz) && frames == 1470);
    assert(kosdec_sfd_present_pull(p, &output) == KOSDEC_SFD_PRESENT_PAUSED);
    kosdec_sfd_present_pause(p, false);
    assert(kosdec_sfd_present_pull(p, &output) == KOSDEC_SFD_PRESENT_NO_CLOCK);
    assert(kosdec_sfd_present_observe(p, true, 1471));
    assert(kosdec_sfd_present_pull(p, &output) == KOSDEC_SFD_PRESENT_FRAME);
    assert(output.index == 5 && output.timing.has_pts && !output.timing.pts);
    assert(output.timing.has_dts && output.timing.dts == PTS_WRAP - 8);
    assert(output.y[0] == 1 && output.y[Y_BYTES - 1] == 1);
    assert(output.cb[0] == 2 && output.cb[CHROMA_BYTES - 1] == 2);
    assert(output.cr[0] == 3 && output.cr[CHROMA_BYTES - 1] == 3);
    assert(kosdec_sfd_present_pull(p, &output) == KOSDEC_SFD_PRESENT_BUSY);
    assert(kosdec_sfd_present_stage(p, &input) == KOSDEC_SFD_PRESENT_FULL);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_INVALID);

    ++input.index;
    input.timing.has_pts = true;
    input.timing.pts = PTS_WRAP - 3002; /* Earlier than the audio anchor. */
    assert(kosdec_sfd_present_stage(p, &input) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_pull(p, &output) == KOSDEC_SFD_PRESENT_UNTIMED);
    assert(output.index == 6 && !output.timing.has_pts && output.y[0] == 1);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_pull(p, &output) == KOSDEC_SFD_PRESENT_FRAME);
    assert(output.index == 7 && output.y[0] == 0);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_pull(p, &output) == KOSDEC_SFD_PRESENT_EMPTY);
}

static void check_long_deadline(void *storage, size_t bytes) {
    struct kosdec_sfd_present *p = kosdec_sfd_present_init(storage, bytes, 2);
    assert(p && kosdec_sfd_present_bind_audio(p, 0, UINT32_MAX));
    uint8_t pixels[KOSDEC_SFD_MPEG_FRAME_BYTES] = {0};
    struct kosdec_sfd_mpeg_frame frame = {
        .y = pixels, .cb = pixels + Y_BYTES, .cr = pixels + Y_BYTES + CHROMA_BYTES,
        .timing = {.has_pts = true, .pts = PTS_WRAP / 2 - 1}
    };
    assert(kosdec_sfd_present_stage(p, &frame) == KOSDEC_SFD_PRESENT_OK);
    frame.timing.pts = PTS_WRAP / 2;
    assert(kosdec_sfd_present_stage(p, &frame) == KOSDEC_SFD_PRESENT_OK);
    /* ceil(((2^32-1)^2) / 90000), computed independently. */
    const uint64_t deadline = UINT64_C(204963822945774);
    assert(kosdec_sfd_present_observe(p, true, deadline - 1));
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_EARLY);
    assert(kosdec_sfd_present_observe(p, true, deadline));
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_FRAME);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_UNTIMED);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);
}

static void check_immediate(void *storage, size_t bytes) {
    struct kosdec_sfd_present *p = kosdec_sfd_present_init(storage, bytes, 2);
    uint8_t pixels[KOSDEC_SFD_MPEG_FRAME_BYTES] = {0};
    struct kosdec_sfd_mpeg_frame frame = {
        .y = pixels, .cb = pixels + Y_BYTES, .cr = pixels + Y_BYTES + CHROMA_BYTES,
        .index = 18, .timing = {.has_pts = true, .pts = PTS_WRAP / 2}
    };
    assert(p && kosdec_sfd_present_stage(p, &frame) == KOSDEC_SFD_PRESENT_OK);
    frame.index = 19;
    frame.timing.has_pts = false;
    assert(kosdec_sfd_present_stage(p, &frame) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_NO_CLOCK);
    assert(kosdec_sfd_present_set_immediate(p));
    assert(!kosdec_sfd_present_bind_audio(p, 0, 44100));
    assert(!kosdec_sfd_present_bind_vsync(p, 0, KOSDEC_SFD_VSYNC_PAL, 0));
    assert(!kosdec_sfd_present_observe(p, true, 1000));
    assert(!kosdec_sfd_present_observe_vsync(p, true, 1000));

    uint64_t count;
    uint32_t scale;
    assert(kosdec_sfd_present_get_time(p, &count, &scale) && count == 0 && scale == 1);
    kosdec_sfd_present_pause(p, true);
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_PAUSED);
    assert(kosdec_sfd_present_get_time(p, &count, &scale) && count == 0 && scale == 1);
    kosdec_sfd_present_pause(p, false);
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_FRAME);
    assert(frame.index == 18 && frame.timing.pts == PTS_WRAP / 2);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_UNTIMED);
    assert(frame.index == 19 && !frame.timing.has_pts);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);
}

static void check_vsync(void *storage, size_t bytes) {
    static const struct {
        enum kosdec_sfd_vsync_cadence cadence;
        uint32_t frequency_num, frequency_den, first_deadline;
    } cases[] = {
        {KOSDEC_SFD_VSYNC_NTSC, 60000, 1001, 2},
        {KOSDEC_SFD_VSYNC_PAL, 50, 1, 2},
        {KOSDEC_SFD_VSYNC_VGA, 60, 1, 3}
    };

    uint8_t pixels[KOSDEC_SFD_MPEG_FRAME_BYTES] = {0};
    const struct kosdec_sfd_mpeg_frame input = {
        .y = pixels, .cb = pixels + Y_BYTES, .cr = pixels + Y_BYTES + CHROMA_BYTES,
        .index = 23, .timing = {.has_pts = true, .pts = 0}
    };
    for(size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        struct kosdec_sfd_present *p = kosdec_sfd_present_init(storage, bytes, 2);
        assert(p && kosdec_sfd_present_stage(p, &input) == KOSDEC_SFD_PRESENT_OK);
        assert(!kosdec_sfd_present_bind_vsync(p, 0, (enum kosdec_sfd_vsync_cadence)-1, 0));
        assert(!kosdec_sfd_present_bind_vsync(p, PTS_WRAP, cases[i].cadence, 0));
        assert(kosdec_sfd_present_bind_vsync(p, PTS_WRAP - 3001, cases[i].cadence, UINT32_MAX));
        assert(!kosdec_sfd_present_observe(p, true, 654321));
        assert(!kosdec_sfd_present_set_immediate(p));

        struct kosdec_sfd_mpeg_frame out = {.index = 91};
        uint64_t count;
        uint32_t scale;
        assert(kosdec_sfd_present_get_time(p, &count, &scale) && count == 0 &&
               scale == cases[i].frequency_num);
        assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_EARLY && out.index == 91);
        assert(kosdec_sfd_present_observe_vsync(p, true, 0)); /* natural wrap */
        assert(kosdec_sfd_present_observe_vsync(p, true, 0)); /* duplicate observation */
        assert(kosdec_sfd_present_get_time(p, &count, &scale) && count == cases[i].frequency_den);
        assert(!kosdec_sfd_present_observe_vsync(p, true, UINT32_MAX));
        assert(!kosdec_sfd_present_get_time(p, &count, &scale) && count == cases[i].frequency_den);
        assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_NO_CLOCK);

        kosdec_sfd_present_pause(p, true);
        assert(!kosdec_sfd_present_observe_vsync(p, true, 20));
        assert(kosdec_sfd_present_get_time(p, &count, &scale) && count == cases[i].frequency_den);
        assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_PAUSED);
        kosdec_sfd_present_pause(p, false);
        assert(!kosdec_sfd_present_observe_vsync(p, false, 21));
        assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_NO_CLOCK);
        assert(!kosdec_sfd_present_observe_vsync(p, true, UINT32_C(0x80000000)));
        assert(kosdec_sfd_present_observe_vsync(p, true, 22));
        assert(kosdec_sfd_present_get_time(p, &count, &scale) && count == cases[i].frequency_den);
        assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_EARLY);
        for(uint32_t elapsed = 2; elapsed < cases[i].first_deadline; ++elapsed) {
            assert(kosdec_sfd_present_observe_vsync(p, true, 21 + elapsed));
            assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_EARLY);
        }
        assert(kosdec_sfd_present_observe_vsync(p, true, 21 + cases[i].first_deadline));
        assert(kosdec_sfd_present_get_time(p, &count, &scale) &&
               count == cases[i].frequency_den * cases[i].first_deadline &&
               scale == cases[i].frequency_num);
        assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_FRAME);
        assert(out.index == 23 && out.timing.has_pts && out.timing.pts == 0);
        assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);
    }
}

static void check_audio_tail(void *storage, size_t bytes) {
    struct kosdec_sfd_present *p = kosdec_sfd_present_init(storage, bytes, 2);
    uint8_t pixels[KOSDEC_SFD_MPEG_FRAME_BYTES] = {0};
    struct kosdec_sfd_mpeg_frame frame = {
        .y = pixels, .cb = pixels + Y_BYTES, .cr = pixels + Y_BYTES + CHROMA_BYTES,
        .timing = {.has_pts = true, .pts = 5042}
    };
    assert(p && kosdec_sfd_present_stage(p, &frame) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_bind_audio(p, 0, 44100));
    assert(!kosdec_sfd_present_end_audio(p, 1000, KOSDEC_SFD_VSYNC_NTSC, UINT32_MAX));
    assert(kosdec_sfd_present_observe(p, true, 1000));
    assert(!kosdec_sfd_present_end_audio(p, 1001, KOSDEC_SFD_VSYNC_NTSC, UINT32_MAX));
    assert(kosdec_sfd_present_end_audio(p, 1000, KOSDEC_SFD_VSYNC_NTSC, UINT32_MAX));
    assert(!kosdec_sfd_present_observe(p, true, 2471));
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_EARLY);
    assert(kosdec_sfd_present_observe_vsync(p, true, 0));
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_EARLY);
    kosdec_sfd_present_pause(p, true);
    assert(!kosdec_sfd_present_observe_vsync(p, true, 7));
    kosdec_sfd_present_pause(p, false);
    assert(!kosdec_sfd_present_observe_vsync(p, false, 8));
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_NO_CLOCK);
    assert(kosdec_sfd_present_observe_vsync(p, true, 8));
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_EARLY);
    /* Two credited NTSC fields yield floor(2 * 735.735) = 1471. */
    bool updated;
    assert(kosdec_sfd_present_vsync_pass(&p, 1, true, 9, NULL, &updated) && updated);
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_FRAME);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);
    uint64_t source;
    uint32_t hz;
    assert(kosdec_sfd_present_get_time(p, &source, &hz) && source == 1000 && hz == 44100);
}

static void check_time(struct kosdec_sfd_present *p, uint64_t count, uint32_t scale) {
    uint64_t actual;
    uint32_t rate;
    assert(kosdec_sfd_present_get_time(p, &actual, &rate));
    assert(actual == count && rate == scale);
}

static void check_live_sync(void *storage, size_t bytes) {
    struct kosdec_sfd_present *p = kosdec_sfd_present_init(storage, bytes, 2);
    struct kosdec_sfd_sync_clock clock = {
        .first_pts = PTS_WRAP - 3000, .audio_hz = 44100,
        .audio_valid = true, .source_frames = 1469,
        .cadence = KOSDEC_SFD_VSYNC_PAL, .field_counter = UINT32_MAX,
        .elapsed_fields = 1, .field_valid = true
    };
    static const uint8_t image[KOSDEC_SFD_MPEG_FRAME_BYTES] = {7};
    struct kosdec_sfd_mpeg_frame frame = {
        .y = image, .cb = image + Y_BYTES, .cr = image + Y_BYTES + CHROMA_BYTES,
        .index = 5, .timing = {.has_pts = true, .pts = 0}
    }, out;
    assert(p && kosdec_sfd_present_set_sync_mode(p, KOSDEC_SFD_SYNC_AUDIO, &clock));
    assert(kosdec_sfd_present_stage(p, &frame) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_EARLY);

    assert(kosdec_sfd_present_set_sync_mode(p, KOSDEC_SFD_SYNC_VSYNC, &clock));
    check_time(p, 1, 50);
    assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_EARLY);
    assert(kosdec_sfd_present_observe_vsync(p, true, 0));
    check_time(p, 2, 50);
    assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_FRAME && out.index == 5);
    assert(kosdec_sfd_present_set_sync_mode(p, KOSDEC_SFD_SYNC_IMMEDIATE, NULL));
    check_time(p, 0, 1);
    assert(out.y[0] == 7 && out.timing.has_pts && !out.timing.pts);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);

    ++frame.index;
    frame.timing.pts = 6000;
    assert(kosdec_sfd_present_stage(p, &frame) == KOSDEC_SFD_PRESENT_OK);
    clock.audio_valid = false;
    assert(!kosdec_sfd_present_set_sync_mode(p, KOSDEC_SFD_SYNC_AUDIO, &clock));
    check_time(p, 0, 1);
    clock.audio_valid = true;
    clock.source_frames = 4409;
    assert(kosdec_sfd_present_set_sync_mode(p, KOSDEC_SFD_SYNC_AUDIO, &clock));
    assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_EARLY);
    kosdec_sfd_present_pause(p, true);
    assert(!kosdec_sfd_present_set_sync_mode(p, KOSDEC_SFD_SYNC_IMMEDIATE, NULL));
    check_time(p, 4409, 44100);
    kosdec_sfd_present_pause(p, false);
    assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_NO_CLOCK);
    clock.audio_hz = 0;
    clock.cadence = KOSDEC_SFD_VSYNC_NTSC;
    clock.elapsed_fields = UINT64_MAX;
    assert(!kosdec_sfd_present_set_sync_mode(p, KOSDEC_SFD_SYNC_AUDIO, &clock));
    clock.elapsed_fields = 6;
    assert(kosdec_sfd_present_set_sync_mode(p, KOSDEC_SFD_SYNC_AUDIO, &clock));
    check_time(p, 6006, 60000);
    assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_FRAME && out.index == 6);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);
    puts("SFD LIVE CLOCK PASS wrap, queued deadlines, hold, deferred audio and no-audio fallback");
}

static void check_decode_cutoff(void *storage, size_t bytes) {
    struct kosdec_sfd_present *p = kosdec_sfd_present_init(storage, bytes, 2);
    uint64_t cutoff = 1234;
    assert(!sfd_present_decode_cutoff(p, 0, &cutoff) && cutoff == 1234);
    struct kosdec_sfd_sync_clock clock = {.cadence = KOSDEC_SFD_VSYNC_NTSC,
        .first_pts = PTS_WRAP - 1501, .elapsed_fields = 1, .field_valid = true};
    assert(kosdec_sfd_present_set_sync_mode(p, KOSDEC_SFD_SYNC_VSYNC, &clock));
    assert(sfd_present_decode_cutoff(p, 0, &cutoff) && cutoff == 1);
    clock.cadence = KOSDEC_SFD_VSYNC_PAL;
    assert(kosdec_sfd_present_set_sync_mode(p, KOSDEC_SFD_SYNC_VSYNC, &clock));
    assert(sfd_present_decode_cutoff(p, 1, &cutoff) && cutoff == 300);
    assert(!kosdec_sfd_present_observe_vsync(p, false, 1));
    assert(!sfd_present_decode_cutoff(p, 0, &cutoff) && cutoff == 300);

    clock = (struct kosdec_sfd_sync_clock){.first_pts = 100, .audio_hz = 44100,
        .source_frames = 1, .audio_valid = true};
    assert(kosdec_sfd_present_set_sync_mode(p, KOSDEC_SFD_SYNC_AUDIO, &clock));
    assert(sfd_present_decode_cutoff(p, 0, &cutoff) && cutoff == 103);
    assert(kosdec_sfd_present_end_audio(p, 1, KOSDEC_SFD_VSYNC_NTSC, UINT32_MAX));
    assert(kosdec_sfd_present_observe_vsync(p, true, 0));
    assert(sfd_present_decode_cutoff(p, 0, &cutoff) && cutoff == 1604);
    kosdec_sfd_present_pause(p, true);
    assert(!sfd_present_decode_cutoff(p, 0, &cutoff) && cutoff == 1604);
    kosdec_sfd_present_pause(p, false);
    assert(kosdec_sfd_present_set_sync_mode(p, KOSDEC_SFD_SYNC_IMMEDIATE, NULL));
    assert(!sfd_present_decode_cutoff(p, 0, &cutoff) && cutoff == 1604);
    puts("SFD DECODE CUTOFF PASS rational audio, tail, NTSC and PAL with PTS wrap");
}

static void check_vsync_pass(void *storage, size_t bytes) {
    enum { FIELD, HOLE, AUDIO, TAIL, IMMEDIATE, SLOTS };
    void *audio_mem = malloc(bytes), *tail_mem = malloc(bytes), *immediate_mem = malloc(bytes);
    void *other_mem = malloc(bytes);
    assert(audio_mem && tail_mem && immediate_mem && other_mem);
    struct kosdec_sfd_present *titles[SLOTS] = {
        [FIELD] = kosdec_sfd_present_init(storage, bytes, 2),
        [AUDIO] = kosdec_sfd_present_init(audio_mem, bytes, 2),
        [TAIL] = kosdec_sfd_present_init(tail_mem, bytes, 2),
        [IMMEDIATE] = kosdec_sfd_present_init(immediate_mem, bytes, 2)
    };
    struct kosdec_sfd_present *other = kosdec_sfd_present_init(other_mem, bytes, 2);
    assert(other && kosdec_sfd_present_bind_vsync(other, 0, KOSDEC_SFD_VSYNC_PAL, 200));
    assert(kosdec_sfd_present_bind_vsync(titles[FIELD], 0, KOSDEC_SFD_VSYNC_NTSC, UINT32_MAX));
    assert(kosdec_sfd_present_bind_audio(titles[AUDIO], 0, 32000));
    assert(kosdec_sfd_present_bind_audio(titles[TAIL], 0, 44100));
    assert(kosdec_sfd_present_observe(titles[TAIL], true, 1000));
    assert(kosdec_sfd_present_end_audio(titles[TAIL], 1000, KOSDEC_SFD_VSYNC_NTSC, UINT32_MAX));
    assert(kosdec_sfd_present_set_immediate(titles[IMMEDIATE]));

    bool updated[SLOTS] = {true, true};
    struct kosdec_sfd_vsync_audio_sample samples[SLOTS] = {
        [AUDIO] = {.source_frames = 320, .qualified = true},
        [TAIL] = {.source_frames = 99000, .qualified = true}
    };
    struct kosdec_sfd_present *duplicate[] = {titles[FIELD], titles[FIELD]};
    assert(!kosdec_sfd_present_vsync_pass(duplicate, 2, true, 0, NULL, updated));
    assert(!kosdec_sfd_present_vsync_pass(titles, SLOTS, true, 0, samples, NULL));
    assert(!kosdec_sfd_present_vsync_pass(titles, KOSDEC_SFD_PRESENT_UPLOAD_SLOTS + 1,
        true, 0, NULL, updated));
    assert(updated[FIELD] && updated[HOLE]);
    assert(kosdec_sfd_present_vsync_pass(NULL, 0, true, 0, NULL, NULL));
    check_time(titles[FIELD], 0, 60000);

    assert(kosdec_sfd_present_vsync_pass(titles, SLOTS, true, 0, samples, updated));
    assert(updated[FIELD] && !updated[HOLE] && updated[AUDIO] && updated[TAIL] && !updated[IMMEDIATE]);
    check_time(titles[FIELD], 1001, 60000);
    check_time(titles[AUDIO], 320, 32000);
    check_time(titles[TAIL], 1000, 44100);
    check_time(titles[IMMEDIATE], 0, 1);
    check_time(other, 0, 50);
    assert(kosdec_sfd_present_vsync_pass(&other, 1, true, 202, NULL, updated));
    assert(updated[0]);
    check_time(other, 2, 50);
    check_time(titles[FIELD], 1001, 60000);

    samples[AUDIO].source_frames = 640;
    assert(kosdec_sfd_present_vsync_pass(titles, SLOTS, false, 1, samples, updated));
    assert(!updated[FIELD] && !updated[AUDIO] && !updated[TAIL]);
    check_time(titles[AUDIO], 320, 32000);
    uint64_t count = 77;
    uint32_t scale = 77;
    assert(!kosdec_sfd_present_get_time(titles[FIELD], &count, &scale) && count == 77 && scale == 77);

    kosdec_sfd_present_pause(titles[FIELD], true);
    assert(kosdec_sfd_present_vsync_pass(titles, SLOTS, true, 2, samples, updated));
    assert(!updated[FIELD] && updated[AUDIO] && updated[TAIL]);
    check_time(titles[FIELD], 1001, 60000);
    check_time(titles[AUDIO], 640, 32000);
    kosdec_sfd_present_pause(titles[FIELD], false);
    samples[AUDIO].qualified = false;
    assert(kosdec_sfd_present_vsync_pass(titles, SLOTS, true, 3, samples, updated));
    assert(updated[FIELD] && !updated[AUDIO]);
    check_time(titles[FIELD], 1001, 60000);
    assert(!kosdec_sfd_present_get_time(titles[AUDIO], &count, &scale));
    assert(kosdec_sfd_present_vsync_pass(titles, SLOTS, true, 4, NULL, updated));
    assert(updated[FIELD] && !updated[AUDIO]);
    check_time(titles[FIELD], 2002, 60000);
    check_time(titles[TAIL], 1000, 44100);

    free(other_mem);
    free(immediate_mem);
    free(tail_mem);
    free(audio_mem);
    puts("SFD VSYNC PASS sparse titles, field wrap, source samples, hold and independent field domains");
}

static void check_display_mode(void *storage, size_t bytes) {
    struct kosdec_sfd_present *p = kosdec_sfd_present_init(storage, bytes, 2);
    static uint8_t pixels[KOSDEC_SFD_MPEG_FRAME_BYTES];
    const struct kosdec_sfd_mpeg_frame image = {
        .y = pixels, .cb = pixels + Y_BYTES, .cr = pixels + Y_BYTES + CHROMA_BYTES
    };
    struct kosdec_sfd_display_mode mode = {
        .cadence = KOSDEC_SFD_VSYNC_NTSC, .format = KOSDEC_SFD_SCANOUT_RGB565,
        .width = 640, .height = 480, .update_count = 2, .latency = 2, .interlaced = true
    };
    struct kosdec_sfd_display_mode current = {.width = 9};
    struct kosdec_sfd_mpeg_frame frame = {.index = 9};
    uint64_t time;
    uint32_t scale;

    assert(!kosdec_sfd_present_get_display_mode(p, &current) && current.width == 9);
    assert(kosdec_sfd_present_set_display_mode(p, &mode));
    assert(kosdec_sfd_present_bind_audio(p, 0, 44100));
    assert(kosdec_sfd_present_observe(p, true, 123));
    assert(kosdec_sfd_present_stage(p, &image) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_stage(p, &image) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_NO_CLOCK && frame.index == 9);

    const struct kosdec_sfd_vsync_audio_sample audio = {.qualified = true, .source_frames = 124};
    bool updated;
    assert(kosdec_sfd_present_vsync_pass(&p, 1, true, UINT32_MAX - 1, &audio, &updated) && updated);
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_UNTIMED);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_observe_display_field(p, true, UINT32_MAX - 1));
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_EARLY);
    assert(kosdec_sfd_present_observe_display_field(p, true, 1));
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_EARLY);
    assert(!kosdec_sfd_present_observe_display_field(p, false, 2));
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_NO_CLOCK);
    assert(!kosdec_sfd_present_observe_display_field(p, true, 0));
    assert(kosdec_sfd_present_observe_display_field(p, true, 2));
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_UNTIMED);

    mode.cadence = KOSDEC_SFD_VSYNC_VGA;
    assert(!kosdec_sfd_present_set_display_mode(p, &mode));
    assert(kosdec_sfd_present_get_display_mode(p, &current) &&
           current.cadence == KOSDEC_SFD_VSYNC_NTSC && current.interlaced && current.update_count == 2);
    mode.cadence = KOSDEC_SFD_VSYNC_PAL;
    mode.interlaced = false;
    mode.update_count = 1;
    mode.format = KOSDEC_SFD_SCANOUT_RGB0888;
    assert(kosdec_sfd_present_set_display_mode(p, &mode));
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_BUSY);
    assert(kosdec_sfd_present_get_time(p, &time, &scale) && time == 124 && scale == 44100);
    assert(kosdec_sfd_present_get_display_mode(p, &current) &&
           current.format == KOSDEC_SFD_SCANOUT_RGB0888 && current.cadence == KOSDEC_SFD_VSYNC_PAL);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);

    assert(kosdec_sfd_present_stage(p, &image) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_stage(p, &image) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_NO_CLOCK);
    assert(kosdec_sfd_present_observe_display_field(p, true, 0));
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_UNTIMED);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_EARLY);
    assert(kosdec_sfd_present_observe_display_field(p, true, 1));
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_UNTIMED);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);
    puts("SFD DISPLAY FIELDS PASS scanout epoch interlace wrap live loan audio clock");
}

static void check_held_step(void *storage, size_t bytes) {
    struct kosdec_sfd_present *p = kosdec_sfd_present_init(storage, bytes, 2);
    static uint8_t pixels[KOSDEC_SFD_MPEG_FRAME_BYTES];
    const uint64_t origin = PTS_WRAP - 3003;
    struct kosdec_sfd_mpeg_frame frame = {
        .y = pixels, .cb = pixels + Y_BYTES, .cr = pixels + Y_BYTES + CHROMA_BYTES,
        .timing = {.pts = origin, .has_pts = true}
    }, out = {.index = SIZE_MAX};
    assert(p && kosdec_sfd_present_bind_vsync(p, origin, KOSDEC_SFD_VSYNC_NTSC, UINT32_MAX - 1));
    assert(kosdec_sfd_present_step(p, 2, &out) == KOSDEC_SFD_PRESENT_INVALID);
    assert(kosdec_sfd_present_stage(p, &frame) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_FRAME && out.index == 0);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);

    kosdec_sfd_present_pause(p, true);
    assert(kosdec_sfd_present_step(p, 2, &out) == KOSDEC_SFD_PRESENT_EMPTY && out.index == 0);
    frame.index = 1;
    frame.timing.pts = 0;
    pixels[0] = 50;
    assert(kosdec_sfd_present_stage(p, &frame) == KOSDEC_SFD_PRESENT_OK);
    frame.index = 2;
    frame.timing.pts = 3003;
    pixels[0] = 100;
    assert(kosdec_sfd_present_stage(p, &frame) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_step(p, 1, &out) == KOSDEC_SFD_PRESENT_EARLY && out.index == 0);
    check_time(p, 0, 60000);

    assert(kosdec_sfd_present_step(p, 2, &out) == KOSDEC_SFD_PRESENT_FRAME && out.index == 1);
    assert(out.y[0] == 50 && out.timing.pts == 0);
    check_time(p, 2002, 60000);
    assert(kosdec_sfd_present_step(p, 2, &out) == KOSDEC_SFD_PRESENT_BUSY && out.index == 1);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);
    kosdec_sfd_present_pause(p, true);
    assert(!kosdec_sfd_present_observe_vsync(p, true, 99));
    assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_PAUSED && out.index == 1);
    check_time(p, 2002, 60000);

    kosdec_sfd_present_pause(p, false);
    assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_NO_CLOCK);
    assert(kosdec_sfd_present_observe_vsync(p, true, 100));
    check_time(p, 2002, 60000);
    assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_EARLY);
    assert(kosdec_sfd_present_observe_vsync(p, true, 102));
    check_time(p, 4004, 60000);
    assert(kosdec_sfd_present_pull(p, &out) == KOSDEC_SFD_PRESENT_FRAME && out.index == 2);
    assert(out.y[0] == 100);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);

    frame.timing.has_pts = false;
    assert(kosdec_sfd_present_stage(p, &frame) == KOSDEC_SFD_PRESENT_OK);
    kosdec_sfd_present_pause(p, true);
    assert(kosdec_sfd_present_step(p, 2, &out) == KOSDEC_SFD_PRESENT_NO_CLOCK);
    check_time(p, 4004, 60000);
    puts("SFD HELD STEP PASS wrapped PTS and field baseline, retry, one loan and resume");
}

static void check_drop_count(void *storage, size_t size) {
    struct kosdec_sfd_present *p = kosdec_sfd_present_init(storage, size, 2);
    struct kosdec_sfd_display_mode mode = {
        .cadence = KOSDEC_SFD_VSYNC_NTSC, .format = KOSDEC_SFD_SCANOUT_RGB565,
        .width = 640, .height = 480, .update_count = 1, .latency = 2, .interlaced = true
    };
    uint64_t count = 99;
    assert(p && !kosdec_sfd_present_get_starvation_count(p, &count) && count == 99);
    assert(kosdec_sfd_present_set_display_mode(p, &mode));
    assert(kosdec_sfd_present_bind_audio(p, 0, 44100));
    assert(kosdec_sfd_present_observe_display_field(p, true, UINT32_MAX));
    assert(!kosdec_sfd_present_note_display_opportunity(p));
    assert(kosdec_sfd_present_observe(p, true, 0));
    assert(kosdec_sfd_present_note_display_opportunity(p));
    assert(!kosdec_sfd_present_note_display_opportunity(p));
    assert(kosdec_sfd_present_observe_display_field(p, true, 0));
    assert(!kosdec_sfd_present_note_display_opportunity(p));
    assert(!kosdec_sfd_present_observe_display_field(p, false, 1));
    assert(!kosdec_sfd_present_note_display_opportunity(p));
    assert(kosdec_sfd_present_observe_display_field(p, true, 1));
    assert(kosdec_sfd_present_note_display_opportunity(p));
    assert(kosdec_sfd_present_get_starvation_count(p, &count) && count == 2);

    uint8_t pixels[KOSDEC_SFD_MPEG_FRAME_BYTES] = {0};
    struct kosdec_sfd_mpeg_frame frame = {
        .y = pixels, .cb = pixels + Y_BYTES, .cr = pixels + Y_BYTES + CHROMA_BYTES,
        .timing = {.has_pts = true, .pts = 3000}
    };
    assert(kosdec_sfd_present_stage(p, &frame) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_observe_display_field(p, true, 3));
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_EARLY);
    assert(!kosdec_sfd_present_note_display_opportunity(p));
    assert(kosdec_sfd_present_observe(p, true, 1470));
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_FRAME);
    assert(!kosdec_sfd_present_note_display_opportunity(p));
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);
    assert(!kosdec_sfd_present_note_display_opportunity(p));
    assert(kosdec_sfd_present_observe_display_field(p, true, 5));
    assert(kosdec_sfd_present_note_display_opportunity(p));
    kosdec_sfd_present_pause(p, true);
    assert(kosdec_sfd_present_observe_display_field(p, true, 7));
    assert(!kosdec_sfd_present_note_display_opportunity(p));
    assert(kosdec_sfd_present_get_starvation_count(p, &count) && count == 3);
    mode.interlaced = false;
    assert(kosdec_sfd_present_set_display_mode(p, &mode));
    assert(!kosdec_sfd_present_get_starvation_count(p, &count) && count == 3);
    puts("SFD STARVATION COUNT PASS qualified field pair, wrap, queue, pause and scanout");
}

int main(void) {
    size_t bytes = kosdec_sfd_present_workspace_size(2);
    void *storage = malloc(bytes);
    assert(storage && bytes);
    assert(!kosdec_sfd_present_workspace_size(0));
    assert(!kosdec_sfd_present_workspace_size(SIZE_MAX));
    assert(!kosdec_sfd_present_init(storage, bytes - 1, 2));
    assert(!kosdec_sfd_present_init((uint8_t *)storage + 1, bytes, 2));
    exercise(storage, bytes);
    check_long_deadline(storage, bytes);
    check_immediate(storage, bytes);
    check_vsync(storage, bytes);
    check_audio_tail(storage, bytes);
    check_vsync_pass(storage, bytes);
    check_live_sync(storage, bytes);
    check_decode_cutoff(storage, bytes);
    check_display_mode(storage, bytes);
    check_held_step(storage, bytes);
    check_drop_count(storage, bytes);
    free(storage);
    puts("SFD PRESENT PASS audio immediate NTSC PAL VGA wrap hold deadlines");
    return 0;
}
