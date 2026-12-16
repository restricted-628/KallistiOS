/* KallistiOS ##version##

   dc/pvr/pvr_chunk_texture_asset.c
   Copyright (C) 2026 Joseph Black
*/

#include <dc/pvr_chunk_model.h>
#include <dc/pvr_texture_archive.h>

#include <errno.h>
#include <stdint.h>
#include <string.h>

enum {
    HEADER_ENTRIES_CRC_OFFSET = 24,
    HEADER_DATA_CRC_OFFSET = 28,
    HEADER_RESERVED_OFFSET = 32,
    HEADER_CRC_OFFSET = 60,
    HEADER_CRC_BYTES = 60,
    ENTRY_RESERVED_OFFSET = 24
};

static const size_t mip_offset_16bpp[] = {
    0x00006, 0x00008, 0x00010, 0x00030, 0x000b0, 0x002b0,
    0x00ab0, 0x02ab0, 0x0aab0, 0x2aab0, 0xaaab0
};

static uint16_t read_le16(const uint8_t *bytes) {
    return (uint16_t)bytes[0] | (uint16_t)((uint16_t)bytes[1] << 8);
}

static uint32_t read_le32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static uint32_t crc32_bytes(const void *data, size_t size) {
    const uint8_t *bytes = data;
    uint32_t crc = UINT32_MAX;
    size_t index;

    for(index = 0; index < size; ++index) {
        unsigned bit;

        crc ^= bytes[index];
        for(bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^
                  (UINT32_C(0xedb88320) &
                   (uint32_t)-(int32_t)(crc & 1u));
    }
    return ~crc;
}

static int power_of_two_dimension(uint32_t value) {
    return value >= 8u && value <= 1024u && !(value & (value - 1u));
}

static uint32_t bits_per_pixel(pvr_txr_surface_format_t format) {
    if(format == PVR_TXR_SURFACE_PAL4BPP)
        return 4u;
    if(format == PVR_TXR_SURFACE_PAL8BPP)
        return 8u;
    return 16u;
}

static uint32_t integer_log2(uint32_t value) {
    uint32_t result = 0;

    while(value > 1u) {
        value >>= 1;
        ++result;
    }
    return result;
}

static int expected_image_size(uint32_t width, uint32_t height,
                               pvr_txr_surface_format_t format,
                               pvr_txr_surface_layout_t layout,
                               int mipmapped, uint16_t codebook_entries,
                               size_t *byte_size) {
    uint32_t bpp;
    size_t top_size;
    size_t data_size;
    size_t codebook_size = 0;

    if(format < PVR_TXR_SURFACE_ARGB1555 ||
       format > PVR_TXR_SURFACE_PAL8BPP ||
       layout < PVR_TXR_SURFACE_TWIDDLED ||
       layout > PVR_TXR_SURFACE_VQ) {
        errno = EILSEQ;
        return -1;
    }
    if(layout == PVR_TXR_SURFACE_STRIDE) {
        if(width < 32u || width > 992u || (width & 31u) ||
           !power_of_two_dimension(height)) {
            errno = EILSEQ;
            return -1;
        }
    }
    else if(!power_of_two_dimension(width) ||
            !power_of_two_dimension(height)) {
        errno = EILSEQ;
        return -1;
    }
    if((format == PVR_TXR_SURFACE_PAL4BPP ||
        format == PVR_TXR_SURFACE_PAL8BPP) &&
       layout != PVR_TXR_SURFACE_TWIDDLED &&
       (layout != PVR_TXR_SURFACE_VQ || mipmapped)) {
        errno = EILSEQ;
        return -1;
    }
    if(layout == PVR_TXR_SURFACE_VQ) {
        if(!codebook_entries || codebook_entries > 256u) {
            errno = EILSEQ;
            return -1;
        }
        codebook_size = (size_t)codebook_entries * 8u;
    }
    else if(codebook_entries) {
        errno = EILSEQ;
        return -1;
    }
    if(mipmapped &&
       (width != height ||
        (layout != PVR_TXR_SURFACE_TWIDDLED &&
         layout != PVR_TXR_SURFACE_VQ))) {
        errno = EILSEQ;
        return -1;
    }

    bpp = bits_per_pixel(format);
    top_size = ((size_t)width * height * bpp + 7u) / 8u;
    if(layout == PVR_TXR_SURFACE_VQ)
        top_size = ((size_t)width * height * bpp + 63u) / 64u;
    data_size = top_size;
    if(mipmapped) {
        size_t offset = mip_offset_16bpp[integer_log2(width)];

        if(layout == PVR_TXR_SURFACE_VQ)
            offset /= 8u;
        else if(format == PVR_TXR_SURFACE_PAL4BPP)
            offset /= 4u;
        else if(format == PVR_TXR_SURFACE_PAL8BPP)
            offset /= 2u;
        data_size += offset;
    }
    *byte_size = codebook_size + data_size;
    return 0;
}

static bool valid_layout(const uint8_t *encoded) {
    uint16_t flags = read_le16(encoded + 8);
    size_t size;

    return !(flags & ~PVR_CHUNK_TEXTURE_IMAGE_MIPMAPPED) &&
           expected_image_size(read_le16(encoded + 4), read_le16(encoded + 6),
                               encoded[2], encoded[3],
                               flags & PVR_CHUNK_TEXTURE_IMAGE_MIPMAPPED,
                               read_le16(encoded + 10), &size) == 0 &&
           size == read_le32(encoded + 16);
}

/* Both views admit the immutable table before any lookups. */
static void decode_entry(const uint8_t *encoded, pvr_chunk_texture_image_t *image) {
    *image = (pvr_chunk_texture_image_t){
        .identifier = read_le16(encoded),
        .format = (pvr_txr_surface_format_t)encoded[2],
        .layout = (pvr_txr_surface_layout_t)encoded[3],
        .width = read_le16(encoded + 4),
        .height = read_le16(encoded + 6),
        .mipmapped = (read_le16(encoded + 8) & PVR_CHUNK_TEXTURE_IMAGE_MIPMAPPED) != 0,
        .codebook_entries = read_le16(encoded + 10),
        .data_size = read_le32(encoded + 16)
    };
}

static void entry_at(const pvr_chunk_texture_section_view_t *view,
                     size_t index, pvr_chunk_texture_image_t *image) {
    const uint8_t *encoded = (const uint8_t *)view->entries +
        index * PVR_CHUNK_TEXTURE_SECTION_ENTRY_BYTES;

    decode_entry(encoded, image);
    image->data = (const uint8_t *)view->data + read_le32(encoded + 12);
}

static int checked_view(const pvr_chunk_texture_section_view_t *view,
                        pvr_chunk_texture_section_view_t *checked) {
    if(!view || !checked || !view->data) {
        errno = EINVAL;
        return -1;
    }
    return pvr_chunk_texture_section_open(view->data, view->size, checked);
}

static int check_header(const uint8_t *bytes, size_t size,
                        uint32_t *count, uint32_t *start) {
    uint32_t file_bytes, entry_count, data_offset;
    size_t entries_bytes;

    if(size < PVR_CHUNK_TEXTURE_SECTION_HEADER_BYTES ||
       read_le32(bytes) != PVR_CHUNK_TEXTURE_SECTION_MAGIC ||
       read_le16(bytes + 4) != PVR_CHUNK_TEXTURE_SECTION_VERSION ||
       read_le16(bytes + 6) != PVR_CHUNK_TEXTURE_SECTION_HEADER_BYTES ||
       read_le16(bytes + 16) != PVR_CHUNK_TEXTURE_SECTION_ENTRY_BYTES ||
       read_le16(bytes + 18) ||
       memcmp(bytes + HEADER_RESERVED_OFFSET,
              (const uint8_t[HEADER_CRC_OFFSET - HEADER_RESERVED_OFFSET]){0},
              HEADER_CRC_OFFSET - HEADER_RESERVED_OFFSET) ||
       read_le32(bytes + HEADER_CRC_OFFSET) !=
           crc32_bytes(bytes, HEADER_CRC_BYTES)) {
        errno = EILSEQ;
        return -1;
    }

    file_bytes = read_le32(bytes + 8);
    entry_count = read_le32(bytes + 12);
    data_offset = read_le32(bytes + 20);
    if(file_bytes != size || !entry_count ||
       entry_count > PVR_CHUNK_TEXTURE_IDENTIFIER_MAX + 1u) {
        errno = EILSEQ;
        return -1;
    }
    entries_bytes = (size_t)entry_count *
                    PVR_CHUNK_TEXTURE_SECTION_ENTRY_BYTES;
    if(data_offset < PVR_CHUNK_TEXTURE_SECTION_HEADER_BYTES ||
       entries_bytes > data_offset - PVR_CHUNK_TEXTURE_SECTION_HEADER_BYTES ||
       (data_offset & 31u) || data_offset >= file_bytes) {
        errno = EILSEQ;
        return -1;
    }
    *count = entry_count;
    *start = data_offset;
    return 0;
}

/* A streamed archive checks the selected image when its bytes arrive. */
static int check_entries(const uint8_t *entries, uint32_t entry_count,
                         uint32_t data_offset, uint32_t file_bytes,
                         const uint8_t *bytes) {
    size_t previous_end = data_offset;
    uint16_t previous_identifier = 0;

    for(size_t index = 0; index < entry_count; ++index) {
        const uint8_t *encoded = entries +
            index * PVR_CHUNK_TEXTURE_SECTION_ENTRY_BYTES;
        uint16_t identifier = read_le16(encoded);
        uint32_t offset = read_le32(encoded + 12);
        uint32_t byte_count = read_le32(encoded + 16);

        if(identifier > PVR_CHUNK_TEXTURE_IDENTIFIER_MAX ||
           (index && identifier <= previous_identifier) ||
           memcmp(encoded + ENTRY_RESERVED_OFFSET,
                  (const uint8_t[PVR_CHUNK_TEXTURE_SECTION_ENTRY_BYTES -
                                 ENTRY_RESERVED_OFFSET]){0},
                  PVR_CHUNK_TEXTURE_SECTION_ENTRY_BYTES -
                      ENTRY_RESERVED_OFFSET) ||
           !byte_count || (offset & 31u) || offset < previous_end ||
           offset > file_bytes ||
           byte_count > file_bytes - offset ||
           (bytes && read_le32(encoded + 20) !=
                     crc32_bytes(bytes + offset, byte_count)) ||
           !valid_layout(encoded)) {
            errno = EILSEQ;
            return -1;
        }
        previous_identifier = identifier;
        previous_end = (size_t)offset + byte_count;
    }
    return 0;
}

int pvr_chunk_texture_section_open(
        const void *data, size_t size,
        pvr_chunk_texture_section_view_t *view) {
    const uint8_t *bytes = data;
    uint32_t count, start;

    if(!data || !view) {
        errno = EINVAL;
        return -1;
    }
    if(check_header(bytes, size, &count, &start) < 0)
        return -1;
    const uint8_t *entries = bytes + PVR_CHUNK_TEXTURE_SECTION_HEADER_BYTES;
    if(read_le32(bytes + HEADER_ENTRIES_CRC_OFFSET) !=
           crc32_bytes(entries, count * PVR_CHUNK_TEXTURE_SECTION_ENTRY_BYTES) ||
       read_le32(bytes + HEADER_DATA_CRC_OFFSET) !=
           crc32_bytes(bytes + start, size - start)) {
        errno = EILSEQ;
        return -1;
    }
    if(check_entries(entries, count, start, size, bytes) < 0)
        return -1;
    *view = (pvr_chunk_texture_section_view_t){
        .data = data, .size = size, .entries = entries,
        .entry_count = count, .version = PVR_CHUNK_TEXTURE_SECTION_VERSION
    };
    return 0;
}

int pvr_chunk_texture_section_entry_get(
        const pvr_chunk_texture_section_view_t *view, size_t index,
        pvr_chunk_texture_image_t *image) {
    pvr_chunk_texture_section_view_t checked;

    if(image)
        memset(image, 0, sizeof(*image));
    if(!image) {
        errno = EINVAL;
        return -1;
    }
    if(checked_view(view, &checked) < 0)
        return -1;
    if(index >= checked.entry_count) {
        errno = ENOENT;
        return -1;
    }
    entry_at(&checked, index, image);
    return 0;
}

static size_t find_index(const uint8_t *entries, size_t count, uint16_t identifier) {
    size_t lower = 0, upper = count;

    while(lower < upper) {
        size_t middle = lower + (upper - lower) / 2u;
        const uint8_t *encoded = entries +
            middle * PVR_CHUNK_TEXTURE_SECTION_ENTRY_BYTES;

        if(read_le16(encoded) < identifier)
            lower = middle + 1u;
        else
            upper = middle;
    }
    if(lower < count && read_le16(entries +
            lower * PVR_CHUNK_TEXTURE_SECTION_ENTRY_BYTES) == identifier)
        return lower;
    return count;
}

int pvr_chunk_texture_section_find(
        const pvr_chunk_texture_section_view_t *view, uint16_t identifier,
        pvr_chunk_texture_image_t *image) {
    pvr_chunk_texture_section_view_t checked;
    size_t index;

    if(image)
        memset(image, 0, sizeof(*image));
    if(!image) {
        errno = EINVAL;
        return -1;
    }
    if(identifier > PVR_CHUNK_TEXTURE_IDENTIFIER_MAX) {
        errno = ERANGE;
        return -1;
    }
    if(checked_view(view, &checked) < 0)
        return -1;
    index = find_index(checked.entries, checked.entry_count, identifier);
    if(index == checked.entry_count) {
        errno = ENOENT;
        return -1;
    }
    entry_at(&checked, index, image);
    return 0;
}

static int read_exact(pvr_txr_archive_reader_t reader, void *context,
                      uint32_t offset, uint8_t *dst, size_t size) {
    while(size) {
        ptrdiff_t n = reader(context, offset, dst, size);
        if(n <= 0 || (size_t)n > size) {
            errno = EIO;
            return -1;
        }
        dst += n;
        offset += n;
        size -= n;
    }
    return 0;
}

/* Optional PAL1 directory between the PTX1 table and first data byte.
   One descriptor per texture, followed by tightly packed ARGB8888 colors. */
static bool valid_palettes(const uint8_t *block, size_t size,
                           const uint8_t *entries, size_t count) {
    size_t next = 8 + 8 * count;

    if(size < next || memcmp(block, "PAL1", 4) ||
       read_le32(block + 4) != crc32_bytes(block + 8, size - 8))
        return false;
    for(size_t i = 0; i < count; ++i) {
        const uint8_t *p = block + 8 + 8 * i;
        uint8_t format = entries[i * PVR_CHUNK_TEXTURE_SECTION_ENTRY_BYTES + 2];
        size_t colors = read_le16(p + 4);
        unsigned limit = format == PVR_TXR_SURFACE_PAL4BPP ? 16 :
                         format == PVR_TXR_SURFACE_PAL8BPP ? 256 : 0;
        if(!limit) {
            if(read_le32(p) || read_le32(p + 4))
                return false;
            continue;
        }
        if(!colors || colors > limit || p[6] >= 1024 / limit || p[7] ||
           read_le32(p) != next || colors * 4 > size - next)
            return false;
        next += colors * 4;
    }
    return size - next < 32 && !memcmp(block + next, (uint8_t[32]){0}, size - next);
}

int pvr_txr_archive_open(pvr_txr_archive_t *archive,
                         pvr_txr_archive_reader_t read_at, void *context,
                         size_t bytes, void *workspace, size_t capacity,
                         size_t *needed) {
    uint8_t header[PVR_CHUNK_TEXTURE_SECTION_HEADER_BYTES];
    uint32_t count, start;

    if(!archive || !read_at) {
        errno = EINVAL;
        return -1;
    }
    if(bytes < sizeof(header)) {
        errno = EILSEQ;
        return -1;
    }
    if(read_exact(read_at, context, 0, header, sizeof(header)) < 0 ||
       check_header(header, bytes, &count, &start) < 0)
        return -1;

    size_t table = count * PVR_CHUNK_TEXTURE_SECTION_ENTRY_BYTES;
    size_t size = start - sizeof(header);
    size_t extra = size - table;
    if(extra > 8 + count * (8 + 256 * 4) + 31) {
        errno = EILSEQ;
        return -1;
    }
    if(needed)
        *needed = size;
    if(!workspace || size > capacity) {
        errno = ENOSPC;
        return -1;
    }
    if(read_exact(read_at, context, sizeof(header), workspace, size) < 0)
        return -1;
    const uint8_t *palettes = extra ? (uint8_t *)workspace + table : NULL;
    if(read_le32(header + HEADER_ENTRIES_CRC_OFFSET) !=
           crc32_bytes(workspace, table) ||
       check_entries(workspace, count, start, bytes, NULL) < 0 ||
       (extra && !valid_palettes(palettes, extra, workspace, count))) {
        errno = EILSEQ;
        return -1;
    }
    *archive = (pvr_txr_archive_t){
        .read_at = read_at, .context = context, .entries = workspace,
        .palettes = palettes, .count = count
    };
    return 0;
}

static int archive_entry(const pvr_txr_archive_t *archive, size_t index,
                         pvr_txr_archive_entry_t *entry, void *staging,
                         size_t capacity) {
    pvr_txr_archive_entry_t result = {0};
    if(index >= archive->count) {
        errno = ENOENT;
        return -1;
    }
    const uint8_t *row = archive->entries +
        index * PVR_CHUNK_TEXTURE_SECTION_ENTRY_BYTES;
    decode_entry(row, &result.image);
    if(archive->palettes) {
        const uint8_t *p = archive->palettes + 8 + index * 8;
        result.color_count = read_le16(p + 4);
        result.bank = p[6];
        if(result.color_count)
            result.colors = archive->palettes + read_le32(p);
    }
    if(staging) {
        size_t bytes = result.image.data_size;
        if(capacity < bytes) {
            errno = ENOSPC;
            return -1;
        }
        if(read_exact(archive->read_at, archive->context, read_le32(row + 12),
                      staging, bytes) < 0)
            return -1;
        if(crc32_bytes(staging, bytes) != read_le32(row + 20)) {
            errno = EILSEQ;
            return -1;
        }
        result.image.data = staging;
    }
    *entry = result;
    return 0;
}

int pvr_txr_archive_get(const pvr_txr_archive_t *archive, size_t index,
                        pvr_txr_archive_entry_t *entry) {
    if(!archive || !archive->entries || !entry) {
        errno = EINVAL;
        return -1;
    }
    return archive_entry(archive, index, entry, NULL, 0);
}

static int archive_lookup(const pvr_txr_archive_t *archive, uint16_t id,
                          pvr_txr_archive_entry_t *entry, void *staging,
                          size_t capacity) {
    if(!archive || !archive->entries || !archive->read_at || !entry) {
        errno = EINVAL;
        return -1;
    }
    size_t i = find_index(archive->entries, archive->count, id);
    return archive_entry(archive, i, entry, staging, capacity);
}

int pvr_txr_archive_find(const pvr_txr_archive_t *archive, uint16_t id,
                         pvr_txr_archive_entry_t *entry) {
    return archive_lookup(archive, id, entry, NULL, 0);
}

int pvr_txr_archive_read(const pvr_txr_archive_t *archive, uint16_t id,
                         void *staging, size_t capacity,
                         pvr_txr_archive_entry_t *entry) {
    if(!staging) {
        errno = EINVAL;
        return -1;
    }
    return archive_lookup(archive, id, entry, staging, capacity);
}
