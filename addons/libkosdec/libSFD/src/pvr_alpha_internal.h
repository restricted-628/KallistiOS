#ifndef KOSDEC_SFD_PVR_ALPHA_INTERNAL_H
#define KOSDEC_SFD_PVR_ALPHA_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

enum { SFD_PVR_LUMA_LEVELS = 256 };

struct sfd_pvr_alpha_curves {
    uint8_t opacity[SFD_PVR_LUMA_LEVELS];
    uint8_t display_y[SFD_PVR_LUMA_LEVELS];
};

void sfd_pvr_alpha_init(struct sfd_pvr_alpha_curves *three,
    struct sfd_pvr_alpha_curves *five);
bool sfd_pvr_alpha_quantize(const float *alpha, uint8_t *out);
bool sfd_pvr_alpha_update_three(uint8_t *opacity, unsigned bank, const float *alpha);

#endif
