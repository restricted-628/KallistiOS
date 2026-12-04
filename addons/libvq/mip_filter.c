/* Independent host mip filters. Alpha is averaged in coverage space;
 * RGB is filtered premultiplied so transparent texels do not bleed. */
#include "mip_filter.h"
#include <complex.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>

static int edge_index(int x, int width, stbir_edge edge) {
    if (x >= 0 && x < width)
        return x;
    switch (edge) {
    case STBIR_EDGE_WRAP: return x < 0 ? width - 1 : 0;
    case STBIR_EDGE_REFLECT: return x < 0 ? 1 : width - 2;
    case STBIR_EDGE_ZERO: return -1;
    default: return x < 0 ? 0 : width - 1;
    }
}

static void spatial(const pxlABGR8888 *src, unsigned n, pxlABGR8888 *dst,
                    stbir_edge edge, bool wider) {
    static const unsigned weights[4] = {1, 2, 2, 1};
    int count = wider ? 4 : 2, offset = wider ? -1 : 0, size = 2 * n;
    unsigned sumw = wider ? 36 : 4;
    for (unsigned y = 0; y < n; ++y)
        for (unsigned x = 0; x < n; ++x) {
            unsigned a = 0, r = 0, g = 0, b = 0;
            for (int j = 0; j < count; ++j)
                for (int i = 0; i < count; ++i) {
                    int sx = edge_index((int)(2 * x) + i + offset, size, edge);
                    int sy = edge_index((int)(2 * y) + j + offset, size, edge);
                    if (sx < 0 || sy < 0)
                        continue;
                    pxlABGR8888 p = src[sy * size + sx];
                    unsigned wa = p.a * (wider ? weights[i] * weights[j] : 1u);
                    r += wa * p.r; g += wa * p.g; b += wa * p.b; a += wa;
                }
            dst[y * n + x] = (pxlABGR8888){.a = (a + sumw / 2) / sumw,
                .r = a ? (r + a / 2) / a : 0, .g = a ? (g + a / 2) / a : 0,
                .b = a ? (b + a / 2) / a : 0};
        }
}

static void fft(double complex *p, unsigned n, bool inverse) {
    const double tau = 6.283185307179586476925286766559;
    for (unsigned i = 1, j = 0; i < n; ++i) {
        unsigned bit = n >> 1;
        while (j & bit) {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if (i < j) {
            double complex tmp = p[i]; p[i] = p[j]; p[j] = tmp;
        }
    }
    for (unsigned span = 2; span <= n; span *= 2) {
        double theta = (inverse ? tau : -tau) / span;
        double complex inc = cos(theta) + I * sin(theta);
        for (unsigned i = 0; i < n; i += span) {
            double complex phase = 1;
            for (unsigned j = 0; j < span / 2; ++j) {
                double complex a = p[i + j], b = phase * p[i + j + span / 2];
                p[i + j] = a + b;
                p[i + j + span / 2] = a - b;
                phase *= inc;
            }
        }
    }
}

static void low_pass(double complex *row, const double *gain, unsigned n,
                     unsigned input) {
    for (unsigned x = input; x < n; ++x)
        row[x] = row[n - 1 - x];
    fft(row, n, false);
    for (unsigned x = 0; x < n; ++x)
        row[x] *= gain[x];
    fft(row, n, true);
}

static uint8_t byte(double x) {
    return (uint8_t)(x < 0 ? 0 : x > 255 ? 255 : x + 0.5);
}

/* Separable spectral low-pass, with a 3/4-to-Nyquist cosine rolloff
 * and half-texel centered decimation. This is not an SDK FFT port. */
static int fourier(const pxlABGR8888 *src, unsigned n, pxlABGR8888 *dst,
                   stbir_edge edge) {
    if (edge != STBIR_EDGE_WRAP && edge != STBIR_EDGE_REFLECT)
        return -EINVAL;
    unsigned input = 2 * n, len = edge == STBIR_EDGE_WRAP ? input : 2 * input;
    double complex *row = malloc(len * sizeof(*row));
    double *gain = malloc(len * sizeof(*gain));
    double *tmp = malloc(input * n * sizeof(*tmp));
    double *alpha = malloc(n * n * sizeof(*alpha));
    if (!row || !gain || !tmp || !alpha) {
        free(row); free(gain); free(tmp); free(alpha);
        return -ENOMEM;
    }
    for (unsigned x = 0; x < len; ++x) {
        double f = (double)(x <= len / 2 ? x : len - x) / (len / 4.0);
        gain[x] = f <= 0.75 ? 1 : f >= 1 ? 0 :
            0.5 * (1 + cos(3.14159265358979323846 * (f - 0.75) * 4));
    }
    for (unsigned c = 0; c < 4; ++c) {
        for (unsigned y = 0; y < input; ++y) {
            for (unsigned x = 0; x < input; ++x) {
                pxlABGR8888 p = src[y * input + x];
                row[x] = c == 0 ? p.a : p.a * (c == 1 ? p.r : c == 2 ? p.g : p.b);
            }
            low_pass(row, gain, len, input);
            for (unsigned x = 0; x < n; ++x)
                tmp[y * n + x] = creal(row[2 * x] + row[2 * x + 1]) / (2 * len);
        }
        for (unsigned x = 0; x < n; ++x) {
            for (unsigned y = 0; y < input; ++y)
                row[y] = tmp[y * n + x];
            low_pass(row, gain, len, input);
            for (unsigned y = 0; y < n; ++y) {
                unsigned i = y * n + x;
                double v = creal(row[2 * y] + row[2 * y + 1]) / (2 * len);
                if (c == 0) {
                    alpha[i] = v;
                    dst[i].a = byte(v);
                } else {
                    uint8_t value = dst[i].a ? byte(v / alpha[i]) : 0;
                    if (c == 1) dst[i].r = value;
                    if (c == 2) dst[i].g = value;
                    if (c == 3) dst[i].b = value;
                }
            }
        }
    }
    free(row); free(gain); free(tmp); free(alpha);
    return 0;
}

int vq_mip_reduce(pteMipGen method, stbir_edge edge, const pxlABGR8888 *src,
                  unsigned n, pxlABGR8888 *dst) {
    if (method == PTE_MIP_FOURIER)
        return fourier(src, n, dst, edge);
    if (method == PTE_MIP_LEGACY) {
        /* Legacy cooker: box-average every channel independently, including
         * RGB in transparent texels. The other box mode preserves coverage. */
        for (unsigned y = 0; y < n; ++y)
            for (unsigned x = 0; x < n; ++x) {
                const unsigned a = 2*(y*2*n+x);
                const unsigned b = a+2*n;
                const uint8_t *row0 = (const uint8_t *)(src+a);
                const uint8_t *row1 = (const uint8_t *)(src+b);
                uint8_t *out = (uint8_t *)(dst+y*n+x);
                for (unsigned c = 0; c < 4; ++c)
                    out[c] = (row0[c]+row0[c+4]+row1[c]+row1[c+4]+2)/4;
            }
        return 0;
    }
    spatial(src, n, dst, edge, method == PTE_MIP_FILTER4);
    return 0;
}
