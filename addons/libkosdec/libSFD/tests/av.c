/* A mixed E0/C0 regression using a finite, generated source. */
#include <kosdec/sfd_audio.h>
#include <kosdec/sfd_workspace.h>
#include <kosdec/sfd_present.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef MEDIA_SFD_AV_DEVICE
#include "snd_retained_pcm.h"
#include <dc/sound/stream.h>
#include <errno.h>
#include <kos.h>
KOS_INIT_FLAGS(INIT_DEFAULT);
#endif

#define AUDIO_PTS ((UINT64_C(1) << 33) - 3001)
enum { PICTURES = 6, FRAMES = 22051, RATE = 44100 };
static const uint64_t due[PICTURES] = {1471, 2941, 4411, 5881, 0, 8821};

static uint8_t *read_file(const char *path, size_t *bytes) {
    FILE *file = fopen(path, "rb");
    assert(file && !fseek(file, 0, SEEK_END));
    long length = ftell(file);
    assert(length > 0 && length <= 1048576 && !fseek(file, 0, SEEK_SET));
    *bytes = (size_t)length;
    uint8_t *data = malloc(*bytes);
    assert(data && fread(data, 1, *bytes, file) == *bytes && !fclose(file));
    return data;
}

static uint32_t frame_hash(const struct kosdec_sfd_mpeg_frame *frame) {
    uint32_t hash = UINT32_C(2166136261);
    const uint8_t *planes[] = {frame->y, frame->cb, frame->cr};
    const size_t bytes[] = {320u * 240u, 160u * 120u, 160u * 120u};
    for(unsigned plane = 0; plane < 3; ++plane)
        for(size_t i = 0; i < bytes[plane]; ++i)
            hash = (hash ^ planes[plane][i]) * UINT32_C(16777619);
    return hash;
}

struct source_pcm {
    int16_t data[FRAMES];
    size_t count;
    bool done;
};

static void drain_codec(struct kosdec_sfd_audio *audio, struct source_pcm *pcm) {
    for(unsigned step = 0; !pcm->done; ++step) {
        assert(step <= FRAMES);
        int16_t group[64];
        struct kosdec_adx_joint_read_result result = kosdec_sfd_audio_read(audio, group, 32);
        assert(result.joint_status == KOSDEC_ADX_JOINT_OK && result.status <= KOSDEC_ADX_DONE &&
               result.frames <= FRAMES - pcm->count);
        if(result.frames) {
            struct kosdec_sfd_audio_info info;
            assert(kosdec_sfd_audio_get_info(audio, &info) == KOSDEC_ADX_DONE && info.adx.channels == 1);
            memcpy(pcm->data + pcm->count, group, result.frames * sizeof(*group));
            pcm->count += result.frames;
        }
        pcm->done = result.status == KOSDEC_ADX_DONE;
        if(result.status == KOSDEC_ADX_NEED_INPUT)
            break;
    }
}

static void admit_c0(struct kosdec_sfd_audio *audio, struct source_pcm *pcm,
    struct kosdec_sfd_packet packet) {
    while(packet.bytes) {
        size_t before = pcm->count;
        size_t used;
        assert(kosdec_sfd_audio_write(audio, &packet, &used) == KOSDEC_ADX_JOINT_OK);
        packet.offset += (uint16_t)used;
        packet.bytes -= used;
        packet.data += used;
        drain_codec(audio, pcm);
        assert(used || pcm->count != before);
    }
}

static void compare_pcm(const struct source_pcm *pcm, const char *path) {
    size_t bytes, in = 0, out = 0;
    uint8_t *reference = read_file(path, &bytes);
    struct kosdec_adx_decoder decoder;
    kosdec_adx_init(&decoder);
    for(unsigned calls = 0;; ++calls) {
        assert(calls <= FRAMES);
        int16_t group[32];
        struct kosdec_adx_result r = kosdec_adx_decode(&decoder, reference + in,
            bytes - in, group, 32, true);
        assert(r.status <= KOSDEC_ADX_DONE && r.frames <= FRAMES - out);
        assert(!memcmp(pcm->data + out, group, r.frames * sizeof(*group)));
        in += r.consumed;
        out += r.frames;
        if(r.status == KOSDEC_ADX_DONE)
            break;
    }
    assert(in == bytes && out == FRAMES);
    free(reference);
}

#ifdef MEDIA_SFD_LINKED_PROGRAM_TEST
static void check_linked_program(struct kosdec_sfd_player *title, struct source_pcm *pcm,
    const char *movie, const char *encoded_audio, const uint32_t hashes[PICTURES]) {
    size_t bytes;
    uint8_t *input = read_file(movie, &bytes);
    uint8_t ring[257], coded_audio[83];
    size_t audio_bytes = kosdec_sfd_audio_workspace_size();
    void *audio_state = malloc(audio_bytes);
    assert(audio_state);

    /* Pass the first padding boundary with part of the next pack in the
       same input window. Use deferred release and explicit EOF in turn. */
    for(unsigned sealed = 0; sealed < 2; ++sealed) {
        struct kosdec_adx_joint joint;
        assert(kosdec_adx_joint_ring_init(&joint, ring, sizeof(ring), 0) == KOSDEC_ADX_JOINT_OK);
        assert(kosdec_sfd_player_start_linked_program_joint(title, &joint) == KOSDEC_SFD_PLAYER_OK);
        assert(kosdec_sfd_player_set_audio_enabled(title, true));
        assert(!kosdec_sfd_player_release_linked_mpv(title));
        struct kosdec_sfd_audio *audio_decoder = kosdec_sfd_audio_init(audio_state, audio_bytes,
            coded_audio, sizeof(coded_audio));
        assert(audio_decoder);
        *pcm = (struct source_pcm){0};
        size_t position = 0, pictures = 0, segments = 0;

        for(size_t calls = 0;; ++calls) {
            assert(calls < 8 * bytes);
            union kosdec_sfd_player_output output = {0};
            enum kosdec_sfd_player_result result = kosdec_sfd_player_service(title, &output);
            if(result == KOSDEC_SFD_PLAYER_PROGRESS)
                continue;
            if(result == KOSDEC_SFD_PLAYER_DONE)
                break;
            if(result == KOSDEC_SFD_PLAYER_NEED_INPUT) {
                assert(position < 2 * bytes);
                size_t offer = 67;
                if(2 * bytes - position < offer)
                    offer = 2 * bytes - position;
                struct kosdec_adx_chunk chunk;
                assert(kosdec_adx_joint_get(&joint, KOSDEC_ADX_JOINT_FREE, offer, &chunk) ==
                       KOSDEC_ADX_JOINT_OK && chunk.bytes);
                for(size_t i = 0; i < chunk.bytes; ++i)
                    chunk.data[i] = input[(position + i) % bytes];
                position += chunk.bytes;
                assert(kosdec_adx_joint_put(&joint, &chunk) == KOSDEC_ADX_JOINT_OK);
                if(sealed && position == 2 * bytes)
                    assert(kosdec_adx_joint_finish(&joint) == KOSDEC_ADX_JOINT_OK);
                continue;
            }
            if(result == KOSDEC_SFD_PLAYER_SEGMENT_END) {
                assert(++segments <= 2 && pictures == segments * PICTURES);
                assert(output.video.y == NULL);
                assert(kosdec_sfd_player_release(title) == KOSDEC_SFD_PLAYER_INVALID);
                struct kosdec_sfd_audio_info info;
                assert(kosdec_sfd_audio_finish(audio_decoder) == KOSDEC_ADX_JOINT_OK);
                drain_codec(audio_decoder, pcm);
                assert(pcm->done && pcm->count == FRAMES);
                assert(kosdec_sfd_audio_get_info(audio_decoder, &info) == KOSDEC_ADX_DONE);
                assert(info.has_first_pts && info.first_pts == AUDIO_PTS);
                compare_pcm(pcm, encoded_audio);
                assert(kosdec_sfd_audio_close(audio_decoder) == KOSDEC_ADX_JOINT_OK);
                if(segments == 1) {
                    audio_decoder = kosdec_sfd_audio_init(audio_state, audio_bytes,
                        coded_audio, sizeof(coded_audio));
                    assert(audio_decoder);
                    *pcm = (struct source_pcm){0};
                    if(!sealed)
                        assert(kosdec_sfd_player_release_linked_program(title));
                }
                continue;
            }
            assert(segments < 2);
            if(result == KOSDEC_SFD_PLAYER_VIDEO) {
                size_t local_index = pictures % PICTURES;
                assert(output.video.index == pictures++ && frame_hash(&output.video) == hashes[local_index]);
                assert(output.video.timing.has_pts == (local_index != 4));
                if(local_index != 4)
                    assert(output.video.timing.pts == local_index * UINT64_C(3000));
            } else {
                assert(result == KOSDEC_SFD_PLAYER_AUDIO);
                admit_c0(audio_decoder, pcm, output.audio);
            }
            assert(kosdec_sfd_player_stop(title) == KOSDEC_SFD_PLAYER_BUSY);
            assert(kosdec_sfd_player_release(title) == KOSDEC_SFD_PLAYER_OK);
        }
        assert(position == 2 * bytes && segments == 2 && pictures == 2 * PICTURES);
        assert(kosdec_sfd_player_decoded_pictures(title) == pictures);
        assert(!kosdec_sfd_player_release_linked_program(title));
        assert(kosdec_adx_joint_close(&joint) == KOSDEC_ADX_JOINT_OK);
    }

    struct kosdec_adx_joint joint;
    assert(kosdec_adx_joint_memory_init(&joint, input, bytes - 1) == KOSDEC_ADX_JOINT_OK);
    assert(kosdec_adx_joint_finish(&joint) == KOSDEC_ADX_JOINT_OK);
    assert(kosdec_sfd_player_start_linked_program_joint(title, &joint) == KOSDEC_SFD_PLAYER_OK);
    for(size_t calls = 0;; ++calls) {
        assert(calls < bytes);
        union kosdec_sfd_player_output output;
        enum kosdec_sfd_player_result result = kosdec_sfd_player_service(title, &output);
        if(result == KOSDEC_SFD_PLAYER_ERROR)
            break;
        assert(result == KOSDEC_SFD_PLAYER_PROGRESS || result == KOSDEC_SFD_PLAYER_VIDEO ||
               result == KOSDEC_SFD_PLAYER_AUDIO);
        if(result != KOSDEC_SFD_PLAYER_PROGRESS)
            assert(kosdec_sfd_player_release(title) == KOSDEC_SFD_PLAYER_OK);
    }
    struct kosdec_sfd_player_info info;
    kosdec_sfd_player_get_info(title, &info);
    assert(info.demux_error == KOSDEC_SFD_DEMUX_TRUNCATED);
    assert(kosdec_sfd_player_stop(title) == KOSDEC_SFD_PLAYER_OK);
    assert(kosdec_adx_joint_close(&joint) == KOSDEC_ADX_JOINT_OK);
    free(audio_state);
    free(input);
    puts("SFD LINKED PROGRAM PASS two E0/C0 segments, raw clocks, checked loans and release");
}
#endif

static void check_time_before_first_picture(struct kosdec_sfd_player *title, bool audio) {
    size_t bytes = kosdec_sfd_present_workspace_size(1);
    void *mem = malloc(bytes);
    assert(mem);
    struct kosdec_sfd_present *p = kosdec_sfd_present_init(mem, bytes, 1);
    uint64_t count;
    uint32_t scale;
    if(audio) {
        assert(kosdec_sfd_present_bind_audio(p, 0, RATE));
        assert(kosdec_sfd_present_observe(p, true, 43));
        assert(kosdec_sfd_title_get_time(title, p, &count, &scale) && count == 43 && scale == RATE);
    } else {
        assert(kosdec_sfd_present_bind_vsync(p, 0, KOSDEC_SFD_VSYNC_PAL, 100));
        assert(kosdec_sfd_present_observe_vsync(p, true, 102));
        assert(kosdec_sfd_title_get_time(title, p, &count, &scale) && count == 0 && scale == 1);
    }
    free(mem);
}

static void decode_title(const struct kosdec_sfd_title_parts *parts, struct source_pcm *pcm,
    const char *movie, uint32_t hashes[PICTURES], bool audio_enabled) {
    size_t bytes;
    uint8_t *input = read_file(movie, &bytes);
    struct kosdec_sfd_player *title = parts->player;
    struct kosdec_sfd_present *present = parts->present;
    size_t audio_bytes = kosdec_sfd_audio_workspace_size();
    void *audio_state = audio_enabled ? malloc(audio_bytes) : NULL;
    uint8_t audio_ring[83];
    assert(!audio_enabled || audio_state);
    struct kosdec_sfd_audio *audio = audio_enabled ?
        kosdec_sfd_audio_init(audio_state, audio_bytes, audio_ring, sizeof(audio_ring)) : NULL;
    assert(title && (!audio_enabled || audio));
    enum kosdec_sfd_player_state state_read = KOSDEC_SFD_PLAYER_FAILED;
    assert(!kosdec_sfd_title_get_status(title, NULL, &state_read) &&
           state_read == KOSDEC_SFD_PLAYER_FAILED);
    assert(kosdec_sfd_title_get_status(title, present, &state_read) &&
           state_read == KOSDEC_SFD_PLAYER_STOPPED);
    uint64_t count = 19;
    uint32_t units = 19;
    assert(!kosdec_sfd_title_get_time(title, NULL, &count, &units) && count == 19 && units == 19);
    assert(kosdec_sfd_title_get_time(title, present, &count, &units) && !count && units == 1);
    assert(kosdec_sfd_player_start_memory(title, input, bytes) == KOSDEC_SFD_PLAYER_OK);
    assert(kosdec_sfd_title_get_time(title, present, &count, &units) && !count && units == 1);
    assert(kosdec_sfd_player_audio_enabled(title));
    assert(kosdec_sfd_player_set_audio_enabled(title, audio_enabled));
    check_time_before_first_picture(title, audio_enabled);
    assert(kosdec_sfd_title_get_status(title, present, &state_read) &&
           state_read == KOSDEC_SFD_PLAYER_PREPARING);

    unsigned staged = 0;
    bool staged_before_c0 = false;
    for(size_t step = 0;; ++step) {
        assert(step < bytes * 4);
        union kosdec_sfd_player_output output;
        enum kosdec_sfd_player_result result = kosdec_sfd_player_service(title, &output);
        if(result == KOSDEC_SFD_PLAYER_PROGRESS)
            continue;
        if(result == KOSDEC_SFD_PLAYER_DONE)
            break;
        if(result == KOSDEC_SFD_PLAYER_VIDEO) {
            assert(staged < PICTURES && output.video.index == staged);
            assert(output.video.timing.has_pts == (staged != 4));
            if(staged != 4)
                assert(output.video.timing.pts == staged * UINT64_C(3000));
            hashes[staged++] = frame_hash(&output.video);
            assert(kosdec_sfd_present_stage(present, &output.video) == KOSDEC_SFD_PRESENT_OK);
        } else {
            assert(result == KOSDEC_SFD_PLAYER_AUDIO && audio_enabled);
            if(!pcm->count && staged && !staged_before_c0) {
                staged_before_c0 = true;
                assert(kosdec_sfd_player_set_audio_enabled(title, false));
                assert(!kosdec_sfd_player_audio_enabled(title));
                assert(kosdec_sfd_player_set_audio_enabled(title, true));
            }
            admit_c0(audio, pcm, output.audio);
        }
        assert(kosdec_sfd_player_release(title) == KOSDEC_SFD_PLAYER_OK);
    }

    struct kosdec_sfd_audio_info info;
    assert(staged == PICTURES);
    assert(kosdec_sfd_title_get_status(title, present, &state_read) &&
           state_read == KOSDEC_SFD_PLAYER_PLAYING);
    if(audio_enabled) {
        assert(staged_before_c0);
        assert(kosdec_sfd_audio_finish(audio) == KOSDEC_ADX_JOINT_OK);
        drain_codec(audio, pcm);
        assert(pcm->done && pcm->count == FRAMES && kosdec_sfd_audio_get_info(audio, &info) == KOSDEC_ADX_DONE);
        assert(info.has_first_pts && info.first_pts == AUDIO_PTS &&
               info.adx.sample_rate == RATE && info.frames_decoded == FRAMES);
        assert(kosdec_sfd_present_bind_audio(present, info.first_pts, info.adx.sample_rate));
        assert(kosdec_sfd_audio_close(audio) == KOSDEC_ADX_JOINT_OK);
    } else {
        assert(!kosdec_sfd_player_set_audio_enabled(title, true));
        assert(!kosdec_sfd_player_audio_enabled(title));
        /* Check the title observer against a separate, empty field clock.
           Keep the actual queued presenter at the original VGA anchor. */
        size_t field_bytes = kosdec_sfd_present_workspace_size(1);
        void *field_mem = malloc(field_bytes);
        assert(field_mem);
        struct kosdec_sfd_present *field = kosdec_sfd_present_init(field_mem, field_bytes, 1);
        assert(field && kosdec_sfd_present_bind_vsync(field, 0, KOSDEC_SFD_VSYNC_NTSC, UINT32_MAX));
        assert(kosdec_sfd_present_observe_vsync(field, true, 2));
        assert(kosdec_sfd_title_get_time(title, field, &count, &units) && count == 3003 && units == 60000);
        assert(!kosdec_sfd_present_observe_vsync(field, false, 9));
        assert(kosdec_sfd_title_get_time(title, field, &count, &units) && count == 3003 && units == 60000);
        assert(kosdec_sfd_present_bind_vsync(present, 0, KOSDEC_SFD_VSYNC_VGA, 100));
        static const uint32_t fields[] = {0, 2, 4, 6, 6, 10};
        for(size_t i = 0; i < PICTURES; ++i) {
            struct kosdec_sfd_mpeg_frame frame;
            assert(!kosdec_sfd_present_observe(present, true, FRAMES));
            bool updated;
            assert(kosdec_sfd_present_vsync_pass(&present, 1, true, 100 + fields[i], NULL, &updated));
            assert(updated);
            assert(kosdec_sfd_present_pull(present, &frame) ==
                   (i == 4 ? KOSDEC_SFD_PRESENT_UNTIMED : KOSDEC_SFD_PRESENT_FRAME));
            assert(frame.index == i && frame_hash(&frame) == hashes[i]);
            assert(kosdec_sfd_title_get_status(title, present, &state_read) &&
                   state_read == KOSDEC_SFD_PLAYER_PLAYING);
            assert(kosdec_sfd_present_release(present) == KOSDEC_SFD_PRESENT_OK);
        }
        assert(kosdec_sfd_title_get_status(title, present, &state_read) &&
               state_read == KOSDEC_SFD_PLAYER_PLAYEND);
        assert(kosdec_sfd_title_stop(title, present) == KOSDEC_SFD_PLAYER_OK);
        assert(kosdec_sfd_title_stop(title, present) == KOSDEC_SFD_PLAYER_OK);
        assert(!kosdec_sfd_present_observe_vsync(present, true, 125));
        assert(kosdec_sfd_title_get_time(title, field, &count, &units) && !count && units == 1);
        free(field_mem);
    }
    assert(kosdec_sfd_player_stop(title) == KOSDEC_SFD_PLAYER_OK);
    assert(kosdec_sfd_title_get_time(title, present, &count, &units) && !count && units == 1);
    assert(kosdec_sfd_title_get_status(title, present, &state_read) &&
           state_read == KOSDEC_SFD_PLAYER_STOPPED);
    assert(kosdec_sfd_player_audio_enabled(title) == audio_enabled);
    assert(kosdec_sfd_player_set_audio_enabled(title, true));
    free(audio_state);
    free(input);
}

static void take_frame(struct kosdec_sfd_present *p, const struct kosdec_sfd_mpeg_frame *frame,
    unsigned index, const uint32_t hashes[PICTURES], uint64_t played) {
    assert(frame->index == index && frame_hash(frame) == hashes[index]);
    assert(played >= due[index]);
    printf("SFD AV frame=%u pts=%llu timed=%u due=%llu played=%llu\n", index,
           (unsigned long long)frame->timing.pts, frame->timing.has_pts,
           (unsigned long long)due[index], (unsigned long long)played);
    assert(kosdec_sfd_present_release(p) == KOSDEC_SFD_PRESENT_OK);
}

#ifndef MEDIA_SFD_AV_DEVICE
static void play_clock(struct kosdec_sfd_present *p, const uint32_t hashes[PICTURES]) {
    struct kosdec_sfd_mpeg_frame frame;
    assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_NO_CLOCK);
    uint64_t played = 0;
    for(unsigned index = 0; index < PICTURES; ++index) {
        if(due[index]) {
            assert(kosdec_sfd_present_observe(p, true, due[index] - 1));
            assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_EARLY);
            if(index == 2) {
                kosdec_sfd_present_pause(p, true);
                assert(!kosdec_sfd_present_observe(p, true, due[index] + 1));
                assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_PAUSED);
                kosdec_sfd_present_pause(p, false);
                assert(kosdec_sfd_present_pull(p, &frame) == KOSDEC_SFD_PRESENT_NO_CLOCK);
            }
            assert(kosdec_sfd_present_observe(p, true, due[index]));
            played = due[index];
        }
        assert(kosdec_sfd_present_pull(p, &frame) ==
               (index == 4 ? KOSDEC_SFD_PRESENT_UNTIMED : KOSDEC_SFD_PRESENT_FRAME));
        take_frame(p, &frame, index, hashes, played);
    }
}
#else
struct sound_source {
    const struct source_pcm *pcm;
    uint32_t sent;
};

static int fill(void *context, int16_t *out, uint32_t frames,
    snd_retained_pcm_span_t *spans, unsigned capacity) {
    struct sound_source *source = context;
    assert(capacity >= 2 && source->sent <= source->pcm->count);
    uint32_t real = (uint32_t)source->pcm->count - source->sent;
    if(real > frames)
        real = frames;
    unsigned n = 0;
    if(real) {
        memcpy(out, source->pcm->data + source->sent, real * sizeof(*out));
        spans[n++] = (snd_retained_pcm_span_t) {
            .generation = 1, .first_frame = source->sent, .frames = real,
            .kind = SND_RETAINED_PCM_SOURCE
        };
        source->sent += real;
    }
    if(real < frames)
        spans[n++] = (snd_retained_pcm_span_t) {
            .frames = frames - real, .kind = SND_RETAINED_PCM_TERMINAL_SILENCE
        };
    return (int)n;
}

static bool poll_output(snd_retained_pcm_t *sound, struct sound_source *source,
    struct kosdec_sfd_present *p, const uint32_t hashes[PICTURES]) {
    snd_retained_pcm_snapshot_t start;
    if(snd_retained_pcm_query(sound, 1, &start) < 0 || !start.valid)
        return false;
    const uint64_t deadline = timer_ms_gettime64() + 6000;
    bool sealed = false;
    unsigned next = 0;
    while(timer_ms_gettime64() < deadline) {
        if(snd_retained_pcm_poll(sound) < 0) {
            if(errno != EAGAIN)
                return false;
            thd_sleep(1);
            continue;
        }
        if(!sealed && source->sent == FRAMES) {
            if(snd_retained_pcm_seal(sound, 1, FRAMES) < 0)
                return false;
            sealed = true;
        }
        snd_retained_pcm_snapshot_t clock;
        if(snd_retained_pcm_query(sound, 1, &clock) < 0)
            return false;
        if(clock.epoch != start.epoch || clock.session != start.session ||
           clock.generation != start.generation || clock.first_error ||
           clock.software_stopped || clock.source_frames > FRAMES)
            return false;
        bool observed = kosdec_sfd_present_observe(p, clock.valid, clock.source_frames);
        if(clock.valid && !observed)
            return false;
        if(observed) {
            struct kosdec_sfd_mpeg_frame frame;
            enum kosdec_sfd_present_result result = kosdec_sfd_present_pull(p, &frame);
            if(result == KOSDEC_SFD_PRESENT_FRAME || result == KOSDEC_SFD_PRESENT_UNTIMED) {
                assert(next < PICTURES && (result == KOSDEC_SFD_PRESENT_UNTIMED) == (next == 4));
                take_frame(p, &frame, next++, hashes, clock.source_frames);
            }
            if(next == PICTURES && clock.source_output_end && clock.source_frames == FRAMES)
                return true;
        }
        thd_sleep(1);
    }
    return false;
}

static void play_device(struct kosdec_sfd_present *p, const struct source_pcm *pcm,
    const uint32_t hashes[PICTURES]) {
    struct sound_source source = {.pcm = pcm};
    snd_retained_pcm_t *sound = NULL;
    assert(!snd_stream_init_ex(2, 32768));
    assert(!snd_retained_pcm_open(&sound, 1, RATE, 8192, fill, &source));
    bool passed = !snd_retained_pcm_start(sound) && poll_output(sound, &source, p, hashes);
    assert(!snd_retained_pcm_stop(sound, 2000));
    assert(passed);
}
#endif

static void check_destroy(struct kosdec_sfd_title_parts *parts,
    const struct kosdec_sfd_title_storage *area, const struct kosdec_sfd_title_config *config,
    const char *movie) {
    assert(kosdec_sfd_title_destroy(parts) == KOSDEC_SFD_PLAYER_OK);
    assert(!parts->player && !parts->present);
    assert(kosdec_sfd_title_destroy(parts) == KOSDEC_SFD_PLAYER_OK);
    assert(kosdec_sfd_title_init(area, config, NULL, parts));

    size_t bytes;
    uint8_t *input = read_file(movie, &bytes);
    assert(kosdec_sfd_player_start_memory(parts->player, input, bytes) == KOSDEC_SFD_PLAYER_OK);
    union kosdec_sfd_player_output output;
    for(size_t i = 0;; ++i) {
        assert(i < bytes);
        enum kosdec_sfd_player_result result = kosdec_sfd_player_service(parts->player, &output);
        if(result == KOSDEC_SFD_PLAYER_VIDEO)
            break;
        if(result == KOSDEC_SFD_PLAYER_AUDIO)
            assert(kosdec_sfd_player_release(parts->player) == KOSDEC_SFD_PLAYER_OK);
        else
            assert(result == KOSDEC_SFD_PLAYER_PROGRESS);
    }
    assert(kosdec_sfd_present_set_immediate(parts->present));
    assert(kosdec_sfd_present_stage(parts->present, &output.video) == KOSDEC_SFD_PRESENT_OK);
    struct kosdec_sfd_mpeg_frame picture;
    enum kosdec_sfd_present_result pull = kosdec_sfd_present_pull(parts->present, &picture);
    assert(pull == KOSDEC_SFD_PRESENT_FRAME || pull == KOSDEC_SFD_PRESENT_UNTIMED);
    uint32_t pixels = frame_hash(&picture);
    assert(kosdec_sfd_title_destroy(parts) == KOSDEC_SFD_PLAYER_BUSY);
    assert(frame_hash(&picture) == pixels);
    assert(kosdec_sfd_player_start_memory(parts->player, input, bytes) == KOSDEC_SFD_PLAYER_BUSY);
    assert(kosdec_sfd_present_release(parts->present) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_title_destroy(parts) == KOSDEC_SFD_PLAYER_BUSY);
    enum kosdec_sfd_player_state state;
    assert(kosdec_sfd_title_get_status(parts->player, parts->present, &state) &&
           state == KOSDEC_SFD_PLAYER_STOPPING);
    assert(kosdec_sfd_player_release(parts->player) == KOSDEC_SFD_PLAYER_OK);
    assert(kosdec_sfd_player_service(parts->player, &output) == KOSDEC_SFD_PLAYER_BUSY);
    assert(kosdec_sfd_title_destroy(parts) == KOSDEC_SFD_PLAYER_OK);
    assert(!parts->player && !parts->present);
    free(input);
    puts("SFD DESTROY PASS held picture, decoder loan, fenced restart and fresh creation");
}

int main(int argc, char **argv) {
#ifdef __DREAMCAST__
    (void)argc;
    (void)argv;
    const char *movie = "/cd/av.sfd", *audio = "/cd/av.adx";
#else
    assert(argc == 3);
    const char *movie = argv[1], *audio = argv[2];
#endif
    const struct kosdec_sfd_title_config config = {
        .video_coded_bytes = 32768, .picture_slots = PICTURES, .expose_audio = true
    };
    struct kosdec_sfd_workspace_requirements work;
    assert(kosdec_sfd_title_measure(&config, &work));
    assert(!work.decoder_bytes && !work.decoder_alignment && !(work.bytes % work.alignment));

    struct kosdec_sfd_title_config invalid = config;
    struct kosdec_sfd_workspace_requirements rejected = {.bytes = 97};
    invalid.video_coded_bytes = 139;
    assert(!kosdec_sfd_title_measure(&invalid, &rejected) && rejected.bytes == 97);
    invalid = config;
    invalid.surface_points = 3;
    assert(!kosdec_sfd_title_measure(&invalid, &rejected) && rejected.bytes == 97);
    invalid = config;
    invalid.input_queue_bytes = SIZE_MAX;
    assert(!kosdec_sfd_title_measure(&invalid, &rejected) && rejected.bytes == 97);

    uint8_t *storage = malloc(work.bytes + 1);
    struct source_pcm *pcm = calloc(1, sizeof(*pcm));
    assert(storage && pcm);
    struct kosdec_sfd_title_storage area = {.memory = storage, .bytes = work.bytes - 1};
    struct kosdec_sfd_title_parts parts = {0};
    assert(!kosdec_sfd_title_init(&area, &config, NULL, &parts) && !parts.player && !parts.present);
    area.memory = storage + 1;
    area.bytes = work.bytes;
    assert(!kosdec_sfd_title_init(&area, &config, NULL, &parts) && !parts.player && !parts.present);
    area.memory = storage;
    assert(kosdec_sfd_title_init(&area, &config, NULL, &parts));
    uint32_t hashes[PICTURES];
    decode_title(&parts, pcm, movie, hashes, true);
    compare_pcm(pcm, audio);
#ifdef MEDIA_SFD_AV_DEVICE
    play_device(parts.present, pcm, hashes);
#else
    play_clock(parts.present, hashes);
    assert(!kosdec_sfd_present_queued(parts.present));
    assert(kosdec_sfd_title_init(&area, &config, NULL, &parts));
    uint32_t muted_hashes[PICTURES];
    decode_title(&parts, pcm, movie, muted_hashes, false);
    assert(!memcmp(muted_hashes, hashes, sizeof(hashes)));
    puts("SFD AUDIO SWITCH PASS discarded C0, six unchanged VSync pictures, checked re-enable");
    puts("SFD TITLE STATUS PASS video EOF with queued and borrowed pictures, PLAYEND, STOPPED");
#endif
    assert(!kosdec_sfd_present_queued(parts.present));
    puts("SFD WORKSPACE PASS exact video arena, malformed capacities, reuse and six decoded pictures");
#ifdef MEDIA_SFD_LINKED_PROGRAM_TEST
    check_linked_program(parts.player, pcm, movie, audio, hashes);
#endif
    check_destroy(&parts, &area, &config, movie);
    free(pcm);
    free(storage);
    puts("SFD AV PASS reordered pictures, exact C0 PCM and audio deadlines");
    return 0;
}
