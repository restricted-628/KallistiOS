#include <kosdec/sfd_mpeg.h>
#include "../src/idct.h"
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __DREAMCAST__
#include <kos.h>
KOS_INIT_FLAGS(INIT_DEFAULT);
#else
#include <time.h>
#endif

#define CHECK(test) do { \
    if(!(test)) { fprintf(stderr, "IDCT CHECK FAILED at line %d: %s\n", __LINE__, #test); exit(1); } \
} while(0)

enum { CURRENT, TWO_MATRIX, NORMALIZED, METHODS, DECK = 512 };

static void current(const float *coeff, float *residual) {
    CHECK(!kosdec_sfd_private_idct_batch_f32(coeff, residual, 1));
}

static const kosdec_sfd_private_idct_fn kernels[] = {
    current, kosdec_sfd_private_idct_dual_f32, kosdec_sfd_test_idct_normalized_f32
};
static const char *const names[] = {"default", "two-matrix", "normalized"};
static float deck[DECK][64];
static size_t deck_count, dense_count;
static size_t movie_residual_changes[METHODS];
static uint64_t frame_hashes[360];
static uint8_t reference_pixels[KOSDEC_SFD_MPEG_FRAME_BYTES];
static volatile float timed_result;

static uint64_t now_us(void) {
#ifdef __DREAMCAST__
    return timer_us_gettime64();
#else
    struct timespec stamp;
    CHECK(clock_gettime(CLOCK_MONOTONIC, &stamp) == 0);
    return (uint64_t)stamp.tv_sec * 1000000 + stamp.tv_nsec / 1000;
#endif
}

static void dense_vectors(void) {
    double basis[8][8];
    for(unsigned x = 0; x < 8; ++x)
        for(unsigned k = 0; k < 8; ++k)
            basis[x][k] = k ? 0.5 * cos((2 * x + 1) * k * acos(-1.0) / 16)
                : sqrt(0.125);

    size_t changes[METHODS] = {0}, nearest_misses[METHODS] = {0};
    unsigned max_delta[METHODS] = {0};
    uint32_t state = UINT32_C(0x60bced19);
    for(unsigned b = 0; b < 1024; ++b) {
        float coeff[64], residual[METHODS][64];
        for(unsigned i = 0; i < 64; ++i) {
            state = 1664525u * state + 1013904223u;
            coeff[i] = (float)((int)(state >> 20) - 2048);
        }
        for(unsigned method = 0; method < METHODS; ++method)
            kernels[method](coeff, residual[method]);
        for(unsigned y = 0; y < 8; ++y) {
            for(unsigned x = 0; x < 8; ++x) {
                double mathematical = 0.0;
                for(unsigned j = 0; j < 8; ++j)
                    for(unsigned i = 0; i < 8; ++i)
                        mathematical += coeff[8 * j + i] * basis[y][j] * basis[x][i];
                int nearest = (int)round(mathematical);
                unsigned pixel = 8 * y + x;
                for(unsigned method = 0; method < METHODS; ++method) {
                    int observed = (int)residual[method][pixel];
                    unsigned delta = (unsigned)abs(observed - nearest);
                    if(delta > 1 && max_delta[method] <= 1)
                        printf("IDCT FIDELITY method=%s block=%u residual=%u nearest=%d observed=%d\n",
                               names[method], b, pixel, nearest, observed);
                    nearest_misses[method] += delta != 0;
                    if(delta > max_delta[method])
                        max_delta[method] = delta;
                    if(residual[method][pixel] != residual[CURRENT][pixel]) {
                        if(!changes[method])
                            printf("IDCT VECTOR method=%s block=%u residual=%u default=%.0f method_value=%.0f\n",
                                   names[method], b, pixel, residual[CURRENT][pixel],
                                   residual[method][pixel]);
                        ++changes[method];
                    }
                }
            }
        }
    }
    CHECK(changes[TWO_MATRIX] && changes[NORMALIZED]);
    for(unsigned method = 0; method < METHODS; ++method)
        printf("IDCT DENSE method=%s changes=%zu nearest_misses=%zu max_delta=%u\n",
               names[method], changes[method], nearest_misses[method], max_delta[method]);
    CHECK(max_delta[CURRENT] <= 1 && max_delta[TWO_MATRIX] <= 1);
}

static int collect_coefficients(const float *coeff, const int16_t *residual, void *user) {
    (void)user;
    for(unsigned i = 1; i < 64; ++i) {
        if(coeff[i] == 0)
            continue;
        if(dense_count++ % 19 == 0 && deck_count < DECK)
            memcpy(deck[deck_count++], coeff, sizeof(deck[0]));
        for(unsigned method = TWO_MATRIX; method < METHODS; ++method) {
            float compared[64];
            kernels[method](coeff, compared);
            for(unsigned j = 0; j < 64; ++j)
                movie_residual_changes[method] += compared[j] != residual[j];
        }
        break;
    }
    return 0;
}

struct comparison {
    FILE *reference;
    uint64_t hash, abs_error;
    unsigned method, max_error, changed_frames;
};

static int compare_frame(const uint8_t *pixels, size_t index, void *context) {
    struct comparison *c = context;
    uint64_t hash = UINT64_C(14695981039346656037);
    bool use_reference = c->reference != NULL;
    if(use_reference)
        CHECK(fread(reference_pixels, 1, sizeof(reference_pixels), c->reference) ==
              sizeof(reference_pixels));
    for(size_t i = 0; i < sizeof(reference_pixels); ++i) {
        hash = (hash ^ pixels[i]) * UINT64_C(1099511628211);
        if(use_reference) {
            unsigned error = (unsigned)abs((int)pixels[i] - reference_pixels[i]);
            c->abs_error += error;
            if(error > c->max_error)
                c->max_error = error;
        }
    }
    c->hash = (c->hash ^ hash) * UINT64_C(1099511628211);
    if(c->method == CURRENT)
        frame_hashes[index] = hash;
    else
        c->changed_frames += frame_hashes[index] != hash;
    return 0;
}

static void benchmark(unsigned method) {
    float value = 0;
    float residual[64];
    const unsigned passes = 32;
    kosdec_sfd_test_idct_override(method == CURRENT ? NULL : kernels[method]);
    uint64_t start = now_us();
    for(unsigned pass = 0; pass < passes; ++pass) {
        for(size_t i = 0; i < deck_count; ++i) {
            CHECK(!kosdec_sfd_private_idct_block_f32(deck[i], residual, KOSDEC_SFD_IDCT_DENSE));
            value += residual[pass & 63];
        }
    }
    timed_result = value;
    uint64_t elapsed = now_us() - start;
    printf("IDCT COST method=%s blocks=%zu elapsed_us=%llu\n",
           names[method], deck_count * passes, (unsigned long long)elapsed);
}

int main(int argc, char **argv) {
#ifdef __DREAMCAST__
    (void)argc;
    (void)argv;
    const char *path = "/cd/disc/oracle.m1v";
    const size_t frames = 6;
    FILE *reference = NULL;
#else
    CHECK(argc == 4);
    const char *path = argv[1];
    size_t frames = strtoul(argv[2], NULL, 10);
    CHECK(frames && frames <= 360);
    FILE *reference = fopen(argv[3], "rb");
    CHECK(reference);
#endif
    FILE *file = fopen(path, "rb");
    CHECK(file && !fseek(file, 0, SEEK_END));
    long bytes = ftell(file);
    CHECK(bytes > 0 && bytes <= 4 * 1024 * 1024 && !fseek(file, 0, SEEK_SET));
    uint8_t *video = malloc((size_t)bytes);
    CHECK(video && fread(video, 1, (size_t)bytes, file) == (size_t)bytes);
    CHECK(!fclose(file));

    dense_vectors();
    struct kosdec_sfd_mpeg_stats stats;
    CHECK(kosdec_sfd_mpeg_decode_movie(video, bytes, frames,
          collect_coefficients, NULL, NULL, &stats) == KOSDEC_SFD_MPEG_OK);
    CHECK(deck_count);
    for(unsigned method = 0; method < METHODS; ++method) {
        struct comparison cmp = { .reference = reference, .method = method };
        if(reference)
            CHECK(!fseek(reference, 0, SEEK_SET));
        kosdec_sfd_test_idct_override(method == CURRENT ? NULL : kernels[method]);
        CHECK(kosdec_sfd_mpeg_decode_movie(video, bytes, frames,
              NULL, compare_frame, &cmp, &stats) == KOSDEC_SFD_MPEG_OK);
        printf("IDCT MOVIE method=%s frames=%zu dense=%zu residual_changes=%zu frame_hash=%016llx changed_frames=%u",
               names[method], stats.frames, stats.general_blocks,
               movie_residual_changes[method],
               (unsigned long long)cmp.hash, cmp.changed_frames);
        if(reference) {
            CHECK(fgetc(reference) == EOF && !ferror(reference));
            printf(" max_error=%u abs_error=%llu", cmp.max_error, (unsigned long long)cmp.abs_error);
        }
        putchar('\n');
        benchmark(method);
    }
    kosdec_sfd_test_idct_override(NULL);
    if(reference)
        CHECK(!fclose(reference));
    free(video);
    puts("SFD IDCT COMPARISON PASS");
    return 0;
}
