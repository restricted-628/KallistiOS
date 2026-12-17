/* KallistiOS ##version##

   pvr_texture_layout.c
   Copyright (C) 2026 Joseph Black
*/

#include <errno.h>
#include <string.h>

#include <dc/pvr.h>
#include "pvr_texture_vq.h"

#define PVR_TXR_VQ_CODEBOOK_BYTES 2048u

/* Byte offsets for 16-bit, uncompressed mip levels. The smallest level is
   stored first and the leading six bytes are reserved by the hardware layout. */
static const size_t mip_offset_16bpp[] = {
    0x00006, 0x00008, 0x00010, 0x00030, 0x000b0, 0x002b0,
    0x00ab0, 0x02ab0, 0x0aab0, 0x2aab0, 0xaaab0
};

static bool power_of_two_texture_dimension(uint32_t value) {
    return value >= 8 && value <= 1024 && !(value & (value - 1));
}

static bool format_valid(pvr_txr_surface_format_t format) {
    return format >= PVR_TXR_SURFACE_ARGB1555
        && format <= PVR_TXR_SURFACE_PAL8BPP;
}

static bool layout_valid(pvr_txr_surface_layout_t layout) {
    return layout >= PVR_TXR_SURFACE_TWIDDLED
        && layout <= PVR_TXR_SURFACE_VQ;
}

static uint32_t format_bits_per_pixel(pvr_txr_surface_format_t format) {
    if(format == PVR_TXR_SURFACE_PAL4BPP)
        return 4;

    if(format == PVR_TXR_SURFACE_PAL8BPP)
        return 8;

    return 16;
}

static uint32_t integer_log2(uint32_t value) {
    return 31u - (uint32_t)__builtin_clz(value);
}

static size_t packed_level_size(uint32_t width, uint32_t height,
                                pvr_txr_surface_format_t format,
                                pvr_txr_surface_layout_t layout) {
    size_t bits = (size_t)width * height * format_bits_per_pixel(format);

    if(layout == PVR_TXR_SURFACE_VQ)
        return (bits + 63u) / 64u;

    return (bits + 7u) / 8u;
}

static size_t mip_level_offset(uint32_t exponent,
                               pvr_txr_surface_format_t format,
                               pvr_txr_surface_layout_t layout) {
    size_t offset = mip_offset_16bpp[exponent];

    if(layout == PVR_TXR_SURFACE_VQ)
        return offset / 8u;

    if(format == PVR_TXR_SURFACE_PAL4BPP)
        return offset / 4u;

    if(format == PVR_TXR_SURFACE_PAL8BPP)
        return offset / 2u;

    return offset;
}

/* libVQ encodes the entire padded texel stream in eight-byte vectors.
   A level can begin partway through the previous level's final vector. */
static size_t indexed_vq_span(uint32_t exponent, pvr_txr_surface_format_t format,
                              size_t *offset) {
    size_t first = mip_offset_16bpp[exponent] / 2u;
    size_t end = first + (1u << (2u * exponent));
    unsigned shift = format == PVR_TXR_SURFACE_PAL4BPP ? 4u : 3u;

    *offset = first >> shift;
    return ((end + (1u << shift) - 1u) >> shift) - *offset;
}

static int surface_init(pvr_txr_surface_t *surface, uint32_t width,
                        uint32_t height, pvr_txr_surface_format_t format,
                        pvr_txr_surface_layout_t layout, bool mipmapped,
                        size_t codebook_size) {
    uint32_t exponent;
    size_t top_size;

    if(!surface) {
        errno = EINVAL;
        return -1;
    }

    memset(surface, 0, sizeof(*surface));

    if(!format_valid(format) || !layout_valid(layout)) {
        errno = EINVAL;
        return -1;
    }

    if(layout == PVR_TXR_SURFACE_STRIDE) {
        if(width < 32 || width > 992 || (width & 31u)
           || !power_of_two_texture_dimension(height)) {
            errno = EINVAL;
            return -1;
        }
    }
    else if(!power_of_two_texture_dimension(width)
            || !power_of_two_texture_dimension(height)) {
        errno = EINVAL;
        return -1;
    }

    if((format == PVR_TXR_SURFACE_PAL4BPP
        || format == PVR_TXR_SURFACE_PAL8BPP)
       && layout != PVR_TXR_SURFACE_TWIDDLED
       && layout != PVR_TXR_SURFACE_VQ) {
        errno = ENOTSUP;
        return -1;
    }

    if(layout == PVR_TXR_SURFACE_VQ) {
        if(codebook_size < 8u || codebook_size > PVR_TXR_VQ_CODEBOOK_BYTES
           || (codebook_size & 7u)) {
            errno = EINVAL;
            return -1;
        }
    }
    else if(codebook_size) {
        errno = EINVAL;
        return -1;
    }

    if(mipmapped && width != height) {
        errno = EINVAL;
        return -1;
    }

    if(mipmapped && layout != PVR_TXR_SURFACE_TWIDDLED
       && layout != PVR_TXR_SURFACE_VQ) {
        errno = ENOTSUP;
        return -1;
    }

    surface->width = width;
    surface->height = height;
    surface->format = format;
    surface->layout = layout;
    surface->mipmapped = mipmapped;
    surface->mip_levels = mipmapped ? integer_log2(width) + 1u : 1u;
    surface->codebook_size = codebook_size;

    if(pvr_indexed_vq_mips(surface)) {
        size_t offset;
        top_size = indexed_vq_span(integer_log2(width), format, &offset);
        surface->data_size = offset + top_size;
        /* Reserve complete 64-bit fetches, keeping padding out of PTX1. */
        surface->byte_size = codebook_size + ((surface->data_size + 7u) & ~7u);
        return 0;
    }

    top_size = packed_level_size(width, height, format, layout);
    if(mipmapped) {
        exponent = integer_log2(width);
        surface->data_size = mip_level_offset(exponent, format, layout)
                           + top_size;
    }
    else {
        surface->data_size = top_size;
    }

    surface->byte_size = surface->codebook_size + surface->data_size;
    return 0;
}

int pvr_txr_surface_init(pvr_txr_surface_t *surface, uint32_t width,
                         uint32_t height, pvr_txr_surface_format_t format,
                         pvr_txr_surface_layout_t layout, bool mipmapped) {
    size_t codebook_size = layout == PVR_TXR_SURFACE_VQ
                         ? PVR_TXR_VQ_CODEBOOK_BYTES : 0;

    return surface_init(surface, width, height, format, layout, mipmapped,
                        codebook_size);
}

int pvr_txr_surface_init_vq(pvr_txr_surface_t *surface, uint32_t width,
                            uint32_t height,
                            pvr_txr_surface_format_t format,
                            uint16_t codebook_entries, bool mipmapped) {
    if(!codebook_entries || codebook_entries > 256u) {
        if(surface)
            memset(surface, 0, sizeof(*surface));
        errno = EINVAL;
        return -1;
    }

    return surface_init(surface, width, height, format, PVR_TXR_SURFACE_VQ,
                        mipmapped, (size_t)codebook_entries * 8u);
}

static bool surface_metadata_valid(const pvr_txr_surface_t *surface) {
    pvr_txr_surface_t expected;

    if(!surface) {
        errno = EINVAL;
        return false;
    }

    if(surface_init(&expected, surface->width, surface->height,
                    surface->format, surface->layout, surface->mipmapped,
                    surface->codebook_size) < 0)
        return false;

    if((pvr_indexed_vq_mips(surface) && ((uintptr_t)surface->vram & 7u))
       || surface->byte_size != expected.byte_size
       || surface->codebook_size != expected.codebook_size
       || surface->data_size != expected.data_size
       || surface->mip_levels != expected.mip_levels) {
        errno = EINVAL;
        return false;
    }

    return true;
}

int pvr_txr_surface_get_level(const pvr_txr_surface_t *surface,
                              uint32_t level, pvr_txr_level_info_t *info) {
    uint32_t exponent;

    if(!info || !surface_metadata_valid(surface)) {
        if(!info)
            errno = EINVAL;
        return -1;
    }

    if(level >= surface->mip_levels) {
        errno = ERANGE;
        return -1;
    }

    info->width = surface->width >> level;
    info->height = surface->height >> level;
    if(pvr_indexed_vq_mips(surface)) {
        info->byte_size = indexed_vq_span(integer_log2(info->width),
                                          surface->format, &info->offset);
        info->offset += surface->codebook_size;
        return 0;
    }
    info->byte_size = packed_level_size(info->width, info->height,
                                         surface->format, surface->layout);

    if(surface->mipmapped) {
        exponent = integer_log2(surface->width) - level;
        info->offset = surface->codebook_size
                     + mip_level_offset(exponent, surface->format,
                                        surface->layout);
    }
    else {
        info->offset = surface->codebook_size;
    }

    return 0;
}

int pvr_txr_surface_get_texture_address(const pvr_txr_surface_t *surface,
                                        pvr_ptr_t *address) {
    uintptr_t storage;
    size_t bias = 0;

    if(address)
        *address = NULL;
    if(!address || !surface_metadata_valid(surface)) {
        if(!address)
            errno = EINVAL;
        return -1;
    }
    if(!surface->vram) {
        errno = ENODEV;
        return -1;
    }

    storage = (uintptr_t)surface->vram;
    if(storage < PVR_RAM_INT_BASE || storage >= PVR_RAM_INT_TOP) {
        errno = EFAULT;
        return -1;
    }
    if(surface->capacity < surface->byte_size
       || surface->capacity > PVR_RAM_INT_TOP - storage) {
        errno = ENOSPC;
        return -1;
    }

    if(surface->layout == PVR_TXR_SURFACE_VQ)
        bias = PVR_TXR_VQ_CODEBOOK_BYTES - surface->codebook_size;
    if(bias > storage - PVR_RAM_INT_BASE) {
        errno = ERANGE;
        return -1;
    }

    /* The absent low entries occupy only an address window. Their bytes may
       overlap preceding VRAM because biased indices select exclusively from
       the physically stored high end of the codebook. */
    *address = (pvr_ptr_t)(storage - bias);
    return 0;
}

int pvr_txr_surface_get_vq_index_base(const pvr_txr_surface_t *surface) {
    if(!surface_metadata_valid(surface))
        return -1;
    if(surface->layout != PVR_TXR_SURFACE_VQ) {
        errno = ENOTSUP;
        return -1;
    }

    return 256 - (int)(surface->codebook_size / 8u);
}

int pvr_txr_vq_palette_build(void *codebook, size_t codebook_size,
                             const uint16_t *colors, size_t color_count) {
    uint8_t *entries = codebook;
    uintptr_t output_start = (uintptr_t)codebook;
    uintptr_t input_start = (uintptr_t)colors;
    size_t input_size;
    size_t color;
    size_t texel;

    if(!codebook || !colors || !color_count || color_count > 256u) {
        errno = EINVAL;
        return -1;
    }
    if(codebook_size < PVR_TXR_VQ_CODEBOOK_BYTES) {
        errno = ENOSPC;
        return -1;
    }
    input_size = color_count * sizeof(*colors);
    if(output_start > UINTPTR_MAX - PVR_TXR_VQ_CODEBOOK_BYTES
       || input_start > UINTPTR_MAX - input_size
       || (output_start < input_start + input_size
           && input_start < output_start + PVR_TXR_VQ_CODEBOOK_BYTES)) {
        errno = EINVAL;
        return -1;
    }

    /* A VQ index normally selects one 2x2 block. Repeating the color makes a
       two-times-larger hardware texture behave as one logical indexed texel
       per byte while retaining an independent codebook for this texture. */
    for(color = 0; color < color_count; ++color) {
        for(texel = 0; texel < 4u; ++texel) {
            memcpy(entries + color * 8u + texel * sizeof(*colors),
                   &colors[color], sizeof(*colors));
        }
    }
    memset(entries + color_count * 8u, 0,
           PVR_TXR_VQ_CODEBOOK_BYTES - color_count * 8u);
    return 0;
}

int pvr_txr_surface_yuv_input_size(const pvr_txr_surface_t *surface,
                                   pvr_txr_yuv_format_t format,
                                   size_t *byte_size) {
    size_t macroblocks;
    size_t macroblock_size;

    if(byte_size)
        *byte_size = 0;

    if(!byte_size || !surface_metadata_valid(surface)
       || (format != PVR_TXR_YUV420 && format != PVR_TXR_YUV422)) {
        if(!byte_size || (format != PVR_TXR_YUV420
                          && format != PVR_TXR_YUV422))
            errno = EINVAL;
        return -1;
    }

    if(surface->format != PVR_TXR_SURFACE_YUV422
       || surface->layout != PVR_TXR_SURFACE_LINEAR
       || surface->mipmapped) {
        errno = ENOTSUP;
        return -1;
    }

    if(surface->width < 16 || surface->height < 16
       || (surface->width & 15u) || (surface->height & 15u)) {
        errno = EINVAL;
        return -1;
    }

    macroblocks = (size_t)(surface->width / 16u)
                * (surface->height / 16u);
    macroblock_size = format == PVR_TXR_YUV420 ? 384u : 512u;
    *byte_size = macroblocks * macroblock_size;
    return 0;
}
