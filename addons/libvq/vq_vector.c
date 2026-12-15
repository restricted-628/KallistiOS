/* Direct-color representative rounding with vector-local color error. */
#include "vq_encode.h"

#include <errno.h>
#include <math.h>
#include <string.h>

int vq_quantize_legacy_vector(const uint32_t sums[16], unsigned count,
                             vq_format_t format, uint8_t rgba[16]) {
    static const unsigned bits[][4] = {
        [VQ_ARGB1555] = {5, 5, 5, 1},
        [VQ_RGB565]   = {5, 6, 5, 0},
        [VQ_ARGB4444] = {4, 4, 4, 4},
    };
    if (!sums || !rgba || !count || count > UINT32_MAX / 255u ||
        (unsigned)format > VQ_ARGB4444)
        return -EINVAL;
    for (unsigned i = 0; i < 16; ++i)
        if (sums[i] > count * 255u)
            return -EINVAL;

    int residual[4] = {0};
    const float inv_count = 1.0f / (float)count;
    uint8_t out[16];
    for (unsigned i = 0; i < 16; ++i) {
        unsigned channel = i % 4, depth = bits[format][channel];
        int target = (int)((double)sums[i] * inv_count + 0.5) + residual[channel];
        unsigned value = target < 0 ? 0 : target > 255 ? 255 : (unsigned)target;
        unsigned code = (value * ((1u << depth) - 1) + 127u) / 255u;
        unsigned decoded = value;
        if (depth == 1)
            decoded = code * 255u;
        else if (depth)
            decoded = (code << (8 - depth)) | (code >> (2 * depth - 8));
        out[i] = decoded;
        residual[channel] = (int)value - (int)decoded;
    }
    memcpy(rgba, out, sizeof(out));
    return 0;
}

int vq_legacy_metric_coordinates(const uint8_t rgba[16], vq_metric_t metric,
                                 float coordinates[16]) {
    if (!rgba || !coordinates || (unsigned)metric > VQ_METRIC_WEIGHTED_FREQUENCY)
        return -EINVAL;
    float features[4][4];
    static const double gain[4] = {.75, 1., .5, 1.};
    for (unsigned c = 0; c < 4; ++c) {
        for (unsigned t = 0; t < 4; ++t) {
            double weight = 1.;
            if (c != 3 && (metric & VQ_METRIC_WEIGHTED))
                weight = gain[c] * (.25 + (double)(.75f / 255.f) * rgba[t*4+3]);
            features[c][t] = (float)(rgba[t*4+c] * weight);
        }
        if (metric & VQ_METRIC_FREQUENCY) {
            const double a=features[c][0], b=features[c][1],
                         d=features[c][2], e=features[c][3];
            const float detail[3] = {
                (a-b+d-e)*.25, (a+b-d-e)*.25, (a-b-d+e)*.25
            };
            features[c][0] = (float)((a+b+d+e)*.25 + .5);
            for (unsigned i = 0; i < 3; ++i) {
                float warped = (float)pow(fabsf(detail[i]), .75);
                features[c][i+1] = 64.f + copysignf(warped, detail[i]);
            }
        }
    }
    memcpy(coordinates, features, sizeof(features));
    return 0;
}
