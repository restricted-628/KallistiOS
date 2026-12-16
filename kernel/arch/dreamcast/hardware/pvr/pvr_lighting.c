/* KallistiOS ##version##

   pvr_lighting.c
   Copyright (C) 2026 Joseph Black
*/

#include <dc/pvr_lighting.h>

#include <dc/sh4zam.h>

#include <errno.h>
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "pvr_lighting_internal.h"

static int finite3(float x, float y, float z) {
    return isfinite(x) && isfinite(y) && isfinite(z);
}

static int ranges_overlap(uintptr_t lhs, size_t lhs_size,
                          uintptr_t rhs, size_t rhs_size) {
    return lhs < rhs + rhs_size && rhs < lhs + lhs_size;
}

static float saturate(float value) {
    if(value <= 0.0f)
        return 0.0f;
    if(value >= 1.0f)
        return 1.0f;
    return value;
}

static float saturated_add_scaled(float accumulated, float scale,
                                  float component) {
    if(accumulated >= 1.0f || scale <= 0.0f || component <= 0.0f)
        return accumulated;
    if(scale >= (1.0f - accumulated) / component)
        return 1.0f;
    return accumulated + scale * component;
}

static uint32_t pack_channel(float value) {
    return (uint32_t)(saturate(value) * 255.0f + 0.5f);
}

int pvr_normal_matrix_build(pvr_normal_matrix_t *output,
                            const matrix_t *object_to_world) {
    pvr_normal_matrix_t normal;
    float a00;
    float a01;
    float a02;
    float a10;
    float a11;
    float a12;
    float a20;
    float a21;
    float a22;
    float scale = 0.0f;
    float determinant;
    float inverse_scale_det;
    size_t column;
    size_t row;

    if(!output || !object_to_world || ((uintptr_t)output & 3u) ||
       ((uintptr_t)object_to_world & (_Alignof(matrix_t) - 1u))) {
        errno = EINVAL;
        return -1;
    }

    for(column = 0; column < 4; ++column) {
        for(row = 0; row < 4; ++row) {
            float magnitude;

            if(!isfinite((*object_to_world)[column][row])) {
                errno = EDOM;
                return -1;
            }

            if(column >= 3 || row >= 3)
                continue;
            magnitude = shz_fabsf((*object_to_world)[column][row]);
            if(magnitude > scale)
                scale = magnitude;
        }
    }

    if(scale <= FLT_MIN) {
        errno = ERANGE;
        return -1;
    }

    /* Scale the 3x3 before taking cofactors. This avoids overflowing on a
       valid large transform and makes the singularity test relative to the
       transform rather than tied to one world-unit convention. */
    a00 = (*object_to_world)[0][0] / scale;
    a01 = (*object_to_world)[1][0] / scale;
    a02 = (*object_to_world)[2][0] / scale;
    a10 = (*object_to_world)[0][1] / scale;
    a11 = (*object_to_world)[1][1] / scale;
    a12 = (*object_to_world)[2][1] / scale;
    a20 = (*object_to_world)[0][2] / scale;
    a21 = (*object_to_world)[1][2] / scale;
    a22 = (*object_to_world)[2][2] / scale;

    determinant = a00 * (a11 * a22 - a12 * a21) -
                  a01 * (a10 * a22 - a12 * a20) +
                  a02 * (a10 * a21 - a11 * a20);
    if(!isfinite(determinant) ||
       shz_fabsf(determinant) <= 16.0f * FLT_EPSILON) {
        errno = ERANGE;
        return -1;
    }

    inverse_scale_det = 1.0f / (scale * determinant);
    if(!isfinite(inverse_scale_det)) {
        errno = ERANGE;
        return -1;
    }

    /* The cofactor matrix is inverse(A) transposed. Values are stored in the
       same column-major form as matrix_t and SH4ZAM's 3x3 type. */
    normal.column[0][0] = (a11 * a22 - a12 * a21) * inverse_scale_det;
    normal.column[1][0] = (a12 * a20 - a10 * a22) * inverse_scale_det;
    normal.column[2][0] = (a10 * a21 - a11 * a20) * inverse_scale_det;
    normal.column[0][1] = (a02 * a21 - a01 * a22) * inverse_scale_det;
    normal.column[1][1] = (a00 * a22 - a02 * a20) * inverse_scale_det;
    normal.column[2][1] = (a01 * a20 - a00 * a21) * inverse_scale_det;
    normal.column[0][2] = (a01 * a12 - a02 * a11) * inverse_scale_det;
    normal.column[1][2] = (a02 * a10 - a00 * a12) * inverse_scale_det;
    normal.column[2][2] = (a00 * a11 - a01 * a10) * inverse_scale_det;

    for(column = 0; column < 3; ++column) {
        for(row = 0; row < 3; ++row) {
            if(!isfinite(normal.column[column][row])) {
                errno = ERANGE;
                return -1;
            }
        }
    }

    memcpy(output, &normal, sizeof(normal));
    return 0;
}

int pvr_normal_transform(vector_t *output, size_t output_capacity,
                         const pvr_normal_stream_t *stream,
                         const pvr_normal_matrix_t *matrix,
                         pvr_normal_result_t *result) {
    pvr_normal_result_t progress = { 0 };
    uintptr_t input_start;
    uintptr_t output_start;
    size_t input_bytes;
    size_t output_bytes;
    size_t column;
    size_t row;
    size_t i;
    shz_mat3x3_t transform;

    if(result)
        *result = progress;

    if(!output || !stream || !matrix || !stream->normals ||
       ((uintptr_t)output & 3u) || ((uintptr_t)stream->normals & 3u) ||
       stream->stride < sizeof(vector_t) || (stream->stride & 3u)) {
        errno = EINVAL;
        return -1;
    }

    if(output_capacity < stream->normal_count) {
        errno = ENOSPC;
        return -1;
    }

    for(column = 0; column < 3; ++column) {
        for(row = 0; row < 3; ++row) {
            if(!isfinite(matrix->column[column][row])) {
                errno = EDOM;
                return -1;
            }
        }
    }

    if(!stream->normal_count)
        return 0;

    if(stream->normal_count - 1u >
       (SIZE_MAX - sizeof(vector_t)) / stream->stride ||
       stream->normal_count > SIZE_MAX / sizeof(vector_t)) {
        errno = ERANGE;
        return -1;
    }

    input_bytes = (stream->normal_count - 1u) * stream->stride +
                  sizeof(vector_t);
    output_bytes = stream->normal_count * sizeof(vector_t);
    input_start = (uintptr_t)stream->normals;
    output_start = (uintptr_t)output;
    if(input_bytes > UINTPTR_MAX - input_start ||
       output_bytes > UINTPTR_MAX - output_start) {
        errno = ERANGE;
        return -1;
    }

    if(!(input_start == output_start && stream->stride == sizeof(vector_t)) &&
       ranges_overlap(input_start, input_bytes, output_start, output_bytes)) {
        errno = EINVAL;
        return -1;
    }

    memcpy(&transform, matrix, sizeof(transform));

    for(i = 0; i < stream->normal_count; ++i) {
        const vector_t *source = (const vector_t *)
            ((const uint8_t *)stream->normals + i * stream->stride);
        vector_t normal;
        float length_squared;
        shz_vec3_t transformed;

        transformed = shz_mat3x3_transform_vec3(
            &transform, shz_vec3_init(source->x, source->y, source->z));
        length_squared = shz_vec3_dot(transformed, transformed);
        if(!finite3(transformed.x, transformed.y, transformed.z) ||
           !isfinite(length_squared) || length_squared <= FLT_MIN) {
            errno = EDOM;
            goto fail;
        }
        transformed = shz_vec3_scale(transformed,
                                     shz_inv_sqrtf_fsrra(length_squared));
        normal.x = transformed.x;
        normal.y = transformed.y;
        normal.z = transformed.z;
        normal.w = 0.0f;
        if(!finite3(normal.x, normal.y, normal.z)) {
            errno = ERANGE;
            goto fail;
        }
        memcpy(output + i, &normal, sizeof(normal));
        ++progress.transformed_normals;
    }

    if(result)
        *result = progress;
    return 0;

fail:
    if(result)
        *result = progress;
    return -1;
}

int pvr_environment_map_uv(float output[2], const vector_t *view_normal) {
    float uv[2];
    float length_squared;

    if(!output || !view_normal || ((uintptr_t)output & 3u) ||
       ((uintptr_t)view_normal & 3u)) {
        errno = EINVAL;
        return -1;
    }
    if(!finite3(view_normal->x, view_normal->y, view_normal->z)) {
        errno = EDOM;
        return -1;
    }

    length_squared = shz_mag_sqr3f(
        view_normal->x, view_normal->y, view_normal->z);
    if(!isfinite(length_squared) || shz_fabsf(length_squared - 1.0f) > 0.001f) {
        errno = EDOM;
        return -1;
    }

    uv[0] = 0.5f * (view_normal->x + 1.0f);
    uv[1] = 0.5f * (1.0f - view_normal->y);
    memcpy(output, uv, sizeof(uv));
    return 0;
}

int pvr_color_pack_argb(uint32_t *output, float alpha, float red,
                        float green, float blue) {
    uint32_t packed;

    if(!output || ((uintptr_t)output & 3u)) {
        errno = EINVAL;
        return -1;
    }
    if(!finite3(red, green, blue) || !isfinite(alpha)) {
        errno = EDOM;
        return -1;
    }

    packed = pack_channel(alpha) << 24;
    packed |= pack_channel(red) << 16;
    packed |= pack_channel(green) << 8;
    packed |= pack_channel(blue);
    *output = packed;
    return 0;
}

static int light_valid(const pvr_light_t *light, int signed_intensity) {
    float length_squared;

    if(!light || (light->kind != PVR_LIGHT_DIRECTIONAL &&
                  light->kind != PVR_LIGHT_POINT) ||
       !finite3(light->color.x, light->color.y, light->color.z) ||
       light->color.x < 0.0f || light->color.y < 0.0f ||
       light->color.z < 0.0f || !isfinite(light->intensity) ||
       (!signed_intensity && light->intensity < 0.0f) ||
       !isfinite(light->attenuation_constant) ||
       !isfinite(light->attenuation_linear) ||
       !isfinite(light->attenuation_quadratic) ||
       !isfinite(light->range) || light->range < 0.0f)
        return 0;

    if(light->kind == PVR_LIGHT_POINT)
        return finite3(light->source.position.x, light->source.position.y,
                       light->source.position.z) &&
               light->attenuation_constant > 0.0f &&
               light->attenuation_linear >= 0.0f &&
               light->attenuation_quadratic >= 0.0f;

    if(!finite3(light->source.direction.x, light->source.direction.y,
                light->source.direction.z))
        return 0;
    length_squared = shz_mag_sqr3f(
        light->source.direction.x, light->source.direction.y, light->source.direction.z);
    return isfinite(length_squared) && length_squared > FLT_MIN;
}

static int context_valid(const pvr_lighting_context_t *context) {
    size_t i;

    if(!context || !finite3(context->ambient[0], context->ambient[1],
                            context->ambient[2]) ||
       context->ambient[0] < 0.0f || context->ambient[1] < 0.0f ||
       context->ambient[2] < 0.0f ||
       (context->light_count && !context->lights) ||
       (context->light_count && ((uintptr_t)context->lights & 3u)) ||
       context->light_count > SIZE_MAX / sizeof(*context->lights) ||
       (context->light_count &&
        context->light_count * sizeof(*context->lights) >
        UINTPTR_MAX - (uintptr_t)context->lights))
        return 0;

    for(i = 0; i < context->light_count; ++i) {
        if(!light_valid(context->lights + i, 0))
            return 0;
    }

    return 1;
}

static float dot3(const vector_t *lhs, float x, float y, float z) {
    return shz_vec3_dot(shz_vec3_init(lhs->x, lhs->y, lhs->z),
                        shz_vec3_init(x, y, z));
}

static int lighting_apply(uint32_t *output, size_t output_capacity,
                       const pvr_lighting_stream_t *stream,
                       const pvr_lighting_context_t *context,
                       pvr_lighting_result_t *result, int prepared) {
    pvr_lighting_result_t progress = { 0 };
    uintptr_t input_start;
    uintptr_t output_start;
    size_t input_bytes;
    size_t output_bytes;
    size_t i;

    if(result)
        *result = progress;

    if(!output || !stream || !stream->samples ||
       ((uintptr_t)output & 3u) || ((uintptr_t)stream->samples & 3u) ||
       stream->stride < sizeof(pvr_lighting_sample_t) ||
       (stream->stride & 3u) || !context ||
       (!prepared && !context_valid(context))) {
        errno = EINVAL;
        return -1;
    }

    if(output_capacity < stream->sample_count) {
        errno = ENOSPC;
        return -1;
    }

    if(!stream->sample_count)
        return 0;

    if(stream->sample_count - 1u >
       (SIZE_MAX - sizeof(pvr_lighting_sample_t)) / stream->stride ||
       stream->sample_count > SIZE_MAX / sizeof(uint32_t)) {
        errno = ERANGE;
        return -1;
    }

    input_bytes = (stream->sample_count - 1u) * stream->stride +
                  sizeof(pvr_lighting_sample_t);
    output_bytes = stream->sample_count * sizeof(uint32_t);
    input_start = (uintptr_t)stream->samples;
    output_start = (uintptr_t)output;
    if(input_bytes > UINTPTR_MAX - input_start ||
       output_bytes > UINTPTR_MAX - output_start) {
        errno = ERANGE;
        return -1;
    }
    if(ranges_overlap(input_start, input_bytes, output_start, output_bytes)) {
        errno = EINVAL;
        return -1;
    }

    for(i = 0; i < stream->sample_count; ++i) {
        const pvr_lighting_sample_t *sample =
            (const pvr_lighting_sample_t *)
            ((const uint8_t *)stream->samples + i * stream->stride);
        float accumulated[3];
        float normal_length_squared;
        size_t light_index;

        if(!finite3(sample->position.x, sample->position.y,
                    sample->position.z) ||
           !finite3(sample->normal.x, sample->normal.y, sample->normal.z) ||
           !finite3(sample->color[0], sample->color[1], sample->color[2]) ||
           !isfinite(sample->color[3])) {
            errno = EDOM;
            goto fail;
        }

        normal_length_squared = dot3(&sample->normal, sample->normal.x,
                                     sample->normal.y, sample->normal.z);
        if(!isfinite(normal_length_squared) ||
           shz_fabsf(normal_length_squared - 1.0f) > 0.002001f) {
            errno = EDOM;
            goto fail;
        }

        accumulated[0] = saturate(context->ambient[0]);
        accumulated[1] = saturate(context->ambient[1]);
        accumulated[2] = saturate(context->ambient[2]);

        for(light_index = 0; light_index < context->light_count;
            ++light_index) {
            const pvr_light_t *light = context->lights + light_index;
            float direction_x;
            float direction_y;
            float direction_z;
            float length_squared;
            float reciprocal_length;
            float attenuation = 1.0f;
            float diffuse;

            if(light->kind == PVR_LIGHT_DIRECTIONAL) {
                direction_x = light->source.direction.x;
                direction_y = light->source.direction.y;
                direction_z = light->source.direction.z;
            }
            else {
                direction_x = light->source.position.x - sample->position.x;
                direction_y = light->source.position.y - sample->position.y;
                direction_z = light->source.position.z - sample->position.z;
            }

            if(!prepared || light->kind != PVR_LIGHT_DIRECTIONAL) {
                length_squared = shz_mag_sqr3f(
                    direction_x, direction_y, direction_z);
                if(!isfinite(length_squared)) {
                    errno = ERANGE;
                    goto fail;
                }
                if(length_squared <= FLT_MIN)
                    continue;

                reciprocal_length = shz_inv_sqrtf_fsrra(length_squared);
                if(light->kind == PVR_LIGHT_POINT) {
                    float distance = length_squared * reciprocal_length;
                    float denominator;

                    if(light->range > 0.0f && distance > light->range)
                        continue;
                    denominator = light->attenuation_constant +
                        light->attenuation_linear * distance +
                        light->attenuation_quadratic * length_squared;
                    if(!isfinite(denominator) || denominator <= FLT_MIN)
                        continue;
                    attenuation = 1.0f / denominator;
                }

                direction_x *= reciprocal_length;
                direction_y *= reciprocal_length;
                direction_z *= reciprocal_length;
            }
            diffuse = dot3(&sample->normal, direction_x, direction_y,
                           direction_z);
            if(diffuse <= 0.0f)
                continue;
            diffuse *= light->intensity * attenuation;
            accumulated[0] = saturated_add_scaled(
                accumulated[0], diffuse, light->color.x);
            accumulated[1] = saturated_add_scaled(
                accumulated[1], diffuse, light->color.y);
            accumulated[2] = saturated_add_scaled(
                accumulated[2], diffuse, light->color.z);
        }

        if(pvr_color_pack_argb(output + i, sample->color[3],
                               sample->color[0] * accumulated[0],
                               sample->color[1] * accumulated[1],
                               sample->color[2] * accumulated[2]) < 0)
            goto fail;
        ++progress.shaded_samples;
    }

    if(result)
        *result = progress;
    return 0;

fail:
    if(result)
        *result = progress;
    return -1;
}

#define PVR_LIGHTING_EXTENDED_FLAGS_ALL \
    (PVR_LIGHTING_EXTENDED_SPECULAR | \
     PVR_LIGHTING_EXTENDED_DEPTH_CUE_ALPHA)

static int extended_context_valid(
        const pvr_lighting_extended_context_t *context) {
    size_t i;

    if(!context || (context->flags & ~PVR_LIGHTING_EXTENDED_FLAGS_ALL) ||
       !finite3(context->ambient[0], context->ambient[1],
                context->ambient[2]) ||
       context->ambient[0] < 0.0f || context->ambient[1] < 0.0f ||
       context->ambient[2] < 0.0f ||
       (context->light_count && !context->lights) ||
       (context->light_count && ((uintptr_t)context->lights & 3u)) ||
       context->light_count > SIZE_MAX / sizeof(*context->lights) ||
       (context->light_count &&
        context->light_count * sizeof(*context->lights) >
        UINTPTR_MAX - (uintptr_t)context->lights) ||
       !finite3(context->view_position.x, context->view_position.y,
                context->view_position.z))
        return 0;

    if((context->flags & PVR_LIGHTING_EXTENDED_SPECULAR) &&
       (!isfinite(context->specular_exponent) ||
        context->specular_exponent < 1.0f ||
        context->specular_exponent > 128.0f))
        return 0;

    if((context->flags & PVR_LIGHTING_EXTENDED_DEPTH_CUE_ALPHA) &&
       (!isfinite(context->depth_near) ||
        !isfinite(context->depth_far) ||
        !isfinite(context->depth_near_factor) ||
        !isfinite(context->depth_far_factor) ||
        context->depth_near < 0.0f ||
        context->depth_far <= context->depth_near ||
        context->depth_near_factor < 0.0f ||
        context->depth_near_factor > 1.0f ||
        context->depth_far_factor < 0.0f ||
        context->depth_far_factor > 1.0f))
        return 0;

    for(i = 0; i < context->light_count; ++i) {
        if(!light_valid(context->lights + i, 1))
            return 0;
    }
    return 1;
}

static int add_checked(float *accumulated, float amount) {
    float result = *accumulated + amount;

    if(!isfinite(result)) {
        errno = ERANGE;
        return -1;
    }
    *accumulated = result;
    return 0;
}

static int lighting_apply_extended(
        pvr_lighting_output_t *output, size_t output_capacity,
        const pvr_lighting_extended_stream_t *stream,
        const pvr_lighting_extended_context_t *context,
        pvr_lighting_result_t *result, int admit_context, int prepared,
        const pvr_intensity_light_t *controls) {
    pvr_lighting_result_t progress = { 0 };
    uintptr_t input_start;
    uintptr_t output_start;
    size_t input_bytes;
    size_t output_bytes;
    size_t i;

    if(result)
        *result = progress;

    if(!output || !stream || !stream->samples ||
       ((uintptr_t)output & 3u) || ((uintptr_t)stream->samples & 3u) ||
       stream->stride < sizeof(pvr_lighting_extended_sample_t) ||
       (stream->stride & 3u) || !context ||
       (admit_context && !extended_context_valid(context))) {
        errno = EINVAL;
        return -1;
    }
    if(output_capacity < stream->sample_count) {
        errno = ENOSPC;
        return -1;
    }
    if(!stream->sample_count)
        return 0;

    if(stream->sample_count - 1u >
       (SIZE_MAX - sizeof(pvr_lighting_extended_sample_t)) / stream->stride ||
       stream->sample_count > SIZE_MAX / sizeof(*output)) {
        errno = ERANGE;
        return -1;
    }
    input_bytes = (stream->sample_count - 1u) * stream->stride +
                  sizeof(pvr_lighting_extended_sample_t);
    output_bytes = stream->sample_count * sizeof(*output);
    input_start = (uintptr_t)stream->samples;
    output_start = (uintptr_t)output;
    if(input_bytes > UINTPTR_MAX - input_start ||
       output_bytes > UINTPTR_MAX - output_start) {
        errno = ERANGE;
        return -1;
    }
    if(ranges_overlap(input_start, input_bytes, output_start, output_bytes)) {
        errno = EINVAL;
        return -1;
    }

    for(i = 0; i < stream->sample_count; ++i) {
        const pvr_lighting_extended_sample_t *sample =
            (const pvr_lighting_extended_sample_t *)
            ((const uint8_t *)stream->samples + i * stream->stride);
        float diffuse[3] = {
            context->ambient[0], context->ambient[1], context->ambient[2]
        };
        float specular[3] = { 0.0f, 0.0f, 0.0f };
        float view_x = context->view_position.x - sample->position.x;
        float view_y = context->view_position.y - sample->position.y;
        float view_z = context->view_position.z - sample->position.z;
        float view_length_squared;
        float view_reciprocal_length = 0.0f;
        float output_alpha = sample->diffuse[3];
        float normal_length_squared;
        size_t light_index;

        if(!finite3(sample->position.x, sample->position.y,
                    sample->position.z) ||
           !finite3(sample->normal.x, sample->normal.y, sample->normal.z) ||
           !finite3(sample->diffuse[0], sample->diffuse[1],
                    sample->diffuse[2]) || !isfinite(sample->diffuse[3]) ||
           ((context->flags & PVR_LIGHTING_EXTENDED_SPECULAR) &&
            (!finite3(sample->specular[0], sample->specular[1],
                      sample->specular[2]) ||
             sample->specular[0] < 0.0f || sample->specular[1] < 0.0f ||
             sample->specular[2] < 0.0f ||
             !isfinite(sample->specular_intensity) ||
             sample->specular_intensity < 0.0f))) {
            errno = EDOM;
            goto fail;
        }

        normal_length_squared = dot3(&sample->normal, sample->normal.x,
                                     sample->normal.y, sample->normal.z);
        if(!isfinite(normal_length_squared) ||
           shz_fabsf(normal_length_squared - 1.0f) > 0.002001f) {
            errno = EDOM;
            goto fail;
        }

        view_length_squared = shz_mag_sqr3f(view_x, view_y, view_z);
        if(!isfinite(view_length_squared)) {
            errno = ERANGE;
            goto fail;
        }
        if(view_length_squared > FLT_MIN) {
            view_reciprocal_length = shz_inv_sqrtf_fsrra(
                view_length_squared);
        }

        if(context->flags & PVR_LIGHTING_EXTENDED_DEPTH_CUE_ALPHA) {
            float distance = view_length_squared * view_reciprocal_length;
            float amount;
            float factor;

            if(view_length_squared <= FLT_MIN)
                distance = 0.0f;
            amount = saturate((distance - context->depth_near) /
                              (context->depth_far - context->depth_near));
            factor = context->depth_near_factor +
                     amount * (context->depth_far_factor -
                               context->depth_near_factor);
            output_alpha *= factor;
        }

        for(light_index = 0; light_index < context->light_count;
            ++light_index) {
            const pvr_light_t *light = context->lights + light_index;
            float direction_x;
            float direction_y;
            float direction_z;
            float length_squared;
            float reciprocal_length;
            float attenuation = 1.0f;
            float lambert;
            float diffuse_scale;
            const pvr_intensity_light_t *gain = controls ? controls + light_index : NULL;

            if(gain && !gain->diffuse && !gain->specular)
                continue;
            if(light->kind == PVR_LIGHT_DIRECTIONAL) {
                direction_x = light->source.direction.x;
                direction_y = light->source.direction.y;
                direction_z = light->source.direction.z;
            }
            else {
                direction_x = light->source.position.x - sample->position.x;
                direction_y = light->source.position.y - sample->position.y;
                direction_z = light->source.position.z - sample->position.z;
            }

            if(!prepared || light->kind != PVR_LIGHT_DIRECTIONAL) {
                length_squared = shz_mag_sqr3f(
                    direction_x, direction_y, direction_z);
                if(!isfinite(length_squared)) {
                    errno = ERANGE;
                    goto fail;
                }
                if(length_squared <= FLT_MIN)
                    continue;
                reciprocal_length = shz_inv_sqrtf_fsrra(length_squared);

                if(light->kind == PVR_LIGHT_POINT) {
                    float distance = length_squared * reciprocal_length;
                    float denominator;

                    if(light->range > 0.0f && distance > light->range)
                        continue;
                    denominator = light->attenuation_constant +
                        light->attenuation_linear * distance +
                        light->attenuation_quadratic * length_squared;
                    if(!isfinite(denominator) || denominator <= FLT_MIN)
                        continue;
                    attenuation = 1.0f / denominator;
                    if(gain && gain->fade_start > 0 && distance > gain->fade_start)
                        attenuation *= (light->range - distance) /
                                       (light->range - gain->fade_start);
                }

                direction_x *= reciprocal_length;
                direction_y *= reciprocal_length;
                direction_z *= reciprocal_length;
            }
            lambert = dot3(&sample->normal, direction_x, direction_y,
                           direction_z);
            if(lambert <= 0.0f)
                continue;
            lambert = saturate(lambert);

            diffuse_scale = lambert * light->intensity * attenuation;
            if(gain)
                diffuse_scale *= gain->diffuse;
            if(!isfinite(diffuse_scale) ||
               add_checked(&diffuse[0], diffuse_scale * light->color.x) < 0 ||
               add_checked(&diffuse[1], diffuse_scale * light->color.y) < 0 ||
               add_checked(&diffuse[2], diffuse_scale * light->color.z) < 0)
                goto fail;

            if((context->flags & PVR_LIGHTING_EXTENDED_SPECULAR) &&
               light->intensity > 0.0f && view_reciprocal_length > 0.0f &&
               sample->specular_intensity > 0.0f) {
                float half_x = direction_x + view_x * view_reciprocal_length;
                float half_y = direction_y + view_y * view_reciprocal_length;
                float half_z = direction_z + view_z * view_reciprocal_length;
                float half_length_squared = shz_mag_sqr3f(
                    half_x, half_y, half_z);

                if(!isfinite(half_length_squared)) {
                    errno = ERANGE;
                    goto fail;
                }
                if(half_length_squared > FLT_MIN) {
                    float half_reciprocal_length;
                    float normal_half;
                    float specular_scale;

                    half_reciprocal_length = shz_inv_sqrtf_fsrra(
                        half_length_squared);
                    normal_half = dot3(&sample->normal,
                                       half_x * half_reciprocal_length,
                                       half_y * half_reciprocal_length,
                                       half_z * half_reciprocal_length);
                    if(normal_half > 0.0f) {
                        /* Deliberately use SH4ZAM's fast approximation.
                           Accumulate first; normal color packing saturates
                           the final result, not each light's contribution. */
                        specular_scale = shz_powf(saturate(normal_half),
                            gain && gain->exponent ? gain->exponent :
                            context->specular_exponent) * light->intensity *
                            attenuation * sample->specular_intensity;
                        if(gain)
                            specular_scale *= gain->specular;
                        if(!isfinite(specular_scale) ||
                           add_checked(&specular[0], specular_scale *
                               light->color.x * sample->specular[0]) < 0 ||
                           add_checked(&specular[1], specular_scale *
                               light->color.y * sample->specular[1]) < 0 ||
                           add_checked(&specular[2], specular_scale *
                               light->color.z * sample->specular[2]) < 0)
                            goto fail;
                    }
                }
            }
        }

        if(!isfinite(output_alpha) ||
           pvr_color_pack_argb(&output[i].argb, output_alpha,
                               sample->diffuse[0] * saturate(diffuse[0]),
                               sample->diffuse[1] * saturate(diffuse[1]),
                               sample->diffuse[2] * saturate(diffuse[2])) < 0 ||
           pvr_color_pack_argb(&output[i].oargb, 0.0f,
                               specular[0], specular[1], specular[2]) < 0)
            goto fail;
        ++progress.shaded_samples;
    }

    if(result)
        *result = progress;
    return 0;

fail:
    if(result)
        *result = progress;
    return -1;
}

int pvr_lighting_apply_extended(
        pvr_lighting_output_t *output, size_t output_capacity,
        const pvr_lighting_extended_stream_t *stream,
        const pvr_lighting_extended_context_t *context,
        pvr_lighting_result_t *result) {
    return lighting_apply_extended(output, output_capacity, stream, context,
                                   result, 1, 0, NULL);
}

int pvr_lighting_apply_extended_admitted(
        pvr_lighting_output_t *output, size_t output_capacity,
        const pvr_lighting_extended_stream_t *stream,
        const pvr_lighting_extended_context_t *context,
        pvr_lighting_result_t *result,
        const pvr_intensity_light_t *controls) {
    return lighting_apply_extended(output, output_capacity, stream, context,
                                   result, 0, controls != NULL, controls);
}

/* Preparation owns a snapshot, not a borrowed mutable context. Check all
   ranges before writing so a failed reprepare retains the previous snapshot. */
static int preparation_storage(void *output, size_t output_bytes,
        pvr_light_t *storage, size_t capacity, const void *context,
        size_t context_bytes, const pvr_light_t *lights, size_t count) {
    size_t bytes = count * sizeof(*storage); /* context admission bounds count */
    uintptr_t out = (uintptr_t)output, work = (uintptr_t)storage;
    uintptr_t src = (uintptr_t)lights, ctx = (uintptr_t)context;

    if(!output || (out & (_Alignof(pvr_lighting_prepared_t) - 1u)) ||
       (count && (!storage || (work & 3u)))) {
        errno = EINVAL;
        return -1;
    }
    if(capacity < count) {
        errno = ENOSPC;
        return -1;
    }
    if(output_bytes > UINTPTR_MAX - out || context_bytes > UINTPTR_MAX - ctx ||
       bytes > UINTPTR_MAX - work) {
        errno = ERANGE;
        return -1;
    }
    if(ranges_overlap(out, output_bytes, ctx, context_bytes) ||
       (bytes && (ranges_overlap(work, bytes, src, bytes) ||
                  ranges_overlap(work, bytes, ctx, context_bytes) ||
                  ranges_overlap(work, bytes, out, output_bytes) ||
                  ranges_overlap(out, output_bytes, src, bytes)))) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

static void prepare_lights(pvr_light_t *storage, const pvr_light_t *lights,
                           size_t count) {
    for(size_t i = 0; i < count; ++i) {
        storage[i] = lights[i];
        if(storage[i].kind == PVR_LIGHT_DIRECTIONAL) {
            vector_t *direction = &storage[i].source.direction;
            float length_squared = shz_mag_sqr3f(
                direction->x, direction->y, direction->z);
            float reciprocal_length = shz_inv_sqrtf_fsrra(length_squared);

            direction->x *= reciprocal_length;
            direction->y *= reciprocal_length;
            direction->z *= reciprocal_length;
        }
    }
}

int pvr_lighting_prepare(pvr_lighting_prepared_t *output,
        pvr_light_t *storage, size_t capacity,
        const pvr_lighting_context_t *context) {
    if(!context_valid(context)) {
        errno = EINVAL;
        return -1;
    }
    if(preparation_storage(output, sizeof(*output), storage, capacity,
            context, sizeof(*context), context->lights, context->light_count) < 0)
        return -1;
    prepare_lights(storage, context->lights, context->light_count);
    output->context = *context;
    output->context.lights = storage;
    return 0;
}

int pvr_lighting_prepare_extended(pvr_lighting_extended_prepared_t *output,
        pvr_light_t *storage, size_t capacity,
        const pvr_lighting_extended_context_t *context) {
    if(!extended_context_valid(context)) {
        errno = EINVAL;
        return -1;
    }
    if(preparation_storage(output, sizeof(*output), storage, capacity,
            context, sizeof(*context), context->lights, context->light_count) < 0)
        return -1;
    prepare_lights(storage, context->lights, context->light_count);
    output->context = *context;
    output->context.lights = storage;
    return 0;
}

int pvr_lighting_apply(uint32_t *output, size_t output_capacity,
        const pvr_lighting_stream_t *stream,
        const pvr_lighting_context_t *context, pvr_lighting_result_t *result) {
    return lighting_apply(output, output_capacity, stream, context, result, 0);
}

int pvr_lighting_apply_prepared(uint32_t *output, size_t output_capacity,
        const pvr_lighting_stream_t *stream,
        const pvr_lighting_prepared_t *prepared, pvr_lighting_result_t *result) {
    return lighting_apply(output, output_capacity, stream,
                          prepared ? &prepared->context : NULL, result, 1);
}

int pvr_lighting_apply_extended_prepared(
        pvr_lighting_output_t *output, size_t output_capacity,
        const pvr_lighting_extended_stream_t *stream,
        const pvr_lighting_extended_prepared_t *prepared,
        pvr_lighting_result_t *result) {
    return lighting_apply_extended(output, output_capacity, stream,
                          prepared ? &prepared->context : NULL, result, 0, 1, NULL);
}

const uint16_t pvr_intensity_white[64] __attribute__((aligned(32))) = {
    [0 ... 63] = 0xffff
};

int pvr_intensity_prepare(pvr_intensity_pass_t *pass,
                          const pvr_lighting_extended_context_t *context,
                          const pvr_intensity_light_t *controls,
                          float environment_u, float environment_v) {
    pvr_intensity_pass_t next = {0};

    if(!pass || !controls || !context || !context->light_count ||
       context->light_count > 8 || !extended_context_valid(context) ||
       !isfinite(environment_u) || !isfinite(environment_v)) {
        errno = EINVAL;
        return -1;
    }
    for(size_t i = 0; i < context->light_count; ++i) {
        const pvr_intensity_light_t *c = controls + i;
        if(!finite3(c->diffuse, c->specular, c->exponent) ||
           c->diffuse < 0 || c->specular < 0 ||
           (c->exponent != 0 && (c->exponent < 1 || c->exponent > 128)) ||
           !isfinite(c->fade_start) || c->fade_start < 0 ||
           (c->fade_start > 0 && (context->lights[i].kind != PVR_LIGHT_POINT ||
                                   c->fade_start >= context->lights[i].range))) {
            errno = EINVAL;
            return -1;
        }
        next.controls[i] = *c;
    }
    prepare_lights(next.lights, context->lights, context->light_count);
    next.context = *context;
    next.context.lights = NULL;
    next.environment_u = environment_u;
    next.environment_v = environment_v;
    *pass = next;
    return 0;
}

int pvr_intensity_shade(const pvr_intensity_pass_t *pass,
                        const pvr_lighting_extended_sample_t *sample,
                        pvr_lighting_output_t *colors, float uv[2]) {
    pvr_lighting_extended_context_t context;
    pvr_lighting_extended_stream_t stream = { sample, 1, sizeof(*sample) };
    pvr_lighting_output_t result;
    float u, v;

    if(!pass || !sample || !colors || !uv || !pass->context.light_count ||
       pass->context.light_count > 8) {
        errno = EINVAL;
        return -1;
    }
    context = pass->context;
    context.lights = pass->lights;
    if(lighting_apply_extended(&result, 1, &stream, &context, NULL, 0, 1,
                               pass->controls) < 0)
        return -1;
    u = 0.5f + 0.5f * pass->environment_u * sample->normal.x;
    v = 0.5f - 0.5f * pass->environment_v * sample->normal.y;
    if(!isfinite(u) || !isfinite(v)) {
        errno = ERANGE;
        return -1;
    }
    *colors = result;
    uv[0] = u;
    uv[1] = v;
    return 0;
}
