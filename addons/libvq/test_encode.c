#include "vq_encode.h"
#include "vq_metric.h"

#include <assert.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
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
    opt.mips = VQ_MIP_LEGACY;
    assert(vq_encode_texture(&input, 1, &opt, &v) == 0);
    assert(word(v.data + offsets[2]) == 0x44b0);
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

static void legacy_rounding(void) {
    const uint32_t sums[16] = {253,0,0,255,253,0,0,255,
                              253,0,0,255,253,0,0,255};
    uint8_t expanded[16], pix[256];
    assert(vq_quantize_legacy_vector(sums, 1, VQ_RGB565, expanded) == 0);
    assert(!memcmp(expanded, (uint8_t[]){255,0,0,255,255,0,0,255,
                                        247,0,0,255,255,0,0,255}, 16));
    assert(vq_quantize_legacy_vector(sums, 0, VQ_RGB565, expanded) == -EINVAL);
    assert(vq_quantize_legacy_vector(sums, 1, VQ_YUV422, expanded) == -EINVAL);
    fill(pix,64,(uint8_t[]){253,0,0,255});
    vq_image_t img={.rgba=pix,.bytes=sizeof(pix),.width=8,.height=8};
    vq_encode_options_t opt;
    vq_encode_options_init(&opt);
    opt.format=VQ_RGB565; opt.entries=8; opt.compact=true;
    opt.legacy_vector_quantization=true; opt.measure_rms=true;
    vq_texture_t t={0};
    assert(vq_encode_texture(&img,1,&opt,&t)==0);
    assert(t.rms==2.0);
    for (unsigned i=0;i<16;++i) {
        const uint8_t *b=t.data+8*(t.data[64+i]-248);
        assert(word(b)==0xf800 && word(b+2)==0xf000 &&
               word(b+4)==0xf800 && word(b+6)==0xf800);
    }
    vq_texture_free(&t);

    float coordinates[16];
    assert(vq_legacy_metric_coordinates(expanded,VQ_METRIC_DEFAULT,coordinates)==0);
    assert(coordinates[0]==255.f && coordinates[2]==247.f && coordinates[8]==0.f);
    assert(vq_legacy_metric_coordinates((uint8_t[16]){0},VQ_METRIC_FREQUENCY,coordinates)==0);
    for (unsigned i=0;i<16;++i)
        assert(coordinates[i]==(i%4 ? 64.f : .5f));

    /* Distinct exact colors separate into two representatives independent
     * of partition orientation or the resulting codebook order. */
    for (unsigned y=0;y<8;++y) for (unsigned x=0;x<8;++x)
        memcpy(pix+4*(8*y+x),x<4?(uint8_t[]){255,0,0,255}:(uint8_t[]){0,0,255,255},4);
    opt.entries=2; opt.legacy_training=true;
    assert(vq_encode_texture(&img,1,&opt,&t)==0 && t.rms==0.0);
    for (unsigned i=0;i<16;++i) {
        const uint8_t *b=t.data+8*(t.data[16+i]-254);
        assert(word(b)==(i<8 ? 0xf800 : 0x001f));
    }
    vq_texture_free(&t);
    opt.mips=VQ_MIP_LEGACY;
    opt.dither=.25;
    assert(vq_encode_texture(&img,1,&opt,&t)==-EINVAL && !t.data);
}

/* File digests from the R11b VqCalc2 behavioral oracle, using only synthetic
 * input. Fit RMS is taken before the final packed representative update. */
static void legacy_direct_color_corpus(void) {
    static const struct {
        unsigned width, entries, salt;
        vq_format_t format;
        vq_metric_t metric;
        double fit;
        uint64_t digest;
        unsigned mips;
        bool invert;
        float dither;
        vq_groups_t groups;
        uint16_t group_counts[3];
    } cases[] = {
        {32,16,0,VQ_RGB565,VQ_METRIC_DEFAULT,43.40385,UINT64_C(0xa0d47538f27f88e8)},
        {32,16,0,VQ_RGB565,VQ_METRIC_WEIGHTED,45.40768,UINT64_C(0x22d2125a2c138f46)},
        {32,16,0,VQ_RGB565,VQ_METRIC_FREQUENCY,55.09924,UINT64_C(0xba4b9bc3c599d1b5)},
        {32,16,0,VQ_RGB565,VQ_METRIC_WEIGHTED_FREQUENCY,51.60146,UINT64_C(0x046c4a1684f8e799)},
        {8,8,1,VQ_RGB565,VQ_METRIC_DEFAULT,29.017506,UINT64_C(0x070522d42851d11b)},
        {16,32,5,VQ_RGB565,VQ_METRIC_WEIGHTED,37.315903,UINT64_C(0x9e36d2b5b3816bd4)},
        {64,64,3,VQ_RGB565,VQ_METRIC_WEIGHTED_FREQUENCY,44.41582,UINT64_C(0x22ed8e8eca1b8aa0)},
        {128,256,7,VQ_RGB565,VQ_METRIC_WEIGHTED_FREQUENCY,39.206722,UINT64_C(0x0c646ae4000c6231)},
        {256,64,3,VQ_ARGB4444,VQ_METRIC_DEFAULT,42.473076,UINT64_C(0x40d8ba41f6dc0dcf),1,false,.5},
        {32,32,2,VQ_ARGB1555,VQ_METRIC_WEIGHTED_FREQUENCY,68.13355,UINT64_C(0x8deb994ab98ac683)},
        {32,32,6,VQ_ARGB4444,VQ_METRIC_WEIGHTED,51.3307,UINT64_C(0x1e6087e77feb2b4a)},
        {32,16,1,VQ_RGB565,VQ_METRIC_DEFAULT,46.44236,UINT64_C(0x1d3d8997fe0df3c2),true,false},
        {16,16,0,VQ_ARGB4444,VQ_METRIC_DEFAULT,45.153236,UINT64_C(0xd477f75cc9b14d60),true,true},
        {16,16,3,VQ_RGB565,VQ_METRIC_WEIGHTED_FREQUENCY,54.322582,UINT64_C(0x14f3d9b20ff2970b),2,false},
        {32,16,3,VQ_RGB565,VQ_METRIC_WEIGHTED_FREQUENCY,56.595974,UINT64_C(0xcd522114c32f57d1),0,false,1},
        {16,16,5,VQ_ARGB1555,VQ_METRIC_DEFAULT,72.77121,UINT64_C(0xce2bd851e02a953a),0,false,.5},
        {16,16,0,VQ_ARGB4444,VQ_METRIC_DEFAULT,45.108356,UINT64_C(0x69dbdabb991c86b1),1,true,.5},
        {16,16,0,VQ_YUV422,VQ_METRIC_DEFAULT,20.648006,UINT64_C(0x41800d57a75eee4f),2,false,1},
        {16,16,2,VQ_YUV422,VQ_METRIC_DEFAULT,18.274242,UINT64_C(0x72073872c4ebdc03)},
        {16,16,2,VQ_YUV422,VQ_METRIC_DEFAULT,18.694363,UINT64_C(0x1f971c7b9cc08f3e),0,false,1},
        {32,16,4,VQ_YUV422,VQ_METRIC_DEFAULT,22.001461,UINT64_C(0xe4c33fd56638e4a6),1,false,.5},
        {32,16,1,VQ_YUV422,VQ_METRIC_WEIGHTED_FREQUENCY,24.05689,UINT64_C(0x6377c582056dd380)},
        {16,16,0,VQ_RGB565,VQ_METRIC_DEFAULT,49.16323,UINT64_C(0xff08bcbd6fbe3c9f),0,false,0,VQ_GROUP_MAJORITY,{8,4,4}},
        {16,16,0,VQ_YUV422,VQ_METRIC_DEFAULT,24.526636,UINT64_C(0xbdcbdcbc36070c0e),2,false,0,VQ_GROUP_MIXED,{3,2,10}},
        {32,32,5,VQ_RGB565,VQ_METRIC_WEIGHTED_FREQUENCY,57.561993,UINT64_C(0xfe2db2d522e5d172),0,false,0,VQ_GROUP_MAJORITY,{19,13,0}},
        {32,16,1,VQ_RGB565,VQ_METRIC_DEFAULT,46.44236,UINT64_C(0xa356f5f5b7452f12),1,false,0,VQ_GROUP_MIXED,{0,0,16}},
        {16,16,2,VQ_ARGB1555,VQ_METRIC_DEFAULT,54.574512,UINT64_C(0x48215073488e2a51),0,false,0,VQ_GROUP_MAJORITY,{9,3,4}},
        {16,16,4,VQ_ARGB4444,VQ_METRIC_WEIGHTED,53.19701,UINT64_C(0xf474c4872ae19352),0,false,0,VQ_GROUP_MIXED,{1,1,14}},
        {16,16,5,VQ_YUV422,VQ_METRIC_DEFAULT,25.906147,UINT64_C(0x474d492c3bae57b5),1,false,0,VQ_GROUP_MAJORITY,{7,4,4}},
    };
    for (unsigned c = 0; c < sizeof(cases)/sizeof(cases[0]); ++c) {
        unsigned w=cases[c].width, salt=cases[c].salt;
        bool alpha=!cases[c].groups &&
            (cases[c].format==VQ_ARGB1555 || cases[c].format==VQ_ARGB4444);
        vq_image_t images[11];
        unsigned levels=0;
        size_t n=0;
        for (unsigned side=w;side;side=cases[c].mips==2?side/2:0) {
            images[levels++]=(vq_image_t){.bytes=4u*side*side,.width=side,.height=side};
            n+=(size_t)side*side;
        }
        uint8_t *pix=malloc(4*n);
        uint8_t *group=cases[c].groups?malloc(n):NULL;
        assert(pix && (!cases[c].groups || group));
        for (size_t i=0; i<n; ++i) {
            uint8_t r=19*i+13*(i/8), g=43*i+165, b=7*i+i/13;
            if (salt) {
                r+=(i*i/11)*salt;
                g^=(i/3)*salt+31;
                b+=i*salt+i/17;
            }
            pix[4*i]=r; pix[4*i+1]=g; pix[4*i+2]=b;
            pix[4*i+3]=alpha?19*i:255;
            if (group)
                group[i]=(uint8_t[]){1,8,255}[(i/4+i/11)%3];
        }
        size_t offset=0;
        for (unsigned l=0;l<levels;++l) {
            images[l].rgba=pix+offset;
            if (group) {
                images[l].groups=group+offset/4;
                images[l].group_bytes=images[l].bytes/4;
            }
            offset+=images[l].bytes;
        }
        vq_encode_options_t opt;
        vq_encode_options_init(&opt);
        opt.format=cases[c].format; opt.metric=cases[c].metric;
        opt.entries=cases[c].entries; opt.compact=true; opt.legacy_training=true;
        opt.mips=cases[c].mips==2?VQ_MIP_SUPPLIED:
            cases[c].mips?VQ_MIP_LEGACY:VQ_MIP_NONE;
        opt.invert_alpha=cases[c].invert;
        opt.dither=cases[c].dither;
        opt.groups=cases[c].groups;
        vq_texture_t tex={0};
        assert(vq_encode_texture(images,levels,&opt,&tex)==0);
        assert(tex.legacy_used_entries==opt.entries);
        assert(fabs(tex.legacy_fit_rms-cases[c].fit)<0.00001);
        if (group)
            for (unsigned g=0;g<256;++g) {
                unsigned expected=g==1?cases[c].group_counts[0]:
                    g==8?cases[c].group_counts[1]:g==255?cases[c].group_counts[2]:0;
                assert(tex.group_counts[g]==expected);
            }
        size_t bytes;
        unsigned rounded;
        assert(vq_vqf_size(w,opt.format,cases[c].mips,opt.entries,&bytes,&rounded)==0);
        assert(rounded==opt.entries);
        uint8_t *file=malloc(bytes);
        assert(file && vq_vqf_write(&tex,alpha,file,bytes)==0);
        uint64_t hash=UINT64_C(0xcbf29ce484222325);
        for (size_t i=0;i<bytes;++i)
            hash=(hash^file[i])*UINT64_C(0x100000001b3);
        assert(hash==cases[c].digest);
        vq_texture_free(&tex);
        free(file);
        free(group);
        free(pix);
    }
}

int main(void) {
    supplied_mips();
    mip_filters();
    grouped_yuv();
    metrics_and_vqf();
    private_palette();
    locality();
    legacy_rounding();
    legacy_direct_color_corpus();
    puts("libVQ: mip chains, grouped YUV, metrics/RMS, VQF, private VQ palette passed");
}
