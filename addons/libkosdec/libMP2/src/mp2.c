/* Copyright (C) 2026 Joseph Black */
#include "mp2_internal.h"

#include "tables.h"
#include <stdalign.h>
#include <string.h>

#if defined(__sh__)
#define SHZ_SH4_DOT_FIPR
#include <sh4zam/shz_scalar.h>
#if SHZ_BACKEND != SHZ_SH4
#error libMP2 requires the SH4ZAM single-precision SH-4 backend
#endif
#endif

struct bit_input {
    const uint8_t *data;
    size_t position, end;
    bool failed;
};

static unsigned read_bits(struct bit_input *input, unsigned count) {
    if(count > input->end - input->position) {
        input->failed = true;
        return 0;
    }
    unsigned value = 0;
    for(unsigned left = count; left;) {
        unsigned offset = input->position & 7u;
        unsigned take = 8u - offset;
        if(take > left)
            take = left;
        unsigned byte = input->data[input->position >> 3];
        value = (value << take) | ((byte >> (8u - offset - take)) & ((1u << take) - 1u));
        input->position += take;
        left -= take;
    }
    return value;
}

enum kosdec_mp2_result kosdec_mp2_probe(const uint8_t *input, size_t bytes,
    struct kosdec_mp2_frame *frame) {
    static const unsigned rates[] = {44100, 48000, 32000};
    static const unsigned bitrates[] = {0, 32, 48, 56, 64, 80, 96, 112,
        128, 160, 192, 224, 256, 320, 384};
    if(!frame || (!input && bytes))
        return KOSDEC_MP2_BAD_ARGUMENT;
    if(bytes < 4)
        return KOSDEC_MP2_NEED_INPUT;
    if(input[0] != 0xff || (input[1] & 0xe0u) != 0xe0u)
        return KOSDEC_MP2_INVALID;
    if((input[1] & 0x1eu) != 0x1cu)
        return KOSDEC_MP2_UNSUPPORTED;
    unsigned rate_index = (input[2] >> 2) & 3u;
    unsigned bitrate_index = input[2] >> 4;
    if(rate_index == 3 || bitrate_index == 15 || (input[3] & 3u) == 2)
        return KOSDEC_MP2_INVALID;
    if(!bitrate_index)
        return KOSDEC_MP2_UNSUPPORTED;
    unsigned rate = rates[rate_index];
    unsigned bitrate = bitrates[bitrate_index];
    enum kosdec_mp2_mode mode = input[3] >> 6;
    *frame = (struct kosdec_mp2_frame){
        .sample_rate = rate, .bitrate_kbps = bitrate,
        .bytes = 144000u * bitrate / rate + ((input[2] >> 1) & 1u),
        .channels = mode == KOSDEC_MP2_MONO ? 1 : 2, .mode = mode,
        .protected_by_crc = !(input[1] & 1u)
    };
    return KOSDEC_MP2_OK;
}

/* ISO/IEC 11172-3 Annex B.2. Rows encode quantizer IDs, zero means silent. */
enum alloc_row { HIGH_FIRST, HIGH_MID, HIGH_TAIL, HIGH_LAST, LOW_FIRST, LOW_REST };
static const uint8_t allocation_width[] = {4, 4, 3, 2, 4, 3};
static const uint8_t allocation[][16] = {
    {0, 1, 3, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 17},
    {0, 1, 2, 3, 4, 5, 6, 17},
    {0, 1, 2, 17},
    {0, 1, 2, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16},
    {0, 1, 2, 4, 5, 6, 7, 8}
};

struct quantizer {
    unsigned levels, bits;
    bool grouped;
};

/* ISO/IEC 11172-3 Annex B.4. */
static const struct quantizer quantizers[] = {
    {0, 0, false}, {3, 5, true}, {5, 7, true}, {7, 3, false},
    {9, 10, true}, {15, 4, false}, {31, 5, false}, {63, 6, false},
    {127, 7, false}, {255, 8, false}, {511, 9, false}, {1023, 10, false},
    {2047, 11, false}, {4095, 12, false}, {8191, 13, false}, {16383, 14, false},
    {32767, 15, false}, {65535, 16, false}
};

static enum alloc_row band_row(unsigned band, bool low_rate) {
    if(low_rate)
        return band < 2 ? LOW_FIRST : LOW_REST;
    if(band < 3)
        return HIGH_FIRST;
    if(band < 11)
        return HIGH_MID;
    return band < 23 ? HIGH_TAIL : HIGH_LAST;
}

static unsigned crc_bits(unsigned crc, const uint8_t *input, size_t begin, size_t end) {
    for(size_t i = begin; i < end; ++i) {
        unsigned bit = (input[i >> 3] >> (7u - (i & 7u))) & 1u;
        unsigned feedback = bit ^ (crc >> 15);
        crc = ((crc << 1) & 0xffffu) ^ (feedback ? 0x8005u : 0u);
    }
    return crc;
}

struct band_state {
    uint8_t quantizer, selection;
    float scale[3];
};

static bool read_scales(struct bit_input *input, struct band_state *band) {
    unsigned first = read_bits(input, 6);
    unsigned middle = first, last = first;
    if(band->selection == 0 || band->selection == 3)
        middle = read_bits(input, 6);
    if(band->selection < 2)
        last = read_bits(input, 6);
    if(band->selection == 3)
        last = middle;
    if(first == 63 || middle == 63 || last == 63)
        return false;
    band->scale[0] = mp2_scale[first];
    band->scale[1] = mp2_scale[middle];
    band->scale[2] = mp2_scale[last];
    return !input->failed;
}

static bool read_triplet(struct bit_input *input, const struct quantizer *q,
    unsigned samples[3]) {
    if(q->grouped) {
        unsigned code = read_bits(input, q->bits);
        for(unsigned i = 0; i < 3; ++i) {
            samples[i] = code % q->levels;
            code /= q->levels;
        }
        return !code && !input->failed;
    }
    for(unsigned i = 0; i < 3; ++i) {
        samples[i] = read_bits(input, q->bits);
        if(samples[i] >= q->levels)
            return false;
    }
    return !input->failed;
}

static enum kosdec_mp2_result unpack(struct kosdec_mp2_decoder *d, const uint8_t *data,
    const struct kosdec_mp2_frame *frame) {
    const unsigned bitrate_per_channel = frame->bitrate_kbps / frame->channels;
    const bool low_rate = bitrate_per_channel <= 48;
    const unsigned bands = low_rate ? (frame->sample_rate == 32000 ? 12 : 8) :
        (frame->sample_rate == 48000 || bitrate_per_channel <= 80 ? 27 : 30);
    unsigned bound = frame->mode == KOSDEC_MP2_JOINT_STEREO ? 4 * (1 + ((data[3] >> 4) & 3u)) : bands;
    if(bound > bands)
        bound = bands;
    const size_t side_start = frame->protected_by_crc ? 48u : 32u;
    struct bit_input input = {.data = data, .position = side_start, .end = frame->bytes * 8u};
    struct band_state state[MAX_CHANNELS][BANDS] = {0};

    for(unsigned b = 0; b < bands; ++b) {
        enum alloc_row row = band_row(b, low_rate);
        state[0][b].quantizer = allocation[row][read_bits(&input, allocation_width[row])];
        if(frame->channels == 2)
            state[1][b].quantizer = b < bound ?
                allocation[row][read_bits(&input, allocation_width[row])] : state[0][b].quantizer;
    }
    for(unsigned b = 0; b < bands; ++b)
        for(unsigned ch = 0; ch < frame->channels; ++ch)
            if(state[ch][b].quantizer)
                state[ch][b].selection = read_bits(&input, 2);
    if(input.failed)
        return KOSDEC_MP2_INVALID;
    if(frame->protected_by_crc) {
        unsigned expected = (unsigned)data[4] << 8 | data[5];
        unsigned crc = crc_bits(0xffffu, data, 16, 32);
        if(crc_bits(crc, data, side_start, input.position) != expected)
            return KOSDEC_MP2_BAD_CRC;
    }
    for(unsigned b = 0; b < bands; ++b)
        for(unsigned ch = 0; ch < frame->channels; ++ch)
            if(state[ch][b].quantizer && !read_scales(&input, &state[ch][b]))
                return KOSDEC_MP2_INVALID;

    memset(d->subband, 0, sizeof(d->subband));
    for(unsigned slot = 0; slot < SLOTS; slot += 3) {
        for(unsigned b = 0; b < bands; ++b) {
            unsigned samples[3];
            for(unsigned ch = 0; ch < frame->channels; ++ch) {
                const struct band_state *band = &state[ch][b];
                if(!band->quantizer)
                    continue;
                const struct quantizer *q = &quantizers[band->quantizer];
                if((!ch || b < bound) && !read_triplet(&input, q, samples))
                    return KOSDEC_MP2_INVALID;
                float scale = band->scale[slot / 12] / (float)q->levels;
                for(unsigned i = 0; i < 3; ++i) {
                    int centered = (int)(2 * samples[i] + 1) - (int)q->levels;
                    d->subband[slot + i][ch][b] = (float)centered * scale;
                }
            }
        }
    }
    return KOSDEC_MP2_OK;
}

static float dot(const float *a, const float *b, unsigned count) {
    float sum = 0;
#if defined(__sh__)
    for(unsigned i = 0; i < count; i += 4) {
        /* The pinned SH4ZAM wrapper places y,x,w,z in physical FIPR lanes. */
        sum += shz_dot8f(a[i+1], a[i], a[i+3], a[i+2], b[i+1], b[i], b[i+3], b[i+2]);
    }
#else
    for(unsigned i = 0; i < count; ++i)
        sum += a[i] * b[i];
#endif
    return sum;
}

static int16_t pcm16(float value) {
    if(value >= 32767.0f)
        return INT16_MAX;
    if(value <= -32768.0f)
        return INT16_MIN;
    return (int16_t)(value < 0 ? value - 0.5f : value + 0.5f);
}

static void synthesis(float *history, unsigned head, const float *subband,
    int16_t *out, unsigned stride) {
    float *current = history + head;
    for(unsigned row = 0; row < 16; ++row) {
        float value = dot(mp2_cosine[row], subband, BANDS);
        current[row] = value;
        current[32 - row] = -value;
    }
    current[16] = 0;
    for(unsigned row = 33; row <= 48; ++row) {
        float value = dot(mp2_cosine[row - 17], subband, BANDS);
        current[row] = value;
        current[96 - row] = value;
    }
    for(unsigned i = 0; i < BANDS; ++i) {
        float taps[16];
        for(unsigned tap = 0; tap < 16; ++tap) {
            unsigned offset = head + i + 64u * tap + 32u * (tap & 1u);
            taps[tap] = history[offset & (HISTORY - 1)];
        }
        out[i * stride] = pcm16(dot(mp2_window[i], taps, 16));
    }
}

/* Keep floating-point work entirely between the caller-state transitions. */
static __attribute__((noinline)) enum kosdec_mp2_result decode_frame(
    struct kosdec_mp2_decoder *d, const uint8_t *data, const struct kosdec_mp2_frame *frame,
    int16_t *pcm) {
    enum kosdec_mp2_result result = unpack(d, data, frame);
    if(result != KOSDEC_MP2_OK)
        return result;
    for(unsigned i = 0; i < SLOTS; ++i) {
        d->head = (d->head - 64u) & (HISTORY - 1);
        for(unsigned ch = 0; ch < frame->channels; ++ch)
            synthesis(d->history[ch], d->head, d->subband[i][ch],
                pcm + i * BANDS * frame->channels + ch, frame->channels);
    }
    return KOSDEC_MP2_OK;
}

size_t kosdec_mp2_workspace_size(void) {
    return sizeof(struct kosdec_mp2_decoder);
}

size_t kosdec_mp2_workspace_alignment(void) {
    return alignof(struct kosdec_mp2_decoder);
}

struct kosdec_mp2_decoder *kosdec_mp2_init(void *memory, size_t bytes) {
    if(!memory || bytes < sizeof(struct kosdec_mp2_decoder) ||
       (uintptr_t)memory % alignof(struct kosdec_mp2_decoder))
        return NULL;
    return memset(memory, 0, sizeof(struct kosdec_mp2_decoder));
}

enum kosdec_mp2_result kosdec_mp2_decode(struct kosdec_mp2_decoder *d,
    const uint8_t *input, size_t bytes, int16_t *pcm, size_t capacity,
    struct kosdec_mp2_frame *frame) {
    if(!d || !frame || (!pcm && capacity))
        return KOSDEC_MP2_BAD_ARGUMENT;
    struct kosdec_mp2_frame info;
    enum kosdec_mp2_result result = kosdec_mp2_probe(input, bytes, &info);
    if(result != KOSDEC_MP2_OK)
        return result;
    if(bytes < info.bytes)
        return KOSDEC_MP2_NEED_INPUT;
    if(capacity < KOSDEC_MP2_FRAME_SAMPLES * info.channels)
        return KOSDEC_MP2_NEED_OUTPUT;
    if(d->channels && (d->channels != info.channels || d->rate != info.sample_rate))
        return KOSDEC_MP2_FORMAT_CHANGE;
#if defined(__sh__)
    uint32_t saved, known = 0x00040000u; /* Single precision, DN, round to nearest. */
    __asm__ volatile("sts fpscr,%0" : "=r"(saved));
    __asm__ volatile("lds %0,fpscr" : : "r"(known) : "memory");
#endif
    result = decode_frame(d, input, &info, pcm);
#if defined(__sh__)
    __asm__ volatile("lds %0,fpscr" : : "r"(saved) : "memory");
#endif
    if(result == KOSDEC_MP2_OK) {
        d->rate = info.sample_rate;
        d->channels = info.channels;
        *frame = info;
    }
    return result;
}
