/* Copyright (C) 2026 Joseph Black */

#include <kosdec/sfd_pvr_playback.h>

#include "pvr_internal.h"
#include "workspace_internal.h"

#include <errno.h>
#include <stdalign.h>

struct kosdec_sfd_pvr_playback {
    struct kosdec_sfd_playback_parts parts;
    struct sfd_pvr_resources *resources;
};

struct pvr_playback_layout {
    struct kosdec_sfd_workspace_requirements work;
    struct sfd_pvr_resource_layout resource;
    size_t owner;
};

static bool pvr_playback_layout(const struct kosdec_sfd_playback_config *config,
    struct pvr_playback_layout *layout) {
    return kosdec_sfd_playback_measure(config, &layout->work) &&
           sfd_workspace_take(&layout->work, sizeof(struct kosdec_sfd_pvr_playback),
               alignof(struct kosdec_sfd_pvr_playback), &layout->owner) &&
           sfd_pvr_resource_layout(&layout->work, &config->title, &layout->resource);
}

bool kosdec_sfd_pvr_playback_measure(const struct kosdec_sfd_playback_config *config,
    struct kosdec_sfd_workspace_requirements *requirements) {
    struct pvr_playback_layout layout;
    if(!requirements || !pvr_playback_layout(config, &layout))
        return false;
    *requirements = layout.work;
    return true;
}

int kosdec_sfd_pvr_playback_create(const struct kosdec_sfd_title_storage *storage,
    const struct kosdec_sfd_playback_config *config, struct kosdec_sfd_pvr_scene *scene,
    struct kosdec_sfd_pvr_playback **out) {
    struct pvr_playback_layout layout;
    if(!scene || !out || !pvr_playback_layout(config, &layout) ||
       !sfd_workspace_storage_valid(storage, &layout.work) ||
       !sfd_pvr_composition_valid(storage, &layout.work)) {
        errno = EINVAL;
        return -1;
    }

    struct kosdec_sfd_render_backend backend;
    struct sfd_pvr_resources *resources = sfd_pvr_resource_create(storage,
        &layout.resource, scene, config->title.picture_slots, config->title.profile, &backend);
    if(!resources)
        return -1;
    struct kosdec_sfd_pvr_playback *playback = (void *)((uint8_t *)storage->memory + layout.owner);
    if(!kosdec_sfd_playback_workspace_init(storage, config, &backend, &playback->parts)) {
        sfd_pvr_resource_release(resources);
        errno = EINVAL;
        return -1;
    }
    playback->resources = resources;
    *out = playback;
    return 0;
}

const struct kosdec_sfd_playback_parts *kosdec_sfd_pvr_playback_parts(
    const struct kosdec_sfd_pvr_playback *playback) {
    return playback && playback->resources ? &playback->parts : NULL;
}

bool kosdec_sfd_pvr_playback_set_blend(struct kosdec_sfd_pvr_playback *playback,
    enum kosdec_sfd_blend blend) {
    return playback && sfd_pvr_resource_set_blend(playback->resources, blend);
}

bool kosdec_sfd_pvr_playback_set_luma_table(struct kosdec_sfd_pvr_playback *playback,
    const float *alpha) {
    return playback && sfd_pvr_resource_set_luma_table(playback->resources, alpha);
}

bool kosdec_sfd_pvr_playback_set_alpha3_table(struct kosdec_sfd_pvr_playback *playback,
    unsigned bank, const float *alpha) {
    return playback && sfd_pvr_resource_set_alpha3_table(playback->resources, bank, alpha);
}

bool kosdec_sfd_pvr_playback_set_matte(struct kosdec_sfd_pvr_playback *playback,
    const void *pixels, size_t bytes) {
    return playback && sfd_pvr_resource_set_matte(playback->resources, pixels, bytes);
}

int kosdec_sfd_pvr_playback_destroy(struct kosdec_sfd_pvr_playback *playback, uint32_t timeout_ms) {
    if(!playback || !timeout_ms)
        return EINVAL;
    if(!playback->resources)
        return 0;
    int error = kosdec_sfd_playback_destroy(&playback->parts, timeout_ms);
    if(!error) {
        sfd_pvr_resource_release(playback->resources);
        playback->resources = NULL;
    }
    return error;
}
