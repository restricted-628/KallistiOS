/* Copyright (C) 2026 Joseph Black */

#ifndef KOSDEC_SFD_DISPLAY_FILTER_H
#define KOSDEC_SFD_DISPLAY_FILTER_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum kosdec_sfd_display_filter {
    KOSDEC_SFD_DISPLAY_FILTER_OFF,
    KOSDEC_SFD_DISPLAY_FILTER_NORMAL,
    KOSDEC_SFD_DISPLAY_FILTER_SQUARE_PIXEL
};

/* Application-owned PVR render-output controls. Call between scenes on the
   sole display owner, with initialized, idle PVR and no frame awaiting
   display. All subsequent framebuffer renders use the chosen settings.
   The application owns any restoration before switching to other content.
   On failure these calls return -1 with errno and leave the registers alone.

   Mode selection supports native 320x240 progressive, 640x480 VGA or
   analog interlace, and 768x576 PAL interlace. Normal restores the PVR
   initialization scale for that framebuffer. Square-pixel applies to
   640x480 NTSC interlace and leaves the other supported modes as they
   were. Other video geometries return ENOTSUP. */
int kosdec_sfd_display_set_filter(enum kosdec_sfd_display_filter mode);

/* Set the three-tap vertical filter weights in render register order. The
   input uses a signed brightness and a binary32 strength. A product that
   cannot be truncated to a signed 32-bit value returns ERANGE. */
int kosdec_sfd_display_set_filter_weights(int32_t brightness, float strength);

#ifdef __cplusplus
}
#endif
#endif
