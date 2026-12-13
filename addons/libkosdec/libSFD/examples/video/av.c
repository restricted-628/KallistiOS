/* Visible mixed Sofdec playback with the same OIX/AMX routing as video-only. */
#include <kos.h>
#include <dc/cache.h>
#include <dc/biosfont.h>
#include <dc/maple/controller.h>
#include <dc/sound/stream.h>
#include <dc/mmu.h>
#include <kosdec/sfd_playback.h>
#include <kosdec/sfd_disc_file.h>
#include <kosdec/sfd_fx.h>
#include <kosdec/sfd_video.h>
#include <errno.h>
#include <malloc.h>
#include <stdalign.h>
#include <stdlib.h>
#include <string.h>

KOS_INIT_FLAGS(INIT_DEFAULT);
#include "oix_workspace.h"

enum { WIDTH = 320, HEIGHT = 240, TEX_W = 512, TEX_H = 256,
       PICTURES = 8, RING_FRAMES = 8192, PCM_FRAMES = 12288 };
static alignas(32) uint16_t rgb[WIDTH * HEIGHT], texture[TEX_W * TEX_H];
static alignas(32) pvr_poly_hdr_t thead;
static pvr_ptr_t movie_texture;
static bool display_fault;

static bool cancelled(void) {
    maple_device_t *dev = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
    const cont_state_t *state = dev ? maple_dev_status(dev) : NULL;
    return state && (state->buttons & CONT_START);
}

static int display_init(void) {
    if(vid_init_checked(DM_640x480, PM_RGB565) || pvr_init_defaults())
        return -1;
    movie_texture = pvr_mem_malloc(sizeof(texture));
    if(!movie_texture)
        return -1;
    pvr_poly_cxt_t ctx;
    pvr_poly_cxt_txr(&ctx, PVR_LIST_OP_POLY, PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED,
                     TEX_W, TEX_H, movie_texture, PVR_FILTER_NONE);
    ctx.gen.culling = PVR_CULLING_NONE;
    pvr_poly_compile(&thead, &ctx);
    return 0;
}

/* The CPU can decode and pack the next picture while this ticket is
   outstanding. Never overwrite the one texture before DISPLAYED. */
static pvr_render_ticket_t ticket;
static bool pending;
static uint64_t display_deadline;
static unsigned shown;

static int retire_display(struct kosdec_sfd_system *system,
                          struct kosdec_sfd_playback *playback) {
    if(display_fault)
        return EIO;
    if(!pending)
        return 0;
    int audio_error = 0;
    for(;;) {
        pvr_render_stage_t stage;
        if(pvr_render_ticket_get_stage(&ticket, &stage) < 0) {
            display_fault = true;
            return audio_error ? audio_error : EIO;
        }
        if(stage == PVR_RENDER_STAGE_DISPLAYED) {
            pending = false;
            ++shown;
            return audio_error;
        }
        if(timer_ms_gettime64() >= display_deadline) {
            display_fault = true;
            return audio_error ? audio_error : ETIMEDOUT;
        }
        if(playback && !audio_error)
            audio_error = kosdec_sfd_system_service_audio(system, playback);
        thd_pass();
    }
}

static int display(struct kosdec_sfd_system *system, struct kosdec_sfd_playback *playback) {
    static alignas(32) const pvr_vertex_t vertices[4] = {
        { .flags = PVR_CMD_VERTEX, .z = 1.0f, .argb = 0xffffffff },
        { .flags = PVR_CMD_VERTEX, .x = 640, .z = 1.0f,
          .u = (float)WIDTH / TEX_W, .argb = 0xffffffff },
        { .flags = PVR_CMD_VERTEX, .y = 480, .z = 1.0f,
          .v = (float)HEIGHT / TEX_H, .argb = 0xffffffff },
        { .flags = PVR_CMD_VERTEX_EOL, .x = 640, .y = 480, .z = 1.0f,
          .u = (float)WIDTH / TEX_W, .v = (float)HEIGHT / TEX_H, .argb = 0xffffffff }
    };
    int prior = retire_display(system, playback);
    if(prior)
        return prior;
    uint64_t deadline = timer_ms_gettime64() + 2000;
    while(pvr_check_ready()) {
        if(timer_ms_gettime64() >= deadline) {
            display_fault = true;
            return ETIMEDOUT;
        }
        if(playback) {
            int result = kosdec_sfd_system_service_audio(system, playback);
            if(result)
                return result;
        }
        thd_pass();
    }
    if(pvr_wait_ready()) {
        display_fault = true;
        return EIO;
    }
    for(size_t y = 0; y < HEIGHT; ++y)
        memcpy(texture + y * TEX_W, rgb + y * WIDTH, WIDTH * sizeof(*rgb));
    pvr_txr_load(texture, movie_texture, sizeof(texture));
    pvr_scene_begin();
    if(pvr_list_begin(PVR_LIST_OP_POLY) || pvr_prim(&thead, sizeof(thead)) ||
       pvr_prim(vertices, sizeof(vertices)) || pvr_list_finish() ||
       pvr_scene_finish_tracked(&ticket)) {
        display_fault = true;
        return EIO;
    }
    pending = true;
    display_deadline = timer_ms_gettime64() + 2000;
    return playback ? 0 : retire_display(NULL, NULL);
}

static bool display_mode(struct kosdec_sfd_display_mode *mode) {
    vid_mode_t current;
    if(vid_get_mode(&current) < 0 || current.pm != PM_RGB565)
        return false;

    *mode = (struct kosdec_sfd_display_mode) {
        .cadence = current.cable_type == CT_VGA ? KOSDEC_SFD_VSYNC_VGA :
            (current.flags & VID_PAL) ? KOSDEC_SFD_VSYNC_PAL : KOSDEC_SFD_VSYNC_NTSC,
        .format = KOSDEC_SFD_SCANOUT_RGB565,
        .width = current.width, .height = current.height,
        .update_count = 1, .latency = 2, .interlaced = (current.flags & VID_INTERLACE) != 0
    };
    return true;
}

static int playback_slice(struct kosdec_sfd_system *system, void *context) {
    return kosdec_sfd_system_service_playback(system, context);
}

static void read_frames(struct kosdec_sfd_fx *fx, struct kosdec_sfd_player *player,
    struct kosdec_sfd_present *present, struct kosdec_sfd_playback *playback,
    struct kosdec_sfd_audio_stream *stream, int *error) {
    shown = 0;
    uint64_t started = timer_ms_gettime64();
    while(!*error && !cancelled() && !kosdec_sfd_playback_finished(playback)) {
        int service_error;
        *error = kosdec_sfd_fx_dispatch(fx, KOSDEC_SFD_FX_MIDDLEWARE,
            playback_slice, playback, &service_error);
        if(!*error)
            *error = service_error;
        if(*error)
            break;
        struct kosdec_sfd_mpeg_frame frame;
        enum kosdec_sfd_present_result r = kosdec_sfd_present_pull(present, &frame);
        if(r != KOSDEC_SFD_PRESENT_FRAME && r != KOSDEC_SFD_PRESENT_UNTIMED) {
            if(r != KOSDEC_SFD_PRESENT_EMPTY && r != KOSDEC_SFD_PRESENT_NO_CLOCK &&
               r != KOSDEC_SFD_PRESENT_EARLY)
                *error = EIO;
            else if(r == KOSDEC_SFD_PRESENT_EARLY)
                thd_pass();
            continue;
        }

        struct kosdec_sfd_player_info info;
        kosdec_sfd_player_get_info(player, &info);
        uint64_t elapsed = timer_ms_gettime64() - started;
        unsigned shown_fps10 = elapsed ? shown * UINT64_C(10000) / elapsed : 0;
        unsigned decoded_fps10 = elapsed ? info.video_frames * UINT64_C(10000) / elapsed : 0;
        kosdec_sfd_rgb565(frame.y, rgb);
        kosdec_sfd_overlay(rgb, info.video_frames, shown_fps10, decoded_fps10);
        int video_error = display(kosdec_sfd_fx_system(fx), playback);
        if(kosdec_sfd_present_release(present) != KOSDEC_SFD_PRESENT_OK || video_error) {
            *error = video_error ? video_error : EIO;
            break;
        }
    }

    int retirement = retire_display(NULL, NULL);
    if(!*error)
        *error = retirement;
    struct kosdec_sfd_audio_stream_status status;
    kosdec_sfd_audio_stream_get_status(stream, &status);
    printf("KOSDEC_SFD_AV shown=%u source=%llu admitted=%llu error=%d complete=%u\n", shown,
           (unsigned long long)status.source_frames, (unsigned long long)status.committed_frames,
           *error, kosdec_sfd_playback_finished(playback));
}

struct playback_scope {
    struct mapped_workspace decoder;
    struct kosdec_sfd_workspace_requirements work;
    struct kosdec_sfd_playback_parts parts;
};

static int acquire_scope(void *context) {
    struct playback_scope *scope = context;
    if(oix_admission != 1 || !address_profile_supported(startup_bcr1, startup_mcr, HW_MEMSIZE))
        return ENOTSUP;
    return workspace_acquire(&scope->decoder, scope->work.decoder_bytes,
        scope->work.decoder_alignment) ? EIO : 0;
}

static int release_scope(void *context) {
    struct playback_scope *scope = context;
    if(scope->parts.playback) {
        int result = kosdec_sfd_playback_destroy(&scope->parts, 100);
        if(result)
            return result;
    }
    return scope->decoder.backing && workspace_release(&scope->decoder) ? EIO : 0;
}

int main(void) {
    dbgio_dev_select("scif");
    struct kosdec_sfd_display_mode mode;
    if(display_init() || !display_mode(&mode))
        return 1;
    memset(rgb, 0, sizeof(rgb));
    bfont_draw_str(rgb + WIDTH * 112 + 16, WIDTH, true, "SFD A/V STARTUP");
    if(display(NULL, NULL))
        return 1;

    struct playback_scope scope = {0};
    struct kosdec_sfd_fx fx = {0};
    static alignas(32) uint8_t fx_stack[64 * 1024];
    const struct kosdec_sfd_fx_config fx_config = {
        .stack = fx_stack, .stack_bytes = sizeof(fx_stack), .scope = &scope,
        .acquire = acquire_scope, .release = release_scope
    };
    const struct kosdec_sfd_playback_config config = {
        .title = {
            .video_coded_bytes = 32768, .input_queue_bytes = 32768, .picture_slots = PICTURES,
            .expose_audio = true, .external_decoder = true
        },
        .audio_coded_bytes = 4096, .pcm_frames = PCM_FRAMES, .ring_frames = RING_FRAMES,
        .cadence = mode.cadence
    };
    int error = kosdec_sfd_fx_set_fiber_level(&fx, KOSDEC_SFD_FX_MIDDLEWARE);
    if(!error)
        error = kosdec_sfd_playback_measure(&config, &scope.work) ?
            kosdec_sfd_fx_init(&fx, &fx_config) : EINVAL;

    const size_t file_size = kosdec_sfd_disc_file_workspace_size();
    static alignas(32) uint8_t staging[32768];
    void *file_mem = NULL;
    struct kosdec_sfd_title_storage area = {0};
    struct kosdec_sfd_playback_parts *parts = &scope.parts;
    if(!error) {
        area = (struct kosdec_sfd_title_storage){
            .memory = memalign(scope.work.alignment, scope.work.bytes), .bytes = scope.work.bytes,
            .decoder_memory = scope.decoder.view, .decoder_bytes = scope.decoder.bytes
        };
        file_mem = malloc(file_size);
        if(!area.memory || !file_mem)
            error = ENOMEM;
    }
    if(!error) {
        struct kosdec_sfd_disc_file *file = kosdec_sfd_disc_file_init(file_mem, file_size,
            staging, sizeof(staging), 2000);
        if(!file || !kosdec_sfd_playback_workspace_init(&area, &config, NULL, parts) ||
           !kosdec_sfd_present_set_display_mode(parts->title.present, &mode))
            error = EINVAL;
        else if(snd_stream_init_ex(2, 32768))
            error = errno ? errno : EIO;
        else if(kosdec_sfd_player_start_disc_file(parts->title.player, file, "/cd/movie.sfd") != KOSDEC_SFD_PLAYER_OK)
            error = errno ? errno : EIO;
        else
            read_frames(&fx, parts->title.player, parts->title.present, parts->playback, parts->stream, &error);
    }

    int stop;
    while((stop = kosdec_sfd_fx_finish(&fx)) != 0) {
        printf("KOSDEC_SFD_AV DESTROY retry=%d\n", stop);
        if(!error && stop != EBUSY && stop != EAGAIN && stop != ETIMEDOUT)
            error = stop;
        thd_sleep(100);
    }
    free(file_mem);
    free(area.memory);

    if(error) {
        char message[48];
        snprintf(message, sizeof(message), "SFD A/V ERROR %d", error);
        memset(rgb, 0, sizeof(rgb));
        bfont_draw_str(rgb + WIDTH * 112 + 16, WIDTH, true, message);
        (void)display(NULL, NULL);
        printf("KOSDEC_SFD_AV_FAIL errno=%d\n", error);
    }
    while(!cancelled()) thd_sleep(20);
    pvr_shutdown();
    return error != 0;
}
