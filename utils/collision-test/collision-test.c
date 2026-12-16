/* KallistiOS ##version##

   collision-test.c
   Copyright (C) 2026 Joseph Black
*/

#include <dc/collision.h>

#include <assert.h>
#include <errno.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define TOLERANCE 0.00002f

static int near(float actual, float expected) {
    return fabsf(actual - expected) <= TOLERANCE;
}

static void check_point(point_t point, float x, float y, float z) {
    assert(near(point.x, x));
    assert(near(point.y, y));
    assert(near(point.z, z));
    assert(point.w == 1.0f);
}

static void test_plane(void) {
    const point_t a = { 0.0f, 2.0f, 0.0f, 99.0f };
    const point_t b = { 1.0f, 2.0f, 0.0f, -12.0f };
    const point_t c = { 0.0f, 2.0f, -1.0f, 4.0f };
    const point_t point = { 3.0f, 5.0f, 7.0f, -2.0f };
    collision_plane_t plane;
    collision_plane_projection_t projection;
    collision_plane_t sentinel;

    assert(collision_plane_from_points(&a, &b, &c, &plane) == 0);
    assert(near(plane.normal.x, 0.0f));
    assert(near(plane.normal.y, 1.0f));
    assert(near(plane.normal.z, 0.0f));
    assert(plane.normal.w == 0.0f);
    assert(near(plane.offset, -2.0f));

    assert(collision_point_plane_project(&point, &plane, &projection) == 0);
    assert(near(projection.signed_distance, 3.0f));
    check_point(projection.point, 3.0f, 2.0f, 7.0f);

    memset(&sentinel, 0x5a, sizeof(sentinel));
    plane = sentinel;
    errno = 0;
    assert(collision_plane_from_points(&a, &a, &c, &plane) == -1);
    assert(errno == ERANGE);
    assert(memcmp(&plane, &sentinel, sizeof(plane)) == 0);

    plane = (collision_plane_t){ { 0.0f, 2.0f, 0.0f, 0.0f }, -4.0f };
    errno = 0;
    assert(collision_point_plane_project(&point, &plane, &projection) == -1);
    assert(errno == EDOM);
}

static void test_point_segment(void) {
    const collision_segment_t segment = {
        { 0.0f, 0.0f, 0.0f, 0.0f },
        { 10.0f, 0.0f, 0.0f, 0.0f }
    };
    collision_closest_point_t result;
    point_t point = { 4.0f, 3.0f, 0.0f, 42.0f };

    assert(collision_point_segment_closest(&point, &segment, &result) == 0);
    assert(near(result.parameter, 0.4f));
    assert(near(result.squared_distance, 9.0f));
    check_point(result.point, 4.0f, 0.0f, 0.0f);

    point.x = -3.0f;
    assert(collision_point_segment_closest(&point, &segment, &result) == 0);
    assert(result.parameter == 0.0f);
    check_point(result.point, 0.0f, 0.0f, 0.0f);

    point.x = 13.0f;
    assert(collision_point_segment_closest(&point, &segment, &result) == 0);
    assert(result.parameter == 1.0f);
    check_point(result.point, 10.0f, 0.0f, 0.0f);

    {
        const collision_segment_t point_segment = {
            { 2.0f, 2.0f, 2.0f, 0.0f },
            { 2.0f, 2.0f, 2.0f, 0.0f }
        };
        const point_t origin = { 0.0f, 0.0f, 0.0f, 0.0f };

        assert(collision_point_segment_closest(&origin, &point_segment,
                                               &result) == 0);
        assert(result.parameter == 0.0f);
        assert(near(result.squared_distance, 12.0f));
    }
}

static void test_segment_pair(void) {
    collision_closest_pair_t result;
    const collision_segment_t crossing_a = {
        { -2.0f, 0.0f, 0.0f, 0.0f }, { 2.0f, 0.0f, 0.0f, 0.0f }
    };
    const collision_segment_t crossing_b = {
        { 0.0f, -2.0f, 0.0f, 0.0f }, { 0.0f, 2.0f, 0.0f, 0.0f }
    };
    const collision_segment_t parallel = {
        { -2.0f, 3.0f, 0.0f, 0.0f }, { 2.0f, 3.0f, 0.0f, 0.0f }
    };
    const collision_segment_t point_a = {
        { 5.0f, 2.0f, 0.0f, 0.0f }, { 5.0f, 2.0f, 0.0f, 0.0f }
    };

    assert(collision_segment_closest_points(&crossing_a, &crossing_b,
                                            &result) == 0);
    assert(near(result.first_parameter, 0.5f));
    assert(near(result.second_parameter, 0.5f));
    assert(near(result.squared_distance, 0.0f));

    assert(collision_segment_closest_points(&crossing_a, &parallel,
                                            &result) == 0);
    assert(near(result.squared_distance, 9.0f));

    assert(collision_segment_closest_points(&point_a, &crossing_a,
                                            &result) == 0);
    assert(result.first_parameter == 0.0f);
    assert(result.second_parameter == 1.0f);
    check_point(result.second_point, 2.0f, 0.0f, 0.0f);
    assert(near(result.squared_distance, 13.0f));
}

static void test_round_overlap(void) {
    collision_sphere_t sphere_a = { { 0.0f, 0.0f, 0.0f, 0.0f }, 2.0f };
    collision_sphere_t sphere_b = { { 4.0f, 0.0f, 0.0f, 0.0f }, 2.0f };
    collision_capsule_t capsule_a = {
        { 5.0f, -1.0f, 0.0f, 0.0f },
        { 5.0f, 1.0f, 0.0f, 0.0f },
        1.0f
    };
    collision_capsule_t capsule_b = {
        { 0.0f, 2.0f, 0.0f, 0.0f },
        { 10.0f, 2.0f, 0.0f, 0.0f },
        1.0f
    };

    assert(collision_sphere_intersects_sphere(&sphere_a, &sphere_b) == 1);
    sphere_b.center.x = 4.01f;
    assert(collision_sphere_intersects_sphere(&sphere_a, &sphere_b) == 0);

    sphere_a.center.x = 3.0f;
    sphere_a.radius = 1.0f;
    assert(collision_sphere_intersects_capsule(&sphere_a, &capsule_a) == 1);
    sphere_a.center.x = 2.9f;
    assert(collision_sphere_intersects_capsule(&sphere_a, &capsule_a) == 0);

    assert(collision_capsule_intersects_capsule(&capsule_a, &capsule_b) == 1);
    capsule_b.start.y = 3.01f;
    capsule_b.end.y = 3.01f;
    assert(collision_capsule_intersects_capsule(&capsule_a, &capsule_b) == 0);

    sphere_a.radius = -1.0f;
    errno = 0;
    assert(collision_sphere_intersects_capsule(&sphere_a, &capsule_a) == -1);
    assert(errno == EINVAL);

    /* Boolean queries remain defined when a naive subtraction or radius
       square would overflow even though every shape component is finite. */
    sphere_a = (collision_sphere_t){
        { -FLT_MAX, 0.0f, 0.0f, 0.0f }, FLT_MAX
    };
    sphere_b = (collision_sphere_t){
        { FLT_MAX, 0.0f, 0.0f, 0.0f }, FLT_MAX
    };
    assert(collision_sphere_intersects_sphere(&sphere_a, &sphere_b) == 1);
    sphere_a.radius = FLT_MAX * 0.49f;
    sphere_b.radius = FLT_MAX * 0.49f;
    assert(collision_sphere_intersects_sphere(&sphere_a, &sphere_b) == 0);
}

static void test_large_coordinates(void) {
    const collision_segment_t segment = {
        { -FLT_MAX, 0.0f, 0.0f, 0.0f },
        { FLT_MAX, 0.0f, 0.0f, 0.0f }
    };
    const point_t origin = { 0.0f, 0.0f, 0.0f, 0.0f };
    collision_closest_point_t closest;

    assert(collision_point_segment_closest(&origin, &segment, &closest) == 0);
    assert(near(closest.parameter, 0.5f));
    check_point(closest.point, 0.0f, 0.0f, 0.0f);
    assert(closest.squared_distance == 0.0f);
}

static void test_boxes_and_bounds(void) {
    collision_aabb_t box = {
        { -1.0f, -1.0f, -1.0f, 0.0f },
        { 1.0f, 1.0f, 1.0f, 0.0f }
    };
    collision_aabb_t other = {
        { 1.0f, 0.0f, 0.0f, 0.0f },
        { 2.0f, 1.0f, 1.0f, 0.0f }
    };
    collision_sphere_t sphere = { { 2.0f, 0.0f, 0.0f, 0.0f }, 1.0f };
    collision_capsule_t capsule = {
        { -2.0f, 4.0f, 1.0f, 0.0f },
        { 3.0f, -1.0f, 5.0f, 0.0f },
        0.5f
    };

    assert(collision_aabb_intersects_aabb(&box, &other) == 1);
    other.minimum.x = 1.01f;
    assert(collision_aabb_intersects_aabb(&box, &other) == 0);
    assert(collision_aabb_intersects_sphere(&box, &sphere) == 1);
    sphere.center.x = 2.01f;
    assert(collision_aabb_intersects_sphere(&box, &sphere) == 0);

    sphere = (collision_sphere_t){ { 2.0f, 3.0f, 4.0f, 0.0f }, 2.0f };
    assert(collision_sphere_bounds(&sphere, &box) == 0);
    check_point(box.minimum, 0.0f, 1.0f, 2.0f);
    check_point(box.maximum, 4.0f, 5.0f, 6.0f);

    assert(collision_capsule_bounds(&capsule, &box) == 0);
    check_point(box.minimum, -2.5f, -1.5f, 0.5f);
    check_point(box.maximum, 3.5f, 4.5f, 5.5f);
}

static void test_point_stream(void) {
    struct vertex {
        point_t point;
        unsigned int tag;
    } points[] = {
        { { 4.0f, -2.0f, 9.0f, 77.0f }, 1 },
        { { -3.0f, 8.0f, 2.0f, -1.0f }, 2 },
        { { 1.0f, 0.0f, -5.0f, 4.0f }, 3 }
    };
    collision_aabb_t bounds;
    collision_aabb_t sentinel;

    assert(collision_aabb_from_points(points, 3, sizeof(points[0]),
                                      &bounds) == 0);
    check_point(bounds.minimum, -3.0f, -2.0f, -5.0f);
    check_point(bounds.maximum, 4.0f, 8.0f, 9.0f);

    memset(&sentinel, 0xa5, sizeof(sentinel));
    bounds = sentinel;
    points[1].point.y = NAN;
    errno = 0;
    assert(collision_aabb_from_points(points, 3, sizeof(points[0]),
                                      &bounds) == -1);
    assert(errno == EDOM);
    assert(memcmp(&bounds, &sentinel, sizeof(bounds)) == 0);

    errno = 0;
    assert(collision_aabb_from_points(points, 0, sizeof(points[0]),
                                      &bounds) == -1);
    assert(errno == EINVAL);
}

static void test_triangle_queries(void) {
    const collision_triangle_t triangle = {
        { 0.0f, 0.0f, 0.0f, 0.0f },
        { 4.0f, 0.0f, 0.0f, 0.0f },
        { 0.0f, 4.0f, 0.0f, 0.0f }
    };
    collision_triangle_t degenerate = triangle;
    collision_triangle_closest_t closest;
    collision_triangle_closest_t closest_sentinel;
    collision_triangle_hit_t hit;
    collision_triangle_hit_t hit_sentinel;
    collision_ray_t ray = {
        { 1.0f, 1.0f, 5.0f, 33.0f },
        { 0.0f, 0.0f, -2.0f, 81.0f }
    };
    point_t point = { 1.0f, 1.0f, 3.0f, -8.0f };

    assert(collision_point_triangle_closest(&point, &triangle, &closest) == 0);
    check_point(closest.point, 1.0f, 1.0f, 0.0f);
    assert(near(closest.first_weight, 0.5f));
    assert(near(closest.second_weight, 0.25f));
    assert(near(closest.third_weight, 0.25f));
    assert(near(closest.squared_distance, 9.0f));

    point = (point_t){ 3.0f, 3.0f, 0.0f, 0.0f };
    assert(collision_point_triangle_closest(&point, &triangle, &closest) == 0);
    check_point(closest.point, 2.0f, 2.0f, 0.0f);
    assert(near(closest.first_weight, 0.0f));
    assert(near(closest.second_weight, 0.5f));
    assert(near(closest.third_weight, 0.5f));
    assert(near(closest.squared_distance, 2.0f));

    /* A distant but representable query must not make a small valid triangle
       appear degenerate merely because their coordinate scales differ. */
    point = (point_t){ 1.0e18f, 0.0f, 0.0f, 0.0f };
    assert(collision_point_triangle_closest(&point, &triangle, &closest) == 0);
    check_point(closest.point, 4.0f, 0.0f, 0.0f);
    assert(isfinite(closest.squared_distance));

    assert(collision_ray_intersects_triangle(&ray, &triangle, &hit) == 1);
    assert(near(hit.distance, 5.0f));
    check_point(hit.point, 1.0f, 1.0f, 0.0f);
    assert(near(hit.normal.x, 0.0f));
    assert(near(hit.normal.y, 0.0f));
    assert(near(hit.normal.z, 1.0f));
    assert(hit.normal.w == 0.0f);
    assert(near(hit.first_weight, 0.5f));
    assert(near(hit.second_weight, 0.25f));
    assert(near(hit.third_weight, 0.25f));
    assert(collision_ray_intersects_triangle(&ray, &triangle, NULL) == 1);

    memset(&hit_sentinel, 0x6c, sizeof(hit_sentinel));
    hit = hit_sentinel;
    ray.origin.x = 5.0f;
    assert(collision_ray_intersects_triangle(&ray, &triangle, &hit) == 0);
    assert(memcmp(&hit, &hit_sentinel, sizeof(hit)) == 0);
    ray.origin = (point_t){ 1.0f, 1.0f, -1.0f, 0.0f };
    assert(collision_ray_intersects_triangle(&ray, &triangle, &hit) == 0);
    assert(memcmp(&hit, &hit_sentinel, sizeof(hit)) == 0);
    ray.origin = (point_t){ 1.0f, 1.0f, 5.0f, 0.0f };
    ray.direction = (vector_t){ 1.0f, 0.0f, 0.0f, 0.0f };
    assert(collision_ray_intersects_triangle(&ray, &triangle, &hit) == 0);

    memset(&closest_sentinel, 0x91, sizeof(closest_sentinel));
    closest = closest_sentinel;
    degenerate.third = degenerate.second;
    errno = 0;
    assert(collision_point_triangle_closest(&point, &degenerate,
                                            &closest) == -1);
    assert(errno == EDOM);
    assert(memcmp(&closest, &closest_sentinel, sizeof(closest)) == 0);
    ray.direction = (vector_t){ 0.0f, 0.0f, 0.0f, 0.0f };
    errno = 0;
    assert(collision_ray_intersects_triangle(&ray, &triangle, &hit) == -1);
    assert(errno == EDOM);
}

static collision_obb_t rotated_box(void) {
    const float diagonal = 0.7071067811865475f;
    collision_obb_t box = {
        { 0.0f, 0.0f, 0.0f, 9.0f },
        {
            { diagonal, diagonal, 0.0f, 4.0f },
            { -diagonal, diagonal, 0.0f, 5.0f },
            { 0.0f, 0.0f, 1.0f, 6.0f }
        },
        { 2.0f, 1.0f, 1.0f, 7.0f }
    };

    return box;
}

static void test_ray_volumes(void) {
    const collision_aabb_t aligned = {
        { -1.0f, -1.0f, -1.0f, 0.0f },
        { 1.0f, 1.0f, 1.0f, 0.0f }
    };
    collision_obb_t oriented = rotated_box();
    collision_ray_interval_t interval;
    collision_ray_interval_t sentinel;
    collision_ray_t ray = {
        { -3.0f, 0.0f, 0.0f, 0.0f },
        { 2.0f, 0.0f, 0.0f, 0.0f }
    };

    assert(collision_ray_intersects_aabb(&ray, &aligned, &interval) == 1);
    assert(near(interval.entry_distance, 2.0f));
    assert(near(interval.exit_distance, 4.0f));
    check_point(interval.entry_point, -1.0f, 0.0f, 0.0f);
    check_point(interval.exit_point, 1.0f, 0.0f, 0.0f);

    ray.origin = (point_t){ 0.0f, 0.0f, 0.0f, 0.0f };
    assert(collision_ray_intersects_aabb(&ray, &aligned, &interval) == 1);
    assert(interval.entry_distance == 0.0f);
    assert(near(interval.exit_distance, 1.0f));
    check_point(interval.entry_point, 0.0f, 0.0f, 0.0f);

    ray.origin = (point_t){ -5.0f, 0.0f, 0.0f, 0.0f };
    assert(collision_ray_intersects_obb(&ray, &oriented, &interval) == 1);
    assert(near(interval.entry_distance, 5.0f - 2.0f * 0.7071067812f));
    assert(near(interval.exit_distance, 5.0f + 2.0f * 0.7071067812f));

    memset(&sentinel, 0xd3, sizeof(sentinel));
    interval = sentinel;
    ray.origin.y = 4.0f;
    assert(collision_ray_intersects_obb(&ray, &oriented, &interval) == 0);
    assert(memcmp(&interval, &sentinel, sizeof(interval)) == 0);

    oriented.axes[1] = oriented.axes[0];
    errno = 0;
    assert(collision_ray_intersects_obb(&ray, &oriented, &interval) == -1);
    assert(errno == EINVAL);
    assert(memcmp(&interval, &sentinel, sizeof(interval)) == 0);
}

static void test_oriented_boxes(void) {
    const float diagonal = 0.7071067811865475f;
    collision_obb_t first = rotated_box();
    collision_obb_t second = {
        { 3.1212f, 0.0f, 0.0f, 0.0f },
        {
            { 1.0f, 0.0f, 0.0f, 0.0f },
            { 0.0f, 1.0f, 0.0f, 0.0f },
            { 0.0f, 0.0f, 1.0f, 0.0f }
        },
        { 1.0f, 1.0f, 1.0f, 0.0f }
    };
    collision_aabb_t aligned = {
        { 3.0f * diagonal, diagonal, -0.5f, 0.0f },
        { 3.0f * diagonal + 1.0f, diagonal + 0.5f, 0.5f, 0.0f }
    };
    collision_aabb_t bounds;
    collision_aabb_t bounds_sentinel;
    collision_sphere_t sphere = {
        { 3.0f * diagonal, 3.0f * diagonal, 0.0f, 0.0f }, 1.0f
    };

    assert(collision_obb_intersects_sphere(&first, &sphere) == 1);
    sphere.center.x += 0.001f;
    sphere.center.y += 0.001f;
    assert(collision_obb_intersects_sphere(&first, &sphere) == 0);

    assert(collision_obb_intersects_obb(&first, &second) == 1);
    second.center.x = 3.13f;
    assert(collision_obb_intersects_obb(&first, &second) == 0);
    assert(collision_obb_intersects_aabb(&first, &aligned) == 1);
    aligned.minimum.x += 0.01f;
    aligned.maximum.x += 0.01f;
    assert(collision_obb_intersects_aabb(&first, &aligned) == 0);

    assert(collision_obb_bounds(&first, &bounds) == 0);
    assert(near(bounds.minimum.x, -3.0f * diagonal));
    assert(near(bounds.minimum.y, -3.0f * diagonal));
    assert(near(bounds.minimum.z, -1.0f));
    assert(near(bounds.maximum.x, 3.0f * diagonal));
    assert(near(bounds.maximum.y, 3.0f * diagonal));
    assert(near(bounds.maximum.z, 1.0f));

    memset(&bounds_sentinel, 0xef, sizeof(bounds_sentinel));
    bounds = bounds_sentinel;
    first.half_extents.y = -1.0f;
    errno = 0;
    assert(collision_obb_bounds(&first, &bounds) == -1);
    assert(errno == EINVAL);
    assert(memcmp(&bounds, &bounds_sentinel, sizeof(bounds)) == 0);
}

static void test_lines_and_capsules(void) {
    collision_line_t a = {{2,3,4,1}, {2,0,0,0}}, b = {{1,2,0,1}, {0,1,0,0}};
    collision_plane_t y = {{0,1,0,0}, -1}, x = {{1,0,0,0}, -2};
    collision_separation_t r;
    collision_closest_point_t cp;
    collision_aabb_t bounds = {{-1,-1,-1,1},{1,1,1,1}};
    collision_obb_t rotated = rotated_box();
    collision_hexahedron_t hull;
    collision_capsule_t c = {{-3,2,0,1},{3,2,0,1},1};

    assert(!collision_point_line_closest(&b.origin, &a, &cp));
    assert(near(cp.parameter,-1));
    assert(!collision_line_line(&a,&b,&r) && !r.parallel && near(r.distance,4));
    check_point(r.first,1,3,4);
    check_point(r.second,1,3,0);
    assert(!collision_line_plane(&a,&y,&r) && r.parallel && near(r.distance,2));
    assert(!collision_line_plane(&b,&y,&r) && !r.parallel);
    check_point(r.first,1,1,0);
    assert(!collision_plane_plane(&y,&x,&r) && !r.parallel);
    check_point(r.intersection.origin,2,1,0);
    x = (collision_plane_t){{0,-1,0,0}, 4};
    assert(!collision_plane_plane(&y,&x,&r) && r.parallel && near(r.distance,3));
    b.direction = a.direction;
    assert(!collision_line_line(&a,&b,&r) && r.parallel && near(r.distance,sqrtf(17)));
    b.direction.x = 0;
    assert(collision_line_line(&a,&b,&r) < 0);

    for(int i = 0; i < 8; ++i)
        hull.corners[i] = (point_t){i&1 ? 1 : -1,i&2 ? 1 : -1,i&4 ? 1 : -1,1};
    assert(collision_aabb_intersects_capsule(&bounds,&c) == 1);
    assert(collision_hexahedron_intersects_capsule(&hull,&c) == 1);
    c.start.z = c.end.z = 1.1f;
    assert(collision_aabb_intersects_capsule(&bounds,&c) == 0);
    assert(collision_hexahedron_intersects_capsule(&hull,&c) == 0);
    /* Dividing all coordinates by 25 used to round this tangent apart. */
    c = (collision_capsule_t){{-25,7,0,1},{25,7,0,1},6};
    assert(collision_aabb_intersects_capsule(&bounds,&c) == 1);
    assert(collision_hexahedron_intersects_capsule(&hull,&c) == 1);
    c.radius = 5.999f;
    assert(collision_aabb_intersects_capsule(&bounds,&c) == 0);
    assert(collision_hexahedron_intersects_capsule(&hull,&c) == 0);
    /* The hull edge path also compares segment pairs at contact. */
    collision_capsule_t edge = {{-1,5,0,1},{1,5,0,1},0};
    c = (collision_capsule_t){{-25,6,0,1},{25,6,0,1},1};
    assert(collision_capsule_intersects_capsule(&edge,&c) == 1);
    /* Exact 3-4-5 edge contact and 1-2-2 corner contact. */
    c = (collision_capsule_t){{-3,4,5,1},{3,4,5,1},5};
    assert(collision_aabb_intersects_capsule(&bounds,&c) == 1);
    assert(collision_hexahedron_intersects_capsule(&hull,&c) == 1);
    c.start = c.end = (point_t){2,3,3,1};
    c.radius = 3;
    assert(collision_aabb_intersects_capsule(&bounds,&c) == 1);
    assert(collision_hexahedron_intersects_capsule(&hull,&c) == 1);
    c.radius = 2.99f;
    assert(collision_aabb_intersects_capsule(&bounds,&c) == 0);
    assert(collision_hexahedron_intersects_capsule(&hull,&c) == 0);
    c.start.x = -3;
    c.end.x = 3;
    c.start.z = c.end.z = c.start.y = c.end.y = c.radius = 0;
    assert(collision_obb_intersects_capsule(&rotated,&c) == 1);
    assert(collision_hexahedron_intersects_capsule(&hull,&c) == 1);
    c.start = c.end = (point_t){1.5f,0,0,1};
    c.radius = 0.5f;
    assert(collision_aabb_intersects_capsule(&bounds,&c) == 1);
    for(int i = 0; i < 8; ++i)
        hull.corners[i].x += hull.corners[i].y;
    c.start = c.end = (point_t){1.5f,-0.9f,0,1};
    assert(collision_hexahedron_intersects_capsule(&hull,&c) == 0);
    c.start.y = c.end.y = 0.9f;
    assert(collision_hexahedron_intersects_capsule(&hull,&c) == 1);
    hull.corners[7].z += 0.2f;
    assert(collision_hexahedron_intersects_capsule(&hull,&c) < 0);
}

int main(void) {
    test_lines_and_capsules();
    test_plane();
    test_point_segment();
    test_segment_pair();
    test_round_overlap();
    test_large_coordinates();
    test_boxes_and_bounds();
    test_point_stream();
    test_triangle_queries();
    test_ray_volumes();
    test_oriented_boxes();
    puts("collision-test: PASS");
    return 0;
}
