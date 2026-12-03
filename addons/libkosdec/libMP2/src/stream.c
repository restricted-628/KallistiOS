/* Copyright (C) 2026 Joseph Black */
#include <kosdec/mp2_stream.h>
#include "mp2_internal.h"

#include <stdalign.h>
#include <string.h>

struct kosdec_mp2_stream {
    struct kosdec_mp2_decoder decoder;
    struct kosdec_mp2_frame format;
    uint8_t input[KOSDEC_MP2_MAX_FRAME_BYTES];
    size_t available;
    enum kosdec_mp2_result terminal;
};

size_t kosdec_mp2_stream_workspace_size(void) {
    return sizeof(struct kosdec_mp2_stream);
}

size_t kosdec_mp2_stream_workspace_alignment(void) {
    return alignof(struct kosdec_mp2_stream);
}

struct kosdec_mp2_stream *kosdec_mp2_stream_init(void *memory, size_t bytes) {
    if(!memory || bytes < sizeof(struct kosdec_mp2_stream) ||
       (uintptr_t)memory % alignof(struct kosdec_mp2_stream))
        return NULL;
    return memset(memory, 0, sizeof(struct kosdec_mp2_stream));
}

static void stage(struct kosdec_mp2_stream *s, const uint8_t *input, size_t bytes,
    size_t needed, size_t *consumed) {
    if(needed <= s->available || *consumed == bytes)
        return;
    size_t count = needed - s->available;
    if(count > bytes - *consumed)
        count = bytes - *consumed;
    memcpy(s->input + s->available, input + *consumed, count);
    s->available += count;
    *consumed += count;
}

struct kosdec_mp2_progress kosdec_mp2_stream_decode(struct kosdec_mp2_stream *s,
    const uint8_t *input, size_t bytes, bool final_input, int16_t *pcm, size_t capacity) {
    struct kosdec_mp2_progress out = { .result = KOSDEC_MP2_BAD_ARGUMENT };
    if(!s || (!input && bytes) || (!pcm && capacity))
        return out;
    if(s->terminal != KOSDEC_MP2_OK) {
        out.result = s->terminal;
        return out;
    }

    if(!s->format.bytes) {
        stage(s, input, bytes, 4, &out.consumed);
        if(s->available < 4)
            goto need_input;
        out.result = kosdec_mp2_probe(s->input, s->available, &s->format);
        if(out.result != KOSDEC_MP2_OK) {
            s->terminal = out.result;
            return out;
        }
    }
    stage(s, input, bytes, s->format.bytes, &out.consumed);
    if(s->available < s->format.bytes)
        goto need_input;
    out.format = s->format;
    out.result = kosdec_mp2_decode(&s->decoder, s->input, s->available, pcm, capacity, &out.format);
    if(out.result == KOSDEC_MP2_OK) {
        out.frames = KOSDEC_MP2_FRAME_SAMPLES;
        s->available = 0;
        s->format.bytes = 0;
    } else if(out.result != KOSDEC_MP2_NEED_OUTPUT) {
        s->terminal = out.result;
    }
    return out;

need_input:
    out.result = KOSDEC_MP2_NEED_INPUT;
    if(final_input) {
        out.result = s->available ? KOSDEC_MP2_TRUNCATED : KOSDEC_MP2_DONE;
        s->terminal = out.result;
    }
    return out;
}
