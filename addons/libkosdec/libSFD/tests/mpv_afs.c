#include <kosdec/sfd_mpv_afs.h>
#include "disc_mock.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MEMBERS = 4, BASE_OFFSET = 6144, PATCH_OFFSET = 8192 };
struct archive_image {
    uint8_t *data;
    size_t bytes;
};

static ptrdiff_t memory_read(void *context, uint64_t position, void *out, size_t capacity) {
    const struct archive_image *image = context;
    if(position >= image->bytes)
        return 0;
    size_t remaining = image->bytes - position;
    size_t count = capacity < remaining ? capacity : remaining;
    memcpy(out, image->data + position, count);
    return count;
}

static void put32(uint8_t *out, uint32_t value) {
    for(unsigned i = 0; i < 4; ++i)
        out[i] = value >> (8 * i);
}

static void extent(struct archive_image *image, unsigned id, uint32_t offset, size_t bytes) {
    put32(image->data + 8 + id * 8, offset);
    put32(image->data + 12 + id * 8, bytes);
}

static struct archive_image make_archive(unsigned id, uint32_t offset,
    const uint8_t *payload, size_t bytes) {
    struct archive_image image = {.bytes = offset + bytes + 4096};
    image.data = calloc(1, image.bytes);
    assert(image.data);
    memcpy(image.data, "AFS", 3);
    put32(image.data + 4, MEMBERS);
    extent(&image, id, offset, bytes);
    memcpy(image.data + offset, payload, bytes);
    memset(image.data + offset + bytes, 0x93, 4096);
    return image;
}

struct resolution {
    const void *token;
    unsigned calls;
};

static int resolve(void *context, const char *name, void *directory, const char **path) {
    struct resolution *state = context;
    assert(!strcmp(name, "UPDATE.AFS") && directory == state->token);
    *path = "/cd/update.afs";
    ++state->calls;
    return 0;
}

static void checked_stop(struct kosdec_sfd_mpv_playlist *p) {
    int rc;
    unsigned tries = 0;
    do {
        assert(++tries < 20);
        rc = kosdec_sfd_mpv_playlist_stop(p);
    } while(rc == EAGAIN);
    assert(!rc && !kosdec_sfd_mpv_playlist_count(p));
    assert(disc_mock.opens == disc_mock.closes && disc_mock.submits == disc_mock.destroys);
}

/* Leave the final exact-byte request active, then cancel it. The
   registered descriptor must survive even after the partition is popped. */
static void cancel_tail(struct kosdec_sfd_mpv_playlist *p) {
    unsigned reads = disc_mock.byte_reads;
    unsigned cancels = disc_mock.cancels;
    unsigned closes = disc_mock.closes;
    assert(!kosdec_sfd_mpv_playlist_start(p));
    for(unsigned step = 0; disc_mock.byte_reads == reads; ++step) {
        assert(step < 10000);
        struct kosdec_sfd_mpeg_frame frame;
        enum kosdec_sfd_player_result r = kosdec_sfd_mpv_playlist_service(p, &frame);
        if(r == KOSDEC_SFD_PLAYER_VIDEO)
            assert(kosdec_sfd_mpv_playlist_release_picture(p) == KOSDEC_SFD_PLAYER_OK);
        else
            assert(r == KOSDEC_SFD_PLAYER_PROGRESS || r == KOSDEC_SFD_PLAYER_NEED_INPUT);
    }
    assert(kosdec_sfd_mpv_playlist_stop(p) == EAGAIN);
    assert(disc_mock.closes == closes && disc_mock.cancels == cancels + 1);
    checked_stop(p);
}

void sfd_test_mpv_afs(struct kosdec_sfd_mpv_playlist *p,
    const uint8_t *a, size_t a_bytes, const uint8_t *b, size_t b_bytes) {
    struct archive_image base = make_archive(0, BASE_OFFSET, a, a_bytes);
    struct archive_image patch = make_archive(1, PATCH_OFFSET, b, b_bytes);
    extent(&base, 1, BASE_OFFSET, a_bytes); /* Shadowed by the patch. */
    extent(&base, 2, 2048, 0); /* Explicit empty file. */
    extent(&base, 3, 4097, 32); /* Valid byte range, unsupported optical start. */
    struct kosdec_afs_range base_table[MEMBERS], patch_table[MEMBERS];
    struct kosdec_afs_partition base_part = {0}, patch_part = {0};
    struct kosdec_afs_registry registry = {0};
    unsigned token;
    struct resolution path = {.token = &token};
    disc_mock = (struct sfd_disc_mock){
        .source = base.data, .path = "/cd/base.afs", .length = base.bytes,
        .start = BASE_OFFSET, .span = a_bytes,
        .source_b = patch.data, .path_b = "/cd/update.afs", .length_b = patch.bytes,
        .start_b = PATCH_OFFSET, .span_b = b_bytes
    };

    assert(kosdec_afs_partition_load(&base_part, memory_read, &base, base.bytes, disc_mock.path,
        NULL, base_table, MEMBERS) == KOSDEC_AFS_OK);
    assert(kosdec_afs_partition_load(&patch_part, memory_read, &patch, patch.bytes, "UPDATE.AFS",
        &token, patch_table, MEMBERS) == KOSDEC_AFS_OK);
    assert(kosdec_afs_partition_bind(&registry, 17, &base_part) == KOSDEC_AFS_OK);
    assert(kosdec_afs_partition_add(&registry, 17, &patch_part) == KOSDEC_AFS_OK);

    assert(kosdec_sfd_mpv_playlist_entry_afs(p, &registry, 252, 0, NULL, NULL) == ENOENT);
    assert(kosdec_sfd_mpv_playlist_entry_afs(p, &registry, 17, 2, NULL, NULL) == ENODATA);
    assert(kosdec_sfd_mpv_playlist_entry_afs(p, &registry, 17, 3, NULL, NULL) == ENOTSUP);
    assert(kosdec_sfd_mpv_playlist_entry_afs(p, &registry, 17, 1, NULL, NULL) == ENOTSUP);
    assert(!kosdec_sfd_mpv_playlist_count(p) && !disc_mock.opens);

    --disc_mock.length_b;
    assert(kosdec_sfd_mpv_playlist_entry_afs(p, &registry, 17, 1, resolve, &path) == ESTALE);
    ++disc_mock.length_b;
    assert(!kosdec_sfd_mpv_playlist_count(p) && disc_mock.opens == disc_mock.closes);

    assert(!kosdec_sfd_mpv_playlist_entry_afs(p, &registry, 17, 0, NULL, NULL));
    assert(kosdec_afs_partition_pop(&registry, 17) == KOSDEC_AFS_OK);
    assert(kosdec_afs_partition_pop(&registry, 17) == KOSDEC_AFS_OK);
    cancel_tail(p);

    assert(kosdec_afs_partition_bind(&registry, 17, &base_part) == KOSDEC_AFS_OK);
    assert(kosdec_afs_partition_add(&registry, 17, &patch_part) == KOSDEC_AFS_OK);
    assert(!kosdec_sfd_mpv_playlist_entry_afs(p, &registry, 17, 0, NULL, NULL));
    assert(!kosdec_sfd_mpv_playlist_start(p));
    struct kosdec_sfd_mpeg_frame pending;
    assert(kosdec_sfd_mpv_playlist_service(p, &pending) == KOSDEC_SFD_PLAYER_NEED_INPUT);
    assert(!kosdec_sfd_mpv_playlist_entry_afs(p, &registry, 17, 1, resolve, &path));
    assert(path.calls == 2 && kosdec_sfd_mpv_playlist_count(p) == 2);
    assert(kosdec_afs_partition_pop(&registry, 17) == KOSDEC_AFS_OK);
    assert(kosdec_afs_partition_pop(&registry, 17) == KOSDEC_AFS_OK);
    memset(base_table, 0, sizeof(base_table));
    memset(patch_table, 0, sizeof(patch_table));
    assert(kosdec_sfd_mpv_playlist_release(p));

    unsigned tails = disc_mock.byte_reads;
    unsigned shown = 0;
    uint64_t pts = 0;
    for(unsigned step = 0;; ++step) {
        assert(step < 10000);
        struct kosdec_sfd_mpeg_frame frame;
        enum kosdec_sfd_player_result r = kosdec_sfd_mpv_playlist_service(p, &frame);
        if(r == KOSDEC_SFD_PLAYER_DONE)
            break;
        if(r == KOSDEC_SFD_PLAYER_ERROR)
            fprintf(stderr, "AFS playback error=%d after %u pictures\n",
                kosdec_sfd_mpv_playlist_last_error(p), shown);
        if(r == KOSDEC_SFD_PLAYER_VIDEO) {
            assert(shown < 12 && frame.index == shown && frame.timing.has_pts && frame.timing.pts == pts);
            pts += shown++ < 6 ? 3000 : 3003;
            assert(kosdec_sfd_mpv_playlist_release_picture(p) == KOSDEC_SFD_PLAYER_OK);
        } else
            assert(r == KOSDEC_SFD_PLAYER_PROGRESS || r == KOSDEC_SFD_PLAYER_NEED_INPUT);
    }
    assert(shown == 12 && pts == 36018 && disc_mock.byte_reads == tails + 2);
    checked_stop(p);
    free(patch.data);
    free(base.data);
    puts("SFD MPV AFS PASS overlay order, independent registration, exact tails and pending cancel");
}
