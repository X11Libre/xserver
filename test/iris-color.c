/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */

#include <stddef.h>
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


static bool matrix_near(double actual, double expected, double tolerance)
{
    double difference = actual - expected;

    return difference >= -tolerance && difference <= tolerance;
}

static void test_rgb_color_transform(void)
{
    static const IrisChromaticityRec bt2020_red = { 0.708, 0.292 };
    static const IrisChromaticityRec bt2020_green = { 0.170, 0.797 };
    static const IrisChromaticityRec bt2020_blue = { 0.131, 0.046 };
    static const IrisChromaticityRec d65 = { 0.3127, 0.3290 };
    static const double srgb_to_bt2020[3][3] = {
        { 0.6274039, 0.3292830, 0.0433131 },
        { 0.0690973, 0.9195404, 0.0113623 },
        { 0.0163914, 0.0880133, 0.8955953 },
    };
    static const double srgb_d50_to_bt2020_d65[3][3] = {
        { 0.6951838, 0.2726356, 0.0321806 },
        { 0.0812601, 0.9130171, 0.0057228 },
        { 0.0271502, 0.1122175, 0.8606323 },
    };
    IrisColorDescriptionRec source = valid_srgb();
    IrisColorDescriptionRec bt2020 = {
        .model = IRIS_COLOR_MODEL_RGB,
        .intent = IRIS_COLORIMETRIC_RELATIVE_RGB,
        .transfer = IRIS_TRANSFER_LINEAR,
        .red = { 0.708, 0.292 },
        .green = { 0.170, 0.797 },
        .blue = { 0.131, 0.046 },
        .white = { 0.3127, 0.3290 },
    };
    IrisColorMatrix3x3Rec transform;

    assert(IrisColorDescriptionValidate(&source));
    assert(IrisColorDescriptionValidate(&bt2020));
    assert(IrisColorTransformBuildRgbToRgb(
        &bt2020, &bt2020.red, &bt2020.green, &bt2020.blue, &bt2020.white,
        &transform));
    for (unsigned int row = 0; row < 3; row++) {
        for (unsigned int column = 0; column < 3; column++) {
            assert(matrix_near(transform.m[row][column],
                               row == column ? 1.0 : 0.0, 1e-12));
        }
    }

    assert(IrisColorTransformBuildRgbToRgb(
        &source, &bt2020_red, &bt2020_green, &bt2020_blue, &d65, &transform));
    for (unsigned int row = 0; row < 3; row++) {
        for (unsigned int column = 0; column < 3; column++) {
            assert(matrix_near(transform.m[row][column],
                               srgb_to_bt2020[row][column], 1e-6));
        }
    }

    assert(IrisColorTransformBuildRgbToRgb(
        &source, &source.red, &source.green, &source.blue, &source.white,
        &transform));
    for (unsigned int row = 0; row < 3; row++) {
        for (unsigned int column = 0; column < 3; column++) {
            assert(matrix_near(transform.m[row][column],
                               row == column ? 1.0 : 0.0, 1e-12));
        }
    }

    source.white = (IrisChromaticityRec) { 0.34567, 0.35850 };
    assert(IrisColorTransformBuildRgbToRgb(
        &source, &bt2020_red, &bt2020_green, &bt2020_blue, &d65, &transform));
    for (unsigned int row = 0; row < 3; row++) {
        for (unsigned int column = 0; column < 3; column++) {
            assert(matrix_near(transform.m[row][column],
                               srgb_d50_to_bt2020_d65[row][column], 1e-6));
        }
    }
    for (unsigned int row = 0; row < 3; row++) {
        double neutral = transform.m[row][0] + transform.m[row][1] +
            transform.m[row][2];
        assert(matrix_near(neutral, 1.0, 1e-10));
    }

    transform.m[0][0] = 42.0;
    assert(!IrisColorTransformBuildRgbToRgb(
        &source, &bt2020_red, &bt2020_red, &bt2020_blue, &d65, &transform));
    assert(transform.m[0][0] == 42.0);
}


static void test_component_code_normalization(void)
{
    double normalized = 123.0;

    assert(IrisColorComponentNormalize(
        0, 8, IRIS_COMPONENT_RANGE_FULL, &normalized));
    assert(normalized == 0.0);
    assert(IrisColorComponentNormalize(
        255, 8, IRIS_COMPONENT_RANGE_FULL, &normalized));
    assert(normalized == 1.0);
    assert(IrisColorComponentNormalize(
        UINT32_MAX, 32, IRIS_COMPONENT_RANGE_FULL, &normalized));
    assert(normalized == 1.0);
    assert(IrisColorComponentNormalize(
        16, 8, IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING, &normalized));
    assert(normalized == 0.0);
    assert(IrisColorComponentNormalize(
        235, 8, IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING, &normalized));
    assert(normalized == 1.0);
    assert(IrisColorComponentNormalize(
        0, 8, IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING, &normalized));
    assert(matrix_near(normalized, -16.0 / 219.0, 1e-12));
    assert(IrisColorComponentNormalize(
        940, 10, IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING, &normalized));
    assert(normalized == 1.0);
    assert(IrisColorComponentNormalize(
        1023, 10, IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING, &normalized));
    assert(normalized > 1.0);
    assert(IrisColorComponentNormalize(
        0, 12, IRIS_COMPONENT_RANGE_FULL, &normalized));
    assert(normalized == 0.0);
    assert(IrisColorComponentNormalize(
        4095, 12, IRIS_COMPONENT_RANGE_FULL, &normalized));
    assert(normalized == 1.0);
    assert(IrisColorComponentNormalize(
        0, 16, IRIS_COMPONENT_RANGE_FULL, &normalized));
    assert(normalized == 0.0);
    assert(IrisColorComponentNormalize(
        65535, 16, IRIS_COMPONENT_RANGE_FULL, &normalized));
    assert(normalized == 1.0);
    assert(IrisColorComponentNormalize(
        256, 12, IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING, &normalized));
    assert(normalized == 0.0);
    assert(IrisColorComponentNormalize(
        3760, 12, IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING, &normalized));
    assert(normalized == 1.0);
    assert(IrisColorComponentNormalize(
        4095, 12, IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING, &normalized));
    assert(normalized > 1.0);
    assert(IrisColorComponentNormalize(
        4096, 16, IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING, &normalized));
    assert(normalized == 0.0);
    assert(IrisColorComponentNormalize(
        60160, 16, IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING, &normalized));
    assert(normalized == 1.0);
    assert(IrisColorComponentNormalize(
        65535, 16, IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING, &normalized));
    assert(normalized > 1.0);
    assert(IrisColorComponentNormalize(
        0, 16, IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING, &normalized));
    assert(matrix_near(normalized, -16.0 / 219.0, 1e-12));
    normalized = 123.0;
    assert(!IrisColorComponentNormalize(
        256, 8, IRIS_COMPONENT_RANGE_FULL, &normalized));
    assert(normalized == 123.0);
    assert(!IrisColorComponentNormalize(
        16, 7, IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING, &normalized));
    assert(!IrisColorComponentNormalize(
        0, 0, IRIS_COMPONENT_RANGE_FULL, &normalized));
}

static void test_transfer_decode(void)
{
    double linear = 123.0;

    assert(IrisTransferDecode(IRIS_TRANSFER_LINEAR, -0.5, &linear));
    assert(linear == -0.5);
    assert(IrisTransferDecode(IRIS_TRANSFER_SRGB, 0.5, &linear));
    assert(matrix_near(linear, 0.21404114, 1e-8));
    assert(IrisTransferDecode(IRIS_TRANSFER_SRGB, -0.5, &linear));
    assert(matrix_near(linear, -0.5 / 12.92, 1e-12));
    assert(IrisTransferDecode(IRIS_TRANSFER_SRGB, 1.2, &linear));
    assert(matrix_near(linear, 1.51683744, 1e-8));
    assert(IrisTransferDecode(IRIS_TRANSFER_PQ, 0.0, &linear));
    assert(linear == 0.0);
    assert(IrisTransferDecode(IRIS_TRANSFER_PQ, 1.0, &linear));
    assert(matrix_near(linear, 10000.0, 1e-8));
    assert(IrisTransferDecode(IRIS_TRANSFER_PQ, 0.5, &linear));
    assert(matrix_near(linear, 92.24570899, 1e-7));
    assert(IrisTransferDecode(IRIS_TRANSFER_PQ, -1.0, &linear));
    assert(linear == 0.0);
    assert(IrisTransferDecode(IRIS_TRANSFER_PQ, 2.0, &linear));
    assert(matrix_near(linear, 10000.0, 1e-8));
    linear = 123.0;
    assert(!IrisTransferDecode((enum IrisTransferFunction) 99, 0.5, &linear));
    assert(linear == 123.0);
    assert(!IrisTransferDecode(IRIS_TRANSFER_SRGB, NAN, &linear));
    assert(linear == 123.0);
}


/** Pack RGBA8 components into the native 32-bit pixel word. */
static uint32_t rgba8_pixel(unsigned int red, unsigned int green,
                            unsigned int blue, unsigned int alpha)
{
    return (red & 0xff) | ((green & 0xff) << 8) |
        ((blue & 0xff) << 16) | ((alpha & 0xff) << 24);
}

/** Exercise the complete packed-RGB CPU reference conversion. */
static void test_packed_pixel_reference_decode(void)
{
    IrisColorDescriptionRec description = valid_srgb();
    IrisPackedPixelFormatRec format = {
        .bits_per_pixel = 32,
        .red_offset = 0,
        .red_width = 8,
        .green_offset = 8,
        .green_width = 8,
        .blue_offset = 16,
        .blue_width = 8,
        .alpha_offset = 24,
        .alpha_width = 8,
    };
    IrisRenderingPolicyRec policy = { .relative_white_nits = 203.0 };
    IrisWorkingPixelRec working = { 42.0, 42.0, 42.0, 42.0 };
    double alpha = 128.0 / 255.0;

    assert(IrisColorDecodePackedPixelReference(
        rgba8_pixel(255, 255, 255, 128), &format, &description,
        IRIS_ALPHA_STRAIGHT, &policy, &working));
    assert(matrix_near(working.red, alpha, 1e-6));
    assert(matrix_near(working.green, alpha, 1e-6));
    assert(matrix_near(working.blue, alpha, 1e-6));
    assert(matrix_near(working.alpha, alpha, 1e-12));

    assert(IrisColorDecodePackedPixelReference(
        rgba8_pixel(128, 128, 128, 128), &format, &description,
        IRIS_ALPHA_PREMULTIPLIED_ENCODED, &policy, &working));
    assert(matrix_near(working.red, alpha, 1e-6));
    assert(matrix_near(working.alpha, alpha, 1e-12));

    assert(IrisColorDecodePackedPixelReference(
        rgba8_pixel(188, 188, 188, 128), &format, &description,
        IRIS_ALPHA_PREMULTIPLIED_LINEAR, &policy, &working));
    assert(matrix_near(working.red, 0.50288646, 2e-6));
    assert(matrix_near(working.alpha, alpha, 1e-12));

    assert(IrisColorDecodePackedPixelReference(
        rgba8_pixel(255, 255, 255, 0), &format, &description,
        IRIS_ALPHA_STRAIGHT, &policy, &working));
    assert(working.red == 0.0 && working.green == 0.0 &&
           working.blue == 0.0 && working.alpha == 0.0);

    description.component_range = IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING;
    assert(IrisColorDecodePackedPixelReference(
        rgba8_pixel(235, 235, 235, 128), &format, &description,
        IRIS_ALPHA_STRAIGHT, &policy, &working));
    assert(matrix_near(working.red, alpha, 1e-6));
    assert(matrix_near(working.alpha, alpha, 1e-12));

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
    description = valid_srgb();
    description.component_range = IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING;
    assert(IrisColorDecodePackedPixelReference(
        ((uint32_t) 940 << 20) | ((uint32_t) 940 << 10) | 940 |
        ((uint32_t) 3 << 30), &format, &description, IRIS_ALPHA_STRAIGHT,
        &policy, &working));
    assert(matrix_near(working.red, 1.0, 1e-6));
    assert(working.alpha == 1.0);

    description.transfer = IRIS_TRANSFER_LINEAR;
    assert(IrisColorDecodePackedPixelReference(
        ((uint32_t) 1023 << 20) | ((uint32_t) 1023 << 10) | 1023 |
        ((uint32_t) 3 << 30), &format, &description, IRIS_ALPHA_STRAIGHT,
        &policy, &working));
    assert(matrix_near(working.red, 959.0 / 876.0, 1e-6));

    description.transfer = IRIS_TRANSFER_SRGB;
    assert(IrisColorDecodePackedPixelReference(
        (UINT32_C(1) << 30), &format, &description, IRIS_ALPHA_STRAIGHT,
        &policy, &working));
    assert(working.red < 0.0);
    assert(matrix_near(working.alpha, 1.0 / 3.0, 1e-12));
    assert(IrisColorDecodePackedPixelReference(
        ((uint32_t) 1023 << 20) | ((uint32_t) 1023 << 10) | 1023 |
        (UINT32_C(1) << 30), &format, &description, IRIS_ALPHA_STRAIGHT,
        &policy, &working));
    assert(working.red > (80.0 / 203.0 / 3.0));
    assert(matrix_near(working.alpha, 1.0 / 3.0, 1e-12));

    description.transfer = IRIS_TRANSFER_PQ;
    assert(IrisColorDecodePackedPixelReference(
        (UINT32_C(1) << 30), &format, &description, IRIS_ALPHA_STRAIGHT,
        &policy, &working));
    assert(working.red == 0.0);
    assert(matrix_near(working.alpha, 1.0 / 3.0, 1e-12));
    assert(IrisColorDecodePackedPixelReference(
        ((uint32_t) 1023 << 20) | ((uint32_t) 1023 << 10) | 1023 |
        (UINT32_C(1) << 30), &format, &description, IRIS_ALPHA_STRAIGHT,
        &policy, &working));
    assert(matrix_near(working.red, 10000.0 / 203.0 / 3.0, 1e-6));
    assert(matrix_near(working.alpha, 1.0 / 3.0, 1e-12));

    format = (IrisPackedPixelFormatRec) {
        .bits_per_pixel = 32,
        .red_offset = 0,
        .red_width = 8,
        .green_offset = 8,
        .green_width = 8,
        .blue_offset = 16,
        .blue_width = 8,
        .alpha_offset = 24,
        .alpha_width = 8,
    };
    description = valid_srgb();
    policy.relative_white_nits = 80.0;
    assert(IrisColorDecodePackedPixelReference(
        rgba8_pixel(255, 255, 255, 255), &format, &description,
        IRIS_ALPHA_STRAIGHT, &policy, &working));
    assert(matrix_near(working.red, 80.0 / 203.0, 1e-6));

    description.transfer = IRIS_TRANSFER_PQ;
    assert(IrisColorDecodePackedPixelReference(
        rgba8_pixel(255, 255, 255, 255), &format, &description,
        IRIS_ALPHA_STRAIGHT, NULL, &working));
    assert(matrix_near(working.red, 10000.0 / 203.0, 1e-6));

    format = (IrisPackedPixelFormatRec) {
        .bits_per_pixel = 24,
        .red_offset = 16,
        .red_width = 8,
        .green_offset = 8,
        .green_width = 8,
        .blue_offset = 0,
        .blue_width = 8,
    };
    description = valid_srgb();
    assert(IrisColorDecodePackedPixelReference(
        0x00ffffff, &format, &description, IRIS_ALPHA_NONE, &policy,
        &working));
    assert(working.alpha == 1.0);
    assert(matrix_near(working.red, 80.0 / 203.0, 1e-6));

    working = (IrisWorkingPixelRec) { 42.0, 43.0, 44.0, 45.0 };
    description.component_range = (enum IrisComponentCodeRange) 99;
    assert(!IrisColorDecodePackedPixelReference(
        0x00ffffff, &format, &description, IRIS_ALPHA_NONE, &policy,
        &working));
    assert(working.red == 42.0 && working.green == 43.0 &&
           working.blue == 44.0 && working.alpha == 45.0);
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
    test_rgb_color_transform();
    test_component_code_normalization();
    test_transfer_decode();
    test_packed_pixel_reference_decode();
    return 0;
}
