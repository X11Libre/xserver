/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */

#include <assert.h>
#include <math.h>

#include "Xext/iris/iris_color.h"

static IrisColorDescriptionRec valid_srgb(void)
{
    return (IrisColorDescriptionRec) {
        .model = IRIS_COLOR_MODEL_RGB,
        .intent = IRIS_COLORIMETRIC_RELATIVE_RGB,
        .transfer = IRIS_TRANSFER_SRGB,
        .red = { 0.64, 0.33 },
        .green = { 0.30, 0.60 },
        .blue = { 0.15, 0.06 },
        .white = { 0.3127, 0.3290 },
    };
}

static void test_color_description(void)
{
    IrisColorDescriptionRec description = valid_srgb();

    assert(IrisColorDescriptionValidate(&description));

    description.transfer = IRIS_TRANSFER_LINEAR;
    assert(IrisColorDescriptionValidate(&description));

    description.transfer = IRIS_TRANSFER_PQ;
    assert(IrisColorDescriptionValidate(&description));

    description.component_range = IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING;
    assert(IrisColorDescriptionValidate(&description));
    description.component_range = (enum IrisComponentCodeRange) 99;
    assert(!IrisColorDescriptionValidate(&description));

    description = valid_srgb();
    description.xyz_scale_nits = 1.0;
    assert(!IrisColorDescriptionValidate(&description));

    description = valid_srgb();
    description.white.x = NAN;
    assert(!IrisColorDescriptionValidate(&description));

    description = valid_srgb();
    description.green = description.red;
    assert(!IrisColorDescriptionValidate(&description));

    description = (IrisColorDescriptionRec) {
        .model = IRIS_COLOR_MODEL_XYZ,
        .intent = IRIS_COLORIMETRIC_ABSOLUTE_XYZ,
        .transfer = IRIS_TRANSFER_LINEAR,
        .white = { 0.3127, 0.3290 },
        .xyz_scale_nits = 1.0,
    };
    assert(IrisColorDescriptionValidate(&description));

    description.component_range = IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING;
    assert(!IrisColorDescriptionValidate(&description));

    description.intent = IRIS_COLORIMETRIC_RELATIVE_RGB;
    assert(!IrisColorDescriptionValidate(&description));
}

static void test_rendering_policy(void)
{
    IrisRenderingPolicyRec policy = { .relative_white_nits = 203.0 };

    assert(IrisRenderingPolicyValidate(&policy));

    policy.relative_white_nits = 80.0;
    assert(IrisRenderingPolicyValidate(&policy));

    policy.relative_white_nits = 0.0;
    assert(!IrisRenderingPolicyValidate(&policy));

    policy.relative_white_nits = INFINITY;
    assert(!IrisRenderingPolicyValidate(&policy));

    policy.relative_white_nits = NAN;
    assert(!IrisRenderingPolicyValidate(&policy));
}

static void test_packed_pixel_format(void)
{
    IrisColorDescriptionRec description = valid_srgb();
    IrisPackedPixelFormatRec format = {
        .bits_per_pixel = 32,
        .red_offset = 16,
        .red_width = 8,
        .green_offset = 8,
        .green_width = 8,
        .blue_offset = 0,
        .blue_width = 8,
        .alpha_offset = 24,
        .alpha_width = 8,
    };

    assert(IrisPackedPixelFormatValidate(&format));
    assert(IrisPackedPixelFormatValidateColorDescription(&format, &description));
    assert(IrisPackedPixelFormatValidateAlphaMode(&format, IRIS_ALPHA_STRAIGHT));
    assert(IrisPackedPixelFormatValidateAlphaMode(
        &format, IRIS_ALPHA_PREMULTIPLIED_ENCODED));
    assert(IrisPackedPixelFormatValidateAlphaMode(
        &format, IRIS_ALPHA_PREMULTIPLIED_LINEAR));
    assert(!IrisPackedPixelFormatValidateAlphaMode(&format, IRIS_ALPHA_NONE));

    format.green_offset = 16;
    assert(!IrisPackedPixelFormatValidate(&format));

    format = (IrisPackedPixelFormatRec) {
        .bits_per_pixel = 32,
        .red_offset = 20,
        .red_width = 10,
        .green_offset = 10,
        .green_width = 10,
        .blue_offset = 0,
        .blue_width = 10,
        .alpha_offset = 30,
        .alpha_width = 2,
    };
    assert(IrisPackedPixelFormatValidate(&format));

    format.green_width = 9;
    assert(IrisPackedPixelFormatValidate(&format));
    assert(IrisPackedPixelFormatValidateColorDescription(&format, &description));
    format.green_width = 10;
    description.component_range = IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING;
    assert(IrisPackedPixelFormatValidateColorDescription(&format, &description));
    format.green_width = 9;
    assert(!IrisPackedPixelFormatValidateColorDescription(&format, &description));
    format.green_width = 10;
    format.red_width = 7;
    format.green_width = 7;
    format.blue_width = 7;
    assert(!IrisPackedPixelFormatValidateColorDescription(&format, &description));
    format.red_width = 8;
    format.green_width = 8;
    format.blue_width = 8;
    assert(IrisPackedPixelFormatValidateColorDescription(&format, &description));

    format = (IrisPackedPixelFormatRec) {
        .bits_per_pixel = 32,
        .red_offset = 20,
        .red_width = 10,
        .green_offset = 10,
        .green_width = 10,
        .blue_offset = 0,
        .blue_width = 10,
        .alpha_offset = 0,
        .alpha_width = 2,
    };
    assert(!IrisPackedPixelFormatValidate(&format));

    format = (IrisPackedPixelFormatRec) {
        .bits_per_pixel = 24,
        .red_offset = 16,
        .red_width = 8,
        .green_offset = 8,
        .green_width = 8,
        .blue_offset = 0,
        .blue_width = 8,
    };
    assert(IrisPackedPixelFormatValidate(&format));
    assert(IrisPackedPixelFormatValidateAlphaMode(&format, IRIS_ALPHA_NONE));
    assert(!IrisPackedPixelFormatValidateAlphaMode(&format, IRIS_ALPHA_STRAIGHT));
}

int main(void)
{
    test_color_description();
    test_rendering_policy();
    test_packed_pixel_format();
    return 0;
}
