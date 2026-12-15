/* KallistiOS: host Dreamcast texture encoder. */
#ifndef KOS_LIBVQ_ENCODE_H
#define KOS_LIBVQ_ENCODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VQ_ARGB1555, VQ_RGB565, VQ_ARGB4444, VQ_YUV422, VQ_NORMAL,
    VQ_PAL4, VQ_PAL8, VQ_HEIGHT, VQ_AUTO, VQ_AUTO_YUV
} vq_format_t;

typedef enum {
    VQ_MIP_NONE, VQ_MIP_FAST, VQ_MIP_QUALITY, VQ_MIP_SUPPLIED,
    VQ_MIP_BOX2, VQ_MIP_FILTER4, VQ_MIP_FOURIER, VQ_MIP_LEGACY
} vq_mips_t;

typedef enum { VQ_EDGE_DEFAULT, VQ_EDGE_CLAMP, VQ_EDGE_WRAP, VQ_EDGE_REFLECT,
               VQ_EDGE_ZERO } vq_edge_t;
typedef enum { VQ_GROUP_NONE, VQ_GROUP_MAJORITY, VQ_GROUP_MIXED } vq_groups_t;

typedef enum { VQ_RGBA8, VQ_BGRA8, VQ_RGB8, VQ_BGR8 } vq_input_t;
typedef enum { VQ_METRIC_DEFAULT, VQ_METRIC_WEIGHTED, VQ_METRIC_FREQUENCY,
               VQ_METRIC_WEIGHTED_FREQUENCY } vq_metric_t;

/* Input order is selected by options.input (default RGBA8).
 * stride=0 means tightly packed. Supply every level
 * largest to smallest for VQ_MIP_SUPPLIED; otherwise supply one image. */
typedef struct {
    const uint8_t *rgba;
    size_t bytes, stride;
    unsigned width, height;
    const uint8_t *groups; /* Optional one-byte group label per texel. */
    size_t group_bytes, group_stride;
} vq_image_t;

typedef struct {
    vq_format_t format;
    vq_mips_t mips;
    vq_edge_t edge;
    vq_groups_t groups;    /* RGB-only. Alpha is ignored in grouped encodes. */
    vq_input_t input;
    vq_metric_t metric;    /* Opt-in direct-color VQ; the default trainer is unchanged. */
    unsigned width, height; /* Optional resize destination (both zero to use source). */
    unsigned entries;       /* 0 uncompressed, 1–256 VQ training entries. */
    bool compact;          /* Physically store only entries, with high-biased indices. */
    bool alternate_trainer;
    bool invert_alpha, measure_rms, locality_order;
    bool legacy_vector_quantization; /* ARGB1555, RGB565 and ARGB4444 VQ. */
    bool legacy_training; /* Experimental direct-color and YUV422 trainer. */
    bool strided, flip_v, mip_shift, texconv_normals;
    unsigned perfect_mips, high_weight_mips;
    float dither, rgb_gamma, alpha_gamma;
    const uint8_t *palette_rgba; /* Optional supplied global palette. */
    unsigned palette_entries;   /* Or limit generated palette; zero selects format limit. */
} vq_encode_options_t;

typedef struct {
    uint8_t *data;  /* Physical codebook followed by texels or VQ indices. */
    size_t bytes, codebook_bytes;
    uint8_t *palette_rgba;
    unsigned palette_entries;
    unsigned width, height, levels, entries, index_base;
    vq_format_t format;     /* Resolved hardware format. */
    bool strided;
    double rms;           /* Decoded RMS in 8-bit channel units, if requested. */
    unsigned legacy_used_entries; /* Valid for legacy_training. */
    double legacy_fit_rms; /* Assignment error before final representative update. */
    uint16_t group_counts[256];
} vq_texture_t;

void vq_encode_options_init(vq_encode_options_t *options);

/* Host, little-endian PVR payloads, no container or file I/O. Returns 0
 * or negative errno. Output is unchanged on failure. Pass a new output
 * or one cleared by vq_texture_free; inputs remain caller-owned. */
int vq_encode_texture(const vq_image_t *images, size_t levels,
                      const vq_encode_options_t *options, vq_texture_t *output);

/* Legacy standalone .VQF container, not a VRAM payload. Size query needs no
 * pixels, rounds requested entries up to 8/16/32/64/128/256, and returns both
 * the file size and the entry count to pass to vq_encode_texture. Encode a
 * square direct-color image with that count (full or compact); alpha marks
 * ARGB1555's header variant. Write to disjoint caller storage. Low-index
 * books are rebiased; data beyond the queried size is left untouched. */
int vq_vqf_size(unsigned width, vq_format_t format, bool mipmapped,
                unsigned requested_entries, size_t *bytes, unsigned *entries);
int vq_vqf_write(const vq_texture_t *texture, bool alpha, void *dst, size_t capacity);

/* Legacy direct-color representative rounding. Each sum belongs to one
 * RGBA8 component of a raster-ordered 2x2 vector; returns the expanded
 * components, with residual quantization error carried within the vector.
 * This operates on a chosen cluster, not on the clustering or indices. */
int vq_quantize_legacy_vector(const uint32_t sums[16], unsigned count,
                             vq_format_t format, uint8_t rgba[16]);
/* Clustering coordinates for a raster-ordered RGBA8 2x2 vector.
 * Returns four bands per channel in planar order. This is a feature
 * transform, not the final representative or the reported RMS. */
int vq_legacy_metric_coordinates(const uint8_t rgba[16], vq_metric_t metric,
                                 float coordinates[16]);
typedef struct { unsigned used_entries; double fit_rms; } vq_legacy_stats_t;

/* Experimental covariance-split trainer for raster-ordered RGBA8 vectors.
 * Dimensions count 2x2 vectors. Writes entries*16 expanded RGBA8 book
 * bytes and blocks_w*blocks_h canonical indices.
 * Exact historical clustering and tie behavior are not guaranteed. */
int vq_train_legacy_rgba(const uint8_t *points, unsigned blocks_w,
                         unsigned blocks_h, unsigned entries,
                         vq_format_t format, vq_metric_t metric,
                         uint8_t *book, uint8_t *indices, vq_legacy_stats_t *stats);
/* Concatenated raster block grids, largest first; the final 1x1
 * texel is replicated to fill one block. Dither is 0 (off), 1 (half)
 * or 2 (full) and applies during final assignment only. YUV422
 * returns luminance/chroma tuples, apart from its RGB565 mip-tail
 * representative (the last requested entry). */
int vq_train_legacy_chain(const uint8_t *points, unsigned blocks_w,
                          unsigned blocks_h, unsigned levels, unsigned entries,
                          vq_format_t format, vq_metric_t metric, unsigned dither,
                          uint8_t *book, uint8_t *indices, vq_legacy_stats_t *stats);

/* Same layout as vq_train_legacy_chain, with group IDs replacing
 * per-pixel alpha. Counts exclude the dedicated YUV RGB565 mip tail. */
int vq_train_legacy_grouped_chain(const uint8_t *points, unsigned blocks_w,
                                  unsigned blocks_h, unsigned levels, unsigned entries,
                                  vq_format_t format, vq_metric_t metric, unsigned dither,
                                  uint8_t *book, uint8_t *indices, vq_legacy_stats_t *stats,
                                  vq_groups_t groups, uint16_t counts[256]);

/* Joseph's private-palette layout: an indexed logical image and a
 * caller-packed 16-bit TLUT. Repeats each color four times in its entry,
 * twiddles indices, and reports doubled hardware dimensions. No global
 * palette or accidental true-PAL/compact layout. No mips in this API. */
int vq_encode_private_palette(const uint8_t *indices, size_t bytes,
                              size_t stride, unsigned width, unsigned height,
                              const uint16_t *colors, unsigned color_count,
                              vq_format_t format, vq_texture_t *output);

void vq_texture_free(vq_texture_t *texture);

#ifdef __cplusplus
}
#endif
#endif
