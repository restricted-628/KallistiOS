/* Copyright (C) 2026 Joseph Black */

#include <kosdec/sfd_pvr_fx.h>
#include <errno.h>

int kosdec_sfd_pvr_fx_init(struct kosdec_sfd_pvr_fx *owner,
    const struct kosdec_sfd_fx_config *config, struct kosdec_sfd_pvr_scene *scene,
    pvr_list_t list, void *buffer, size_t bytes) {
    if(!owner || !scene || !buffer || (uintptr_t)buffer % 32 || bytes < 128 || bytes % 64 ||
       (list != PVR_LIST_OP_POLY && list != PVR_LIST_TR_POLY))
        return EINVAL;
    if(owner->scene || owner->fx.owner || scene->open)
        return EBUSY;
    int result = kosdec_sfd_fx_init(&owner->fx, config);
    if(result)
        return result;
    if(kosdec_sfd_pvr_set_vertex_buffer(list, buffer, bytes, NULL) < 0) {
        result = errno;
        (void)kosdec_sfd_fx_finish(&owner->fx);
        return result;
    }
    owner->scene = scene;
    return 0;
}

int kosdec_sfd_pvr_fx_finish(struct kosdec_sfd_pvr_fx *owner) {
    if(!owner)
        return EINVAL;
    if(owner->scene && owner->scene->open)
        return EBUSY;
    int result = kosdec_sfd_fx_finish(&owner->fx);
    if(!result)
        owner->scene = NULL;
    return result;
}
