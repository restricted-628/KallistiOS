/* Copyright (C) 2026 Joseph Black */

#include "title_internal.h"

#include "present_internal.h"

bool kosdec_sfd_title_get_status(const struct kosdec_sfd_player *player,
    const struct kosdec_sfd_present *present, enum kosdec_sfd_player_state *state) {
    if(!player || !present || !state)
        return false;

    struct kosdec_sfd_player_info info;
    kosdec_sfd_player_get_info(player, &info);
    *state = info.state;
    if(info.state == KOSDEC_SFD_PLAYER_STOPPED)
        return true;

    enum sfd_present_abort abort = sfd_present_abort_reason(present);
    if(abort == SFD_PRESENT_TITLE_STOPPING)
        *state = KOSDEC_SFD_PLAYER_STOPPING;
    else if(info.state == KOSDEC_SFD_PLAYER_FAILED || abort == SFD_PRESENT_FAILED)
        *state = KOSDEC_SFD_PLAYER_FAILED;
    else if(abort == SFD_PRESENT_CANCELLED)
        *state = KOSDEC_SFD_PLAYER_STOPPING;
    else if(info.state == KOSDEC_SFD_PLAYER_PLAYEND && !kosdec_sfd_present_drained(present))
        *state = KOSDEC_SFD_PLAYER_PLAYING;
    return true;
}

enum kosdec_sfd_player_result kosdec_sfd_title_stop(struct kosdec_sfd_player *player,
    struct kosdec_sfd_present *present) {
    if(!player || !present)
        return KOSDEC_SFD_PLAYER_INVALID;
    if(sfd_present_stop(present, true) == KOSDEC_SFD_PRESENT_BUSY)
        return KOSDEC_SFD_PLAYER_BUSY;
    return kosdec_sfd_player_stop(player);
}

enum kosdec_sfd_player_result kosdec_sfd_title_destroy(struct kosdec_sfd_title_parts *parts) {
    if(!parts)
        return KOSDEC_SFD_PLAYER_INVALID;
    if(!parts->player && !parts->present)
        return KOSDEC_SFD_PLAYER_OK;
    if(!parts->player || !parts->present)
        return KOSDEC_SFD_PLAYER_INVALID;

    if(sfd_present_in_effect(parts->present))
        return KOSDEC_SFD_PLAYER_BUSY;
    sfd_player_begin_destroy(parts->player);
    sfd_present_begin_destroy(parts->present);
    enum kosdec_sfd_player_result result = kosdec_sfd_title_stop(parts->player, parts->present);
    if(result != KOSDEC_SFD_PLAYER_OK)
        return result;
    result = kosdec_sfd_player_close_input_joint(parts->player);
    if(result == KOSDEC_SFD_PLAYER_OK)
        *parts = (struct kosdec_sfd_title_parts){0};
    return result;
}

bool kosdec_sfd_title_observe_decode_clock(struct kosdec_sfd_player *player,
    const struct kosdec_sfd_present *present, uint32_t lead_ticks) {
    if(!player || !present)
        return false;
    uint64_t cutoff = 0;
    bool qualified = sfd_present_decode_cutoff(present, lead_ticks, &cutoff);
    return sfd_player_set_clock_skip(player, qualified, cutoff);
}

bool kosdec_sfd_title_get_time(const struct kosdec_sfd_player *player,
    const struct kosdec_sfd_present *present, uint64_t *count, uint32_t *units_per_second) {
    if(!player || !present || !count || !units_per_second)
        return false;

    struct kosdec_sfd_player_info info;
    kosdec_sfd_player_get_info(player, &info);
    /* C0 can become audible before the first decoded picture changes the
       video-side state from PREPARING to PLAYING. */
    switch(info.state) {
    case KOSDEC_SFD_PLAYER_PREPARING:
    case KOSDEC_SFD_PLAYER_PLAYING:
    case KOSDEC_SFD_PLAYER_PLAYEND:
    case KOSDEC_SFD_PLAYER_STOPPING:
        if(sfd_present_last_time(present, info.state == KOSDEC_SFD_PLAYER_PREPARING,
           count, units_per_second))
            return true;
        break;
    default:
        break;
    }
    *count = 0;
    *units_per_second = 1;
    return true;
}
