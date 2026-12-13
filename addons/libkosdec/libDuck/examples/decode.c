/* Copyright (C) 2026 Joseph Black */
#include <kosdec/duck.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Decode extracted, fixed-size Duck blocks; no AVI headers or chunk pads. */
int main(int argc, char **argv) {
    if(argc != 5) {
        fprintf(stderr, "usage: decode dk3|dk4 1|2 block_bytes input > out.pcm\n");
        return 2;
    }
    unsigned tag = !strcmp(argv[1], "dk3") ? KOSDEC_DUCK_DK3 :
                   !strcmp(argv[1], "dk4") ? KOSDEC_DUCK_DK4 : 0;
    unsigned channels = !strcmp(argv[2], "1") ? 1 : !strcmp(argv[2], "2") ? 2 : 0;
    char *end;
    unsigned long bytes = strtoul(argv[3], &end, 10);
    if(*end || bytes > UINT16_MAX)
        return 2;
    size_t capacity = kosdec_duck_frames(tag, channels, bytes);
    if(!capacity)
        return 2;
    FILE *file = fopen(argv[4], "rb");
    if(!file)
        return 1;
    uint8_t *block = malloc(bytes);
    int16_t *pcm = malloc(capacity * channels * sizeof(*pcm));
    int result = 1;
    if(block && pcm) {
        size_t n, frames;
        while((n = fread(block, 1, bytes, file))) {
            if(n != bytes)
                goto done;
            int rc = tag == KOSDEC_DUCK_DK3 ?
                kosdec_dk3_decode(block, n, pcm, capacity, &frames) :
                kosdec_dk4_decode(block, n, channels, pcm, capacity, &frames);
            if(rc || fwrite(pcm, channels * sizeof(*pcm), frames, stdout) != frames)
                goto done;
        }
        result = ferror(file) || fflush(stdout);
    }
done:
    free(pcm);
    free(block);
    fclose(file);
    return result;
}
