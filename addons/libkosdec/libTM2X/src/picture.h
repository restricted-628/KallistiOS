/* Copyright (C) 2026 Joseph Black */
#ifndef TM2X_PICTURE_H
#define TM2X_PICTURE_H
#include <kosdec/tm2x.h>

/* Synchronous, between completed tile rows. No reader or sound dependency
   in the packet decoder. Failure abandons the uncommitted surface. */
enum kosdec_tm2x_result tm2x_decode_serviced(kosdec_tm2x_t *, const void *,
    size_t, const uint8_t **, int (*service)(void *), void *context);
#endif
