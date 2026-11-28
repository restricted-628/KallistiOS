#include <kosdec/adx_joint.h>
#include <kosdec/sfd_player.h>
#include <kosdec/sfd_present.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PICTURES = 6, CODED_BYTES = 48 * 1024, RING_BYTES = 257, FOOTER_BYTES = 1032 };

struct playback {
    struct kosdec_sfd_player *player;
    struct kosdec_sfd_present *present;
    const uint8_t *expected;
    size_t shown;
    unsigned second_clip_lead;
    bool skip_last_b;
};

static int collect(const uint8_t *pixels, size_t index, void *context) {
    assert(index < PICTURES);
    memcpy((uint8_t *)context + index * KOSDEC_SFD_MPEG_FRAME_BYTES,
        pixels, KOSDEC_SFD_MPEG_FRAME_BYTES);
    return 0;
}

static void *workspace(size_t size, size_t alignment) {
    void *p = aligned_alloc(alignment, (size + alignment - 1) / alignment * alignment);
    assert(p);
    return p;
}

static enum kosdec_sfd_player_result drain(struct playback *p) {
    uint64_t first_clip_ticks = PICTURES * UINT64_C(3000);
    for(unsigned i = 0; i < 256; ++i) {
        union kosdec_sfd_player_output output;
        enum kosdec_sfd_player_result r = kosdec_sfd_player_service(p->player, &output);
        if(r == KOSDEC_SFD_PLAYER_PROGRESS)
            continue;
        if(r != KOSDEC_SFD_PLAYER_VIDEO)
            return r;
        const struct kosdec_sfd_mpeg_frame *f = &output.video;
        unsigned y_bytes = KOSDEC_SFD_MPEG_WIDTH * KOSDEC_SFD_MPEG_HEIGHT;
        unsigned c_bytes = y_bytes / 4;
        assert(p->shown < 2 * PICTURES);
        size_t picture = p->shown + (p->skip_last_b && p->shown >= 4);
        const uint8_t *pixels = p->expected + picture % PICTURES * KOSDEC_SFD_MPEG_FRAME_BYTES;
        assert(!memcmp(f->y, pixels, y_bytes));
        assert(!memcmp(f->cb, pixels + y_bytes, c_bytes));
        assert(!memcmp(f->cr, pixels + y_bytes + c_bytes, c_bytes));
        assert(f->index == p->shown && f->timing.has_pts && !f->timing.has_dts);
        uint64_t pts = picture < PICTURES ? picture * UINT64_C(3000) :
            first_clip_ticks + (picture - PICTURES + p->second_clip_lead) * UINT64_C(3003);
        assert(f->timing.pts == pts);
        assert(kosdec_sfd_player_decoded_pictures(p->player) >= ++p->shown);
        assert(kosdec_sfd_player_pending_pictures(p->player) >= 1);
        assert(kosdec_sfd_player_stop(p->player) == KOSDEC_SFD_PLAYER_BUSY);
        assert(kosdec_sfd_player_release(p->player) == KOSDEC_SFD_PLAYER_OK);
        if(p->present && p->shown == 4) {
            assert(kosdec_sfd_present_observe_vsync(p->present, true, 8));
            assert(kosdec_sfd_title_observe_decode_clock(p->player, p->present, p->skip_last_b));
        }
    }
    assert(!"linked MPV service failed to reach a wait state");
    return KOSDEC_SFD_PLAYER_ERROR;
}

static void feed(struct playback *p, struct kosdec_adx_joint *joint,
    const uint8_t *data, size_t bytes) {
    while(bytes) {
        struct kosdec_adx_chunk chunk;
        size_t offer = bytes < 71 ? bytes : 71;
        assert(kosdec_adx_joint_get(joint, KOSDEC_ADX_JOINT_FREE, offer,
            &chunk) == KOSDEC_ADX_JOINT_OK && chunk.bytes);
        memcpy(chunk.data, data, chunk.bytes);
        assert(kosdec_adx_joint_put(joint, &chunk) == KOSDEC_ADX_JOINT_OK);
        bytes -= chunk.bytes;
        data += chunk.bytes;
        assert(drain(p) == KOSDEC_SFD_PLAYER_NEED_INPUT);
    }
}

static void check_bad_tail(struct playback *p, uint8_t *input, size_t bytes,
                           enum kosdec_sfd_mpeg_stream_result error) {
    struct kosdec_adx_joint joint;
    assert(kosdec_adx_joint_memory_init(&joint, input, bytes) == KOSDEC_ADX_JOINT_OK);
    assert(kosdec_adx_joint_finish(&joint) == KOSDEC_ADX_JOINT_OK);
    assert(kosdec_sfd_player_start_linked_mpv_joint(p->player, &joint) == KOSDEC_SFD_PLAYER_OK);
    p->shown = 0;
    assert(drain(p) == KOSDEC_SFD_PLAYER_ERROR && p->shown == PICTURES);
    struct kosdec_sfd_player_info info;
    kosdec_sfd_player_get_info(p->player, &info);
    assert(info.state == KOSDEC_SFD_PLAYER_FAILED && info.picture_error == error);
    assert(kosdec_sfd_player_stop(p->player) == KOSDEC_SFD_PLAYER_OK);
    assert(kosdec_adx_joint_close(&joint) == KOSDEC_ADX_JOINT_OK);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    FILE *file = fopen(argv[1], "rb");
    assert(file && !fseek(file, 0, SEEK_END));
    long length = ftell(file);
    assert(length > 16 && length < CODED_BYTES && !fseek(file, 0, SEEK_SET));
    size_t bytes = (size_t)length;
    uint8_t *input = calloc(1, 2 * bytes + FOOTER_BYTES);
    assert(input && fread(input, 1, bytes, file) == bytes && !fclose(file));
    uint8_t *footer = input + bytes;
    memcpy(footer, "\0\0\1\267", 4);
    static const char marker[] = "SofdecVideoStream for Dreamcast";
    memcpy(footer + FOOTER_BYTES - sizeof(marker), marker, sizeof(marker));
    uint8_t *second = footer + FOOTER_BYTES;
    memcpy(second, input, bytes);
    assert((second[7] & 15) == 5);
    second[7] = (second[7] & 0xf0) | 4;

    uint8_t *pictures = malloc(PICTURES * KOSDEC_SFD_MPEG_FRAME_BYTES);
    assert(pictures);
    struct kosdec_sfd_mpeg_stats stats;
    assert(kosdec_sfd_mpeg_decode(input, bytes, PICTURES, NULL, collect, pictures, &stats) ==
        KOSDEC_SFD_MPEG_OK);

    size_t picture_bytes = kosdec_sfd_mpeg_stream_workspace_size();
    void *picture = workspace(picture_bytes, kosdec_sfd_mpeg_stream_workspace_alignment());
    uint8_t *coded = malloc(CODED_BYTES);
    assert(coded);
    size_t player_bytes = kosdec_sfd_player_workspace_size();
    void *player = workspace(player_bytes, kosdec_sfd_player_workspace_alignment());
    struct kosdec_sfd_player_config config = {
        .picture_workspace = picture, .picture_workspace_bytes = picture_bytes,
        .coded = coded, .coded_bytes = CODED_BYTES
    };
    struct playback p = {
        .player = kosdec_sfd_player_init(player, player_bytes, &config), .expected = pictures
    };
    assert(p.player);

    struct kosdec_adx_joint joint;
    uint8_t ring[RING_BYTES];
    assert(kosdec_adx_joint_ring_init(&joint, ring, sizeof(ring), 0) == KOSDEC_ADX_JOINT_OK);
    assert(kosdec_sfd_player_start_linked_mpv_joint(p.player, &joint) == KOSDEC_SFD_PLAYER_OK);
    assert(kosdec_sfd_player_finish_input(p.player) == KOSDEC_SFD_PLAYER_INVALID);
    assert(drain(&p) == KOSDEC_SFD_PLAYER_NEED_INPUT);
    feed(&p, &joint, input, bytes - 1);
    assert(p.shown < PICTURES);
    feed(&p, &joint, input + bytes - 1, 1);
    assert(p.shown == PICTURES && kosdec_sfd_player_pending_pictures(p.player) == 0);
    assert(kosdec_sfd_player_set_adaptive_skip(p.player, false, 0, 0));
    assert(!kosdec_sfd_player_set_adaptive_skip(p.player, true, UINT64_C(1) << 33, 1));
    size_t queued = SIZE_MAX;
    bool drained = true;
    assert(kosdec_sfd_player_get_decode_pool(p.player, &queued, &drained) && !queued && !drained);
    assert(kosdec_sfd_player_pause(p.player, true) == KOSDEC_SFD_PLAYER_OK);
    assert(drain(&p) == KOSDEC_SFD_PLAYER_PAUSED);
    assert(kosdec_sfd_player_pause(p.player, false) == KOSDEC_SFD_PLAYER_OK);
    assert(drain(&p) == KOSDEC_SFD_PLAYER_NEED_INPUT);
    feed(&p, &joint, footer, 2);
    feed(&p, &joint, footer + 2, FOOTER_BYTES - 2);
    feed(&p, &joint, second, 1);
    feed(&p, &joint, second + 1, bytes - 1);
    assert(p.shown == 2 * PICTURES);
    feed(&p, &joint, footer, FOOTER_BYTES);
    assert(kosdec_adx_joint_finish(&joint) == KOSDEC_ADX_JOINT_OK);
    assert(drain(&p) == KOSDEC_SFD_PLAYER_DONE);
    assert(kosdec_sfd_player_get_decode_pool(p.player, &queued, &drained) && !queued && drained);
    assert(kosdec_sfd_player_decoded_pictures(p.player) == 2 * PICTURES);
    assert(kosdec_adx_joint_close(&joint) == KOSDEC_ADX_JOINT_OK);
    assert(kosdec_sfd_player_stop(p.player) == KOSDEC_SFD_PLAYER_OK);
    assert(kosdec_sfd_player_decoded_pictures(p.player) == 2 * PICTURES);

    /* Defer release through an unfinished metadata footer. The joint
       stays writable after DONE, with every DATA loan settled. */
    assert(kosdec_adx_joint_ring_init(&joint, ring, sizeof(ring), 0) == KOSDEC_ADX_JOINT_OK);
    assert(kosdec_sfd_player_start_linked_mpv_joint(p.player, &joint) == KOSDEC_SFD_PLAYER_OK);
    p.shown = 0;
    feed(&p, &joint, input, bytes);
    feed(&p, &joint, footer, FOOTER_BYTES - 1);
    assert(kosdec_sfd_player_release_linked_mpv(p.player));
    assert(drain(&p) == KOSDEC_SFD_PLAYER_NEED_INPUT && p.shown == PICTURES);
    struct kosdec_adx_chunk final_byte;
    assert(kosdec_adx_joint_get(&joint, KOSDEC_ADX_JOINT_FREE, 1, &final_byte) == KOSDEC_ADX_JOINT_OK);
    *final_byte.data = footer[FOOTER_BYTES - 1];
    assert(kosdec_adx_joint_put(&joint, &final_byte) == KOSDEC_ADX_JOINT_OK);
    assert(drain(&p) == KOSDEC_SFD_PLAYER_DONE && !kosdec_sfd_player_release_linked_mpv(p.player));
    struct kosdec_adx_joint_info open_joint;
    assert(kosdec_adx_joint_query(&joint, &open_joint) == KOSDEC_ADX_JOINT_OK &&
           !open_joint.sealed && !open_joint.borrowed[KOSDEC_ADX_JOINT_DATA] &&
           open_joint.available[KOSDEC_ADX_JOINT_FREE] == sizeof(ring));
    assert(kosdec_adx_joint_close(&joint) == KOSDEC_ADX_JOINT_OK);
    assert(kosdec_sfd_player_stop(p.player) == KOSDEC_SFD_PLAYER_OK);

    assert(kosdec_adx_joint_memory_init(&joint, input, 2 * bytes + FOOTER_BYTES) == KOSDEC_ADX_JOINT_OK);
    assert(kosdec_sfd_player_start_linked_mpv_joint(p.player, &joint) == KOSDEC_SFD_PLAYER_OK);
    assert(kosdec_sfd_player_release_linked_mpv(p.player));
    p.shown = 0;
    assert(drain(&p) == KOSDEC_SFD_PLAYER_DONE && p.shown == 2 * PICTURES);
    assert(kosdec_adx_joint_close(&joint) == KOSDEC_ADX_JOINT_OK);
    assert(kosdec_sfd_player_stop(p.player) == KOSDEC_SFD_PLAYER_OK);
    puts("SFD LINK RELEASE PASS queued clips and incomplete footer on an open joint");

    check_bad_tail(&p, input, bytes + 3, KOSDEC_SFD_MPEG_STREAM_TRUNCATED);
    check_bad_tail(&p, input, bytes + FOOTER_BYTES - 1, KOSDEC_SFD_MPEG_STREAM_TRUNCATED);
    footer[FOOTER_BYTES - 2] ^= 1;
    check_bad_tail(&p, input, bytes + FOOTER_BYTES, KOSDEC_SFD_MPEG_STREAM_INVALID);

    /* No footer: an early stop after A returns the entire unread B. */
    memmove(footer, second, bytes);
    assert(kosdec_adx_joint_memory_init(&joint, input, 2 * bytes) == KOSDEC_ADX_JOINT_OK);
    assert(kosdec_adx_joint_finish(&joint) == KOSDEC_ADX_JOINT_OK);
    assert(kosdec_sfd_player_start_linked_mpv_joint(p.player, &joint) == KOSDEC_SFD_PLAYER_OK);
    p.shown = 0;
    for(unsigned i = 0; p.shown < PICTURES && i < 128; ++i) {
        union kosdec_sfd_player_output output;
        enum kosdec_sfd_player_result r = kosdec_sfd_player_service(p.player, &output);
        assert(r == KOSDEC_SFD_PLAYER_PROGRESS || r == KOSDEC_SFD_PLAYER_VIDEO);
        if(r == KOSDEC_SFD_PLAYER_VIDEO) {
            assert(output.video.index == p.shown++);
            assert(kosdec_sfd_player_release(p.player) == KOSDEC_SFD_PLAYER_OK);
        }
    }
    assert(p.shown == PICTURES);
    assert(kosdec_sfd_player_stop(p.player) == KOSDEC_SFD_PLAYER_OK);
    struct kosdec_adx_chunk unread;
    assert(kosdec_adx_joint_get(&joint, KOSDEC_ADX_JOINT_DATA, bytes, &unread) ==
        KOSDEC_ADX_JOINT_OK && unread.data == footer && unread.bytes == bytes);
    assert(kosdec_adx_joint_unget(&joint, &unread) == KOSDEC_ADX_JOINT_OK);
    /* Now test plain concatenation with both clips played to the end. */
    assert(kosdec_adx_joint_close(&joint) == KOSDEC_ADX_JOINT_OK);
    assert(kosdec_adx_joint_memory_init(&joint, input, 2 * bytes) == KOSDEC_ADX_JOINT_OK);
    assert(kosdec_adx_joint_finish(&joint) == KOSDEC_ADX_JOINT_OK);
    assert(kosdec_sfd_player_start_linked_mpv_joint(p.player, &joint) == KOSDEC_SFD_PLAYER_OK);
    p.shown = 0;
    assert(drain(&p) == KOSDEC_SFD_PLAYER_DONE && p.shown == 2 * PICTURES);
    assert(kosdec_adx_joint_close(&joint) == KOSDEC_ADX_JOINT_OK);

    /* Split the first end code while the next large head also holds B. */
    struct kosdec_adx_joint_node nodes[2];
    for(unsigned i = 0; i < 2; ++i) {
        enum kosdec_adx_joint_mode mode = i ? KOSDEC_ADX_JOINT_JOIN : KOSDEC_ADX_JOINT_SEPARATE;
        assert(kosdec_adx_joint_queue_init(&joint, nodes, 2, mode) == KOSDEC_ADX_JOINT_OK);
        assert(kosdec_adx_joint_seed(&joint, KOSDEC_ADX_JOINT_DATA, input, bytes - 1) ==
            KOSDEC_ADX_JOINT_OK);
        assert(kosdec_sfd_player_start_linked_mpv_joint(p.player, &joint) == KOSDEC_SFD_PLAYER_OK);
        p.shown = 0;
        assert(drain(&p) == KOSDEC_SFD_PLAYER_NEED_INPUT && p.shown < PICTURES);
        assert(kosdec_adx_joint_seed(&joint, KOSDEC_ADX_JOINT_DATA, input + bytes - 1, bytes + 1) ==
            KOSDEC_ADX_JOINT_OK);
        assert(kosdec_adx_joint_finish(&joint) == KOSDEC_ADX_JOINT_OK);
        assert(drain(&p) == KOSDEC_SFD_PLAYER_DONE && p.shown == 2 * PICTURES);
        assert(kosdec_adx_joint_close(&joint) == KOSDEC_ADX_JOINT_OK);
    }
    /* A nonzero initial reference in B is relative to its GOP label. */
    p.second_clip_lead = 2;
    unsigned shifted = 0;
    for(size_t pos = 0; pos + 6 <= bytes; ++pos) {
        uint8_t *header = footer + pos;
        if(memcmp(header, "\0\0\1\0", 4))
            continue;
        unsigned ref = (header[4] * 4u + (header[5] >> 6)) + p.second_clip_lead;
        assert(ref < 1024);
        header[4] = ref >> 2;
        header[5] = (header[5] & 63) | (ref << 6);
        ++shifted;
    }
    assert(shifted == PICTURES);

    /* Eight VGA fields equal the last coded B's PTS (12000). At the
       strict boundary it survives. A one-tick lead discards it. */
    size_t present_bytes = kosdec_sfd_present_workspace_size(1);
    void *present = workspace(present_bytes, kosdec_sfd_present_workspace_alignment());
    for(unsigned lead = 0; lead <= 1; ++lead) {
        p.present = kosdec_sfd_present_init(present, present_bytes, 1);
        assert(p.present && kosdec_sfd_present_bind_vsync(p.present, 0, KOSDEC_SFD_VSYNC_VGA, 0));
        assert(kosdec_adx_joint_memory_init(&joint, input, 2 * bytes) == KOSDEC_ADX_JOINT_OK);
        assert(kosdec_adx_joint_finish(&joint) == KOSDEC_ADX_JOINT_OK);
        assert(kosdec_sfd_player_start_linked_mpv_joint(p.player, &joint) == KOSDEC_SFD_PLAYER_OK);
        p.shown = 0;
        p.skip_last_b = lead != 0;
        assert(drain(&p) == KOSDEC_SFD_PLAYER_DONE && p.shown == 2 * PICTURES - lead);
        assert(kosdec_sfd_player_skipped_pictures(p.player) == lead);
        assert(kosdec_sfd_player_decoded_pictures(p.player) == 2 * PICTURES - lead);
        assert(kosdec_adx_joint_close(&joint) == KOSDEC_ADX_JOINT_OK);
        assert(kosdec_sfd_player_stop(p.player) == KOSDEC_SFD_PLAYER_OK);
        assert(kosdec_sfd_player_skipped_pictures(p.player) == lead);
    }
    free(present);
    puts("SFD LINKED MPV CODED TIME PASS VSync equality and late B, next clip base 18000, first PTS 24006");
    puts("SFD-LINKED-MPV QUEUE PASS JOIN and SEPARATE across a fragmented end code");
    puts("SFD-LINKED-MPV PASS plain/footer, fragmented boundaries, continuous PTS, checked stop");
    free(player);
    free(coded);
    free(picture);
    free(pictures);
    free(input);
    return 0;
}
