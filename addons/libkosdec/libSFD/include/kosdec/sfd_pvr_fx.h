/* Copyright (C) 2026 Joseph Black */
#ifndef KOSDEC_SFD_PVR_FX_H
#define KOSDEC_SFD_PVR_FX_H

#include <kosdec/sfd_fx.h>
#include <kosdec/sfd_pvr_scene.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Zero-initialize once. Use the embedded FX object for system and worker
   operations. Use the owner below for init and finish. */
struct kosdec_sfd_pvr_fx {
    struct kosdec_sfd_fx fx;
    struct kosdec_sfd_pvr_scene *scene;
};

/* Associate an existing buffered PVR scene with one FX owner and bind its
   application's vertex allocation to the selected list. The caller owns
   PVR and must serialize scene, vertex-buffer and FX operations. The
   allocation must live through a later successful replacement or PVR
   shutdown. If init fails, finish can retry any remaining FX cleanup.
   Returns zero or positive errno. */
int kosdec_sfd_pvr_fx_init(struct kosdec_sfd_pvr_fx *owner,
    const struct kosdec_sfd_fx_config *config, struct kosdec_sfd_pvr_scene *scene,
    pvr_list_t list, void *buffer, size_t bytes);

/* Retire FX after the scene has been submitted and owned titles have
   retired their draws. A failed finish keeps the association for retry.
   The caller retains PVR ownership and the vertex-buffer registration. */
int kosdec_sfd_pvr_fx_finish(struct kosdec_sfd_pvr_fx *owner);

#ifdef __cplusplus
}
#endif
#endif
