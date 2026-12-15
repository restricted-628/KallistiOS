#include "vq_shared.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

enum { WINDOW = 2048, ALIGN = 32, RECORD = 8, MAX_VIEWS = WINDOW / ALIGN };

static size_t align_slot(size_t n) {
    return (n + ALIGN - 1) & ~(size_t)(ALIGN - 1);
}

static bool valid_dim(unsigned d) {
    return d >= 8 && d <= 1024 && !(d & (d - 1));
}

static bool valid_input(const vq_texture_t *t) {
    if (!t || !t->data || t->format != VQ_RGB565 || t->strided ||
        t->levels != 1 || !t->entries || t->entries > 256 ||
        !valid_dim(t->width) || !valid_dim(t->height))
        return false;
    return ((t->codebook_bytes == WINDOW && !t->index_base) ||
            (t->codebook_bytes == RECORD * t->entries &&
             t->index_base == 256 - t->entries)) &&
        t->bytes == t->codebook_bytes + t->width * t->height / 4;
}

void vq_shared_free(vq_shared_t *group) {
    if (group) {
        free(group->data);
        free(group->views);
        *group = (vq_shared_t){0};
    }
}

int vq_shared_validate(const vq_shared_t *g) {
    if (!g || !g->data || !g->views || !g->entries || g->entries > 256 ||
        g->count < 2 || g->count > MAX_VIEWS || g->bytes % ALIGN)
        return -EINVAL;
    size_t book = align_slot(g->entries * RECORD), used = book;
    size_t useful = g->entries * RECORD;
    if (g->bytes < book || g->min_vram_offset != WINDOW - book)
        return -EINVAL;
    for (size_t i = 0; i < g->count; ++i) {
        const vq_shared_view_t *v = &g->views[i];
        if (!valid_dim(v->width) || !valid_dim(v->height) ||
            v->index_bytes != v->width * v->height / 4 ||
            v->index_offset < book || v->index_offset > WINDOW ||
            v->index_offset % ALIGN || v->index_offset > g->bytes ||
            align_slot(v->index_bytes) > g->bytes - v->index_offset ||
            v->declared_entries != v->index_offset / RECORD ||
            v->index_base != 256 - v->declared_entries)
            return -EINVAL;
        for (size_t j = 0; j < i; ++j) {
            const vq_shared_view_t *b = &g->views[j];
            if (v->index_offset < b->index_offset + align_slot(b->index_bytes) &&
                b->index_offset < v->index_offset + align_slot(v->index_bytes))
                return -EINVAL;
        }
        const uint8_t *map = g->data + v->index_offset;
        for (size_t j = 0; j < v->index_bytes; ++j)
            if (map[j] < v->index_base || map[j] >= v->index_base + g->entries)
                return -EINVAL;
        used += align_slot(v->index_bytes);
        useful += v->index_bytes;
    }
    return used == g->bytes && useful == g->useful_bytes ? 0 : -EINVAL;
}

int vq_shared_pack_exact(const vq_texture_t *const *textures, size_t count,
                         vq_shared_t *out) {
    if (!out || !textures || count < 2)
        return -EINVAL;
    if (count > MAX_VIEWS)
        return -ENOSPC;
    uint8_t book[WINDOW], remap[MAX_VIEWS][256];
    vq_shared_view_t views[MAX_VIEWS] = {0};
    unsigned entries = 0;
    size_t last = 0, index_total = 0;
    for (size_t i = 0; i < count; ++i) {
        const vq_texture_t *t = textures[i];
        if (!valid_input(t))
            return -EINVAL;
        const uint8_t *map = t->data + t->codebook_bytes;
        size_t n = t->width * t->height / 4;
        views[i] = (vq_shared_view_t){.width = t->width, .height = t->height, .index_bytes = n};
        if (align_slot(n) >= align_slot(views[last].index_bytes))
            last = i;
        index_total += n;
        bool seen[256] = {0};
        for (size_t j = 0; j < n; ++j) {
            unsigned k = map[j];
            if (k < t->index_base || k >= t->index_base + t->entries)
                return -EINVAL;
            if (seen[k])
                continue;
            seen[k] = true;
            const uint8_t *record = t->data + (k - t->index_base) * RECORD;
            unsigned d = 0;
            while (d < entries && memcmp(book + d * RECORD, record, RECORD))
                ++d;
            if (d == entries) {
                if (entries == 256)
                    return -ENOSPC;
                memcpy(book + entries++ * RECORD, record, RECORD);
            }
            remap[i][k] = d;
        }
    }

    size_t first = align_slot(entries * RECORD), next = first;
    for (size_t i = 0; i < count; ++i) {
        if (i == last)
            continue;
        views[i].index_offset = next;
        next += align_slot(views[i].index_bytes);
    }
    if (next > WINDOW)
        return -ENOSPC;
    views[last].index_offset = next;
    size_t total = next + align_slot(views[last].index_bytes);
    uint8_t *data = calloc(total, 1);
    vq_shared_view_t *copy = malloc(count * sizeof(*copy));
    if (!data || !copy) {
        free(data); free(copy);
        return -ENOMEM;
    }
    memcpy(data, book, entries * RECORD);
    for (size_t i = 0; i < count; ++i) {
        const vq_texture_t *t = textures[i];
        vq_shared_view_t *v = &views[i];
        v->declared_entries = v->index_offset / RECORD;
        v->index_base = 256 - v->declared_entries;
        const uint8_t *map = t->data + t->codebook_bytes;
        for (size_t j = 0; j < v->index_bytes; ++j)
            data[v->index_offset + j] = v->index_base + remap[i][map[j]];
    }
    memcpy(copy, views, count * sizeof(*copy));
    *out = (vq_shared_t){.data = data, .bytes = total,
        .useful_bytes = entries * RECORD + index_total,
        .min_vram_offset = WINDOW - first, .entries = entries,
        .views = copy, .count = count};
    return 0;
}
