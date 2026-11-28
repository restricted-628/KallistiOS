#include <kosdec/sfd_player.h>
#include "../src/title_internal.h"
#ifdef MEDIA_SFD_JOINT_TEST
#include <kosdec/adx_joint.h>
#include <errno.h>
#endif
#ifdef MEDIA_SFD_DISC_TEST
#include <kosdec/sfd_disc_file.h>
#include <errno.h>
#ifdef __DREAMCAST__
#include <kos/thread.h>
#else
#include "disc_mock.h"
#include "../src/player_file_internal.h"
#endif
#endif
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(test) do { \
    if(!(test)) { fprintf(stderr, "SFD-PLAYER FAIL line=%d %s\n", __LINE__, #test); exit(1); } \
} while(0)

static void *workspace(size_t bytes, size_t alignment) {
    void *p = aligned_alloc(alignment, (bytes + alignment - 1) / alignment * alignment);
    CHECK(p);
    return p;
}

static void check_decode_pool(const struct kosdec_sfd_player *player, size_t expected, bool end) {
    size_t pictures = SIZE_MAX;
    bool drained = !end;
    CHECK(kosdec_sfd_player_get_decode_pool(player, &pictures, &drained));
    CHECK(pictures == expected && drained == end);
}

static uint8_t *read_file(const char *path, size_t *bytes) {
    FILE *file = fopen(path, "rb");
    CHECK(file && !fseek(file, 0, SEEK_END));
    long size = ftell(file);
    CHECK(size > 0 && size <= (long)KOSDEC_SFD_MAX_BYTES && !fseek(file, 0, SEEK_SET));
    uint8_t *data = malloc((size_t)size);
    CHECK(data && fread(data, 1, (size_t)size, file) == (size_t)size && !fclose(file));
    *bytes = (size_t)size;
    return data;
}

static uint64_t hash_bytes(uint64_t hash, const uint8_t *p, size_t bytes) {
    for(size_t i = 0; i < bytes; ++i)
        hash = (hash ^ p[i]) * UINT64_C(1099511628211);
    return hash;
}

static int reference_frame(const uint8_t *pixels, size_t index, void *context) {
    uint64_t *frames = context;
    frames[index] = hash_bytes(0, pixels, KOSDEC_SFD_MPEG_FRAME_BYTES);
    return 0;
}

struct fixture {
    const uint8_t *input;
    size_t bytes, count;
    uint64_t *frames;
    const struct kosdec_sfd_mpeg_timing *timing;
    bool skip_before, skip_empty_b, use_coded_time;
    uint64_t cutoff;
    size_t skipped, adaptive_after, adaptive_suspend_after;
    unsigned adaptive_limit;
    const char *file;
#ifdef MEDIA_SFD_DISC_TEST
    struct kosdec_sfd_disc_file *disc;
#endif
#ifdef MEDIA_SFD_JOINT_TEST
    struct kosdec_adx_joint *joint;
    bool joint_ring;
#endif
};

static void push(struct kosdec_sfd_player *p, const struct fixture *f,
    size_t *sent, bool *sealed, bool *full) {
    if(*sealed)
        return;
    size_t offer = f->bytes - *sent;
    if(offer > 653)
        offer = 653;
    struct kosdec_sfd_player_info before, after;
    kosdec_sfd_player_get_info(p, &before);
    size_t used;
    enum kosdec_sfd_player_result result = kosdec_sfd_player_write(p,
        f->input + *sent, offer, &used);
    CHECK(result == KOSDEC_SFD_PLAYER_OK || result == KOSDEC_SFD_PLAYER_FULL);
    CHECK(used == (before.input_room < offer ? before.input_room : offer));
    kosdec_sfd_player_get_info(p, &after);
    CHECK(after.input_room + used == before.input_room);
    CHECK(after.input_queued == before.input_queued + used);
    if(result == KOSDEC_SFD_PLAYER_FULL) {
        CHECK(used < offer);
        *full = true;
    } else {
        CHECK(used == offer);
    }
    *sent += used;
    if(*sent == f->bytes) {
        CHECK(kosdec_sfd_player_finish_input(p) == KOSDEC_SFD_PLAYER_OK);
        CHECK(kosdec_sfd_player_write(p, f->input, 1, &used) == KOSDEC_SFD_PLAYER_INVALID && !used);
        *sealed = true;
    }
}

struct output_totals {
    size_t audio_packets, audio_bytes;
    uint64_t audio_hash;
};

enum { PUSH_RING_BYTES = 977 };

#ifdef MEDIA_SFD_JOINT_TEST
static void supply_joint(struct kosdec_adx_joint *joint, const struct fixture *f,
    size_t *sent) {
    size_t request = f->bytes - *sent;
    if(request > 653)
        request = 653;
    struct kosdec_adx_chunk free_chunk;
    CHECK(kosdec_adx_joint_get(joint, KOSDEC_ADX_JOINT_FREE, request,
          &free_chunk) == KOSDEC_ADX_JOINT_OK);
    if(free_chunk.bytes) {
        memcpy(free_chunk.data, f->input + *sent, free_chunk.bytes);
        CHECK(kosdec_adx_joint_put(joint, &free_chunk) == KOSDEC_ADX_JOINT_OK);
        *sent += free_chunk.bytes;
    }
}
#endif

static struct output_totals play(struct kosdec_sfd_player *p, const struct fixture *f,
    bool streaming, bool audio_enabled) {
    enum kosdec_sfd_player_result start =
#ifdef MEDIA_SFD_JOINT_TEST
        f->joint ? kosdec_sfd_player_start_joint(p, f->joint) :
#endif
#ifdef MEDIA_SFD_DISC_TEST
        f->disc ? kosdec_sfd_player_start_disc_file(p, f->disc, f->file) :
#endif
        f->file ? kosdec_sfd_player_start_file(p, f->file) :
        streaming ? kosdec_sfd_player_start_stream(p) :
        kosdec_sfd_player_start_memory(p, f->input, f->bytes);
    CHECK(start == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_skipped_pictures(p) == 0);
    if(f->use_coded_time)
        CHECK(sfd_player_set_clock_skip(p, false, 0));
    if(f->adaptive_limit && !f->adaptive_after)
        CHECK(kosdec_sfd_player_set_adaptive_skip(p, true, f->cutoff, f->adaptive_limit));
    if(f->skip_empty_b)
        CHECK(kosdec_sfd_player_set_skip_empty_b(p, true));
    if(f->skip_before) {
        CHECK(kosdec_sfd_player_set_skip_before_pts(p, true, f->cutoff));
        CHECK(!kosdec_sfd_player_set_skip_before_pts(p, true, UINT64_C(1) << 33));
    }
    struct kosdec_sfd_player_info info;
    union kosdec_sfd_player_output output;
    kosdec_sfd_player_get_info(p, &info);
    CHECK(info.state == KOSDEC_SFD_PLAYER_PREPARING && !info.paused && !info.video_frames);
    CHECK(kosdec_sfd_player_decoded_pictures(p) == 0);
    CHECK(!kosdec_sfd_player_pending_pictures(p));
    check_decode_pool(p, 0, false);
    CHECK(info.input_room == (streaming ? PUSH_RING_BYTES : 0));
    if(streaming)
        CHECK(kosdec_sfd_player_service(p, &output) == KOSDEC_SFD_PLAYER_NEED_INPUT);

    CHECK(kosdec_sfd_player_pause(p, true) == KOSDEC_SFD_PLAYER_OK);
    size_t sent = 0, frames = 0, audio_offset = 0, decoded = 0, skipped = 0;
    bool sealed = false, full = false;
    if(streaming) {
        push(p, f, &sent, &sealed, &full);
        push(p, f, &sent, &sealed, &full);
    }
    size_t queued = f->file ? 0 : streaming ? sent : f->bytes;
#ifdef MEDIA_SFD_JOINT_TEST
    if(f->joint)
        queued = 0;
#endif
    CHECK(kosdec_sfd_player_service(p, &output) == KOSDEC_SFD_PLAYER_PAUSED);
    CHECK(kosdec_sfd_player_skipped_pictures(p) == 0);
    kosdec_sfd_player_get_info(p, &info);
    CHECK(info.state == KOSDEC_SFD_PLAYER_PREPARING && info.paused &&
          !info.video_frames && info.input_queued == queued);
    CHECK(info.input_room == (streaming ? PUSH_RING_BYTES - queued : 0));
    CHECK(kosdec_sfd_player_pause(p, false) == KOSDEC_SFD_PLAYER_OK);

    struct output_totals totals = {0};
    for(size_t step = 0;; ++step) {
        CHECK(step < f->bytes * 4);
        if(streaming)
            push(p, f, &sent, &sealed, &full);
#ifdef MEDIA_SFD_JOINT_TEST
        if(f->joint_ring)
            supply_joint(f->joint, f, &sent);
#endif
        enum kosdec_sfd_player_result result = kosdec_sfd_player_service(p, &output);
        size_t count = kosdec_sfd_player_decoded_pictures(p);
        CHECK(count >= decoded && count <= f->count);
        CHECK(kosdec_sfd_player_decoded_pictures(p) == count);
        decoded = count;
        count = kosdec_sfd_player_skipped_pictures(p);
        CHECK(count >= skipped && count <= f->skipped);
        skipped = count;
        if(result == KOSDEC_SFD_PLAYER_DONE)
            break;
        if(result == KOSDEC_SFD_PLAYER_PROGRESS || result == KOSDEC_SFD_PLAYER_NEED_INPUT) {
#ifdef MEDIA_SFD_JOINT_TEST
            if(result == KOSDEC_SFD_PLAYER_NEED_INPUT && f->joint_ring) {
                CHECK(!sealed);
                if(sent == f->bytes) {
                    CHECK(kosdec_adx_joint_finish(f->joint) == KOSDEC_ADX_JOINT_OK);
                    sealed = true;
                }
                continue;
            }
#endif
            if(result == KOSDEC_SFD_PLAYER_NEED_INPUT) {
                CHECK(f->file || (streaming && !sealed));
#if defined(MEDIA_SFD_DISC_TEST) && defined(__DREAMCAST__)
                if(f->disc)
                    thd_pass();
#endif
            }
            continue;
        }

        if(result != KOSDEC_SFD_PLAYER_AUDIO && result != KOSDEC_SFD_PLAYER_VIDEO) {
            kosdec_sfd_player_get_info(p, &info);
            fprintf(stderr, "SFD-PLAYER state=%d source=%d demux=%d picture=%d queued=%zu frames=%zu\n",
                    info.state, info.source_error, info.demux_error, info.picture_error,
                    info.input_queued, info.video_frames);
        }
        CHECK(result == KOSDEC_SFD_PLAYER_AUDIO || result == KOSDEC_SFD_PLAYER_VIDEO);
        union kosdec_sfd_player_output blocked;
        CHECK(kosdec_sfd_player_service(p, &blocked) == KOSDEC_SFD_PLAYER_BUSY);
        CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_BUSY);
        CHECK(kosdec_sfd_player_start_memory(p, f->input, f->bytes) == KOSDEC_SFD_PLAYER_BUSY);
        CHECK(kosdec_sfd_player_skipped_pictures(p) == skipped);
        if(f->file)
            CHECK(kosdec_sfd_player_start_file(p, f->file) == KOSDEC_SFD_PLAYER_BUSY);
        if(result == KOSDEC_SFD_PLAYER_AUDIO) {
            CHECK(audio_enabled && output.audio.stream_id == 0xc0);
            CHECK(output.audio.offset == audio_offset);
            CHECK(audio_offset + output.audio.bytes <= output.audio.payload_bytes);
            uint64_t held = hash_bytes(0, output.audio.data, output.audio.bytes);
            if(streaming)
                push(p, f, &sent, &sealed, &full);
            CHECK(held == hash_bytes(0, output.audio.data, output.audio.bytes));
            audio_offset += output.audio.bytes;
            totals.audio_bytes += output.audio.bytes;
            totals.audio_hash = hash_bytes(totals.audio_hash, output.audio.data, output.audio.bytes);
            if(audio_offset == output.audio.payload_bytes) {
                ++totals.audio_packets;
                audio_offset = 0;
            }
        } else {
            CHECK(frames < f->count && output.video.index == frames);
            if(f->timing) {
                const struct kosdec_sfd_mpeg_timing *want = &f->timing[frames];
                const struct kosdec_sfd_mpeg_timing *actual = &output.video.timing;
                CHECK(actual->has_pts == want->has_pts && actual->has_dts == want->has_dts);
                CHECK(actual->pts == want->pts && actual->dts == want->dts);
            }
            uint64_t hash = hash_bytes(0, output.video.y, 320u * 240u);
            hash = hash_bytes(hash, output.video.cb, 160u * 120u);
            hash = hash_bytes(hash, output.video.cr, 160u * 120u);
            CHECK(hash == f->frames[frames++]);
            if(f->adaptive_limit && frames == f->adaptive_after) {
                CHECK(!kosdec_sfd_player_set_adaptive_skip(p, true, UINT64_C(1) << 33, f->adaptive_limit));
                CHECK(kosdec_sfd_player_set_adaptive_skip(p, true, f->cutoff, f->adaptive_limit));
            }
            if(f->adaptive_limit && frames == f->adaptive_suspend_after)
                CHECK(kosdec_sfd_player_set_adaptive_skip(p, false, 0, 0));
            kosdec_sfd_player_get_info(p, &info);
            CHECK(info.video_frames == frames && info.state == KOSDEC_SFD_PLAYER_PLAYING);
            CHECK(decoded >= frames);
            if(frames == 1) {
                CHECK(decoded == 2 && kosdec_sfd_player_pending_pictures(p) == 2);
                check_decode_pool(p, 2, false);
                CHECK(kosdec_sfd_player_pause(p, true) == KOSDEC_SFD_PLAYER_OK);
            }
        }
        kosdec_sfd_player_get_info(p, &info);
        size_t room_before_release = info.input_room, queued_before_release = info.input_queued;
        size_t released = result == KOSDEC_SFD_PLAYER_AUDIO ? output.audio.bytes : 0;
        size_t pending = kosdec_sfd_player_pending_pictures(p);
        if(result == KOSDEC_SFD_PLAYER_VIDEO && frames == f->count)
            check_decode_pool(p, 1, false);
        CHECK(kosdec_sfd_player_release(p) == KOSDEC_SFD_PLAYER_OK);
        CHECK(pending == kosdec_sfd_player_pending_pictures(p) + (result == KOSDEC_SFD_PLAYER_VIDEO));
        kosdec_sfd_player_get_info(p, &info);
        CHECK(info.input_queued + released == queued_before_release);
        CHECK(info.input_room == room_before_release + (streaming ? released : 0));
        if(result == KOSDEC_SFD_PLAYER_VIDEO && frames == 1) {
            check_decode_pool(p, 1, false);
            CHECK(kosdec_sfd_player_service(p, &blocked) == KOSDEC_SFD_PLAYER_PAUSED);
            kosdec_sfd_player_get_info(p, &info);
            CHECK(info.video_frames == 1 && info.paused);
            CHECK(kosdec_sfd_player_decoded_pictures(p) == decoded);
            CHECK(kosdec_sfd_player_skipped_pictures(p) == skipped);
            CHECK(kosdec_sfd_player_pause(p, false) == KOSDEC_SFD_PLAYER_OK);
        }
    }
    kosdec_sfd_player_get_info(p, &info);
    CHECK(info.state == KOSDEC_SFD_PLAYER_PLAYEND && info.video_frames == f->count &&
          !info.input_queued && !audio_offset && frames == f->count);
    CHECK(decoded == f->count && kosdec_sfd_player_decoded_pictures(p) == decoded);
    CHECK(skipped == f->skipped && kosdec_sfd_player_skipped_pictures(p) == skipped);
    CHECK(!kosdec_sfd_player_pending_pictures(p));
    check_decode_pool(p, 0, true);
    CHECK(info.input_room == (streaming ? PUSH_RING_BYTES : 0));
    CHECK(!streaming || (full && sealed && sent == f->bytes));
#ifdef MEDIA_SFD_JOINT_TEST
    CHECK(!f->joint_ring || (sealed && sent == f->bytes));
#endif
    CHECK(kosdec_sfd_player_service(p, &output) == KOSDEC_SFD_PLAYER_DONE);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    kosdec_sfd_player_get_info(p, &info);
    CHECK(info.state == KOSDEC_SFD_PLAYER_STOPPED && !info.video_frames &&
          !info.input_queued && !info.input_room);
    CHECK(!kosdec_sfd_player_pending_pictures(p));
    check_decode_pool(p, 0, false);
    CHECK(kosdec_sfd_player_decoded_pictures(p) == f->count);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_decoded_pictures(p) == f->count);
    CHECK(kosdec_sfd_player_skipped_pictures(p) == f->skipped);
    CHECK(!kosdec_sfd_player_set_skip_before_pts(p, true, 0));
    return totals;
}

static void emit_time(uint8_t *out, unsigned tag, uint64_t ticks) {
    out[0] = (tag << 4) | (((ticks >> 30) & 7) << 1) | 1;
    out[1] = ticks >> 22;
    out[2] = (((ticks >> 15) & 127) << 1) | 1;
    out[3] = ticks >> 7;
    out[4] = ((ticks & 127) << 1) | 1;
}

static uint8_t *emit_video(uint8_t *out, const uint8_t *es,
    size_t first, size_t end, unsigned flags, uint64_t pts, uint64_t dts) {
    size_t payload = end - first;
    size_t header = flags == 3 ? 10 : flags == 2 ? 5 : 1;
    size_t length = header + payload;
    CHECK(length <= UINT16_MAX);
    memcpy(out, "\0\0\1\xe0", 4);
    out[4] = length >> 8;
    out[5] = length;
    if(flags) {
        emit_time(out + 6, flags, pts);
        if(flags == 3)
            emit_time(out + 11, 1, dts);
    } else {
        out[6] = 0x0f;
    }
    memcpy(out + 6 + header, es + first, payload);
    return out + 6 + length;
}

/* First and last macroblocks use a single prediction direction and
   zero horizontal/vertical motion. Nine escapes plus increment two
   place the second macroblock at address 299 in the 20x15 picture. */
static uint8_t *emit_empty_b(uint8_t *out, const uint8_t *header,
    bool forward, bool last, uint64_t pts) {
    static const uint8_t forward_slice[] = {
        0, 0, 1, 1, 0x42, 0x58, 0x08, 0x01, 0x00, 0x20,
        0x04, 0x00, 0x80, 0x10, 0x02, 0x00, 0x40, 0x08, 0x65, 0x80
    };
    static const uint8_t backward_slice[] = {
        0, 0, 1, 1, 0x42, 0xb0, 0x10, 0x02, 0x00, 0x40,
        0x08, 0x01, 0x00, 0x20, 0x04, 0x00, 0x80, 0x10, 0xd6
    };
    uint8_t coded[9 + sizeof(forward_slice) + 4];
    size_t slice_bytes = forward ? sizeof(forward_slice) : sizeof(backward_slice);
    CHECK(!memcmp(header + 9, "\0\0\1\1", 4));
    memcpy(coded, header, 9);
    memcpy(coded + 9, forward ? forward_slice : backward_slice, slice_bytes);
    size_t bytes = 9 + slice_bytes;
    if(last) {
        memcpy(coded + bytes, "\0\0\1\xb7", 4);
        bytes += 4;
    }
    return emit_video(out, coded, 0, bytes, 2, pts, 0);
}

static void check_empty_b(struct kosdec_sfd_player *p, struct fixture f,
    const uint8_t *video, size_t bytes, const size_t *start,
    uint8_t *program, size_t header_bytes) {
    const uint64_t t[] = {0, 3000, 3000, 9000, 12000, 15000};
    const uint64_t original[] = {f.frames[0], f.frames[3], f.frames[2],
        f.frames[3], f.frames[3], f.frames[5]};
    const struct kosdec_sfd_mpeg_timing time[] = {
        {.has_pts = true, .pts = t[0]}, {.has_pts = true, .pts = t[1]},
        {.has_pts = true, .pts = t[2]}, {.has_pts = true, .pts = t[3]},
        {.has_pts = true, .pts = t[4]}, {.has_pts = true, .pts = t[5]},
    };
    uint8_t *out = program + header_bytes;
    out = emit_video(out, video, 0, start[1], 2, t[0], 0);
    out = emit_video(out, video, start[1], start[2], 2, t[3], 0);
    out = emit_empty_b(out, video + start[2], false, false, t[1]);
    out = emit_video(out, video, start[3], start[4], 2, t[2], 0);
    out = emit_video(out, video, start[4], start[5], 2, t[5], 0);
    CHECK(!memcmp(video + bytes - 4, "\0\0\1\xb7", 4));
    out = emit_empty_b(out, video + start[5], true, true, t[4]);
    memcpy(out, "\0\0\1\xb9", 4);
    size_t used = out + 4 - program;
    size_t padded = (used + 2047) / 2048 * 2048;
    memset(program + used, 0xff, padded - used);

    uint64_t full_hashes[] = {original[0], original[1], original[2],
        original[3], original[4], original[5]};
    struct fixture uncut = {.input = program, .bytes = padded, .count = 6,
        .frames = full_hashes, .timing = time};
    CHECK(!kosdec_sfd_player_set_skip_empty_b(p, true));
    play(p, &uncut, false, false);

    uint64_t retained[] = {original[0], original[2], original[3], original[5]};
    const struct kosdec_sfd_mpeg_timing retained_time[] = {time[0], time[2], time[3], time[5]};
    struct fixture cut = uncut;
    cut.frames = retained;
    cut.timing = retained_time;
    cut.count = 4;
    cut.skipped = 2;
    cut.skip_empty_b = true;
    play(p, &cut, false, false);
    play(p, &cut, true, false);
    play(p, &uncut, true, false);
    puts("SFD-PLAYER EMPTY B PASS two prediction directions, equal PTS control, drain and fresh-source reset");
}

static size_t finish_program(uint8_t *program, uint8_t *end) {
    memcpy(end, "\0\0\1\xb9", 4);
    size_t used = end + 4 - program;
    size_t padded = (used + 2047) / 2048 * 2048;
    memset(program + used, 0xff, padded - used);
    return padded;
}

static void check_adaptive(struct kosdec_sfd_player *p, const struct fixture *f,
    const uint8_t *video, size_t bytes, const size_t *start,
    const uint8_t *header, size_t header_bytes) {
    const unsigned order[] = {0, 3, 1, 2, 5, 4};
    uint8_t *program = malloc(3 * bytes + 4096);
    uint8_t *recovery = malloc(start[1]);
    CHECK(program && recovery && bytes > 4 && !memcmp(video + bytes - 4, "\0\0\1\xb7", 4));
    memcpy(program, header, header_bytes);
    memcpy(recovery, video, start[1]);
    size_t gop = 0;
    while(gop + 8 <= start[0] && memcmp(recovery + gop, "\0\0\1\xb8", 4))
        ++gop;
    CHECK(gop + 8 <= start[0]);

    uint64_t hashes[11];
    struct kosdec_sfd_mpeg_timing times[11];
    struct fixture adaptive = {.input = program, .frames = hashes, .timing = times,
        .adaptive_limit = 1, .adaptive_after = 1, .cutoff = 7000, .count = 5, .skipped = 1};
    uint8_t *out = program + header_bytes;
    for(unsigned i = 0; i < 6; ++i)
        out = emit_video(out, video, i ? start[i] : 0, i == 5 ? bytes : start[i + 1],
            2, 3000u * order[i], 0);
    adaptive.bytes = finish_program(program, out);
    for(unsigned i = 0; i < 5; ++i) {
        unsigned picture = i ? i + 1 : 0;
        hashes[i] = f->frames[picture];
        times[i] = (struct kosdec_sfd_mpeg_timing){.has_pts = true, .pts = 3000u * picture};
    }
    /* B1 and B2 are both late, but the spent budget retains B2. PTS 12000
       is the cutoff control in a second run with the cutoff moved to it. */
    play(p, &adaptive, true, false);
    adaptive.cutoff = 12000;
    play(p, &adaptive, false, false);

    adaptive.adaptive_after = 3;
    adaptive.adaptive_suspend_after = 4;
    adaptive.cutoff = 16000;
    for(unsigned closed = 0; closed < 2; ++closed) {
        recovery[gop + 7] = (recovery[gop + 7] & ~0x40u) | (closed << 6);
        out = program + header_bytes;
        for(unsigned i = 0; i < 6; ++i)
            out = emit_video(out, video, i ? start[i] : 0,
                i == 5 ? bytes - 4 : start[i + 1], 2, 3000u * order[i], 0);
        /* A P-picture beyond the threshold still depends on the lost P. */
        out = emit_video(out, video, start[1], start[2], 2, 21000, 0);
        out = emit_video(out, recovery, 0, start[1], 2, 30000, 0);
        /* Backward-only leading B references the newly decoded I. */
        out = emit_empty_b(out, video + start[2], false, false, 27000);
        for(unsigned i = 1; i < 6; ++i)
            out = emit_video(out, video, start[i], i == 5 ? bytes : start[i + 1],
                2, 30000u + 3000u * order[i], 0);
        adaptive.bytes = finish_program(program, out);

        for(unsigned i = 0; i < 4; ++i) {
            hashes[i] = f->frames[i];
            times[i] = (struct kosdec_sfd_mpeg_timing){.has_pts = true, .pts = 3000u * i};
        }
        if(closed) {
            hashes[4] = f->frames[0];
            times[4] = (struct kosdec_sfd_mpeg_timing){.has_pts = true, .pts = 27000};
        }
        for(unsigned i = 0; i < 6; ++i) {
            hashes[4 + closed + i] = f->frames[i];
            times[4 + closed + i] =
                (struct kosdec_sfd_mpeg_timing){.has_pts = true, .pts = 30000u + 3000u * i};
        }
        adaptive.count = 10 + closed;
        adaptive.skipped = 4 - closed;
        play(p, &adaptive, false, false);
        play(p, &adaptive, true, false);
    }

    struct fixture late_first_i = adaptive;
    late_first_i.frames = hashes + 4;
    late_first_i.timing = times + 4;
    late_first_i.count = 7;
    late_first_i.skipped = 7;
    late_first_i.adaptive_after = 0;
    late_first_i.adaptive_suspend_after = 0;
    late_first_i.cutoff = 23000;
    play(p, &late_first_i, true, false);
    free(recovery);
    free(program);
    puts("SFD-PLAYER ADAPTIVE SKIP PASS timed budget, I/P loss, dependent discard, clock suspension and GOP recovery");
}

static void check_timecode_origin(struct kosdec_sfd_player *p, const struct fixture *f,
    const uint8_t *video, size_t bytes, const size_t *start,
    uint8_t *program, size_t header_bytes) {
    uint8_t *first_picture = malloc(start[1]);
    CHECK(first_picture);
    memcpy(first_picture, video, start[1]);
    size_t gop = 0;
    while(gop + 8 <= start[0] && memcmp(first_picture + gop, "\0\0\1\xb8", 4))
        ++gop;
    CHECK(gop + 8 <= start[0]);
    first_picture[gop + 4] = 0;
    first_picture[gop + 5] = 8; /* Marker bit. */
    first_picture[gop + 6] = 0;
    first_picture[gop + 7] = 0x80; /* Coded group begins at picture one. */
    uint8_t *out = emit_video(program + header_bytes, first_picture, 0, start[1], 0, 0, 0);
    free(first_picture);
    out = emit_video(out, video, start[1], bytes, 0, 0, 0);
    struct kosdec_sfd_mpeg_timing times[6];
    for(unsigned i = 0; i < 6; ++i)
        times[i] = (struct kosdec_sfd_mpeg_timing){.has_pts = true, .pts = 3000u * i};
    struct fixture untimed = {.input = program, .bytes = finish_program(program, out),
        .frames = f->frames, .timing = times, .count = 6, .use_coded_time = true};
    play(p, &untimed, false, false);
    play(p, &untimed, true, false);
    puts("SFD TIMECODE ORIGIN PASS no PES PTS and a nonzero coded start");
}

static void check_timing(struct kosdec_sfd_player *p, struct fixture fixture,
    const uint8_t *video, size_t bytes) {
    const uint64_t early_dts = (UINT64_C(1) << 33) - 9;
    struct kosdec_sfd_mpeg_timing expected[] = {
        { .has_pts = true, .has_dts = true, .dts = early_dts },
        {0},
        { .has_pts = true, .pts = 6000 },
        { .has_pts = true, .has_dts = true, .pts = 9000, .dts = 1000 },
        { .has_pts = true, .pts = 12000 },
        { .has_pts = true, .pts = 15000 },
    };
    const unsigned display_order[] = {0, 3, 1, 2, 5, 4};
    size_t start[6], count = 0;
    for(size_t i = 0; i + 5 < bytes; ++i) {
        if(memcmp(video + i, "\0\0\1\0", 4))
            continue;
        CHECK(count < 6);
        unsigned temporal_ref = (video[i + 4] << 2) | (video[i + 5] >> 6);
        CHECK(temporal_ref == display_order[count]);
        start[count++] = i;
    }
    CHECK(count == 6 && start[0] && start[0] + 4 < start[1]);

    uint8_t *program = malloc(bytes + 4096);
    CHECK(program);
    static const uint8_t header[] = {
        0, 0, 1, 0xba, 0x21, 0, 1, 0, 1, 0x80, 1, 1,
        0, 0, 1, 0xbb, 0, 6, 0x80, 1, 1, 0, 0x21, 0xff
    };
    memcpy(program, header, sizeof(header));
    uint8_t *out = program + sizeof(header);
    out = emit_video(out, video, 0, start[0], 2, 777, 0); /* No picture starts. */
    out = emit_video(out, video, start[0], start[0] + 1, 3, 0, early_dts);
    for(unsigned i = 1; i < 4; ++i)
        out = emit_video(out, video, start[0] + i, start[0] + i + 1, 2, 800 + i, 0);
    out = emit_video(out, video, start[0] + 4, start[1], 0, 0, 0);
    /* The packet has two picture starts. Only the first may take its time. */
    out = emit_video(out, video, start[1], start[3], 3, 9000, 1000);
    uint8_t *b2 = out;
    out = emit_video(out, video, start[3], start[4], 2, 6000, 0);
    out = emit_video(out, video, start[4], start[5], 2, 15000, 0);
    uint8_t *b4 = out;
    out = emit_video(out, video, start[5], bytes, 2, 12000, 0);
    memcpy(out, "\0\0\1\xb9", 4);
    size_t used = out + 4 - program;
    size_t padded = (used + 2047) / 2048 * 2048;
    memset(program + used, 0xff, padded - used);
    fixture.input = program;
    fixture.bytes = padded;
    fixture.timing = expected;
    play(p, &fixture, false, false);
    play(p, &fixture, true, false);
    puts("SFD-PLAYER TIMING PASS split-start reordered-eof memory push");

    /* B1 has no PTS, B2 is late, B4 is exactly at the deadline. */
    uint64_t hashes[] = {fixture.frames[0], fixture.frames[1],
        fixture.frames[3], fixture.frames[4], fixture.frames[5]};
    struct kosdec_sfd_mpeg_timing retained[] = {
        expected[0], expected[1], expected[3], expected[4], expected[5]
    };
    struct fixture cut = fixture;
    cut.frames = hashes;
    cut.timing = retained;
    cut.count = 5;
    cut.skipped = 1;
    cut.skip_before = true;
    cut.cutoff = 12000;
    play(p, &cut, false, false);
    play(p, &cut, true, false);

    /* Reject a bad motion f_code before admitting a skip. */
    uint8_t *b2_header = b2 + 11 + 4;
    uint8_t f_code_high = b2_header[3], f_code_low = b2_header[4];
    b2_header[3] &= 0xfc;
    b2_header[4] &= 0x7f;
    CHECK(kosdec_sfd_player_start_memory(p, program, padded) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_set_skip_before_pts(p, true, 12000));
    union kosdec_sfd_player_output output;
    enum kosdec_sfd_player_result result;
    for(size_t step = 0;; ++step) {
        CHECK(step < padded);
        result = kosdec_sfd_player_service(p, &output);
        if(result == KOSDEC_SFD_PLAYER_ERROR)
            break;
        CHECK(result == KOSDEC_SFD_PLAYER_VIDEO || result == KOSDEC_SFD_PLAYER_PROGRESS);
        if(result == KOSDEC_SFD_PLAYER_VIDEO)
            CHECK(kosdec_sfd_player_release(p) == KOSDEC_SFD_PLAYER_OK);
    }
    CHECK(!kosdec_sfd_player_skipped_pictures(p));
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    b2_header[3] = f_code_high;
    b2_header[4] = f_code_low;

    /* Both timed B pictures precede the cutoff across a wrap. The
       delayed final reference still has to drain after the last skip. */
    const uint64_t wrap = UINT64_C(1) << 33;
    emit_time(b2 + 6, 2, wrap - 2);
    emit_time(b4 + 6, 2, wrap - 1);
    cut.cutoff = 0;
    cut.count = 4;
    cut.skipped = 2;
    hashes[3] = hashes[4];
    retained[3] = retained[4];
    play(p, &cut, true, false);

    /* Half-range ambiguity and exact equality retain both pictures. */
    emit_time(b2 + 6, 2, wrap / 2);
    emit_time(b4 + 6, 2, 0);
    expected[2].pts = wrap / 2;
    expected[4].pts = 0;
    fixture.skip_before = true;
    fixture.cutoff = 0;
    play(p, &fixture, false, false);
    CHECK(!kosdec_sfd_player_skipped_pictures(NULL));
    check_empty_b(p, fixture, video, bytes, start, program, sizeof(header));
    check_timecode_origin(p, &fixture, video, bytes, start, program, sizeof(header));
    check_adaptive(p, &fixture, video, bytes, start, header, sizeof(header));
    free(program);
    puts("SFD-PLAYER DECODE SKIP PASS real B skips, retained references, PES wrap, failure and restart");
}

static void check_early_stop(struct kosdec_sfd_player *p, const struct fixture *f) {
    struct kosdec_sfd_image_size size = {1, 2};
    const struct kosdec_sfd_mpeg_stream *decoder = kosdec_sfd_player_get_decoder(p);
    CHECK(decoder);
    CHECK(!kosdec_sfd_player_get_image_size(NULL, &size));
    CHECK(size.width == 1 && size.height == 2);
    CHECK(!kosdec_sfd_player_get_image_size(p, NULL));
    CHECK(kosdec_sfd_player_get_image_size(p, &size));
    CHECK(size.width == 320 && size.height == 240);
    CHECK(kosdec_sfd_player_start_memory(p, f->input, f->bytes) == KOSDEC_SFD_PLAYER_OK);
    size = (struct kosdec_sfd_image_size){0};
    CHECK(kosdec_sfd_player_get_image_size(p, &size));
    CHECK(size.width == 320 && size.height == 240);
    CHECK(kosdec_sfd_player_decoded_pictures(p) == 0);
    CHECK(kosdec_sfd_player_get_decoder(p) == decoder &&
        kosdec_sfd_mpeg_stream_decoded_pictures(decoder) == 0);
    union kosdec_sfd_player_output output;
    enum kosdec_sfd_player_result result;
    do {
        result = kosdec_sfd_player_service(p, &output);
        if(result == KOSDEC_SFD_PLAYER_AUDIO)
            CHECK(kosdec_sfd_player_release(p) == KOSDEC_SFD_PLAYER_OK);
    } while(result == KOSDEC_SFD_PLAYER_PROGRESS || result == KOSDEC_SFD_PLAYER_AUDIO);
    CHECK(result == KOSDEC_SFD_PLAYER_VIDEO);
    size = (struct kosdec_sfd_image_size){0};
    CHECK(kosdec_sfd_player_get_image_size(p, &size));
    CHECK(size.width == 320 && size.height == 240);
    CHECK(kosdec_sfd_player_decoded_pictures(p) == 2);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_BUSY);
    CHECK(kosdec_sfd_player_get_decoder(p) == decoder &&
        kosdec_sfd_mpeg_stream_decoded_pictures(decoder) == 2);
    check_decode_pool(p, 2, false);
    CHECK(kosdec_sfd_player_release(p) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_get_decoder(p) == decoder &&
        kosdec_sfd_mpeg_stream_decoded_pictures(decoder) == 2);
    check_decode_pool(p, 0, false);
    size = (struct kosdec_sfd_image_size){0};
    CHECK(kosdec_sfd_player_get_image_size(p, &size));
    CHECK(size.width == 320 && size.height == 240);
    CHECK(kosdec_sfd_player_decoded_pictures(p) == 2);
    CHECK(kosdec_sfd_player_start_memory(p, NULL, 0) == KOSDEC_SFD_PLAYER_INVALID);
    CHECK(kosdec_sfd_player_decoded_pictures(p) == 2);

    CHECK(kosdec_sfd_player_start_stream(p) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_decoded_pictures(p) == 0);
    size_t used;
    CHECK(kosdec_sfd_player_write(p, f->input, 11, &used) == KOSDEC_SFD_PLAYER_OK && used == 11);
    CHECK(kosdec_sfd_player_service(p, &output) == KOSDEC_SFD_PLAYER_PROGRESS);
    CHECK(kosdec_sfd_player_start_memory(p, f->input, f->bytes) == KOSDEC_SFD_PLAYER_OK);
    struct kosdec_sfd_player_info info;
    kosdec_sfd_player_get_info(p, &info);
    CHECK(info.state == KOSDEC_SFD_PLAYER_PREPARING && info.input_queued == f->bytes);
    CHECK(!info.input_room && !info.video_frames && !kosdec_sfd_player_decoded_pictures(p));
}

static struct kosdec_sfd_mpeg_frame next_first_video(struct kosdec_sfd_player *p, size_t limit) {
    union kosdec_sfd_player_output output;
    for(size_t step = 0; step < limit; ++step) {
        enum kosdec_sfd_player_result result = kosdec_sfd_player_service(p, &output);
        if(result == KOSDEC_SFD_PLAYER_VIDEO) {
            CHECK(output.video.index == 0);
            return output.video;
        }
        if(result == KOSDEC_SFD_PLAYER_AUDIO)
            CHECK(kosdec_sfd_player_release(p) == KOSDEC_SFD_PLAYER_OK);
        else
            CHECK(result == KOSDEC_SFD_PLAYER_PROGRESS);
    }
    CHECK(false);
    return (struct kosdec_sfd_mpeg_frame){0};
}

static struct kosdec_sfd_mpeg_frame first_video(struct kosdec_sfd_player *p,
    const struct fixture *f) {
    CHECK(kosdec_sfd_player_start_memory(p, f->input, f->bytes) == KOSDEC_SFD_PLAYER_OK);
    return next_first_video(p, f->bytes);
}

static void check_memory_replacement(struct kosdec_sfd_player *p, const struct fixture *f) {
    uint8_t *old_input = malloc(f->bytes);
    CHECK(old_input);
    memcpy(old_input, f->input, f->bytes);
    struct fixture old = *f;
    old.input = old_input;
    struct kosdec_sfd_mpeg_frame frame = first_video(p, &old);
    uint64_t luma = hash_bytes(0, frame.y, 320u * 240u);

    CHECK(kosdec_sfd_player_start_memory(p, f->input, f->bytes) == KOSDEC_SFD_PLAYER_BUSY);
    CHECK(hash_bytes(0, frame.y, 320u * 240u) == luma);
    CHECK(kosdec_sfd_player_release(p) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_pause(p, true) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_start_memory(p, f->input, 0) == KOSDEC_SFD_PLAYER_INVALID);
    struct kosdec_sfd_player_info info;
    kosdec_sfd_player_get_info(p, &info);
    CHECK(info.state == KOSDEC_SFD_PLAYER_PLAYING && info.paused && info.video_frames == 1);

    CHECK(kosdec_sfd_player_start_memory(p, f->input, f->bytes) == KOSDEC_SFD_PLAYER_OK);
    free(old_input);
    kosdec_sfd_player_get_info(p, &info);
    CHECK(info.state == KOSDEC_SFD_PLAYER_PREPARING && !info.paused && !info.video_frames);
    CHECK(info.input_queued == f->bytes && !info.input_room);
    CHECK(!kosdec_sfd_player_decoded_pictures(p));
    frame = next_first_video(p, f->bytes);
    uint64_t hash = hash_bytes(0, frame.y, 320u * 240u);
    hash = hash_bytes(hash, frame.cb, 160u * 120u);
    hash = hash_bytes(hash, frame.cr, 160u * 120u);
    CHECK(hash == f->frames[0]);
    CHECK(kosdec_sfd_player_release(p) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    puts("SFD-PLAYER MEMORY REPLACE PASS held loan, paused source, fresh first frame");
}

static void check_decode_controls(struct kosdec_sfd_player *p, const struct fixture *f) {
    const size_t luma = 320 * 240, chroma = 160 * 120;
    uint8_t *reference = malloc(KOSDEC_SFD_MPEG_FRAME_BYTES);
    CHECK(reference);
    struct kosdec_sfd_mpeg_frame frame = first_video(p, f);
    memcpy(reference, frame.y, luma);
    memcpy(reference + luma, frame.cb, chroma);
    memcpy(reference + luma + chroma, frame.cr, chroma);

    struct kosdec_sfd_decode_controls controls = {.adjust_y16 = true};
    CHECK(kosdec_sfd_player_set_decode_controls(p, &controls));
    CHECK(!memcmp(reference, frame.y, luma));
    CHECK(kosdec_sfd_player_release(p) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    frame = first_video(p, f);
    size_t changed = 0;
    for(size_t i = 0; i < luma; ++i) {
        if(reference[i] < 255) {
            unsigned adjusted = reference[i] <= 16 ? 0 : reference[i] - 16;
            CHECK(frame.y[i] == adjusted);
        }
        changed += frame.y[i] != reference[i];
    }
    CHECK(changed > luma / 2);
    CHECK(!memcmp(reference + luma, frame.cb, chroma));
    CHECK(!memcmp(reference + luma + chroma, frame.cr, chroma));
    CHECK(kosdec_sfd_player_release(p) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);

    controls.adjust_y16 = false;
    CHECK(kosdec_sfd_player_set_decode_controls(p, &controls));
    frame = first_video(p, f);
    CHECK(!memcmp(reference, frame.y, luma));
    CHECK(kosdec_sfd_player_release(p) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    printf("SFD-PLAYER ADJUST-Y16 PASS changed=%zu unchanged-chroma held-loan restart\n", changed);
    free(reference);
}

static int descriptor_probe(const char *path) {
    int fd = open(path, O_RDONLY);
    CHECK(fd >= 0 && close(fd) == 0);
    return fd;
}

static void check_file(struct kosdec_sfd_player *p, struct fixture f, const char *path,
    const struct output_totals *memory) {
    int free_fd = descriptor_probe(path);
    CHECK(kosdec_sfd_player_start_file(p, path) == KOSDEC_SFD_PLAYER_OK);
    size_t used;
    CHECK(kosdec_sfd_player_write(p, f.input, 1, &used) == KOSDEC_SFD_PLAYER_INVALID && !used);
    CHECK(kosdec_sfd_player_finish_input(p) == KOSDEC_SFD_PLAYER_INVALID);
    union kosdec_sfd_player_output output;
    CHECK(kosdec_sfd_player_service(p, &output) == KOSDEC_SFD_PLAYER_PROGRESS);
    struct kosdec_sfd_player_info info;
    kosdec_sfd_player_get_info(p, &info);
    CHECK(info.input_queued && !info.input_room && !info.source_error);
    CHECK(kosdec_sfd_player_start_file(p, "/__kosdec_sfd_missing__") == KOSDEC_SFD_PLAYER_ERROR);
    struct kosdec_sfd_player_info after;
    kosdec_sfd_player_get_info(p, &after);
    CHECK(after.state == info.state && after.input_queued == info.input_queued);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    CHECK(descriptor_probe(path) == free_fd);

    CHECK(kosdec_sfd_player_start_file(p, path) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_start_memory(p, f.input, f.bytes) == KOSDEC_SFD_PLAYER_OK);
    CHECK(descriptor_probe(path) == free_fd);
    f.file = path;
    struct output_totals file = play(p, &f, false, true);
    CHECK(file.audio_packets == memory->audio_packets && file.audio_bytes == memory->audio_bytes &&
          file.audio_hash == memory->audio_hash);
    CHECK(descriptor_probe(path) == free_fd);
    puts("SFD-PLAYER FILE PASS named eof stop replacement");
}

#ifdef MEDIA_SFD_DISC_TEST
#ifndef __DREAMCAST__
struct deferred_close {
    const uint8_t *data;
    size_t left;
    unsigned attempts;
};

static int read_deferred_close(void *file, uint8_t *out, size_t room, size_t *bytes, bool *eof) {
    struct deferred_close *source = file;
    *bytes = source->left < room ? source->left : room;
    memcpy(out, source->data, *bytes);
    source->data += *bytes;
    source->left -= *bytes;
    *eof = source->left == 0;
    return 0;
}

static int retry_deferred_close(void *file) {
    struct deferred_close *source = file;
    return ++source->attempts < 3 ? EAGAIN : 0;
}

static void check_pool_during_retirement(struct kosdec_sfd_player *p, const struct fixture *f) {
    struct deferred_close source = {.data = f->input, .left = f->bytes};
    static const struct kosdec_sfd_file_ops ops = {.read = read_deferred_close, .close = retry_deferred_close};
    CHECK(kosdec_sfd_private_start_file(p, &source, &ops) == KOSDEC_SFD_PLAYER_OK);
    union kosdec_sfd_player_output output;
    size_t frames = 0;
    for(size_t step = 0; source.attempts == 0; ++step) {
        CHECK(step < f->bytes * 4);
        enum kosdec_sfd_player_result result = kosdec_sfd_player_service(p, &output);
        if(result == KOSDEC_SFD_PLAYER_VIDEO || result == KOSDEC_SFD_PLAYER_AUDIO) {
            frames += result == KOSDEC_SFD_PLAYER_VIDEO;
            CHECK(kosdec_sfd_player_release(p) == KOSDEC_SFD_PLAYER_OK);
        } else {
            CHECK(result == KOSDEC_SFD_PLAYER_PROGRESS || result == KOSDEC_SFD_PLAYER_NEED_INPUT);
        }
    }
    struct kosdec_sfd_player_info info;
    kosdec_sfd_player_get_info(p, &info);
    CHECK(info.state == KOSDEC_SFD_PLAYER_STOPPING && frames == f->count && source.attempts == 1);
    check_decode_pool(p, 0, true);
    CHECK(source.attempts == 1);
    CHECK(kosdec_sfd_player_service(p, &output) == KOSDEC_SFD_PLAYER_NEED_INPUT);
    check_decode_pool(p, 0, true);
    CHECK(source.attempts == 2);
    CHECK(kosdec_sfd_player_service(p, &output) == KOSDEC_SFD_PLAYER_DONE);
    check_decode_pool(p, 0, true);
    CHECK(source.attempts == 3);
    CHECK(kosdec_sfd_player_start_memory(p, f->input, f->bytes) == KOSDEC_SFD_PLAYER_OK);
    check_decode_pool(p, 0, false);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    check_decode_pool(p, 0, false);
    puts("SFD-PLAYER POOL PASS natural decoder drain during source retirement");
}

static void check_disc_retire(struct kosdec_sfd_player *p, struct fixture f) {
    union kosdec_sfd_player_output output;
    struct kosdec_sfd_player_info info;
    disc_mock = (struct sfd_disc_mock) {.source = f.input, .path = f.file, .length = f.bytes};
    CHECK(kosdec_sfd_player_start_disc_file(p, f.disc, f.file) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_service(p, &output) == KOSDEC_SFD_PLAYER_NEED_INPUT);
    CHECK(disc_mock.submits == 1 && disc_mock.opens == 1 && !disc_mock.closes);
    CHECK(kosdec_sfd_player_start_disc_file(p, f.disc, f.file) == KOSDEC_SFD_PLAYER_BUSY);
    CHECK(kosdec_sfd_player_start_file(p, "/__kosdec_sfd_missing__") == KOSDEC_SFD_PLAYER_ERROR);
    CHECK(kosdec_sfd_player_start_memory(p, f.input, f.bytes) == KOSDEC_SFD_PLAYER_BUSY);
    kosdec_sfd_player_get_info(p, &info);
    CHECK(info.state == KOSDEC_SFD_PLAYER_STOPPING && !info.source_error && !info.input_queued);
    CHECK(kosdec_sfd_player_service(p, &output) == KOSDEC_SFD_PLAYER_BUSY);
    CHECK(disc_mock.cancels == 1 && !disc_mock.closes && !disc_mock.destroys);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_BUSY);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_BUSY);
    CHECK(disc_mock.busy_destroys == 1 && !disc_mock.closes);
    CHECK(kosdec_sfd_player_start_memory(p, f.input, f.bytes) == KOSDEC_SFD_PLAYER_OK);
    CHECK(disc_mock.cancels == 1 && disc_mock.closes == 1 && disc_mock.destroys == 1);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);

    disc_mock.bios = true;
    CHECK(kosdec_sfd_player_start_disc_file(p, f.disc, f.file) == KOSDEC_SFD_PLAYER_ERROR &&
          errno == ENOTSUP && disc_mock.opens == 1);
    disc_mock.bios = false;
    CHECK(kosdec_sfd_player_start_disc_file(p, f.disc, "/__kosdec_sfd_missing__") ==
          KOSDEC_SFD_PLAYER_ERROR && errno == ENOENT);
    CHECK(kosdec_sfd_player_start_disc_file(p, f.disc, f.file) == KOSDEC_SFD_PLAYER_OK);
    disc_mock.read_error = EIO;
    unsigned turns = 0;
    while(kosdec_sfd_player_service(p, &output) == KOSDEC_SFD_PLAYER_NEED_INPUT)
        CHECK(++turns < 20);
    kosdec_sfd_player_get_info(p, &info);
    CHECK(info.state == KOSDEC_SFD_PLAYER_FAILED && info.source_error == EIO &&
          !info.input_queued && !info.video_frames);
    CHECK(disc_mock.destroys == 2 && disc_mock.closes == 1);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK && disc_mock.closes == 2);

    disc_mock.read_error = 0;
    disc_mock.wrong_backend = true;
    CHECK(kosdec_sfd_player_start_disc_file(p, f.disc, f.file) == KOSDEC_SFD_PLAYER_OK);
    turns = 0;
    while(kosdec_sfd_player_service(p, &output) == KOSDEC_SFD_PLAYER_NEED_INPUT)
        CHECK(++turns < 20);
    kosdec_sfd_player_get_info(p, &info);
    CHECK(info.state == KOSDEC_SFD_PLAYER_FAILED && info.source_error == EIO && !info.input_queued);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK && disc_mock.closes == 3);
    puts("SFD-PLAYER DIRECT RETIRE PASS cancel, busy destroy, safe replacement, backend and I/O errors");
}
#endif

static void check_disc(struct kosdec_sfd_player *p, struct fixture f, const char *path,
    const struct output_totals *memory) {
    size_t bytes = kosdec_sfd_disc_file_workspace_size();
    void *state = workspace(bytes, kosdec_sfd_disc_file_workspace_alignment());
    void *stage = workspace(4096, 32);
    f.file = path;
    f.disc = kosdec_sfd_disc_file_init(state, bytes, stage, 4096, 2000);
    CHECK(f.disc);
#ifndef __DREAMCAST__
    check_disc_retire(p, f);
    disc_mock = (struct sfd_disc_mock) {.source = f.input, .path = f.file, .length = f.bytes};
#endif
    struct output_totals direct = play(p, &f, false, true);
    CHECK(direct.audio_packets == memory->audio_packets && direct.audio_bytes == memory->audio_bytes &&
          direct.audio_hash == memory->audio_hash);
#ifndef __DREAMCAST__
    CHECK(disc_mock.submits > 1 && disc_mock.submits == disc_mock.destroys &&
          disc_mock.submits == disc_mock.busy_destroys && !disc_mock.cancels &&
          disc_mock.opens == 1 && disc_mock.closes == 1);

    /* Remove one required padding byte. The movie must be TRUNCATED
       even if the DMA sector contains bytes beyond the recorded EOF. */
    CHECK(f.bytes && f.input[f.bytes - 1] == 0xff);
    disc_mock.length = f.bytes - 1;
    CHECK(kosdec_sfd_player_start_disc_file(p, f.disc, f.file) == KOSDEC_SFD_PLAYER_OK);
    union kosdec_sfd_player_output output;
    for(size_t step = 0;; ++step) {
        CHECK(step < f.bytes * 4);
        enum kosdec_sfd_player_result result = kosdec_sfd_player_service(p, &output);
        if(result == KOSDEC_SFD_PLAYER_ERROR)
            break;
        if(result == KOSDEC_SFD_PLAYER_AUDIO || result == KOSDEC_SFD_PLAYER_VIDEO)
            CHECK(kosdec_sfd_player_release(p) == KOSDEC_SFD_PLAYER_OK);
        else
            CHECK(result == KOSDEC_SFD_PLAYER_PROGRESS || result == KOSDEC_SFD_PLAYER_NEED_INPUT);
    }
    struct kosdec_sfd_player_info info;
    kosdec_sfd_player_get_info(p, &info);
    CHECK(info.demux_error == KOSDEC_SFD_DEMUX_TRUNCATED && !info.source_error && !info.input_queued);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    CHECK(disc_mock.opens == disc_mock.closes && disc_mock.submits == disc_mock.destroys);
#endif
    free(stage);
    free(state);
    puts("SFD-PLAYER DIRECT PASS fragmented E0/C0, exact EOF and request retirement");
}
#endif

#ifdef MEDIA_SFD_JOINT_TEST
static void check_joint_retire(struct kosdec_sfd_player *p, struct fixture f,
    bool replace) {
    struct kosdec_adx_joint joint;
    CHECK(kosdec_adx_joint_memory_init(&joint, (void *)f.input, f.bytes) == KOSDEC_ADX_JOINT_OK);
    struct kosdec_adx_chunk data;
    CHECK(kosdec_adx_joint_get(&joint, KOSDEC_ADX_JOINT_DATA, 1, &data) == KOSDEC_ADX_JOINT_OK);
    CHECK(kosdec_sfd_player_start_joint(p, &joint) == KOSDEC_SFD_PLAYER_BUSY);
    CHECK(kosdec_adx_joint_unget(&joint, &data) == KOSDEC_ADX_JOINT_OK);
    CHECK(kosdec_sfd_player_start_joint(p, &joint) == KOSDEC_SFD_PLAYER_OK);

    union kosdec_sfd_player_output out;
    for(size_t step = 0;; ++step) {
        CHECK(step < f.bytes);
        enum kosdec_sfd_player_result result = kosdec_sfd_player_service(p, &out);
        if(result == KOSDEC_SFD_PLAYER_AUDIO)
            break;
        if(result == KOSDEC_SFD_PLAYER_VIDEO)
            CHECK(kosdec_sfd_player_release(p) == KOSDEC_SFD_PLAYER_OK);
        else
            CHECK(result == KOSDEC_SFD_PLAYER_PROGRESS);
    }
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_BUSY);
    CHECK(kosdec_sfd_player_start_memory(p, f.input, f.bytes) == KOSDEC_SFD_PLAYER_BUSY);
    CHECK(kosdec_adx_joint_close(&joint) == KOSDEC_ADX_JOINT_BUSY);
    size_t end = (size_t)(out.audio.data - f.input) + out.audio.bytes;
    CHECK(end < f.bytes);
    CHECK(kosdec_sfd_player_release(p) == KOSDEC_SFD_PLAYER_OK);
    if(replace)
        CHECK(kosdec_sfd_player_start_memory(p, f.input, f.bytes) == KOSDEC_SFD_PLAYER_OK);
    else
        CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);

    struct kosdec_adx_joint_info info;
    CHECK(kosdec_adx_joint_query(&joint, &info) == KOSDEC_ADX_JOINT_OK);
    CHECK(!info.borrowed[KOSDEC_ADX_JOINT_DATA] && info.available[KOSDEC_ADX_JOINT_DATA] == f.bytes - end);
    CHECK(kosdec_adx_joint_get(&joint, KOSDEC_ADX_JOINT_DATA, 1, &data) == KOSDEC_ADX_JOINT_OK);
    CHECK(data.bytes == 1 && data.data == f.input + end);
    CHECK(kosdec_adx_joint_unget(&joint, &data) == KOSDEC_ADX_JOINT_OK);
    CHECK(kosdec_adx_joint_close(&joint) == KOSDEC_ADX_JOINT_OK);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
}

static void check_empty_owned_joint(struct kosdec_adx_joint *joint) {
    struct kosdec_adx_joint_info state;
    CHECK(kosdec_adx_joint_query(joint, &state) == KOSDEC_ADX_JOINT_OK);
    CHECK(state.kind == KOSDEC_ADX_JOINT_RING && !state.extra && !state.sealed);
    CHECK(state.available[KOSDEC_ADX_JOINT_FREE] == PUSH_RING_BYTES &&
          !state.available[KOSDEC_ADX_JOINT_DATA] &&
          !state.borrowed[KOSDEC_ADX_JOINT_FREE] && !state.borrowed[KOSDEC_ADX_JOINT_DATA]);
}

static void check_owned_vfs(struct kosdec_sfd_player *p, struct fixture f, const char *path,
    struct kosdec_adx_joint *joint, const struct output_totals *expected) {
    size_t sent = 0;
    supply_joint(joint, &f, &sent);
    struct kosdec_adx_joint_info info;
    CHECK(kosdec_sfd_player_start_file(p, "/__kosdec_sfd_missing__") == KOSDEC_SFD_PLAYER_ERROR);
    CHECK(kosdec_adx_joint_query(joint, &info) == KOSDEC_ADX_JOINT_OK &&
          info.available[KOSDEC_ADX_JOINT_DATA] == sent);
    CHECK(kosdec_sfd_player_start_file(p, path) == KOSDEC_SFD_PLAYER_OK);
    check_empty_owned_joint(joint);
    union kosdec_sfd_player_output out;
    CHECK(kosdec_sfd_player_service(p, &out) == KOSDEC_SFD_PLAYER_PROGRESS);
    CHECK(kosdec_sfd_player_get_input_joint(p) == joint);
    CHECK(kosdec_adx_joint_query(joint, &info) == KOSDEC_ADX_JOINT_OK &&
          info.borrowed[KOSDEC_ADX_JOINT_DATA] == PUSH_RING_BYTES);
    CHECK(kosdec_sfd_player_close_input_joint(p) == KOSDEC_SFD_PLAYER_BUSY);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    check_empty_owned_joint(joint);

    f.file = path;
    f.joint = NULL;
    f.joint_ring = false;
    struct output_totals file = play(p, &f, false, true);
    CHECK(file.audio_packets == expected->audio_packets && file.audio_bytes == expected->audio_bytes &&
          file.audio_hash == expected->audio_hash);
    check_empty_owned_joint(joint);
    puts("SFD-PLAYER OWNED VFS PASS observed file DATA, open failure, exact playback and reset");
}

#if defined(MEDIA_SFD_DISC_TEST) && !defined(__DREAMCAST__)
static void check_owned_disc(struct kosdec_sfd_player *p, struct fixture f, const char *path,
    const struct output_totals *expected) {
    size_t bytes = kosdec_sfd_disc_file_workspace_size();
    void *state = workspace(bytes, kosdec_sfd_disc_file_workspace_alignment());
    void *stage = workspace(4096, 32);
    f.disc = kosdec_sfd_disc_file_init(state, bytes, stage, 4096, 2000);
    f.file = path;
    struct kosdec_adx_joint *joint = kosdec_sfd_player_get_input_joint(p);
    CHECK(f.disc && joint);
    disc_mock = (struct sfd_disc_mock){.source = f.input, .path = path, .length = f.bytes};
    CHECK(kosdec_sfd_player_start_disc_file(p, f.disc, path) == KOSDEC_SFD_PLAYER_OK);
    union kosdec_sfd_player_output out;
    CHECK(kosdec_sfd_player_service(p, &out) == KOSDEC_SFD_PLAYER_NEED_INPUT);
    CHECK(disc_mock.submits == 1 && !disc_mock.destroys);
    check_empty_owned_joint(joint);
    struct kosdec_adx_joint_info info;
    for(unsigned step = 0;; ++step) {
        CHECK(step < 32);
        enum kosdec_sfd_player_result r = kosdec_sfd_player_service(p, &out);
        CHECK(r == KOSDEC_SFD_PLAYER_NEED_INPUT || r == KOSDEC_SFD_PLAYER_PROGRESS);
        CHECK(kosdec_adx_joint_query(joint, &info) == KOSDEC_ADX_JOINT_OK);
        if(info.borrowed[KOSDEC_ADX_JOINT_DATA])
            break;
    }
    CHECK(disc_mock.destroys == 1 && info.borrowed[KOSDEC_ADX_JOINT_DATA] == PUSH_RING_BYTES);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    struct output_totals file = play(p, &f, false, true);
    CHECK(file.audio_packets == expected->audio_packets && file.audio_bytes == expected->audio_bytes &&
          file.audio_hash == expected->audio_hash);
    check_empty_owned_joint(joint);

    CHECK(kosdec_sfd_player_start_disc_file(p, f.disc, path) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_service(p, &out) == KOSDEC_SFD_PLAYER_NEED_INPUT);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_BUSY);
    CHECK(kosdec_sfd_player_get_input_joint(p) == joint);
    CHECK(kosdec_sfd_player_close_input_joint(p) == KOSDEC_SFD_PLAYER_BUSY);
    unsigned stops = 0;
    while(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_BUSY)
        CHECK(++stops < 32);
    struct kosdec_sfd_player_info player;
    kosdec_sfd_player_get_info(p, &player);
    CHECK(player.state == KOSDEC_SFD_PLAYER_STOPPED && !player.source_error);
    CHECK(disc_mock.submits == disc_mock.destroys && disc_mock.opens == disc_mock.closes &&
          disc_mock.cancels == 1);
    check_empty_owned_joint(joint);
    disc_mock.wrong_backend = true;
    CHECK(kosdec_sfd_player_start_disc_file(p, f.disc, path) == KOSDEC_SFD_PLAYER_OK);
    unsigned turns = 0;
    while(kosdec_sfd_player_service(p, &out) == KOSDEC_SFD_PLAYER_NEED_INPUT)
        CHECK(++turns < 32);
    kosdec_sfd_player_get_info(p, &player);
    CHECK(player.state == KOSDEC_SFD_PLAYER_FAILED && player.source_error == EIO);
    check_empty_owned_joint(joint);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    CHECK(disc_mock.submits == disc_mock.destroys && disc_mock.opens == disc_mock.closes);
    CHECK(kosdec_sfd_player_close_input_joint(p) == KOSDEC_SFD_PLAYER_OK);
    free(stage);
    free(state);
    puts("SFD-PLAYER OWNED DISC PASS DATA after request destruction, exact playback, cancel and reset");
}
#endif

static void check_owned_joint(struct kosdec_sfd_player *p, struct fixture f, const char *path,
    const struct output_totals *expected) {
    CHECK(kosdec_sfd_player_start_stream(p) == KOSDEC_SFD_PLAYER_OK);
    CHECK(!kosdec_sfd_player_get_input_joint(p) && errno == EBUSY);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_start_file(p, path) == KOSDEC_SFD_PLAYER_OK);
    CHECK(!kosdec_sfd_player_get_input_joint(p) && errno == EBUSY);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    struct kosdec_adx_joint *joint = kosdec_sfd_player_get_input_joint(p);
    CHECK(joint && kosdec_sfd_player_get_input_joint(p) == joint);
    check_empty_owned_joint(joint);

    /* A FREE loan survives a rejected close, start and input replacement. */
    struct kosdec_adx_chunk free_chunk;
    CHECK(kosdec_adx_joint_get(joint, KOSDEC_ADX_JOINT_FREE, 17, &free_chunk) ==
          KOSDEC_ADX_JOINT_OK && free_chunk.bytes == 17);
    CHECK(kosdec_sfd_player_close_input_joint(p) == KOSDEC_SFD_PLAYER_BUSY);
    CHECK(kosdec_sfd_player_start_stream(p) == KOSDEC_SFD_PLAYER_BUSY);
    CHECK(kosdec_sfd_player_start_file(p, path) == KOSDEC_SFD_PLAYER_BUSY);
    CHECK(kosdec_adx_joint_unget(joint, &free_chunk) == KOSDEC_ADX_JOINT_OK);
    size_t sent = 0;
    supply_joint(joint, &f, &sent);
    CHECK(sent > 0 && kosdec_sfd_player_get_input_joint(p) == joint);
    CHECK(kosdec_sfd_player_start_joint(p, joint) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_close_input_joint(p) == KOSDEC_SFD_PLAYER_BUSY);
    union kosdec_sfd_player_output output;
    enum kosdec_sfd_player_result result;
    for(size_t step = 0;; ++step) {
        CHECK(step < f.bytes);
        result = kosdec_sfd_player_service(p, &output);
        if(result == KOSDEC_SFD_PLAYER_AUDIO)
            break;
        if(result == KOSDEC_SFD_PLAYER_VIDEO)
            CHECK(kosdec_sfd_player_release(p) == KOSDEC_SFD_PLAYER_OK);
        else if(result == KOSDEC_SFD_PLAYER_NEED_INPUT) {
            size_t previous = sent;
            supply_joint(joint, &f, &sent);
            CHECK(sent > previous);
        } else {
            CHECK(result == KOSDEC_SFD_PLAYER_PROGRESS);
        }
    }
    CHECK(kosdec_adx_joint_get(joint, KOSDEC_ADX_JOINT_FREE, 17, &free_chunk) ==
          KOSDEC_ADX_JOINT_OK && free_chunk.bytes > 0);
    memset(free_chunk.data, 0x37, free_chunk.bytes);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_BUSY);
    CHECK(kosdec_sfd_player_release(p) == KOSDEC_SFD_PLAYER_OK);

    CHECK(kosdec_sfd_player_start_memory(p, f.input, f.bytes) == KOSDEC_SFD_PLAYER_BUSY);
    struct kosdec_sfd_player_info info;
    kosdec_sfd_player_get_info(p, &info);
    CHECK(info.state == KOSDEC_SFD_PLAYER_STOPPING && !info.source_error);
    CHECK(kosdec_sfd_player_service(p, &output) == KOSDEC_SFD_PLAYER_BUSY);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_BUSY);
    CHECK(kosdec_sfd_player_get_input_joint(p) == joint);
    for(size_t i = 0; i < free_chunk.bytes; ++i)
        CHECK(free_chunk.data[i] == 0x37);
    CHECK(kosdec_adx_joint_unget(joint, &free_chunk) == KOSDEC_ADX_JOINT_OK);

    CHECK(kosdec_sfd_player_start_memory(p, f.input, f.bytes) == KOSDEC_SFD_PLAYER_OK);
    check_empty_owned_joint(joint);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    f.joint = joint;
    f.joint_ring = true;
    struct output_totals owned = play(p, &f, false, true);
    CHECK(owned.audio_packets == expected->audio_packets && owned.audio_bytes == expected->audio_bytes &&
          owned.audio_hash == expected->audio_hash);
    CHECK(kosdec_sfd_player_get_input_joint(p) == joint);
    check_empty_owned_joint(joint);

    /* The next stream uses the same address and starts with a clean ring. */
    CHECK(kosdec_sfd_player_start_joint(p, joint) == KOSDEC_SFD_PLAYER_OK);
    sent = 0;
    supply_joint(joint, &f, &sent);
    CHECK(sent > 0 && kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    check_empty_owned_joint(joint);
    check_owned_vfs(p, f, path, joint, expected);
    CHECK(kosdec_sfd_player_close_input_joint(p) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_close_input_joint(p) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_start_stream(p) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_start_file(p, path) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    puts("SFD-PLAYER OWNED JOINT PASS stable identity, wrap, reset, loan retry, reservation close");
}

static void check_queue_stop(struct kosdec_sfd_player *p, struct fixture f,
    enum kosdec_adx_joint_mode mode) {
    struct kosdec_adx_joint joint;
    struct kosdec_adx_joint_node nodes[2];
    uint8_t unrelated;
    CHECK(kosdec_adx_joint_queue_init(&joint, nodes, 2, mode) == KOSDEC_ADX_JOINT_OK);
    CHECK(kosdec_sfd_player_start_joint(p, &joint) == KOSDEC_SFD_PLAYER_OK);
    union kosdec_sfd_player_output out;
    CHECK(kosdec_sfd_player_service(p, &out) == KOSDEC_SFD_PLAYER_NEED_INPUT);
    CHECK(kosdec_adx_joint_seed(&joint, KOSDEC_ADX_JOINT_DATA, (void *)f.input, f.bytes) ==
          KOSDEC_ADX_JOINT_OK);
    CHECK(kosdec_adx_joint_seed(&joint, KOSDEC_ADX_JOINT_AUX2, &unrelated, 1) ==
          KOSDEC_ADX_JOINT_OK);

    for(size_t step = 0;; ++step) {
        CHECK(step < f.bytes);
        enum kosdec_sfd_player_result r = kosdec_sfd_player_service(p, &out);
        if(r == KOSDEC_SFD_PLAYER_AUDIO)
            break;
        if(r == KOSDEC_SFD_PLAYER_VIDEO)
            CHECK(kosdec_sfd_player_release(p) == KOSDEC_SFD_PLAYER_OK);
        else
            CHECK(r == KOSDEC_SFD_PLAYER_PROGRESS);
    }
    size_t end = (size_t)(out.audio.data - f.input) + out.audio.bytes;
    CHECK(end && end < f.bytes && out.audio.bytes <= 2048);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_BUSY);
    CHECK(kosdec_sfd_player_release(p) == KOSDEC_SFD_PLAYER_OK);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_BUSY);
    CHECK(kosdec_sfd_player_start_memory(p, f.input, f.bytes) == KOSDEC_SFD_PLAYER_BUSY);
    struct kosdec_sfd_player_info player;
    kosdec_sfd_player_get_info(p, &player);
    CHECK(player.state == KOSDEC_SFD_PLAYER_STOPPING && !player.source_error &&
          player.input_queued == f.bytes - end);
    struct kosdec_adx_joint_info info;
    CHECK(kosdec_adx_joint_query(&joint, &info) == KOSDEC_ADX_JOINT_OK);
    CHECK(info.borrowed[KOSDEC_ADX_JOINT_DATA] == f.bytes &&
          !info.available[KOSDEC_ADX_JOINT_DATA] && !info.available[KOSDEC_ADX_JOINT_FREE] &&
          !info.spare_nodes && info.available[KOSDEC_ADX_JOINT_AUX2] == 1);

    struct kosdec_adx_chunk chunk;
    CHECK(kosdec_adx_joint_get(&joint, KOSDEC_ADX_JOINT_AUX2, 1, &chunk) == KOSDEC_ADX_JOINT_OK);
    CHECK(chunk.data == &unrelated && chunk.bytes == 1);
    CHECK(kosdec_adx_joint_detach(&joint, &chunk) == KOSDEC_ADX_JOINT_OK);
    CHECK(kosdec_adx_joint_finish(&joint) == KOSDEC_ADX_JOINT_OK);
    if(mode == KOSDEC_ADX_JOINT_JOIN) {
        CHECK(kosdec_sfd_player_start_memory(p, f.input, f.bytes) == KOSDEC_SFD_PLAYER_OK);
        CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    } else {
        CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    }
    CHECK(kosdec_adx_joint_query(&joint, &info) == KOSDEC_ADX_JOINT_OK);
    CHECK(info.sealed && !info.borrowed[KOSDEC_ADX_JOINT_DATA] &&
          info.available[KOSDEC_ADX_JOINT_FREE] == end && info.available[KOSDEC_ADX_JOINT_DATA] == f.bytes - end);
    CHECK(kosdec_adx_joint_get(&joint, KOSDEC_ADX_JOINT_DATA, f.bytes - end, &chunk) ==
          KOSDEC_ADX_JOINT_OK && chunk.data == f.input + end && chunk.bytes == f.bytes - end);
    CHECK(kosdec_adx_joint_unget(&joint, &chunk) == KOSDEC_ADX_JOINT_OK);
    CHECK(kosdec_adx_joint_close(&joint) == KOSDEC_ADX_JOINT_OK);
}

static void check_queue_play(struct kosdec_sfd_player *p, struct fixture f,
    const struct output_totals *expected, enum kosdec_adx_joint_mode mode) {
    enum { LARGE_HEAD = 6143 };
    size_t count = 1 + (f.bytes - 3 + LARGE_HEAD - 1) / LARGE_HEAD;
    struct kosdec_adx_joint_node *nodes = calloc(count, sizeof(*nodes));
    uint8_t *storage = malloc(f.bytes + count);
    CHECK(nodes && storage);
    struct kosdec_adx_joint joint;
    CHECK(kosdec_adx_joint_queue_init(&joint, nodes, count, mode) == KOSDEC_ADX_JOINT_OK);
    size_t offset = 0;
    for(size_t i = 0; i < count; ++i) {
        size_t bytes = i ? LARGE_HEAD : 3;
        if(bytes > f.bytes - offset)
            bytes = f.bytes - offset;
        /* A gap keeps each descriptor distinct even in JOIN mode. */
        uint8_t *data = storage + offset + i;
        memcpy(data, f.input + offset, bytes);
        CHECK(kosdec_adx_joint_seed(&joint, KOSDEC_ADX_JOINT_DATA, data, bytes) == KOSDEC_ADX_JOINT_OK);
        offset += bytes;
    }
    CHECK(offset == f.bytes && kosdec_adx_joint_finish(&joint) == KOSDEC_ADX_JOINT_OK);
    struct kosdec_adx_joint_info info;
    CHECK(kosdec_adx_joint_query(&joint, &info) == KOSDEC_ADX_JOINT_OK &&
          !info.spare_nodes && info.chunks[KOSDEC_ADX_JOINT_DATA] == count);
    f.joint = &joint;
    struct output_totals actual = play(p, &f, false, true);
    CHECK(actual.audio_packets == expected->audio_packets && actual.audio_bytes == expected->audio_bytes &&
          actual.audio_hash == expected->audio_hash);
    CHECK(kosdec_adx_joint_query(&joint, &info) == KOSDEC_ADX_JOINT_OK &&
          info.available[KOSDEC_ADX_JOINT_FREE] == f.bytes && !info.available[KOSDEC_ADX_JOINT_DATA] &&
          !info.borrowed[KOSDEC_ADX_JOINT_DATA]);
    CHECK(kosdec_adx_joint_close(&joint) == KOSDEC_ADX_JOINT_OK);
    free(storage);
    free(nodes);
}

static void check_joint(struct kosdec_sfd_player *p, struct fixture f,
    const struct output_totals *expected) {
    check_joint_retire(p, f, false);
    check_joint_retire(p, f, true);

    check_queue_stop(p, f, KOSDEC_ADX_JOINT_JOIN);
    check_queue_stop(p, f, KOSDEC_ADX_JOINT_SEPARATE);
    check_queue_play(p, f, expected, KOSDEC_ADX_JOINT_JOIN);
    check_queue_play(p, f, expected, KOSDEC_ADX_JOINT_SEPARATE);
    puts("SFD-PLAYER QUEUE PASS JOIN SEPARATE large heads, full node pool, exact stop/retry");
    struct kosdec_adx_joint joint;
    f.joint = &joint;
    CHECK(kosdec_adx_joint_memory_init(&joint, (void *)f.input, f.bytes) == KOSDEC_ADX_JOINT_OK);
    CHECK(kosdec_adx_joint_finish(&joint) == KOSDEC_ADX_JOINT_OK);
    struct output_totals memory = play(p, &f, false, true);
    CHECK(memory.audio_packets == expected->audio_packets && memory.audio_bytes == expected->audio_bytes &&
          memory.audio_hash == expected->audio_hash);
    CHECK(kosdec_adx_joint_close(&joint) == KOSDEC_ADX_JOINT_OK);

    uint8_t ring[PUSH_RING_BYTES];
    CHECK(kosdec_adx_joint_ring_init(&joint, ring, sizeof(ring), 0) == KOSDEC_ADX_JOINT_OK);
    CHECK(kosdec_sfd_player_start_joint(p, &joint) == KOSDEC_SFD_PLAYER_OK);
    union kosdec_sfd_player_output output;
    CHECK(kosdec_sfd_player_service(p, &output) == KOSDEC_SFD_PLAYER_NEED_INPUT);
    size_t used;
    CHECK(kosdec_sfd_player_write(p, f.input, 4, &used) == KOSDEC_SFD_PLAYER_INVALID && !used);
    CHECK(kosdec_sfd_player_finish_input(p) == KOSDEC_SFD_PLAYER_INVALID);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);
    f.joint_ring = true;
    struct output_totals wrapped = play(p, &f, false, true);
    CHECK(wrapped.audio_packets == expected->audio_packets && wrapped.audio_bytes == expected->audio_bytes &&
          wrapped.audio_hash == expected->audio_hash);
    struct kosdec_adx_joint_info info;
    CHECK(kosdec_adx_joint_query(&joint, &info) == KOSDEC_ADX_JOINT_OK);
    CHECK(info.sealed && info.available[KOSDEC_ADX_JOINT_FREE] == sizeof(ring) &&
          !info.available[KOSDEC_ADX_JOINT_DATA] && !info.borrowed[KOSDEC_ADX_JOINT_DATA]);
    CHECK(kosdec_adx_joint_close(&joint) == KOSDEC_ADX_JOINT_OK);
    puts("SFD-PLAYER JOINT PASS memory ring starvation seal stop replace");
}
#endif

int main(int argc, char **argv) {
#ifdef __DREAMCAST__
    (void)argc;
    (void)argv;
    const char *path = "/cd/clip.sfd";
    size_t count = 6;
#else
    CHECK(argc == 3);
    const char *path = argv[1];
    size_t count = strtoul(argv[2], NULL, 10);
#endif
    CHECK(count && count <= 360);
    struct fixture f = { .count = count };
    uint8_t *input = read_file(path, &f.bytes);
    f.input = input;
    f.frames = calloc(f.count, sizeof(*f.frames));
    struct kosdec_sfd_info source;
    CHECK(f.frames && kosdec_sfd_video_extract(f.input, f.bytes, NULL, 0, &source) == KOSDEC_SFD_OK);
    uint8_t *video = malloc(source.video_bytes);
    CHECK(video && kosdec_sfd_video_extract(f.input, f.bytes, video, source.video_bytes, &source) == KOSDEC_SFD_OK);
    struct kosdec_sfd_mpeg_stats stats;
    CHECK(kosdec_sfd_mpeg_decode_movie(video, source.video_bytes, f.count,
          NULL, reference_frame, f.frames, &stats) == KOSDEC_SFD_MPEG_OK);

    size_t work = kosdec_sfd_player_workspace_size();
    void *state = workspace(work, kosdec_sfd_player_workspace_alignment());
    size_t picture_bytes = kosdec_sfd_mpeg_stream_workspace_size();
    void *picture = workspace(picture_bytes, kosdec_sfd_mpeg_stream_workspace_alignment());
    uint8_t *coded = malloc(65536), *queue = malloc(PUSH_RING_BYTES);
    CHECK(coded && queue);
    struct kosdec_sfd_player_config config = {
        .picture_workspace = picture, .picture_workspace_bytes = picture_bytes,
        .coded = coded, .coded_bytes = 65536,
        .input_queue = queue, .input_queue_bytes = PUSH_RING_BYTES, .expose_audio = true
    };
    struct kosdec_sfd_player *p = kosdec_sfd_player_init(state, work, &config);
    CHECK(p);
    CHECK(!kosdec_sfd_player_get_decoder(NULL));
    CHECK((const void *)kosdec_sfd_player_get_decoder(p) == picture);
    CHECK(kosdec_sfd_mpeg_stream_decoded_pictures(kosdec_sfd_player_get_decoder(p)) == 0);
    size_t pool_pictures = SIZE_MAX;
    bool pool_drained = true;
    CHECK(!kosdec_sfd_player_get_decode_pool(NULL, &pool_pictures, &pool_drained));
    CHECK(!kosdec_sfd_player_get_decode_pool(p, NULL, &pool_drained));
    CHECK(!kosdec_sfd_player_get_decode_pool(p, &pool_pictures, NULL));
    CHECK(pool_pictures == SIZE_MAX && pool_drained);
    check_decode_pool(p, 0, false);
    CHECK(kosdec_sfd_player_start_stream(p) == KOSDEC_SFD_PLAYER_OK);
    size_t used;
    CHECK(kosdec_sfd_player_write(p, f.input, 17, &used) == KOSDEC_SFD_PLAYER_OK && used == 17);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);

    CHECK(kosdec_sfd_player_start_memory(p, f.input, 4) == KOSDEC_SFD_PLAYER_OK);
    union kosdec_sfd_player_output output;
    CHECK(kosdec_sfd_player_service(p, &output) == KOSDEC_SFD_PLAYER_ERROR);
    struct kosdec_sfd_player_info info;
    kosdec_sfd_player_get_info(p, &info);
    CHECK(info.state == KOSDEC_SFD_PLAYER_FAILED && info.demux_error == KOSDEC_SFD_DEMUX_TRUNCATED);
    CHECK(kosdec_sfd_player_decoded_pictures(p) == 0);
    check_decode_pool(p, 0, false);
    CHECK(kosdec_sfd_player_service(p, &output) == KOSDEC_SFD_PLAYER_ERROR);
    CHECK(kosdec_sfd_player_release(p) == KOSDEC_SFD_PLAYER_INVALID);
    CHECK(kosdec_sfd_player_stop(p) == KOSDEC_SFD_PLAYER_OK);

    check_early_stop(p, &f);
    check_memory_replacement(p, &f);
    check_decode_controls(p, &f);
    struct output_totals memory = play(p, &f, false, true);
    struct output_totals stream = play(p, &f, true, true);
    CHECK(memory.audio_packets == source.audio_packets && memory.audio_packets);
    CHECK(stream.audio_packets == memory.audio_packets && stream.audio_bytes == memory.audio_bytes &&
          stream.audio_hash == memory.audio_hash);
    check_file(p, f, path, &memory);
#ifdef MEDIA_SFD_DISC_TEST
#ifndef __DREAMCAST__
    check_pool_during_retirement(p, &f);
#endif
    check_disc(p, f, path, &memory);
#endif
    if(f.count == 6)
        check_timing(p, f, video, source.video_bytes);
    free(video);

#ifdef MEDIA_SFD_JOINT_TEST
    check_owned_joint(p, f, path, &memory);
#if defined(MEDIA_SFD_DISC_TEST) && !defined(__DREAMCAST__)
    check_owned_disc(p, f, path, &memory);
#endif
    config.input_queue = NULL;
    config.input_queue_bytes = 0;
    p = kosdec_sfd_player_init(state, work, &config);
    CHECK(p);
    CHECK(!kosdec_sfd_player_get_input_joint(p) && errno == EINVAL);
    check_joint(p, f, &memory);
#endif
    config.expose_audio = false;
    config.input_queue = NULL;
    config.input_queue_bytes = 0;
    p = kosdec_sfd_player_init(state, work, &config);
    CHECK(p && kosdec_sfd_player_start_stream(p) == KOSDEC_SFD_PLAYER_INVALID);
    struct output_totals muted = play(p, &f, false, false);
    CHECK(!muted.audio_packets && !muted.audio_bytes);
    sfd_player_begin_destroy(p);
    CHECK(!kosdec_sfd_player_get_decoder(p));
    puts("SFD DECODER VIEW PASS initialized identity, held output, stop, restart and revocation");
    printf("SFD-PLAYER PASS frames=%zu audio-packets=%zu audio-bytes=%zu\n",
           f.count, stream.audio_packets, stream.audio_bytes);
    free(queue);
    free(coded);
    free(picture);
    free(state);
    free(f.frames);
    free(input);
    return 0;
}
