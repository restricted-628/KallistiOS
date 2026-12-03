/* Copyright (C) 2026 Joseph Black */
#ifndef KOSDEC_MP2_STREAM_H
#define KOSDEC_MP2_STREAM_H

#include <kosdec/mp2.h>

#ifdef __cplusplus
extern "C" {
#endif

struct kosdec_mp2_stream;
struct kosdec_mp2_progress {
    enum kosdec_mp2_result result;
    size_t consumed, frames;
    struct kosdec_mp2_frame format;
};

size_t kosdec_mp2_stream_workspace_size(void);
size_t kosdec_mp2_stream_workspace_alignment(void);
struct kosdec_mp2_stream *kosdec_mp2_stream_init(void *memory, size_t bytes);

/* Admit one frame at most. Each call reports input consumed, including on
   NEED_OUTPUT. Feed the unconsumed suffix, preserving final_input on retry.
   PCM capacity is counted in int16_t samples. Success produces 1152 frames.
   A complete frame stays staged on NEED_OUTPUT. Input errors and final EOF
   are sticky until reinit. See mp2.h for ownership and format changes. */
struct kosdec_mp2_progress kosdec_mp2_stream_decode(struct kosdec_mp2_stream *stream,
    const uint8_t *input, size_t bytes, bool final_input, int16_t *pcm, size_t pcm_samples);

#ifdef __cplusplus
}
#endif
#endif
