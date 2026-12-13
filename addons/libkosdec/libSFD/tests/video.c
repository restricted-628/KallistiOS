#include <kosdec/sfd.h>
#include <kosdec/sfd_video.h>
#include <kosdec/sfd_mpeg.h>
#include "../src/convert_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <sh4zam/shz_matrix.h>
#ifdef __DREAMCAST__
#include <kos.h>
KOS_INIT_FLAGS(INIT_DEFAULT);
#endif

static unsigned failures;
#define REQUIRE(x) do { if(!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while(0)
#ifndef MEDIA_COLOR_ONLY
#include "../src/idct.h"
static uint8_t *load(const char *dir, const char *name, size_t *size) {
    char path[1024];
    if(snprintf(path, sizeof(path), "%s/%s", dir, name) >= (int)sizeof(path)) return NULL;
    FILE *f = fopen(path, "rb");
    if(!f) return NULL;
    if(fseek(f, 0, SEEK_END)) { fclose(f); return NULL; }
    long n = ftell(f);
    if(n <= 0 || n > KOSDEC_SFD_MAX_BYTES || fseek(f, 0, SEEK_SET)) { fclose(f); return NULL; }
    uint8_t *p = malloc((size_t)n);
    if(!p || fread(p, 1, (size_t)n, f) != (size_t)n) { free(p); fclose(f); return NULL; }
    fclose(f); *size = (size_t)n; return p;
}
#endif
static unsigned component(double x) {
    x = floor(x + 0.5);
    return x < 0 ? 0 : x > 255 ? 255 : (unsigned)x;
}
static uint16_t color_oracle(unsigned y, unsigned u, unsigned v) {
    double l = 298.0 / 256 * ((int)y - 16);
    double cb = (int)u - 128, cr = (int)v - 128;
    unsigned r = component(l + 409.0 / 256 * cr);
    unsigned g = component(l - 100.0 / 256 * cb - 208.0 / 256 * cr);
    unsigned b = component(l + 516.0 / 256 * cb);
    return (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
}
static void check_wide_conversion(void) {
    enum { width = 640, height = 480, stride = width + 3, size = width * height };
    uint8_t *yuv = malloc(size * 3 / 2);
    uint16_t *rgb = malloc(stride * height * sizeof(*rgb));
    if(!yuv || !rgb) { ++failures; free(yuv); free(rgb); return; }
    uint8_t curve[256];
    for(unsigned i = 0; i < 256; ++i) curve[i] = (uint8_t)(255 - i);
    for(unsigned i = 0; i < size * 3 / 2; ++i) yuv[i] = (uint8_t)(i * 37 + i / 17);
    const struct kosdec_sfd_mpeg_frame frame = {
        .y = yuv, .cb = yuv + size, .cr = yuv + size + size / 4,
        .profile = KOSDEC_SFD_PICTURE_640X480
    };
    memset(rgb, 0xa5, stride * height * sizeof(*rgb));
    sfd_rgb565_frame(&frame, rgb, stride, curve);
    for(unsigned y = 0; y < height; ++y) {
        for(unsigned x = 0; x < width; ++x) {
            unsigned c = (y / 2) * (width / 2) + x / 2;
            REQUIRE(rgb[y * stride + x] ==
                color_oracle(curve[frame.y[y * width + x]], frame.cb[c], frame.cr[c]));
        }
        for(unsigned x = width; x < stride; ++x)
            REQUIRE(rgb[y * stride + x] == 0xa5a5);
    }
    free(yuv);
    free(rgb);
}
static void check_conversion(void) {
    check_wide_conversion();
    uint8_t *yuv = malloc(KOSDEC_SFD_MPEG_FRAME_BYTES);
    uint16_t *rgb = malloc(320 * 240 * sizeof(*rgb));
    if(!yuv || !rgb) { ++failures; free(yuv); free(rgb); return; }
    for(unsigned i = 0; i < KOSDEC_SFD_MPEG_FRAME_BYTES; ++i) yuv[i] = (uint8_t)(i * 73 + i / 127);
    shz_mat4x4_t seed, after;
    for(unsigned i = 0; i < 16; ++i) seed.elem[i] = (float)i * 0.125f;
    seed.elem[2] = -0.0f;
    shz_xmtrx_load_4x4(&seed);
    kosdec_sfd_rgb565(yuv, rgb);
    shz_xmtrx_store_4x4(&after);
    REQUIRE(!memcmp(&seed, &after, sizeof(seed)));
    for(unsigned y = 0; y < 240; ++y) for(unsigned x = 0; x < 320; ++x) {
        unsigned c = (y / 2) * 160 + x / 2;
        REQUIRE(rgb[y * 320 + x] == color_oracle(yuv[y * 320 + x], yuv[76800 + c], yuv[96000 + c]));
    }
    memset(yuv, 128, KOSDEC_SFD_MPEG_FRAME_BYTES);
    memset(yuv, 16, 76800); kosdec_sfd_rgb565(yuv, rgb);
    REQUIRE(rgb[0] == 0 && rgb[76799] == 0);
    memset(yuv, 235, 76800); kosdec_sfd_rgb565(yuv, rgb);
    REQUIRE(rgb[0] == 65535 && rgb[76799] == 65535);
    /* HUD must stay in its declared rows, including unavailable/large values. */
    for(unsigned pass = 0; pass < 2; ++pass) {
        for(unsigned i = 0; i < 76800; ++i) rgb[i] = 0x1234;
        kosdec_sfd_overlay(rgb, pass ? 360 : 0, pass ? 299 : 0, pass ? 10023 : 0);
        REQUIRE(rgb[0] == 0);
        for(unsigned i = 18 * 320; i < 76800; ++i) REQUIRE(rgb[i] == 0x1234);
    }
    free(yuv); free(rgb);
}
/* Integer arithmetic is solely an independent color test oracle, never a
   runtime conversion alternative. Explicit negative floor avoids signed shift. */
static unsigned oracle_channel(int x) {
    x += 128;
    x = x >= 0 ? x / 256 : -((-x + 255) / 256);
    return x < 0 ? 0 : x > 255 ? 255 : (unsigned)x;
}
static void exhaustive_color(void) {
    uint8_t *yuv = malloc(KOSDEC_SFD_MPEG_FRAME_BYTES);
    uint16_t *rgb = malloc(320 * 240 * sizeof(*rgb));
    if(!yuv || !rgb) { ++failures; free(yuv); free(rgb); return; }
    unsigned mismatches = 0, first = 0, got = 0, expected = 0;
    const unsigned total = 1u << 24;
    for(unsigned base = 0; base < total; base += 19200) {
        for(unsigned c = 0; c < 19200; ++c) {
            unsigned n = base + c;
            unsigned pixel = (c / 160) * 640 + (c % 160) * 2;
            yuv[pixel] = yuv[pixel + 1] = yuv[pixel + 320] = yuv[pixel + 321] = (uint8_t)n;
            yuv[76800 + c] = (uint8_t)(n >> 8);
            yuv[96000 + c] = (uint8_t)(n >> 16);
        }
        kosdec_sfd_rgb565(yuv, rgb);
        for(unsigned c = 0; c < 19200 && base + c < total; ++c) {
            unsigned n = base + c;
            int y = (int)(n & 255) - 16, u = (int)((n >> 8) & 255) - 128, v = (int)(n >> 16) - 128;
            unsigned r = oracle_channel(298 * y + 409 * v);
            unsigned g = oracle_channel(298 * y - 100 * u - 208 * v);
            unsigned b = oracle_channel(298 * y + 516 * u);
            unsigned want = (r >> 3) << 11 | (g >> 2) << 5 | (b >> 3);
            unsigned pixel = (c / 160) * 640 + (c % 160) * 2;
            if(rgb[pixel] != want) {
                if(!mismatches) { first = n; got = rgb[pixel]; expected = want; }
                ++mismatches;
            }
        }
    }
    printf("KOSDEC_SFD_COLOR tuples=%u mismatches=%u first=%06x got=%04x expected=%04x\n",
           total, mismatches, first, got, expected);
    REQUIRE(!mismatches);
    free(yuv); free(rgb);
}
#ifdef MEDIA_COLOR_ONLY
int main(void) {
#ifdef __DREAMCAST__
    dbgio_dev_select("scif");
#endif
    check_conversion();
    exhaustive_color();
    printf("KOSDEC_SFD_COLOR_COMPLETE failures=%u result=%s\n", failures, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
#else
static void numeric_tests(void) {
    REQUIRE(kosdec_sfd_mpeg_test_predict(false, true, false, 1, 1) == 47);
    REQUIRE(kosdec_sfd_mpeg_test_predict(true, true, false, 1, 1) == 8);
    REQUIRE(kosdec_sfd_mpeg_test_predict(true, true, true, 1, 1) == 20);
    REQUIRE(kosdec_sfd_mpeg_test_predict(true, true, false, 1, 0) == 32);
    REQUIRE(kosdec_sfd_mpeg_test_predict(true, true, false, 0, 1) == 57);
    REQUIRE(kosdec_sfd_mpeg_test_predict(true, false, false, 1, 1) == 47);
    REQUIRE(kosdec_sfd_mpeg_test_predict(false, true, false, -1, -1) == 4);
    unsigned cases = 0;
    for(int level = -256; level <= 255; ++level)
        for(unsigned q = 0; q <= 31; ++q)
            for(unsigned w = 0; w <= 255; ++w)
                for(int intra = 0; intra < 2; ++intra) {
                    /* Reference: original binary32 inverse quantization. */
                    float value = level * 2.0f;
                    if(!intra) value += value < 0 ? -1.0f : 1.0f;
                    value = floorf(value * q * w * 0.0625f);
                    if(value == 2.0f * floorf(value * 0.5f))
                        value -= value > 0 ? 1.0f : -1.0f;
                    if(value < -2048) value = -2048;
                    if(value > 2047) value = 2047;
                    REQUIRE(kosdec_sfd_mpeg_test_dequant((float)level, q, w, intra) == value);
                    ++cases;
                }
    for(int p = -256; p <= 255; ++p) for(int d = -255; d <= 255; ++d) {
        int want = (p + d) * 8;
        float out = 12345.0f;
        int result = kosdec_sfd_mpeg_test_dc((float)p, d, &out);
        if(want < -2048 || want > 2047) REQUIRE(result == -1 && out == 12345.0f);
        else REQUIRE(result == 0 && out == (float)want);
    }
    for(unsigned a = 0; a < 256; ++a) for(unsigned b = 0; b < 256; ++b) {
        unsigned inner = (a + b + 1) / 2;
        float pred = kosdec_sfd_mpeg_test_average2((float)a, (float)b);
        REQUIRE(pred == (float)inner);
        for(unsigned d = 0; d < 256; ++d)
            REQUIRE(kosdec_sfd_mpeg_test_average2((float)d, pred) == (float)((d + inner + 1) / 2));
    }
    for(unsigned sum = 0; sum <= 1020; ++sum) {
        unsigned rest = sum, v[4];
        for(unsigned i = 0; i < 4; ++i) { v[i] = rest > 255 ? 255 : rest; rest -= v[i]; }
        float pred = kosdec_sfd_mpeg_test_average4((float)v[0], (float)v[1], (float)v[2], (float)v[3]);
        REQUIRE(pred == (float)((sum + 2) / 4));
        for(unsigned d = 0; d < 256; ++d)
            REQUIRE(kosdec_sfd_mpeg_test_average2((float)d, pred) == (float)((d + (sum + 2) / 4 + 1) / 2));
    }
    printf("KOSDEC_SFD_NUMERIC dequant_cases=%u DC=261632 pair=65536 nested=16777216 four_sum=1021 failures=%u\n", cases, failures);
}
struct frames { FILE *reference; const char *dir; size_t count; double sum; unsigned max; uint64_t hash; };
static void check_classified_idct(void) {
    float coefficients[64] = {0}, dense[64], actual[64];
    int16_t packed[64];
    shz_mat4x4_t seed, after;
    for(unsigned i = 0; i < 16; ++i)
        seed.elem[i] = i == 5 ? -0.0f : (float)i * 0.5f;
    for(int value = -2048; value <= 2047; ++value) {
        coefficients[0] = (float)value;
        REQUIRE(kosdec_sfd_private_idct_batch_f32(coefficients, dense, 1) == 0);
        REQUIRE(kosdec_sfd_private_idct_batch(coefficients, packed, 1) == 0);
        for(unsigned i = 0; i < 64; ++i)
            REQUIRE(packed[i] == dense[i]);
        shz_xmtrx_load_4x4(&seed);
        REQUIRE(kosdec_sfd_private_idct_block_f32(coefficients, actual, KOSDEC_SFD_IDCT_DC) == 0);
        shz_xmtrx_store_4x4(&after);
        REQUIRE(!memcmp(dense, actual, sizeof(actual)) && !memcmp(&after, &seed, sizeof(seed)));
        kosdec_sfd_private_idct_dual_f32(coefficients, actual);
        shz_xmtrx_store_4x4(&after);
        REQUIRE(!memcmp(dense, actual, sizeof(actual)) && !memcmp(&after, &seed, sizeof(seed)));
    }
    for(unsigned i = 0; i < 64; ++i)
        coefficients[i] = i & 1 ? -0.0f : 0.0f;
    REQUIRE(kosdec_sfd_private_idct_batch_f32(coefficients, dense, 1) == 0);
    REQUIRE(kosdec_sfd_private_idct_block_f32(coefficients, actual, KOSDEC_SFD_IDCT_ZERO) == 0);
    REQUIRE(!memcmp(dense, actual, sizeof(actual)));
    REQUIRE(kosdec_sfd_private_idct_block_f32(coefficients, actual,
                                             (enum kosdec_sfd_idct_class)3) < 0);
    REQUIRE(!memcmp(dense, actual, sizeof(actual)));

    for(unsigned i = 0; i < 64; ++i)
        coefficients[i] = (float)((int)((i * 37) % 257) - 128);
    REQUIRE(kosdec_sfd_private_idct_batch_f32(coefficients, dense, 1) == 0);
    kosdec_sfd_private_idct_dual_f32(coefficients, actual);
    shz_xmtrx_store_4x4(&after);
    REQUIRE(!memcmp(&after, &seed, sizeof(seed)));
    for(unsigned i = 0; i < 64; ++i)
        REQUIRE(fabsf(dense[i] - actual[i]) <= 1.0f);

    /* Compare the decoder's signed residuals against the original float
       output before pixel saturation could conceal a rounding difference. */
    uint32_t seed32 = 1;
    for(unsigned block = 0; block < 1024; ++block) {
        for(unsigned i = 0; i < 64; ++i) {
            seed32 = seed32 * UINT32_C(1664525) + UINT32_C(1013904223);
            coefficients[i] = (float)((int)(seed32 >> 20) - 2048);
        }
        REQUIRE(kosdec_sfd_private_idct_batch_f32(coefficients, dense, 1) == 0);
        REQUIRE(kosdec_sfd_private_idct_batch(coefficients, packed, 1) == 0);
        for(unsigned i = 0; i < 64; ++i)
            REQUIRE(packed[i] == dense[i]);
    }
    shz_xmtrx_store_4x4(&after);
    REQUIRE(!memcmp(&after, &seed, sizeof(seed)));
}
static int stop_frame(const uint8_t *p, size_t i, void *u) {
    (void)p; (void)i; (void)u; return 1;
}
static int save_rgb(const char *dir, const char *name, size_t index, const uint8_t *yuv) {
    char path[1024];
    if(snprintf(path, sizeof(path), "%s/%s-%03lu.rgb565", dir, name, (unsigned long)index) >= (int)sizeof(path)) return 1;
    uint16_t rgb[320 * 240];
    kosdec_sfd_rgb565(yuv, rgb);
    FILE *f = fopen(path, "wb");
    if(!f) return 1;
    int error = fwrite(rgb, sizeof(rgb), 1, f) != 1;
    return fclose(f) || error;
}
static int compare_frame(const uint8_t *pixels, size_t index, void *opaque) {
    struct frames *f = opaque;
    uint8_t reference[KOSDEC_SFD_MPEG_FRAME_BYTES];
    if(fread(reference, 1, sizeof(reference), f->reference) != sizeof(reference)) return 1;
    if(index != f->count++) return 1;
    unsigned max = 0;
    double sum = 0;
    for(size_t i = 0; i < sizeof(reference); ++i) {
        f->hash = (f->hash ^ pixels[i]) * UINT64_C(1099511628211);
        unsigned e = (unsigned)abs(pixels[i] - reference[i]);
        if(e > max) max = e;
        sum += e;
    }
    if(max > f->max) f->max = max;
    f->sum += sum;
    if(index == 0 || index == 179 || index == 359) {
        REQUIRE(!save_rgb(f->dir, "decoded", index, pixels));
        REQUIRE(!save_rgb(f->dir, "reference", index, reference));
    }
    printf("KOSDEC_SFD_FRAME index=%lu max=%u mae=%.9f\n", (unsigned long)index, max, sum / sizeof(reference));
    return 0;
}

struct stream_fixture {
    struct kosdec_sfd_mpeg_stream *stream;
    size_t pos, stride;
    int sealed;
};

static enum kosdec_sfd_mpeg_stream_result stream_frame(struct stream_fixture *f,
    const uint8_t *video, size_t bytes, struct kosdec_sfd_mpeg_frame *frame) {
    for(;;) {
        enum kosdec_sfd_mpeg_stream_result result =
            kosdec_sfd_mpeg_stream_pull(f->stream, frame);
        if(result != KOSDEC_SFD_MPEG_STREAM_NEED_INPUT)
            return result;
        if(f->pos == bytes) {
            if(f->sealed)
                return KOSDEC_SFD_MPEG_STREAM_INVALID;
            f->sealed = 1;
            result = kosdec_sfd_mpeg_stream_finish(f->stream);
            if(result != KOSDEC_SFD_MPEG_STREAM_OK)
                return result;
        } else {
            size_t offered = bytes - f->pos;
            if(offered > f->stride)
                offered = f->stride;
            size_t consumed;
            result = kosdec_sfd_mpeg_stream_write(f->stream,
                video + f->pos, offered, &consumed);
            if((result != KOSDEC_SFD_MPEG_STREAM_OK &&
                result != KOSDEC_SFD_MPEG_STREAM_FULL) || !consumed)
                return result;
            f->pos += consumed;
        }
    }
}

static uint64_t hash_planes(uint64_t hash, const struct kosdec_sfd_mpeg_frame *frame) {
    const uint8_t *planes[] = { frame->y, frame->cb, frame->cr };
    const size_t sizes[] = { 320 * 240, 160 * 120, 160 * 120 };
    for(unsigned p = 0; p < 3; ++p)
        for(size_t i = 0; i < sizes[p]; ++i)
            hash = (hash ^ planes[p][i]) * UINT64_C(1099511628211);
    return hash;
}

static void check_picture_streams(const uint8_t *video, size_t bytes, uint64_t expected) {
    size_t needed = kosdec_sfd_mpeg_stream_workspace_size();
    size_t align = kosdec_sfd_mpeg_stream_workspace_alignment();
    size_t rounded = (needed + align - 1) / align * align;
    size_t coded_bytes = 65536;
    void *ws[2] = { aligned_alloc(align, rounded), aligned_alloc(align, rounded) };
    uint8_t *coded[2] = { malloc(coded_bytes), malloc(coded_bytes) };
    if(!ws[0] || !ws[1] || !coded[0] || !coded[1]) {
        REQUIRE(0);
        goto cleanup;
    }
    struct stream_fixture f[2] = { {.stride = 37}, {.stride = 4093} };
    for(unsigned i = 0; i < 2; ++i)
        f[i].stream = kosdec_sfd_mpeg_stream_init(ws[i], needed, coded[i], coded_bytes);
    REQUIRE(f[0].stream && f[1].stream);
    if(!f[0].stream || !f[1].stream)
        goto cleanup;
    uint64_t hash[2] = {0};
    for(size_t i = 0; i < 360; ++i) {
        struct kosdec_sfd_mpeg_frame frame[2], blocked;
        enum kosdec_sfd_mpeg_stream_result a = stream_frame(f, video, bytes, frame);
        REQUIRE(a == KOSDEC_SFD_MPEG_STREAM_FRAME);
        if(a != KOSDEC_SFD_MPEG_STREAM_FRAME) {
            fprintf(stderr, "picture stream A index=%zu bytes=%zu result=%d\n", i, f[0].pos, a);
            goto cleanup;
        }
        REQUIRE(kosdec_sfd_mpeg_stream_pull(f[0].stream, &blocked) == KOSDEC_SFD_MPEG_STREAM_BUSY);
        uint64_t held = hash_planes(hash[0], frame);
        if(f[0].pos < bytes) {
            size_t used;
            enum kosdec_sfd_mpeg_stream_result written =
                kosdec_sfd_mpeg_stream_write(f[0].stream, video + f[0].pos, 1, &used);
            REQUIRE(written == KOSDEC_SFD_MPEG_STREAM_OK ||
                    written == KOSDEC_SFD_MPEG_STREAM_FULL);
            f[0].pos += used;
        }
        enum kosdec_sfd_mpeg_stream_result b = stream_frame(f + 1, video, bytes, frame + 1);
        REQUIRE(b == KOSDEC_SFD_MPEG_STREAM_FRAME);
        if(b != KOSDEC_SFD_MPEG_STREAM_FRAME) {
            fprintf(stderr, "picture stream B index=%zu bytes=%zu result=%d\n", i, f[1].pos, b);
            goto cleanup;
        }
        REQUIRE(hash_planes(hash[0], frame) == held);
        REQUIRE(frame[0].index == i && frame[1].index == i);
        for(unsigned p = 0; p < 2; ++p) {
            hash[p] = hash_planes(hash[p], &frame[p]);
            REQUIRE(kosdec_sfd_mpeg_stream_release(f[p].stream) == KOSDEC_SFD_MPEG_STREAM_OK);
        }
    }
    for(unsigned p = 0; p < 2; ++p) {
        struct kosdec_sfd_mpeg_frame frame;
        REQUIRE(stream_frame(&f[p], video, bytes, &frame) == KOSDEC_SFD_MPEG_STREAM_DONE);
        REQUIRE(hash[p] == expected);
    }
    struct kosdec_sfd_mpeg_stream *reset =
        kosdec_sfd_mpeg_stream_init(ws[0], needed, coded[0], 140);
    REQUIRE(reset);
    if(reset) {
        size_t used;
        struct kosdec_sfd_mpeg_frame frame;
        REQUIRE(kosdec_sfd_mpeg_stream_write(reset, video, bytes, &used) ==
                KOSDEC_SFD_MPEG_STREAM_FULL && used == 140);
        REQUIRE(kosdec_sfd_mpeg_stream_pull(reset, &frame) == KOSDEC_SFD_MPEG_STREAM_LIMIT);
        reset = kosdec_sfd_mpeg_stream_init(ws[0], needed, coded[0], coded_bytes);
        REQUIRE(kosdec_sfd_mpeg_stream_write(reset, video, 12, &used) ==
                KOSDEC_SFD_MPEG_STREAM_OK && used == 12);
        REQUIRE(kosdec_sfd_mpeg_stream_finish(reset) == KOSDEC_SFD_MPEG_STREAM_TRUNCATED);
        REQUIRE(kosdec_sfd_mpeg_stream_pull(reset, &frame) == KOSDEC_SFD_MPEG_STREAM_TRUNCATED);

        uint8_t bad_header[12];
        memcpy(bad_header, video, sizeof(bad_header));
        bad_header[4] ^= 1;
        reset = kosdec_sfd_mpeg_stream_init(ws[0], needed, coded[0], coded_bytes);
        REQUIRE(kosdec_sfd_mpeg_stream_write(reset, bad_header, sizeof(bad_header), &used) ==
                KOSDEC_SFD_MPEG_STREAM_INVALID);
        REQUIRE(kosdec_sfd_mpeg_stream_write(reset, video, bytes, &used) ==
                KOSDEC_SFD_MPEG_STREAM_INVALID && !used);
    }
    printf("KOSDEC_SFD_PICTURE_STREAM frames=360 hash=%016llx workspace=%zu interleaved=2 failures=%u\n",
           (unsigned long long)hash[0], needed, failures);
cleanup:
    for(unsigned i = 0; i < 2; ++i) {
        free(coded[i]);
        free(ws[i]);
    }
}

static int check_fast_picture_stream(const char *dir) {
    size_t bytes;
    uint8_t *video = load(dir, "halfpel.m1v", &bytes);
    if(!video)
        return 2;

    /* The synthetic stream has one GOP. Record coding type by display
       number from the raw picture headers, independent of decoder output. */
    unsigned type[64] = {0};
    size_t count = 0;
    for(size_t i = 0; i + 5 < bytes; ++i) {
        if(memcmp(video + i, "\0\0\1\0", 4))
            continue;
        unsigned index = (video[i + 4] << 2) | (video[i + 5] >> 6);
        if(index >= 64 || type[index]) {
            free(video);
            return 2;
        }
        type[index] = (video[i + 5] >> 3) & 7;
        ++count;
    }

    size_t size = kosdec_sfd_mpeg_stream_workspace_size();
    size_t align = kosdec_sfd_mpeg_stream_workspace_alignment();
    void *spaces[2] = {
        aligned_alloc(align, (size + align - 1) / align * align),
        aligned_alloc(align, (size + align - 1) / align * align)
    };
    uint8_t *coded[2] = {malloc(bytes), malloc(bytes)};
    size_t changed = 0, b_pictures = 0;
    if(!spaces[0] || !spaces[1] || !coded[0] || !coded[1]) {
        REQUIRE(0);
        goto cleanup;
    }
    struct stream_fixture f[2] = {
        {.stride = 37, .stream = kosdec_sfd_mpeg_stream_init(spaces[0], size, coded[0], bytes)},
        {.stride = 4093, .stream = kosdec_sfd_mpeg_stream_init(spaces[1], size, coded[1], bytes)}
    };
    struct kosdec_sfd_decode_controls controls = {.fast_halfpel = true};
    REQUIRE(kosdec_sfd_mpeg_stream_set_controls(f[1].stream, &controls));
    for(size_t i = 0; i < count; ++i) {
        struct kosdec_sfd_mpeg_frame frame[2];
        if(stream_frame(f, video, bytes, frame) != KOSDEC_SFD_MPEG_STREAM_FRAME ||
           stream_frame(f + 1, video, bytes, frame + 1) != KOSDEC_SFD_MPEG_STREAM_FRAME) {
            REQUIRE(0);
            goto cleanup;
        }
        REQUIRE(frame[0].index == i && frame[1].index == i && type[i]);
        bool different = hash_planes(0, frame) != hash_planes(0, frame + 1);
        b_pictures += type[i] == 3;
        changed += different;
        REQUIRE(!different || type[i] == 3);
        for(unsigned j = 0; j < 2; ++j)
            REQUIRE(kosdec_sfd_mpeg_stream_release(f[j].stream) == KOSDEC_SFD_MPEG_STREAM_OK);
    }
    for(unsigned j = 0; j < 2; ++j) {
        struct kosdec_sfd_mpeg_frame frame;
        REQUIRE(stream_frame(f + j, video, bytes, &frame) == KOSDEC_SFD_MPEG_STREAM_DONE);
    }
    REQUIRE(changed > 0 && changed <= b_pictures);
cleanup:
    for(unsigned j = 0; j < 2; ++j) {
        free(coded[j]);
        free(spaces[j]);
    }
    free(video);
    printf("SFD HALFPEL frames=%zu B=%zu changed=%zu failures=%u\n",
           count, b_pictures, changed, failures);
    return failures ? 1 : 0;
}

int main(int argc, char **argv) {
    if(argc == 2 && !strcmp(argv[1], "--numeric")) {
        numeric_tests();
        check_classified_idct();
        return failures ? 1 : 0;
    }
    if(argc == 3 && !strcmp(argv[1], "--halfpel"))
        return check_fast_picture_stream(argv[2]);
    if(argc != 2) { fprintf(stderr, "usage: sfd-test fixture-directory\n"); return 2; }
    check_conversion();
    exhaustive_color();
    numeric_tests();
    check_classified_idct();
    size_t n = 0, oracle_size = 0;
    uint8_t *input = load(argv[1], "movie.sfd", &n);
    uint8_t *oracle = load(argv[1], "oracle.m1v", &oracle_size);
    if(!input || !oracle) { free(input); free(oracle); return 2; }
    struct kosdec_sfd_info info;
    REQUIRE(kosdec_sfd_video_extract(input, n, NULL, 0, &info) == KOSDEC_SFD_OK);
    size_t bytes = info.video_bytes;
    uint8_t *video = malloc(bytes);
    if(!video) return 2;
    REQUIRE(kosdec_sfd_video_extract(input, n, video, bytes, &info) == KOSDEC_SFD_OK);
    REQUIRE(bytes == oracle_size && !memcmp(video, oracle, bytes));
    REQUIRE(info.video_packets > 0 && info.audio_packets > 0 && info.timestamps > 0);
    REQUIRE(kosdec_sfd_video_extract(NULL, n, NULL, 0, &info) == KOSDEC_SFD_INVALID);
    REQUIRE(kosdec_sfd_video_extract(input, KOSDEC_SFD_MAX_BYTES + 1u, NULL, 0, &info) == KOSDEC_SFD_LIMIT);
    REQUIRE(kosdec_sfd_video_extract(input, 11, NULL, 0, &info) == KOSDEC_SFD_TRUNCATED);
    REQUIRE(kosdec_sfd_video_extract(input, n - 1, NULL, 0, &info) == KOSDEC_SFD_TRUNCATED);
    REQUIRE(kosdec_sfd_video_extract(input, n, video, bytes - 1, &info) == KOSDEC_SFD_LIMIT);
    input[n - 1] = 0;
    REQUIRE(kosdec_sfd_video_extract(input, n, NULL, 0, &info) == KOSDEC_SFD_INVALID);
    input[n - 1] = 255;
    uint8_t *extra = malloc(n + 2048);
    if(!extra) return 2;
    memcpy(extra, input, n); memset(extra + n, 255, 2048);
    REQUIRE(kosdec_sfd_video_extract(extra, n + 2048, NULL, 0, &info) == KOSDEC_SFD_INVALID);
    free(extra);
    input[4] ^= 1;
    REQUIRE(kosdec_sfd_video_extract(input, n, NULL, 0, &info) == KOSDEC_SFD_UNSUPPORTED);
    input[4] ^= 1;
    /* Truncation within an actual packet, not just missing final padding. */
    REQUIRE(kosdec_sfd_video_extract(input, 30, NULL, 0, &info) == KOSDEC_SFD_TRUNCATED);
    struct kosdec_sfd_mpeg_stats stats;
    REQUIRE(kosdec_sfd_mpeg_decode(video, bytes, 360, NULL, NULL, NULL, &stats) == KOSDEC_SFD_MPEG_LIMIT);
    /* A valid sequence, picture header and end marker cannot excuse a
       partial first slice. Neither resident nor incremental may loan it. */
    size_t slice = 12;
    while(slice + 5 <= bytes && memcmp(video + slice, "\0\0\1\1", 4))
        ++slice;
    if(slice + 5 > bytes) return 2;
    size_t damaged_bytes = slice + 9;
    uint8_t *damaged = malloc(damaged_bytes);
    if(!damaged) return 2;
    memcpy(damaged, video, slice + 5);
    memcpy(damaged + slice + 5, "\0\0\1\xb7", 4);
    REQUIRE(kosdec_sfd_mpeg_decode_movie(damaged, damaged_bytes, 1,
            NULL, NULL, NULL, &stats) == KOSDEC_SFD_MPEG_TRUNCATED);
    REQUIRE(stats.frames == 0);
    size_t damaged_work = kosdec_sfd_mpeg_stream_workspace_size();
    void *damaged_workspace = malloc(damaged_work);
    uint8_t *damaged_coded = malloc(damaged_bytes + 140);
    if(!damaged_workspace || !damaged_coded) return 2;
    struct kosdec_sfd_mpeg_stream *partial = kosdec_sfd_mpeg_stream_init(
        damaged_workspace, damaged_work, damaged_coded, damaged_bytes + 140);
    size_t written = 0;
    struct kosdec_sfd_mpeg_frame no_frame;
    if(!partial) return 2;
    REQUIRE(kosdec_sfd_mpeg_stream_write(partial, damaged, damaged_bytes, &written) ==
            KOSDEC_SFD_MPEG_STREAM_OK && written == damaged_bytes);
    REQUIRE(kosdec_sfd_mpeg_stream_finish(partial) == KOSDEC_SFD_MPEG_STREAM_OK);
    REQUIRE(kosdec_sfd_mpeg_stream_pull(partial, &no_frame) ==
            KOSDEC_SFD_MPEG_STREAM_TRUNCATED);
    free(damaged_coded);
    free(damaged_workspace);
    free(damaged);
    char path[1024];
    if(snprintf(path, sizeof(path), "%s/reference.yuv", argv[1]) >= (int)sizeof(path)) return 2;
    struct frames frames = {0};
    frames.dir = argv[1];
    frames.reference = fopen(path, "rb");
    if(!frames.reference) return 2;
    enum kosdec_sfd_mpeg_status status = kosdec_sfd_mpeg_decode_movie(video, bytes, 360, NULL, compare_frame, &frames, &stats);
    REQUIRE(status == KOSDEC_SFD_MPEG_OK && stats.frames == 360 && frames.count == 360);
    REQUIRE(fgetc(frames.reference) == EOF);
    fclose(frames.reference);
    size_t needed = kosdec_sfd_mpeg_movie_workspace_size(), alignment = kosdec_sfd_mpeg_movie_workspace_alignment();
    size_t allocated = (needed + alignment - 1) / alignment * alignment + 2 * alignment;
    uint8_t *backing = aligned_alloc(alignment, allocated);
    if(!backing) return 2;
    void *workspace = backing + alignment;
    memset(backing, 0xa5, allocated);
    REQUIRE(kosdec_sfd_mpeg_decode_movie_workspace(video, bytes, 360, workspace, needed - 1,
            NULL, NULL, NULL, &stats) == KOSDEC_SFD_MPEG_INVALID);
    REQUIRE(kosdec_sfd_mpeg_decode_movie_workspace(video, bytes, 360, (uint8_t *)workspace + 1, needed,
            NULL, NULL, NULL, &stats) == KOSDEC_SFD_MPEG_INVALID);
    for(size_t i = 0; i < allocated; ++i) REQUIRE(backing[i] == 0xa5);
    REQUIRE(kosdec_sfd_mpeg_decode_movie_workspace(video, bytes, 360, workspace, needed,
            NULL, stop_frame, NULL, &stats) == KOSDEC_SFD_MPEG_CALLBACK);
    REQUIRE(stats.frames == 0);
    struct frames reused = {.dir = argv[1]};
    reused.reference = fopen(path, "rb");
    if(!reused.reference) return 2;
    REQUIRE(kosdec_sfd_mpeg_decode_movie_workspace(video, bytes, 360, workspace, needed,
            NULL, compare_frame, &reused, &stats) == KOSDEC_SFD_MPEG_OK);
    REQUIRE(reused.count == 360 && reused.hash == frames.hash);
    REQUIRE(fgetc(reused.reference) == EOF);
    fclose(reused.reference);
    for(size_t i = 0; i < alignment; ++i) REQUIRE(backing[i] == 0xa5);
    for(size_t i = alignment + needed; i < allocated; ++i) REQUIRE(backing[i] == 0xa5);
    printf("KOSDEC_SFD_WORKSPACE size=%lu alignment=%lu parity_hash=%016llx reuse=PASS\n",
           (unsigned long)needed, (unsigned long)alignment, (unsigned long long)reused.hash);
    free(backing);
    check_picture_streams(video, bytes, frames.hash);
    printf("KOSDEC_SFD_COMPLETE video_bytes=%lu frames=%lu blocks=%lu work=%lu arena=%lu "
           "max_pixel=%u mae=%.9f failures=%u result=%s VIDEO_ONLY\n", (unsigned long)bytes,
           (unsigned long)stats.frames, (unsigned long)stats.blocks, (unsigned long)stats.work,
           (unsigned long)stats.allocated, frames.max, frames.sum / (360.0 * KOSDEC_SFD_MPEG_FRAME_BYTES),
           failures, failures ? "FAIL" : "PASS");
    free(video); free(input); free(oracle);
    return failures ? 1 : 0;
}
#endif
