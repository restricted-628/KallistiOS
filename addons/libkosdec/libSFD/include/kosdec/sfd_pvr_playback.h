/* Copyright (C) 2026 Joseph Black */
/* Managed PVR textures for a combined video and audio playback owner. */
#ifndef KOSDEC_SFD_PVR_PLAYBACK_H
#define KOSDEC_SFD_PVR_PLAYBACK_H

#include <kosdec/sfd_playback.h>
#include <kosdec/sfd_pvr_scene.h>

#ifdef __cplusplus
extern "C" {
#endif

struct kosdec_sfd_pvr_playback;

bool kosdec_sfd_pvr_playback_measure(const struct kosdec_sfd_playback_config *config,
    struct kosdec_sfd_workspace_requirements *requirements);

/* Measure and allocate CPU storage before calling create. As for movie_create,
   PVR and the scene remain caller-owned. Sound initializes separately and
   acquires its own resources during playback. Requires libADX. On failure,
   releases any textures created by this call and leaves out unchanged. */
int kosdec_sfd_pvr_playback_create(const struct kosdec_sfd_title_storage *storage,
    const struct kosdec_sfd_playback_config *config, struct kosdec_sfd_pvr_scene *scene,
    struct kosdec_sfd_pvr_playback **out);

/* Borrow the parts for source, clock and presenter service. Destroy them
   through this owner. Use the renderer in the same serialized scene domain. */
const struct kosdec_sfd_playback_parts *kosdec_sfd_pvr_playback_parts(
    const struct kosdec_sfd_pvr_playback *playback);
/* Held-mask blending uses the same capture and lifetime as the movie owner.
   Set title.reserve_held_mask before measuring the playback workspace. */
bool kosdec_sfd_pvr_playback_set_blend(struct kosdec_sfd_pvr_playback *playback,
    enum kosdec_sfd_blend blend);

/* Same table and lifetime contract as pvr_movie_set_luma_table. */
bool kosdec_sfd_pvr_playback_set_luma_table(struct kosdec_sfd_pvr_playback *playback,
    const float *alpha);

/* Same bank and lifetime contract as pvr_movie_set_alpha3_table. */
bool kosdec_sfd_pvr_playback_set_alpha3_table(struct kosdec_sfd_pvr_playback *playback,
    unsigned bank, const float *alpha);

/* Same staging contract as pvr_movie_set_matte. Set title.reserve_matte
   before measuring and creating the managed playback workspace. */
bool kosdec_sfd_pvr_playback_set_matte(struct kosdec_sfd_pvr_playback *playback,
    const void *pixels, size_t bytes);

/* Returns the same error codes as playback_destroy. A nonzero result keeps
   the same owner, VRAM and workspace alive for retry. After success release
   the CPU workspace separately. Repeated destroy succeeds before release
   when called with a nonzero timeout. */
int kosdec_sfd_pvr_playback_destroy(struct kosdec_sfd_pvr_playback *playback, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif
#endif
