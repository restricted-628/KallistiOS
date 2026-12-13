/* Copyright (C) 2026 Joseph Black
 * Host DK4 encoder. Keep the least-error paths through the decoder's
 * predictor/index states, then trace back the winning channel nibbles.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../libDuck/src/quantizer.h"
enum { N = 1600, K = 8 };
typedef struct {
    channel_t c;
    long long cost;
    int prev, code;
} path;
static path trellis[N][K];
static int16_t pcm[2 * N];
static uint8_t data[N + 7];
static void encode(int ch) {
    int start = pcm[ch];
    data[4 * ch] = (uint8_t)start;
    data[4 * ch + 1] = (uint8_t)((uint16_t)start >> 8);
    int count = K;
    int first = abs(pcm[ch + 2] - start), base = 0;
    while(base < 88 && scale[base] * 3 / 2 < first)
        ++base;
    for(int j = 0; j < K; ++j) {
        int index = base + j - (base < 3 ? base : 3);
        if(index > 88)
            index = 88;
        trellis[0][j] = (path){{start, index}, 0, -1, 0};
    }
    for(int i = 1; i < N; i++) {
        int goal = pcm[i * 2 + ch], next = 0;
        path *t = trellis[i];
        for(int j = 0; j < count; ++j) {
            path a = trellis[i - 1][j];
            int d = goal - a.c.sample;
            int m = abs(d) * 4 / scale[a.c.index];
            if(m > 7)
                m = 7;
            int lo = m > 1 ? m - 1 : 0, hi = m < 6 ? m + 2 : 7;
            for(int k = lo; k <= hi + 1; k++) {
                path b = a;
                b.prev = j;
                b.code = k > hi ? (d >= 0 ? 8 : 0) : (k | (d < 0 ? 8 : 0));
                long long err = expand(&b.c, b.code) - goal;
                b.cost += err * err;
                if(next == K && t[next - 1].cost <= b.cost)
                    continue;
                /* Merge equivalent states before keeping the best K. */
                int pos = next;
                for(int u = 0; u < next; u++)
                    if(t[u].c.index == b.c.index && t[u].c.sample == b.c.sample) {
                        pos = u;
                        break;
                    }
                if(pos < next && t[pos].cost <= b.cost)
                    continue;
                if(pos == next && next < K)
                    next++;
                if(pos == K)
                    pos--;
                while(pos && t[pos - 1].cost > b.cost) {
                    t[pos] = t[pos - 1];
                    pos--;
                }
                t[pos] = b;
            }
        }
        count = next;
    }
    int j = 0;
    for(int i = N - 1; i > 0; i--) {
        path a = trellis[i][j];
        data[7 + i] |= a.code << (ch ? 0 : 4);
        j = a.prev;
    }
    data[4 * ch + 2] = trellis[0][j].c.index;
}

int main(int argc, char **argv) {
    if(argc != 3) {
        fprintf(stderr, "usage: dk4enc stereo.s16le output.dk4\n");
        return 1;
    }
    FILE *in = fopen(argv[1], "rb");
    if(!in) {
        perror(argv[1]);
        return 1;
    }
    uint8_t raw[4 * N];
    FILE *out = NULL;
    size_t blocks = 0, bytes;
    while((bytes = fread(raw, 1, sizeof(raw), in)) == sizeof(raw)) {
        if(!out) {
            out = fopen(argv[2], "wbx");
            if(!out) {
                perror(argv[2]);
                fclose(in);
                return 1;
            }
        }
        for(int i = 0; i < 2 * N; i++) {
            int sample = raw[2 * i] | (raw[2 * i + 1] << 8);
            pcm[i] = (int16_t)(sample >= 32768 ? sample - 65536 : sample);
        }
        memset(data, 0, sizeof(data));
        encode(0);
        encode(1);
        if(fwrite(data, 1, sizeof(data), out) != sizeof(data))
            break;
        ++blocks;
    }
    int failed = !blocks || bytes || ferror(in);
    if(fclose(in))
        failed = 1;
    if(out && fclose(out))
        failed = 1;
    if(failed) {
        fprintf(stderr, "DK4: expected whole 1600-frame stereo blocks and writable output\n");
        if(out)
            remove(argv[2]);
        return 1;
    }
    printf("%zu DK4 blocks\n", blocks);
    return 0;
}
