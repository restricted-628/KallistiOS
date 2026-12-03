#include "vq_encode.h"
#include "vq_metric.h"

#include <assert.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static unsigned word(const uint8_t *p) {
    return p[0] | (unsigned)p[1] << 8;
}

/* Word offsets of first texel at each 16-bit level in a 8x8 chain. */
static const size_t offsets[] = {6, 8, 16, 48};

static void fill(uint8_t *p, size_t n, const uint8_t color[4]) {
    for (size_t i = 0; i < n; ++i)
        memcpy(p + 4 * i, color, 4);
}

static void supplied_mips(void) {
    uint8_t red[8*8*4], green[4*4*4], blue[2*2*4], white[4]={255,255,255,255};
    fill(red, 64, (uint8_t[]){255,0,0,255});
    fill(green, 16, (uint8_t[]){0,255,0,255});
    fill(blue, 4, (uint8_t[]){0,0,255,255});
    vq_image_t input[] = {{.rgba=red,.bytes=sizeof(red),.width=8,.height=8},
                          {.rgba=green,.bytes=sizeof(green),.width=4,.height=4},
                          {.rgba=blue,.bytes=sizeof(blue),.width=2,.height=2},
                          {.rgba=white,.bytes=sizeof(white),.width=1,.height=1}};
    vq_encode_options_t opt;
    vq_encode_options_init(&opt);
    opt.format = VQ_RGB565; opt.mips = VQ_MIP_SUPPLIED;
    vq_texture_t v = {0};
    assert(vq_encode_texture(input, 4, &opt, &v) == 0);
    assert(v.bytes == 176 && v.levels == 4 && v.codebook_bytes == 0);
    assert(word(v.data + offsets[0]) == 0xffff);
    assert(word(v.data + offsets[1]) == 0x001f);
    assert(word(v.data + offsets[2]) == 0x07e0);
    assert(word(v.data + offsets[3]) == 0xf800);
    uint8_t *original = v.data;
    --input[2].bytes;
    assert(vq_encode_texture(input, 4, &opt, &v) == -EINVAL && v.data == original);
    vq_texture_free(&v);
    assert(!v.data && !v.bytes);
}

static void mip_filters(void) {
    uint8_t pix[8*8*4];
    vq_image_t input = {.rgba=pix,.bytes=sizeof(pix),.width=8,.height=8};
    vq_encode_options_t opt;
    vq_encode_options_init(&opt);
    opt.format = VQ_RGB565;
    for (int m = VQ_MIP_BOX2; m <= VQ_MIP_FOURIER; ++m) {
        opt.mips = (vq_mips_t)m;
        fill(pix, 64, (uint8_t[]){255,0,0,255});
        vq_texture_t v = {0};
        assert(vq_encode_texture(&input, 1, &opt, &v) == 0);
        for (unsigned lev = 0; lev < 4; ++lev)
            for (unsigned i = 0; i < (1u << (2 * lev)); ++i)
                assert(word(v.data + offsets[lev] + i * 2) == 0xf800);
        vq_texture_free(&v);
    }
    /* A 2x2 cell with opaque red and three transparent green texels.
     * Red survives, coverage is 1/4; no green enters the mip. */
    fill(pix, 64, (uint8_t[]){0,255,0,0});
    memcpy(pix, (uint8_t[]){255,0,0,255}, 4);
    opt.format = VQ_ARGB4444; opt.mips = VQ_MIP_BOX2;
    vq_texture_t v = {0};
    assert(vq_encode_texture(&input, 1, &opt, &v) == 0);
    assert(word(v.data + offsets[2]) == 0x4f00);
    vq_texture_free(&v);

    /* Alternating columns are entirely above the half-resolution cutoff. */
    for (unsigned y = 0; y < 8; ++y)
        for (unsigned x = 0; x < 8; ++x)
            fill(pix + 4 * (y*8+x), 1, (uint8_t[]){x&1 ? 255 : 0,0,0,255});
    opt.mips = VQ_MIP_FOURIER;
    assert(vq_encode_texture(&input, 1, &opt, &v) == 0);
    for (unsigned i = 0; i < 16; ++i)
        assert(word(v.data + offsets[2] + 2 * i) == 0xf800);
    vq_texture_free(&v);
}

static void grouped_yuv(void) {
    uint8_t pix[256], groups[64];
    for (unsigned y = 0; y < 8; ++y)
        for (unsigned x = 0; x < 8; ++x) {
            unsigned i = y * 8 + x;
            fill(pix + i*4, 1, x < 4 ? (uint8_t[]){255,0,0,0} : (uint8_t[]){0,0,255,0});
            groups[i] = x < 4 ? 3 : 8;
        }
    vq_image_t img = {.rgba=pix,.bytes=sizeof(pix),.width=8,.height=8,
        .groups=groups,.group_bytes=sizeof(groups)};
    vq_encode_options_t opt;
    vq_encode_options_init(&opt);
    opt.format = VQ_YUV422; opt.groups = VQ_GROUP_MAJORITY;
    opt.mips = VQ_MIP_BOX2; opt.entries = 8; opt.compact = true;
    vq_texture_t v = {0};
    assert(vq_encode_texture(&img, 1, &opt, &v) == 0);
    assert(v.codebook_bytes == 64 && v.index_base == 248 && v.bytes == 86);
    unsigned sum = 0;
    for (unsigned i = 0; i < 256; ++i) sum += v.group_counts[i];
    assert(sum == 7 && v.group_counts[3] && v.group_counts[8]);
    assert(v.data[64] == 255);
    for (size_t i = 65; i < v.bytes; ++i)
        assert(v.data[i] >= 248 && v.data[i] < 255);
    for (unsigned i = 56; i < 64; i += 2)
        assert(word(v.data + i) == 0x8010); /* Opaque half red/half blue in RGB565. */
    uint8_t vqf[98];
    assert(vq_vqf_write(&v, false, vqf, sizeof(vqf)) == 0);
    assert(vqf[2] == 74 && vqf[76] == 255 && !memcmp(vqf + 12, v.data, v.bytes));
    vq_texture_free(&v);
}

static void metrics_and_vqf(void) {
    uint8_t bgr[8*8*3], bgra[8*8*4];
    vq_image_t img = {.rgba=bgra,.bytes=sizeof(bgra),.width=8,.height=8};
    vq_encode_options_t opt;
    vq_encode_options_init(&opt);
    opt.format = VQ_ARGB1555; opt.input = VQ_BGRA8; opt.invert_alpha = true;
    fill(bgra, 64, (uint8_t[]){0,0,255,0});
    vq_texture_t v = {0};
    assert(vq_encode_texture(&img, 1, &opt, &v) == 0);
    assert(word(v.data) == 0xfc00);
    vq_texture_free(&v);

    img.rgba = bgr; img.bytes = sizeof(bgr);
    opt.input = VQ_BGR8; opt.invert_alpha = false; opt.format = VQ_RGB565;
    opt.entries = 8; opt.measure_rms = true;
    for (unsigned i = 0; i < 64; ++i) {
        bgr[3 * i + 0] = 0;
        bgr[3 * i + 1] = 0;
        bgr[3 * i + 2] = 253;
    }
    for (unsigned metric = VQ_METRIC_DEFAULT; metric <= VQ_METRIC_WEIGHTED_FREQUENCY; ++metric) {
        opt.metric = metric;
        assert(vq_encode_texture(&img, 1, &opt, &v) == 0);
        assert(fabs(v.rms - sqrt(4.0 / 3.0)) < 1e-9);
        size_t size = 0;
        unsigned count = 0;
        assert(vq_vqf_size(8, VQ_RGB565, false, 5, &size, &count) == 0);
        assert(size == 92 && count == 8);
        uint8_t file[93];
        memset(file, 0xa5, sizeof(file));
        assert(vq_vqf_write(&v, false, file, size - 1) == -ENOSPC && file[0] == 0xa5);
        assert(vq_vqf_write(&v, false, file, sizeof(file)) == 0 && file[92] == 0xa5);
        assert(!memcmp(file, (uint8_t[]){'P','V',7,4,0,0,0,0,0,0,0,0}, 12));
        for (unsigned j = 0; j < 16; ++j) {
            unsigned idx = file[76 + j];
            assert(idx >= 248 && word(file + 12 + (idx - 248) * 8) == 0xf800);
        }
        vq_texture_free(&v);
    }
    /* Independent 2x2 contrast witness: frequency weights discount detail
     * relative to an equal-energy DC error. */
    static const uint8_t a[12] = {128,0,0,128,0,0,128,0,0,128,0,0};
    static const uint8_t dc[12] = {160,0,0,160,0,0,160,0,0,160,0,0};
    static const uint8_t hf[12] = {160,0,0,96,0,0,96,0,0,160,0,0};
    assert(vq_metric_error(a,dc,3,3,VQ_METRIC_DEFAULT) == 4096);
    assert(vq_metric_error(a,hf,3,3,VQ_METRIC_DEFAULT) == 4096);
    assert(vq_metric_error(a,dc,3,3,VQ_METRIC_FREQUENCY) == 4096);
    assert(vq_metric_error(a,hf,3,3,VQ_METRIC_FREQUENCY) == 1024);
    assert(vq_metric_error(a,hf,3,3,VQ_METRIC_WEIGHTED_FREQUENCY) == 3072);
}

static void private_palette(void) {
    uint8_t src[4][8] = {{0,1,0,1,0,1,0,1},{0,0,0,0,1,1,1,1},
        {0,1,0,1,0,1,0,1},{1,1,1,1,0,0,0,0}};
    uint16_t colors[] = {0xf800, 0x07e0};
    vq_texture_t v = {0};
    assert(vq_encode_private_palette(&src[0][0], sizeof(src), 8, 8, 4, colors, 2,
                                   VQ_RGB565, &v) == 0);
    assert(v.width == 16 && v.height == 8 && v.bytes == 2080 && !v.palette_rgba);
    for (unsigned i = 0; i < 8; ++i) assert(word(v.data + 2*i) == colors[i/4]);
    for (unsigned y = 0; y < 4; ++y)
        for (unsigned x = 0; x < 8; ++x) {
            unsigned address = (x >> 2) * 16 + (x & 2) * 4 + (y & 2) * 2 +
                               (x & 1) * 2 + (y & 1);
            assert(v.data[2048 + address] == src[y][x]);
        }
    vq_texture_free(&v);
}

static void locality(void) {
    uint8_t pix[16*8*4];
    for (unsigned i = 0; i < 16 * 8; ++i)
        memcpy(pix + i * 4, (uint8_t[]){i * 17u, i * 11u, i * 3u, 255}, 4);
    vq_image_t img = {.rgba=pix,.bytes=sizeof(pix),.width=16,.height=8};
    vq_encode_options_t opt;
    vq_encode_options_init(&opt);
    opt.format = VQ_RGB565; opt.entries = 8; opt.compact = true;
    vq_texture_t a = {0}, b = {0};
    assert(vq_encode_texture(&img, 1, &opt, &a) == 0);
    opt.locality_order = true;
    assert(vq_encode_texture(&img, 1, &opt, &b) == 0);
    assert(a.bytes == b.bytes && memcmp(a.data, b.data, a.codebook_bytes));
    for (unsigned i = 0; i < 32; ++i) {
        unsigned j = a.data[64 + i] - a.index_base;
        unsigned k = b.data[64 + i] - b.index_base;
        assert(j < 8 && k < 8 && !memcmp(a.data + j * 8, b.data + k * 8, 8));
    }
    vq_texture_free(&a); vq_texture_free(&b);
}

int main(void) {
    supplied_mips();
    mip_filters();
    grouped_yuv();
    metrics_and_vqf();
    private_palette();
    locality();
    puts("libVQ: mip chains, grouped YUV, metrics/RMS, VQF, private VQ palette passed");
}
