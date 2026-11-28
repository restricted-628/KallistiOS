#include <kosdec/sfd_system.h>
#include "system_mock.h"
#include <dc/vblank.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct log {
    struct kosdec_sfd_system *owner;
    struct kosdec_sfd_error errors[8];
    size_t count;
};

static void receive(void *context, const struct kosdec_sfd_error *error) {
    struct log *log = context;
    assert(!sfd_test_in_irq && log->count < sizeof(log->errors) / sizeof(log->errors[0]));
    log->errors[log->count++] = *error;
    assert(kosdec_sfd_system_init(log->owner) == EBUSY);
    assert(kosdec_sfd_system_finish(log->owner) == EBUSY);
    assert(kosdec_sfd_system_set_error_handler(log->owner, NULL, NULL) == EBUSY);
    assert(kosdec_sfd_system_vsync_pass(log->owner, NULL, 0, NULL, NULL) == EBUSY);
    assert(kosdec_sfd_system_present_pass(log->owner, NULL, 0, NULL, NULL, 0, NULL) == EBUSY);
    assert(kosdec_sfd_system_service_player(log->owner, NULL, NULL) == KOSDEC_SFD_PLAYER_BUSY);
    errno = ERANGE;
}

static struct kosdec_sfd_present *make_present(void **storage) {
    size_t bytes = kosdec_sfd_present_workspace_size(1);
    *storage = malloc(bytes);
    assert(*storage);
    struct kosdec_sfd_present *present = kosdec_sfd_present_init(*storage, bytes, 1);
    assert(present);
    return present;
}

static void check_clock(struct kosdec_sfd_system *owner, struct kosdec_sfd_present *present,
    uint64_t expected) {
    struct kosdec_sfd_present *titles[] = {NULL, present};
    bool updated[] = {true, false};
    uint64_t count;
    uint32_t units;
    assert(!kosdec_sfd_system_vsync_pass(owner, titles, 2, NULL, updated));
    assert(!updated[0] && updated[1]);
    assert(kosdec_sfd_present_get_time(present, &count, &units));
    assert(count == expected && units == 50);
}

static void lifecycle(void) {
    struct kosdec_sfd_system a = {0}, b = {0};
    assert(kosdec_sfd_system_finish(&a) == EINVAL);
    assert(kosdec_sfd_system_set_error_handler(&a, NULL, NULL) == EINVAL);
    sfd_test_add_error = ENOMEM;
    assert(kosdec_sfd_system_init(&a) == ENOMEM && !sfd_test_adds);
    sfd_test_add_error = 0;
    sfd_test_in_irq = true;
    assert(kosdec_sfd_system_init(&a) == EPERM && !sfd_test_adds);
    sfd_test_in_irq = false;

    assert(!kosdec_sfd_system_init(&a));
    assert(!kosdec_sfd_system_init(&a) && sfd_test_adds == 1);
    void *storage, *other_storage;
    struct kosdec_sfd_present *present = make_present(&storage);
    struct kosdec_sfd_present *other = make_present(&other_storage);
    assert(kosdec_sfd_present_bind_vsync(present, 0, KOSDEC_SFD_VSYNC_PAL, 1));
    assert(kosdec_sfd_present_bind_vsync(other, 0, KOSDEC_SFD_VSYNC_PAL, 1));
    bool updated = true;
    assert(!kosdec_sfd_system_vsync_pass(&a, &present, 1, NULL, &updated) && !updated);
    sfd_test_field();
    check_clock(&a, present, 0);

    assert(!kosdec_sfd_system_init(&b) && sfd_test_adds == 2);
    assert(!kosdec_sfd_system_finish(&a) && !sfd_test_removes);
    sfd_test_field();
    sfd_test_field();
    check_clock(&a, present, 2);
    check_clock(&b, other, 1);

    sfd_test_remove_error = EIO;
    assert(kosdec_sfd_system_finish(&a) == EIO && !sfd_test_removes);
    sfd_test_field();
    check_clock(&a, present, 3);
    sfd_test_remove_error = 0;
    assert(!kosdec_sfd_system_finish(&a) && sfd_test_removes == 1);
    assert(kosdec_sfd_system_vsync_pass(&a, &present, 1, NULL, &updated) == EINVAL);
    sfd_test_field();
    check_clock(&b, other, 3);
    assert(!vblank_handler_remove(b.vblank_handler)); /* Kernel confirms absence. */
    assert(!kosdec_sfd_system_finish(&b) && sfd_test_removes == 2);
    assert(!kosdec_sfd_system_init(&a) && sfd_test_adds == 3);
    updated = true;
    assert(!kosdec_sfd_system_vsync_pass(&a, &present, 1, NULL, &updated) && !updated);
    assert(!kosdec_sfd_system_finish(&a) && sfd_test_removes == 3);
    free(storage);
    free(other_storage);
}

struct renderer {
    enum kosdec_sfd_render_event upload, draw, retire;
};

static enum kosdec_sfd_render_event upload(void *context, size_t slot,
    const struct kosdec_sfd_mpeg_frame *frame) {
    assert(!sfd_test_in_irq && slot == 0 && frame->index == 23);
    return ((struct renderer *)context)->upload;
}

static enum kosdec_sfd_render_event draw(void *context, size_t slot, size_t index, bool timed) {
    assert(!sfd_test_in_irq && slot == 0 && index == 23 && timed);
    return ((struct renderer *)context)->draw;
}

static enum kosdec_sfd_render_event retire(void *context, size_t slot) {
    assert(!sfd_test_in_irq && slot == 0);
    return ((struct renderer *)context)->retire;
}

static void render_diagnostics(struct kosdec_sfd_system *system, struct log *log) {
    static uint8_t pixels[KOSDEC_SFD_MPEG_FRAME_BYTES];
    struct kosdec_sfd_mpeg_frame frame = {
        .index = 23, .y = pixels, .cb = pixels + 320 * 240, .cr = pixels + 400 * 240,
        .timing = {.has_pts = true}
    };
    void *storage[3];
    struct kosdec_sfd_present *p[3];
    struct renderer r[3] = {0};
    for(size_t i = 0; i < 3; ++i) {
        p[i] = make_present(&storage[i]);
        assert(kosdec_sfd_present_set_immediate(p[i]));
        struct kosdec_sfd_render_backend backend = {
            .context = &r[i], .upload = upload, .submit = draw, .retire = retire
        };
        assert(kosdec_sfd_present_bind_renderer(p[i], &backend));
        assert(kosdec_sfd_present_stage(p[i], &frame) == KOSDEC_SFD_PRESENT_OK);
    }
    /* A failure in each phase, arranged to check slot order and sparse input. */
    r[0].upload = KOSDEC_SFD_RENDER_ERROR;
    assert(kosdec_sfd_present_upload(p[2]) == KOSDEC_SFD_PRESENT_OK);
    assert(kosdec_sfd_present_draw(p[2]) == KOSDEC_SFD_PRESENT_OK);
    r[2].retire = KOSDEC_SFD_RENDER_ERROR;
    r[1].draw = KOSDEC_SFD_RENDER_ERROR;

    struct kosdec_sfd_present *uploads[] = {p[0], NULL, p[1]};
    struct kosdec_sfd_present *draws[] = {p[1], NULL, p[2]};
    enum kosdec_sfd_present_result uploaded[3];
    struct kosdec_sfd_draw_pass_result drawn[3];
    errno = 0;
    assert(!kosdec_sfd_system_present_pass(system, uploads, 3, uploaded, draws, 3, drawn));
    assert(errno == 0 && log->count == 3);
    assert(uploaded[0] == KOSDEC_SFD_PRESENT_RENDER_ERROR &&
        uploaded[1] == KOSDEC_SFD_PRESENT_EMPTY && uploaded[2] == KOSDEC_SFD_PRESENT_OK);
    assert(drawn[2].retire == KOSDEC_SFD_PRESENT_RENDER_ERROR &&
        drawn[2].draw == KOSDEC_SFD_PRESENT_BUSY && drawn[0].draw == KOSDEC_SFD_PRESENT_RENDER_ERROR);
    assert(log->errors[0].operation == KOSDEC_SFD_ERROR_UPLOAD && log->errors[0].slot == 0);
    assert(log->errors[1].operation == KOSDEC_SFD_ERROR_RETIRE && log->errors[1].slot == 2);
    assert(log->errors[2].operation == KOSDEC_SFD_ERROR_DRAW && log->errors[2].slot == 0);
    struct kosdec_sfd_present *duplicates[] = {p[0], p[0]};
    assert(kosdec_sfd_system_present_pass(system, duplicates, 2, uploaded, NULL, 0, NULL) ==
        EINVAL && log->count == 3);
    r[2].retire = KOSDEC_SFD_RENDER_OK;
    assert(kosdec_sfd_present_retire(p[2]) == KOSDEC_SFD_PRESENT_OK);
    for(size_t i = 0; i < 3; ++i) {
        assert(kosdec_sfd_present_stop_render(p[i]) == KOSDEC_SFD_PRESENT_OK);
        free(storage[i]);
    }
}

static void player_diagnostics(struct kosdec_sfd_system *system, struct log *log) {
    size_t bytes = kosdec_sfd_mpeg_stream_workspace_size();
    void *decoder = NULL;
    assert(!posix_memalign(&decoder, kosdec_sfd_mpeg_stream_workspace_alignment(), bytes));
    static uint8_t coded[65536];
    void *work = malloc(kosdec_sfd_player_workspace_size());
    assert(work);
    struct kosdec_sfd_player_config config = {
        .picture_workspace = decoder, .picture_workspace_bytes = bytes,
        .coded = coded, .coded_bytes = sizeof(coded)
    };
    struct kosdec_sfd_player *player = kosdec_sfd_player_init(work,
        kosdec_sfd_player_workspace_size(), &config);
    assert(player);
    const uint8_t malformed[] = {0, 0, 1, 0xba, 0x00, 0, 0, 0, 0, 0, 0, 0};
    assert(kosdec_sfd_player_start_memory(player, malformed, sizeof(malformed)) ==
        KOSDEC_SFD_PLAYER_OK);
    union kosdec_sfd_player_output output;
    for(size_t i = 0; i < 16 && !log->count; ++i)
        (void)kosdec_sfd_system_service_player(system, player, &output);
    assert(log->count == 1 && log->errors[0].operation == KOSDEC_SFD_ERROR_PLAYER &&
        log->errors[0].result == KOSDEC_SFD_PLAYER_ERROR);
    assert(!strcmp(log->errors[0].message, "Program stream parse failed"));
    assert(!kosdec_sfd_system_set_error_handler(system, NULL, NULL));
    assert(kosdec_sfd_system_service_player(system, player, &output) == KOSDEC_SFD_PLAYER_ERROR);
    assert(log->count == 1);
    assert(kosdec_sfd_player_stop(player) == KOSDEC_SFD_PLAYER_OK);
    free(work);
    free(decoder);
}

int main(void) {
    lifecycle();
    struct kosdec_sfd_system system = {0};
    struct log initial = {.owner = &system}, replacement = {.owner = &system};
    assert(!kosdec_sfd_system_init(&system));
    assert(!kosdec_sfd_system_set_error_handler(&system, receive, &initial));
    render_diagnostics(&system, &initial);
    assert(!kosdec_sfd_system_set_error_handler(&system, receive, &replacement));
    player_diagnostics(&system, &replacement);
    assert(initial.count == 3);
    assert(!kosdec_sfd_system_finish(&system));
    puts("SFD SYSTEM PASS checked field ownership, renderer fault order, parser errors and callback reentry");
    return 0;
}
