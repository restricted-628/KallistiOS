#ifndef KOSDEC_SFD_PVR_INTERNAL_H
#define KOSDEC_SFD_PVR_INTERNAL_H

#include <kosdec/sfd_pvr_scene.h>
#include "mpeg_internal.h"

enum { SFD_PVR_MIN_COMPOSITION_BYTES = 512 * 256 * 2 };

static inline bool sfd_pvr_picture_blend(enum kosdec_sfd_blend blend) {
    return blend == KOSDEC_SFD_BLEND_ALPHA3 || blend == KOSDEC_SFD_BLEND_ALPHA5 ||
        blend == KOSDEC_SFD_BLEND_MATTE || blend == KOSDEC_SFD_BLEND_HELD_MASK;
}

static inline bool sfd_pvr_masked_blend(enum kosdec_sfd_blend blend) {
    return blend == KOSDEC_SFD_BLEND_LUMA || blend == KOSDEC_SFD_BLEND_ALPHA256 ||
        sfd_pvr_picture_blend(blend);
}

static inline unsigned sfd_pvr_texture_width(enum kosdec_sfd_picture_profile profile) {
    unsigned width = sfd_picture_layout(profile).width;
    return width <= 256 ? 256 : width <= 512 ? 512 : 1024;
}

static inline unsigned sfd_pvr_texture_height(enum kosdec_sfd_picture_profile profile) {
    return sfd_picture_layout(profile).height <= 256 ? 256 : 512;
}

static inline unsigned sfd_pvr_mask_width(enum kosdec_sfd_picture_profile profile) {
    return sfd_pvr_texture_width(profile);
}

static inline size_t sfd_pvr_composition_bytes(enum kosdec_sfd_picture_profile profile) {
    unsigned width = sfd_pvr_texture_width(profile);
    size_t color = (size_t)width * sfd_pvr_texture_height(profile) * sizeof(uint16_t);
    size_t mask = (size_t)width * width;
    size_t bytes = color > mask ? color : mask;
    return bytes < SFD_PVR_MIN_COMPOSITION_BYTES ? SFD_PVR_MIN_COMPOSITION_BYTES : bytes;
}

struct sfd_pvr_resources;
struct sfd_pvr_resource_layout {
    size_t state, surfaces, textures, slots, matte, held_mask, mask_bytes, pixels;
    bool reserve_matte, reserve_held_mask, external_pixels;
};

bool sfd_pvr_resource_layout(struct kosdec_sfd_workspace_requirements *work,
    const struct kosdec_sfd_title_config *config, struct sfd_pvr_resource_layout *layout);
bool sfd_pvr_composition_valid(const struct kosdec_sfd_title_storage *storage,
    const struct kosdec_sfd_workspace_requirements *work);
struct sfd_pvr_resources *sfd_pvr_resource_create(const struct kosdec_sfd_title_storage *storage,
    const struct sfd_pvr_resource_layout *layout, struct kosdec_sfd_pvr_scene *scene,
    size_t count, enum kosdec_sfd_picture_profile profile, struct kosdec_sfd_render_backend *backend);
void sfd_pvr_resource_release(struct sfd_pvr_resources *resources);
bool sfd_pvr_resource_set_blend(struct sfd_pvr_resources *resources, enum kosdec_sfd_blend blend);

bool sfd_pvr_resource_set_matte(struct sfd_pvr_resources *resources,
    const void *pixels, size_t bytes);
bool sfd_pvr_resource_set_luma_table(struct sfd_pvr_resources *resources, const float *alpha);

bool sfd_pvr_resource_set_alpha3_table(struct sfd_pvr_resources *resources,
    unsigned bank, const float *alpha);

#endif
