/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#ifndef _XLIBRE_XSERVER_IRIS_COLOR_H
#define _XLIBRE_XSERVER_IRIS_COLOR_H

#include <stdbool.h>
#include <stdint.h>

#include <X11/Xfuncproto.h>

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
 * RGB component code range. Full Range maps each UNORM code over its full
 * representable range. RGB Studio-Swing maps nominal black/white to 16/235
 * at eight bits, scaled by the component width. Alpha always uses Full Range.
 */
enum IrisComponentCodeRange {
    IRIS_COMPONENT_RANGE_FULL,
    IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING,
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
 * RGB descriptions define source encoding only. component_range applies to
 * RGB components and is validated together with the packed pixel layout.
 * Relative-light RGB is mapped
 * to absolute luminance by the rendering policy, not by this description.
 * PQ decoding already produces absolute luminance. For XYZ, xyz_scale_nits
 * converts the stored XYZ values to cd/m²; the declared white point is
 * descriptive and does not request chromatic adaptation. Unused fields must
 * be zero.
 */
typedef struct {
    enum IrisColorModel model;
    enum IrisColorimetricIntent intent;
    enum IrisTransferFunction transfer;
    enum IrisComponentCodeRange component_range;
    IrisChromaticityRec red;
    IrisChromaticityRec green;
    IrisChromaticityRec blue;
    IrisChromaticityRec white;
    double xyz_scale_nits;
} IrisColorDescriptionRec;

/**
 * Rendering policy for relative-light source encodings.
 *
 * relative_white_nits maps neutral relative-light source white to absolute
 * luminance before conversion to the common working-space scale. It is a
 * session/rendering policy, never part of an Image Description. Absolute
 * PQ and XYZ sources bypass this mapping.
 */
typedef struct {
    double relative_white_nits;
} IrisRenderingPolicyRec;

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


/** A double-precision 3x3 colorimetric transform matrix. */
typedef struct {
    double m[3][3];
} IrisColorMatrix3x3Rec;

/**
 * One decoded pixel in the compositor working space: linear BT.2020/D65,
 * 203 cd/m² reference scale, with premultiplied RGB and linear alpha.
 */
typedef struct {
    double red;
    double green;
    double blue;
    double alpha;
} IrisWorkingPixelRec;

/**
 * Build a relative RGB-to-RGB colorimetric transform.
 *
 * Input values must already be transfer-decoded and have their RGB component
 * code range normalized. The result includes full linear Bradford adaptation
 * from the source white to the destination white, followed by conversion to
 * the destination primaries. It does not apply luminance scaling, clamp gamut
 * excursions, or process alpha. Near-singularity thresholds are intentionally
 * not imposed pending the numeric-conditioning policy decision.
 *
 * The output matrix is unchanged on failure.
 */
_X_EXPORT bool IrisColorTransformBuildRgbToRgb(
    const IrisColorDescriptionRec *source,
    const IrisChromaticityRec *destination_red,
    const IrisChromaticityRec *destination_green,
    const IrisChromaticityRec *destination_blue,
    const IrisChromaticityRec *destination_white,
    IrisColorMatrix3x3Rec *transform);


/**
 * Normalize one unsigned RGB component according to its declared code range.
 *
 * The caller must validate the complete packed format against the Color
 * Description before normalizing individual components.
 */
bool IrisColorComponentNormalize(uint32_t code, uint8_t width,
                                 enum IrisComponentCodeRange range,
                                 double *normalized);

/**
 * Decode one normalized RGB transfer-function sample.
 *
 * Linear and extended sRGB preserve out-of-range values. PQ clamps its input
 * to [0, 1] immediately before the EOTF and returns absolute cd/m².
 */
bool IrisTransferDecode(enum IrisTransferFunction transfer, double encoded,
                        double *linear);

/**
 * Decode one packed RGB pixel into the compositor working space.
 *
 * This CPU reference is intended to validate the future GPU implementation,
 * not as a rendering hot path. It applies component-range normalization,
 * transfer decoding, the source-to-working RGB matrix, relative-white policy
 * where applicable, and linear premultiplication. Encoded-premultiplied input
 * is unpremultiplied before transfer decoding; linear-premultiplied input is
 * unpremultiplied after decoding. Zero-alpha pixels produce zero RGB.
 *
 * The packed format must describe RGB channels. XYZ descriptions are not
 * supported by this helper. A rendering policy is required for relative-light
 * sources and may be NULL for absolute PQ sources. The result is unchanged
 * on failure.
 */
bool IrisColorDecodePackedPixelReference(
    uint32_t pixel, const IrisPackedPixelFormatRec *format,
    const IrisColorDescriptionRec *description, enum IrisAlphaMode alpha_mode,
    const IrisRenderingPolicyRec *policy, IrisWorkingPixelRec *working);

/** Validate a parametric Color Description without modifying it. */
_X_EXPORT bool IrisColorDescriptionValidate(const IrisColorDescriptionRec *description);

/** Validate a relative-light rendering policy without modifying it. */
bool IrisRenderingPolicyValidate(const IrisRenderingPolicyRec *policy);

/** Validate a packed UNORM format without modifying it. */
bool IrisPackedPixelFormatValidate(const IrisPackedPixelFormatRec *format);

/**
 * Validate a packed format against an Image Description. Restricted RGB
 * Studio-Swing requires equal RGB component widths of at least eight bits.
 */
_X_EXPORT bool IrisPackedPixelFormatValidateColorDescription(
    const IrisPackedPixelFormatRec *format,
    const IrisColorDescriptionRec *description);

/**
 * Validate alpha interpretation against the presence of a packed alpha
 * channel. Alpha code values always use their full UNORM range.
 */
_X_EXPORT bool IrisPackedPixelFormatValidateAlphaMode(const IrisPackedPixelFormatRec *format,
                                            enum IrisAlphaMode alpha_mode);

#endif /* _XLIBRE_XSERVER_IRIS_COLOR_H */
