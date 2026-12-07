/* Copyright (C) 2026 Joseph Black */
#include <kosdec/mp2_stream.h>

#include <stdio.h>
#include <stdlib.h>

/* MPEG-1 Layer II, 128 kbit/s, 44.1 kHz stereo, no CRC or padding.
   Zero bit allocations make this single 417-byte frame silent. */
static const uint8_t input[417] = {0xff, 0xfd, 0x80, 0x00};

int main(void) {
    int16_t pcm[2 * KOSDEC_MP2_FRAME_SAMPLES];
    const size_t samples = sizeof(pcm) / sizeof(*pcm);
    const size_t bytes = kosdec_mp2_stream_workspace_size();
    void *workspace = malloc(bytes);
    if(!workspace)
        return EXIT_FAILURE;

    struct kosdec_mp2_stream *stream = kosdec_mp2_stream_init(workspace, bytes);
    int result = EXIT_FAILURE;
    if(!stream)
        goto done;

    const size_t first = 17;
    struct kosdec_mp2_progress frame =
        kosdec_mp2_stream_decode(stream, input, first, false, pcm, samples);
    if(frame.result != KOSDEC_MP2_NEED_INPUT || frame.consumed != first)
        goto done;

    /* Advance only by the consumed count. Final input stays set on retry. */
    const size_t consumed = frame.consumed;
    frame = kosdec_mp2_stream_decode(stream, input + consumed,
        sizeof(input) - consumed, true, pcm, samples);
    if(frame.result != KOSDEC_MP2_OK || frame.consumed != sizeof(input) - consumed ||
       frame.frames != KOSDEC_MP2_FRAME_SAMPLES || frame.format.sample_rate != 44100 ||
       frame.format.channels != 2)
        goto done;

    for(size_t i = 0; i < frame.frames * frame.format.channels; ++i)
        if(pcm[i] != 0)
            goto done;

    if(kosdec_mp2_stream_decode(stream, NULL, 0, true, NULL, 0).result != KOSDEC_MP2_DONE)
        goto done;

    puts("MP2: decoded 1152 silent stereo frames at 44100 Hz; reached EOF");
    result = EXIT_SUCCESS;

done:
    free(workspace);
    if(result != EXIT_SUCCESS)
        fputs("MP2 example failed\n", stderr);
    return result;
}
