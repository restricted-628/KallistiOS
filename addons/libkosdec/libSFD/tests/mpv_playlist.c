#include <kosdec/sfd_mpv_playlist.h>
#ifdef MEDIA_SFD_MPV_FILE_JOINT_TEST
#include <kosdec/adx_joint.h>
#endif
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __DREAMCAST__
#include <kos/thread.h>
#else
#include "disc_mock.h"
#endif

#ifdef MEDIA_SFD_MPV_AFS_TEST
void sfd_test_mpv_afs(struct kosdec_sfd_mpv_playlist *, const uint8_t *, size_t,
    const uint8_t *, size_t);
#endif

static void *allocate(size_t bytes) {
    void *p = malloc(bytes);
    assert(p);
    return p;
}

#ifndef __DREAMCAST__
static uint8_t *read_file(const char *path, size_t *bytes) {
    FILE *f = fopen(path, "rb");
    assert(f && fseek(f, 0, SEEK_END) == 0);
    long len = ftell(f);
    assert(len >= 16 && fseek(f, 0, SEEK_SET) == 0);
    *bytes = len;
    uint8_t *data = allocate(*bytes);
    assert(fread(data, 1, *bytes, f) == *bytes && fclose(f) == 0);
    return data;
}

static uint64_t hash_bytes(uint64_t hash, const uint8_t *pixels, size_t bytes) {
    for(size_t i = 0; i < bytes; ++i)
        hash = (hash ^ pixels[i]) * UINT64_C(1099511628211);
    return hash;
}

static int oracle(const uint8_t *pixels, size_t frame, void *context) {
    uint64_t *hashes = context;
    hashes[frame] = hash_bytes(UINT64_C(14695981039346656037), pixels,
        KOSDEC_SFD_MPEG_FRAME_BYTES);
    return 0;
}
#endif

static void stop(struct kosdec_sfd_mpv_playlist *p) {
    int r;
    unsigned attempts = 0;
    while((r = kosdec_sfd_mpv_playlist_stop(p)) == EAGAIN) {
        assert(++attempts < 10000);
#ifdef __DREAMCAST__
        thd_pass();
#endif
    }
    assert(!r && !kosdec_sfd_mpv_playlist_count(p));
}

/* Repeat is sampled at read end, before display-order codec drain. */
static void play(struct kosdec_sfd_mpv_playlist *p, size_t first, size_t second,
    const uint64_t *hashes, unsigned ticks_a, unsigned ticks_b,
    bool repeat, bool disable_before_read) {
    size_t count = 0;
    unsigned retried = 0;
    uint64_t hash = 0, time = 0;
    bool read_end_before_picture_end = false;
    size_t want = first + second;
    if(!repeat || disable_before_read)
        assert(kosdec_sfd_mpv_playlist_release(p));
    for(size_t turn = 0;; ++turn) {
        assert(turn < 400000);
        struct kosdec_sfd_mpeg_frame frame;
        enum kosdec_sfd_player_result r = kosdec_sfd_mpv_playlist_service(p, &frame);
        size_t slots = kosdec_sfd_mpv_playlist_count(p);
        if(r == KOSDEC_SFD_PLAYER_DONE)
            break;
        if(r == KOSDEC_SFD_PLAYER_ERROR) {
            fprintf(stderr, "SFD MPV failure after %zu frames, errno=%d\n", count,
                kosdec_sfd_mpv_playlist_last_error(p));
            abort();
        }
        if(r == KOSDEC_SFD_PLAYER_NEED_INPUT || r == KOSDEC_SFD_PLAYER_PROGRESS) {
            retried += r == KOSDEC_SFD_PLAYER_NEED_INPUT;
#ifdef __DREAMCAST__
            if(r == KOSDEC_SFD_PLAYER_NEED_INPUT)
                thd_pass();
#endif
            continue;
        }
        assert(r == KOSDEC_SFD_PLAYER_VIDEO);
        assert(count < want && frame.index == count && frame.timing.has_pts &&
               !frame.timing.has_dts && frame.timing.pts == time);
        if(count < first && slots == (second != 0))
            read_end_before_picture_end = true;
        if(repeat && !disable_before_read && count + 1 == first) {
            /* The first read ended and the next instance is already queued. */
            assert(kosdec_sfd_mpv_playlist_set_repeat(p, false));
            assert(kosdec_sfd_mpv_playlist_release(p));
        }
        if(!count) {
            assert(kosdec_sfd_mpv_playlist_stop(p) == EBUSY);
            assert(kosdec_sfd_mpv_playlist_service(p, &frame) == KOSDEC_SFD_PLAYER_BUSY);
        }
#ifndef __DREAMCAST__
        hash = hash_bytes(UINT64_C(14695981039346656037), frame.y, 320 * 240);
        hash = hash_bytes(hash, frame.cb, 160 * 120);
        hash = hash_bytes(hash, frame.cr, 160 * 120);
        if(hashes)
            assert(hash == hashes[count % first]);
#else
        (void)hashes;
#endif
        time += count < first ? ticks_a : ticks_b;
        ++count;
        assert(kosdec_sfd_mpv_playlist_release_picture(p) == KOSDEC_SFD_PLAYER_OK);
    }
    assert(retried && count == want && (repeat || read_end_before_picture_end) &&
           !kosdec_sfd_mpv_playlist_count(p));
    printf("SFD MPV PASS pictures=%zu ticks=%llu last-hash=%llu repeat=%u\n", count,
           (unsigned long long)time, (unsigned long long)hash, repeat);
    stop(p);
}

#ifndef __DREAMCAST__
static void cutoff_boundary(struct kosdec_sfd_mpv_playlist *p,
    struct kosdec_sfd_player *title, const uint64_t *hashes) {
    assert(!kosdec_sfd_mpv_playlist_entry_file(p, "/cd/a.m1v"));
    assert(!kosdec_sfd_mpv_playlist_entry_file(p, "/cd/b.m1v"));
    assert(!kosdec_sfd_mpv_playlist_start(p));
    assert(kosdec_sfd_mpv_playlist_release(p));
    size_t count = 0;
    for(unsigned turn = 0;; ++turn) {
        assert(turn < 10000);
        struct kosdec_sfd_mpeg_frame frame;
        enum kosdec_sfd_player_result r = kosdec_sfd_mpv_playlist_service(p, &frame);
        if(r == KOSDEC_SFD_PLAYER_DONE)
            break;
        if(r != KOSDEC_SFD_PLAYER_VIDEO) {
            assert(r == KOSDEC_SFD_PLAYER_PROGRESS || r == KOSDEC_SFD_PLAYER_NEED_INPUT);
            continue;
        }
        const size_t picture = count + (count >= 4);
        uint64_t expected_time = picture < 6 ? picture * UINT64_C(3000) :
            18000 + (picture - 6) * UINT64_C(3003);
        assert(count < 11 && frame.index == count && frame.timing.has_pts &&
               frame.timing.pts == expected_time);
        uint64_t hash = hash_bytes(UINT64_C(14695981039346656037), frame.y, 320 * 240);
        hash = hash_bytes(hash, frame.cb, 160 * 120);
        hash = hash_bytes(hash, frame.cr, 160 * 120);
        assert(hash == hashes[picture % 6]);
        assert(kosdec_sfd_mpv_playlist_release_picture(p) == KOSDEC_SFD_PLAYER_OK);
        if(++count == 4)
            assert(kosdec_sfd_player_set_adaptive_skip(title, true, 12001, 1));
        if(count == 5)
            assert(kosdec_sfd_player_skipped_pictures(title) == 1);
    }
    assert(count == 11);
    stop(p);
    puts("SFD PLAYLIST MPV CODED TIME PASS discarded terminal coded B, next clip 18000");
}

static void repeat_queue(struct kosdec_sfd_mpv_playlist *p, const uint64_t *hashes) {
    assert(!kosdec_sfd_mpv_playlist_entry_file(p, "/cd/a.m1v"));
    assert(!kosdec_sfd_mpv_playlist_entry_file(p, "/cd/b.m1v"));
    assert(!kosdec_sfd_mpv_playlist_start(p));
    size_t count = 0;
    uint64_t pts = 0;
    for(unsigned turn = 0;; ++turn) {
        assert(turn < 10000);
        struct kosdec_sfd_mpeg_frame frame;
        enum kosdec_sfd_player_result r = kosdec_sfd_mpv_playlist_service(p, &frame);
        if(r == KOSDEC_SFD_PLAYER_DONE)
            break;
        if(r != KOSDEC_SFD_PLAYER_VIDEO) {
            assert(r == KOSDEC_SFD_PLAYER_PROGRESS || r == KOSDEC_SFD_PLAYER_NEED_INPUT);
            continue;
        }
        assert(count < 24 && frame.index == count && frame.timing.has_pts &&
               frame.timing.pts == pts);
        uint64_t hash = hash_bytes(UINT64_C(14695981039346656037), frame.y, 320 * 240);
        hash = hash_bytes(hash, frame.cb, 160 * 120);
        hash = hash_bytes(hash, frame.cr, 160 * 120);
        assert(hash == hashes[count % 6]);
        pts += count % 12 < 6 ? 3000 : 3003;
        assert(kosdec_sfd_mpv_playlist_release_picture(p) == KOSDEC_SFD_PLAYER_OK);
        ++count;
        if(count == 1 || count == 13) {
            /* First displayed A picture, before its read-end on each lap. */
            assert(kosdec_sfd_mpv_playlist_count(p) == 2);
            assert(kosdec_sfd_mpv_playlist_set_repeat(p, count == 1));
            if(count == 1)
                assert(kosdec_sfd_mpv_playlist_release(p));
        }
    }
    assert(count == 24 && pts == 72036 && !kosdec_sfd_mpv_playlist_count(p));
    stop(p);
    puts("SFD PLAYLIST REPEAT PASS release preserves repeat, explicit repeat-off drains A/B/A/B");
}

static void late_entry(struct kosdec_sfd_mpv_playlist *p, const uint64_t *hashes) {
    assert(!kosdec_sfd_mpv_playlist_start(p));
    struct kosdec_sfd_mpeg_frame empty;
    assert(kosdec_sfd_mpv_playlist_service(p, &empty) == KOSDEC_SFD_PLAYER_NEED_INPUT);
    assert(!kosdec_sfd_mpv_playlist_entry_file(p, "/cd/a.m1v"));
    size_t count = 0;
    bool appended = false;
    const unsigned canceled = disc_mock.cancels;
    for(unsigned turn = 0;; ++turn) {
        assert(turn < 10000);
        struct kosdec_sfd_mpeg_frame frame;
        enum kosdec_sfd_player_result r = kosdec_sfd_mpv_playlist_service(p, &frame);
        if(r == KOSDEC_SFD_PLAYER_DONE)
            break;
        if(r != KOSDEC_SFD_PLAYER_VIDEO) {
            assert(r == KOSDEC_SFD_PLAYER_PROGRESS || r == KOSDEC_SFD_PLAYER_NEED_INPUT);
            if(!appended && r == KOSDEC_SFD_PLAYER_NEED_INPUT && count == 6 &&
               !kosdec_sfd_mpv_playlist_count(p)) {
                /* Depleting an open queue is neither terminal nor release. */
                assert(kosdec_sfd_mpv_playlist_service(p, &frame) == KOSDEC_SFD_PLAYER_NEED_INPUT);
                assert(kosdec_sfd_mpv_playlist_release(p));
                assert(!kosdec_sfd_mpv_playlist_entry_file(p, "/cd/b.m1v"));
                assert(kosdec_sfd_mpv_playlist_count(p) == 1);
                appended = true;
            }
            continue;
        }
        const uint64_t pts = count < 6 ? count * UINT64_C(3000) :
            18000 + (count - 6) * UINT64_C(3003);
        assert(count < 12 && frame.index == count && frame.timing.has_pts && frame.timing.pts == pts);
        uint64_t hash = hash_bytes(UINT64_C(14695981039346656037), frame.y, 320 * 240);
        hash = hash_bytes(hash, frame.cb, 160 * 120);
        hash = hash_bytes(hash, frame.cr, 160 * 120);
        assert(hash == hashes[count % 6]);
        assert(kosdec_sfd_mpv_playlist_release_picture(p) == KOSDEC_SFD_PLAYER_OK);
        ++count;
    }
    assert(appended && count == 12 && !kosdec_sfd_mpv_playlist_count(p));
    assert(disc_mock.cancels == canceled && disc_mock.submits == disc_mock.destroys &&
           disc_mock.opens == disc_mock.closes);
    assert(kosdec_sfd_mpv_playlist_entry_file(p, "/cd/a.m1v") == EBUSY);
    stop(p);
    puts("SFD PLAYLIST LINK RELEASE PASS empty start and wait, late admission after release and finite drain");
}

static void active_replacement(struct kosdec_sfd_mpv_playlist *p, const uint64_t *hashes) {
    assert(!kosdec_sfd_mpv_playlist_start_repeat(p, "/cd/a.m1v"));
    struct kosdec_sfd_mpeg_frame frame;
    enum kosdec_sfd_player_result r;
    unsigned turn = 0;
    do {
        assert(++turn < 10000);
        r = kosdec_sfd_mpv_playlist_service(p, &frame);
        assert(r == KOSDEC_SFD_PLAYER_VIDEO || r == KOSDEC_SFD_PLAYER_NEED_INPUT ||
               r == KOSDEC_SFD_PLAYER_PROGRESS);
    } while(r != KOSDEC_SFD_PLAYER_VIDEO);

    const unsigned busy_opens = disc_mock.opens, busy_closes = disc_mock.closes;
    assert(kosdec_sfd_mpv_playlist_start_repeat(p, "/cd/b.m1v") == EBUSY);
    assert(disc_mock.opens == busy_opens && disc_mock.closes == busy_closes);
    assert(kosdec_sfd_mpv_playlist_release_picture(p) == KOSDEC_SFD_PLAYER_OK);
    stop(p);

    assert(!kosdec_sfd_mpv_playlist_start_repeat(p, "/cd/a.m1v"));
    assert(!kosdec_sfd_mpv_playlist_entry_file(p, "/cd/a.m1v"));
    assert(kosdec_sfd_mpv_playlist_service(p, &frame) == KOSDEC_SFD_PLAYER_NEED_INPUT);
    const unsigned opens = disc_mock.opens, closes = disc_mock.closes, cancels = disc_mock.cancels;
    assert(kosdec_sfd_mpv_playlist_start_repeat(p, "/cd/b.m1v") == EAGAIN);
    assert(disc_mock.opens == opens && disc_mock.closes == closes &&
           disc_mock.cancels == cancels + 1 && kosdec_sfd_mpv_playlist_count(p) == 2);
    assert(kosdec_sfd_mpv_playlist_service(p, &frame) == KOSDEC_SFD_PLAYER_BUSY);
    turn = 0;
    int error;
    do {
        assert(++turn < 20);
        error = kosdec_sfd_mpv_playlist_start_repeat(p, "/cd/b.m1v");
    } while(error == EAGAIN);
    assert(!error && kosdec_sfd_mpv_playlist_count(p) == 1 &&
           disc_mock.opens == opens + 1 && disc_mock.closes == closes + 2);
    play(p, 6, 6, hashes, 3003, 3003, true, false);
    puts("SFD PLAYLIST ACTIVE REPLACE PASS held loan, pending DMA, fresh 29.97 Hz repeat");
}

static void limits(struct kosdec_sfd_mpv_playlist *p) {
    assert(!kosdec_sfd_mpv_playlist_start(p));
    assert(kosdec_sfd_mpv_playlist_release(p));
    struct kosdec_sfd_mpeg_frame empty;
    assert(kosdec_sfd_mpv_playlist_service(p, &empty) == KOSDEC_SFD_PLAYER_DONE);
    stop(p);

    assert(kosdec_sfd_mpv_playlist_entry_file(p, "/cd/missing.m1v") == ENOENT);
    for(unsigned i = 0; i < KOSDEC_SFD_MPV_PLAYLIST_MAX_FILES; ++i)
        assert(!kosdec_sfd_mpv_playlist_entry_file(p, "/cd/a.m1v"));
    assert(kosdec_sfd_mpv_playlist_count(p) == KOSDEC_SFD_MPV_PLAYLIST_MAX_FILES);
    assert(kosdec_sfd_mpv_playlist_entry_file(p, "/cd/a.m1v") == ENOSPC);
    stop(p);
    assert(disc_mock.opens == disc_mock.closes && !disc_mock.submits);

    assert(!kosdec_sfd_mpv_playlist_start_repeat(p, "/cd/a.m1v"));
    struct kosdec_sfd_mpeg_frame frame;
    assert(kosdec_sfd_mpv_playlist_service(p, &frame) == KOSDEC_SFD_PLAYER_NEED_INPUT);
    assert(kosdec_sfd_mpv_playlist_stop(p) == EAGAIN &&
           kosdec_sfd_mpv_playlist_count(p) == 1);
    stop(p);
    assert(disc_mock.cancels == 1 && disc_mock.submits == disc_mock.destroys &&
           disc_mock.opens == disc_mock.closes);
}

static void named_mpv(struct kosdec_sfd_player *title, struct kosdec_sfd_disc_file *file,
    const char *vfs_path, const char *direct_path, const uint64_t *hashes) {
    for(unsigned direct = 0; direct < 2; ++direct) {
        assert((direct ? kosdec_sfd_player_start_disc_file(title, file, direct_path) :
               kosdec_sfd_player_start_file(title, vfs_path)) == KOSDEC_SFD_PLAYER_OK);
        unsigned shown = 0;
        for(unsigned step = 0;; ++step) {
            assert(step < 400000);
            union kosdec_sfd_player_output output;
            enum kosdec_sfd_player_result r = kosdec_sfd_player_service(title, &output);
            if(r == KOSDEC_SFD_PLAYER_DONE)
                break;
            if(r != KOSDEC_SFD_PLAYER_VIDEO) {
                assert(r == KOSDEC_SFD_PLAYER_PROGRESS || r == KOSDEC_SFD_PLAYER_NEED_INPUT);
                continue;
            }
            const struct kosdec_sfd_mpeg_frame *f = &output.video;
            assert(shown < 6 && f->index == shown && f->timing.has_pts &&
                   f->timing.pts == shown * UINT64_C(3000));
            uint64_t pixels = hash_bytes(UINT64_C(14695981039346656037), f->y, 320 * 240);
            pixels = hash_bytes(pixels, f->cb, 160 * 120);
            assert(hash_bytes(pixels, f->cr, 160 * 120) == hashes[shown++]);
            assert(kosdec_sfd_player_release(title) == KOSDEC_SFD_PLAYER_OK);
        }
        assert(shown == 6 && kosdec_sfd_player_stop(title) == KOSDEC_SFD_PLAYER_OK);
    }
    assert(disc_mock.opens == disc_mock.closes &&
           disc_mock.submits && disc_mock.submits == disc_mock.destroys);
    puts("SFD RAW NAMED PASS VFS and direct with fragmented source probe");
}

static void prefetch_controls(struct kosdec_sfd_mpv_playlist *p, bool reject_next) {
    assert(!kosdec_sfd_mpv_playlist_entry_file(p, "/cd/a.m1v"));
    assert(!kosdec_sfd_mpv_playlist_entry_file(p, "/cd/b.m1v"));
    assert(!kosdec_sfd_mpv_playlist_start(p));
    unsigned cancel = disc_mock.cancels;
    disc_mock.read_error_b = reject_next ? EIO : 0;
    unsigned count = 0;
    for(unsigned turn = 0;; ++turn) {
        assert(turn < 10000);
        struct kosdec_sfd_mpeg_frame frame;
        enum kosdec_sfd_player_result r = kosdec_sfd_mpv_playlist_service(p, &frame);
        if(r == KOSDEC_SFD_PLAYER_VIDEO) {
            assert(frame.index == count++);
            assert(kosdec_sfd_mpv_playlist_release_picture(p) == KOSDEC_SFD_PLAYER_OK);
        } else if(r == KOSDEC_SFD_PLAYER_ERROR) {
            assert(reject_next && count == 6 && kosdec_sfd_mpv_playlist_last_error(p) == EIO);
            break;
        } else
            assert(r == KOSDEC_SFD_PLAYER_PROGRESS || r == KOSDEC_SFD_PLAYER_NEED_INPUT);
        if(!reject_next && kosdec_sfd_mpv_playlist_count(p) == 1 &&
           disc_mock.submits > disc_mock.destroys) {
            unsigned closed = disc_mock.closes;
            assert(count < 6 && kosdec_sfd_mpv_playlist_stop(p) == EAGAIN);
            assert(disc_mock.cancels == cancel + 1 && disc_mock.closes == closed);
            break;
        }
    }
    stop(p);
    assert(disc_mock.opens == disc_mock.closes && disc_mock.submits == disc_mock.destroys);
    disc_mock.read_error_b = 0;
}
#endif

int main(int argc, char **argv) {
    const char *name_a = "/cd/a.m1v", *name_b = "/cd/b.m1v";
    const uint64_t *hashes = NULL;
    size_t first = 6, second = 6;
    unsigned ticks_a = 3000, ticks_b = 3003;
#ifndef __DREAMCAST__
    size_t a_bytes, b_bytes = 0;
    assert(argc == 2 || argc == 5);
    uint8_t *a = read_file(argv[1], &a_bytes);
    uint8_t *b;
    uint64_t expected[6];
    if(argc == 2) {
        b_bytes = a_bytes + 1032;
        b = calloc(1, b_bytes);
        assert(b);
        memcpy(b, a, a_bytes);
        b[7] = (b[7] & 0xf0u) | 4;
        memcpy(b + a_bytes, a + a_bytes - 4, 4);
        const char marker[] = "SofdecVideoStream for Dreamcast";
        memcpy(b + b_bytes - sizeof(marker), marker, sizeof(marker));
        struct kosdec_sfd_mpeg_stats stats;
        assert(kosdec_sfd_mpeg_decode(a, a_bytes, first, NULL, oracle, expected, &stats) ==
               KOSDEC_SFD_MPEG_OK);
        hashes = expected;
    } else {
        b = read_file(argv[2], &b_bytes);
        first = strtoul(argv[3], NULL, 10);
        second = strtoul(argv[4], NULL, 10);
        ticks_a = (a[7] & 15u) == 4 ? 3003 : 3000;
        ticks_b = (b[7] & 15u) == 4 ? 3003 : 3000;
    }
    disc_mock = (struct sfd_disc_mock){.source = a, .path = name_a, .length = a_bytes,
        .source_b = b, .path_b = name_b, .length_b = b_bytes};
#else
    (void)argc;
    (void)argv;
#endif

    size_t title_size = kosdec_sfd_player_workspace_size();
    size_t decoder_size = kosdec_sfd_mpeg_stream_workspace_size();
    size_t file_size = kosdec_sfd_disc_file_workspace_size();
    size_t playlist_size = kosdec_sfd_mpv_playlist_workspace_size();
    void *title_mem = allocate(title_size), *decoder_mem = allocate(decoder_size);
    void *file_mem_a = allocate(file_size), *file_mem_b = allocate(file_size);
    void *playlist_mem = allocate(playlist_size);
    uint8_t *coded = allocate(65536), queue[4093];
    static _Alignas(32) uint8_t staging_a[8192], staging_b[8192];
    struct kosdec_sfd_player_config config = {
        .picture_workspace = decoder_mem, .picture_workspace_bytes = decoder_size,
        .coded = coded, .coded_bytes = 65536, .input_queue = queue, .input_queue_bytes = sizeof(queue)
    };
    struct kosdec_sfd_player *title = kosdec_sfd_player_init(title_mem, title_size, &config);
#ifdef MEDIA_SFD_MPV_FILE_JOINT_TEST
    struct kosdec_adx_joint *joint = kosdec_sfd_player_get_input_joint(title);
    assert(joint);
#endif
    struct kosdec_sfd_disc_file *file_a = kosdec_sfd_disc_file_init(file_mem_a, file_size,
        staging_a, sizeof(staging_a), 2000);
    struct kosdec_sfd_disc_file *file_b = kosdec_sfd_disc_file_init(file_mem_b, file_size,
        staging_b, sizeof(staging_b), 2000);
    struct kosdec_sfd_mpv_playlist *p = kosdec_sfd_mpv_playlist_init(playlist_mem, playlist_size,
        title, file_a, file_b);
    assert(p);
#ifndef __DREAMCAST__
    if(argc == 2) {
        struct sfd_disc_mock fresh = disc_mock;
        struct kosdec_sfd_player_config narrow = config;
        narrow.input_queue_bytes = 3;
        assert(kosdec_sfd_player_init(title_mem, title_size, &narrow) == title);
#ifdef MEDIA_SFD_MPV_FILE_JOINT_TEST
        assert(kosdec_sfd_player_get_input_joint(title) == joint);
#endif
        named_mpv(title, file_a, argv[1], name_a, hashes);
#ifdef MEDIA_SFD_MPV_FILE_JOINT_TEST
        assert(kosdec_sfd_player_close_input_joint(title) == KOSDEC_SFD_PLAYER_OK);
#endif
        assert(kosdec_sfd_player_init(title_mem, title_size, &config) == title);
#ifdef MEDIA_SFD_MPV_FILE_JOINT_TEST
        assert(kosdec_sfd_player_get_input_joint(title) == joint);
#endif
        disc_mock = fresh;

        disc_mock.bios = true;
        assert(kosdec_sfd_mpv_playlist_entry_file(p, name_a) == ENOTSUP);
        assert(!kosdec_sfd_mpv_playlist_entry_vfs_file(p, name_a));
        assert(!kosdec_sfd_mpv_playlist_start(p));
        disc_mock.bios = false;
        assert(!kosdec_sfd_mpv_playlist_entry_file(p, name_b));
        play(p, first, second, hashes, ticks_a, ticks_b, false, false);
        stop(p);
        assert(disc_mock.opens == 2 && disc_mock.closes == 2 && disc_mock.submits == disc_mock.destroys);
        disc_mock = fresh;
        puts("SFD MPV PROVIDER PASS VFS registration, late direct entry, cross-provider PTS");

        limits(p);
        prefetch_controls(p, false);
        prefetch_controls(p, true);
        cutoff_boundary(p, title, hashes);
        repeat_queue(p, hashes);
        late_entry(p, hashes);
        active_replacement(p, hashes);
        puts("SFD MPV CONTROL PASS 16-slot capacity, read-end count, guarded prefetch stop and next-file fault");
    }
#endif
    assert(!kosdec_sfd_mpv_playlist_entry_file(p, name_a));
    assert(!kosdec_sfd_mpv_playlist_start(p));
    assert(!kosdec_sfd_mpv_playlist_entry_file(p, name_b));
    assert(kosdec_sfd_mpv_playlist_count(p) == 2);
    play(p, first, second, hashes, ticks_a, ticks_b, false, false);
    assert(!kosdec_sfd_mpv_playlist_start_repeat(p, name_a));
    play(p, first, first, hashes, ticks_a, ticks_a, true, false);
    assert(!kosdec_sfd_mpv_playlist_start_repeat(p, name_a));
    assert(kosdec_sfd_mpv_playlist_set_repeat(p, false));
    play(p, first, 0, hashes, ticks_a, ticks_a, true, true);

#ifndef __DREAMCAST__
    assert(disc_mock.opens == disc_mock.closes && disc_mock.submits == disc_mock.destroys);
#ifdef MEDIA_SFD_MPV_AFS_TEST
    if(argc == 2)
        sfd_test_mpv_afs(p, a, a_bytes, b, b_bytes);
#endif
    free(b);
    free(a);
#endif
#ifdef MEDIA_SFD_MPV_FILE_JOINT_TEST
    struct kosdec_adx_joint_info info;
    assert(kosdec_sfd_player_get_input_joint(title) == joint);
    assert(kosdec_adx_joint_query(joint, &info) == KOSDEC_ADX_JOINT_OK &&
        !info.sealed && info.available[KOSDEC_ADX_JOINT_FREE] == sizeof(queue));
    assert(kosdec_sfd_player_close_input_joint(title) == KOSDEC_SFD_PLAYER_OK);
    puts("SFD MPV OWNED FILE JOINT PASS");
#endif
    free(coded);
    free(playlist_mem);
    free(file_mem_b);
    free(file_mem_a);
    free(decoder_mem);
    free(title_mem);
    return 0;
}
