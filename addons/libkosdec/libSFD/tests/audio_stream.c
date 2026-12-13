/* Mixed program with incremental C0 output and independently decoded PCM. */
#include <kosdec/sfd_audio_stream.h>
#include <kosdec/sfd_player.h>
#ifdef MEDIA_SFD_PLAYBACK_TEST
#include <kosdec/adx_joint.h>
#include <kosdec/sfd_playback.h>
#include <kosdec/sfd_disc_file.h>
#include <kosdec/sfd_system.h>
#include "system_mock.h"
#include "disc_mock.h"
#include "../src/present_internal.h"
#endif
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef MEDIA_SFD_AUDIO_STREAM_MOCK
#include "audio_stream_mock.h"
#else
#include <dc/sound/stream.h>
#include <kos.h>
KOS_INIT_FLAGS(INIT_DEFAULT);
#endif

enum { PICTURES = 6, FRAMES = 22051, RING = 8192, PCM_FRAMES = 9001 };
static const uint64_t due[PICTURES] = {1471, 2941, 4411, 5881, 0, 8821};

static void *storage(size_t bytes) {
    void *mem = malloc(bytes);
    assert(mem);
    return mem;
}

static uint8_t *read_file(const char *path, size_t *bytes) {
    FILE *file = fopen(path, "rb");
    assert(file && !fseek(file, 0, SEEK_END));
    long len = ftell(file);
    assert(len > 0 && len <= 1048576 && !fseek(file, 0, SEEK_SET));
    *bytes = (size_t)len;
    uint8_t *data = storage(*bytes);
    assert(fread(data, 1, *bytes, file) == *bytes && !fclose(file));
    return data;
}

static struct kosdec_sfd_audio_stream_status sample(struct kosdec_sfd_audio_stream *s) {
    struct kosdec_sfd_audio_stream_status status;
    assert(kosdec_sfd_audio_stream_get_status(s, &status));
    return status;
}

#ifdef MEDIA_SFD_PLAYBACK_TEST
struct playback_renderer {
    size_t pictures[PICTURES];
    bool submitted[PICTURES];
    size_t picture;
};

static enum kosdec_sfd_render_event upload_playback(void *context, size_t slot,
    const struct kosdec_sfd_mpeg_frame *frame) {
    struct playback_renderer *renderer = context;
    assert(slot < PICTURES && frame->index < PICTURES && !renderer->submitted[slot]);
    renderer->pictures[slot] = frame->index + 1;
    return KOSDEC_SFD_RENDER_OK;
}

static enum kosdec_sfd_render_event draw_playback(void *context, size_t slot,
    size_t index, bool timed, const struct kosdec_sfd_display *display,
    const struct kosdec_sfd_surface_point *points, size_t count) {
    assert(display->visible && points && count == 4);
    assert(points[0].image_x == 0.0f && points[3].image_x == 320.0f);
    struct playback_renderer *renderer = context;
    assert(slot < PICTURES && !renderer->submitted[slot] &&
           renderer->pictures[slot] == index + 1 && timed == (index != 4));
    renderer->submitted[slot] = true;
    renderer->picture = index;
    return KOSDEC_SFD_RENDER_OK;
}

static enum kosdec_sfd_render_event retire_playback(void *context, size_t slot) {
    struct playback_renderer *renderer = context;
    assert(slot < PICTURES && renderer->submitted[slot]);
    renderer->submitted[slot] = false;
    return KOSDEC_SFD_RENDER_OK;
}

static void expect_requests(struct kosdec_sfd_playback *play, int volume,
    unsigned channels, int left, int right) {
    struct kosdec_sfd_audio_output settings;
    assert(kosdec_sfd_playback_get_requested_output(play, &settings));
    assert(settings.tenths_db == volume && settings.channels == channels &&
           settings.pan[0] == left && settings.pan[1] == right);
}

static void expect_time(const struct kosdec_sfd_playback *play, uint64_t count,
    uint32_t scale) {
    uint64_t actual;
    uint32_t rate;
    assert(kosdec_sfd_playback_get_time(play, &actual, &rate));
    assert(actual == count && rate == scale);
}

static void expect_status(const struct kosdec_sfd_playback *play,
    enum kosdec_sfd_player_state expected) {
    enum kosdec_sfd_player_state state;
    assert(kosdec_sfd_playback_get_status(play, &state) && state == expected);
    assert(kosdec_sfd_playback_finished(play) == (expected == KOSDEC_SFD_PLAYER_PLAYEND));
}

static void playback_error(void *context, const struct kosdec_sfd_error *error) {
    unsigned *count = context;
    assert(!sfd_test_in_irq && error->operation == KOSDEC_SFD_ERROR_PLAYBACK &&
        error->result == EIO && error->slot == 0 && error->message[0]);
    ++*count;
}

static void restart_readback(struct kosdec_sfd_playback *play,
    struct kosdec_sfd_player *title, struct kosdec_sfd_audio *audio,
    struct kosdec_sfd_audio_stream *stream, struct kosdec_sfd_present *present,
    const uint8_t *movie, size_t len) {
    uint8_t coded[83];
    int16_t *pcm = storage(2 * PCM_FRAMES * sizeof(*pcm));
    assert(!kosdec_sfd_playback_restart(play, title, audio, stream, present, KOSDEC_SFD_VSYNC_VGA));
    assert(kosdec_sfd_audio_init(audio, kosdec_sfd_audio_workspace_size(), coded, sizeof(coded)) == audio);
    assert(kosdec_sfd_present_init(present, kosdec_sfd_present_workspace_size(PICTURES),
        PICTURES) == present);
    assert(kosdec_sfd_audio_stream_init(stream, kosdec_sfd_audio_stream_workspace_size(),
        audio, present, pcm, PCM_FRAMES, RING) == stream);
    assert(kosdec_sfd_player_start_memory(title, movie, len) == KOSDEC_SFD_PLAYER_OK);

    expect_requests(play, -333, 1, 15, 0);
    expect_status(play, KOSDEC_SFD_PLAYER_STOPPED);
    /* Old STOP is idempotent even after resources have been prepared again. */
    assert(!kosdec_sfd_playback_stop(play, 2000) && mock.stops == 2);
    assert(kosdec_sfd_playback_request_volume(play, -1100));
    assert(kosdec_sfd_playback_request_pan(play, 0, -7));
    assert(!kosdec_sfd_playback_request_pan(play, 1, 7));
    expect_requests(play, -999, 1, -7, 0);
    assert(kosdec_sfd_playback_restart(play, title, audio, stream, present, KOSDEC_SFD_VSYNC_VGA));
    expect_requests(play, -999, 1, -7, 0);
    expect_status(play, KOSDEC_SFD_PLAYER_PREPARING);
    struct kosdec_sfd_audio_info info;
    for(unsigned step = 0; kosdec_sfd_audio_get_info(audio, &info) != KOSDEC_ADX_DONE; ++step) {
        assert(step < 10000);
        assert(!kosdec_sfd_playback_service(play, true, step));
    }

    /* New format setup restores pan defaults while preserving volume. */
    expect_requests(play, -999, 1, 0, 0);
    assert(mock.opens == 1 && mock.stops == 2);
    expect_time(play, 0, 1);
    for(unsigned step = 0; !sample(stream).source_frames; ++step) {
        assert(step < 10000);
        assert(!kosdec_sfd_playback_service(play, true, step));
    }
    struct kosdec_sfd_audio_stream_status status = sample(stream);
    assert(status.clock_valid && mock.opens == 2);
    expect_time(play, status.source_frames, 44100);
    struct kosdec_sfd_mpeg_frame held;
    assert(kosdec_sfd_present_pull(present, &held) == KOSDEC_SFD_PRESENT_FRAME && held.index == 0);
    mock.stop_timeout = true;
    assert(kosdec_sfd_playback_stop(play, 2000) == ETIMEDOUT && mock.stops == 3);
    expect_status(play, KOSDEC_SFD_PLAYER_STOPPING);
    assert(!kosdec_sfd_playback_restart(play, title, audio, stream, present, KOSDEC_SFD_VSYNC_VGA));
    uint64_t strict = 77;
    uint32_t rate = 77;
    assert(!kosdec_sfd_present_get_time(present, &strict, &rate) && strict == 77 && rate == 77);
    expect_time(play, status.source_frames, 44100);
    assert(kosdec_sfd_playback_stop(play, 2000) == EAGAIN && mock.stops == 4);
    expect_status(play, KOSDEC_SFD_PLAYER_STOPPING);
    expect_time(play, status.source_frames, 44100);
    assert(kosdec_sfd_present_stage(present, &held) == KOSDEC_SFD_PRESENT_BUSY);
    assert(kosdec_sfd_present_release(present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_pull(present, &held) == KOSDEC_SFD_PRESENT_BUSY);
    assert(!kosdec_sfd_playback_stop(play, 2000) && mock.stops == 4);
    assert(!kosdec_sfd_present_queued(present));
    expect_requests(play, -999, 1, 0, 0);
    expect_time(play, 0, 1);
    expect_status(play, KOSDEC_SFD_PLAYER_STOPPED);

    assert(kosdec_sfd_audio_init(audio, kosdec_sfd_audio_workspace_size(), coded, sizeof(coded)) == audio);
    assert(kosdec_sfd_present_init(present, kosdec_sfd_present_workspace_size(PICTURES),
        PICTURES) == present);
    assert(kosdec_sfd_audio_stream_init(stream, kosdec_sfd_audio_stream_workspace_size(),
        audio, present, pcm, PCM_FRAMES, RING) == stream);
    assert(kosdec_sfd_player_start_memory(title, movie, len) == KOSDEC_SFD_PLAYER_OK);
    assert(kosdec_sfd_playback_restart(play, title, audio, stream, present, KOSDEC_SFD_VSYNC_VGA));
    unsigned step = 0;
    for(; mock.opens == 2; ++step) {
        assert(step < 10000);
        assert(!kosdec_sfd_playback_service(play, true, step));
    }
    expect_status(play, KOSDEC_SFD_PLAYER_PLAYING);
    struct kosdec_sfd_system system = {0};
    unsigned errors = 0;
    assert(!kosdec_sfd_system_init(&system));
    assert(!kosdec_sfd_system_set_error_handler(&system, playback_error, &errors));
    for(unsigned field = 0; field <= step; ++field)
        sfd_test_field();
    mock.next_poll_error = EIO;
    assert(kosdec_sfd_system_service_playback(&system, play) == EIO && errors == 1);
    unsigned polls = mock.polls;
    expect_status(play, KOSDEC_SFD_PLAYER_FAILED);
    assert(kosdec_sfd_system_service_playback(&system, play) == EIO && mock.polls == polls);
    assert(errors == 2);
    assert(!kosdec_sfd_system_finish(&system));
    assert(!kosdec_sfd_playback_stop(play, 2000) && mock.stops == 5);
    expect_status(play, KOSDEC_SFD_PLAYER_STOPPED);
    free(pcm);
    puts("SFD PLAYBACK STATUS PASS audio transport fault, explicit STOP timeout and restart");
    puts("SFD PLAYBACK TIME PASS restart, explicit STOP timeout and neutral checked STOP");
    puts("SFD PLAYBACK READBACK PASS held settings, no device read, header reset");
}

static void combined_title(struct kosdec_sfd_playback_parts *parts,
    size_t frames, const uint8_t *movie, size_t len, struct playback_renderer *renderer) {
    struct kosdec_sfd_player *title = parts->title.player;
    struct kosdec_sfd_present *present = parts->title.present;
    struct kosdec_sfd_audio *audio = parts->audio;
    struct kosdec_sfd_audio_stream *stream = parts->stream;
    struct kosdec_sfd_playback *play = parts->playback;
    expect_status(play, KOSDEC_SFD_PLAYER_PREPARING);
    expect_time(play, 0, 1);
    expect_requests(play, 0, 2, -15, 15);
    assert(kosdec_sfd_playback_request_pan(play, 1, 3));
    assert(!kosdec_sfd_playback_request_pan(play, 2, 0));
    expect_requests(play, 0, 2, -15, 3);
    assert(!kosdec_sfd_playback_restart(play, title, audio, stream, present, KOSDEC_SFD_VSYNC_VGA));
    /* The finite tail keeps its last image across draw passes. */
    bool redraw = renderer != NULL;
    if(redraw)
        assert(kosdec_sfd_present_enable_redraw(present));
    unsigned shown = 0, tail_step = 0;
    uint32_t baseline = UINT32_MAX - 2;
    mock.stop_timeout = true;
    bool set_live = false, pending_audio_stop = false, pending_picture = false;
    for(unsigned step = 0; !kosdec_sfd_playback_finished(play); ++step) {
        assert(step < 30000);
        bool qualified = tail_step != 1;
        uint32_t fields = tail_step / 128;
        assert(!kosdec_sfd_playback_service(play, qualified, baseline + fields));
        struct kosdec_sfd_audio_stream_status status = sample(stream);
        if(mock.stops == 1) {
            expect_status(play, KOSDEC_SFD_PLAYER_PLAYING);
            pending_audio_stop = true;
        }
        if(mock.stops == 2 && !kosdec_sfd_present_drained(present)) {
            expect_status(play, KOSDEC_SFD_PLAYER_PLAYING);
            pending_picture = true;
        }
        if(!set_live && status.clock_valid) {
            expect_requests(play, 0, 1, 0, 0);
            if(!redraw) {
                expect_time(play, status.source_frames, 44100);
                kosdec_sfd_present_pause(present, true);
                assert(!kosdec_sfd_present_observe(present, true, status.source_frames + 1));
                expect_time(play, status.source_frames, 44100);
                kosdec_sfd_present_pause(present, false);
                expect_time(play, status.source_frames, 44100);
                assert(kosdec_sfd_present_observe(present, true, status.source_frames));
            }
            assert(kosdec_sfd_playback_request_volume(play, -333));
            assert(kosdec_sfd_playback_request_pan(play, 0, 17));
            set_live = true;
        }
        if(set_live)
            expect_requests(play, -333, 1, 15, 0);
        bool new_picture;
        if(redraw) {
            enum kosdec_sfd_present_result uploaded;
            struct kosdec_sfd_draw_pass_result pass;
            assert(kosdec_sfd_present_service_pass(&present, 1, &uploaded, &present, 1, &pass));
            assert(uploaded == KOSDEC_SFD_PRESENT_OK || uploaded == KOSDEC_SFD_PRESENT_EMPTY);
            assert(pass.retire == KOSDEC_SFD_PRESENT_OK || pass.retire == KOSDEC_SFD_PRESENT_EMPTY);
            assert(pass.draw == KOSDEC_SFD_PRESENT_OK || pass.draw == KOSDEC_SFD_PRESENT_EMPTY ||
                   pass.draw == KOSDEC_SFD_PRESENT_EARLY || pass.draw == KOSDEC_SFD_PRESENT_NO_CLOCK);
            assert(pass.draw != KOSDEC_SFD_PRESENT_OK || renderer->picture <= shown);
            new_picture = pass.draw == KOSDEC_SFD_PRESENT_OK && renderer->picture == shown;
            assert(qualified || !new_picture);
        } else {
            struct kosdec_sfd_mpeg_frame picture;
            enum kosdec_sfd_present_result r = kosdec_sfd_present_pull(present, &picture);
            if(!qualified)
                assert(r == KOSDEC_SFD_PRESENT_EMPTY || r == KOSDEC_SFD_PRESENT_NO_CLOCK);
            new_picture = r == KOSDEC_SFD_PRESENT_FRAME || r == KOSDEC_SFD_PRESENT_UNTIMED;
            if(new_picture) {
                assert(picture.index == shown);
                assert(kosdec_sfd_present_release(present) == KOSDEC_SFD_PRESENT_OK);
            } else
                assert(r == KOSDEC_SFD_PRESENT_EMPTY || r == KOSDEC_SFD_PRESENT_EARLY ||
                       r == KOSDEC_SFD_PRESENT_NO_CLOCK);
        }
        if(new_picture) {
            assert(shown < PICTURES);
            assert(status.source_frames + (mock.stops ? fields * 735u : 0) >= due[shown]);
            if(frames == 5003 && due[shown] > frames) {
                assert(mock.stops == 2);
                assert(fields == (due[shown] - frames + 734) / 735);
            }
            ++shown;
        }
        if(mock.stops) {
            expect_time(play, frames, 44100);
            ++tail_step;
        }
    }

    uint64_t source;
    uint32_t hz;
    assert(shown == PICTURES && mock.seals == 1 && mock.stops == 2);
    assert(pending_audio_stop && (!redraw || pending_picture));
    expect_status(play, KOSDEC_SFD_PLAYER_PLAYEND);
    assert(kosdec_sfd_present_get_time(present, &source, &hz) && source == frames && hz == 44100);
    expect_time(play, frames, 44100);
    struct kosdec_adx_joint *owned_input = NULL;
    if(redraw) {
        struct kosdec_sfd_render_counts counts;
        assert(kosdec_sfd_present_get_render_counts(present, &counts));
        assert(counts.uploaded == PICTURES && counts.displayed == PICTURES);
        assert(kosdec_sfd_present_queued(present) == 1);
        size_t slot, picture;
        assert(sfd_present_pin_surface(present, &slot, &picture) == KOSDEC_SFD_PRESENT_OK);
        assert(slot < PICTURES && picture == PICTURES - 1);
        assert(kosdec_sfd_present_stop_render(present) == KOSDEC_SFD_PRESENT_BUSY);
        expect_status(play, KOSDEC_SFD_PLAYER_PLAYEND);
        assert(kosdec_sfd_playback_destroy(parts, 2000) == EAGAIN && mock.stops == 2);
        assert(parts->title.player == title && parts->title.present == present &&
               parts->audio == audio && parts->stream == stream && parts->playback == play);
        expect_status(play, KOSDEC_SFD_PLAYER_STOPPING);
        assert(!kosdec_sfd_playback_restart(play, title, audio, stream, present, KOSDEC_SFD_VSYNC_VGA));
        assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_RETRY);
        sfd_present_unpin_surface(present);
        assert(kosdec_sfd_playback_destroy(parts, 2000) == EAGAIN && mock.stops == 2);
        assert(kosdec_sfd_present_retire(present) == KOSDEC_SFD_PRESENT_OK);
        puts("SFD PLAYBACK DESTROY PASS live refresh, independent texture reader and checked retry");
    } else {
        assert(!kosdec_sfd_playback_stop(play, 2000) && mock.stops == 2);
        expect_status(play, KOSDEC_SFD_PLAYER_STOPPED);
        expect_time(play, 0, 1);
        expect_requests(play, -333, 1, 15, 0);
        restart_readback(play, title, audio, stream, present, movie, len);

        owned_input = kosdec_sfd_player_get_input_joint(title);
        assert(owned_input && kosdec_sfd_player_start_joint(title, owned_input) == KOSDEC_SFD_PLAYER_OK);
        struct kosdec_adx_chunk chunk;
        assert(kosdec_adx_joint_get(owned_input, KOSDEC_ADX_JOINT_FREE, 12, &chunk) == KOSDEC_ADX_JOINT_OK);
        assert(chunk.bytes == 12);
        struct kosdec_sfd_playback_parts stale = *parts;
        stale.audio = NULL;
        assert(kosdec_sfd_playback_destroy(&stale, 2000) == EINVAL);
        expect_status(play, KOSDEC_SFD_PLAYER_STOPPED);
        assert(kosdec_sfd_playback_destroy(parts, 2000) == EAGAIN);
        assert(parts->playback == play && parts->title.player == title);
        expect_status(play, KOSDEC_SFD_PLAYER_STOPPING);
        assert(kosdec_sfd_player_start_memory(title, movie, len) == KOSDEC_SFD_PLAYER_BUSY);
        assert(!kosdec_sfd_present_restart_render(present));
        assert(!kosdec_sfd_playback_restart(play, title, audio, stream, present, KOSDEC_SFD_VSYNC_VGA));
        assert(kosdec_adx_joint_unget(owned_input, &chunk) == KOSDEC_ADX_JOINT_OK);
        puts("SFD PLAYBACK DESTROY PASS owned producer loan and mismatched parts");
    }
    assert(set_live);
    unsigned stops = mock.stops;
    assert(!kosdec_sfd_playback_destroy(parts, 2000) && mock.stops == stops);
    assert(!parts->title.player && !parts->title.present && !parts->audio &&
           !parts->stream && !parts->playback);
    assert(!kosdec_sfd_playback_destroy(parts, 2000) && mock.stops == stops);
    if(owned_input) {
        /* Inspect the closed joint before freeing the arena's backing. */
        struct kosdec_adx_joint_info info;
        assert(kosdec_adx_joint_query(owned_input, &info) != KOSDEC_ADX_JOINT_OK);
    }
    printf("SFD PLAYBACK PASS source=%zu pictures=%u tail_fields=%u and checked STOP retry\n",
           frames, shown, tail_step / 128);
}

enum { TEST_VIDEO_PTS = 12000, TEST_C0_PTS = 3000 };

static uint8_t *test_pes(uint8_t *out, uint8_t id, uint64_t pts,
    const uint8_t *payload, size_t bytes) {
    bool timed = pts != UINT64_MAX;
    unsigned stamp_bytes = timed ? 5 : 1;
    assert(bytes <= UINT16_MAX - stamp_bytes);
    unsigned length = (unsigned)bytes + stamp_bytes;
    const uint8_t header[] = {
        0, 0, 1, id, length >> 8, length,
        timed ? 0x21 | (((pts >> 30) & 7) << 1) : 0x0f, pts >> 22,
        (((pts >> 15) & 127) << 1) | 1, pts >> 7, ((pts & 127) << 1) | 1
    };
    size_t header_bytes = 6 + stamp_bytes;
    memcpy(out, header, header_bytes);
    memcpy(out + header_bytes, payload, bytes);
    return out + header_bytes + bytes;
}

enum interleave_profile { SIMPLE_VIDEO, ADAPTIVE_PTS, ADAPTIVE_SPARSE_PTS };

static uint8_t *test_interleave(const uint8_t *movie, size_t len, const uint8_t *adx,
    size_t adx_bytes, size_t video_before_audio, enum interleave_profile profile, size_t *result_bytes) {
    bool adaptive = profile != SIMPLE_VIDEO;
    struct kosdec_sfd_info info;
    assert(kosdec_sfd_video_extract(movie, len, NULL, 0, &info) == KOSDEC_SFD_OK);
    uint8_t *video = storage(info.video_bytes);
    assert(kosdec_sfd_video_extract(movie, len, video, info.video_bytes, &info) == KOSDEC_SFD_OK);
    size_t starts[PICTURES + 1], count = 0;
    for(size_t i = 0; i + 5 < info.video_bytes; ++i) {
        if(!memcmp(video + i, "\0\0\1\0", 4)) {
            assert(count < PICTURES);
            starts[count++] = i;
        }
    }
    assert(count == PICTURES);
    starts[count] = info.video_bytes;
    const uint8_t header[] = {
        0, 0, 1, 0xba, 0x21, 0, 1, 0, 1, 0x80, 1, 1,
        0, 0, 1, 0xbb, 0, 6, 0x80, 1, 1, 0, 0x21, 0xff
    };
    uint8_t *result = storage((adaptive ? 4 : 1) * info.video_bytes + adx_bytes + 4096);
    memcpy(result, header, sizeof(header));
    uint8_t *out = result + sizeof(header);
    unsigned groups = adaptive ? 3 : 1;
    if(adaptive)
        assert(!memcmp(video + info.video_bytes - 4, "\0\0\1\xb7", 4));
    for(unsigned group = 0; group < groups; ++group) {
        if(adaptive) {
            size_t gop = 0;
            while(gop + 8 <= starts[0] && memcmp(video + gop, "\0\0\1\xb8", 4))
                ++gop;
            assert(gop + 8 <= starts[0]);
            unsigned timecode_picture = group * PICTURES;
            video[gop + 4] = 0;
            video[gop + 5] = 8; /* MPEG time-code marker. */
            video[gop + 6] = timecode_picture >> 1;
            video[gop + 7] = (video[gop + 7] & 0x7fu) | ((timecode_picture & 1u) << 7);
            if(group == 2)
                video[gop + 7] &= ~0x40u; /* Open recovery group. */
        }
        for(size_t i = 0; i < count; ++i) {
            if(!group && i == video_before_audio)
                out = test_pes(out, 0xc0, TEST_C0_PTS, adx, adx_bytes);
            const uint8_t *picture = video + starts[i];
            unsigned order = picture[4] * 4u + (picture[5] >> 6);
            assert(order < PICTURES);
            size_t first = i ? starts[i] : 0;
            size_t end = starts[i + 1] - (i + 1 == count && group + 1 < groups ? 4 : 0);
            uint64_t pts = TEST_VIDEO_PTS + 3000u * (group * PICTURES + order);
            bool omit_pts = profile == ADAPTIVE_SPARSE_PTS &&
                ((group == 0 && (order == 1 || order == 4)) || (group == 1 && order != 0));
            out = test_pes(out, 0xe0, omit_pts ? UINT64_MAX : pts, video + first, end - first);
            if(group == 2 && i == 0)
                out = test_pes(out, 0xe0, pts - 1000, video + starts[2], starts[3] - starts[2]);
        }
    }
    memcpy(out, "\0\0\1\xb9", 4);
    size_t used = out + 4 - result;
    *result_bytes = (used + 2047) / 2048 * 2048;
    memset(result + used, 0xff, *result_bytes - used);
    free(video);
    return result;
}

static void stalled_video(const uint8_t *movie, size_t len, const uint8_t *adx, size_t bytes) {
    const struct sfd_stream_mock defaults = mock;
    const struct kosdec_sfd_playback_config config = {
        .title = {.video_coded_bytes = 65536, .picture_slots = PICTURES, .expose_audio = true},
        .audio_coded_bytes = 16384, .pcm_frames = PCM_FRAMES, .ring_frames = 1024,
        .cadence = KOSDEC_SFD_VSYNC_VGA
    };
    struct kosdec_sfd_workspace_requirements work;
    assert(kosdec_sfd_playback_measure(&config, &work));
    struct kosdec_sfd_title_storage area = {.memory = storage(work.bytes), .bytes = work.bytes};
    struct kosdec_sfd_playback_parts parts;
    assert(kosdec_sfd_playback_workspace_init(&area, &config, NULL, &parts));
    size_t size;
    uint8_t *program = test_interleave(movie, len, adx, bytes, 0, SIMPLE_VIDEO, &size);
    assert(kosdec_sfd_player_start_memory(parts.title.player, program, size) == KOSDEC_SFD_PLAYER_OK);
    struct kosdec_sfd_system system = {0};
    assert(!kosdec_sfd_system_init(&system));
    struct kosdec_sfd_playback *p = parts.playback;
    mock.expected_ring = 1024;
    sfd_test_now = UINT32_MAX - 2u;
    system.field_counter = UINT32_MAX;
    assert(!kosdec_sfd_system_service_audio(&system, p) && !mock.opens);
    for(unsigned n = 0; !mock.opens; ++n)
        assert(n < 100 && !kosdec_sfd_system_service_playback(&system, p));
    struct kosdec_sfd_player_info before, after;
    kosdec_sfd_player_get_info(parts.title.player, &before);
    unsigned polls = mock.polls;
    sfd_test_field();
    assert(mock.polls == polls);
    sfd_test_in_irq = true;
    assert(kosdec_sfd_system_service_audio(&system, p) == EPERM);
    sfd_test_in_irq = false;
    ++polls;
    assert(!kosdec_sfd_system_service_audio(&system, p) && mock.polls == polls);
    assert(!kosdec_sfd_system_service_audio(&system, p) && mock.polls == polls);
    /* No display progress. Keep servicing buffered C0 across timer wrap. */
    for(unsigned i = 0; i < 4; ++i) {
        sfd_test_now += 5;
        ++polls;
        assert(!kosdec_sfd_system_service_audio(&system, p) && mock.polls == polls);
    }
    kosdec_sfd_player_get_info(parts.title.player, &after);
    struct kosdec_sfd_audio_stream_status status;
    assert(kosdec_sfd_audio_stream_get_status(parts.stream, &status));
    assert(after.video_frames == before.video_frames);
    assert(!mock.starvation);
    assert(status.source_frames == 5 * 512 && status.committed_frames == 7 * 512);
    /* The sixth refill exceeds this input window. Never credit silence
       as authored PCM or reenter the demux to mask an empty FIFO. */
    sfd_test_now += 5;
    assert(!kosdec_sfd_system_service_audio(&system, p));
    assert(kosdec_sfd_audio_stream_get_status(parts.stream, &status));
    assert(mock.starvation && status.committed_frames + mock.starvation == 8 * 512);
    kosdec_sfd_player_get_info(parts.title.player, &after);
    assert(after.video_frames == before.video_frames);

    /* Force a slow picture. Multiple clock services must occur inside a
       single pull, even though no video frame has yet been submitted. */
    mock.hold_playback = true;
    sfd_test_tick_ms = 5;
    for(unsigned n = 0;; ++n) {
        polls = mock.polls;
        assert(n < 100 && !kosdec_sfd_system_service_playback(&system, p));
        if(mock.polls > polls + 1)
            break;
    }
    sfd_test_tick_ms = 0;
    mock.next_poll_error = EOVERFLOW;
    sfd_test_field();
    assert(kosdec_sfd_system_service_audio(&system, p) == EOVERFLOW);
    polls = mock.polls;
    assert(kosdec_sfd_system_service_playback(&system, p) == EOVERFLOW && mock.polls == polls);
    mock.stop_timeout = true;
    assert(kosdec_sfd_playback_destroy(&parts, 100) == ETIMEDOUT);
    assert(kosdec_sfd_system_service_audio(&system, p) == ECANCELED && mock.polls == polls);
    assert(!kosdec_sfd_playback_destroy(&parts, 100));
    assert(!kosdec_sfd_system_finish(&system));
    free(area.memory);
    free(program);
    sfd_test_now = 0;
    mock = defaults;
    puts("SFD AUDIO CADENCE PASS frozen video, clock wrap, mid-picture service and checked STOP");
}

static void pull_test_picture(struct kosdec_sfd_present *present, unsigned index) {
    struct kosdec_sfd_mpeg_frame frame;
    assert(kosdec_sfd_present_pull(present, &frame) == KOSDEC_SFD_PRESENT_FRAME);
    assert(frame.index == index && frame.timing.has_pts &&
        frame.timing.pts == TEST_VIDEO_PTS + 3000u * index);
    assert(kosdec_sfd_present_release(present) == KOSDEC_SFD_PRESENT_OK);
}

static void preoutput_vsync(const uint8_t *movie, size_t len, const uint8_t *adx,
    size_t adx_bytes, bool video_first) {
    const struct kosdec_sfd_playback_config config = {
        .title = {.video_coded_bytes = 65536, .picture_slots = 1, .expose_audio = true},
        .audio_coded_bytes = 83, .pcm_frames = PCM_FRAMES, .ring_frames = RING,
        .cadence = KOSDEC_SFD_VSYNC_VGA
    };
    struct kosdec_sfd_workspace_requirements work;
    assert(kosdec_sfd_playback_measure(&config, &work));
    struct kosdec_sfd_title_storage area = {.bytes = work.bytes, .memory = storage(work.bytes)};
    struct kosdec_sfd_playback_parts parts;
    assert(kosdec_sfd_playback_workspace_init(&area, &config, NULL, &parts));
    struct kosdec_sfd_playback *play = parts.playback;
    struct kosdec_sfd_present *present = parts.title.present;
    struct kosdec_sfd_player *player = parts.title.player;
    unsigned opens = mock.opens, stops = mock.stops;
    const uint32_t base = UINT32_MAX;
    size_t bytes;
    uint8_t *program = test_interleave(movie, len, adx, adx_bytes, video_first ? 4 : 0, SIMPLE_VIDEO, &bytes);
    assert(kosdec_sfd_player_start_memory(player, program, bytes) == KOSDEC_SFD_PLAYER_OK);
    assert(kosdec_sfd_playback_request_sync(play, KOSDEC_SFD_SYNC_VSYNC));
    struct kosdec_sfd_mpeg_frame unused;
    if(video_first) {
        for(unsigned step = 0;; ++step) {
            assert(step < 1000 && !kosdec_sfd_playback_service(play, false, base));
            struct kosdec_sfd_player_info info;
            kosdec_sfd_player_get_info(player, &info);
            if(info.video_frames == 2)
                break;
        }
        assert(kosdec_sfd_present_queued(present) == 1 && mock.opens == opens);
        assert(!kosdec_sfd_playback_service(play, false, base));
        assert(kosdec_sfd_present_pull(present, &unused) == KOSDEC_SFD_PRESENT_NO_CLOCK);
        assert(!kosdec_sfd_playback_service(play, true, base));
        expect_time(play, 0, 60);
        pull_test_picture(present, 0);
        assert(!kosdec_sfd_playback_service(play, true, base + 1));
        assert(kosdec_sfd_present_pull(present, &unused) == KOSDEC_SFD_PRESENT_EARLY);
        assert(!kosdec_sfd_playback_service(play, true, base + 2));
        pull_test_picture(present, 1);
        assert(mock.opens == opens);
        for(unsigned step = 0; mock.opens == opens; ++step)
            assert(step < 1000 && !kosdec_sfd_playback_service(play, true, base + 2));
        expect_time(play, 2, 60);
        for(unsigned index = 2; index < PICTURES; ++index) {
            uint32_t due_field = 2 * index;
            for(unsigned step = 0; !kosdec_sfd_present_queued(present); ++step)
                assert(step < 1000 && !kosdec_sfd_playback_service(play, true, base + due_field - 1));
            assert(!kosdec_sfd_playback_service(play, true, base + due_field - 1));
            assert(kosdec_sfd_present_pull(present, &unused) == KOSDEC_SFD_PRESENT_EARLY);
            assert(!kosdec_sfd_playback_service(play, true, base + due_field));
            pull_test_picture(present, index);
        }
        for(unsigned step = 0; !kosdec_sfd_playback_finished(play); ++step)
            assert(step < 1000 && !kosdec_sfd_playback_service(play, true, base + 12));
        assert(sample(parts.stream).source_frames == FRAMES);
    } else {
        uint64_t fields;
        uint32_t hz;
        for(unsigned step = 0;; ++step) {
            assert(step < 1000 && !kosdec_sfd_playback_service(play, true, base));
            if(kosdec_sfd_present_get_time(present, &fields, &hz))
                break;
        }
        assert(fields == 0 && hz == 60 && mock.opens == opens);
        assert(!kosdec_sfd_present_queued(present));
        expect_time(play, 0, 60);
        for(unsigned step = 0; !kosdec_sfd_present_queued(present); ++step)
            assert(step < 1000 && !kosdec_sfd_playback_service(play, true, base + 5));
        assert(kosdec_sfd_present_pull(present, &unused) == KOSDEC_SFD_PRESENT_EARLY);
        assert(!kosdec_sfd_playback_service(play, true, base + 6));
        pull_test_picture(present, 0);
    }
    assert(mock.opens == opens + 1);
    assert(!kosdec_sfd_playback_destroy(&parts, 2000) && mock.stops == stops + 1);
    free(program);
    free(area.memory);
    printf("SFD PREOUTPUT VSYNC PASS %s origin, video/audio deadlines and one PCM lease\n",
        video_first ? "video-first" : "C0-first");
}

static void advance_adaptive_title(struct kosdec_sfd_playback_parts *parts, unsigned frames,
    uint32_t field) {
    for(unsigned step = 0;; ++step) {
        struct kosdec_sfd_player_info info;
        kosdec_sfd_player_get_info(parts->title.player, &info);
        if(info.video_frames == frames)
            return;
        assert(info.video_frames < frames);
        int r = kosdec_sfd_playback_service(parts->playback, true, field);
        if(r || step == 1999)
            fprintf(stderr, "adaptive clock wanted=%u field=%u frames=%zu skips=%zu service=%d step=%u\n",
                frames, field, info.video_frames, kosdec_sfd_player_skipped_pictures(parts->title.player), r, step);
        assert(!r && step < 1999);
    }
}

static void automatic_decode_clock(const uint8_t *movie, size_t len, const uint8_t *adx,
    size_t adx_bytes, enum interleave_profile profile) {
    const struct kosdec_sfd_playback_config config = {
        .title = {.video_coded_bytes = 65536, .picture_slots = 16, .expose_audio = true},
        .audio_coded_bytes = 83, .pcm_frames = FRAMES, .ring_frames = RING,
        .cadence = KOSDEC_SFD_VSYNC_VGA
    };
    struct kosdec_sfd_workspace_requirements work;
    assert(kosdec_sfd_playback_measure(&config, &work));
    struct kosdec_sfd_title_storage area = {.bytes = work.bytes, .memory = storage(work.bytes)};
    struct kosdec_sfd_playback_parts parts;
    assert(kosdec_sfd_playback_workspace_init(&area, &config, NULL, &parts));
    struct kosdec_sfd_playback *play = parts.playback;
    struct kosdec_sfd_player *player = parts.title.player;
    const uint32_t base = UINT32_MAX;
    unsigned opens = mock.opens, stops = mock.stops;
    size_t bytes;
    uint8_t *program = test_interleave(movie, len, adx, adx_bytes, 0, profile, &bytes);
    assert(kosdec_sfd_playback_set_adaptive_sync(play, true, 0));
    assert(kosdec_sfd_playback_request_sync(play, KOSDEC_SFD_SYNC_VSYNC));
    assert(kosdec_sfd_player_start_memory(player, program, bytes) == KOSDEC_SFD_PLAYER_OK);

    mock.hold_playback = true;
    advance_adaptive_title(&parts, 1, base);
    assert(mock.opens == opens + 1 && sample(parts.stream).clock_valid);
    /* B1 at 15000 is exactly due at C0 origin 3000 + eight fields. */
    advance_adaptive_title(&parts, 2, base + 8);
    assert(kosdec_sfd_player_skipped_pictures(player) == 0);
    expect_time(play, 8, 60);

    /* VSync is late for B2 here. Admit a fresh Audio sample before decode. */
    assert(kosdec_sfd_playback_set_synchronized(play, true));
    mock.hold_playback = false;
    assert(!kosdec_sfd_playback_service(play, true, base + 11));
    mock.hold_playback = true;
    uint64_t pcm = sample(parts.stream).source_frames;
    assert(pcm && pcm < FRAMES);
    expect_time(play, pcm, 44100);
    advance_adaptive_title(&parts, 3, base + 11);
    assert(kosdec_sfd_player_skipped_pictures(player) == 0);
    uint64_t audio_ticks = TEST_C0_PTS + (pcm * 90000 + 44099) / 44100;
    assert(audio_ticks < 28000);
    assert(kosdec_sfd_playback_set_adaptive_sync(play, true, (uint32_t)(28000 - audio_ticks)));
    advance_adaptive_title(&parts, 5, base + 11);
    /* The late first-group B is discarded. The first-group P has no I forecast yet. */
    assert(kosdec_sfd_player_skipped_pictures(player) == 1);

    assert(kosdec_sfd_playback_request_sync(play, KOSDEC_SFD_SYNC_VSYNC));
    assert(kosdec_sfd_playback_set_adaptive_sync(play, true, 0));
    /* The future I forecast is 48000. At equality the second-group P survives. */
    advance_adaptive_title(&parts, 7, base + 30);
    expect_time(play, 30, 60);
    assert(kosdec_sfd_player_skipped_pictures(player) == 2);
    advance_adaptive_title(&parts, 8, base + 31);
    assert(kosdec_sfd_player_skipped_pictures(player) == 4);

    assert(kosdec_sfd_playback_set_synchronized(play, false));
    mock.hold_playback = false;
    advance_adaptive_title(&parts, 14, base + 32);
    /* Recovery suppresses the leading B in the third open GOP even in immediate mode. */
    assert(kosdec_sfd_player_skipped_pictures(player) == 5);
    expect_time(play, 0, 1);
    const uint64_t pts[] = {12000,15000,18000,21000,27000,30000,36000,
        39000,48000,51000,54000,57000,60000,63000};
    for(unsigned i = 0; i < sizeof(pts) / sizeof(pts[0]); ++i) {
        struct kosdec_sfd_mpeg_frame frame;
        assert(kosdec_sfd_present_pull(parts.title.present, &frame) == KOSDEC_SFD_PRESENT_FRAME);
        assert(frame.index == i && frame.timing.has_pts && frame.timing.pts == pts[i]);
        assert(kosdec_sfd_present_release(parts.title.present) == KOSDEC_SFD_PRESENT_OK);
    }
    for(unsigned step = 0; !kosdec_sfd_playback_finished(play); ++step)
        assert(step < 2000 && !kosdec_sfd_playback_service(play, true, base + 32));
    assert(sample(parts.stream).source_frames == FRAMES && mock.stops == stops + 1);
    assert(!kosdec_sfd_playback_destroy(&parts, 2000) && mock.stops == stops + 1);
    free(program);
    free(area.memory);
    printf("SFD ADAPTIVE CLOCK PASS %s PTS, field and audio deadlines, I forecast and GOP recovery\n",
        profile == ADAPTIVE_SPARSE_PTS ? "sparse" : "complete");
}

static void live_sync(struct kosdec_sfd_playback_parts *parts, const uint8_t *movie, size_t len) {
    struct kosdec_sfd_playback *play = parts->playback;
    struct kosdec_sfd_present *present = parts->title.present;
    const uint32_t baseline = UINT32_MAX;
    uint32_t counter = baseline;
    unsigned opens = mock.opens, stops = mock.stops;
    assert(!kosdec_sfd_playback_request_sync(play, (enum kosdec_sfd_sync_mode)-1));
    assert(kosdec_sfd_playback_set_synchronized(play, false));
    assert(kosdec_sfd_player_start_memory(parts->title.player, movie, len) == KOSDEC_SFD_PLAYER_OK);
    assert(!kosdec_sfd_playback_service(play, false, counter));
    uint64_t count;
    uint32_t rate;
    assert(mock.opens == opens && kosdec_sfd_present_get_time(present, &count, &rate) &&
        count == 0 && rate == 1);
    assert(kosdec_sfd_playback_request_sync(play, KOSDEC_SFD_SYNC_VSYNC));
    for(unsigned step = 0; !sample(parts->stream).clock_valid; ++step)
        assert(step < 10000 && !kosdec_sfd_playback_service(play, false, counter));
    assert(mock.opens == opens + 1);
    expect_time(play, 0, 1);
    assert(!kosdec_sfd_playback_service(play, true, counter));
    expect_time(play, 0, 60);

    assert(kosdec_sfd_playback_set_synchronized(play, true));
    mock.clock_unqualified = true;
    assert(!kosdec_sfd_playback_service(play, true, ++counter));
    assert(!sample(parts->stream).clock_valid);
    expect_time(play, 1, 60);
    mock.clock_unqualified = false;
    assert(!kosdec_sfd_playback_service(play, true, ++counter));
    struct kosdec_sfd_audio_stream_status audio = sample(parts->stream);
    assert(audio.clock_valid && audio.source_frames);
    expect_time(play, audio.source_frames, 44100);

    assert(kosdec_sfd_playback_set_synchronized(play, false));
    assert(!kosdec_sfd_playback_service(play, true, ++counter));
    expect_time(play, 0, 1);
    unsigned displayed = 0;
    for(unsigned step = 0; !kosdec_sfd_playback_finished(play); ++step) {
        assert(step < 10000 && !kosdec_sfd_playback_service(play, true, ++counter));
        struct kosdec_sfd_mpeg_frame frame;
        enum kosdec_sfd_present_result result = kosdec_sfd_present_pull(present, &frame);
        if(result == KOSDEC_SFD_PRESENT_FRAME || result == KOSDEC_SFD_PRESENT_UNTIMED) {
            assert(frame.index == displayed++);
            assert(kosdec_sfd_present_release(present) == KOSDEC_SFD_PRESENT_OK);
        } else
            assert(result == KOSDEC_SFD_PRESENT_EMPTY);
        expect_time(play, 0, 1);
    }
    assert(displayed == PICTURES && mock.opens == opens + 1 && mock.stops == stops + 1);
    assert(kosdec_sfd_playback_set_synchronized(play, true));
    assert(!kosdec_sfd_playback_service(play, true, ++counter));
    expect_time(play, (uint32_t)(counter - baseline), 60);
    assert(kosdec_sfd_playback_finished(play));
    assert(!kosdec_sfd_playback_destroy(parts, 2000) && mock.stops == stops + 1);
    puts("SFD PLAYBACK LIVE SYNC PASS qualified audio, field wrap, immediate, terminal field fallback");
}

static void composed_title(const uint8_t *movie, size_t len, size_t frames) {
    bool split = frames == 5003;
    const struct kosdec_sfd_playback_config config = {
        .title = {
            .video_coded_bytes = 32768, .input_queue_bytes = 977, .picture_slots = PICTURES,
            .surface_points = split ? 4 : 0, .expose_audio = true, .external_decoder = split
        },
        .audio_coded_bytes = 83, .pcm_frames = PCM_FRAMES, .ring_frames = RING,
        .cadence = KOSDEC_SFD_VSYNC_VGA
    };
    struct playback_renderer renderer = {0};
    const struct kosdec_sfd_render_backend backend = {
        .context = &renderer, .upload = upload_playback, .retire = retire_playback,
        .submit_surfaces = draw_playback
    };
    const struct kosdec_sfd_render_backend *render = split ? &backend : NULL;
    struct kosdec_sfd_workspace_requirements work;
    assert(kosdec_sfd_playback_measure(&config, &work));
    assert((work.decoder_bytes != 0) == split && !(work.bytes % work.alignment));

    struct kosdec_sfd_playback_config invalid = config;
    struct kosdec_sfd_workspace_requirements rejected = {.bytes = 97};
    invalid.ring_frames = RING + 1;
    assert(!kosdec_sfd_playback_measure(&invalid, &rejected) && rejected.bytes == 97);
    invalid = config;
    invalid.pcm_frames = SIZE_MAX;
    assert(!kosdec_sfd_playback_measure(&invalid, &rejected) && rejected.bytes == 97);
    size_t reserved = work.bytes > work.decoder_bytes ? work.bytes : work.decoder_bytes;
    struct kosdec_sfd_title_storage area = {
        .memory = storage(reserved), .bytes = work.bytes - 1,
        .decoder_memory = split ? storage(work.decoder_bytes) : NULL, .decoder_bytes = work.decoder_bytes
    };
    struct kosdec_sfd_playback_parts parts = {0};
    assert(!kosdec_sfd_playback_workspace_init(&area, &config, render, &parts) && !parts.playback);
    area.bytes = work.bytes;
    if(split) {
        void *decoder = area.decoder_memory;
        area.decoder_memory = area.memory;
        assert(!kosdec_sfd_playback_workspace_init(&area, &config, render, &parts) && !parts.playback);
        area.decoder_memory = decoder;
        --area.decoder_bytes;
        assert(!kosdec_sfd_playback_workspace_init(&area, &config, render, &parts) && !parts.playback);
        ++area.decoder_bytes;
        assert(!kosdec_sfd_playback_workspace_init(&area, &config, NULL, &parts) && !parts.playback);
    }
    assert(kosdec_sfd_playback_workspace_init(&area, &config, render, &parts));
    assert(!mock.opens);
    assert(kosdec_sfd_audio_stream_start(parts.stream) == EAGAIN);
    size_t file_size = kosdec_sfd_disc_file_workspace_size();
    void *file_mem = storage(file_size);
    _Alignas(32) uint8_t staging[4096];
    struct kosdec_sfd_disc_file *file = kosdec_sfd_disc_file_init(file_mem, file_size,
        staging, sizeof(staging), 2000);
    assert(file);
    disc_mock = (struct sfd_disc_mock){.source = movie, .path = "/cd/av.sfd", .length = len};
    assert(kosdec_sfd_player_start_disc_file(parts.title.player, file, disc_mock.path) == KOSDEC_SFD_PLAYER_OK);
    combined_title(&parts, frames, movie, len, split ? &renderer : NULL);
    assert(disc_mock.opens == 1 && disc_mock.closes == 1 && disc_mock.submits > 1 &&
           disc_mock.submits == disc_mock.destroys);
    printf("SFD WORKSPACE AV PASS split=%u source=%zu and checked retirement\n", split, frames);
    if(!split) {
        assert(kosdec_sfd_playback_workspace_init(&area, &config, NULL, &parts));
        assert(kosdec_sfd_player_start_memory(parts.title.player, movie, len) == KOSDEC_SFD_PLAYER_OK);
        unsigned opens = mock.opens;
        for(unsigned step = 0; mock.opens == opens; ++step) {
            assert(step < 10000 && !kosdec_sfd_playback_service(parts.playback, true, step));
        }
        mock.stop_timeout = true;
        assert(kosdec_sfd_playback_destroy(&parts, 2000) == ETIMEDOUT && parts.playback);
        expect_status(parts.playback, KOSDEC_SFD_PLAYER_STOPPING);
        assert(kosdec_sfd_playback_service(parts.playback, true, 0) == ECANCELED);
        assert(!kosdec_sfd_playback_destroy(&parts, 2000) && !parts.playback);
        puts("SFD PLAYBACK DESTROY PASS checked audio STOP timeout and arena recreation");
        assert(kosdec_sfd_playback_workspace_init(&area, &config, NULL, &parts));
        live_sync(&parts, movie, len);
    }
    free(file_mem);
    free(area.decoder_memory);
    free(area.memory);
}
static void checked_volume(const uint8_t *movie, size_t length, unsigned ring) {
    const struct sfd_stream_mock defaults = mock;
    const struct kosdec_sfd_playback_config config = {
        .title = {.video_coded_bytes = 32768, .picture_slots = PICTURES, .expose_audio = true},
        .audio_coded_bytes = 83, .pcm_frames = ring, .ring_frames = ring,
        .cadence = KOSDEC_SFD_VSYNC_VGA
    };
    struct kosdec_sfd_workspace_requirements work;
    assert(kosdec_sfd_playback_measure(&config, &work));
    struct kosdec_sfd_title_storage area = {.memory = storage(work.bytes), .bytes = work.bytes};
    for(unsigned pass = 0; pass < 3; ++pass) {
        mock = defaults;
        mock.expected_ring = ring;
        mock.gain_unsupported = pass == 1;
        mock.start_error = pass == 2;
        mock.hold_playback = true;
        struct kosdec_sfd_playback_parts parts;
        assert(kosdec_sfd_playback_workspace_init(&area, &config, NULL, &parts));
        struct kosdec_sfd_playback *play = parts.playback;
        struct kosdec_sfd_audio_stream *stream = parts.stream;
        int applied = 10;
        assert(!kosdec_sfd_audio_stream_get_applied_volume(stream, &applied) && applied == 10);
        assert(!kosdec_sfd_audio_stream_enable_gain(stream));
        assert(kosdec_sfd_playback_request_volume(play, -188));
        assert(kosdec_sfd_player_start_memory(parts.title.player, movie, length) == KOSDEC_SFD_PLAYER_OK);
        unsigned step = 0;
        int result = 0;
        while(mock.opens == defaults.opens && !result) {
            assert(step < 1000);
            result = kosdec_sfd_playback_service(play, true, step++);
        }
        if(pass) {
            assert(result == (pass == 1 ? ENOTSUP : EIO));
            assert(!kosdec_sfd_audio_stream_get_applied_volume(stream, &applied) && applied == 10);
            if(pass == 1) {
                mock.gain_close_retry = true;
                assert(kosdec_sfd_playback_destroy(&parts, 100) == ETIMEDOUT);
                assert(parts.playback == play && mock.stops == defaults.stops);
            }
            assert(!kosdec_sfd_playback_destroy(&parts, 100));
            assert(mock.gain_closes == (pass == 1 ? 2u : 1u));
            assert(mock.stops == defaults.stops + (pass == 2));
            continue;
        }

        assert(!result && mock.start_tl == 60);
        assert(kosdec_sfd_audio_stream_get_applied_volume(stream, &applied) && applied == -188);
        assert(kosdec_sfd_playback_request_volume(play, -999));
        mock.gain_defer = true;
        mock.gain_delay = 1;
        assert(!kosdec_sfd_playback_service(play, true, step++) && !mock.gain_begins);
        assert(!kosdec_sfd_playback_service(play, true, step++) && mock.gain_begins == 1);
        assert(!sample(stream).clock_valid);
        assert(kosdec_sfd_audio_stream_get_applied_volume(stream, &applied) && applied == -188);
        assert(kosdec_sfd_playback_request_volume(play, 0));
        assert(!kosdec_sfd_playback_service(play, true, step++));
        assert(mock.gain_begins == 1 && mock.live_tl == 255);
        assert(kosdec_sfd_audio_stream_get_applied_volume(stream, &applied) && applied == -999);
        assert(!kosdec_sfd_playback_service(play, true, step++));
        assert(mock.gain_begins == 2 && mock.live_tl == 0);
        assert(kosdec_sfd_audio_stream_get_applied_volume(stream, &applied) && applied == 0);
        mock.hold_playback = false;
        assert(!kosdec_sfd_playback_service(play, true, step++));
        assert(sample(stream).clock_valid && sample(stream).source_frames == ring / 2);
        assert(kosdec_sfd_playback_request_volume(play, -188));
        mock.gain_stale = true;
        assert(kosdec_sfd_playback_service(play, true, step++) == ESTALE);
        assert(!kosdec_sfd_audio_stream_get_applied_volume(stream, &applied) && applied == 0);
        assert(!kosdec_sfd_playback_destroy(&parts, 100) && mock.stops == defaults.stops + 1);
    }
    free(area.memory);
    mock = defaults;
    printf("SFD MONO GAIN PASS ring=%u initial and live receipts, preflight retry and checked stop\n", ring);
}

static void audio_switch(const uint8_t *movie, size_t length) {
    const struct kosdec_sfd_playback_config config = {
        .title = {.video_coded_bytes = 32768, .picture_slots = PICTURES, .expose_audio = true},
        .audio_coded_bytes = 83, .pcm_frames = PCM_FRAMES, .ring_frames = RING,
        .cadence = KOSDEC_SFD_VSYNC_VGA
    };
    struct kosdec_sfd_workspace_requirements work;
    assert(kosdec_sfd_playback_measure(&config, &work));
    struct kosdec_sfd_title_storage area = {.memory = storage(work.bytes), .bytes = work.bytes};
    struct kosdec_sfd_playback_parts parts;
    assert(kosdec_sfd_playback_workspace_init(&area, &config, NULL, &parts));

    struct kosdec_sfd_playback *play = parts.playback;
    struct kosdec_sfd_player *title = parts.title.player;
    struct kosdec_sfd_present *present = parts.title.present;
    struct kosdec_sfd_audio *audio = parts.audio;
    struct kosdec_sfd_audio_stream *stream = parts.stream;
    uint8_t coded[83];
    int16_t *pcm = storage(2 * PCM_FRAMES * sizeof(*pcm));
    unsigned opens = mock.opens, fills = mock.fills, seals = mock.seals, stops = mock.stops;
    assert(kosdec_sfd_player_audio_enabled(title));
    assert(kosdec_sfd_playback_set_audio_enabled(play, false));
    assert(!kosdec_sfd_player_audio_enabled(title));
    assert(kosdec_sfd_player_start_memory(title, movie, length) == KOSDEC_SFD_PLAYER_OK);
    assert(!kosdec_sfd_playback_set_audio_enabled(play, true));

    for(unsigned epoch = 0; epoch < 2; ++epoch) {
        uint32_t field = UINT32_MAX - 1;
        unsigned shown = 0;
        struct kosdec_sfd_mpeg_frame picture = {.index = 99};
        for(unsigned step = 0; !kosdec_sfd_present_queued(present); ++step)
            assert(step < 1000 && !kosdec_sfd_playback_service(play, false, field));
        assert(kosdec_sfd_present_pull(present, &picture) == KOSDEC_SFD_PRESENT_NO_CLOCK &&
               picture.index == 99);
        assert(!kosdec_sfd_playback_service(play, true, field));
        expect_time(play, 0, 60);
        for(unsigned step = 0; !kosdec_sfd_playback_finished(play); ++step) {
            assert(step < 1000);
            enum kosdec_sfd_present_result result = kosdec_sfd_present_pull(present, &picture);
            if(result == KOSDEC_SFD_PRESENT_FRAME || result == KOSDEC_SFD_PRESENT_UNTIMED) {
                assert(picture.index == shown++);
                assert(kosdec_sfd_present_release(present) == KOSDEC_SFD_PRESENT_OK);
            } else {
                assert(result == KOSDEC_SFD_PRESENT_EMPTY || result == KOSDEC_SFD_PRESENT_EARLY);
            }
            assert(!kosdec_sfd_playback_service(play, true, ++field));
        }
        assert(shown == PICTURES && field < 1000);
        expect_status(play, KOSDEC_SFD_PLAYER_PLAYEND);
        assert(!kosdec_sfd_playback_set_audio_enabled(play, true));
        assert(!sample(stream).clock_valid);
        assert(!kosdec_sfd_playback_stop(play, 2000));
        assert(mock.opens == opens && mock.fills == fills && mock.seals == seals && mock.stops == stops);
        expect_status(play, KOSDEC_SFD_PLAYER_STOPPED);
        if(epoch)
            assert(kosdec_sfd_playback_set_audio_enabled(play, true));
        assert(kosdec_sfd_present_init(present, kosdec_sfd_present_workspace_size(PICTURES),
            PICTURES) == present);
        assert(kosdec_sfd_audio_init(audio, kosdec_sfd_audio_workspace_size(), coded,
            sizeof(coded)) == audio);
        assert(kosdec_sfd_audio_stream_init(stream, kosdec_sfd_audio_stream_workspace_size(),
            audio, present, pcm, PCM_FRAMES, RING) == stream);
        assert(kosdec_sfd_player_start_memory(title, movie, length) == KOSDEC_SFD_PLAYER_OK);
        assert(kosdec_sfd_playback_restart(play, title, audio, stream, present, config.cadence));
        assert(kosdec_sfd_player_audio_enabled(title) == (epoch != 0));
    }

    for(unsigned step = 0; !sample(stream).source_frames; ++step)
        assert(step < 1000 && !kosdec_sfd_playback_service(play, true, step));
    assert(mock.opens == opens + 1 && mock.fills > fills);
    expect_time(play, sample(stream).source_frames, 44100);
    assert(!kosdec_sfd_playback_set_audio_enabled(play, false));
    assert(!kosdec_sfd_playback_destroy(&parts, 2000) && mock.stops == stops + 1);
    free(pcm);
    free(area.memory);
    puts("SFD AUDIO SWITCH PASS silent mixed drain, no device lease, checked restart and PCM re-enable");
}

#endif

static void mixed_title(const uint8_t *movie, size_t len, size_t composed_frames) {
#ifdef MEDIA_SFD_PLAYBACK_TEST
    if(composed_frames) {
        composed_title(movie, len, composed_frames);
        return;
    }
#else
    (void)composed_frames;
#endif
    size_t player_size = kosdec_sfd_player_workspace_size();
    size_t picture_size = kosdec_sfd_mpeg_stream_workspace_size();
    size_t audio_size = kosdec_sfd_audio_workspace_size();
    size_t stream_size = kosdec_sfd_audio_stream_workspace_size();
    size_t present_size = kosdec_sfd_present_workspace_size(PICTURES);
    void *player_mem = storage(player_size), *picture_mem = storage(picture_size);
    void *audio_mem = storage(audio_size), *stream_mem = storage(stream_size);
    void *present_mem = storage(present_size);
    uint8_t audio_coded[83];
    uint8_t *video_coded = storage(32768);
    int16_t *pcm = storage(2 * PCM_FRAMES * sizeof(*pcm));
    struct kosdec_sfd_player_config config = {
        .picture_workspace = picture_mem, .picture_workspace_bytes = picture_size,
        .coded = video_coded, .coded_bytes = 32768, .expose_audio = true
    };
    struct kosdec_sfd_player *title = kosdec_sfd_player_init(player_mem, player_size, &config);
    struct kosdec_sfd_present *present = kosdec_sfd_present_init(present_mem, present_size, PICTURES);
    struct kosdec_sfd_audio *audio = kosdec_sfd_audio_init(audio_mem, audio_size,
        audio_coded, sizeof(audio_coded));
    struct kosdec_sfd_audio_stream *stream = kosdec_sfd_audio_stream_init(stream_mem,
        stream_size, audio, present, pcm, PCM_FRAMES, RING);
    assert(title && present && audio && stream);
    assert(kosdec_sfd_audio_stream_start(stream) == EAGAIN);
    assert(kosdec_sfd_player_start_memory(title, movie, len) == KOSDEC_SFD_PLAYER_OK);

    bool started = false, eof = false;
    unsigned pictures = 0;
    struct kosdec_sfd_packet packet = {0};
#ifndef MEDIA_SFD_AUDIO_STREAM_MOCK
    uint64_t deadline = timer_ms_gettime64() + 6000;
#endif
    for(unsigned step = 0;; ++step) {
        assert(step < 20000);
#ifndef MEDIA_SFD_AUDIO_STREAM_MOCK
        assert(timer_ms_gettime64() < deadline);
#endif
        if(!eof && !packet.bytes) {
            union kosdec_sfd_player_output output;
            enum kosdec_sfd_player_result result = kosdec_sfd_player_service(title, &output);
            if(result == KOSDEC_SFD_PLAYER_AUDIO) {
                packet = output.audio;
                assert(packet.bytes);
            } else if(result == KOSDEC_SFD_PLAYER_VIDEO) {
                assert(kosdec_sfd_present_stage(present, &output.video) == KOSDEC_SFD_PRESENT_OK);
                assert(kosdec_sfd_player_release(title) == KOSDEC_SFD_PLAYER_OK);
            } else if(result == KOSDEC_SFD_PLAYER_DONE) {
                assert(kosdec_sfd_audio_finish(audio) == KOSDEC_ADX_JOINT_OK);
                eof = true;
            } else
                assert(result == KOSDEC_SFD_PLAYER_PROGRESS);
        }
        if(packet.bytes) {
            size_t consumed;
            assert(kosdec_sfd_audio_write(audio, &packet, &consumed) == KOSDEC_ADX_JOINT_OK);
            packet.bytes -= consumed;
            packet.data += consumed;
            packet.offset += consumed;
            if(!packet.bytes)
                assert(kosdec_sfd_player_release(title) == KOSDEC_SFD_PLAYER_OK);
        }
        while(!sample(stream).codec_end) {
            int r = kosdec_sfd_audio_stream_decode(stream);
            assert(r == 0 || r == EAGAIN);
            if(r)
                break;
        }
        if(!started) {
            int r = kosdec_sfd_audio_stream_start(stream);
            assert(!r || r == EAGAIN);
            if(r)
                continue;
            started = true;
            assert(!eof && sample(stream).committed_frames == RING);
#ifdef MEDIA_SFD_AUDIO_STREAM_MOCK
            mock.next_poll_error = EAGAIN;
            assert(kosdec_sfd_audio_stream_poll(stream) == EAGAIN);
            assert(mock.fills == 2 && sample(stream).committed_frames == RING);
            /* Request service before the producer supplies the next group. */
            assert(!kosdec_sfd_audio_stream_poll(stream));
            assert(mock.starvation && !mock.seals);
#endif
        }

#ifdef MEDIA_SFD_AUDIO_STREAM_MOCK
        /* A half is staged only once. No FIFO bytes are consumed until
           the matching continuation confirms the device write. */
        struct kosdec_sfd_audio_stream_status before = sample(stream);
        if(before.queued_frames >= RING / 2) {
            mock.defer_fill = true;
            assert(kosdec_sfd_audio_stream_poll(stream) == EAGAIN);
            assert(mock.fill_pending);
            assert(sample(stream).queued_frames == before.queued_frames);
            assert(sample(stream).committed_frames == before.committed_frames);
        }
#endif
        int r = kosdec_sfd_audio_stream_poll(stream);
        assert(!r || r == EAGAIN);
        struct kosdec_sfd_audio_stream_status status = sample(stream);
#ifdef MEDIA_SFD_AUDIO_STREAM_MOCK
        if(before.queued_frames >= RING / 2) {
            assert(!mock.fill_pending && status.queued_frames == before.queued_frames - RING / 2);
            assert(status.committed_frames == before.committed_frames + RING / 2);
        }
#endif
        assert(status.source_frames <= status.committed_frames && status.committed_frames <= FRAMES);
        struct kosdec_sfd_mpeg_frame frame;
        enum kosdec_sfd_present_result result = kosdec_sfd_present_pull(present, &frame);
        if(result == KOSDEC_SFD_PRESENT_FRAME || result == KOSDEC_SFD_PRESENT_UNTIMED) {
            assert(status.clock_valid && pictures < PICTURES && frame.index == pictures);
            assert(status.source_frames >= due[pictures]);
            assert((result == KOSDEC_SFD_PRESENT_UNTIMED) == (pictures == 4));
            assert(kosdec_sfd_present_release(present) == KOSDEC_SFD_PRESENT_OK);
            ++pictures;
        } else
            assert(result == KOSDEC_SFD_PRESENT_EARLY || result == KOSDEC_SFD_PRESENT_EMPTY ||
                   result == KOSDEC_SFD_PRESENT_NO_CLOCK);
        if(status.source_output_end && pictures == PICTURES && eof) {
            assert(status.codec_end && status.clock_valid && !status.queued_frames);
            assert(status.source_frames == FRAMES && status.committed_frames == FRAMES);
            uint64_t count;
            uint32_t hz;
            assert(kosdec_sfd_present_get_time(present, &count, &hz));
            assert(count == FRAMES && hz == 44100);
            break;
        }
#ifndef MEDIA_SFD_AUDIO_STREAM_MOCK
        if(eof || !status.queued_frames)
            thd_sleep(1);
#endif
    }

#ifdef MEDIA_SFD_AUDIO_STREAM_MOCK
    assert(mock.opens == 1 && mock.seals == 1 && mock.terminal > 0);
    mock.stop_timeout = true;
    assert(kosdec_sfd_audio_stream_stop(stream, 2000) == ETIMEDOUT);
    assert(!sample(stream).clock_valid && kosdec_sfd_audio_stream_poll(stream) == ECANCELED);
#endif
    assert(!kosdec_sfd_audio_stream_stop(stream, 2000));
    assert(!sample(stream).clock_valid && sample(stream).source_frames == FRAMES);
    assert(kosdec_sfd_audio_close(audio) == KOSDEC_ADX_JOINT_OK);
    assert(kosdec_sfd_player_stop(title) == KOSDEC_SFD_PLAYER_OK);
    puts("SFD STREAM PASS bounded C0 refill, six pictures and 22051 source frames");
    free(pcm);
    free(video_coded);
    free(present_mem);
    free(stream_mem);
    free(audio_mem);
    free(picture_mem);
    free(player_mem);
}

#ifdef MEDIA_SFD_AUDIO_STREAM_MOCK
static void reference(const uint8_t *adx, size_t bytes, int16_t *expected,
    size_t frames, unsigned channels) {
    struct kosdec_adx_decoder decoder;
    kosdec_adx_init(&decoder);
    size_t in = 0, out = 0;
    for(unsigned call = 0;; ++call) {
        assert(call <= frames + 2);
        int16_t group[64];
        struct kosdec_adx_result r = kosdec_adx_decode(&decoder, adx + in, bytes - in, group, 32, true);
        assert(r.status <= KOSDEC_ADX_DONE && out + r.frames <= frames);
        memcpy(expected + out * channels, group, r.frames * channels * sizeof(*group));
        in += r.consumed;
        out += r.frames;
        if(r.status == KOSDEC_ADX_DONE)
            break;
    }
    assert(in == bytes && out == frames);
}

enum short_title_case {
    SHORT_DRAIN,
    SHORT_START_ERROR,
    SHORT_STALE_CLOCK,
    SHORT_POLL_ERROR,
    SHORT_GAIN,
    SHORT_GAIN_LEFT_ONLY,
    SHORT_GAIN_WRONG_TL,
    SHORT_GAIN_NARROW_RING,
    SHORT_PAN,
    SHORT_PAN_MONO,
    SHORT_PAN_PARTIAL,
    SHORT_PAN_WRONG_RIGHT,
    SHORT_PAN_STAGE_UNSUPPORTED
};

static void checked_pan(struct kosdec_sfd_audio_stream *stream, struct kosdec_sfd_audio *audio,
    enum short_title_case mode) {
    bool stereo = mode != SHORT_PAN_MONO;
    int applied = 1;
    assert(mock.start_pan[0] == 18 && mock.start_pan[1] == (stereo ? 11u : 0u));
    assert(kosdec_sfd_audio_stream_get_applied_pan(stream, 0, &applied) && applied == -3);
    if(stereo)
        assert(kosdec_sfd_audio_stream_get_applied_pan(stream, 1, &applied) && applied == 7);
    else
        assert(!kosdec_sfd_audio_stream_get_applied_pan(stream, 1, &applied) && applied == -3);
    mock.hold_playback = true;
    mock.pan_defer = true;
    mock.pan_delay = 1;
    assert(kosdec_sfd_audio_set_pan(audio, 0, -7));
    assert(!kosdec_sfd_audio_stream_poll(stream) && !mock.pan_begins);
    assert(kosdec_sfd_audio_stream_poll(stream) == EAGAIN && mock.pan_begins == 1);
    assert(!sample(stream).clock_valid);
    assert(kosdec_sfd_audio_stream_get_applied_pan(stream, 0, &applied) && applied == -3);
    assert(kosdec_sfd_audio_set_pan(audio, 0, 3));
    assert(kosdec_sfd_audio_set_volume(audio, -60));
    assert(!mock.gain_begins);

    mock.pan_partial = mode == SHORT_PAN_PARTIAL;
    mock.pan_wrong_right = mode == SHORT_PAN_WRONG_RIGHT;
    if(mock.pan_partial || mock.pan_wrong_right) {
        assert(kosdec_sfd_audio_stream_poll(stream) == EPROTO);
        assert(!kosdec_sfd_audio_stream_get_applied_pan(stream, 0, &applied) && applied == -3);
        assert(kosdec_sfd_audio_get_pan(audio, 0, &applied) && applied == 3);
        assert(!sample(stream).clock_valid);
        return;
    }

    assert(!kosdec_sfd_audio_stream_poll(stream) && sample(stream).clock_valid);
    assert(mock.live_pan[0] == 26 && mock.live_pan[1] == (stereo ? 11u : 0u));
    assert(!mock.gain_begins && mock.pan_begins == 1);
    assert(kosdec_sfd_audio_stream_get_applied_pan(stream, 0, &applied) && applied == -7);
    assert(!kosdec_sfd_audio_stream_poll(stream) && mock.gain_begins == 1 && mock.pan_begins == 1);
    assert(!kosdec_sfd_audio_stream_poll(stream) && mock.pan_begins == 2 && mock.live_pan[0] == 2);
    assert(kosdec_sfd_audio_stream_get_applied_pan(stream, 0, &applied) && applied == 3);
    mock.hold_playback = false;
    assert(!kosdec_sfd_audio_stream_poll(stream));
    assert(sample(stream).source_frames == 33 && sample(stream).source_output_end);
}

/* Decode a generated 33-frame stereo title, ending in a partial ADX group. */
static void short_title(enum short_title_case mode) {
    enum { HEADER = 32, SAMPLES = 33 };
    unsigned channels = mode == SHORT_PAN_MONO ? 1 : 2;
    const size_t bytes = HEADER + 2 * channels * 18 + 18;
    bool gain = mode >= SHORT_GAIN;
    bool pan = mode >= SHORT_PAN;
    unsigned ring = gain && mode != SHORT_GAIN_NARROW_RING ? 20480 : RING;
    uint8_t adx[HEADER + 4 * 18 + 18] = {
        0x80, 0, 0, HEADER - 4, 3, 18, 4, channels, 0, 0, 0xac, 0x44,
        0, 0, 0, SAMPLES, 1, 0xf4, 5, 0
    };
    memcpy(adx + HEADER - 6, "(c)CRI", 6);
    for(unsigned b = 0; b < 2 * channels; ++b) {
        uint8_t *block = adx + HEADER + b * 18;
        block[1] = 1 + b;
        memset(block + 2, 0x43 + b, 16);
    }
    adx[bytes - 18] = 0x80;
    adx[bytes - 17] = 1;
    adx[bytes - 15] = 14;
    int16_t expected[2 * SAMPLES];
    reference(adx, bytes, expected, SAMPLES, channels);
    mock = (struct sfd_stream_mock) {
        .expected = expected, .samples = SAMPLES * channels, .channels = channels,
        .expected_ring = ring, .start_error = mode == SHORT_START_ERROR,
        .pan_stage_unsupported = mode == SHORT_PAN_STAGE_UNSUPPORTED
    };

    size_t audio_size = kosdec_sfd_audio_workspace_size();
    size_t stream_size = kosdec_sfd_audio_stream_workspace_size();
    void *audio_mem = storage(audio_size), *stream_mem = storage(stream_size);
    int16_t *pcm = storage(2 * ring * sizeof(*pcm));
    uint8_t coded[sizeof(adx)];
    struct kosdec_sfd_audio *audio = kosdec_sfd_audio_init(audio_mem, audio_size, coded, sizeof(coded));
    struct kosdec_sfd_audio_stream *stream = kosdec_sfd_audio_stream_init(stream_mem,
        stream_size, audio, NULL, pcm, ring, ring);
    assert(audio && stream);
    if(gain) {
        assert(!kosdec_sfd_audio_stream_enable_gain(stream));
        assert(kosdec_sfd_audio_set_volume(audio, -188));
    }
    if(pan)
        assert(!kosdec_sfd_audio_stream_enable_pan(stream));
    struct kosdec_sfd_packet p = {.data = adx, .bytes = bytes, .payload_bytes = bytes, .stream_id = 0xc0};
    size_t used;
    assert(kosdec_sfd_audio_write(audio, &p, &used) == KOSDEC_ADX_JOINT_OK && used == bytes);
    assert(kosdec_sfd_audio_finish(audio) == KOSDEC_ADX_JOINT_OK);
    while(!sample(stream).codec_end)
        assert(!kosdec_sfd_audio_stream_decode(stream));

    if(pan) {
        assert(kosdec_sfd_audio_set_pan(audio, 0, -3));
        assert(kosdec_sfd_audio_set_pan(audio, 1, 7) == (channels == 2));
    }
    int start = kosdec_sfd_audio_stream_start(stream);
    if(mode == SHORT_GAIN_NARROW_RING) {
        assert(start == ENOTSUP && !mock.opens);
    } else if(mode == SHORT_PAN_STAGE_UNSUPPORTED) {
        assert(start == ENOTSUP && mock.opens == 1 && !mock.fills);
        mock.gain_close_retry = true;
        assert(kosdec_sfd_audio_stream_stop(stream, 2000) == ETIMEDOUT);
        assert(mock.gain_closes == 1 && !mock.stops);
    } else if(pan) {
        assert(!start && mock.start_tl == 60);
        checked_pan(stream, audio, mode);
    } else if(gain) {
        int applied = 1;
        assert(!start && mock.start_tl == 60);
        assert(kosdec_sfd_audio_stream_get_applied_volume(stream, &applied) && applied == -188);
        assert(kosdec_sfd_audio_set_volume(audio, -60));
        mock.hold_playback = true;
        mock.gain_delay = 1;
        assert(kosdec_sfd_audio_stream_poll(stream) == EAGAIN);
        assert(!sample(stream).clock_valid);
        assert(kosdec_sfd_audio_stream_get_applied_volume(stream, &applied) && applied == -188);
        mock.gain_left_only = mode == SHORT_GAIN_LEFT_ONLY;
        mock.gain_wrong_right_tl = mode == SHORT_GAIN_WRONG_TL;
        if(mode == SHORT_GAIN) {
            assert(!kosdec_sfd_audio_stream_poll(stream) && mock.live_tl == 15);
            assert(kosdec_sfd_audio_stream_get_applied_volume(stream, &applied) && applied == -60);
            assert(sample(stream).clock_valid);
        } else {
            assert(kosdec_sfd_audio_stream_poll(stream) == EPROTO);
            assert(!kosdec_sfd_audio_stream_get_applied_volume(stream, &applied) && applied == -188);
            assert(!sample(stream).clock_valid);
        }
    } else if(mode == SHORT_START_ERROR) {
        assert(start == EIO);
        assert(!mock.seals && sample(stream).committed_frames == 0 &&
               sample(stream).queued_frames == SAMPLES);
        assert(kosdec_sfd_audio_stream_poll(stream) == EIO);
    } else if(mode == SHORT_STALE_CLOCK) {
        assert(!start);
        mock.wrong_identity = true;
        assert(kosdec_sfd_audio_stream_poll(stream) == ESTALE);
        assert(!sample(stream).clock_valid && sample(stream).source_frames == 0);
    } else if(mode == SHORT_POLL_ERROR) {
        assert(!start);
        mock.next_poll_error = EAGAIN;
        mock.fill_before_error = true;
        assert(kosdec_sfd_audio_stream_poll(stream) == EIO);
        unsigned polls = mock.polls;
        assert(!sample(stream).clock_valid && kosdec_sfd_audio_stream_poll(stream) == EIO);
        assert(mock.polls == polls);
    } else {
        assert(!start);
        assert(mock.seals == 1 && sample(stream).committed_frames == SAMPLES);
        assert(!sample(stream).source_output_end && !kosdec_sfd_audio_stream_poll(stream));
        assert(sample(stream).source_output_end && sample(stream).source_frames == SAMPLES);
    }
    assert(!kosdec_sfd_audio_stream_stop(stream, 2000) &&
           mock.stops == (mode != SHORT_GAIN_NARROW_RING && mode != SHORT_PAN_STAGE_UNSUPPORTED));
    assert(kosdec_sfd_audio_close(audio) == KOSDEC_ADX_JOINT_OK);
    free(pcm);
    free(stream_mem);
    free(audio_mem);
}
#endif

#ifdef MEDIA_SFD_PVR_PLAYBACK_TEST
void sfd_test_managed_playback(const uint8_t *source, size_t source_bytes,
    enum kosdec_sfd_picture_profile profile);
#endif

#ifdef MEDIA_SFD_PLAYBACK_TEST
/* The generated PS uses direct five-byte PTS fields in timed PES headers. */
static uint8_t *move_origin(uint8_t *data, size_t bytes) {
    uint8_t *c0 = NULL;
    for(size_t offset = 0; offset + 4 < bytes;) {
        uint8_t *p = data + offset;
        assert(!memcmp(p, "\0\0\1", 3));
        if(p[3] == 0xba) {
            offset += 12;
            continue;
        }
        if(p[3] == 0xb9)
            break;
        assert(bytes - offset >= 6);
        size_t len = ((unsigned)p[4] << 8) | p[5];
        assert(len <= bytes - offset - 6);
        uint8_t *stamp = p + 6;
        if((p[3] == 0xe0 || p[3] == 0xc0) && len >= 5 && stamp[0] >> 4 == 2) {
            uint64_t pts = ((uint64_t)(stamp[0] & 14) << 29) | ((uint64_t)stamp[1] << 22) |
                ((uint64_t)(stamp[2] & 254) << 14) | ((uint64_t)stamp[3] << 7) | (stamp[4] >> 1);
            pts = (pts + 700000) & ((UINT64_C(1) << 33) - 1);
            stamp[0] = 0x21 | ((pts >> 29) & 14);
            stamp[1] = pts >> 22;
            stamp[2] = 1 | ((pts >> 14) & 254);
            stamp[3] = pts >> 7;
            stamp[4] = 1 | ((pts << 1) & 254);
            if(p[3] == 0xc0 && !c0) {
                assert(len >= 25);
                c0 = stamp + 5;
            }
        }
        offset += 6 + len;
    }
    return c0;
}

static void managed_linked(char **paths, size_t lookahead, unsigned records) {
    enum { TAIL = 5003 };
    const size_t total = FRAMES + (records - 1) * TAIL;
    size_t first_bytes, second_bytes, coded_bytes;
    uint8_t *first = read_file(paths[1], &first_bytes);
    uint8_t *second = read_file(paths[3], &second_bytes);
    uint8_t *c0 = move_origin(second, second_bytes);
    assert(c0 && !memcmp(c0 + 8, "\0\0\xac\x44", 4));
    const size_t joined_bytes = first_bytes + (records - 1) * second_bytes;
    uint8_t *joined = storage(joined_bytes);
    memcpy(joined, first, first_bytes);
    free(first);

    int16_t *expected = storage(total * sizeof(*expected));
    uint8_t *coded = read_file(paths[2], &coded_bytes);
    reference(coded, coded_bytes, expected, FRAMES, 1);
    free(coded);
    coded = read_file(paths[4], &coded_bytes);
    for(unsigned i = 1; i < records; ++i)
        reference(coded, coded_bytes, expected + FRAMES + (i - 1) * TAIL, TAIL, 1);
    free(coded);

    const struct kosdec_sfd_playback_config config = {
        .title = {.video_coded_bytes = 32768, .input_queue_bytes = lookahead,
            .picture_slots = PICTURES, .expose_audio = true},
        .audio_coded_bytes = 83, .pcm_frames = PCM_FRAMES, .ring_frames = RING,
        .cadence = KOSDEC_SFD_VSYNC_VGA
    };
    struct kosdec_sfd_workspace_requirements work;
    assert(kosdec_sfd_playback_measure(&config, &work));
    struct kosdec_sfd_title_storage area = {.memory = storage(work.bytes), .bytes = work.bytes};
    for(unsigned mismatch = 0; mismatch < 2; ++mismatch) {
        if(mismatch)
            memcpy(c0 + 8, "\0\0\xbb\x80", 4); /* Second record at 48 kHz. */
        for(unsigned i = 1; i < records; ++i)
            memcpy(joined + first_bytes + (i - 1) * second_bytes, second, second_bytes);
        struct kosdec_sfd_playback_parts p;
        assert(kosdec_sfd_playback_workspace_init(&area, &config, NULL, &p));
        mock = (struct sfd_stream_mock) {.channels = 1, .expected = expected, .samples = total};
        struct kosdec_adx_joint joint;
        assert(kosdec_adx_joint_memory_init(&joint, joined, joined_bytes) ==
            KOSDEC_ADX_JOINT_OK);
        assert(kosdec_adx_joint_finish(&joint) == KOSDEC_ADX_JOINT_OK);
        assert(kosdec_sfd_player_start_linked_program_joint(p.title.player, &joint) == KOSDEC_SFD_PLAYER_OK);

        size_t shown = 0;
        bool held = false, joined_while_held = false, waited_for_anchor = false, volume_set = false;
        bool early_audio = false;
        uint32_t fields = 100;
        int result = 0;
        for(unsigned step = 0; !kosdec_sfd_playback_finished(p.playback); ++step) {
            assert(step < 30000);
            result = kosdec_sfd_playback_service(p.playback, true, fields);
            if(result)
                break;
            struct kosdec_sfd_audio_stream_status status = sample(p.stream);
            if(!step && lookahead) {
                errno = 0;
                assert(!kosdec_sfd_player_get_input_joint(p.title.player) && errno == EBUSY);
            }
            if(status.committed_frames + status.queued_frames > FRAMES &&
               kosdec_sfd_player_decoded_pictures(p.title.player) < PICTURES)
                early_audio = true;
            if(status.source_frames < FRAMES)
                assert(!status.source_output_end && !mock.stops);
            if(mock.seals)
                assert(status.committed_frames == total);
            if(!held && status.source_frames >= 16384)
                mock.hold_playback = held = true;
            if(mock.hold_playback && status.committed_frames + status.queued_frames > FRAMES) {
                assert(status.source_frames < FRAMES && mock.opens == 1 && !mock.seals);
                mock.hold_playback = false;
                joined_while_held = true;
            }
            if(status.clock_valid) {
                if(!volume_set) {
                    assert(kosdec_sfd_playback_request_volume(p.playback, -123));
                    assert(kosdec_sfd_playback_request_pan(p.playback, 0, 7));
                    volume_set = true;
                }
                expect_requests(p.playback, -123, 1, 7, 0);
                expect_time(p.playback, status.source_frames, 44100);
            }
            struct kosdec_sfd_mpeg_frame picture;
            enum kosdec_sfd_present_result ready = kosdec_sfd_present_pull(p.title.present, &picture);
            waited_for_anchor |= ready == KOSDEC_SFD_PRESENT_NO_CLOCK && status.clock_valid &&
                shown == PICTURES && kosdec_sfd_present_queued(p.title.present);
            if(ready == KOSDEC_SFD_PRESENT_FRAME || ready == KOSDEC_SFD_PRESENT_UNTIMED) {
                assert(picture.index == shown && shown < records * PICTURES);
                size_t index = shown % PICTURES;
                if(index != 4) {
                    size_t record = shown / PICTURES;
                    uint64_t base = record ?
                        (FRAMES + (record - 1) * TAIL) * UINT64_C(90000) / 44100 : 0;
                    assert(picture.timing.has_pts && picture.timing.pts == base + index * UINT64_C(3000));
                } else
                    assert(!picture.timing.has_pts);
                assert(kosdec_sfd_present_release(p.title.present) == KOSDEC_SFD_PRESENT_OK);
                ++shown;
            } else
                assert(ready == KOSDEC_SFD_PRESENT_EMPTY || ready == KOSDEC_SFD_PRESENT_NO_CLOCK ||
                       ready == KOSDEC_SFD_PRESENT_EARLY);
            if(status.source_output_end || mock.stops)
                ++fields;
        }
        struct kosdec_sfd_audio_stream_status status = sample(p.stream);
        if(mismatch) {
            assert(result == ENOTSUP && status.committed_frames + status.queued_frames == FRAMES);
            assert(mock.opens == 1 && !mock.seals && !mock.stops);
        } else {
            assert(!result && shown == records * PICTURES && joined_while_held);
            if(lookahead >= 65536)
                assert(early_audio);
            if(!lookahead)
                assert(waited_for_anchor && !early_audio);
            assert(status.source_frames == total && mock.opens == 1 && mock.seals == 1 && mock.stops == 1);
            if(lookahead)
                assert(!mock.starvation);
        }
        assert(!kosdec_sfd_playback_destroy(&p, 10));
        assert(kosdec_adx_joint_close(&joint) == KOSDEC_ADX_JOINT_OK);
    }
    free(area.memory);
    free(expected);
    free(joined);
    free(second);
    printf("SFD MANAGED LINK PASS records=%u spool=%zu early=%u, exact PCM and PTS, one checked lease\n",
        records, lookahead, lookahead >= 65536);
}
#endif

int main(int argc, char **argv) {
    size_t bytes;
#ifdef MEDIA_SFD_AUDIO_STREAM_MOCK
#ifdef MEDIA_SFD_PVR_PLAYBACK_TEST
    assert(argc == 5 || argc == 6);
#elif defined(MEDIA_SFD_PLAYBACK_TEST)
    assert(argc == 5);
#else
    assert(argc == 3);
#endif
    size_t adx_bytes;
    uint8_t *adx = read_file(argv[2], &adx_bytes);
    static int16_t expected[FRAMES];
    reference(adx, adx_bytes, expected, FRAMES, 1);
    mock = (struct sfd_stream_mock) {.channels = 1, .expected = expected, .samples = FRAMES};
    uint8_t *movie = read_file(argv[1], &bytes);
#ifdef MEDIA_SFD_PLAYBACK_TEST
    stalled_video(movie, bytes, adx, adx_bytes);
    preoutput_vsync(movie, bytes, adx, adx_bytes, true);
    preoutput_vsync(movie, bytes, adx, adx_bytes, false);
    automatic_decode_clock(movie, bytes, adx, adx_bytes, ADAPTIVE_PTS);
    automatic_decode_clock(movie, bytes, adx, adx_bytes, ADAPTIVE_SPARSE_PTS);
    mock = (struct sfd_stream_mock) {.channels = 1, .expected = expected, .samples = FRAMES};
    checked_volume(movie, bytes, 8192);
    checked_volume(movie, bytes, 20480);
    audio_switch(movie, bytes);
    mock = (struct sfd_stream_mock) {.channels = 1, .expected = expected, .samples = FRAMES};
#endif
    free(adx);
#else
    (void)argc;
    (void)argv;
    assert(!snd_stream_init_ex(2, 32768));
    uint8_t *movie = read_file("/cd/av.sfd", &bytes);
#endif
#ifdef MEDIA_SFD_PLAYBACK_TEST
#ifdef MEDIA_SFD_PVR_PLAYBACK_TEST
    sfd_test_managed_playback(movie, bytes, KOSDEC_SFD_PICTURE_320X240);
    mock = (struct sfd_stream_mock) {.channels = 1, .expected = expected, .samples = FRAMES};
    if(argc == 6) {
        size_t alpha_bytes;
        uint8_t *alpha = read_file(argv[5], &alpha_bytes);
        sfd_test_managed_playback(alpha, alpha_bytes, KOSDEC_SFD_PICTURE_FULL_ALPHA);
        free(alpha);
        mock = (struct sfd_stream_mock) {.channels = 1, .expected = expected, .samples = FRAMES};
    }
#endif
    mixed_title(movie, bytes, FRAMES);
    free(movie);
    adx = read_file(argv[4], &adx_bytes);
    reference(adx, adx_bytes, expected, 5003, 1);
    mock = (struct sfd_stream_mock) {.channels = 1, .expected = expected, .samples = 5003};
    free(adx);
    movie = read_file(argv[3], &bytes);
    mixed_title(movie, bytes, 5003);
#else
    mixed_title(movie, bytes, 0);
#endif
    free(movie);
#ifdef MEDIA_SFD_AUDIO_STREAM_MOCK
#ifdef MEDIA_SFD_PLAYBACK_TEST
    managed_linked(argv, 0, 2);
    managed_linked(argv, 8191, 2);
    managed_linked(argv, 65536, 3);
#endif
    for(enum short_title_case i = SHORT_DRAIN; i <= SHORT_PAN_STAGE_UNSUPPORTED; ++i)
        short_title(i);
    puts("SFD STEREO GAIN PASS paired receipt, left-only and wrong right TL rejected, narrow ring preflight");
    puts("SFD CHECKED PAN PASS initial mono/stereo, serialized gain, deferred/partial/mismatched pan, close retry");
    puts("SFD STREAM PASS short stereo, failed prefill, stale lease, terminal retry and STOP retry");
#endif
    return 0;
}
