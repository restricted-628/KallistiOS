#ifndef KOSDEC_SFD_AUDIO_WORKSPACE_INTERNAL_H
#define KOSDEC_SFD_AUDIO_WORKSPACE_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static inline bool sfd_audio_coded_capacity_valid(size_t bytes) {
    /* The C0 reader uses a libADX ring joint with no extra slack. */
    return bytes && bytes <= INT32_MAX;
}

bool sfd_audio_stream_capacity_valid(size_t capacity, uint32_t ring);

#endif
