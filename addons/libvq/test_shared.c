#include "vq_shared.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static vq_texture_t make_texture(unsigned width, unsigned height, unsigned k,
                                 bool compact, unsigned pattern) {
    size_t book = compact ? k * 8u : 2048;
    size_t n = width * height / 4;
    unsigned base = compact ? 256 - k : 0;
    uint8_t *data = calloc(book + n, 1);
    assert(data);
    for (unsigned i = 0; i < k; ++i) {
        unsigned j = (i + pattern) % k;
        /* Distinct asymmetric RGB565 records; differing slot order. */
        for (unsigned x = 0; x < 4; ++x) {
            unsigned color = j + x * 0x2000;
            data[8 * i + x * 2] = color & 255;
            data[8 * i + x * 2 + 1] = color >> 8;
        }
    }
    for (size_t i = 0; i < n; ++i)
        data[book + i] = base + ((i * (2 * pattern + 1) + pattern) % k);
    return (vq_texture_t){.data = data, .bytes = book + n, .codebook_bytes = book,
        .width = width, .height = height, .levels = 1, .entries = k,
        .index_base = base, .format = VQ_RGB565};
}

static void check_views(const vq_texture_t *const *inputs, const vq_shared_t *g) {
    assert(vq_shared_validate(g) == 0);
    for (size_t i = 0; i < g->count; ++i) {
        const vq_texture_t *t = inputs[i];
        const vq_shared_view_t *v = &g->views[i];
        ptrdiff_t header = (ptrdiff_t)v->index_offset - 2048;
        assert(v->width == t->width && v->height == t->height);
        assert(v->index_offset == v->declared_entries * 8);
        assert(v->index_offset + v->index_bytes <= g->bytes);
        assert(!(v->index_offset % 32));
        for (size_t j = 0; j < v->index_bytes; ++j) {
            unsigned code = g->data[v->index_offset + j];
            ptrdiff_t p = header + 8 * (int)code;
            unsigned old = t->data[t->codebook_bytes + j] - t->index_base;
            assert(p >= 0 && p < (ptrdiff_t)(g->entries * 8));
            assert(!memcmp(g->data + p, t->data + old * 8, 8));
        }
    }
}

int main(void) {
    vq_texture_t a = make_texture(32,32,64,true,0);
    vq_texture_t b = make_texture(32,32,64,false,1);
    vq_texture_t big = make_texture(128,128,64,true,2);
    vq_shared_t g = {0};
    const vq_texture_t *pair[] = {&a,&b};
    assert(vq_shared_pack_exact(pair, 2, &g) == 0);
    assert(g.entries == 64 && g.bytes == 1024 && g.useful_bytes == 1024);
    assert(g.min_vram_offset == 1536);
    assert(g.views[0].declared_entries == 64 && g.views[0].index_base == 192);
    assert(g.views[1].declared_entries == 96 && g.views[1].index_base == 160);
    check_views(pair, &g);
    vq_shared_view_t view = g.views[1];
    g.views[1] = g.views[0];
    assert(vq_shared_validate(&g) == -EINVAL);
    g.views[1] = view;
    --g.views[1].declared_entries;
    assert(vq_shared_validate(&g) == -EINVAL);
    g.views[1] = view;
    g.bytes -= 32;
    assert(vq_shared_validate(&g) == -EINVAL);
    g.bytes += 32;
    uint8_t code = g.data[view.index_offset];
    /* B's nominal book window reaches A's indices, but must not select them. */
    g.data[view.index_offset] = view.index_base + g.entries;
    assert(vq_shared_validate(&g) == -EINVAL);
    g.data[view.index_offset] = code;
    assert(vq_shared_validate(&g) == 0);
    vq_shared_free(&g);
    const vq_texture_t *many[] = {&big,&a,&b,&a,&b,&a,&b,&a};
    assert(vq_shared_pack_exact(many, 7, &g) == 0);
    assert(g.views[0].index_offset == 2048 && !g.views[0].index_base && g.bytes == 6144);
    check_views(many, &g);
    vq_shared_free(&g);
    assert(vq_shared_pack_exact(many, 8, &g) == -ENOSPC && !g.data && !g.views);
    b.data[2048] = 65;
    assert(vq_shared_pack_exact(pair, 2, &g) == -EINVAL && !g.data && !g.views);

    vq_texture_t tiny = make_texture(8,8,4,true,0);
    const vq_texture_t *padded[] = {&tiny,&tiny};
    assert(vq_shared_pack_exact(padded,2,&g) == 0);
    assert(g.entries == 4 && g.bytes == 96 && g.useful_bytes == 64);
    check_views(padded,&g);
    vq_shared_free(&g);

    vq_texture_t full = make_texture(32,32,256,false,0);
    vq_texture_t disjoint = make_texture(32,32,256,false,0);
    for (unsigned i = 0; i < 256; ++i)
        disjoint.data[i * 8 + 1] ^= 1;
    const vq_texture_t *too_big[] = {&full,&disjoint};
    assert(vq_shared_pack_exact(too_big,2,&g) == -ENOSPC && !g.data && !g.views);
    vq_texture_free(&disjoint);
    vq_texture_free(&full);

    vq_texture_free(&tiny);
    vq_texture_free(&big);
    vq_texture_free(&b);
    vq_texture_free(&a);
    puts("libVQ shared books: exact records, 2 KiB limit, largest-last placement and padded upload passed");
}
