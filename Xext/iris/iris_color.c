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
        chromaticity->x + chromaticity->y < 1.0;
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
