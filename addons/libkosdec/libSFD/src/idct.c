/*
 * SH-4 IDCT for the libSFD float coefficient domain.
 * Copyright (c) 2026 Falco Girgis (original SH4ZAM implementation)
 * Copyright (c) 2026 Joseph Black (libSFD float integration)
 */
#include "idct.h"
#include <sh4zam/shz_matrix.h>

/* sqrt(2)*cos(k*pi/16), rounded by the compiler to binary32. The odd
   matrix is column-major. Native type alignment applies to this object. */
#define C1 1.3870398453221475f
#define C2 1.3065629648763766f
#define C3 1.1758756024193588f
#define C5 0.78569495838710235f
#define C6 0.54119610014619712f
#define C7 0.27589937928294306f
static const shz_mat4x4_t odd_basis = { .elem = {
     C1,  C3,  C5,  C7,
     C3, -C7, -C1, -C5,
     C5, -C1,  C7,  C3,
     C7, -C5,  C3, -C1
} };

static inline void transform(const float *a, size_t stride, float out[8]) {
    float p = a[0] + a[4 * stride];
    float q = a[0] - a[4 * stride];
    float r = C2 * a[2 * stride] + C6 * a[6 * stride];
    float s = C6 * a[2 * stride] - C2 * a[6 * stride];
    shz_vec4_t odd = shz_xmtrx_transform_vec4(shz_vec4_init(
        a[stride], a[3 * stride], a[5 * stride], a[7 * stride]));
    out[0] = p + r + odd.x;
    out[7] = p + r - odd.x;
    out[1] = q + s + odd.y;
    out[6] = q + s - odd.y;
    out[2] = q - s + odd.z;
    out[5] = q - s - odd.z;
    out[3] = p - r + odd.w;
    out[4] = p - r - odd.w;
}

static inline float round_float_residual(float biased) {
    float rounded = shz_truncf(biased);
    return rounded == 0.0f ? 0.0f : rounded;
}

/* Constant output selection is specialized into each public entry. */
SHZ_FORCE_INLINE int idct_batch(const float *coeff, void *residual,
                                size_t count, int float_output) {
    if(count > 6 || (count && (!coeff || !residual)))
        return -1;
    if(!count)
        return 0;

    shz_mat4x4_t saved;
    float rows[64], column[8];
    shz_xmtrx_store_4x4(&saved);
    shz_xmtrx_load_4x4(&odd_basis);
    for(size_t block = 0; block < count; ++block) {
        for(size_t y = 0; y < 8; ++y)
            transform(coeff + block * 64 + y * 8, 1, rows + y * 8);
        for(size_t x = 0; x < 8; ++x) {
            transform(rows + x, 8, column);
            for(size_t y = 0; y < 8; ++y) {
                float value = column[y] * 0.125f;
                /* Admitted domain gives |value| <= 16384, safely in range. */
                /* Preserve the legacy binary32 bias before truncation. This
                   is not mathematical nearest rounding at every half edge. */
                float biased = value + (value < 0.0f ? -0.5f : 0.5f);
                size_t index = block * 64 + y * 8 + x;
                if(float_output)
                    ((float *)residual)[index] = round_float_residual(biased);
                else
                    ((int16_t *)residual)[index] = (int16_t)biased;
            }
        }
    }
    shz_xmtrx_load_4x4(&saved);
    return 0;
}

int kosdec_sfd_private_idct_batch(const float *coeff, int16_t *residual, size_t count) {
    return idct_batch(coeff, residual, count, 0);
}

int kosdec_sfd_private_idct_batch_f32(const float *coeff, float *residual, size_t count) {
    return idct_batch(coeff, residual, count, 1);
}

#ifdef MEDIA_MPEG_IDCT_TEST
static kosdec_sfd_private_idct_fn test_dense;

void kosdec_sfd_test_idct_override(kosdec_sfd_private_idct_fn transform) {
    test_dense = transform;
}

/* Orthonormal one-dimensional IDCT weights for output positions 0, 2, 4, 6.
   Each non-DC coefficient is cos((2*x+1)*k*pi/16)/2. Reflect the odd terms
   to obtain the complementary positions. */
#define N0 0.35355339059327376220f
#define N1 0.49039264020161522456f
#define N2 0.46193976625564337806f
#define N3 0.41573480615127261854f
#define N5 0.27778511650980111237f
#define N6 0.19134171618254488586f
#define N7 0.09754516100806413392f
static const shz_mat4x4_t normalized_even = { .elem = {
    N0, N0, N0, N0, N0, -N0, N0, -N0, N2, -N6, -N2, N6, N6, N2, -N6, -N2
} };
static const shz_mat4x4_t normalized_odd = { .elem = {
    N1, N5, -N7, -N3, N3, -N1, N5, N7, N5, N7, -N3, N1, N7, N3, N1, N5
} };

static void normalized_pass(const float *input, float *transpose) {
    shz_vec4_t even[8];
    shz_xmtrx_load_4x4(&normalized_even);
    for(unsigned y = 0; y < 8; ++y) {
        const float *p = input + 8 * y;
        even[y] = shz_xmtrx_transform_vec4(shz_vec4_init(p[0], p[4], p[2], p[6]));
    }
    shz_xmtrx_load_4x4(&normalized_odd);
    for(unsigned y = 0; y < 8; ++y) {
        const float *p = input + 8 * y;
        shz_vec4_t odd = shz_xmtrx_transform_vec4(shz_vec4_init(p[1], p[3], p[5], p[7]));
        const float e[] = {even[y].x, even[y].y, even[y].z, even[y].w};
        const float o[] = {odd.x, odd.y, odd.z, odd.w};
        for(unsigned i = 0; i < 4; ++i) {
            transpose[16 * i + y] = e[i] + o[i];
            transpose[8 * (7 - 2 * i) + y] = e[i] - o[i];
        }
    }
}

void kosdec_sfd_test_idct_normalized_f32(const float *coeff, float *residual) {
    shz_mat4x4_t saved;
    float transpose[64];
    shz_xmtrx_store_4x4(&saved);
    normalized_pass(coeff, transpose);
    normalized_pass(transpose, residual);
    shz_xmtrx_load_4x4(&saved);
    for(unsigned i = 0; i < 64; ++i)
        residual[i] = shz_truncf(residual[i] + 512.5f) - 512.0f;
}
#endif

int kosdec_sfd_private_idct_block_f32(const float *coeff, float *residual,
                                     enum kosdec_sfd_idct_class kind) {
    if(!coeff || !residual || (unsigned)kind > KOSDEC_SFD_IDCT_DENSE)
        return -1;
    if(kind == KOSDEC_SFD_IDCT_DENSE) {
#ifdef MEDIA_MPEG_IDCT_TEST
        if(test_dense) {
            test_dense(coeff, residual);
            return 0;
        }
#endif
        return kosdec_sfd_private_idct_batch_f32(coeff, residual, 1);
    }

    /* Both passes have a constant DC basis. The validated coefficient
       domain makes this scale exact, with the same bias and truncation
       as the dense path. Neither shortcut needs matrix state. */
    float sample = 0.0f;
    if(kind == KOSDEC_SFD_IDCT_DC) {
        float value = coeff[0] * 0.125f;
        sample = round_float_residual(value + (value < 0.0f ? -0.5f : 0.5f));
    }
    for(unsigned i = 0; i < 64; ++i)
        residual[i] = sample;
    return 0;
}
