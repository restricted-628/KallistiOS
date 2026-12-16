/* Keep SH4DER's host-only polygon header distinct from the KOS PVR mock. */
#ifndef TEST_SH4DER_HOST_GLOW_H
#define TEST_SH4DER_HOST_GLOW_H
#define pvr_poly_hdr_t sh4der_host_poly_hdr_t
#include <sh4der/sh4der_glow.h>
#undef pvr_poly_hdr_t
#endif
