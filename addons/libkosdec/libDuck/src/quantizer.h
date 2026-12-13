/* Copyright (C) 2026 Joseph Black */
#ifndef KOSDEC_DUCK_QUANTIZER_H
#define KOSDEC_DUCK_QUANTIZER_H

#include <stdint.h>

/* IMA ADPCM quantizer steps and magnitude adaptation. */
#define DUCK_SCALES(X) \
    X(0, 7) X(1, 8) X(2, 9) X(3, 10) X(4, 11) \
    X(5, 12) X(6, 13) X(7, 14) X(8, 16) X(9, 17) \
    X(10, 19) X(11, 21) X(12, 23) X(13, 25) X(14, 28) \
    X(15, 31) X(16, 34) X(17, 37) X(18, 41) X(19, 45) \
    X(20, 50) X(21, 55) X(22, 60) X(23, 66) X(24, 73) \
    X(25, 80) X(26, 88) X(27, 97) X(28, 107) X(29, 118) \
    X(30, 130) X(31, 143) X(32, 157) X(33, 173) X(34, 190) \
    X(35, 209) X(36, 230) X(37, 253) X(38, 279) X(39, 307) \
    X(40, 337) X(41, 371) X(42, 408) X(43, 449) X(44, 494) \
    X(45, 544) X(46, 598) X(47, 658) X(48, 724) X(49, 796) \
    X(50, 876) X(51, 963) X(52, 1060) X(53, 1166) X(54, 1282) \
    X(55, 1411) X(56, 1552) X(57, 1707) X(58, 1878) X(59, 2066) \
    X(60, 2272) X(61, 2499) X(62, 2749) X(63, 3024) X(64, 3327) \
    X(65, 3660) X(66, 4026) X(67, 4428) X(68, 4871) X(69, 5358) \
    X(70, 5894) X(71, 6484) X(72, 7132) X(73, 7845) X(74, 8630) \
    X(75, 9493) X(76, 10442) X(77, 11487) X(78, 12635) X(79, 13899) \
    X(80, 15289) X(81, 16818) X(82, 18500) X(83, 20350) X(84, 22385) \
    X(85, 24623) X(86, 27086) X(87, 29794) X(88, 32767)

/* The host encoder also needs the unscaled steps for its search. */
#define SCALE(i, s) [i] = s,
static const int16_t scale[89] = { DUCK_SCALES(SCALE) };
#undef SCALE

/* Each 32-byte row holds all eight magnitudes for one predictor index.
   Round the positive step down before applying the sign. The largest
   step (61438) fits in 16 bits. The low byte holds the next index. */
#define UP(i, n) ((i) + (n) > 88 ? 88 : (i) + (n))
#define ENTRY(s, factor, next) ((((s) * (factor) / 8) << 8) | (next))
#define ROW(i, s) [i] = { \
    ENTRY(s, 1, (i) ? (i)-1 : 0), ENTRY(s, 3, (i) ? (i)-1 : 0), \
    ENTRY(s, 5, (i) ? (i)-1 : 0), ENTRY(s, 7, (i) ? (i)-1 : 0), \
    ENTRY(s, 9, UP(i, 2)), ENTRY(s, 11, UP(i, 4)), \
    ENTRY(s, 13, UP(i, 6)), ENTRY(s, 15, UP(i, 8)) },
static const uint32_t steps[89][8] = { DUCK_SCALES(ROW) };
#undef ROW
#undef ENTRY
#undef UP
#undef DUCK_SCALES

typedef struct { int sample, index; } channel_t;

static int expand(channel_t *ch, unsigned bits) {
    uint32_t packed = steps[ch->index][bits & 7];
    int step = packed >> 8;
    int sample = ch->sample + ((bits & 8) ? -step : step);
    ch->index = packed & 255;
    if((unsigned)(sample + 32768) > 65535)
        sample = sample < 0 ? -32768 : 32767;
    ch->sample = sample;
    return sample;
}

#endif
