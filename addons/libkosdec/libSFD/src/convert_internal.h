#ifndef KOSDEC_SFD_CONVERT_INTERNAL_H
#define KOSDEC_SFD_CONVERT_INTERNAL_H

#include <stddef.h>
#include <kosdec/sfd_mpeg.h>

void sfd_rgb565_frame(const struct kosdec_sfd_mpeg_frame *frame, uint16_t *pixels,
    size_t stride, const uint8_t *display_y);

#endif
