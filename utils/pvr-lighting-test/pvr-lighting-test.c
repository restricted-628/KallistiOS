/* KallistiOS ##version##

   Host-side PVR lighting contract tests.
   Copyright (C) 2026 Joseph Black
*/

#include <dc/pvr_lighting.h>
#include <sh4zam/shz_scalar.h>

#include <assert.h>
#include <errno.h>
#include <float.h>
#include <math.h>
#include <stdalign.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int close_enough(float actual, float expected) {
    return isfinite(actual) && fabsf(actual - expected) <= 0.00002f;
}

static void test_normal_matrix(void) {
    alignas(8) matrix_t transform = {
        { 2.0f, 0.0f, 0.0f, 0.0f },
        { 0.0f, 3.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 4.0f, 0.0f },
        { 7.0f, 8.0f, 9.0f, 1.0f }
    };
    pvr_normal_matrix_t normal;
    pvr_normal_matrix_t unchanged;

    assert(pvr_normal_matrix_build(&normal, &transform) == 0);
    assert(close_enough(normal.column[0][0], 0.5f));
    assert(close_enough(normal.column[1][1], 1.0f / 3.0f));
    assert(close_enough(normal.column[2][2], 0.25f));
    assert(normal.column[1][0] == 0.0f && normal.column[2][0] == 0.0f);

    /* A shear catches accidental inverse-without-transpose storage. The
       transformed normal (1,-2,0) remains perpendicular to A*(0,1,0). */
    transform[0][0] = 1.0f;
    transform[1][0] = 2.0f;
    transform[1][1] = 1.0f;
    transform[2][2] = 1.0f;
    assert(pvr_normal_matrix_build(&normal, &transform) == 0);
    assert(close_enough(normal.column[0][0], 1.0f));
    assert(close_enough(normal.column[0][1], -2.0f));
    assert(close_enough(normal.column[1][0], 0.0f));
    assert(close_enough(normal.column[1][1], 1.0f));

    memset(&normal, 0x5a, sizeof(normal));
    memcpy(&unchanged, &normal, sizeof(normal));
    transform[2][2] = 0.0f;
    errno = 0;
    assert(pvr_normal_matrix_build(&normal, &transform) == -1);
    assert(errno == ERANGE && memcmp(&normal, &unchanged, sizeof(normal)) == 0);
}

static void test_normal_transform(void) {
    alignas(8) matrix_t transform = {
        { 2.0f, 0.0f, 0.0f, 0.0f },
        { 0.0f, 3.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 4.0f, 0.0f },
        { 0.0f, 0.0f, 0.0f, 1.0f }
    };
    pvr_normal_matrix_t matrix;
    vector_t input[3] = {
        { 1.0f, 1.0f, 0.0f, 4.0f },
        { 0.0f, 0.0f, 1.0f, 5.0f },
        { 0.0f, 0.0f, 0.0f, 6.0f }
    };
    vector_t output[3];
    vector_t unchanged;
    pvr_normal_stream_t stream = { input, 2, sizeof(vector_t) };
    pvr_normal_result_t result;

    assert(pvr_normal_matrix_build(&matrix, &transform) == 0);
    assert(pvr_normal_transform(output, 3, &stream, &matrix, &result) == 0);
    assert(result.transformed_normals == 2);
    assert(close_enough(output[0].x, 0.83205029f));
    assert(close_enough(output[0].y, 0.55470020f));
    assert(close_enough(output[0].z, 0.0f) && output[0].w == 0.0f);
    assert(close_enough(output[1].z, 1.0f) && output[1].w == 0.0f);

    /* Exact canonical in-place operation is supported. */
    stream.normal_count = 1;
    assert(pvr_normal_transform(input, 3, &stream, &matrix, NULL) == 0);
    assert(close_enough(input[0].x, 0.83205029f));

    stream.normals = input + 2;
    stream.normal_count = 1;
    memset(output, 0x5a, sizeof(output));
    memcpy(&unchanged, output, sizeof(unchanged));
    errno = 0;
    assert(pvr_normal_transform(output, 3, &stream, &matrix, &result) == -1);
    assert(errno == EDOM && result.transformed_normals == 0);
    assert(memcmp(output, &unchanged, sizeof(unchanged)) == 0);
}

static void test_color_pack(void) {
    uint32_t color = UINT32_C(0x5a5a5a5a);
    unsigned char unaligned[sizeof(uint32_t) + 1u];

    assert(pvr_color_pack_argb(&color, 1.0f, 0.5f, 0.0f, -1.0f) == 0);
    assert(color == UINT32_C(0xff800000));
    assert(pvr_color_pack_argb(&color, 2.0f, 2.0f, 0.25f, 1.0f) == 0);
    assert(color == UINT32_C(0xffff40ff));

    color = UINT32_C(0x5a5a5a5a);
    errno = 0;
    assert(pvr_color_pack_argb(&color, 1.0f, NAN, 0.0f, 0.0f) == -1);
    assert(errno == EDOM && color == UINT32_C(0x5a5a5a5a));

    errno = 0;
    assert(pvr_color_pack_argb(NULL, 1.0f, 1.0f, 1.0f, 1.0f) == -1);
    assert(errno == EINVAL);
    errno = 0;
    assert(pvr_color_pack_argb((uint32_t *)(void *)(unaligned + 1),
                               1.0f, 1.0f, 1.0f, 1.0f) == -1);
    assert(errno == EINVAL);
}

static void test_environment_map(void) {
    vector_t normal = { 0.0f, 0.0f, 1.0f, 0.0f };
    float uv[2] = { -1.0f, -1.0f };
    float unchanged[2];

    assert(pvr_environment_map_uv(uv, &normal) == 0);
    assert(close_enough(uv[0], 0.5f) && close_enough(uv[1], 0.5f));

    normal.x = 1.0f;
    normal.z = 0.0f;
    assert(pvr_environment_map_uv(uv, &normal) == 0);
    assert(close_enough(uv[0], 1.0f) && close_enough(uv[1], 0.5f));

    normal.x = 0.0f;
    normal.y = 1.0f;
    assert(pvr_environment_map_uv(uv, &normal) == 0);
    assert(close_enough(uv[0], 0.5f) && close_enough(uv[1], 0.0f));

    memcpy(unchanged, uv, sizeof(uv));
    normal.y = 0.5f;
    errno = 0;
    assert(pvr_environment_map_uv(uv, &normal) == -1);
    assert(errno == EDOM && memcmp(uv, unchanged, sizeof(uv)) == 0);
}

static void initialize_lighting(pvr_light_t lights[2],
                                pvr_lighting_context_t *context) {
    memset(lights, 0, 2 * sizeof(*lights));
    lights[0].kind = PVR_LIGHT_DIRECTIONAL;
    lights[0].source.direction.z = 2.0f;
    lights[0].color.x = 1.0f;
    lights[0].color.y = 1.0f;
    lights[0].color.z = 1.0f;
    lights[0].intensity = 0.5f;

    lights[1].kind = PVR_LIGHT_POINT;
    lights[1].source.position.z = 2.0f;
    lights[1].color.x = 1.0f;
    lights[1].intensity = 1.0f;
    lights[1].attenuation_constant = 1.0f;
    lights[1].range = 3.0f;

    memset(context, 0, sizeof(*context));
    context->ambient[0] = 0.1f;
    context->ambient[1] = 0.1f;
    context->ambient[2] = 0.1f;
    context->lights = lights;
    context->light_count = 2;
}

static void test_lighting(void) {
    pvr_light_t lights[2];
    pvr_lighting_context_t context;
    pvr_lighting_sample_t samples[2] = {
        {
            .position = { 0.0f, 0.0f, 0.0f, 1.0f },
            .normal = { 0.0f, 0.0f, 1.0f, 0.0f },
            .color = { 1.0f, 0.5f, 0.25f, 0.75f }
        },
        {
            .position = { 0.0f, 0.0f, 0.0f, 1.0f },
            .normal = { 0.0f, 0.0f, -1.0f, 0.0f },
            .color = { 1.0f, 0.5f, 0.25f, 0.75f }
        }
    };
    pvr_lighting_stream_t stream = {
        samples, 2, sizeof(pvr_lighting_sample_t)
    };
    pvr_lighting_result_t result;
    uint32_t output[2];
    uint32_t unchanged[2];

    initialize_lighting(lights, &context);
    assert(pvr_lighting_apply(output, 2, &stream, &context, &result) == 0);
    assert(result.shaded_samples == 2);
    assert(output[0] == UINT32_C(0xbfff4d26));
    assert(output[1] == UINT32_C(0xbf1a0d06));

    /* A saturated light with a zero channel must not form 0 * infinity. */
    lights[1].intensity = FLT_MAX;
    assert(pvr_lighting_apply(output, 2, &stream, &context, &result) == 0);
    assert(output[0] == UINT32_C(0xbfff4d26));
    lights[1].intensity = 1.0f;

    /* A malformed sample reports a valid output prefix. */
    samples[1].normal.z = 0.5f;
    output[0] = UINT32_C(0xaaaaaaaa);
    output[1] = UINT32_C(0x5a5a5a5a);
    errno = 0;
    assert(pvr_lighting_apply(output, 2, &stream, &context, &result) == -1);
    assert(errno == EDOM && result.shaded_samples == 1);
    assert(output[0] == UINT32_C(0xbfff4d26));
    assert(output[1] == UINT32_C(0x5a5a5a5a));

    /* Context validation completes before any caller output is published. */
    samples[1].normal.z = -1.0f;
    memcpy(unchanged, output, sizeof(output));
    lights[0].color.x = NAN;
    errno = 0;
    assert(pvr_lighting_apply(output, 2, &stream, &context, &result) == -1);
    assert(errno == EINVAL && result.shaded_samples == 0);
    assert(memcmp(output, unchanged, sizeof(output)) == 0);
}

/* Match the selected runtime backend, not an idealized libm power curve.
   Volatile inputs prevent the upstream constant-expression builtin path. */
static uint32_t expected_specular(float cosine, float exponent) {
    volatile float x = cosine;
    volatile float p = exponent;
    float power = cosine > 0.0f ? shz_powf(x, p) : 0.0f;
    uint32_t packed;

    assert(isfinite(power) && power >= 0.0f);
    assert(pvr_color_pack_argb(&packed, 0.0f, power * 0.5f,
                               power * 0.25f, power * 0.125f) == 0);
    return packed;
}

static void test_extended_lighting(void) {
    pvr_light_t lights[2];
    pvr_light_t reversed[2];
    pvr_lighting_context_t basic_context;
    pvr_lighting_sample_t basic_sample;
    pvr_lighting_stream_t basic_stream;
    pvr_lighting_extended_context_t context;
    pvr_lighting_extended_sample_t samples[2];
    pvr_lighting_extended_stream_t stream;
    pvr_lighting_output_t output[2];
    pvr_lighting_output_t unchanged[2];
    pvr_lighting_result_t result;

    memset(lights, 0, sizeof(lights));
    lights[0].kind = PVR_LIGHT_DIRECTIONAL;
    lights[0].source.direction.z = 1.0f;
    lights[0].color.x = 1.0f;
    lights[0].color.y = 1.0f;
    lights[0].color.z = 1.0f;
    lights[0].intensity = 0.5f;
    lights[1] = lights[0];
    lights[1].color.y = 0.0f;
    lights[1].color.z = 0.0f;
    lights[1].intensity = -0.25f;

    /* The existing minimal path retains its nonnegative-light contract. */
    memset(&basic_context, 0, sizeof(basic_context));
    memset(&basic_sample, 0, sizeof(basic_sample));
    basic_context.lights = lights + 1;
    basic_context.light_count = 1;
    basic_sample.normal.z = 1.0f;
    basic_stream.samples = &basic_sample;
    basic_stream.sample_count = 1;
    basic_stream.stride = sizeof(basic_sample);
    errno = 0;
    assert(pvr_lighting_apply((uint32_t *)output, 1, &basic_stream,
                              &basic_context, NULL) == -1);
    assert(errno == EINVAL);

    memset(&context, 0, sizeof(context));
    context.flags = PVR_LIGHTING_EXTENDED_SPECULAR;
    context.ambient[0] = 0.25f;
    context.ambient[1] = 0.25f;
    context.ambient[2] = 0.25f;
    context.lights = lights;
    context.light_count = 2;
    context.view_position.z = 10.0f;
    context.specular_exponent = 17.0f;
    context.depth_near = 0.0f;
    context.depth_far = 20.0f;
    context.depth_near_factor = 1.0f;
    context.depth_far_factor = 0.2f;

    memset(samples, 0, sizeof(samples));
    samples[0].normal.z = 1.0f;
    samples[0].diffuse[0] = 1.0f;
    samples[0].diffuse[1] = 0.5f;
    samples[0].diffuse[2] = 0.25f;
    samples[0].diffuse[3] = 0.8f;
    samples[0].specular[0] = 1.0f;
    samples[0].specular[1] = 0.5f;
    samples[0].specular[2] = 0.25f;
    samples[0].specular_intensity = 1.0f;
    samples[1] = samples[0];
    stream.samples = samples;
    stream.sample_count = 1;
    stream.stride = sizeof(*samples);

    assert(pvr_lighting_apply_extended(output, 2, &stream, &context,
                                       &result) == 0);
    assert(result.shaded_samples == 1);
    assert(output[0].argb == UINT32_C(0xcc806030));
    assert(output[0].oargb == expected_specular(1.0f, 17.0f));

    /* Exercise unit and off-axis highlights across supported integer and
       fractional shininess. Bright approximate results saturate only when
       packed; we intentionally do not normalize the SH4ZAM power curve. */
    {
        const float exponents[] = { 1.0f, 2.0f, 8.5f, 32.0f, 128.0f };
        const float cosines[] = { 0.0f, 0.5f, 0.95f, 0.99f, 1.0f };
        for(size_t i = 0; i < sizeof(exponents) / sizeof(*exponents); ++i) {
            context.specular_exponent = exponents[i];
            for(size_t j = 0; j < sizeof(cosines) / sizeof(*cosines); ++j) {
                samples[0].normal.x = sqrtf(1.0f - cosines[j] * cosines[j]);
                samples[0].normal.z = cosines[j];
                assert(pvr_lighting_apply_extended(output, 2, &stream, &context,
                                                   NULL) == 0);
                assert(output[0].oargb == expected_specular(cosines[j], exponents[i]));
            }
        }
        /* At unit cosine the new power kernel gives exactly 1 even at
           exponent 128. Exercise packing saturation with a bright light. */
        assert(output[0].oargb == UINT32_C(0x00804020));
        lights[0].intensity = 8.0f;
        assert(pvr_lighting_apply_extended(output, 2, &stream, &context,
                                           NULL) == 0);
        assert(output[0].oargb == UINT32_C(0x00ffffff));
        lights[0].intensity = 0.5f;
        samples[0].normal.x = 0.0f;
        samples[0].normal.z = 1.0f;
        context.specular_exponent = 17.0f;
        assert(pvr_lighting_apply_extended(output, 2, &stream, &context, NULL) == 0);
    }

    /* Swapping these exact bright/dark terms must not expose intermediate
       saturation between lights. */
    reversed[0] = lights[1];
    reversed[1] = lights[0];
    context.lights = reversed;
    assert(pvr_lighting_apply_extended(output + 1, 1, &stream, &context,
                                       NULL) == 0);
    assert(memcmp(output, output + 1, sizeof(*output)) == 0);
    context.lights = lights;

    context.flags |= PVR_LIGHTING_EXTENDED_DEPTH_CUE_ALPHA;
    assert(pvr_lighting_apply_extended(output, 2, &stream, &context,
                                       &result) == 0);
    assert(output[0].argb == UINT32_C(0x7a806030));
    assert(output[0].oargb == expected_specular(1.0f, 17.0f));

    /* A malformed later sample retains the complete first output. */
    stream.sample_count = 2;
    samples[1].normal.z = 0.5f;
    output[0].argb = output[0].oargb = UINT32_C(0xaaaaaaaa);
    output[1].argb = output[1].oargb = UINT32_C(0x5a5a5a5a);
    errno = 0;
    assert(pvr_lighting_apply_extended(output, 2, &stream, &context,
                                       &result) == -1);
    assert(errno == EDOM && result.shaded_samples == 1);
    assert(output[0].argb == UINT32_C(0x7a806030));
    assert(output[1].argb == UINT32_C(0x5a5a5a5a));

    /* Complete context validation is failure-atomic. */
    stream.sample_count = 1;
    memcpy(unchanged, output, sizeof(output));
    context.specular_exponent = 0.0f;
    errno = 0;
    assert(pvr_lighting_apply_extended(output, 2, &stream, &context,
                                       &result) == -1);
    assert(errno == EINVAL && result.shaded_samples == 0);
    assert(memcmp(output, unchanged, sizeof(output)) == 0);
}


/* The ordinary scalar entries remain the result/error oracle. Deliberately
   include non-unit light directions so normalization cannot be a no-op. */
static void compare_prepared(pvr_lighting_context_t *basic,
        pvr_lighting_extended_context_t *extended,
        pvr_lighting_sample_t *samples,
        pvr_lighting_extended_sample_t *extended_samples, size_t count) {
    pvr_light_t basic_storage[9], extended_storage[9];
    pvr_lighting_prepared_t prepared;
    pvr_lighting_extended_prepared_t prepared_extended;
    pvr_lighting_stream_t stream = { samples, count, sizeof(*samples) };
    pvr_lighting_extended_stream_t es = {
        extended_samples, count, sizeof(*extended_samples)
    };
    uint32_t a[18], b[18];
    pvr_lighting_output_t ea[18], eb[18];
    pvr_lighting_result_t ra, rb;
    int rc, error;

    assert(pvr_lighting_prepare(&prepared, basic_storage, 9, basic) == 0);
    assert(pvr_lighting_prepare_extended(&prepared_extended,
                                         extended_storage, 9, extended) == 0);
    memset(a, 0xa5, sizeof(a)); memset(b, 0xa5, sizeof(b));
    errno = 0;
    rc = pvr_lighting_apply(a, 17, &stream, basic, &ra); error = errno;
    errno = 0;
    assert(pvr_lighting_apply_prepared(b, 17, &stream, &prepared, &rb) == rc);
    assert(errno == error && ra.shaded_samples == rb.shaded_samples);
    assert(memcmp(a, b, sizeof(a)) == 0);
    memset(ea, 0xa5, sizeof(ea)); memset(eb, 0xa5, sizeof(eb));
    errno = 0;
    rc = pvr_lighting_apply_extended(ea, 17, &es, extended, &ra); error = errno;
    errno = 0;
    assert(pvr_lighting_apply_extended_prepared(eb, 17, &es,
                                      &prepared_extended, &rb) == rc);
    assert(errno == error && ra.shaded_samples == rb.shaded_samples);
    assert(memcmp(ea, eb, sizeof(ea)) == 0);
}

static void test_prepared_lighting(void) {
    pvr_light_t lights[9], signed_lights[9];
    pvr_lighting_sample_t samples[17];
    pvr_lighting_extended_sample_t extended_samples[17];
    pvr_lighting_context_t basic = { { 0.125f, 1.25f, 0 }, lights, 0 };
    pvr_lighting_extended_context_t extended = {
        .flags = PVR_LIGHTING_EXTENDED_SPECULAR | PVR_LIGHTING_EXTENDED_DEPTH_CUE_ALPHA,
        .ambient = { 0.125f, 1.25f, 0 }, .lights = signed_lights,
        .view_position = { .z = 11 }, .specular_exponent = 3.5f,
        .depth_near = 1, .depth_far = 20,
        .depth_near_factor = 1, .depth_far_factor = 0.2f
    };
    memset(lights, 0, sizeof(lights));
    for(size_t i = 0; i < 9; ++i) {
        lights[i].kind = PVR_LIGHT_DIRECTIONAL;
        lights[i].source.direction = (vector_t){
            .x = (float)i - 3.5f, .y = 0.25f, .z = 1.7f + (float)i
        };
        lights[i].color = (vector_t){ .x = 0.1f, .y = 0.8f, .z = 0.3f };
        lights[i].intensity = 0.7f + (float)i;
        lights[i].attenuation_constant = 1;
        lights[i].attenuation_linear = 0.125f;
        lights[i].attenuation_quadratic = 0.01f;
        signed_lights[i] = lights[i];
        if(i & 1u) signed_lights[i].intensity *= -1;
    }
    memset(samples, 0, sizeof(samples));
    memset(extended_samples, 0, sizeof(extended_samples));
    for(size_t i = 0; i < 17; ++i) {
        samples[i].position.x = (float)i - 7;
        samples[i].normal = (vector_t){ .x = (i % 3 == 0) ? 1 : 0,
            .y = (i % 3 == 1) ? -1 : 0, .z = (i % 3 == 2) ? 1 : 0 };
        if(i % 4 == 3)
            samples[i].normal = (vector_t){ .x = 0.6f, .y = -0.8f };
        samples[i].color[0] = (float)i / 16;
        samples[i].color[1] = 0.51f;
        samples[i].color[2] = 1.3f;
        samples[i].color[3] = (float)i / 13;
        extended_samples[i].position = samples[i].position;
        extended_samples[i].normal = samples[i].normal;
        memcpy(extended_samples[i].diffuse, samples[i].color, sizeof(samples[i].color));
        extended_samples[i].specular[0] = 0.7f;
        extended_samples[i].specular[1] = 0.1f;
        extended_samples[i].specular[2] = 1;
        extended_samples[i].specular_intensity = (i & 1u) ? 1 : 0;
    }
    /* 0..9 lights, all short batch/tail sizes, then mixed directional/point. */
    for(unsigned mixed = 0; mixed < 2; ++mixed) {
        for(size_t n = 0; n <= 9; ++n) {
            basic.light_count = extended.light_count = n;
            for(size_t count = 0; count <= 17; ++count)
                compare_prepared(&basic, &extended, samples, extended_samples, count);
        }
        lights[1].kind = signed_lights[1].kind = PVR_LIGHT_POINT;
        lights[1].range = signed_lights[1].range = 4;
        lights[4].kind = signed_lights[4].kind = PVR_LIGHT_POINT;
        lights[4].source.position = signed_lights[4].source.position = samples[4].position;
    }
    for(size_t bad = 0; bad < 17; ++bad) {
        vector_t save = samples[bad].normal;
        samples[bad].normal.z = extended_samples[bad].normal.z = NAN;
        compare_prepared(&basic, &extended, samples, extended_samples, 17);
        samples[bad].normal = extended_samples[bad].normal = save;
    }
    samples[2].position.x = extended_samples[2].position.x = FLT_MAX;
    compare_prepared(&basic, &extended, samples, extended_samples, 17);
    samples[2].position.x = extended_samples[2].position.x = -5;
    signed_lights[0].intensity = FLT_MAX;
    signed_lights[0].color.z = FLT_MAX;
    compare_prepared(&basic, &extended, samples, extended_samples, 17);
}

static void test_prepared_lifetime(void) {
    pvr_light_t light = { .kind = PVR_LIGHT_DIRECTIONAL,
        .source.direction = { .z = 3 }, .color = { .x = 1 }, .intensity = 1 };
    pvr_light_t storage, saved_storage;
    pvr_lighting_context_t source = { { 0, 0, 0 }, &light, 1 };
    pvr_lighting_prepared_t prepared, saved;
    pvr_lighting_sample_t sample = {
        .normal = { .z = 1 }, .color = { 1, 1, 1, 1 }
    };
    pvr_lighting_stream_t stream = { &sample, 1, sizeof(sample) };
    pvr_lighting_result_t result;
    uint32_t a, b;
    assert(pvr_lighting_prepare(&prepared, &storage, 1, &source) == 0);
    assert(pvr_lighting_apply(&a, 1, &stream, &source, NULL) == 0);
    light.source.direction.z = -3;
    source.ambient[1] = 1;
    assert(pvr_lighting_apply_prepared(&b, 1, &stream, &prepared, NULL) == 0 && b == a);
    assert(pvr_lighting_prepare(&prepared, &storage, 1, &source) == 0);
    assert(pvr_lighting_apply_prepared(&b, 1, &stream, &prepared, NULL) == 0 && b != a);
    assert(pvr_lighting_apply(&a, 1, &stream, &source, NULL) == 0 && b == a);
    saved = prepared; saved_storage = storage;
    const float invalid[] = { 0, FLT_MIN, INFINITY, NAN, FLT_MAX };
    for(size_t i = 0; i < sizeof(invalid)/sizeof(*invalid); ++i) {
        light.source.direction.z = invalid[i];
        errno = 0;
        assert(pvr_lighting_prepare(&prepared, &storage, 1, &source) == -1 && errno == EINVAL);
        assert(memcmp(&prepared, &saved, sizeof(saved)) == 0);
        assert(memcmp(&storage, &saved_storage, sizeof(storage)) == 0);
        assert(pvr_lighting_apply_prepared(&b, 1, &stream, &prepared, NULL) == 0 && b == a);
    }
    light.source.direction.z = 3;
    assert(pvr_lighting_prepare(&prepared, &storage, 0, &source) == -1 && errno == ENOSPC);
    assert(pvr_lighting_prepare(&prepared, &light, 1, &source) == -1 && errno == EINVAL);
    assert(pvr_lighting_prepare(&prepared, &storage, 1, &prepared.context) == -1 && errno == EINVAL);
    light.intensity = -1;
    assert(pvr_lighting_prepare(&prepared, &storage, 1, &source) == -1 && errno == EINVAL);
    light.intensity = 1;
    assert(pvr_lighting_apply_prepared(&b, 0, &stream, &prepared, &result) == -1 && errno == ENOSPC && result.shaded_samples == 0);
    assert(pvr_lighting_apply_prepared(&b, 1, &stream, NULL, &result) == -1 && errno == EINVAL && result.shaded_samples == 0);
    stream.stride--;
    assert(pvr_lighting_apply_prepared(&b, 1, &stream, &prepared, NULL) == -1 && errno == EINVAL);
    source.lights = NULL; source.light_count = 0;
    assert(pvr_lighting_prepare(&prepared, NULL, 0, &source) == 0);
    assert(prepared.context.light_count == 0);
}

static void test_prepared_extended_lifetime(void) {
    pvr_light_t light = { .kind = PVR_LIGHT_DIRECTIONAL,
        .source.direction = { .z = 3 }, .color = { .x = 1 }, .intensity = -0.25f };
    pvr_light_t storage, saved_storage;
    pvr_lighting_extended_context_t source = {
        .ambient = { 0.5f, 0, 0 }, .lights = &light, .light_count = 1
    };
    pvr_lighting_extended_prepared_t prepared, saved;
    pvr_lighting_extended_sample_t sample = {
        .normal = { .z = 1 }, .diffuse = { 1, 1, 1, 1 }
    };
    pvr_lighting_extended_stream_t stream = { &sample, 1, sizeof(sample) };
    pvr_lighting_output_t a, b;
    assert(pvr_lighting_prepare_extended(&prepared, &storage, 1, &source) == 0);
    assert(pvr_lighting_apply_extended(&a, 1, &stream, &source, NULL) == 0);
    light.intensity = 0.5f;
    source.ambient[1] = 0.5f;
    assert(pvr_lighting_apply_extended_prepared(&b, 1, &stream, &prepared, NULL) == 0);
    assert(memcmp(&a, &b, sizeof(a)) == 0);
    assert(pvr_lighting_prepare_extended(&prepared, &storage, 1, &source) == 0);
    assert(pvr_lighting_apply_extended_prepared(&b, 1, &stream, &prepared, NULL) == 0);
    assert(memcmp(&a, &b, sizeof(a)) != 0);
    assert(pvr_lighting_apply_extended(&a, 1, &stream, &source, NULL) == 0);
    assert(memcmp(&a, &b, sizeof(a)) == 0);
    saved = prepared;
    saved_storage = storage;
    source.flags = PVR_LIGHTING_EXTENDED_SPECULAR;
    source.specular_exponent = 0;
    errno = 0;
    assert(pvr_lighting_prepare_extended(&prepared, &storage, 1, &source) == -1);
    assert(errno == EINVAL);
    assert(memcmp(&prepared, &saved, sizeof(saved)) == 0);
    assert(memcmp(&storage, &saved_storage, sizeof(storage)) == 0);
}

static void test_intensity(void) {
    pvr_light_t lights[2] = {
        { .kind = PVR_LIGHT_DIRECTIONAL, .source.direction.x = 1,
          .color.x = 1, .intensity = 1 },
        { .kind = PVR_LIGHT_POINT, .source.position.x = 3,
          .color.y = 1, .intensity = 1, .attenuation_constant = 1, .range = 4 }
    };
    pvr_lighting_extended_context_t ctx = {
        .flags = PVR_LIGHTING_EXTENDED_SPECULAR, .lights = lights, .light_count = 2,
        .view_position.x = 1, .specular_exponent = 4
    };
    pvr_intensity_light_t gain[2] = {{0,1,32,0},{1,0,8,2}};
    pvr_lighting_extended_sample_t sample = {
        .normal.x = 1, .diffuse = {1,1,1,1}, .specular = {1,1,1},
        .specular_intensity = 1
    };
    pvr_intensity_pass_t pass;
    pvr_lighting_output_t color;
    float uv[2];
    assert(pvr_intensity_prepare(&pass,&ctx,gain,1,1) == 0);
    gain[1].fade_start = 4;
    assert(pvr_intensity_prepare(&pass,&ctx,gain,1,1) < 0);
    memset(lights,0,sizeof(lights));
    assert(pvr_intensity_shade(&pass,&sample,&color,uv) == 0);
    assert(uv[0] == 1 && uv[1] == 0.5f);
    assert((color.argb & 0xffff00ff) == 0xff000000);
    assert(((color.argb >> 8) & 255) >= 127 && ((color.argb >> 8) & 255) <= 128);
    assert((color.oargb & 0xff0000) && !(color.oargb & 0xffff));
    assert(((uintptr_t)pvr_intensity_white & 31) == 0);
    for(int i = 0; i < 64; ++i)
        assert(pvr_intensity_white[i] == 0xffff);
}

int main(void) {
    test_intensity();
    test_normal_matrix();
    test_normal_transform();
    test_environment_map();
    test_color_pack();
    test_lighting();
    test_extended_lighting();
    test_prepared_lighting();
    test_prepared_lifetime();
    test_prepared_extended_lifetime();
    puts("pvr lighting tests: PASS");
    return 0;
}
