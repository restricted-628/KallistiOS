/* Copyright (C) 2026 Joseph Black */
#ifndef KOSDEC_DUCK_H
#define KOSDEC_DUCK_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum kosdec_duck_result {
    KOSDEC_DUCK_OK, KOSDEC_DUCK_INVALID, KOSDEC_DUCK_NO_SPACE
};

enum kosdec_duck_tag {
    KOSDEC_DUCK_DK4 = 0x61, KOSDEC_DUCK_DK3 = 0x62
};

/** Sample frames per block, or zero for invalid format or size. */
size_t kosdec_duck_frames(unsigned tag, unsigned channels, size_t block_bytes);

/** One complete Duck DK3 stereo block (AVI wave tag 0x62). Capacity and
    written count stereo frames, not bytes. Source and output must be disjoint. */
enum kosdec_duck_result kosdec_dk3_decode(const void *block, size_t bytes,
    int16_t *pcm, size_t capacity, size_t *written);

/** One complete DK4 block (AVI wave tag 0x61). One or two channels.
    Capacity and written count sample frames. Stereo output is interleaved. */
enum kosdec_duck_result kosdec_dk4_decode(const void *block, size_t bytes,
    unsigned channels, int16_t *pcm, size_t capacity, size_t *written);

#ifdef __cplusplus
}
#endif
#endif
