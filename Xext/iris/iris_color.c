/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */

#include <dix-config.h>

#include <math.h>
#include <stdint.h>

#include "Xext/iris/iris_color.h"

/** Check that a chromaticity is finite and inside the CIE xy simplex. */
static bool iris_chromaticity_valid(const IrisChromaticityRec *chromaticity)
{
    return chromaticity && isfinite(chromaticity->x) &&
        isfinite(chromaticity->y) && chromaticity->x > 0.0 &&
        chromaticity->y > 0.0 &&
        chromaticity->x + chromaticity->y <= 1.0;
}

/** Return the determinant of the unscaled RGB-to-XYZ primary matrix. */
static double iris_rgb_primary_determinant(const IrisColorDescriptionRec *desc)
{
    double rx = desc->red.x / desc->red.y;
    double rz = (1.0 - desc->red.x - desc->red.y) / desc->red.y;
    double gx = desc->green.x / desc->green.y;
    double gz = (1.0 - desc->green.x - desc->green.y) / desc->green.y;
    double bx = desc->blue.x / desc->blue.y;
    double bz = (1.0 - desc->blue.x - desc->blue.y) / desc->blue.y;

    return rx * (gz - bz) - gx * (rz - bz) + bx * (rz - gz);
}

bool IrisColorDescriptionValidate(const IrisColorDescriptionRec *description)
{
    double determinant;

    if (!description || !iris_chromaticity_valid(&description->white)) {
        return false;
    }

    switch (description->model) {
    case IRIS_COLOR_MODEL_RGB:
        if (description->intent != IRIS_COLORIMETRIC_RELATIVE_RGB ||
            !iris_chromaticity_valid(&description->red) ||
            !iris_chromaticity_valid(&description->green) ||
            !iris_chromaticity_valid(&description->blue) ||
            description->xyz_scale_nits != 0.0) {
            return false;
        }

        if ((description->red.x == description->green.x &&
             description->red.y == description->green.y) ||
            (description->green.x == description->blue.x &&
             description->green.y == description->blue.y) ||
            (description->blue.x == description->red.x &&
             description->blue.y == description->red.y)) {
            return false;
        }

        determinant = iris_rgb_primary_determinant(description);
        /* Numeric conditioning tolerances remain an owner/spec decision. */
        if (!isfinite(determinant) || determinant == 0.0) {
            return false;
        }

        switch (description->component_range) {
        case IRIS_COMPONENT_RANGE_FULL:
        case IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING:
            break;
        default:
            return false;
        }

        switch (description->transfer) {
        case IRIS_TRANSFER_LINEAR:
        case IRIS_TRANSFER_SRGB:
        case IRIS_TRANSFER_PQ:
            return true;
        default:
            return false;
        }
    case IRIS_COLOR_MODEL_XYZ:
        if ((description->intent != IRIS_COLORIMETRIC_ABSOLUTE_XYZ &&
             description->intent != IRIS_COLORIMETRIC_ADAPTED_PCS) ||
            description->transfer != IRIS_TRANSFER_LINEAR ||
            description->component_range != IRIS_COMPONENT_RANGE_FULL ||
            !isfinite(description->xyz_scale_nits) ||
            description->xyz_scale_nits <= 0.0) {
            return false;
        }

        return description->red.x == 0.0 && description->red.y == 0.0 &&
            description->green.x == 0.0 && description->green.y == 0.0 &&
            description->blue.x == 0.0 && description->blue.y == 0.0;
    default:
        return false;
    }
}

bool IrisRenderingPolicyValidate(const IrisRenderingPolicyRec *policy)
{
    return policy && isfinite(policy->relative_white_nits) &&
        policy->relative_white_nits > 0.0;
}

/** Build a channel mask after the caller has checked its bounds. */
static uint32_t iris_component_mask(uint8_t offset, uint8_t width)
{
    if (width == 32) {
        return UINT32_MAX;
    }

    return ((UINT32_C(1) << width) - 1) << offset;
}

bool IrisPackedPixelFormatValidate(const IrisPackedPixelFormatRec *format)
{
    uint32_t red_mask;
    uint32_t green_mask;
    uint32_t blue_mask;
    uint32_t alpha_mask = 0;
    unsigned int red_end;
    unsigned int green_end;
    unsigned int blue_end;
    unsigned int alpha_end = 0;

    if (!format || format->bits_per_pixel == 0 ||
        format->bits_per_pixel > 32 || format->red_width == 0 ||
        format->green_width == 0 || format->blue_width == 0 ||
        format->red_width > 32 || format->green_width > 32 ||
        format->blue_width > 32 || format->alpha_width > 32) {
        return false;
    }

    red_end = format->red_offset + format->red_width;
    green_end = format->green_offset + format->green_width;
    blue_end = format->blue_offset + format->blue_width;
    if (red_end > format->bits_per_pixel ||
        green_end > format->bits_per_pixel ||
        blue_end > format->bits_per_pixel) {
        return false;
    }

    red_mask = iris_component_mask(format->red_offset, format->red_width);
    green_mask = iris_component_mask(format->green_offset, format->green_width);
    blue_mask = iris_component_mask(format->blue_offset, format->blue_width);
    if ((red_mask & green_mask) || (red_mask & blue_mask) ||
        (green_mask & blue_mask)) {
        return false;
    }

    if (format->alpha_width == 0) {
        return format->alpha_offset == 0;
    }

    alpha_end = format->alpha_offset + format->alpha_width;
    if (alpha_end > format->bits_per_pixel) {
        return false;
    }

    alpha_mask = iris_component_mask(format->alpha_offset, format->alpha_width);
    return !(alpha_mask & (red_mask | green_mask | blue_mask));
}

bool IrisPackedPixelFormatValidateColorDescription(
    const IrisPackedPixelFormatRec *format,
    const IrisColorDescriptionRec *description)
{
    if (!IrisPackedPixelFormatValidate(format) ||
        !IrisColorDescriptionValidate(description)) {
        return false;
    }

    if (description->component_range == IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING) {
        return format->red_width >= 8 &&
            format->red_width == format->green_width &&
            format->red_width == format->blue_width;
    }

    return true;
}

bool IrisPackedPixelFormatValidateAlphaMode(const IrisPackedPixelFormatRec *format,
                                            enum IrisAlphaMode alpha_mode)
{
    if (!IrisPackedPixelFormatValidate(format) ||
        alpha_mode < IRIS_ALPHA_NONE ||
        alpha_mode > IRIS_ALPHA_PREMULTIPLIED_LINEAR) {
        return false;
    }

    return (format->alpha_width == 0) == (alpha_mode == IRIS_ALPHA_NONE);
}


/** Return whether every matrix element is finite. */
static bool iris_matrix_finite(const IrisColorMatrix3x3Rec *matrix)
{
    for (unsigned int row = 0; row < 3; row++) {
        for (unsigned int column = 0; column < 3; column++) {
            if (!isfinite(matrix->m[row][column])) {
                return false;
            }
        }
    }

    return true;
}

/** Multiply two matrices without modifying either input. */
static void iris_matrix_multiply(const IrisColorMatrix3x3Rec *left,
                                 const IrisColorMatrix3x3Rec *right,
                                 IrisColorMatrix3x3Rec *result)
{
    IrisColorMatrix3x3Rec product = { 0 };

    for (unsigned int row = 0; row < 3; row++) {
        for (unsigned int column = 0; column < 3; column++) {
            for (unsigned int k = 0; k < 3; k++) {
                product.m[row][column] +=
                    left->m[row][k] * right->m[k][column];
            }
        }
    }

    *result = product;
}

/** Invert a nonsingular 3x3 matrix; no conditioning tolerance is applied. */
static bool iris_matrix_inverse(const IrisColorMatrix3x3Rec *matrix,
                                IrisColorMatrix3x3Rec *inverse)
{
    double a = matrix->m[0][0];
    double b = matrix->m[0][1];
    double c = matrix->m[0][2];
    double d = matrix->m[1][0];
    double e = matrix->m[1][1];
    double f = matrix->m[1][2];
    double g = matrix->m[2][0];
    double h = matrix->m[2][1];
    double i = matrix->m[2][2];
    double determinant = a * (e * i - f * h) -
        b * (d * i - f * g) + c * (d * h - e * g);
    IrisColorMatrix3x3Rec result;

    if (!isfinite(determinant) || determinant == 0.0) {
        return false;
    }

    result.m[0][0] = (e * i - f * h) / determinant;
    result.m[0][1] = (c * h - b * i) / determinant;
    result.m[0][2] = (b * f - c * e) / determinant;
    result.m[1][0] = (f * g - d * i) / determinant;
    result.m[1][1] = (a * i - c * g) / determinant;
    result.m[1][2] = (c * d - a * f) / determinant;
    result.m[2][0] = (d * h - e * g) / determinant;
    result.m[2][1] = (b * g - a * h) / determinant;
    result.m[2][2] = (a * e - b * d) / determinant;

    if (!iris_matrix_finite(&result)) {
        return false;
    }

    *inverse = result;
    return true;
}

/** Convert xy chromaticity to XYZ with Y normalized to one. */
static void iris_chromaticity_to_xyz(const IrisChromaticityRec *chromaticity,
                                     double xyz[3])
{
    xyz[0] = chromaticity->x / chromaticity->y;
    xyz[1] = 1.0;
    xyz[2] = (1.0 - chromaticity->x - chromaticity->y) /
        chromaticity->y;
}

/** Build an RGB-to-XYZ matrix whose white has Y equal to one. */
static bool iris_rgb_to_xyz_matrix(const IrisChromaticityRec *red,
                                   const IrisChromaticityRec *green,
                                   const IrisChromaticityRec *blue,
                                   const IrisChromaticityRec *white,
                                   IrisColorMatrix3x3Rec *matrix)
{
    IrisColorMatrix3x3Rec primaries = {
        .m = {
            { red->x / red->y, green->x / green->y, blue->x / blue->y },
            { 1.0, 1.0, 1.0 },
            { (1.0 - red->x - red->y) / red->y,
              (1.0 - green->x - green->y) / green->y,
              (1.0 - blue->x - blue->y) / blue->y },
        },
    };
    IrisColorMatrix3x3Rec inverse;
    double white_xyz[3];
    double scale[3];

    if (!iris_chromaticity_valid(red) ||
        !iris_chromaticity_valid(green) ||
        !iris_chromaticity_valid(blue) ||
        !iris_chromaticity_valid(white) ||
        (red->x == green->x && red->y == green->y) ||
        (green->x == blue->x && green->y == blue->y) ||
        (blue->x == red->x && blue->y == red->y) ||
        !iris_matrix_inverse(&primaries, &inverse)) {
        return false;
    }

    iris_chromaticity_to_xyz(white, white_xyz);
    for (unsigned int row = 0; row < 3; row++) {
        scale[row] = inverse.m[row][0] * white_xyz[0] +
            inverse.m[row][1] * white_xyz[1] +
            inverse.m[row][2] * white_xyz[2];
        if (!isfinite(scale[row])) {
            return false;
        }
    }

    for (unsigned int row = 0; row < 3; row++) {
        for (unsigned int column = 0; column < 3; column++) {
            matrix->m[row][column] =
                primaries.m[row][column] * scale[column];
        }
    }

    return iris_matrix_finite(matrix);
}

/** Build the full Bradford adaptation from one normalized white to another. */
static bool iris_bradford_adaptation(const IrisChromaticityRec *source_white,
                                     const IrisChromaticityRec *destination_white,
                                     IrisColorMatrix3x3Rec *adaptation)
{
    static const IrisColorMatrix3x3Rec bradford = {
        .m = {
            { 0.8951, 0.2664, -0.1614 },
            { -0.7502, 1.7135, 0.0367 },
            { 0.0389, -0.0685, 1.0296 },
        },
    };
    IrisColorMatrix3x3Rec inverse_bradford;
    IrisColorMatrix3x3Rec scaled;
    double source_xyz[3];
    double destination_xyz[3];
    double source_cone[3];
    double destination_cone[3];
    IrisColorMatrix3x3Rec result = { 0 };

    if (source_white->x == destination_white->x &&
        source_white->y == destination_white->y) {
        for (unsigned int i = 0; i < 3; i++) {
            result.m[i][i] = 1.0;
        }
        *adaptation = result;
        return true;
    }

    if (!iris_matrix_inverse(&bradford, &inverse_bradford)) {
        return false;
    }

    iris_chromaticity_to_xyz(source_white, source_xyz);
    iris_chromaticity_to_xyz(destination_white, destination_xyz);
    for (unsigned int row = 0; row < 3; row++) {
        source_cone[row] = bradford.m[row][0] * source_xyz[0] +
            bradford.m[row][1] * source_xyz[1] +
            bradford.m[row][2] * source_xyz[2];
        destination_cone[row] = bradford.m[row][0] * destination_xyz[0] +
            bradford.m[row][1] * destination_xyz[1] +
            bradford.m[row][2] * destination_xyz[2];
        if (!isfinite(source_cone[row]) || source_cone[row] == 0.0 ||
            !isfinite(destination_cone[row])) {
            return false;
        }
    }

    for (unsigned int row = 0; row < 3; row++) {
        for (unsigned int column = 0; column < 3; column++) {
            scaled.m[row][column] = row == column ?
                destination_cone[row] / source_cone[row] : 0.0;
        }
    }

    iris_matrix_multiply(&scaled, &bradford, &result);
    iris_matrix_multiply(&inverse_bradford, &result, adaptation);
    return iris_matrix_finite(adaptation);
}

bool IrisColorTransformBuildRgbToRgb(
    const IrisColorDescriptionRec *source,
    const IrisChromaticityRec *destination_red,
    const IrisChromaticityRec *destination_green,
    const IrisChromaticityRec *destination_blue,
    const IrisChromaticityRec *destination_white,
    IrisColorMatrix3x3Rec *transform)
{
    IrisColorMatrix3x3Rec source_to_xyz;
    IrisColorMatrix3x3Rec destination_to_xyz;
    IrisColorMatrix3x3Rec xyz_to_destination;
    IrisColorMatrix3x3Rec adaptation;
    IrisColorMatrix3x3Rec adapted_source;
    IrisColorMatrix3x3Rec result;

    if (!source || source->model != IRIS_COLOR_MODEL_RGB ||
        source->intent != IRIS_COLORIMETRIC_RELATIVE_RGB ||
        !IrisColorDescriptionValidate(source) ||
        !destination_red || !destination_green || !destination_blue ||
        !destination_white || !transform ||
        !iris_rgb_to_xyz_matrix(&source->red, &source->green, &source->blue,
                                &source->white, &source_to_xyz) ||
        !iris_rgb_to_xyz_matrix(destination_red, destination_green,
                                destination_blue, destination_white,
                                &destination_to_xyz) ||
        !iris_matrix_inverse(&destination_to_xyz, &xyz_to_destination) ||
        !iris_bradford_adaptation(&source->white, destination_white,
                                  &adaptation)) {
        return false;
    }

    iris_matrix_multiply(&adaptation, &source_to_xyz, &adapted_source);
    iris_matrix_multiply(&xyz_to_destination, &adapted_source, &result);
    if (!iris_matrix_finite(&result)) {
        return false;
    }

    *transform = result;
    return true;
}


bool IrisColorComponentNormalize(uint32_t code, uint8_t width,
                                 enum IrisComponentCodeRange range,
                                 double *normalized)
{
    uint64_t maximum;
    double result;

    if (!normalized || width == 0 || width > 32) {
        return false;
    }

    maximum = width == 32 ? UINT32_MAX : (UINT64_C(1) << width) - 1;
    if (code > maximum) {
        return false;
    }

    switch (range) {
    case IRIS_COMPONENT_RANGE_FULL:
        result = (double) code / (double) maximum;
        break;
    case IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING:
        if (width < 8) {
            return false;
        }
        result = ((double) code -
                  16.0 * (double) (UINT64_C(1) << (width - 8))) /
            (219.0 * (double) (UINT64_C(1) << (width - 8)));
        break;
    default:
        return false;
    }

    if (!isfinite(result)) {
        return false;
    }

    *normalized = result;
    return true;
}

bool IrisTransferDecode(enum IrisTransferFunction transfer, double encoded,
                        double *linear)
{
    static const double pq_m1 = 2610.0 / 16384.0;
    static const double pq_m2 = 2523.0 / 32.0;
    static const double pq_c1 = 3424.0 / 4096.0;
    static const double pq_c2 = 2413.0 / 128.0;
    static const double pq_c3 = 2392.0 / 128.0;
    double result;

    if (!linear || !isfinite(encoded)) {
        return false;
    }

    switch (transfer) {
    case IRIS_TRANSFER_LINEAR:
        result = encoded;
        break;
    case IRIS_TRANSFER_SRGB:
        result = encoded <= 0.04045 ? encoded / 12.92 :
            pow((encoded + 0.055) / 1.055, 2.4);
        break;
    case IRIS_TRANSFER_PQ:
        encoded = encoded < 0.0 ? 0.0 : encoded > 1.0 ? 1.0 : encoded;
        encoded = pow(encoded, 1.0 / pq_m2);
        result = 10000.0 * pow(
            fmax(encoded - pq_c1, 0.0) /
            (pq_c2 - pq_c3 * encoded), 1.0 / pq_m1);
        break;
    default:
        return false;
    }

    if (!isfinite(result)) {
        return false;
    }

    *linear = result;
    return true;
}

/** Extract one component from a validated native packed pixel word. */
static uint32_t iris_extract_packed_component(uint32_t pixel, uint8_t offset,
                                              uint8_t width)
{
    uint32_t mask = width == 32 ? UINT32_MAX :
        (UINT32_C(1) << width) - 1;

    return (pixel >> offset) & mask;
}

bool IrisColorDecodePackedPixelReference(
    uint32_t pixel, const IrisPackedPixelFormatRec *format,
    const IrisColorDescriptionRec *description, enum IrisAlphaMode alpha_mode,
    const IrisRenderingPolicyRec *policy, IrisWorkingPixelRec *working)
{
    static const IrisChromaticityRec working_red = { 0.708, 0.292 };
    static const IrisChromaticityRec working_green = { 0.170, 0.797 };
    static const IrisChromaticityRec working_blue = { 0.131, 0.046 };
    static const IrisChromaticityRec working_white = { 0.3127, 0.3290 };
    uint8_t offsets[3];
    uint8_t widths[3];
    IrisColorMatrix3x3Rec transform;
    IrisWorkingPixelRec result;
    double encoded[3];
    double decoded[3];
    double transformed[3];
    double alpha = 1.0;
    double scale;
    uint32_t code;

    if (!working || !format || !description ||
        description->model != IRIS_COLOR_MODEL_RGB ||
        !IrisPackedPixelFormatValidateColorDescription(format, description) ||
        !IrisPackedPixelFormatValidateAlphaMode(format, alpha_mode) ||
        (description->transfer != IRIS_TRANSFER_PQ &&
         !IrisRenderingPolicyValidate(policy))) {
        return false;
    }

    offsets[0] = format->red_offset;
    offsets[1] = format->green_offset;
    offsets[2] = format->blue_offset;
    widths[0] = format->red_width;
    widths[1] = format->green_width;
    widths[2] = format->blue_width;

    if (format->alpha_width != 0) {
        code = iris_extract_packed_component(pixel, format->alpha_offset,
                                             format->alpha_width);
        if (!IrisColorComponentNormalize(code, format->alpha_width,
                                         IRIS_COMPONENT_RANGE_FULL, &alpha)) {
            return false;
        }
    }

    if (alpha == 0.0) {
        result = (IrisWorkingPixelRec) { 0 };
        *working = result;
        return true;
    }

    for (unsigned int channel = 0; channel < 3; channel++) {
        code = iris_extract_packed_component(pixel, offsets[channel],
                                             widths[channel]);
        if (!IrisColorComponentNormalize(code, widths[channel],
                                         description->component_range,
                                         &encoded[channel])) {
            return false;
        }

        if (alpha_mode == IRIS_ALPHA_PREMULTIPLIED_ENCODED) {
            encoded[channel] /= alpha;
        }

        if (!IrisTransferDecode(description->transfer, encoded[channel],
                                &decoded[channel])) {
            return false;
        }

        if (alpha_mode == IRIS_ALPHA_PREMULTIPLIED_LINEAR) {
            decoded[channel] /= alpha;
            if (!isfinite(decoded[channel])) {
                return false;
            }
        }
    }

    if (!IrisColorTransformBuildRgbToRgb(
            description, &working_red, &working_green, &working_blue,
            &working_white, &transform)) {
        return false;
    }

    for (unsigned int row = 0; row < 3; row++) {
        transformed[row] = 0.0;
        for (unsigned int column = 0; column < 3; column++) {
            transformed[row] += transform.m[row][column] * decoded[column];
        }
        if (!isfinite(transformed[row])) {
            return false;
        }
    }

    scale = description->transfer == IRIS_TRANSFER_PQ ?
        1.0 / 203.0 : policy->relative_white_nits / 203.0;
    result.red = transformed[0] * scale * alpha;
    result.green = transformed[1] * scale * alpha;
    result.blue = transformed[2] * scale * alpha;
    result.alpha = alpha;

    if (!isfinite(result.red) || !isfinite(result.green) ||
        !isfinite(result.blue) || !isfinite(result.alpha)) {
        return false;
    }

    *working = result;
    return true;
}
