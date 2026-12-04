/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#ifndef _XLIBRE_XSERVER_IRIS_COLOR_H
#define _XLIBRE_XSERVER_IRIS_COLOR_H

#include <stdbool.h>
#include <stdint.h>

/**
 * Source color model. RGB values use the declared primaries and transfer;
 * XYZ values carry an explicit scale to absolute luminance.
 */
enum IrisColorModel {
    IRIS_COLOR_MODEL_RGB,
    IRIS_COLOR_MODEL_XYZ,
};

/** Supported parametric source transfer functions in v1. */
enum IrisTransferFunction {
    IRIS_TRANSFER_LINEAR,
    IRIS_TRANSFER_SRGB,
    IRIS_TRANSFER_PQ,
};

/**
 * Colorimetric interpretation of the source values.
 *
 * Relative RGB is adapted to D65 with full linear Bradford when required.
 * Absolute XYZ and already-adapted PCS XYZ are never implicitly adapted.
 */
enum IrisColorimetricIntent {
    IRIS_COLORIMETRIC_RELATIVE_RGB,
    IRIS_COLORIMETRIC_ABSOLUTE_XYZ,
    IRIS_COLORIMETRIC_ADAPTED_PCS,
};

typedef struct {
    double x;
    double y;
} IrisChromaticityRec;

/**
 * Immutable parametric source description.
 *
 * For RGB, reference_white_nits is required for LINEAR and SRGB and must be
 * zero for PQ, whose decoded values already represent absolute luminance.
 * For XYZ, xyz_scale_nits converts the stored XYZ values to cd/m²; the
 * declared white point is descriptive and does not request chromatic
 * adaptation. Unused fields must be zero.
 */
typedef struct {
    enum IrisColorModel model;
    enum IrisColorimetricIntent intent;
    enum IrisTransferFunction transfer;
    IrisChromaticityRec red;
    IrisChromaticityRec green;
    IrisChromaticityRec blue;
    IrisChromaticityRec white;
    double reference_white_nits;
    double xyz_scale_nits;
} IrisColorDescriptionRec;

/** Alpha representation is independent of the packed pixel channel layout. */
enum IrisAlphaMode {
    IRIS_ALPHA_NONE,
    IRIS_ALPHA_STRAIGHT,
    IRIS_ALPHA_PREMULTIPLIED_ENCODED,
    IRIS_ALPHA_PREMULTIPLIED_LINEAR,
};

/**
 * Explicit packed UNORM source pixel layout.
 *
 * Channel offsets are bit positions in the native pixel word (up to 32 bits).
 * RGB channels are mandatory and non-overlapping. Alpha is optional. The
 * Pixmap matcher remains responsible for confirming this layout against the
 * actual storage; depth and bits-per-pixel alone are insufficient.
 */
typedef struct {
    uint8_t bits_per_pixel;
    uint8_t red_offset;
    uint8_t red_width;
    uint8_t green_offset;
    uint8_t green_width;
    uint8_t blue_offset;
    uint8_t blue_width;
    uint8_t alpha_offset;
    uint8_t alpha_width;
} IrisPackedPixelFormatRec;

/** Validate a parametric Color Description without modifying it. */
bool IrisColorDescriptionValidate(const IrisColorDescriptionRec *description);

/** Validate a packed UNORM format without modifying it. */
bool IrisPackedPixelFormatValidate(const IrisPackedPixelFormatRec *format);

/** Validate alpha interpretation against the presence of a packed alpha channel. */
bool IrisPackedPixelFormatValidateAlphaMode(const IrisPackedPixelFormatRec *format,
                                            enum IrisAlphaMode alpha_mode);

#endif /* _XLIBRE_XSERVER_IRIS_COLOR_H */
