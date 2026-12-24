/* SPDX-License-Identifier: MIT
 * Copyright © 2026 metux IT consult
 * Author: Enrico Weigelt <info@metux.net>
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 */

/* Test relies on assert() */
#undef NDEBUG

#include <dix-config.h>

#include <assert.h>
#include <float.h>
#include <math.h>
#include <stddef.h>

#include "nexus-mapping.h"
#include "tests-common.h"

/** Construct a 2D affine transform for the mapping tests. */
static pixman_f_transform_t
make_transform(double xx, double xy, double x0,
               double yx, double yy, double y0)
{
    pixman_f_transform_t transform = {
        .m = {
            { xx, xy, x0 },
            { yx, yy, y0 },
            { 0.0, 0.0, 1.0 },
        },
    };

    return transform;
}

/** Assert that two floating-point coordinates agree within tolerance. */
static void
assert_close(double actual, double expected)
{
    assert(fabs(actual - expected) < 1e-9);
}

/** Check one transform's known result and round trips at viewport samples. */
static void
check_transform(const pixman_f_transform_t *transform,
                const NexusRectRec *logical_bounds,
                const NexusRectRec *output_bounds,
                double x, double y, double expected_x, double expected_y)
{
    NexusOutputMappingRec mapping;
    double output_x, output_y;
    double logical_x, logical_y;

    assert(nexusOutputMappingInit(&mapping, transform,
                                  logical_bounds, output_bounds));
    assert(nexusOutputMappingMapPoint(&mapping, x, y,
                                      &output_x, &output_y));
    assert_close(output_x, expected_x);
    assert_close(output_y, expected_y);
    assert(nexusOutputMappingUnmapPoint(&mapping, output_x, output_y,
                                        &logical_x, &logical_y));
    assert_close(logical_x, x);
    assert_close(logical_y, y);

    const double points[][2] = {
        { 0.0, 0.0 },
        { 99.5, 0.5 },
        { 0.5, 49.5 },
        { 99.5, 49.5 },
        { 50.0, 25.0 },
    };

    for (unsigned int i = 0; i < ARRAY_SIZE(points); i++) {
        assert(nexusOutputMappingMapPoint(&mapping, points[i][0], points[i][1],
                                          &output_x, &output_y));
        assert(nexusOutputMappingUnmapPoint(&mapping, output_x, output_y,
                                            &logical_x, &logical_y));
        assert_close(logical_x, points[i][0]);
        assert_close(logical_y, points[i][1]);
    }
}

/** Exercise translations, rotations, reflection and non-uniform scaling. */
static void
nexus_mapping_transform_checks(void)
{
    const NexusRectRec logical = { 0.0, 0.0, 100.0, 50.0 };
    const NexusRectRec identity_bounds = { 0.0, 0.0, 100.0, 50.0 };
    const NexusRectRec translated_bounds = { 100.0, 50.0, 200.0, 100.0 };
    const NexusRectRec rotated_bounds = { 0.0, 0.0, 50.0, 100.0 };
    const NexusRectRec scaled_bounds = { 0.0, 0.0, 200.0, 25.0 };
    const pixman_f_transform_t identity =
        make_transform(1.0, 0.0, 0.0, 0.0, 1.0, 0.0);
    const pixman_f_transform_t translated =
        make_transform(1.0, 0.0, 100.0, 0.0, 1.0, 50.0);
    const pixman_f_transform_t rotate_90 =
        make_transform(0.0, -1.0, 50.0, 1.0, 0.0, 0.0);
    const pixman_f_transform_t rotate_180 =
        make_transform(-1.0, 0.0, 100.0, 0.0, -1.0, 50.0);
    const pixman_f_transform_t rotate_270 =
        make_transform(0.0, 1.0, 0.0, -1.0, 0.0, 100.0);
    const pixman_f_transform_t reflect_x =
        make_transform(-1.0, 0.0, 100.0, 0.0, 1.0, 0.0);
    const pixman_f_transform_t scale =
        make_transform(2.0, 0.0, 0.0, 0.0, 0.5, 0.0);

    check_transform(&identity, &logical, &identity_bounds,
                    10.0, 20.0, 10.0, 20.0);
    check_transform(&translated, &logical, &translated_bounds,
                    10.0, 20.0, 110.0, 70.0);
    check_transform(&rotate_90, &logical, &rotated_bounds,
                    10.0, 20.0, 30.0, 10.0);
    check_transform(&rotate_180, &logical, &identity_bounds,
                    10.0, 20.0, 90.0, 30.0);
    check_transform(&rotate_270, &logical, &rotated_bounds,
                    10.0, 20.0, 20.0, 90.0);
    check_transform(&reflect_x, &logical, &identity_bounds,
                    10.0, 20.0, 90.0, 20.0);
    check_transform(&scale, &logical, &scaled_bounds,
                    10.0, 20.0, 20.0, 10.0);
}

/** Exercise half-open viewport bounds and intentionally unclipped mapping. */
static void
nexus_mapping_bounds_checks(void)
{
    const pixman_f_transform_t translated =
        make_transform(1.0, 0.0, 10.0, 0.0, 1.0, 5.0);
    const NexusRectRec logical = { 20.0, 10.0, 80.0, 40.0 };
    const NexusRectRec output = { 30.0, 15.0, 90.0, 45.0 };
    NexusOutputMappingRec mapping;
    double x, y;

    assert(nexusOutputMappingInit(&mapping, &translated, &logical, &output));
    assert(nexusOutputMappingContainsLogicalPoint(&mapping, 20.0, 10.0));
    assert(!nexusOutputMappingContainsLogicalPoint(&mapping, 80.0, 20.0));
    assert(!nexusOutputMappingContainsLogicalPoint(&mapping, 10.0, 20.0));
    assert(nexusOutputMappingContainsOutputPoint(&mapping, 30.0, 15.0));
    assert(!nexusOutputMappingContainsOutputPoint(&mapping, 90.0, 20.0));
    assert(!nexusOutputMappingContainsOutputPoint(&mapping, 20.0, 20.0));

    /* Mapping is deliberately unclipped; callers apply viewport policy. */
    assert(nexusOutputMappingMapPoint(&mapping, 10.0, 20.0, &x, &y));
    assert_close(x, 20.0);
    assert_close(y, 25.0);
    assert(!nexusOutputMappingContainsLogicalPoint(&mapping, 10.0, 20.0));
}

/** Map a cursor hotspot through the same logical-to-output transform. */
static void
nexus_mapping_cursor_hotspot_checks(void)
{
    const NexusRectRec logical = { 0.0, 0.0, 100.0, 50.0 };
    const NexusRectRec output = { 0.0, 0.0, 50.0, 100.0 };
    const pixman_f_transform_t rotate_90 =
        make_transform(0.0, -1.0, 50.0, 1.0, 0.0, 0.0);
    NexusOutputMappingRec mapping;
    double hotspot_x, hotspot_y;

    assert(nexusOutputMappingInit(&mapping, &rotate_90, &logical, &output));

    /* Pointer coordinates identify the cursor hotspot, not its top-left. */
    assert(nexusOutputMappingMapPoint(&mapping, 32.5, 11.5,
                                      &hotspot_x, &hotspot_y));
    assert_close(hotspot_x, 38.5);
    assert_close(hotspot_y, 32.5);
}

/** Reject invalid bounds, singular/non-finite transforms and invalid points. */
static void
nexus_mapping_invalid_checks(void)
{
    const NexusRectRec bounds = { 0.0, 0.0, 100.0, 50.0 };
    const NexusRectRec empty = { 0.0, 0.0, 0.0, 50.0 };
    const pixman_f_transform_t singular =
        make_transform(1.0, 2.0, 0.0, 2.0, 4.0, 0.0);
    pixman_f_transform_t nonfinite =
        make_transform(1.0, 0.0, 0.0, 0.0, 1.0, 0.0);
    const pixman_f_transform_t scale =
        make_transform(2.0, 0.0, 0.0, 0.0, 1.0, 0.0);
    pixman_f_transform_t projective =
        make_transform(1.0, 0.0, 0.0, 0.0, 1.0, 0.0);
    NexusOutputMappingRec mapping;
    double x, y;

    assert(!nexusOutputMappingInit(&mapping, &singular, &bounds, &bounds));
    assert(!nexusOutputMappingInit(&mapping, &nonfinite, &empty, &bounds));
    nonfinite.m[0][0] = NAN;
    assert(!nexusOutputMappingInit(&mapping, &nonfinite, &bounds, &bounds));

    projective.m[2][0] = 1.0;
    assert(nexusOutputMappingInit(&mapping, &projective, &bounds, &bounds));
    assert(!nexusOutputMappingMapPoint(&mapping, -1.0, 0.0, &x, &y));

    assert(nexusOutputMappingInit(&mapping, &scale, &bounds, &bounds));
    assert(!nexusOutputMappingMapPoint(&mapping, DBL_MAX, 1.0, &x, &y));
    assert(!nexusOutputMappingMapPoint(&mapping, NAN, 1.0, &x, &y));
    assert(!nexusOutputMappingContainsOutputPoint(&mapping, INFINITY, 1.0));
}

const testfunc_t*
nexus_mapping_test(void)
{
    static const testfunc_t testfuncs[] = {
        nexus_mapping_transform_checks,
        nexus_mapping_bounds_checks,
        nexus_mapping_cursor_hotspot_checks,
        nexus_mapping_invalid_checks,
        NULL,
    };

    return testfuncs;
}
