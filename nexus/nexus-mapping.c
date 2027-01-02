/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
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

#include <math.h>

#include "nexus-mapping.h"

/** Check that a rectangle is finite and has positive area. */
static bool nexusRectIsValid(const NexusRectRec *rect)
{
    return rect && isfinite(rect->x1) && isfinite(rect->y1) &&
        isfinite(rect->x2) && isfinite(rect->y2) &&
        rect->x1 < rect->x2 && rect->y1 < rect->y2;
}

/** Check every coefficient of a transform for finiteness. */
static bool nexusTransformIsFinite(const pixman_f_transform_t *transform)
{
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            if (!isfinite(transform->m[i][j])) {
                return false;
            }
        }
    }

    return true;
}

/** Transform one point and reject non-finite or projective-infinite results. */
static bool nexusTransformPoint(const pixman_f_transform_t *transform,
                                double x, double y,
                                double *mapped_x, double *mapped_y)
{
    pixman_f_vector_t vector = { .v = { x, y, 1.0 } };

    if (!isfinite(x) || !isfinite(y) ||
        !pixman_f_transform_point(transform, &vector) ||
        !isfinite(vector.v[0]) || !isfinite(vector.v[1])) {
        return false;
    }

    *mapped_x = vector.v[0];
    *mapped_y = vector.v[1];
    return true;
}

bool nexusOutputMappingInit(NexusOutputMappingPtr mapping,
                            const pixman_f_transform_t *logical_to_output,
                            const NexusRectRec *logical_bounds,
                            const NexusRectRec *output_bounds)
{
    pixman_f_transform_t inverse;

    if (!mapping || !logical_to_output ||
        !nexusRectIsValid(logical_bounds) ||
        !nexusRectIsValid(output_bounds) ||
        !nexusTransformIsFinite(logical_to_output) ||
        !pixman_f_transform_invert(&inverse, logical_to_output) ||
        !nexusTransformIsFinite(&inverse)) {
        return false;
    }

    mapping->logical_to_output = *logical_to_output;
    mapping->output_to_logical = inverse;
    mapping->logical_bounds = *logical_bounds;
    mapping->output_bounds = *output_bounds;
    return true;
}

bool nexusOutputMappingMapPoint(const NexusOutputMappingRec *mapping,
                                double logical_x, double logical_y,
                                double *output_x, double *output_y)
{
    double x, y;

    if (!mapping || !output_x || !output_y ||
        !nexusTransformPoint(&mapping->logical_to_output,
                             logical_x, logical_y, &x, &y)) {
        return false;
    }

    *output_x = x;
    *output_y = y;
    return true;
}

bool nexusOutputMappingUnmapPoint(const NexusOutputMappingRec *mapping,
                                  double output_x, double output_y,
                                  double *logical_x, double *logical_y)
{
    double x, y;

    if (!mapping || !logical_x || !logical_y ||
        !nexusTransformPoint(&mapping->output_to_logical,
                             output_x, output_y, &x, &y)) {
        return false;
    }

    *logical_x = x;
    *logical_y = y;
    return true;
}

bool nexusOutputMappingContainsLogicalPoint(const NexusOutputMappingRec *mapping,
                                            double x, double y)
{
    if (!mapping || !isfinite(x) || !isfinite(y)) {
        return false;
    }

    return x >= mapping->logical_bounds.x1 &&
        x < mapping->logical_bounds.x2 &&
        y >= mapping->logical_bounds.y1 &&
        y < mapping->logical_bounds.y2;
}

bool nexusOutputMappingContainsOutputPoint(const NexusOutputMappingRec *mapping,
                                           double x, double y)
{
    if (!mapping || !isfinite(x) || !isfinite(y)) {
        return false;
    }

    return x >= mapping->output_bounds.x1 &&
        x < mapping->output_bounds.x2 &&
        y >= mapping->output_bounds.y1 &&
        y < mapping->output_bounds.y2;
}
