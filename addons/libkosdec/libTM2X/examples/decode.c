/* Copyright (C) 2026 Joseph Black */
#include <kosdec/tm2x.h>
#include "../src/audio.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int read_at(void *file, uint32_t pos, void *dst, size_t n) {
    return fseek(file, (long)pos, SEEK_SET) || fread(dst, 1, n, file) != n;
}

static int run(FILE *file, uint32_t len, int video, int audio) {
    kosdec_tm2x_avi_t m;
    if(kosdec_tm2x_open(&m, read_at, file, len))
        return 1;
    int sound = m.audio && tm_supported(&m);
    if(audio && !sound)
        return 1;
    static kosdec_tm2x_t ctx;
    size_t frame = kosdec_tm2x_bytes(m.width, m.height);
    uint8_t *mem = malloc(frame * 2);
    size_t max_pcm = sound ? tm_frames(&m) : 0;
    int16_t *pcm = sound ? malloc(max_pcm * 2 * sizeof(*pcm)) : NULL;
    uint8_t *packet = NULL;
    size_t capacity = 0;
    int status = 1;
    if(!mem || (sound && !pcm) ||
       kosdec_tm2x_init(&ctx, m.width, m.height, mem, mem + frame, frame))
        goto done;
    unsigned frames = 0, samples = 0;
    uint32_t pos, bytes;
    const uint8_t *image = NULL;
    if(sound) {
        tm_audio_t cursor = { .avi = m };
        capacity = tm_batch(&m);
        packet = malloc(capacity);
        if(!packet)
            goto done;
        size_t count;
        int rc;
        while((rc = tm_block(&cursor, packet, pcm, max_pcm, &count)) > 0) {
            if(audio && fwrite(pcm, 2 * m.channels, count, stdout) != count)
                goto done;
            samples += count;
        }
        if(rc < 0)
            goto done;
    }
    for(;;) {
        int type = kosdec_tm2x_next(&m, &pos, &bytes);
        if(type == KOSDEC_TM2X_END)
            break;
        if(type == KOSDEC_TM2X_AVI_ERROR)
            goto done;
        if(type == KOSDEC_TM2X_AUDIO)
            continue;
        if(bytes > capacity) {
            if(bytes > 4 * 1024 * 1024)
                goto done;
            void *newbuf = realloc(packet, bytes);
            if(!newbuf)
                goto done;
            packet = newbuf;
            capacity = bytes;
        }
        if(bytes && read_at(file, pos, packet, bytes))
            goto done;
        if(type == KOSDEC_TM2X_VIDEO &&
           kosdec_tm2x_decode(&ctx, packet, bytes, &image))
            goto done;
        if(!image || (video && fwrite(image, 1, frame, stdout) != frame))
            goto done;
        ++frames;
    }
    fprintf(stderr, "%ux%u %u/%u fps: %u pictures, %u audio frames\n",
            m.width, m.height, (unsigned)m.rate, (unsigned)m.scale, frames, samples);
    status = !frames || fflush(stdout);
done:
    free(packet);
    free(pcm);
    free(mem);
    return status;
}

int main(int argc, char **argv) {
    int video = argc == 3 && !strcmp(argv[2], "uyvy");
    int audio = argc == 3 && !strcmp(argv[2], "pcm");
    if(argc != 2 && !video && !audio) {
        fprintf(stderr, "usage: decode movie.avi [uyvy|pcm]\n");
        return 2;
    }
    FILE *file = fopen(argv[1], "rb");
    if(!file)
        return 1;
    long n = fseek(file, 0, SEEK_END) ? -1 : ftell(file);
    int error = n <= 0 || (unsigned long)n > UINT32_MAX ||
                run(file, (uint32_t)n, video, audio);
    fclose(file);
    return error;
}
