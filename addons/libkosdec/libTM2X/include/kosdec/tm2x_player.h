/* Copyright (C) 2026 Joseph Black */
#ifndef KOSDEC_TM2X_PLAYER_H
#define KOSDEC_TM2X_PLAYER_H

#include <kosdec/tm2x_avi.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct kosdec_tm2x_player kosdec_tm2x_player_t;

typedef struct {
    unsigned x, y, width, height;  /**< Output rectangle, in display pixels. */
    size_t max_packet;             /**< Largest admitted compressed video chunk. */
} kosdec_tm2x_view_t;

/** Fork-only fullscreen scene owner. Supply a freshly opened AVI, initialized
    PVR and (for DK3/DK4/PCM16) sound streams with 32768 bytes/channel. Keep the
    reader live until close. One thread calls all operations. NULL on failure. */
kosdec_tm2x_player_t *kosdec_tm2x_create(const kosdec_tm2x_avi_t *avi,
                                         const kosdec_tm2x_view_t *view);

/** Service frequently, including during display waits. Synchronous input
    may block. With open_disc_async, missing input returns 0 for retry.
    Returns 0 while playing, 1 at end, -1 on failure. Always close. */
int kosdec_tm2x_poll(kosdec_tm2x_player_t *player);

/** Service an active soundtrack without consuming video or advancing PVR.
    Call on the player owner, never from an IRQ or reader callback. May read
    audio input. No work before start or on silent movies. Returns 0 on
    success, -1 on fault. Normal poll already includes this service. */
int kosdec_tm2x_service_audio(kosdec_tm2x_player_t *player);

/** Stop or skip. On success *player is cleared. On failure retain everything
    and retry close; an untracked scene failure requires device recovery. */
int kosdec_tm2x_close(kosdec_tm2x_player_t **player);

#ifdef __cplusplus
}
#endif
#endif
