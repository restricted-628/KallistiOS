/* Standalone 12-byte PowerVR VQF file header and compact VRAM payload. */
#include "vq_encode.h"

#include <errno.h>
#include <string.h>

static const unsigned widths[] = {32, 64, 128, 256, 8, 16, 512, 1024};

static int width_field(unsigned w) {
    for (unsigned i = 0; i < sizeof(widths)/sizeof(widths[0]); ++i)
        if (w == widths[i])
            return i;
    return -1;
}

int vq_vqf_size(unsigned width, vq_format_t format, bool mips,
                unsigned requested, size_t *bytes, unsigned *entries) {
    if ((unsigned)format > VQ_YUV422 || width_field(width) < 0 ||
        !requested || requested > 256 || !bytes || !entries)
        return -EINVAL;
    unsigned k = 8;
    while (k < requested)
        k *= 2;
    size_t indices = width * width / 4;
    if (mips) {
        indices += 1;
        for (unsigned w = width / 2; w >= 2; w /= 2)
            indices += w * w / 4;
    }
    *bytes = 12 + k * 8 + indices;
    *entries = k;
    return 0;
}

int vq_vqf_write(const vq_texture_t *t, bool alpha, void *dst, size_t capacity) {
    size_t size;
    unsigned k;
    if (!t || !t->data || !dst || t->strided || !t->levels ||
        t->width != t->height ||
        vq_vqf_size(t->width, t->format, t->levels > 1, t->entries, &size, &k) ||
        t->entries != k)
        return -EINVAL;
    if (t->levels > 11 || (t->levels > 1 && (1u << (t->levels - 1)) != t->width))
        return -EINVAL;
    if (capacity < size)
        return -ENOSPC;
    unsigned bias = 256 - k;
    if (!(t->index_base == 0 && t->codebook_bytes == 2048) &&
        !(t->index_base == bias && t->codebook_bytes == k * 8u))
        return -EINVAL;
    size_t n = size - 12 - k * 8u;
    if (t->bytes != t->codebook_bytes + n)
        return -EINVAL;
    const uint8_t *indices = t->data + t->codebook_bytes;
    for (size_t i = 0; i < n; ++i)
        if ((unsigned)indices[i] < t->index_base ||
            (unsigned)indices[i] >= t->index_base + k)
            return -EINVAL;
    unsigned mode = t->format == VQ_ARGB1555 ? (alpha ? 8 : 6) :
        t->format == VQ_RGB565 ? 7 : t->format == VQ_ARGB4444 ? 9 : 10;
    unsigned count_field = 0;
    for (unsigned i = 8; i < k; i *= 2)
        ++count_field;
    bool yuv_tail = t->format == VQ_YUV422 && t->levels > 1;
    unsigned tail = yuv_tail ? indices[0] - t->index_base : k - 1;
    uint8_t header[12] = {'P', 'V', mode + (t->levels > 1 ? 64 : 0),
        width_field(t->width), 0, count_field};
    uint8_t *out = dst;
    memcpy(out, header, sizeof(header));
    const uint8_t *book = t->data;
    for (unsigned i = 0; i < k; ++i) {
        unsigned src = i == tail ? k - 1 : i == k - 1 ? tail : i;
        memcpy(out + 12 + i * 8, book + src * 8, 8);
    }
    for (size_t i = 0; i < n; ++i) {
        unsigned j = indices[i] - t->index_base;
        out[12 + k * 8 + i] = bias + (j == tail ? k - 1 : j == k - 1 ? tail : j);
    }
    return 0;
}
