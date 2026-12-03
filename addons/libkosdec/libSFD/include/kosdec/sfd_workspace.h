/* Copyright (C) 2026 Joseph Black */
/* Caller-owned storage for a native Sofdec title and its presenter. */
#ifndef KOSDEC_SFD_WORKSPACE_H
#define KOSDEC_SFD_WORKSPACE_H

#include <kosdec/sfd_player.h>
#include <kosdec/sfd_present.h>

#ifdef __cplusplus
extern "C" {
#endif

struct kosdec_sfd_title_config {
    size_t video_coded_bytes, input_queue_bytes;
    size_t picture_slots, surface_points;
    bool expose_audio, external_decoder;
    enum kosdec_sfd_picture_profile profile;
    bool reserve_matte; /* Managed PVR workspace only. */
    bool reserve_held_mask; /* Managed PVR capture of the last uploaded opacity mask. */
    uint8_t audio_stream_id; /* 0 selects C0; otherwise C0 through DF. */
    bool external_composition; /* Managed PVR color and opacity upload staging. */
};

struct kosdec_sfd_workspace_requirements {
    size_t bytes, alignment;
    size_t decoder_bytes, decoder_alignment;
    size_t composition_bytes, composition_alignment;
};

/* With external_composition on a managed PVR title, allocate the reported
   DMA-readable composition span separately. Its address and backing must
   be disjoint from the title, decoder and scene. The title exclusively
   borrows it for color and opacity packing through checked destruction.
   Leave both composition fields zero when using the built-in buffer. */
struct kosdec_sfd_title_storage {
    void *memory;
    size_t bytes;
    void *decoder_memory;
    size_t decoder_bytes;
    void *composition_memory;
    size_t composition_bytes;
};

struct kosdec_sfd_title_parts {
    struct kosdec_sfd_player *player;
    struct kosdec_sfd_present *present;
};

/* Calculate the exact CPU work area for the selected picture profile and
   chosen buffer capacities. A zero input queue omits push and file
   read-ahead. Surface points are optional complete quads. With
   external_decoder, allocate and map the separate decoder region
   using the reported size and alignment. Otherwise both decoder
   requirement fields are zero. False leaves requirements unchanged. */
bool kosdec_sfd_title_measure(const struct kosdec_sfd_title_config *config,
    struct kosdec_sfd_workspace_requirements *requirements);

/* Initialize a title in the measured storage. The optional backend
   borrows caller-owned rendering resources. A nonzero surface count
   requires a backend with submit_surfaces. For external_decoder the
   two storage regions must have disjoint backing as well as addresses.
   Otherwise decoder_memory and decoder_bytes must both be zero.
   Keep the storage descriptor, config, backend and out disjoint from
   writable storage. Failure leaves out unchanged. Keep storage and
   backing resources through checked title stop. This call performs no
   allocation or device work. */
bool kosdec_sfd_title_init(const struct kosdec_sfd_title_storage *storage,
    const struct kosdec_sfd_title_config *config,
    const struct kosdec_sfd_render_backend *backend, struct kosdec_sfd_title_parts *out);

/* Destroy a video-only title and clear its published parts. BUSY or
   ERROR means keep the same parts and all backing storage for retry.
   Release CPU or decoder loans, poll draw and surface receipts, and
   return loans from the player-owned input joint before retrying.
   Destruction closes new source and presentation admission. An empty
   set of parts succeeds. On success the component references expire.
   Caller-owned resources can be reclaimed by their respective owners. */
enum kosdec_sfd_player_result kosdec_sfd_title_destroy(struct kosdec_sfd_title_parts *parts);

#ifdef __cplusplus
}
#endif
#endif
