/* KallistiOS ##version##

   dc/pvr/pvr_chunk_texture_binding.c
   Copyright (C) 2026 Joseph Black
*/

#include <dc/pvr_texture_archive.h>
#include <dc/pvr.h>

#include <errno.h>
#include <string.h>

static bool indexed_vq_mips(const pvr_chunk_texture_image_t *image) {
    return image->layout == PVR_TXR_SURFACE_VQ && image->mipmapped &&
           (image->format == PVR_TXR_SURFACE_PAL4BPP ||
            image->format == PVR_TXR_SURFACE_PAL8BPP);
}

static int image_surface_init(const pvr_chunk_texture_image_t *image,
                              pvr_txr_surface_t *surface, bool native) {
    pvr_txr_surface_t candidate;
    int rv;

    if(surface)
        memset(surface, 0, sizeof(*surface));
    if(!image || !surface || !image->data || !image->data_size) {
        errno = EINVAL;
        return -1;
    }
    bool expand = !native && indexed_vq_mips(image);
    if(expand) {
        if(!image->codebook_entries || image->codebook_entries > 256) {
            errno = EINVAL;
            return -1;
        }
        rv = pvr_txr_surface_init(&candidate, image->width, image->height,
                                  image->format, PVR_TXR_SURFACE_TWIDDLED, true);
    }
    else if(image->layout == PVR_TXR_SURFACE_VQ)
        rv = pvr_txr_surface_init_vq(
            &candidate, image->width, image->height, image->format,
            image->codebook_entries, image->mipmapped);
    else {
        if(image->codebook_entries) {
            errno = EINVAL;
            return -1;
        }
        rv = pvr_txr_surface_init(
            &candidate, image->width, image->height, image->format,
            image->layout, image->mipmapped);
    }
    if(rv < 0)
        return -1;
    size_t encoded = candidate.codebook_size + candidate.data_size;
    if(expand)
        encoded = image->codebook_entries * 8u + (encoded + 7u) / 8u;
    if(encoded != image->data_size) {
        errno = EILSEQ;
        return -1;
    }
    *surface = candidate;
    return 0;
}

int pvr_chunk_texture_image_surface_init(
        const pvr_chunk_texture_image_t *image, pvr_txr_surface_t *surface) {
    return image_surface_init(image, surface, false);
}

int pvr_chunk_texture_image_surface_init_native(
        const pvr_chunk_texture_image_t *image, pvr_txr_surface_t *surface) {
    return image_surface_init(image, surface, true);
}

static int check_destination(const pvr_chunk_texture_image_t *image,
                             const pvr_txr_surface_t *surface) {
    pvr_txr_surface_t expected;

    if(!surface) {
        errno = EINVAL;
        return -1;
    }
    if(image_surface_init(image, &expected,
                          surface->layout == PVR_TXR_SURFACE_VQ) < 0)
        return -1;
    if(!surface->vram || surface->capacity < surface->byte_size ||
       surface->byte_size != expected.byte_size ||
       surface->codebook_size != expected.codebook_size ||
       surface->data_size != expected.data_size ||
       surface->width != expected.width ||
       surface->height != expected.height ||
       surface->mip_levels != expected.mip_levels ||
       surface->format != expected.format ||
       surface->layout != expected.layout ||
       surface->mipmapped != expected.mipmapped) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

int pvr_chunk_texture_image_upload(
        const pvr_chunk_texture_image_t *image,
        const pvr_txr_surface_t *surface, pvr_txr_transfer_t transfer) {
    if(check_destination(image, surface) < 0)
        return -1;
    if(indexed_vq_mips(image)) {
        if(transfer != PVR_TXR_TRANSFER_CPU) {
            errno = ENOTSUP;
            return -1;
        }
        if(surface->layout == PVR_TXR_SURFACE_TWIDDLED)
            return pvr_txr_surface_upload_indexed_vq_mips(
                surface, image->data, image->data_size, image->codebook_entries);
    }
    return pvr_txr_surface_upload(surface, image->data,
                                  image->data_size, transfer);
}

int pvr_txr_archive_upload_async(const pvr_txr_archive_entry_t *entry,
                                 const pvr_txr_surface_t *surface,
                                 pvr_txr_request_t **request) {
    if(request)
        *request = NULL;
    if(!entry || !request) {
        errno = EINVAL;
        return -1;
    }
    if(check_destination(&entry->image, surface) < 0)
        return -1;
    if(indexed_vq_mips(&entry->image)) {
        errno = ENOTSUP;
        return -1;
    }
    return pvr_txr_surface_upload_async(surface, entry->image.data,
                                        entry->image.data_size, request);
}

int pvr_txr_archive_apply_palette(const pvr_txr_archive_entry_t *entry) {
    if(!entry) {
        errno = EINVAL;
        return -1;
    }
    if(!entry->color_count) {
        errno = ENOENT;
        return -1;
    }
    unsigned width = entry->image.format == PVR_TXR_SURFACE_PAL4BPP ? 16 :
                     entry->image.format == PVR_TXR_SURFACE_PAL8BPP ? 256 : 0;
    if(!entry->colors || !width || entry->color_count > width ||
       entry->bank >= 1024 / width) {
        errno = EINVAL;
        return -1;
    }

    /* Directory bytes need not be aligned for SH-4 word loads. */
    for(unsigned i = 0; i < entry->color_count; i += 16) {
        uint32_t colors[16];
        size_t n = entry->color_count - i;
        if(n > 16)
            n = 16;
        memcpy(colors, entry->colors + 4 * i, n * sizeof(*colors));
        if(pvr_set_pal_entries(width * entry->bank + i, colors, n) < 0)
            return -1;
    }
    return 0;
}
