#ifndef KOS_LIBVQ_METRIC_H
#define KOS_LIBVQ_METRIC_H

#include "vq_encode.h"

/* Positive quadratic distance on a 2x2 vector. The DC penalty is preserved
 * while the three Walsh detail terms receive progressively less weight. */
static inline unsigned vq_metric_error(const uint8_t *a, const uint8_t *b,
    unsigned stride, unsigned channels, vq_metric_t metric) {
    static const unsigned weights[4] = {3, 6, 2, 4};
    unsigned sum = 0;
    for (unsigned c = 0; c < channels; ++c) {
        int d[4];
        for (unsigned i = 0; i < 4; ++i)
            d[i] = (int)a[i * stride + c] - b[i * stride + c];
        unsigned s;
        if (metric & VQ_METRIC_FREQUENCY) {
            const int dc = d[0] + d[1] + d[2] + d[3];
            const int u = d[0] - d[1] + d[2] - d[3];
            const int v = d[0] + d[1] - d[2] - d[3];
            const int uv = d[0] - d[1] - d[2] + d[3];
            s = (4 * dc * dc + 2 * u * u + 2 * v * v + uv * uv + 8) / 16;
        } else {
            s = d[0]*d[0] + d[1]*d[1] + d[2]*d[2] + d[3]*d[3];
        }
        sum += s * ((metric & VQ_METRIC_WEIGHTED) ? weights[c] : 1u);
    }
    return sum;
}

int vq_train_grouped_metric(const uint8_t *rgb, const uint8_t *groups,
    size_t n, unsigned k, unsigned base, int mixed, vq_metric_t metric,
    uint8_t *book, uint8_t *indices, uint16_t counts[256]);

#endif
