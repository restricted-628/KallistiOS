/* Copyright (C) 2026 Joseph Black */
/* Original PCM pitch conversion for the supported Dreamcast profile. */
#include "adx_pitch.h"
#include <stddef.h>

/* round(2^32 * (2^(2^i / 3072) - 1)), i = 0..11. Both pitch
   conversions use the same octave subdivisions. On SH-4 the high word
   of the unsigned product is one DMULU.L, with no FPU mode changes. */
static const uint32_t octave_steps[] = {
    0x000ec9ef, 0x001d94b9, 0x003b2cde, 0x00766769,
    0x00ed0596, 0x01dae6a0, 0x03b93e3a, 0x078059f4,
    0x0f38f92e, 0x1f59ac3c, 0x428a2f99, 0x965fea54,
};

static inline uint32_t raise_step(uint32_t value, unsigned i) {
    return value + (uint32_t)(((uint64_t)value * octave_steps[i]) >> 32);
}

/* Equivalent quantized results over the supported integer domains, not
   general-purpose approximations of log2 or exp2. Keep the ten guard bits:
   nine change the result at 31029 Hz. */
static int base_note_units(uint32_t rate) {
    const uint32_t limit = 1411200u << 10;
    uint32_t x = rate << 10;
    int note = 0;
    while(x <= limit / 2) {
        x *= 2;
        note += 3072;
    }
    for(int bit = 11; bit >= 0; --bit) {
        const uint32_t next = raise_step(x, bit);
        if(next <= limit) {
            x = next;
            note += 1 << bit;
        }
    }
    return note;
}

static unsigned fine_pitch(unsigned fraction) {
    uint32_t x = 1u << 30;
    /* Each half-unit is two steps in the 3072-entry octave. */
    for(unsigned bit = 1; fraction; ++bit, fraction >>= 1)
        if(fraction & 1)
            x = raise_step(x, bit);
    return (x >> 20) - 1024;
}

/* For integer source rates 8000..48000, the base note/fine value in
   1/256-semitone units is the mathematical floor plus one at these
   143 rates. These keys are derived from observed Play helper outputs. */
static const uint16_t rounded_up_rates[] = {
    8200, 8372, 8446, 8808, 8920, 9009, 9062, 10458, 10687, 10840, 11366,
    11628, 11649, 12162, 12206, 12325, 12541, 12575, 12689, 13209, 13383, 13544,
    13593, 13636, 13741, 14166, 14182, 14198, 14259, 14486, 14522, 14840, 15337,
    15389, 15511, 16103, 16227, 16238, 16271, 16400, 16744, 16892, 17509, 17616,
    17840, 18018, 18075, 18124, 18425, 18693, 18731, 18803, 19481, 19503, 19751,
    20138, 20883, 20916, 20968, 21139, 21249, 21297, 21374, 21461, 21597, 21680,
    22477, 22691, 22732, 23235, 23298, 24324, 24423, 24539, 24823, 25378, 25585,
    25637, 25963, 26051, 26305, 26418, 26766, 26881, 27088, 27482, 27625, 27775,
    28179, 28332, 28396, 28473, 28518, 28647, 28972, 29044, 30529, 30674, 30778,
    31022, 31029, 31637, 31687, 32454, 32542, 32800, 33488, 34229, 35018, 35232,
    35680, 35971, 36150, 36248, 36850, 37327, 37386, 37462, 37589, 37759, 38551,
    38673, 38962, 39006, 39333, 40577, 40687, 41832, 42278, 42748, 43194, 43233,
    43360, 43507, 43951, 45382, 45464, 46313, 46470, 46491, 46596, 46849, 47509,
};

static uint32_t pcm_pitch_rate(uint32_t source_rate, int units,
    unsigned min_hz, unsigned max_hz) {
    if(source_rate < 8000 || source_rate > 48000 || units < -6399 || units > 6399)
        return 0;

    int base_units = base_note_units(source_rate);
    const size_t count = sizeof(rounded_up_rates) / sizeof(rounded_up_rates[0]);
    size_t lo = 0, hi = count;
    while(lo < hi) {
        size_t middle = lo + (hi - lo) / 2;
        if(rounded_up_rates[middle] < source_rate)
            lo = middle + 1;
        else
            hi = middle;
    }
    if(lo < count && rounded_up_rates[lo] == source_rate)
        ++base_units;

    /* Note 60 is AICA unity. Floor the signed octave, then truncate the
       nonnegative remainder to the stock half-unit steps. */
    int pitch = 60 * 256 - base_units + units;
    int octave = (pitch < 0 ? pitch - 3071 : pitch) / 3072;
    unsigned fraction = (unsigned)(pitch - octave * 3072) / 2;
    unsigned fns = fine_pitch(fraction);
    unsigned octave_hz = octave < 0 ? 44100u >> -octave : 44100u << octave;

    /* The ordinary KOS writer floors the quotient. Use the regular
       interval and exclude aliases caused by overflow of the FNS field.
       For example, 11024 Hz encodes a word for approximately 5512 Hz. */
    unsigned rate = (octave_hz * (1024 + fns) + 1023) / 1024;
    const unsigned end = (octave_hz * (1025 + fns) + 1023) / 1024;
    if(rate < min_hz)
        rate = min_hz;
    return rate < end && rate <= max_hz ? rate : 0;
}

uint32_t media_adx_initial_pitch_rate(uint32_t source_rate, int units) {
    return pcm_pitch_rate(source_rate,units,8000,88200);
}

uint32_t media_adx_live_pitch_rate(uint32_t source_rate, int units) {
    return pcm_pitch_rate(source_rate,units,1889,186736);
}
