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

#ifndef _XLIBRE_XSERVER_NEXUS_MAPPING_H
#define _XLIBRE_XSERVER_NEXUS_MAPPING_H

#include <stdbool.h>

#include <pixman.h>

/*
 * Continuous-coordinate rectangle. Bounds are half-open: x1 <= x < x2 and
 * y1 <= y < y2. Coordinates refer to pixel edges, so pixel centers have
 * half-integer coordinates.
 */
typedef struct {
    double x1;
    double y1;
    double x2;
    double y2;
} NexusRectRec;

/*
 * One output's canonical logical-root/scanout mapping. The inverse is
 * calculated and validated when the mapping is initialized.
 *
 * Mapping functions deliberately do not clip to either rectangle. Callers
 * must use the corresponding Contains*Point helper when clipping is needed;
 * this also permits cursor hotspots to be mapped while outside an output.
 */
typedef struct {
    pixman_f_transform_t logical_to_output;
    pixman_f_transform_t output_to_logical;
    NexusRectRec logical_bounds;
    NexusRectRec output_bounds;
} NexusOutputMappingRec, *NexusOutputMappingPtr;

/**
 * Initialize an output mapping and calculate its validated inverse.
 *
 * Returns false for invalid bounds, non-finite matrices or non-invertible
 * transforms. The mapping is only usable after a successful return.
 */
bool nexusOutputMappingInit(NexusOutputMappingPtr mapping,
                            const pixman_f_transform_t *logical_to_output,
                            const NexusRectRec *logical_bounds,
                            const NexusRectRec *output_bounds);

/** Map a logical-root point to output coordinates without clipping. */
bool nexusOutputMappingMapPoint(const NexusOutputMappingRec *mapping,
                                double logical_x, double logical_y,
                                double *output_x, double *output_y);

/** Map an output point back to logical-root coordinates without clipping. */
bool nexusOutputMappingUnmapPoint(const NexusOutputMappingRec *mapping,
                                  double output_x, double output_y,
                                  double *logical_x, double *logical_y);

/** Test whether a logical-root point lies inside the half-open logical bounds. */
bool nexusOutputMappingContainsLogicalPoint(const NexusOutputMappingRec *mapping,
                                            double x, double y);

/** Test whether an output point lies inside the half-open output bounds. */
bool nexusOutputMappingContainsOutputPoint(const NexusOutputMappingRec *mapping,
                                           double x, double y);

#endif /* _XLIBRE_XSERVER_NEXUS_MAPPING_H */
