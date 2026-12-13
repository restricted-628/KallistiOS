/* Copyright (C) 2026 Joseph Black */
#ifndef KOSDEC_SFD_PICTURE_DECODER_H
#define KOSDEC_SFD_PICTURE_DECODER_H

/* Private to decoder.c: use its bounded workspace, IDCT and timing policy. */
#include "picture_codes.h"

struct sfd_coded_buffer {
    const uint8_t *data;
    size_t length, consumed;
    bool sealed;
};

struct sfd_picture {
    uint8_t *plane[3];
    struct kosdec_sfd_mpeg_timing timing;
};

struct sfd_picture_decoder {
    struct sfd_picture image[3];
    unsigned width, height, columns, rows;
    uint8_t intra_weights[64], inter_weights[64];
    /* Newest decoded reference is withheld until its B pictures drain. */
    int older, newest;
};

struct sfd_bits {
    struct context *context;
    const uint8_t *bytes;
    size_t position, end;
};

enum {
    SFD_INTRA = 1, SFD_PATTERN = 2, SFD_BACKWARD = 4,
    SFD_FORWARD = 8, SFD_QUANT = 16,
    SFD_I = 1, SFD_P = 2, SFD_B = 3
};

struct sfd_motion {
    int x, y;
    unsigned residual_bits;
    bool full_pixel;
};

struct sfd_slice {
    struct sfd_bits bits;
    struct sfd_motion vector[2];
    const uint8_t *intra_weights, *inter_weights;
    float dc[3];
    unsigned scale, direction;
};

static const uint8_t sfd_scan_order[64] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

static unsigned sfd_peek16(const struct sfd_bits *bits) {
    size_t i = bits->position >> 3, count = bits->end >> 3;
    if(i >= count)
        return 0;
    unsigned window = (unsigned)bits->bytes[i] << 16;
    if(count - i >= 2)
        window |= (unsigned)bits->bytes[i + 1] << 8;
    if(count - i >= 3)
        window |= bits->bytes[i + 2];
    return (window >> (8 - (bits->position & 7))) & 0xffffu;
}

static unsigned sfd_bits_take(struct sfd_bits *bits, unsigned width) {
    if(width > bits->end - bits->position)
        media_mpeg_fail(bits->context, KOSDEC_SFD_MPEG_TRUNCATED);
    if(width == 1) {
        size_t pos = bits->position++;
        media_mpeg_tick(bits->context);
        return (bits->bytes[pos >> 3] >> (7 - (pos & 7))) & 1;
    }
    unsigned word = sfd_peek16(bits);
    bits->position += width;
    media_mpeg_tick(bits->context);
    return word >> (16 - width);
}

/* Each possible codeword expands to a disjoint interval in the lookahead. */
static int sfd_symbol(struct sfd_bits *bits, const struct sfd_code *book,
    unsigned count, const uint8_t *quick) {
    const unsigned word = sfd_peek16(bits);
    unsigned bound = quick ? quick[word >> 8] : 0;
    if(!bound) {
        unsigned low = 0, high = count;
        while(low < high) {
            unsigned mid = low + (high - low) / 2;
            if(book[mid].prefix <= word)
                low = mid + 1;
            else
                high = mid;
        }
        bound = low;
    }
    if(!bound)
        return -1;
    const struct sfd_code entry = book[bound - 1];
    unsigned width = 1 + (entry.field >> 12);
    if(width > bits->end - bits->position ||
       word - entry.prefix >= (1u << (16 - width)))
        return -1;
    bits->position += width;
    media_mpeg_tick(bits->context);
    return entry.field & 0xfffu;
}

#define SFD_SYMBOL(reader, name) sfd_symbol(reader, sfd_ ## name ## _codes, \
    sizeof(sfd_ ## name ## _codes) / sizeof(struct sfd_code), NULL)

static unsigned sfd_advance_mb(struct sfd_bits *bits, unsigned remaining) {
    unsigned step = 0;
    for(;;) {
        int code = SFD_SYMBOL(bits, address);
        if(code < 0)
            return 0;
        if(code == 35) /* stuffing */
            continue;
        unsigned delta = code == 34 ? 33 : (unsigned)code;
        if(delta > remaining - step)
            return 0;
        step += delta;
        if(code != 34)
            return step;
    }
}

static void sfd_read_vector(struct sfd_bits *bits, struct sfd_motion *mv) {
    int *coords[2] = {&mv->x, &mv->y};
    const int unit = 1 << mv->residual_bits;
    for(unsigned axis = 0; axis < 2; ++axis) {
        int symbol = SFD_SYMBOL(bits, motion);
        if(symbol < 0)
            media_mpeg_fail(bits->context, KOSDEC_SFD_MPEG_INVALID);
        if(!symbol)
            continue;
        bool negative = sfd_bits_take(bits, 1);
        int residual = unit == 1 ? 0 : (int)sfd_bits_take(bits, mv->residual_bits);
        int delta = 1 + (symbol - 1) * unit + residual;
        int coord = *coords[axis] + (negative ? -delta : delta);
        const int limit = 16 * unit;
        if(coord < -limit)
            coord += 2 * limit;
        else if(coord >= limit)
            coord -= 2 * limit;
        *coords[axis] = coord;
    }
}

static int sfd_half_floor(int coordinate) {
    return (coordinate - (coordinate < 0 && coordinate % 2 != 0)) / 2;
}

static unsigned sfd_at_edge(int coordinate, unsigned size) {
    if(coordinate < 0)
        return 0;
    return (unsigned)coordinate < size ? (unsigned)coordinate : size - 1;
}

static void sfd_motion_plane(const uint8_t *src, uint8_t *dst,
    unsigned width, unsigned height, unsigned x, unsigned y, unsigned size,
    int mv_x, int mv_y, bool fast, bool blend) {
    const int dx = sfd_half_floor(mv_x), dy = sfd_half_floor(mv_y);
    const bool fraction_x = mv_x != 2 * dx, fraction_y = mv_y != 2 * dy;
    const int left = (int)x + dx, top = (int)y + dy;
    const bool interior = left >= 0 && top >= 0 &&
        (unsigned)left + size + fraction_x <= width &&
        (unsigned)top + size + fraction_y <= height;
    dst += y * width + x;
    if(interior && !fraction_x && !fraction_y && !blend) {
        src += (unsigned)top * width + (unsigned)left;
        /* Fixed-size aligned copies inline on SH-4. Integer motion may
           still move a reference off alignment, even within a plane. */
        if(!(((uintptr_t)src | (uintptr_t)dst | width) & 3)) {
            for(unsigned row = 0; row < size; ++row) {
                void *out = __builtin_assume_aligned(dst + row * width, 4);
                const void *in = __builtin_assume_aligned(src + row * width, 4);
                if(size == 16)
                    memcpy(out, in, 16);
                else
                    memcpy(out, in, 8);
            }
        }
        else {
            for(unsigned row = 0; row < size; ++row)
                memcpy(dst + row * width, src + row * width, size);
        }
        return;
    }
    if(interior && !blend) {
        /* Keep border clamping and bidirectional prediction out of
           single-reference half-pixel rows. */
        src += (unsigned)top * width + (unsigned)left;
        for(unsigned row = 0; row < size; ++row) {
            const uint8_t *first = src + row * width;
            uint8_t *out = dst + row * width;
            if(fraction_x && fraction_y && !fast) {
                const uint8_t *second = first + width;
                for(unsigned i = 0; i < size; ++i)
                    out[i] = media_mpeg_average4(first[i], first[i+1], second[i], second[i+1]);
            }
            else {
                const uint8_t *other = first + (fraction_y ? width : 0) + fraction_x;
                for(unsigned i = 0; i < size; ++i)
                    out[i] = media_mpeg_average2(first[i], other[i]);
            }
        }
        return;
    }

    for(unsigned row = 0; row < size; ++row) {
        int sy = top + (int)row;
        unsigned a = interior ? (unsigned)sy : sfd_at_edge(sy, height);
        unsigned b = interior ? a + fraction_y : sfd_at_edge(sy + fraction_y, height);
        const uint8_t *first = src + a * width, *second = src + b * width;
        uint8_t *output = dst + row * width;
        for(unsigned col = 0; col < size; ++col) {
            int sx = left + (int)col;
            unsigned l = interior ? (unsigned)sx : sfd_at_edge(sx, width);
            unsigned r = interior ? l + fraction_x : sfd_at_edge(sx + fraction_x, width);
            unsigned sample = first[l];
            if(fraction_y && fraction_x)
                sample = fast ? media_mpeg_average2(sample, second[r])
                              : media_mpeg_average4(sample, first[r], second[l], second[r]);
            else if(fraction_x)
                sample = media_mpeg_average2(sample, first[r]);
            else if(fraction_y)
                sample = media_mpeg_average2(sample, second[l]);
            output[col] = (uint8_t)(blend ? media_mpeg_average2(output[col], sample) : sample);
        }
    }
}

static void sfd_predict(struct context *ctx, const struct sfd_picture_decoder *dec,
    struct sfd_picture *target, const struct sfd_slice *slice, unsigned address,
    unsigned type) {
    bool forward = type == SFD_P || (slice->direction & SFD_FORWARD);
    bool backward = type == SFD_B && (slice->direction & SFD_BACKWARD);
    for(unsigned reference = 0; reference < 2; ++reference) {
        if(reference ? !backward : !forward)
            continue;
        int index = type == SFD_P || reference ? dec->newest : dec->older;
        if(index < 0)
            media_mpeg_fail(ctx, KOSDEC_SFD_MPEG_INVALID);
        const struct sfd_motion *mv = &slice->vector[reference];
        int x = mv->x * (mv->full_pixel ? 2 : 1);
        int y = mv->y * (mv->full_pixel ? 2 : 1);
        for(unsigned plane = 0; plane < 3; ++plane) {
            unsigned div = plane ? 2 : 1;
            unsigned size = 16 / div;
            sfd_motion_plane(dec->image[index].plane[plane], target->plane[plane],
                dec->width / div, dec->height / div, address % dec->columns * size,
                address / dec->columns * size, size, x / (int)div, y / (int)div,
                forward && backward && ctx->controls.fast_halfpel, reference && forward);
        }
    }
}

static uint8_t sfd_sample(int value) {
    return value < 0 ? 0 : value > 255 ? 255 : (uint8_t)value;
}

static void sfd_block(struct sfd_slice *slice, uint8_t *dst, unsigned stride,
    unsigned plane, bool intra) {
    struct sfd_bits *b = &slice->bits;
    float coef[64] = {0};
    unsigned next = 0;
    if(intra) {
        int width = plane ? SFD_SYMBOL(b, dc_chroma) : SFD_SYMBOL(b, dc_lum);
        if(width < 0)
            media_mpeg_fail(b->context, KOSDEC_SFD_MPEG_TRUNCATED);
        int differential = width ? (int)sfd_bits_take(b, (unsigned)width) : 0;
        if(width && differential < (1 << (width - 1)))
            differential -= (1 << width) - 1;
        if(media_mpeg_dc_coefficient(slice->dc[plane], differential, coef))
            media_mpeg_fail(b->context, KOSDEC_SFD_MPEG_COEFFICIENT);
        slice->dc[plane] = coef[0] * 0.125f;
        next = 1;
    }
    for(;;) {
        int word;
        if(next == 0 && (sfd_peek16(b) & 0x8000)) {
            /* Non-intra first coefficient: one-bit code before its sign. */
            (void)sfd_bits_take(b, 1);
            word = 1;
        } else {
            word = sfd_symbol(b, sfd_coeff_codes,
                sizeof(sfd_coeff_codes) / sizeof(struct sfd_code), sfd_coeff_quick);
        }
        if(word < 0)
            media_mpeg_fail(b->context, KOSDEC_SFD_MPEG_TRUNCATED);
        if(word == 2049)
            break;
        unsigned run;
        int level;
        if(word == 2048) {
            run = sfd_bits_take(b, 6);
            unsigned value = sfd_bits_take(b, 8);
            if(value == 0 || value == 128)
                level = (int)sfd_bits_take(b, 8) - (value ? 256 : 0);
            else
                level = (int)value - (value >= 128 ? 256 : 0);
            if(!level)
                media_mpeg_fail(b->context, KOSDEC_SFD_MPEG_INVALID);
        } else {
            run = (unsigned)word >> 6;
            level = word & 63;
            if(sfd_bits_take(b, 1))
                level = -level;
        }
        if(next + run >= 64)
            media_mpeg_fail(b->context, KOSDEC_SFD_MPEG_INVALID);
        unsigned index = sfd_scan_order[next + run];
        coef[index] = media_mpeg_dequantize(level, slice->scale,
            intra ? slice->intra_weights[index] : slice->inter_weights[index], intra);
        next += run + 1;
    }
    int16_t residual[64];
    media_mpeg_transform(b->context, coef, next, residual);
    const int bias = intra && !plane && b->context->controls.adjust_y16 ? 16 : 0;
    if(intra && next == 1) {
        uint32_t pixels = sfd_sample(residual[0] - bias) * UINT32_C(0x01010101);
        if(!(((uintptr_t)dst | stride) & 3)) {
            for(unsigned row = 0; row < 8; ++row) {
                uint8_t *out = __builtin_assume_aligned(dst + row * stride, 4);
                memcpy(out, &pixels, 4);
                memcpy(out + 4, &pixels, 4);
            }
        }
        else {
            for(unsigned row = 0; row < 8; ++row)
                memset(dst + row * stride, (uint8_t)pixels, 8);
        }
        return;
    }
    if(next <= 1) {
        int delta = residual[0];
        if(!delta)
            return;
        for(unsigned row = 0; row < 8; ++row) {
            uint8_t *out = dst + row * stride;
            for(unsigned i = 0; i < 8; ++i)
                out[i] = sfd_sample(out[i] + delta);
        }
        return;
    }
    for(unsigned row = 0; row < 8; ++row) {
        uint8_t *out = dst + row * stride;
        for(unsigned i = 0; i < 8; ++i)
            out[i] = sfd_sample(residual[row * 8 + i] + (intra ? -bias : out[i]));
    }
}

static void sfd_reset_dc(struct sfd_slice *slice) {
    slice->dc[0] = slice->dc[1] = slice->dc[2] = 128;
}

static void sfd_macroblock(const struct sfd_picture_decoder *dec, struct sfd_picture *target,
    struct sfd_slice *slice, unsigned address, unsigned type) {
    struct sfd_bits *b = &slice->bits;
    int mode = type == SFD_I ? SFD_SYMBOL(b, i_type) :
        type == SFD_P ? SFD_SYMBOL(b, p_type) : SFD_SYMBOL(b, b_type);
    if(mode < 0)
        media_mpeg_fail(b->context, KOSDEC_SFD_MPEG_INVALID);
    if(mode & SFD_QUANT)
        slice->scale = sfd_bits_take(b, 5);
    if(!slice->scale)
        media_mpeg_fail(b->context, KOSDEC_SFD_MPEG_INVALID);
    bool intra = (mode & SFD_INTRA) != 0;
    slice->direction = (unsigned)mode & (SFD_FORWARD | SFD_BACKWARD);
    if(intra) {
        slice->vector[0].x = slice->vector[0].y = 0;
        slice->vector[1].x = slice->vector[1].y = 0;
    } else {
        sfd_reset_dc(slice);
        if(mode & SFD_FORWARD)
            sfd_read_vector(b, &slice->vector[0]);
        else if(type == SFD_P)
            slice->vector[0].x = slice->vector[0].y = 0;
        if(mode & SFD_BACKWARD)
            sfd_read_vector(b, &slice->vector[1]);
        sfd_predict(b->context, dec, target, slice, address, type);
    }
    int mask = mode & SFD_PATTERN ? SFD_SYMBOL(b, pattern) : intra ? 63 : 0;
    if(mask < 0)
        media_mpeg_fail(b->context, KOSDEC_SFD_MPEG_INVALID);
    for(unsigned block = 0; block < 6; ++block) {
        if(!(mask & (32 >> block)))
            continue;
        unsigned plane = block < 4 ? 0 : block - 3;
        unsigned size = plane ? 8 : 16, stride = plane ? dec->width / 2 : dec->width;
        unsigned x = address % dec->columns * size, y = address / dec->columns * size;
        if(!plane) {
            x += (block & 1) * 8;
            y += (block >> 1) * 8;
        }
        sfd_block(slice, target->plane[plane] + y * stride + x, stride, plane, intra);
    }
}

static bool sfd_zero_pad(struct sfd_bits *bits) {
    while(bits->position != bits->end) {
        size_t remaining = bits->end - bits->position;
        unsigned take = remaining > 16 ? 16 : (unsigned)remaining;
        if(sfd_bits_take(bits, take))
            return false;
    }
    return true;
}

/* A slice can cover an entire picture. Check between completed macroblocks,
   including long runs of predicted blocks, outside IDCT/FPU state changes. */
static inline void sfd_video_checkpoint(struct context *ctx, unsigned next) {
    if(!(next & 15u) && ctx->checkpoint)
        ctx->checkpoint->run(ctx->checkpoint->context);
}

static unsigned sfd_decode_slice(const struct sfd_picture_decoder *dec,
    struct sfd_picture *target, struct sfd_slice *slice,
    unsigned row, unsigned next, unsigned type) {
    unsigned count = dec->columns * dec->rows;
    unsigned origin = row * dec->columns;
    struct sfd_bits *bits = &slice->bits;
    slice->scale = sfd_bits_take(bits, 5);
    while(sfd_bits_take(bits, 1))
        (void)sfd_bits_take(bits, 8);
    sfd_reset_dc(slice);
    unsigned jump = sfd_advance_mb(bits, count - origin);
    if(!jump || origin + jump - 1 != next)
        media_mpeg_fail(bits->context, KOSDEC_SFD_MPEG_TRUNCATED);
    for(;;) {
        sfd_macroblock(dec, target, slice, next++, type);
        sfd_video_checkpoint(bits->context, next);
        if(next == count || (sfd_peek16(bits) >> 5) == 0)
            break;
        jump = sfd_advance_mb(bits, count - next);
        if(!jump)
            media_mpeg_fail(bits->context, KOSDEC_SFD_MPEG_INVALID);
        if(jump > 1) {
            if(type == SFD_I || (type == SFD_B && !slice->direction))
                media_mpeg_fail(bits->context, KOSDEC_SFD_MPEG_INVALID);
            sfd_reset_dc(slice);
            if(type == SFD_P)
                slice->vector[0].x = slice->vector[0].y = 0;
            for(; jump > 1; --jump) {
                sfd_predict(bits->context, dec, target, slice, next++, type);
                sfd_video_checkpoint(bits->context, next);
            }
        }
    }
    if(!sfd_zero_pad(bits))
        media_mpeg_fail(bits->context, KOSDEC_SFD_MPEG_INVALID);
    return next;
}

static bool sfd_zero_direction(struct sfd_bits *b) {
    int mode = SFD_SYMBOL(b, b_type);
    return (mode == SFD_FORWARD || mode == SFD_BACKWARD) &&
        SFD_SYMBOL(b, motion) == 0 && SFD_SYMBOL(b, motion) == 0;
}

/* Strict prefix classifier, not a substitute for the regular slice parser. */
static bool sfd_empty_b(struct sfd_bits bits, unsigned span) {
    if(span < 2 || bits.end < 8)
        return false;
    if((sfd_bits_take(&bits, 7) & 3) != 1 || !sfd_zero_direction(&bits))
        return false;
    return sfd_advance_mb(&bits, span) == span - 1 && sfd_zero_direction(&bits);
}

static size_t sfd_start(struct context *ctx, const struct sfd_coded_buffer *b, size_t pos) {
    if(b->length < 4)
        return b->length;
    for(; pos <= b->length - 4; ++pos) {
        media_mpeg_tick(ctx);
        if(b->data[pos] == 0 && b->data[pos + 1] == 0 && b->data[pos + 2] == 1)
            return pos;
    }
    return b->length;
}

static bool sfd_slice_code(unsigned value) {
    return value >= 1 && value <= 0xaf;
}

static struct sfd_bits sfd_payload(struct context *ctx, const struct sfd_coded_buffer *buffer,
    size_t start, size_t end) {
    return (struct sfd_bits){ctx, buffer->data + start, 0, (end - start) * 8};
}

static struct sfd_picture *sfd_decode_picture(struct context *ctx, struct sfd_picture_decoder *dec,
    const struct sfd_coded_buffer *b, size_t start, size_t first_slice, size_t end) {
    struct sfd_bits header = sfd_payload(ctx, b, start + 4, first_slice);
    (void)sfd_bits_take(&header, 10); /* temporal_reference, already indexed by admission */
    unsigned type = sfd_bits_take(&header, 3);
    (void)sfd_bits_take(&header, 16); /* vbv_delay */
    if(type < SFD_I || type > SFD_B)
        media_mpeg_fail(ctx, KOSDEC_SFD_MPEG_INVALID);
    struct sfd_motion config[2] = {{0}};
    for(unsigned i = 0; i < type - 1; ++i) {
        config[i].full_pixel = sfd_bits_take(&header, 1);
        unsigned f_code = sfd_bits_take(&header, 3);
        if(!f_code)
            media_mpeg_fail(ctx, KOSDEC_SFD_MPEG_INVALID);
        config[i].residual_bits = f_code - 1;
    }
    while(sfd_bits_take(&header, 1))
        (void)sfd_bits_take(&header, 8);

    size_t next_slice = sfd_start(ctx, b, first_slice + 4);
    struct kosdec_sfd_mpeg_timing timing = picture_timing(ctx);
    if((type == SFD_B && ((ctx->skip_before_enabled && picture_before(ctx, ctx->skip_before_pts)) ||
         (ctx->skip_empty_b && b->data[first_slice + 3] == 1 &&
          sfd_empty_b(sfd_payload(ctx, b, first_slice + 4, next_slice), dec->columns * dec->rows)))) ||
       adaptive_skip(ctx, type == SFD_I, type == SFD_B, &timing)) {
        ++ctx->skipped_pictures;
        return NULL;
    }
    /* Recovery can leave only the new intra reference. A backward-only
       leading B may use it; sfd_predict checks each requested reference. */
    if(type == SFD_P && dec->newest < 0)
        media_mpeg_fail(ctx, KOSDEC_SFD_MPEG_INVALID);

    int slot = 0;
    while(slot == dec->older || slot == dec->newest)
        ++slot;
    struct sfd_picture *image = &dec->image[slot];
    unsigned next = 0;
    for(size_t pos = first_slice; pos < end;) {
        unsigned row = b->data[pos + 3] - 1;
        if(row >= dec->rows)
            media_mpeg_fail(ctx, KOSDEC_SFD_MPEG_INVALID);
        struct sfd_slice slice = {
            .bits = sfd_payload(ctx, b, pos + 4, next_slice),
            .vector = {config[0], config[1]},
            .intra_weights = dec->intra_weights,
            .inter_weights = dec->inter_weights
        };
        next = sfd_decode_slice(dec, image, &slice, row, next, type);
        pos = next_slice;
        if(pos < end)
            next_slice = sfd_start(ctx, b, pos + 4);
    }
    if(next != dec->columns * dec->rows)
        media_mpeg_fail(ctx, KOSDEC_SFD_MPEG_TRUNCATED);

    image->timing = timing;
    if(type != SFD_B)
        decoded_reference(ctx);
    ctx->timed_skip_streak = 0;
    ++ctx->decoded_pictures;
    if(type == SFD_B)
        return image;
    dec->older = dec->newest;
    dec->newest = slot;
    return dec->older >= 0 ? &dec->image[dec->older] : NULL;
}

static void sfd_read_weights(struct sfd_bits *bits, uint8_t *weights) {
    if(!sfd_bits_take(bits, 1))
        return;
    for(size_t i = 0; i < 64; ++i) {
        unsigned weight = sfd_bits_take(bits, 8);
        if(!weight)
            media_mpeg_fail(bits->context, KOSDEC_SFD_MPEG_INVALID);
        weights[sfd_scan_order[i]] = (uint8_t)weight;
    }
}

static struct sfd_picture *sfd_picture_next(struct context *ctx, struct sfd_picture_decoder *dec,
    struct sfd_coded_buffer *b) {
    while(b->consumed < b->length) {
        size_t pos = sfd_start(ctx, b, b->consumed);
        if(pos == b->length)
            break;
        unsigned code = b->data[pos + 3];
        if(code == 0xb3) {
            if(b->length - pos < 12)
                break;
            const uint8_t *header = b->data + pos + 4;
            size_t available = b->length - pos - 4;
            unsigned header_bytes = sfd_mpeg_sequence_bytes(header,
                available < SFD_MPEG_SEQUENCE_MAX_BYTES ? (unsigned)available :
                    SFD_MPEG_SEQUENCE_MAX_BYTES);
            if(available < header_bytes)
                break;
            b->consumed = pos + 4 + header_bytes;
            if(dec->width)
                continue;
            struct sfd_bits sequence = sfd_payload(ctx, b, pos + 4, b->consumed);
            sequence.position = 62;
            memcpy(dec->intra_weights, sfd_intra_weights, sizeof(dec->intra_weights));
            memset(dec->inter_weights, 16, sizeof(dec->inter_weights));
            sfd_read_weights(&sequence, dec->intra_weights);
            sfd_read_weights(&sequence, dec->inter_weights);
            dec->width = header[0] * 16u + (header[1] >> 4);
            dec->height = (header[1] & 15u) * 256u + header[2];
            if(!dec->width || !dec->height || ((dec->width | dec->height) & 15u))
                media_mpeg_fail(ctx, KOSDEC_SFD_MPEG_INVALID);
            dec->columns = dec->width / 16;
            dec->rows = dec->height / 16;
            dec->newest = dec->older = -1;
            size_t luma = (size_t)dec->width * dec->height;
            uint8_t *images = arena_alloc(ctx, 3 * (luma + luma / 2));
            for(unsigned i = 0; i < 3; ++i) {
                dec->image[i].plane[0] = images;
                dec->image[i].plane[1] = images + luma;
                dec->image[i].plane[2] = images + luma + luma / 4;
                images += luma + luma / 2;
            }
            continue;
        }
        if(code == 0xb8) {
            if(b->length - pos < 8)
                break;
            b->consumed = pos + 8;
            continue;
        }
        if(code == 0xb7) {
            if(b->sealed)
                b->consumed = b->length;
            break;
        }
        if(code != 0) {
            b->consumed = pos + 4;
            continue;
        }
        if(!dec->width)
            media_mpeg_fail(ctx, KOSDEC_SFD_MPEG_INVALID);
        size_t first = sfd_start(ctx, b, pos + 4);
        while(first < b->length && b->data[first + 3] == 0xb2)
            first = sfd_start(ctx, b, first + 4);
        if(first == b->length)
            break;
        if(!sfd_slice_code(b->data[first + 3]))
            media_mpeg_fail(ctx, KOSDEC_SFD_MPEG_TRUNCATED);
        size_t end = first;
        do {
            end = sfd_start(ctx, b, end + 4);
        } while(end < b->length && sfd_slice_code(b->data[end + 3]));
        if(end == b->length)
            break;
        struct sfd_picture *frame = sfd_decode_picture(ctx, dec, b, pos, first, end);
        b->consumed = end;
        if(frame)
            return frame;
    }
    if(b->sealed && dec->width && dec->newest >= 0 && b->consumed == b->length) {
        int last = dec->newest;
        dec->newest = -1;
        return &dec->image[last];
    }
    return NULL;
}

#undef SFD_SYMBOL
#endif
