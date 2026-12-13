/* Copyright (C) 2026 Joseph Black */
#include "picture.h"
#include <string.h>
#ifdef __sh__
#include <sh4zam/shz_mem.h>
#endif

#define BAD KOSDEC_TM2X_INVALID
#define UNSUP KOSDEC_TM2X_UNSUPPORTED
#define OK KOSDEC_TM2X_OK

typedef struct {
    kosdec_tm2x_t *ctx;
    const uint8_t *data, *end, *book, *symbol;
    unsigned left, radix, tile, rows, inter;
    unsigned shapes[2], count[2];
    const int16_t *table[2];
    uint8_t mask[4], mode[25];
    int16_t delta[2][256];
} picture_t;

size_t kosdec_tm2x_bytes(unsigned w, unsigned h) {
    if(!w || !h || ((w | h) & 7) || w > 2048 || h > 2048)
        return 0;
    return (size_t)w * h * 2;
}

enum kosdec_tm2x_result kosdec_tm2x_init(kosdec_tm2x_t *c, unsigned w,
        unsigned h, void *a, void *b, size_t capacity) {
    return kosdec_tm2x_init_pitched(c, w, h, 2*w, a, b, capacity);
}

enum kosdec_tm2x_result kosdec_tm2x_init_pitched(kosdec_tm2x_t *c, unsigned w,
        unsigned h, unsigned pitch, void *a, void *b, size_t capacity) {
    if(!c || !a || !b || !kosdec_tm2x_bytes(w, h) ||
       pitch < 2*w || pitch > UINT32_MAX / h)
        return BAD;
    size_t n = (size_t)pitch * h;
    if(capacity < n)
        return KOSDEC_TM2X_NO_SPACE;
    uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    if((x > y ? x - y : y - x) < n)
        return BAD;
    *c = (kosdec_tm2x_t){ .width = w, .height = h, .pitch = pitch,
                          .surface = { a, b }, .active = 2 };
    return OK;
}

static uint32_t big(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 |
           (uint32_t)p[2] << 8 | p[3];
}

/* The metadata mask restarts at each record, not each field. */
static unsigned field(const picture_t *f, const uint8_t *p, unsigned i) {
    return p[i] ^ f->mask[i & 3];
}

static int word(const picture_t *f, const uint8_t *p, unsigned i) {
    unsigned v = field(f, p, i) * 256 + field(f, p, i + 1);
    return v < 32768 ? (int)v : (int)v - 65536;
}

static int dictionary(picture_t *f, const uint8_t *p, size_t n) {
    if(n < 8 || n - 8 != (size_t)(256 * p[3] + p[4]) ||
       p[0] < 2 || p[5] != 1 || p[6] || !p[7] || p[7] > 8)
        return BAD;
    f->book = p;
    f->radix = p[0];
    unsigned cursor = 8;
    for(unsigned i = 0; i < 256; ++i) {
        if(cursor >= n)
            return BAD;
        unsigned len = p[cursor++];
        if(len > p[7] || cursor + len > n)
            return BAD;
        f->ctx->codes[i].offset = cursor;
        f->ctx->codes[i].length = len;
        cursor += len;
    }
    return cursor == n ? OK : BAD;
}

static int patterns(picture_t *f, const uint8_t *p, size_t n) {
    if(n < 4)
        return BAD;
    unsigned span = field(f, p, 0), rows = field(f, p, 1);
    unsigned bank = span == 8;
    if((span != 4 && span != 8) || !rows || rows > 32 || f->shapes[bank])
        return BAD;
    unsigned entries = rows * (span - 1);
    if(n != 4 + entries * 2 || word(f, p, 2) != (int)entries)
        return BAD;
    f->shapes[bank] = rows;
    unsigned pos = 4;
    for(unsigned i = 0; i < rows; ++i) {
        int16_t *shape = f->ctx->shape[bank][i];
        shape[0] = 0;
        for(unsigned j = 1; j < span; ++j, pos += 2) {
            int v = shape[j - 1] + word(f, p, pos);
            if(v < INT16_MIN || v > INT16_MAX)
                return BAD;
            shape[j] = v;
        }
    }
    return OK;
}

static int parse(picture_t *f, const uint8_t *p, size_t size) {
    if(size < 12 || big(p) != 0xa0000106)
        return BAD;
    uint32_t length = big(p + 8);
    if(!length || length > size - 12 || big(p + 4) != length + 4)
        return BAD;
    f->data = p + 12;
    f->end = f->data + length;
    uint32_t seed = length;
    for(int i = 0; i < 3; ++i) {
        unsigned parity = seed ^ (seed >> 1) ^ (seed >> 21) ^ (seed >> 31);
        seed = seed * 2 + (1 - (parity & 1));
    }
    for(unsigned i = 0; i < 4; ++i)
        f->mask[i] = seed >> (24 - 8*i);
    size -= 12 + length;
    p = f->end;
    memset(f->mode, 255, sizeof(f->mode));
    unsigned initialized = 0;
    while(size) {
        if(size < 8 || big(p) >> 8 != 0xa00001)
            return BAD;
        unsigned id = p[3];
        size_t n = big(p + 4);
        p += 8;
        size -= 8;
        if(n > size || !n)
            return BAD;
        unsigned a = field(f, p, 0);
        if(!initialized && id != 0x15)
            return UNSUP;
        switch(id) {
            case 0x15: {
                if(initialized || n < 18 || word(f, p, 0) != (int)f->ctx->height ||
                   word(f, p, 2) != (int)f->ctx->width)
                    return BAD;
                unsigned len = field(f, p, 11);
                if(n < 18 + len || n != 18 + len + field(f, p, 13 + len))
                    return BAD;
                f->inter = field(f, p, 8);
                if(f->inter != 0 && f->inter != 2)
                    return UNSUP;
                if(f->inter && f->ctx->active > 1)
                    return KOSDEC_TM2X_NEED_KEY;
                initialized = 1;
                break;
            }
            case 9:
                if(n != 3 || f->tile || a != 8 || !field(f, p, 1) ||
                   !field(f, p, 2))
                    return BAD;
                f->tile = field(f, p, 1);
                f->rows = field(f, p, 2);
                break;
            case 2:
                if(n < 4 || a > 1 || f->table[a] || n != 2 + 2 * field(f, p, 1))
                    return BAD;
                f->table[a] = f->delta[a];
                f->count[a] = field(f, p, 1);
                for(unsigned i = 0; i < f->count[a]; ++i)
                    f->delta[a][i] = word(f, p, 2 + 2*i);
                break;
            case 0x12:
                if(patterns(f, p, n))
                    return BAD;
                break;
            case 11: {
                if(n != 4 || a >= 25 || field(f, p, 1) || field(f, p, 2) != 1)
                    return UNSUP;
                unsigned i = field(f, p, 3);
                if(i >= 25 || f->mode[i] != 255)
                    return BAD;
                f->mode[i] = a;
                break;
            }
            case 10:
                if(f->book || dictionary(f, p, n))
                    return BAD;
                break;
            default:
                return UNSUP;
        }
        size -= n;
        p += n;
    }
    if(!f->tile || !f->book)
        return BAD;
    for(unsigned i = 0; i < 2; ++i) {
        if(!f->table[i]) {
            if(!f->inter || !f->ctx->count[i])
                return KOSDEC_TM2X_NEED_KEY;
            f->count[i] = f->ctx->count[i];
            f->table[i] = f->ctx->delta[i];
        }
    }
    return OK;
}

static inline unsigned token(picture_t *f) {
    if(!f->left) {
        if(f->data == f->end)
            return 256;
        unsigned k = *f->data++;
        f->left = f->ctx->codes[k].length;
        if(!f->left)
            return 256;
        f->symbol = f->book + f->ctx->codes[k].offset;
    }
    --f->left;
    return *f->symbol++;
}

static int displacement(picture_t *f, int *out) {
    unsigned value = token(f), digits = 0;
    while(value == f->radix - 1) {
        if(++digits > 15)
            return BAD;
        value = token(f);
    }
    if(value >= f->radix)
        return BAD;
    while(digits--) {
        unsigned digit = token(f);
        if(digit >= f->radix || (value = value * f->radix + digit) > 65535)
            return BAD;
    }
    *out = (int)(value >> 1) ^ -(int)(value & 1);
    return OK;
}

/* Sampling periods, in pixels and lines. The last three modes also code
   horizontal and vertical luma contours. Mode zero copies a reference. */
typedef struct { uint8_t ys, yr, cs, cr; } grid_t;
static const grid_t grid[25] = {
    {0},       {1,1,2,1}, {1,1,2,2}, {1,1,4,4}, {2,1,4,4},
    {1,2,4,4}, {2,2,4,4}, {4,2,4,4}, {2,4,4,4}, {4,4,4,4},
    {4,8,8,8}, {8,4,8,8}, {8,8,8,8}, {1,1,2,4}, {1,1,4,2},
    {1,2,2,4}, {2,1,4,2}, {2,4,4,8}, {4,2,8,4}, {4,4,8,8},
    {1,1,8,8}, {2,2,8,8}, {4,4,4,4}, {4,4,8,8}, {8,8,8,8}
};

static int headers(picture_t *f, unsigned x, unsigned y, unsigned n, int top) {
    kosdec_tm2x_t *c = f->ctx;
    int dx = 0, dy = -1;
    int right = (int)(x + n*8);
    unsigned prior = 0, run = 0, period = 0;
    for(unsigned i = 0; i < n; i++, x += 8) {
        unsigned k = token(f), kind = token(f);
        if(k >= 25 || f->mode[k] == 255 || kind > 2)
            return BAD;
        if(kind) {
            if(displacement(f, &dx) || displacement(f, &dy))
                return BAD;
            prior = kind == 2;
            if(!prior)
                --dy;
        }
        int sx = (int)x + dx, sy = (int)y + dy;
        if((dx & 1) || sx < 0 || sx + 8 > (int)c->width || sy < -1 ||
           sy + 8 > (int)c->height || (!prior && dy >= 0) ||
           (prior && !f->inter) || (!prior && sy + 8 > top && sx + 8 > right))
            return BAD;
        unsigned mode = f->mode[k];
        c->blocks[i].mode = mode;
        c->blocks[i].previous = prior;
        c->blocks[i].dx = dx;
        c->blocks[i].dy = dy;
        /* A mode-zero reference can copy every row. Plain subsampled
           modes copy only between coded rows of the same period. */
        unsigned step = 0;
        if(!mode)
            step = prior;
        else if(mode < 22 && grid[mode].yr > 1)
            step = grid[mode].yr;
        if(step) {
            if(!i || step != period || prior != c->blocks[i-1].previous ||
               dx != c->blocks[i-1].dx || dy != c->blocks[i-1].dy)
                run = 0;
            c->blocks[i-run].copies = run + 1;
            ++run;
        }
        period = step;
    }
    return OK;
}

/* One 8-pixel predictor. On SH-4, a known alignment turns this into
   four word copies instead of calling memcpy for every repeated row.
   The public decoder also accepts byte-aligned surfaces and odd pitches. */
static inline void copy_row(uint8_t *out, const uint8_t *src) {
    if(!(((uintptr_t)out | (uintptr_t)src) & 3)) {
        memcpy(__builtin_assume_aligned(out, 4), __builtin_assume_aligned(src, 4), 16);
        return;
    }
    memcpy(out, src, 16);
}

/* UYVY prediction is relative to the selected source row. Accumulators
   run horizontally, contours modify only the samples inside one cell. */
static int line(picture_t *f, unsigned i, unsigned row, uint8_t *out,
                const uint8_t *src, int *acc) {
    kosdec_tm2x_t *c = f->ctx;
    unsigned m = c->blocks[i].mode;
    if(!m) {
        copy_row(out, src);
        acc[0] = acc[1] = acc[2] = 0;
        return OK;
    }
    grid_t g = grid[m];
    unsigned ystep = row & (g.yr - 1), chroma = !(row & (g.cr - 1));
    if(!chroma)
        acc[0] = acc[2] = 0;
    if(ystep) {
        /* Only contours remain here. Plain repeats were copied as a run. */
        copy_row(out, src);
        for(unsigned x = 0; x < 8; x += g.ys) {
            unsigned v = c->blocks[i].vertical[x != 0];
            const int16_t *s = c->shape[g.ys == 8][v];
            acc[1] = s[ystep] - s[ystep - 1];
            for(unsigned j = x; j < x + g.ys; ++j)
                out[2*j+1] += acc[1];
        }
        return OK;
    }
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    /* Plain subsampled cells share each luma value across a whole
       number of UYVY pairs. Preserve predictor chroma on luma-only rows. */
    if(m < 22 && g.ys >= 2 && !(((uintptr_t)out | (uintptr_t)src) & 3)) {
        uint32_t uv = 0;
        for(unsigned x = 0; x < 8; x += g.ys) {
            if(chroma && !(x & (g.cs - 1))) {
                unsigned u = token(f), v = token(f);
                if(u >= f->count[1] || v >= f->count[1])
                    return BAD;
                acc[0] += f->table[1][u];
                acc[2] += f->table[1][v];
                uv = (uint8_t)(src[2*x] + acc[0]) |
                    (uint32_t)(uint8_t)(src[2*x+2] + acc[2]) << 16;
            }
            unsigned code = token(f);
            if(code >= f->count[0])
                return BAD;
            acc[1] += f->table[0][code];
            uint32_t y = (uint8_t)(src[2*x+1] + acc[1]);
            uint32_t yy = (y << 8) | (y << 24);
            if(chroma) {
                uint32_t pair = uv | yy;
                uint8_t *p = __builtin_assume_aligned(out + 2*x, 4);
                memcpy(p, &pair, 4);
                if(g.ys >= 4)
                    memcpy(p+4, &pair, 4);
                if(g.ys == 8) {
                    memcpy(p+8, &pair, 4);
                    memcpy(p+12, &pair, 4);
                }
            }
            else {
                for(unsigned j = x; j < x + g.ys; j += 2) {
                    memcpy(&uv, __builtin_assume_aligned(src + 2*j, 4), 4);
                    uint32_t pair = (uv & 0x00ff00ff) | yy;
                    memcpy(__builtin_assume_aligned(out + 2*j, 4), &pair, 4);
                }
            }
        }
        return OK;
    }
#endif
    for(unsigned x = 0; x < 8; x += g.ys) {
        if(!(x & (g.cs - 1))) {
            if(chroma) {
                unsigned u = token(f), v = token(f);
                if(u >= f->count[1] || v >= f->count[1])
                    return BAD;
                acc[0] += f->table[1][u];
                acc[2] += f->table[1][v];
            }
            for(unsigned j = x; j < x + g.cs; j += 2) {
                unsigned at = chroma ? x : j;
                out[2*j] = src[2*at] + acc[0];
                out[2*j+2] = src[2*at+2] + acc[2];
            }
        }
        unsigned code = token(f);
        if(code >= f->count[0])
            return BAD;
        acc[1] += f->table[0][code];
        int y = src[2*x+1] + acc[1];
        if(m >= 22) {
            unsigned h = token(f), v = token(f), bank = g.ys == 8;
            if(h >= f->shapes[bank] || v >= f->shapes[bank])
                return BAD;
            /* Contoured blocks contain one 8-wide or two 4-wide cells. */
            c->blocks[i].vertical[x != 0] = v;
            for(unsigned j = 0; j < g.ys; ++j)
                out[2*(x+j)+1] = y + c->shape[bank][h][j];
        }
        else {
            for(unsigned j = x; j < x + g.ys; ++j)
                out[2*j+1] = y;
        }
    }
    return OK;
}

/* Spans read the other surface or a strictly earlier row. Misaligned buffers
   and non-default FPU modes remain valid. Never borrow XMTRX. */
static inline void copy_span(uint8_t *dst, const uint8_t *src, unsigned bytes) {
#ifdef __sh__
    uintptr_t alignment = (uintptr_t)dst | (uintptr_t)src;
    if(bytes == 16) {
        copy_row(dst, src);
        return;
    }
    if(!(alignment & 7) && !(__builtin_sh_get_fpscr() & (3u << 19))) {
        shz_memcpy8(dst, src, bytes);
        return;
    }
    if(!(alignment & 3)) {
        shz_memcpy4(dst, src, bytes);
        return;
    }
#endif
    memcpy(dst, src, bytes);
}

static int reconstruct(picture_t *f, uint8_t *out,
                       int (*service)(void *), void *context) {
    kosdec_tm2x_t *c = f->ctx;
    static _Alignas(4) const uint8_t neutral[16] = {
        128,128,128,128,128,128,128,128,128,128,128,128,128,128,128,128
    };
    unsigned stride = c->pitch;
    unsigned blocks = 0;
    for(unsigned top = 0; top < c->height; top += f->rows * 8) {
        for(unsigned x = 0; x < c->width; x += f->tile * 8) {
            unsigned n = (c->width - x) / 8;
            if(n > f->tile)
                n = f->tile;
            for(unsigned y = top; y < c->height && y < top + f->rows * 8; y += 8) {
                /* Amortize clock reads for streams with narrow tiles. */
                if(service && blocks >= 32) {
                    if(service(context))
                        return BAD;
                    blocks = 0;
                }
                blocks += n;
                if(headers(f, x, y, n, top))
                    return BAD;
                for(unsigned r = 0; r < 8; ++r) {
                    int acc[3] = {0};
                    uint8_t *dst = out + (y+r)*stride + x*2;
                    for(unsigned i = 0; i < n; ++i, dst += 16) {
                        const uint8_t *base = c->blocks[i].previous ?
                                              c->surface[c->active] : out;
                        int sy = (int)(y+r) + c->blocks[i].dy;
                        int sx = (int)(x+i*8) + c->blocks[i].dx;
                        const uint8_t *src = sy < 0 ? neutral : base + sy*stride + sx*2;
                        unsigned mode = c->blocks[i].mode;
                        /* Chroma periods are multiples of luma periods, so
                           a plain repeat consumes no symbols for either. */
                        if(mode ? mode < 22 && (r & (grid[mode].yr - 1)) :
                                  c->blocks[i].previous) {
                            unsigned count = c->blocks[i].copies;
                            /* neutral holds just one block. */
                            if(sy < 0)
                                memset(dst, 128, count * 16);
                            else
                                copy_span(dst, src, count * 16);
                            i += count - 1;
                            dst += (count - 1)*16;
                            if(i+1 == n)
                                break;
                            if(mode)
                                acc[0] = acc[1] = acc[2] = 0;
                        }
                        else if(line(f, i, r, dst, src, acc))
                            return BAD;
                        if(!mode) {
                            const uint8_t *above = y+r ? dst-stride : neutral;
                            for(unsigned j = 0; j < 3; ++j) {
                                unsigned at = j == 1 ? 15 : 12+j;
                                acc[j] = dst[at] - above[at];
                            }
                        }
                    }
                }
            }
        }
    }
    return f->data == f->end && !f->left ? OK : BAD;
}

enum kosdec_tm2x_result kosdec_tm2x_decode(kosdec_tm2x_t *c, const void *p,
        size_t size, const uint8_t **pixels) {
    return tm2x_decode_serviced(c, p, size, pixels, NULL, NULL);
}

enum kosdec_tm2x_result tm2x_decode_serviced(kosdec_tm2x_t *c, const void *p,
        size_t size, const uint8_t **pixels, int (*service)(void *), void *context) {
    if(!pixels)
        return BAD;
    *pixels = NULL;
    if(!c || !p || !kosdec_tm2x_bytes(c->width, c->height) ||
       !c->surface[0] || !c->surface[1] || c->active > 2 || size > UINT32_MAX)
        return BAD;
    picture_t f = { .ctx = c };
    int rc = parse(&f, p, size);
    if(rc)
        return rc;
    unsigned next = c->active == 0;
    if(reconstruct(&f, c->surface[next], service, context))
        return BAD;
    for(unsigned i = 0; i < 2; ++i) {
        if(f.table[i] == f.delta[i]) {
            c->count[i] = f.count[i];
            memcpy(c->delta[i], f.delta[i], f.count[i] * sizeof(int16_t));
        }
    }
    c->active = next;
    *pixels = c->surface[next];
    return OK;
}
