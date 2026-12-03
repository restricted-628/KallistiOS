/* Copyright (C) 2026 Joseph Black */
#ifndef KOSDEC_MP2_H
#define KOSDEC_MP2_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { KOSDEC_MP2_FRAME_SAMPLES = 1152, KOSDEC_MP2_MAX_FRAME_BYTES = 1729 };

enum kosdec_mp2_result {
    KOSDEC_MP2_OK, KOSDEC_MP2_NEED_INPUT, KOSDEC_MP2_NEED_OUTPUT,
    KOSDEC_MP2_INVALID, KOSDEC_MP2_UNSUPPORTED, KOSDEC_MP2_BAD_ARGUMENT,
    KOSDEC_MP2_FORMAT_CHANGE, KOSDEC_MP2_BAD_CRC,
    KOSDEC_MP2_DONE, KOSDEC_MP2_TRUNCATED
};

enum kosdec_mp2_mode {
    KOSDEC_MP2_STEREO, KOSDEC_MP2_JOINT_STEREO, KOSDEC_MP2_DUAL_CHANNEL,
    KOSDEC_MP2_MONO
};

struct kosdec_mp2_frame {
    unsigned sample_rate, bitrate_kbps, bytes, channels;
    enum kosdec_mp2_mode mode;
    bool protected_by_crc;
};

struct kosdec_mp2_decoder;

/* Probe four header bytes. The result and output describe one frame. */
enum kosdec_mp2_result kosdec_mp2_probe(const uint8_t *input, size_t bytes,
    struct kosdec_mp2_frame *frame);

size_t kosdec_mp2_workspace_size(void);
size_t kosdec_mp2_workspace_alignment(void);
struct kosdec_mp2_decoder *kosdec_mp2_init(void *memory, size_t bytes);

/* Decode one complete frame to interleaved PCM16. Pass the accessible PCM
   capacity in int16_t samples. On success, advance input by frame->bytes.
   NEED_INPUT, NEED_OUTPUT and errors preserve the PCM and synthesis history.
   Start a fresh decoder after a seek or before changing rate/channel count.
   Serialize calls and keep input, output, frame and workspace disjoint. */
enum kosdec_mp2_result kosdec_mp2_decode(struct kosdec_mp2_decoder *decoder,
    const uint8_t *input, size_t bytes, int16_t *pcm, size_t pcm_samples,
    struct kosdec_mp2_frame *frame);

#ifdef __cplusplus
}
#endif
#endif
