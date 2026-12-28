/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#include <stdbool.h>
#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <epoxy/egl.h>
#include <epoxy/gl.h>

#include "../Xext/iris/iris_color.h"
#include "../glamor/glamor_hdr_shader.h"

static const IrisChromaticityRec working_red = { 0.708, 0.292 };
static const IrisChromaticityRec working_green = { 0.170, 0.797 };
static const IrisChromaticityRec working_blue = { 0.131, 0.046 };
static const IrisChromaticityRec working_white = { 0.3127, 0.3290 };

typedef struct {
    const char *name;
    uint8_t rgba[4];
    enum IrisTransferFunction transfer;
    enum IrisComponentCodeRange range;
    enum IrisAlphaMode alpha_mode;
    double relative_white_nits;
} ShaderTestCaseRec;

/** Compile one shader and report its compiler log on failure. */
static GLuint compile_shader(GLenum type, const char *source)
{
    GLuint shader = glCreateShader(type);
    GLint status;
    GLint log_length;

    if (!shader) {
        return 0;
    }
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
    if (status) {
        return shader;
    }

    glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &log_length);
    if (log_length > 1) {
        char log[2048];
        glGetShaderInfoLog(shader, sizeof(log), NULL, log);
        fprintf(stderr, "HDR shader compile failed: %s\n", log);
    }
    glDeleteShader(shader);
    return 0;
}

/** Compare a GPU float result with the CPU reference using an absolute bound. */
static bool near_float(float actual, double expected, double tolerance)
{
    return actual >= expected - tolerance && actual <= expected + tolerance;
}

/** Render one 8-bit packed source pixel and compare it with the CPU oracle. */
static bool run_pixel_case(GLuint program, GLuint vao, GLuint vbo,
                           GLuint source_texture, GLuint framebuffer,
                           const ShaderTestCaseRec *test)
{
    IrisColorDescriptionRec description = {
        .model = IRIS_COLOR_MODEL_RGB,
        .intent = IRIS_COLORIMETRIC_RELATIVE_RGB,
        .transfer = test->transfer,
        .component_range = test->range,
        .red = { 0.64, 0.33 },
        .green = { 0.30, 0.60 },
        .blue = { 0.15, 0.06 },
        .white = { 0.3127, 0.3290 },
    };
    IrisPackedPixelFormatRec format = {
        .bits_per_pixel = 32,
        .red_offset = 0, .red_width = 8,
        .green_offset = 8, .green_width = 8,
        .blue_offset = 16, .blue_width = 8,
        .alpha_offset = test->alpha_mode == IRIS_ALPHA_NONE ? 0 : 24,
        .alpha_width = test->alpha_mode == IRIS_ALPHA_NONE ? 0 : 8,
    };
    IrisRenderingPolicyRec policy = {
        .relative_white_nits = test->relative_white_nits > 0.0 ?
            test->relative_white_nits : 203.0,
    };
    IrisWorkingPixelRec expected;
    IrisColorMatrix3x3Rec transform;
    GLfloat matrix[9];
    GLfloat actual[4];
    uint32_t pixel = test->rgba[0] | ((uint32_t) test->rgba[1] << 8) |
        ((uint32_t) test->rgba[2] << 16) | ((uint32_t) test->rgba[3] << 24);
    GLint source_uniform = glGetUniformLocation(program, "source_texture");
    GLint matrix_uniform = glGetUniformLocation(program, "source_to_working");
    GLint scale_uniform = glGetUniformLocation(program, "relative_scale");
    GLint transfer_uniform = glGetUniformLocation(program, "transfer_function");
    GLint range_uniform = glGetUniformLocation(program, "component_range");
    GLint bits_uniform = glGetUniformLocation(program, "component_bits");
    GLint alpha_uniform = glGetUniformLocation(program, "alpha_mode");
    double scale = test->transfer == IRIS_TRANSFER_PQ ?
        1.0 / 203.0 : policy.relative_white_nits / 203.0;
    double rgb_tolerance = 0.004;

    if (!IrisColorDecodePackedPixelReference(pixel, &format, &description,
                                              test->alpha_mode, &policy,
                                              &expected) ||
        !IrisColorTransformBuildRgbToRgb(
            &description, &working_red, &working_green, &working_blue,
            &working_white, &transform)) {
        fprintf(stderr, "%s: CPU reference rejected test input\n", test->name);
        return false;
    }

    for (unsigned int row = 0; row < 3; row++) {
        for (unsigned int column = 0; column < 3; column++) {
            matrix[column * 3 + row] = (GLfloat) transform.m[row][column];
        }
    }

    glBindTexture(GL_TEXTURE_2D, source_texture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA,
                    GL_UNSIGNED_BYTE, test->rgba);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glViewport(0, 0, 1, 1);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DITHER);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glUseProgram(program);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, source_texture);
    glUniform1i(source_uniform, 0);
    glUniformMatrix3fv(matrix_uniform, 1, GL_FALSE, matrix);
    glUniform1f(scale_uniform, (GLfloat) scale);
    glUniform1i(transfer_uniform, test->transfer);
    glUniform1i(range_uniform, test->range);
    glUniform1i(bits_uniform, 8);
    glUniform1i(alpha_uniform, test->alpha_mode);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glFinish();
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
    if (glGetError() != GL_NO_ERROR) {
        fprintf(stderr, "%s: GL error while rendering HDR test pixel\n",
                test->name);
        return false;
    }

    rgb_tolerance = fmax(rgb_tolerance,
                         fmax(fabs(expected.red),
                              fmax(fabs(expected.green), fabs(expected.blue))) /
                         2048.0);
    if (!near_float(actual[0], expected.red, rgb_tolerance) ||
        !near_float(actual[1], expected.green, rgb_tolerance) ||
        !near_float(actual[2], expected.blue, rgb_tolerance) ||
        !near_float(actual[3], expected.alpha, 0.001)) {
        fprintf(stderr,
                "%s: GPU=(%.6f %.6f %.6f %.6f), CPU=(%.6f %.6f %.6f %.6f)\n",
                test->name, actual[0], actual[1], actual[2], actual[3],
                expected.red, expected.green, expected.blue, expected.alpha);
        return false;
    }

    return true;
}

/** Exercise 10-bit RGB Studio-Swing normalization against the CPU oracle. */
static bool run_10bit_studio_case(GLuint program, GLuint vao, GLuint vbo,
                                  GLuint framebuffer, uint32_t code,
                                  enum IrisTransferFunction transfer)
{
    IrisColorDescriptionRec description = {
        .model = IRIS_COLOR_MODEL_RGB,
        .intent = IRIS_COLORIMETRIC_RELATIVE_RGB,
        .transfer = transfer,
        .component_range = IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING,
        .red = { 0.64, 0.33 },
        .green = { 0.30, 0.60 },
        .blue = { 0.15, 0.06 },
        .white = { 0.3127, 0.3290 },
    };
    IrisPackedPixelFormatRec format = {
        .bits_per_pixel = 32,
        .red_offset = 0, .red_width = 10,
        .green_offset = 10, .green_width = 10,
        .blue_offset = 20, .blue_width = 10,
        .alpha_offset = 30, .alpha_width = 2,
    };
    IrisRenderingPolicyRec policy = { .relative_white_nits = 203.0 };
    IrisWorkingPixelRec expected;
    IrisColorMatrix3x3Rec transform;
    GLfloat matrix[9];
    GLfloat source_pixel[4] = {
        code / 1023.0f, code / 1023.0f, code / 1023.0f, 1.0f
    };
    GLfloat actual[4];
    double scale = transfer == IRIS_TRANSFER_PQ ? 1.0 / 203.0 :
        policy.relative_white_nits / 203.0;
    double rgb_tolerance = 0.004;
    uint32_t pixel = code | (code << 10) | (code << 20) | (3u << 30);
    GLuint source_texture = 0;
    bool success = false;

    if (!IrisColorDecodePackedPixelReference(
            pixel, &format, &description, IRIS_ALPHA_STRAIGHT, &policy,
            &expected) ||
        !IrisColorTransformBuildRgbToRgb(
            &description, &working_red, &working_green, &working_blue,
            &working_white, &transform)) {
        return false;
    }

    for (unsigned int row = 0; row < 3; row++) {
        for (unsigned int column = 0; column < 3; column++) {
            matrix[column * 3 + row] = (GLfloat) transform.m[row][column];
        }
    }

    glGenTextures(1, &source_texture);
    glBindTexture(GL_TEXTURE_2D, source_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0,
                 GL_RGBA, GL_FLOAT, source_pixel);
    if (glGetError() != GL_NO_ERROR) {
        goto out;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glViewport(0, 0, 1, 1);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DITHER);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glUseProgram(program);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, source_texture);
    glUniform1i(glGetUniformLocation(program, "source_texture"), 0);
    glUniformMatrix3fv(glGetUniformLocation(program, "source_to_working"),
                       1, GL_FALSE, matrix);
    glUniform1f(glGetUniformLocation(program, "relative_scale"),
                (GLfloat) scale);
    glUniform1i(glGetUniformLocation(program, "transfer_function"), transfer);
    glUniform1i(glGetUniformLocation(program, "component_range"),
                IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING);
    glUniform1i(glGetUniformLocation(program, "component_bits"), 10);
    glUniform1i(glGetUniformLocation(program, "alpha_mode"),
                IRIS_ALPHA_STRAIGHT);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glFinish();
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, actual);
    if (glGetError() != GL_NO_ERROR) {
        goto out;
    }

    rgb_tolerance = fmax(rgb_tolerance,
                         fmax(fabs(expected.red),
                              fmax(fabs(expected.green), fabs(expected.blue))) /
                         2048.0);
    success = near_float(actual[0], expected.red, rgb_tolerance) &&
        near_float(actual[1], expected.green, rgb_tolerance) &&
        near_float(actual[2], expected.blue, rgb_tolerance) &&
        near_float(actual[3], expected.alpha, 0.001);
    if (!success) {
        fprintf(stderr,
                "10-bit Studio Swing %u: GPU=(%.6f %.6f %.6f %.6f), "
                "CPU=(%.6f %.6f %.6f %.6f)\n",
                code, actual[0], actual[1], actual[2], actual[3],
                expected.red, expected.green, expected.blue, expected.alpha);
    }

out:
    if (source_texture) {
        glDeleteTextures(1, &source_texture);
    }
    return success;
}

/** Compile, link and execute the HDR parity cases in one EGL profile. */
static int run_profile(EGLenum api, EGLint renderable, bool gles)
{
    static const GLfloat vertices[] = {
        -1.0f, -1.0f, 0.0f, 0.0f,
         1.0f, -1.0f, 1.0f, 0.0f,
         1.0f,  1.0f, 1.0f, 1.0f,
        -1.0f, -1.0f, 0.0f, 0.0f,
         1.0f,  1.0f, 1.0f, 1.0f,
        -1.0f,  1.0f, 0.0f, 1.0f,
    };
    static const ShaderTestCaseRec cases[] = {
        {
            .name = "sRGB straight alpha",
            .rgba = { 188, 100, 50, 128 },
            .transfer = IRIS_TRANSFER_SRGB,
            .range = IRIS_COMPONENT_RANGE_FULL,
            .alpha_mode = IRIS_ALPHA_STRAIGHT,
            .relative_white_nits = 203.0,
        },
        {
            .name = "sRGB encoded-premultiplied alpha",
            .rgba = { 94, 50, 25, 128 },
            .transfer = IRIS_TRANSFER_SRGB,
            .range = IRIS_COMPONENT_RANGE_FULL,
            .alpha_mode = IRIS_ALPHA_PREMULTIPLIED_ENCODED,
            .relative_white_nits = 203.0,
        },
        {
            .name = "sRGB linear-premultiplied alpha",
            .rgba = { 137, 71, 34, 128 },
            .transfer = IRIS_TRANSFER_SRGB,
            .range = IRIS_COMPONENT_RANGE_FULL,
            .alpha_mode = IRIS_ALPHA_PREMULTIPLIED_LINEAR,
            .relative_white_nits = 203.0,
        },
        {
            .name = "8-bit RGB Studio Swing",
            .rgba = { 128, 100, 235, 255 },
            .transfer = IRIS_TRANSFER_LINEAR,
            .range = IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING,
            .alpha_mode = IRIS_ALPHA_STRAIGHT,
            .relative_white_nits = 203.0,
        },
        {
            .name = "8-bit sRGB Studio Swing",
            .rgba = { 128, 128, 128, 255 },
            .transfer = IRIS_TRANSFER_SRGB,
            .range = IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING,
            .alpha_mode = IRIS_ALPHA_STRAIGHT,
            .relative_white_nits = 203.0,
        },
        {
            .name = "8-bit sRGB Studio Swing with straight alpha",
            .rgba = { 128, 128, 128, 128 },
            .transfer = IRIS_TRANSFER_SRGB,
            .range = IRIS_COMPONENT_RANGE_RGB_STUDIO_SWING,
            .alpha_mode = IRIS_ALPHA_STRAIGHT,
            .relative_white_nits = 203.0,
        },
        {
            .name = "absolute PQ",
            .rgba = { 128, 128, 128, 255 },
            .transfer = IRIS_TRANSFER_PQ,
            .range = IRIS_COMPONENT_RANGE_FULL,
            .alpha_mode = IRIS_ALPHA_NONE,
            .relative_white_nits = 203.0,
        },
        {
            .name = "PQ superwhite",
            .rgba = { 255, 255, 255, 255 },
            .transfer = IRIS_TRANSFER_PQ,
            .range = IRIS_COMPONENT_RANGE_FULL,
            .alpha_mode = IRIS_ALPHA_NONE,
            .relative_white_nits = 203.0,
        },
        {
            .name = "zero alpha",
            .rgba = { 188, 100, 50, 0 },
            .transfer = IRIS_TRANSFER_SRGB,
            .range = IRIS_COMPONENT_RANGE_FULL,
            .alpha_mode = IRIS_ALPHA_STRAIGHT,
            .relative_white_nits = 203.0,
        },
        {
            .name = "relative white policy at 100 cd/m2",
            .rgba = { 255, 255, 255, 255 },
            .transfer = IRIS_TRANSFER_SRGB,
            .range = IRIS_COMPONENT_RANGE_FULL,
            .alpha_mode = IRIS_ALPHA_STRAIGHT,
            .relative_white_nits = 100.0,
        },
        {
            .name = "alpha ignored",
            .rgba = { 188, 100, 50, 0 },
            .transfer = IRIS_TRANSFER_SRGB,
            .range = IRIS_COMPONENT_RANGE_FULL,
            .alpha_mode = IRIS_ALPHA_NONE,
            .relative_white_nits = 203.0,
        },
    };
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLConfig config;
    EGLint count;
    EGLint config_attrs[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, renderable,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
        EGL_NONE
    };
    EGLint surface_attrs[] = { EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE };
    EGLint context_attrs_gl[] = {
        EGL_CONTEXT_MAJOR_VERSION, 3,
        EGL_CONTEXT_MINOR_VERSION, 0,
        EGL_NONE
    };
    EGLint context_attrs_es[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;
    GLuint vertex_shader = 0;
    GLuint fragment_shader = 0;
    GLuint program = 0;
    GLuint vao = 0;
    GLuint vbo = 0;
    GLuint source_texture = 0;
    GLuint target_texture = 0;
    GLuint framebuffer = 0;
    GLint linked;
    int result = 77;

    if (display == EGL_NO_DISPLAY || !eglInitialize(display, NULL, NULL)) {
        return 77;
    }
    if (!eglBindAPI(api) ||
        !eglChooseConfig(display, config_attrs, &config, 1, &count) ||
        count == 0) {
        goto out;
    }

    surface = eglCreatePbufferSurface(display, config, surface_attrs);
    if (surface == EGL_NO_SURFACE) {
        goto out;
    }
    context = eglCreateContext(display, config, EGL_NO_CONTEXT,
                               gles ? context_attrs_es : context_attrs_gl);
    if (context == EGL_NO_CONTEXT ||
        !eglMakeCurrent(display, surface, surface, context)) {
        goto out;
    }

    vertex_shader = compile_shader(GL_VERTEX_SHADER,
        gles ? glamor_hdr_vertex_shader_es : glamor_hdr_vertex_shader_gl);
    fragment_shader = compile_shader(GL_FRAGMENT_SHADER,
        gles ? glamor_hdr_fragment_shader_es : glamor_hdr_fragment_shader_gl);
    if (!vertex_shader || !fragment_shader) {
        result = 1;
        goto out;
    }

    program = glCreateProgram();
    glAttachShader(program, vertex_shader);
    glAttachShader(program, fragment_shader);
    glBindAttribLocation(program, 0, "position");
    glBindAttribLocation(program, 1, "texcoord");
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[2048];
        glGetProgramInfoLog(program, sizeof(log), NULL, log);
        fprintf(stderr, "HDR shader link failed: %s\n", log);
        result = 1;
        goto out;
    }

    glGenTextures(1, &source_texture);
    glBindTexture(GL_TEXTURE_2D, source_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, NULL);

    glGenTextures(1, &target_texture);
    glBindTexture(GL_TEXTURE_2D, target_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0,
                 GL_RGBA, GL_HALF_FLOAT, NULL);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, target_texture, 0);
    if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) !=
        GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "%s: FP16 render target unavailable; pixel checks skipped\n",
                gles ? "GLES 3" : "GL 3");
        result = 77;
        goto out;
    }

    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE,
                          4 * sizeof(GLfloat), (const void *) 0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE,
                          4 * sizeof(GLfloat),
                          (const void *) (2 * sizeof(GLfloat)));

    result = 0;
    for (unsigned int i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        if (!run_pixel_case(program, vao, vbo, source_texture, framebuffer,
                            &cases[i])) {
            result = 1;
            break;
        }
    }
    if (result == 0 &&
        (!run_10bit_studio_case(program, vao, vbo, framebuffer, 64,
                                IRIS_TRANSFER_LINEAR) ||
         !run_10bit_studio_case(program, vao, vbo, framebuffer, 502,
                                IRIS_TRANSFER_LINEAR) ||
         !run_10bit_studio_case(program, vao, vbo, framebuffer, 940,
                                IRIS_TRANSFER_LINEAR) ||
         !run_10bit_studio_case(program, vao, vbo, framebuffer, 1023,
                                IRIS_TRANSFER_LINEAR) ||
         !run_10bit_studio_case(program, vao, vbo, framebuffer, 64,
                                IRIS_TRANSFER_PQ) ||
         !run_10bit_studio_case(program, vao, vbo, framebuffer, 502,
                                IRIS_TRANSFER_PQ) ||
         !run_10bit_studio_case(program, vao, vbo, framebuffer, 0,
                                IRIS_TRANSFER_PQ) ||
         !run_10bit_studio_case(program, vao, vbo, framebuffer, 1023,
                                IRIS_TRANSFER_PQ))) {
        result = 1;
    }

out:
    if (framebuffer) {
        glDeleteFramebuffers(1, &framebuffer);
    }
    if (target_texture) {
        glDeleteTextures(1, &target_texture);
    }
    if (source_texture) {
        glDeleteTextures(1, &source_texture);
    }
    if (vbo) {
        glDeleteBuffers(1, &vbo);
    }
    if (vao) {
        glDeleteVertexArrays(1, &vao);
    }
    if (program) {
        glDeleteProgram(program);
    }
    if (vertex_shader) {
        glDeleteShader(vertex_shader);
    }
    if (fragment_shader) {
        glDeleteShader(fragment_shader);
    }
    if (display != EGL_NO_DISPLAY) {
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (context != EGL_NO_CONTEXT) {
            eglDestroyContext(display, context);
        }
        if (surface != EGL_NO_SURFACE) {
            eglDestroySurface(display, surface);
        }
        eglTerminate(display);
    }
    return result;
}

int main(void)
{
    int gl_result = run_profile(EGL_OPENGL_API, EGL_OPENGL_BIT, false);
    int es_result = run_profile(EGL_OPENGL_ES_API, EGL_OPENGL_ES3_BIT_KHR, true);

    printf("1..2\n");
    if (gl_result == 77) {
        printf("ok 1 - OpenGL HDR shader profile # SKIP no usable EGL profile or RGBA16F render target\n");
    } else if (gl_result == 0) {
        printf("ok 1 - OpenGL HDR shader profile\n");
    } else {
        printf("not ok 1 - OpenGL HDR shader profile\n");
    }

    if (es_result == 77) {
        printf("ok 2 - OpenGL ES HDR shader profile # SKIP no usable EGL profile\n");
    } else if (es_result == 0) {
        printf("ok 2 - OpenGL ES HDR shader profile\n");
    } else {
        printf("not ok 2 - OpenGL ES HDR shader profile\n");
    }

    if (gl_result == 1 || es_result == 1) {
        return 1;
    }
    if (gl_result == 77 && es_result == 77) {
        return 77;
    }
    return 0;
}
