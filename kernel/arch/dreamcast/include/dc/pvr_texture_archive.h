/* KallistiOS ##version##
   Standalone PTX1 texture archives.
   Copyright (C) 2026 Joseph Black
*/
#ifndef __DC_PVR_TEXTURE_ARCHIVE_H
#define __DC_PVR_TEXTURE_ARCHIVE_H

#include <dc/pvr_chunk_texture_asset.h>

__BEGIN_DECLS

/** Synchronous archive-relative reader, compatible with kosdec_afs_read_at.
    Return bytes copied (short reads allowed), zero for EOF or negative on error.
    Do not retain the destination. */
typedef ptrdiff_t (*pvr_txr_archive_reader_t)(void *context, uint64_t offset,
                                             void *dst, size_t bytes);

/** Borrowed, immutable directory. Keep the provider, context and directory
    alive during use. Serialize readers sharing a file cursor. */
typedef struct pvr_txr_archive {
    pvr_txr_archive_reader_t read_at;
    void *context;
    const uint8_t *entries;
    const uint8_t *palettes;
    size_t count;
} pvr_txr_archive_t;

/** Image metadata and optional little-endian ARGB8888 colors borrowed from
    the directory. Only a successful read sets image.data to staging storage. */
typedef struct pvr_txr_archive_entry {
    pvr_chunk_texture_image_t image;
    const uint8_t *colors;
    uint16_t color_count;
    uint8_t bank;
} pvr_txr_archive_entry_t;

/** Read the directory only. bytes is the exact file or member extent.
    NULL or insufficient workspace returns -1 with errno ENOSPC and the
    required size in needed (optional). No allocation or VRAM access.
    All archive functions return 0 on success or -1 with errno set.
    Use disjoint source, workspace, staging and output storage. */
int pvr_txr_archive_open(pvr_txr_archive_t *archive,
                         pvr_txr_archive_reader_t read_at, void *context,
                         size_t bytes, void *workspace, size_t capacity,
                         size_t *needed);

/** Enumerate by ordinal in ascending texture identifier order. */
int pvr_txr_archive_get(const pvr_txr_archive_t *archive, size_t index,
                        pvr_txr_archive_entry_t *entry);

/** Look up a texture identifier without reading the source. */
int pvr_txr_archive_find(const pvr_txr_archive_t *archive, uint16_t id,
                         pvr_txr_archive_entry_t *entry);

/** Read one image by identifier and check its CRC. On error the staging
    contents are unspecified and no entry is published. For asynchronous DMA
    both the staging address and the encoded length must be 32-byte aligned.
    Keep staging immutable through terminal completion. */
int pvr_txr_archive_read(const pvr_txr_archive_t *archive, uint16_t id,
                         void *staging, size_t capacity,
                         pvr_txr_archive_entry_t *entry);

/** Write the entry's colors to its selected global bank. Call only after
    selecting PVR_PAL_ARGB8888 and retiring readers of that bank. This leaves
    the global format unchanged. An entry without a palette returns ENOENT. */
int pvr_txr_archive_apply_palette(const pvr_txr_archive_entry_t *entry);

struct pvr_txr_request;

/** Submit one staged image to a matching bound surface. As with
    pvr_txr_surface_upload_async(), retain the surface and source until
    terminal completion, even on wait timeout. The caller publishes or
    aborts any residency reservation and owns the returned request.
    Indexed VQ mip chains return ENOTSUP. Use pvr_chunk_texture_image_upload()
    with PVR_TXR_TRANSFER_CPU to pad or expand them. */
int pvr_txr_archive_upload_async(const pvr_txr_archive_entry_t *entry,
                                 const pvr_txr_surface_t *surface,
                                 struct pvr_txr_request **request);

__END_DECLS
#endif
