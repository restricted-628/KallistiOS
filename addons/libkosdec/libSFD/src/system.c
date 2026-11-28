/* Copyright (C) 2026 Joseph Black */

#include "system_internal.h"

#include <dc/vblank.h>
#include <kos/irq.h>
#include <errno.h>
#include <limits.h>

static void on_vblank(uint32_t source, void *context) {
    (void)source;
    struct kosdec_sfd_system *system = context;
    ++system->field_counter;
    system->field_seen = true;
}

static int check_owner(const struct kosdec_sfd_system *system) {
    if(!system)
        return EINVAL;
    if(irq_inside_int())
        return EPERM;
    return system->servicing ? EBUSY : 0;
}

static int check_active(const struct kosdec_sfd_system *system) {
    int result = check_owner(system);
    if(result)
        return result;
    return system->references ? 0 : EINVAL;
}

int kosdec_sfd_system_init(struct kosdec_sfd_system *system) {
    int result = check_owner(system);
    if(result)
        return result;
    if(system->references == UINT_MAX)
        return EOVERFLOW;
    if(!system->references) {
        int handler = vblank_handler_add(on_vblank, system);
        if(handler < 0)
            return errno;
        system->vblank_handler = handler;
    }
    ++system->references;
    return 0;
}

int kosdec_sfd_system_finish(struct kosdec_sfd_system *system) {
    int result = check_active(system);
    if(result)
        return result;
    if(system->references > 1) {
        --system->references;
        return 0;
    }
    if(vblank_handler_remove(system->vblank_handler) < 0 && errno != ENOENT)
        return errno;
    *system = (struct kosdec_sfd_system){0};
    return 0;
}

int kosdec_sfd_system_set_error_handler(struct kosdec_sfd_system *system,
    kosdec_sfd_error_fn error, void *context) {
    int result = check_active(system);
    if(result)
        return result;
    system->error = error;
    system->error_context = error ? context : NULL;
    return 0;
}

int sfd_system_begin(struct kosdec_sfd_system *system) {
    int result = check_active(system);
    if(!result)
        system->servicing = true;
    return result;
}

bool sfd_system_field(const struct kosdec_sfd_system *system, uint32_t *counter) {
    irq_mask_t old = irq_disable();
    *counter = system->field_counter;
    bool qualified = system->field_seen;
    irq_restore(old);
    return qualified;
}

void sfd_system_report(const struct kosdec_sfd_system *system,
    enum kosdec_sfd_error_operation operation, size_t slot, int result,
    const char *message) {
    if(system->error) {
        int saved_errno = errno;
        const struct kosdec_sfd_error error = {operation, slot, result, message};
        system->error(system->error_context, &error);
        errno = saved_errno;
    }
}

int kosdec_sfd_system_vsync_pass(struct kosdec_sfd_system *system,
    struct kosdec_sfd_present *const *titles, size_t count,
    const struct kosdec_sfd_vsync_audio_sample *audio, bool *updated) {
    int result = sfd_system_begin(system);
    if(result)
        return result;
    uint32_t counter;
    bool qualified = sfd_system_field(system, &counter);
    bool ok = kosdec_sfd_present_vsync_pass(titles, count, qualified, counter, audio, updated);
    system->servicing = false;
    return ok ? 0 : EINVAL;
}

int kosdec_sfd_system_present_pass(struct kosdec_sfd_system *system,
    struct kosdec_sfd_present *const *titles, size_t title_count,
    enum kosdec_sfd_present_result *uploads,
    struct kosdec_sfd_present *const *renderers, size_t renderer_count,
    struct kosdec_sfd_draw_pass_result *draws) {
    int result = sfd_system_begin(system);
    if(result)
        return result;
    bool ok = kosdec_sfd_present_service_pass(titles, title_count, uploads,
        renderers, renderer_count, draws);
    if(ok && system->error) {
        for(size_t slot = 0; slot < title_count; ++slot) {
            if(uploads[slot] == KOSDEC_SFD_PRESENT_RENDER_ERROR)
                sfd_system_report(system, KOSDEC_SFD_ERROR_UPLOAD, slot,
                    uploads[slot], "Video texture upload failed");
        }
        while(renderer_count) {
            size_t slot = --renderer_count;
            if(draws[slot].retire == KOSDEC_SFD_PRESENT_RENDER_ERROR)
                sfd_system_report(system, KOSDEC_SFD_ERROR_RETIRE, slot,
                    draws[slot].retire, "Video draw retirement failed");
            if(draws[slot].draw == KOSDEC_SFD_PRESENT_RENDER_ERROR)
                sfd_system_report(system, KOSDEC_SFD_ERROR_DRAW, slot,
                    draws[slot].draw, "Video draw failed");
        }
    }
    system->servicing = false;
    return ok ? 0 : EINVAL;
}

enum kosdec_sfd_player_result kosdec_sfd_system_service_player(struct kosdec_sfd_system *system,
    struct kosdec_sfd_player *player, union kosdec_sfd_player_output *output) {
    int ready = sfd_system_begin(system);
    if(ready)
        return ready == EINVAL ? KOSDEC_SFD_PLAYER_INVALID : KOSDEC_SFD_PLAYER_BUSY;
    enum kosdec_sfd_player_result result = kosdec_sfd_player_service(player, output);
    if(result == KOSDEC_SFD_PLAYER_ERROR && system->error) {
        struct kosdec_sfd_player_info info;
        kosdec_sfd_player_get_info(player, &info);
        const char *message = "Video picture decode failed";
        if(info.source_error)
            message = "Video source failed";
        else if(info.demux_error)
            message = "Program stream parse failed";
        sfd_system_report(system, KOSDEC_SFD_ERROR_PLAYER, 0, result, message);
    }
    system->servicing = false;
    return result;
}
