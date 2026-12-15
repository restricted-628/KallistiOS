#include "vq_encode.h"
#include "pvr_texture_encoder.h"
#include "mycommon.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(sizeof(pxlABGR8888) == 4, "encoder pixels are RGBA8");

static const ptPixelFormat formats[] = {
    PT_ARGB1555, PT_RGB565, PT_ARGB4444, PT_YUV, PT_NORMAL, PT_PALETTE_4B,
    PT_PALETTE_8B, PTE_BUMP, PTE_AUTO, PTE_AUTO_YUV
};

static bool valid_rows(const void *pixels, size_t bytes, size_t *stride,
                       unsigned width, unsigned height, size_t channels) {
    if (!pixels || !width || width > 1024 || !height || height > 1024)
        return false;
    size_t row = width * channels;
    if (!*stride)
        *stride = row;
    return *stride >= row && bytes >= row &&
        (height == 1 || *stride <= (bytes - row) / (height - 1));
}

static uint8_t mip_group(const uint8_t v[4], bool mixed) {
    unsigned best = v[0], max = 0;
    for (unsigned i = 0; i < 4; ++i) {
        if (mixed && v[i] != v[0])
            return 255;
        unsigned votes = 0;
        for (unsigned j = 0; j < 4; ++j)
            votes += v[i] == v[j];
        if (votes > max || (votes == max && v[i] < best)) {
            max = votes;
            best = v[i];
        }
    }
    return (uint8_t)best;
}

/* Use the same texel offsets as pteCombineABGRData. Generate IDs by
 * 2x2 voting, independently of the chosen color reconstruction filter. */
static uint8_t *pack_groups(const vq_image_t *images, size_t levels,
                            const size_t *strides, const vq_encode_options_t *o,
                            unsigned w, unsigned h) {
    size_t base = (size_t)w * h;
    unsigned mips = o->mips == VQ_MIP_NONE ? 1u : MipLevels(w);
    size_t bytes = CalcTextureSize(w, h, PT_PIXEL_OFFSET, mips > 1, 0, 0);
    uint8_t *packed = malloc(bytes), *linear = malloc(base);
    if (!packed || !linear) {
        free(packed);
        free(linear);
        return NULL;
    }
    for (unsigned i = 0; i < mips; ++i) {
        unsigned dw = w >> i, dh = h >> i, level = mips - 1 - i;
        if (i < levels) {
            for (unsigned y = 0; y < dh; ++y)
                memcpy(linear + y * dw, images[i].groups + y * strides[i], dw);
        } else {
            unsigned sw = dw * 2;
            for (unsigned y = 0; y < dh; ++y)
                for (unsigned x = 0; x < dw; ++x) {
                    const uint8_t *p = linear + 2 * (y * sw + x);
                    uint8_t labels[4] = {p[0], p[1], p[sw], p[sw + 1]};
                    linear[y * dw + x] = mip_group(labels, o->groups == VQ_GROUP_MIXED);
                }
        }
        if (mips > 1 && level == 0) {
            memset(packed, linear[0], 4);
        } else {
            uint8_t *dst = packed + (mips > 1 ? MipMapOffset(PT_PIXEL_OFFSET, 0, level) : 0);
            for (unsigned y = 0; y < dh; ++y)
                memcpy(dst + dw * y, linear + dw * (o->flip_v ? dh - 1 - y : y), dw);
            if (MakeTwiddled8(dst, dw, dh)) {
                free(packed);
                packed = NULL;
                break;
            }
        }
    }
    free(linear);
    return packed;
}

void vq_encode_options_init(vq_encode_options_t *options) {
    if (options)
        *options = (vq_encode_options_t){.format = VQ_AUTO,
            .rgb_gamma = 1, .alpha_gamma = 1, .mip_shift = true};
}

void vq_texture_free(vq_texture_t *texture) {
    if (texture) {
        free(texture->data);
        free(texture->palette_rgba);
        *texture = (vq_texture_t){0};
    }
}

int vq_encode_texture(const vq_image_t *images, size_t levels,
                      const vq_encode_options_t *o, vq_texture_t *output) {
    static const stbir_edge edges[] = {0, STBIR_EDGE_CLAMP,
        STBIR_EDGE_WRAP, STBIR_EDGE_REFLECT, STBIR_EDGE_ZERO};
    if (!output || !o || !images || !levels || levels > PVR_MAX_MIPMAPS ||
        (unsigned)o->format >= sizeof(formats)/sizeof(formats[0]) ||
        (unsigned)o->mips > VQ_MIP_LEGACY ||
        (unsigned)o->groups > VQ_GROUP_MIXED ||
        (unsigned)o->input > VQ_BGR8 ||
        (unsigned)o->metric > VQ_METRIC_WEIGHTED_FREQUENCY ||
        (unsigned)o->edge >= sizeof(edges)/sizeof(edges[0]) ||
        o->entries > 256 || (!o->entries && o->compact) ||
        (o->mips != VQ_MIP_SUPPLIED && levels != 1) ||
        (!!o->width != !!o->height) ||
        !isfinite(o->rgb_gamma) || o->rgb_gamma <= 0 ||
        !isfinite(o->alpha_gamma) || o->alpha_gamma <= 0 ||
        !isfinite(o->dither) || o->dither < 0 || o->dither > 1 ||
        o->high_weight_mips > PVR_MAX_MIPMAPS || o->perfect_mips > PVR_MAX_MIPMAPS)
        return -EINVAL;
    if ((o->rgb_gamma < 0.01f || o->rgb_gamma > 100.0f) ||
        (o->alpha_gamma < 0.01f || o->alpha_gamma > 100.0f))
        return -EINVAL;
    const uint16_t endian = 1;
    if (*(const uint8_t *)&endian != 1)
        return -ENOTSUP;

    unsigned w = o->width ? o->width : images[0].width;
    unsigned h = o->height ? o->height : images[0].height;
    if (w < 8 || w > 1024 || h < 8 || h > 1024 ||
        (o->strided ? !IsValidStrideWidth(w) : !IsPow2(w) || !IsPow2(h)) ||
        (o->mips != VQ_MIP_NONE && (o->strided || w != h)) ||
        (o->strided && (o->entries || o->format == VQ_PAL4 || o->format == VQ_PAL8 ||
                        o->format == VQ_HEIGHT || o->format == VQ_NORMAL)))
        return -EINVAL;

    bool pal = o->format == VQ_PAL4 || o->format == VQ_PAL8;
    if (((o->palette_entries || o->palette_rgba) && !pal) ||
        (o->palette_rgba && !o->palette_entries) ||
        (pal && o->palette_entries > (o->format == VQ_PAL4 ? 16u : 256u)))
        return -EINVAL;
    if (o->mips == VQ_MIP_SUPPLIED && levels != MipLevels(w))
        return -EINVAL;

    if (o->groups && (w != images[0].width || h != images[0].height ||
         (unsigned)o->format > VQ_YUV422 || !o->entries ||
         (o->format == VQ_YUV422 && o->mips != VQ_MIP_NONE && o->entries < 2) ||
         o->perfect_mips || o->high_weight_mips || o->rgb_gamma != 1 || o->alpha_gamma != 1 ||
         o->alternate_trainer))
        return -EINVAL;

    bool has_alpha = (unsigned)o->input < VQ_RGB8;
    bool swap_rb = o->input == VQ_BGRA8 || o->input == VQ_BGR8;
    unsigned components = has_alpha ? 4 : 3;
    if (o->invert_alpha && !has_alpha)
        return -EINVAL;
    if ((o->metric || o->measure_rms) && !o->entries)
        return -EINVAL;

    size_t stride[PVR_MAX_MIPMAPS], group_stride[PVR_MAX_MIPMAPS];
    for (size_t i = 0; i < levels; ++i) {
        stride[i] = images[i].stride;
        group_stride[i] = images[i].group_stride;
        if (!valid_rows(images[i].rgba, images[i].bytes, &stride[i],
                        images[i].width, images[i].height, components) ||
            (o->mips == VQ_MIP_SUPPLIED &&
             (images[i].width != (w >> i) || images[i].height != (h >> i))))
            return -EINVAL;
        if (o->groups && !valid_rows(images[i].groups, images[i].group_bytes,
            &group_stride[i], images[i].width, images[i].height, 1))
            return -EINVAL;
    }

    PvrTexEncoder e;
    pteInit(&e);
    e.w = w;
    e.h = h;
    e.pixel_format = formats[o->format];
    static const pteMipGen mip_modes[] = {PTE_MIP_NONE, PTE_MIP_FAST, PTE_MIP_QUALITY,
        PTE_MIP_QUALITY, PTE_MIP_BOX2, PTE_MIP_FILTER4, PTE_MIP_FOURIER, PTE_MIP_LEGACY};
    e.want_mips = mip_modes[o->mips];
    e.edge_method = o->edge ? edges[o->edge] :
        (e.want_mips ? STBIR_EDGE_WRAP : STBIR_EDGE_CLAMP);
    e.normal_style = o->texconv_normals ? PTE_NORM_TEXCONV : PTE_NORM_REGULAR;
    e.stride = o->strided;
    e.flip_v = o->flip_v;
    e.mip_shift_correction = o->mip_shift;
    e.codebook_size = o->entries;
    e.pvr_idx_offset = o->compact ? 256 - o->entries : 0;
    e.alternate_trainer = o->alternate_trainer;
    e.locality_order = o->locality_order;
    e.legacy_vector_quantization = o->legacy_vector_quantization;
    e.legacy_training = o->legacy_training;
    e.metric = o->metric;
    e.perfect_mips = o->perfect_mips;
    e.high_weight_mips = o->high_weight_mips;
    e.dither = o->dither;
    e.rgb_gamma = o->rgb_gamma;
    e.alpha_gamma = o->alpha_gamma;
    e.palette_size = o->palette_entries;
    e.src_img_cnt = levels;

    int status = -ENOMEM;
    uint8_t *group_texels = NULL;
    if (o->groups) {
        group_texels = pack_groups(images, levels, group_stride, o, w, h);
        if (!group_texels)
            goto done;
        e.group_texels = group_texels;
        e.group_mixed = o->groups == VQ_GROUP_MIXED;
    }
    for (size_t i = 0; i < levels; ++i) {
        const vq_image_t *img = &images[i];
        pteImage *dst = &e.src_imgs[i];
        size_t row = img->width * 4u;
        dst->w = img->width;
        dst->h = img->height;
        dst->channels = has_alpha && !o->groups ? 4 : 3;
        dst->pixels = malloc(row * img->height);
        if (!dst->pixels)
            goto done;
        for (unsigned y = 0; y < img->height; ++y) {
            const uint8_t *in = img->rgba + y * stride[i];
            pxlABGR8888 *out = dst->pixels + y * img->width;
            if (o->input == VQ_RGBA8 && !o->invert_alpha && !o->groups) {
                memcpy(out, in, row);
                continue;
            }
            for (unsigned x = 0; x < img->width; ++x, in += components) {
                unsigned a = has_alpha && !o->groups ? in[3] : 255u;
                if (o->invert_alpha && !o->groups)
                    a = 255u - a;
                out[x] = (pxlABGR8888){.r = in[swap_rb ? 2 : 0],
                    .g = in[1], .b = in[swap_rb ? 0 : 2], .a = a};
            }
        }
    }
    if (o->palette_rgba) {
        e.palette = malloc(o->palette_entries * 4u);
        if (!e.palette)
            goto done;
        memcpy(e.palette, o->palette_rgba, o->palette_entries * 4u);
    }
    if (e.pixel_format == PTE_AUTO || e.pixel_format == PTE_AUTO_YUV)
        pteAutoSelectPixelFormat(&e);
    if (o->measure_rms && (unsigned)e.pixel_format > PT_YUV) {
        status = -EINVAL;
        goto done;
    }
    status = pteEncodeTexture(&e);
    if (status)
        goto done;
    double rms = 0;
    if (o->measure_rms && (status = pteMeasureVqRms(&e, &rms)))
        goto done;

    size_t book = o->entries ? (o->compact ? o->entries * 8u : 2048u) : 0;
    size_t texels = CalcTextureSize(w, h, e.hw_pixel_format, pteHasMips(&e),
                                  pteIsCompressed(&e), 0);
    uint8_t *data = malloc(book + texels);
    if (!data) {
        status = -ENOMEM;
        goto done;
    }
    if (book)
        memcpy(data, (uint8_t *)e.pvr_codebook + 8u * e.pvr_idx_offset, book);
    memcpy(data + book, e.pvr_tex, texels);
    *output = (vq_texture_t){.data = data, .bytes = book + texels, .codebook_bytes = book,
        .width = w, .height = h, .levels = e.mip_cnt, .entries = o->entries,
        .index_base = e.pvr_idx_offset, .format = (vq_format_t)e.hw_pixel_format,
        .rms = rms,
        .legacy_used_entries = e.legacy_stats.used_entries,
        .legacy_fit_rms = e.legacy_stats.fit_rms,
        .strided = o->strided, .palette_rgba = (uint8_t *)e.palette, .palette_entries = e.palette_size};
    e.palette = NULL;
    memcpy(output->group_counts, e.group_counts, sizeof(e.group_counts));
done:
    free(group_texels);
    pteFree(&e);
    return status;
}

int vq_encode_private_palette(const uint8_t *indices, size_t bytes,
                              size_t stride, unsigned width, unsigned height,
                              const uint16_t *colors, unsigned count,
                              vq_format_t format, vq_texture_t *output) {
    if (!output || !colors || !count || count > 256 || (unsigned)format > VQ_ARGB4444 ||
        width < 4 || height < 4 || width > 512 || height > 512 ||
        !IsPow2(width) || !IsPow2(height) ||
        !valid_rows(indices, bytes, &stride, width, height, 1))
        return -EINVAL;
    for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < width; ++x)
            if (indices[y * stride + x] >= count)
                return -EINVAL;
    const size_t size = 2048u + width * height;
    uint8_t *data = calloc(size, 1);
    if (!data)
        return -ENOMEM;
    for (unsigned i = 0; i < count; ++i)
        for (unsigned j = 0; j < 8; j += 2) {
            data[i * 8u + j] = (uint8_t)colors[i];
            data[i * 8u + j + 1] = (uint8_t)(colors[i] >> 8);
        }
    for (unsigned y = 0; y < height; ++y)
        memcpy(data + 2048u + y * width, indices + y * stride, width);
    if (MakeTwiddled8(data + 2048, width, height)) {
        free(data);
        return -ENOMEM;
    }
    *output = (vq_texture_t){.data = data, .bytes = size, .codebook_bytes = 2048,
        .width = width * 2, .height = height * 2, .levels = 1, .entries = 256,
        .format = format};
    return 0;
}
