/* Copyright (C) 2026 Joseph Black */
/* Caller-owned system service and field hook for native libSFD. */
#ifndef KOSDEC_SFD_SYSTEM_H
#define KOSDEC_SFD_SYSTEM_H

#include <kosdec/sfd_player.h>
#include <kosdec/sfd_present.h>

#ifdef __cplusplus
extern "C" {
#endif

struct kosdec_sfd_playback;

enum kosdec_sfd_error_operation {
    KOSDEC_SFD_ERROR_PLAYER,
    KOSDEC_SFD_ERROR_PLAYBACK,
    KOSDEC_SFD_ERROR_UPLOAD,
    KOSDEC_SFD_ERROR_RETIRE,
    KOSDEC_SFD_ERROR_DRAW
};

struct kosdec_sfd_error {
    enum kosdec_sfd_error_operation operation;
    size_t slot; /* Presentation pass slot, or zero for a single player. */
    int result; /* Player/present result, or positive errno for playback. */
    const char *message;
};

typedef void (*kosdec_sfd_error_fn)(void *context, const struct kosdec_sfd_error *error);

/* Zero-initialize before first use. Do not copy or edit a live system.
   Use one serialized thread owner. Keep the system alive at a stable
   address until final finish succeeds, before shutting down KOS VBlank. */
struct kosdec_sfd_system {
    unsigned references;
    int vblank_handler;
    volatile uint32_t field_counter;
    volatile bool field_seen;
    bool servicing;
    kosdec_sfd_error_fn error;
    void *error_context;
};

/* Acquire/release one reference to the caller's field hook. Only first init
   installs it, and only final finish removes it and clears registration.
   An unsuccessful final removal retains the owner for retry. Titles and
   scene/resource retirement stay caller-owned. The hook counts fields
   only. No decode, presentation or user callback occurs in the IRQ.
   The int-valued system calls return zero or a positive errno. */
int kosdec_sfd_system_init(struct kosdec_sfd_system *system);
int kosdec_sfd_system_finish(struct kosdec_sfd_system *system);

/* Register or replace the system's error handler. NULL unregisters it.
   Managed service reports each failing operation on the owner before
   returning. The diagnostic is borrowed for the call. Callbacks may query
   titles but must not modify the active pass or its objects. Same-system
   service, registration and lifetime reentry return BUSY/EBUSY. */
int kosdec_sfd_system_set_error_handler(struct kosdec_sfd_system *system,
    kosdec_sfd_error_fn error, void *context);

/* Feed a consistent snapshot of the installed hook into the existing field
   pass. Before the first field the observation is unqualified. Observe
   cadence and title clocks through their usual caller configuration. */
int kosdec_sfd_system_vsync_pass(struct kosdec_sfd_system *system,
    struct kosdec_sfd_present *const *titles, size_t count,
    const struct kosdec_sfd_vsync_audio_sample *audio, bool *updated);

/* Same ordering and array/scene contract as present_service_pass.
   Dispatch renderer errors in service order after recording all results. */
int kosdec_sfd_system_present_pass(struct kosdec_sfd_system *system,
    struct kosdec_sfd_present *const *titles, size_t title_count,
    enum kosdec_sfd_present_result *uploads,
    struct kosdec_sfd_present *const *renderers, size_t renderer_count,
    struct kosdec_sfd_draw_pass_result *draws);

/* Same output/loan contract as player_service. A failed decode or source
   read invokes the current error handler with an appropriate diagnostic. */
enum kosdec_sfd_player_result kosdec_sfd_system_service_player(struct kosdec_sfd_system *system,
    struct kosdec_sfd_player *player, union kosdec_sfd_player_output *output);

/* Optional combined A/V entry using the same hook snapshot. Retains the
   playback service return convention and reports latched playback faults. */
int kosdec_sfd_system_service_playback(struct kosdec_sfd_system *system,
    struct kosdec_sfd_playback *playback);

/* Call on the serialized owner during bounded presentation waits. Service
   buffered ADX and an active output lease on a new field or a shorter
   timer deadline, without reading input or advancing video or display fields.
   Does not start/stop playback. Continue normal service to replenish input.
   Never call from an interrupt, callback or another thread. */
int kosdec_sfd_system_service_audio(struct kosdec_sfd_system *system,
    struct kosdec_sfd_playback *playback);

#ifdef __cplusplus
}
#endif
#endif
