/* Copyright (C) 2026 Joseph Black */

#include "pvr_alpha_internal.h"

static unsigned ramp(unsigned code, unsigned start, unsigned step, unsigned cap) {
    unsigned value = code > start ? (code - start) * step : 0;
    return value > cap ? cap : value;
}

static uint8_t three_opacity(unsigned code) {
    return code >= 125 ? 255 : (uint8_t)ramp(code, 8, 8, 128);
}

static uint8_t three_display_y(unsigned code) {
    if(code <= 15)
        return 0;
    if(code < 128)
        return (uint8_t)((code - 15) * 256 / 113);
    if(code <= 144)
        return 255;
    /* The high band runs backward. The boundary uses the value below
       each exact integer division point. */
    return (uint8_t)(((256 - code) * 256 - 1) / 112);
}

static uint8_t five_opacity(unsigned code) {
    if(code >= 175)
        return 255;
    return (uint8_t)(ramp(code, 8, 8, 64) + ramp(code, 32, 4, 64) +
        ramp(code, 80, 4, 64) + ramp(code, 160, 4, 64));
}

static uint8_t five_display_y(unsigned code) {
    if(code < 40)
        return (uint8_t)ramp(code, 16, 4, 60);
    if(code < 88)
        return (uint8_t)ramp(code, 48, 4, 124);
    if(code < 168)
        return (uint8_t)ramp(code, 96, 3, 189);
    return code < 176 ? 0 : (uint8_t)(8 + (code - 176) * 3);
}

void sfd_pvr_alpha_init(struct sfd_pvr_alpha_curves *three,
    struct sfd_pvr_alpha_curves *five) {
    for(unsigned code = 0; code < SFD_PVR_LUMA_LEVELS; ++code) {
        three->opacity[code] = three_opacity(code);
        three->display_y[code] = three_display_y(code);
        five->opacity[code] = five_opacity(code);
        five->display_y[code] = five_display_y(code);
    }
}

bool sfd_pvr_alpha_quantize(const float *alpha, uint8_t *out) {
    for(unsigned i = 0; i < SFD_PVR_LUMA_LEVELS; ++i) {
        float value = alpha[i];
        if(!(value >= 0.0f && value <= 1.0f))
            return false;
        out[i] = (uint8_t)(value * 255.0f);
    }
    return true;
}

static unsigned three_bank_sample(unsigned bank, unsigned code) {
    if(bank == 0)
        return code * 32;
    if(bank == 1) {
        if(code < 16)
            return 0;
        return code >= 128 ? 255 : (code - 16) * 256 / 112;
    }
    return code < 144 ? 255 : 253 - (code - 144) * 256 / 112;
}

bool sfd_pvr_alpha_update_three(uint8_t *opacity, unsigned bank, const float *alpha) {
    static const unsigned boundaries[] = {0, 8, 136, SFD_PVR_LUMA_LEVELS};
    if(bank >= 3)
        return false;
    uint8_t samples[SFD_PVR_LUMA_LEVELS];
    if(alpha && !sfd_pvr_alpha_quantize(alpha, samples))
        return false;
    for(unsigned code = boundaries[bank]; code < boundaries[bank + 1]; ++code)
        opacity[code] = alpha ? samples[three_bank_sample(bank, code)] : three_opacity(code);
    return true;
}
