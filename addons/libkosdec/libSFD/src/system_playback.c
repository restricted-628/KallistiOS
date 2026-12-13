/* Copyright (C) 2026 Joseph Black */

#include "system_internal.h"
#include "audio_link_internal.h"

#include <kosdec/sfd_playback.h>

static int run(struct kosdec_sfd_system *system, struct kosdec_sfd_playback *playback,
    bool audio_only) {
    int result = sfd_system_begin(system);
    if(result)
        return result;
    uint32_t counter;
    bool qualified = sfd_system_field(system, &counter);
    result = audio_only ? sfd_playback_audio_due(playback, counter) :
        sfd_playback_service_clocked(playback, qualified, counter, &system->field_counter);
    enum kosdec_sfd_player_state state;
    if(result && system->error && kosdec_sfd_playback_get_status(playback, &state) &&
       state == KOSDEC_SFD_PLAYER_FAILED)
        sfd_system_report(system, KOSDEC_SFD_ERROR_PLAYBACK, 0, result, "Audio/video playback failed");
    system->servicing = false;
    return result;
}

int kosdec_sfd_system_service_playback(struct kosdec_sfd_system *system,
    struct kosdec_sfd_playback *playback) {
    return run(system, playback, false);
}

int kosdec_sfd_system_service_audio(struct kosdec_sfd_system *system,
    struct kosdec_sfd_playback *playback) {
    return run(system, playback, true);
}
