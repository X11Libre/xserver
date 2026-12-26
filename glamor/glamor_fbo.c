/*
 * Copyright © 2009 Intel Corporation
 * Copyright © 1998 Keith Packard
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice (including the next
 * paragraph) shall be included in all copies or substantial portions of the
 * Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
 * IN THE SOFTWARE.
 *
 * Authors:
 *    Zhigang Gong <zhigang.gong@gmail.com>
 *
 */
#include <dix-config.h>

#include <math.h>
#include <stdlib.h>
#include <unistd.h>

#include "glamor/glamor_priv.h"
#include "glamor/glamor_egl_priv.h"
#include "glamor/glamor_hdr.h"
#include "glamor/glamor_hdr_shader.h"
#include "os/bug_priv.h"

struct _GlamorHDRBufferRec {
    glamor_screen_private *glamor_priv;
    GLuint texture;
    GLuint framebuffer;
    int width;
    int height;
};


/** Compile one HDR shader, logging the driver diagnostic on failure. */
static GLuint glamor_hdr_compile_shader(GLenum type, const char *source)
{
    GLuint shader;
    GLint compiled;
    GLint log_length;

    shader = glCreateShader(type);
    if (!shader) {
        return 0;
    }

    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled) {
        return shader;
    }

    glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &log_length);
    if (log_length > 1) {
        char *log = calloc(1, log_length);

        if (log) {
            glGetShaderInfoLog(shader, log_length, NULL, log);
            ErrorF("glamor HDR shader compilation failed: %s\n", log);
            free(log);
        }
    }

    glDeleteShader(shader);
    return 0;
}

/** Build the HDR shader program and its private full-screen triangle state. */
static bool glamor_hdr_program_create(glamor_screen_private *glamor_priv)
{
    static const GLfloat vertices[] = {
        -1.0f, -1.0f, 0.0f, 0.0f,
         1.0f, -1.0f, 1.0f, 0.0f,
         1.0f,  1.0f, 1.0f, 1.0f,
        -1.0f, -1.0f, 0.0f, 0.0f,
         1.0f,  1.0f, 1.0f, 1.0f,
        -1.0f,  1.0f, 0.0f, 1.0f,
    };
    const char *vertex_source;
    const char *fragment_source;
    GLuint vertex_shader = 0;
    GLuint fragment_shader = 0;
    GLint linked;
    GLint old_vao;
    GLint old_array_buffer;
    GLuint program = 0;
    GLuint vao = 0;
    GLuint vbo = 0;
    GLint source_texture_uniform;
    GLint source_to_working_uniform;
    GLint relative_scale_uniform;
    GLint transfer_function_uniform;
    GLint component_range_uniform;
    GLint component_bits_uniform;
    GLint alpha_mode_uniform;
    bool success = false;

    if (glamor_priv->hdr_program) {
        return true;
    }

    glamor_make_current(glamor_priv);
    if (epoxy_gl_version() < 30) {
        return false;
    }

    vertex_source = glamor_priv->is_gles ?
        glamor_hdr_vertex_shader_es : glamor_hdr_vertex_shader_gl;
    fragment_source = glamor_priv->is_gles ?
        glamor_hdr_fragment_shader_es : glamor_hdr_fragment_shader_gl;
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &old_vao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &old_array_buffer);

    vertex_shader = glamor_hdr_compile_shader(GL_VERTEX_SHADER, vertex_source);
    if (!vertex_shader) {
        goto out;
    }

    fragment_shader = glamor_hdr_compile_shader(GL_FRAGMENT_SHADER,
                                                 fragment_source);
    if (!fragment_shader) {
        goto out;
    }

    program = glCreateProgram();
    if (!program) {
        goto out;
    }

    glAttachShader(program, vertex_shader);
    glAttachShader(program, fragment_shader);
    glBindAttribLocation(program, 0, "position");
    glBindAttribLocation(program, 1, "texcoord");
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        GLint log_length;

        glGetProgramiv(program, GL_INFO_LOG_LENGTH, &log_length);
        if (log_length > 1) {
            char *log = calloc(1, log_length);

            if (log) {
                glGetProgramInfoLog(program, log_length, NULL, log);
                ErrorF("glamor HDR shader link failed: %s\n", log);
                free(log);
            }
        }
        goto out;
    }

    source_texture_uniform =
        glGetUniformLocation(program, "source_texture");
    source_to_working_uniform =
        glGetUniformLocation(program, "source_to_working");
    relative_scale_uniform =
        glGetUniformLocation(program, "relative_scale");
    transfer_function_uniform =
        glGetUniformLocation(program, "transfer_function");
    component_range_uniform =
        glGetUniformLocation(program, "component_range");
    component_bits_uniform =
        glGetUniformLocation(program, "component_bits");
    alpha_mode_uniform =
        glGetUniformLocation(program, "alpha_mode");
    if (source_texture_uniform < 0 ||
        source_to_working_uniform < 0 ||
        relative_scale_uniform < 0 ||
        transfer_function_uniform < 0 ||
        component_range_uniform < 0 ||
        component_bits_uniform < 0 ||
        alpha_mode_uniform < 0) {
        goto out;
    }

    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    if (!vao || !vbo) {
        goto out;
    }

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
    if (glGetError() != GL_NO_ERROR) {
        goto out;
    }
    success = true;

out:
    glBindVertexArray(old_vao);
    glBindBuffer(GL_ARRAY_BUFFER, old_array_buffer);
    if (vertex_shader) {
        glDeleteShader(vertex_shader);
    }
    if (fragment_shader) {
        glDeleteShader(fragment_shader);
    }
    if (!success) {
        if (vbo) {
            glDeleteBuffers(1, &vbo);
        }
        if (vao) {
            glDeleteVertexArrays(1, &vao);
        }
        if (program) {
            glDeleteProgram(program);
        }
        return false;
    }

    glamor_priv->hdr_program = program;
    glamor_priv->hdr_vao = vao;
    glamor_priv->hdr_vbo = vbo;
    glamor_priv->hdr_source_texture_uniform = source_texture_uniform;
    glamor_priv->hdr_source_to_working_uniform = source_to_working_uniform;
    glamor_priv->hdr_relative_scale_uniform = relative_scale_uniform;
    glamor_priv->hdr_transfer_function_uniform = transfer_function_uniform;
    glamor_priv->hdr_component_range_uniform = component_range_uniform;
    glamor_priv->hdr_component_bits_uniform = component_bits_uniform;
    glamor_priv->hdr_alpha_mode_uniform = alpha_mode_uniform;
    return true;
}

GlamorHDRBufferPtr glamor_hdr_buffer_create(ScreenPtr screen, int width, int height)
{
    glamor_screen_private *glamor_priv;
    GlamorHDRBufferPtr buffer;
    GLint old_draw_framebuffer;
    GLint old_read_framebuffer;
    GLint old_texture;
    GLenum status;
    GLenum error;
    bool old_suppress_gl_out_of_memory_logging;

    if (!screen || width <= 0 || height <= 0) {
        return NULL;
    }

    glamor_priv = glamor_get_screen_private(screen);
    if (!glamor_priv || width > glamor_priv->max_fbo_size ||
        height > glamor_priv->max_fbo_size) {
        return NULL;
    }

    glamor_make_current(glamor_priv);
    if (epoxy_gl_version() < 30 ||
        (glamor_priv->is_gles && epoxy_gl_version() < 32 &&
         !epoxy_has_gl_extension("GL_EXT_color_buffer_float"))) {
        return NULL;
    }
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &old_draw_framebuffer);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &old_read_framebuffer);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &old_texture);

    buffer = calloc(1, sizeof(*buffer));
    if (!buffer) {
        return NULL;
    }

    buffer->glamor_priv = glamor_priv;
    buffer->width = width;
    buffer->height = height;

    glGenTextures(1, &buffer->texture);
    if (!buffer->texture) {
        goto failure;
    }

    glBindTexture(GL_TEXTURE_2D, buffer->texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    old_suppress_gl_out_of_memory_logging =
        glamor_priv->suppress_gl_out_of_memory_logging;
    glamor_priv->suppress_gl_out_of_memory_logging = true;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0,
                 GL_RGBA, GL_HALF_FLOAT, NULL);
    glamor_priv->suppress_gl_out_of_memory_logging =
        old_suppress_gl_out_of_memory_logging;
    error = glGetError();
    if (error != GL_NO_ERROR) {
        goto failure;
    }

    glGenFramebuffers(1, &buffer->framebuffer);
    if (!buffer->framebuffer) {
        goto failure;
    }

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, buffer->framebuffer);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, buffer->texture, 0);
    status = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE ||
        !glamor_hdr_program_create(glamor_priv)) {
        goto failure;
    }

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, old_draw_framebuffer);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, old_read_framebuffer);
    glBindTexture(GL_TEXTURE_2D, old_texture);
    glamor_priv->hdr_buffer_count++;
    return buffer;

failure:
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, old_draw_framebuffer);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, old_read_framebuffer);
    glBindTexture(GL_TEXTURE_2D, old_texture);
    if (buffer->framebuffer) {
        glDeleteFramebuffers(1, &buffer->framebuffer);
    }
    if (buffer->texture) {
        glDeleteTextures(1, &buffer->texture);
    }
    free(buffer);
    return NULL;
}

void glamor_hdr_buffer_destroy(void *data)
{
    GlamorHDRBufferPtr buffer = data;
    glamor_screen_private *glamor_priv;
    GLint old_draw_framebuffer;
    GLint old_read_framebuffer;
    GLint old_texture;

    if (!buffer) {
        return;
    }

    glamor_priv = buffer->glamor_priv;
    glamor_make_current(glamor_priv);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &old_draw_framebuffer);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &old_read_framebuffer);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &old_texture);
    if (old_draw_framebuffer == (GLint) buffer->framebuffer) {
        old_draw_framebuffer = 0;
    }
    if (old_read_framebuffer == (GLint) buffer->framebuffer) {
        old_read_framebuffer = 0;
    }
    if (old_texture == (GLint) buffer->texture) {
        old_texture = 0;
    }
    glDeleteFramebuffers(1, &buffer->framebuffer);
    glDeleteTextures(1, &buffer->texture);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, old_draw_framebuffer);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, old_read_framebuffer);
    glBindTexture(GL_TEXTURE_2D, old_texture);
    if (glamor_priv->hdr_buffer_count) {
        glamor_priv->hdr_buffer_count--;
    } else {
        ErrorF("glamor: inconsistent HDR buffer count during destroy\n");
    }
    free(buffer);
}

unsigned int glamor_hdr_buffer_texture(GlamorHDRBufferPtr buffer)
{
    return buffer ? buffer->texture : 0;
}

unsigned int glamor_hdr_buffer_framebuffer(GlamorHDRBufferPtr buffer)
{
    return buffer ? buffer->framebuffer : 0;
}

int glamor_hdr_buffer_width(GlamorHDRBufferPtr buffer)
{
    return buffer ? buffer->width : 0;
}

int glamor_hdr_buffer_height(GlamorHDRBufferPtr buffer)
{
    return buffer ? buffer->height : 0;
}

bool glamor_hdr_buffer_export(ScreenPtr screen, GlamorHDRBufferPtr buffer,
                              GlamorHDRBufferExportRec *export)
{
    GlamorEGLBufferExportRec egl_export = { .fd = -1 };
    int producer_fence_fd;

    if (!screen || !buffer || !export ||
        buffer->glamor_priv != glamor_get_screen_private(screen)) {
        return false;
    }

    export->dma_buf_fd = -1;
    export->producer_fence_fd = -1;
    if (!glamor_egl_export_texture(screen, buffer->texture, &egl_export)) {
        return false;
    }

    producer_fence_fd = glamor_egl_flush_fence_fd(screen);
    if (producer_fence_fd < 0) {
        close(egl_export.fd);
        return false;
    }

    export->fourcc = egl_export.fourcc;
    export->modifier = egl_export.modifier;
    export->stride = egl_export.stride;
    export->offset = egl_export.offset;
    export->dma_buf_fd = egl_export.fd;
    export->producer_fence_fd = producer_fence_fd;
    return true;
}

bool glamor_hdr_buffer_queue_release_fence(ScreenPtr screen, int fd)
{
    return glamor_egl_queue_fence_wait(screen, fd);
}


/** Release the per-screen HDR shader resources before the GL context closes. */
void glamor_hdr_fini(ScreenPtr screen)
{
    glamor_screen_private *glamor_priv;
    GLint old_program;
    GLint old_vao;
    GLint old_array_buffer;

    if (!screen) {
        return;
    }

    glamor_priv = glamor_get_screen_private(screen);
    if (!glamor_priv || !glamor_priv->hdr_program) {
        return;
    }

    if (glamor_priv->hdr_buffer_count) {
        ErrorF("glamor: refusing to destroy HDR shader with live buffers\n");
        return;
    }

    glamor_make_current(glamor_priv);
    glGetIntegerv(GL_CURRENT_PROGRAM, &old_program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &old_vao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &old_array_buffer);
    if (old_program == (GLint) glamor_priv->hdr_program) {
        old_program = 0;
    }
    if (old_vao == (GLint) glamor_priv->hdr_vao) {
        old_vao = 0;
    }
    if (old_array_buffer == (GLint) glamor_priv->hdr_vbo) {
        old_array_buffer = 0;
    }

    glDeleteBuffers(1, &glamor_priv->hdr_vbo);
    glDeleteVertexArrays(1, &glamor_priv->hdr_vao);
    glDeleteProgram(glamor_priv->hdr_program);
    glUseProgram(old_program);
    glBindVertexArray(old_vao);
    glBindBuffer(GL_ARRAY_BUFFER, old_array_buffer);

    glamor_priv->hdr_program = 0;
    glamor_priv->hdr_vao = 0;
    glamor_priv->hdr_vbo = 0;
}

/**
 * Verify that GLAMOR's normalized texture channels match a packed RGB layout.
 * Only native formats with a known GLAMOR upload mapping are accepted.
 */
bool glamor_hdr_pixmap_rgb_layout_supported(PixmapPtr source,
                                             unsigned int bits_per_pixel,
                                             const uint8_t offsets[4],
                                             const uint8_t widths[4])
{
    glamor_screen_private *glamor_priv;
    const struct glamor_format *format;
    uint8_t expected_offsets[4];
    uint8_t expected_widths[4];
    CARD32 expected_render_format;
    GLenum expected_internalformat;
    GLenum expected_format;
    GLenum expected_type;

    if (!source || !offsets || !widths ||
        source->drawable.bitsPerPixel != bits_per_pixel) {
        return false;
    }

    glamor_priv = glamor_get_screen_private(source->drawable.pScreen);
    format = glamor_format_for_pixmap(source);
    if (!glamor_priv || !format) {
        return false;
    }

    switch (source->drawable.depth) {
    case 16:
        expected_render_format = PIXMAN_r5g6b5;
        expected_internalformat = GL_RGB;
        expected_format = GL_RGB;
        expected_type = GL_UNSIGNED_SHORT_5_6_5;
        expected_offsets[0] = 11;
        expected_offsets[1] = 5;
        expected_offsets[2] = 0;
        expected_offsets[3] = 0;
        expected_widths[0] = 5;
        expected_widths[1] = 6;
        expected_widths[2] = 5;
        expected_widths[3] = 0;
        break;
    case 24:
        expected_render_format = PIXMAN_x8r8g8b8;
        expected_internalformat = glamor_priv->is_gles ? GL_BGRA : GL_RGBA;
        expected_format = GL_BGRA;
        expected_type = glamor_priv->is_gles ?
            GL_UNSIGNED_BYTE : GL_UNSIGNED_INT_8_8_8_8_REV;
        expected_offsets[0] = 16;
        expected_offsets[1] = 8;
        expected_offsets[2] = 0;
        expected_offsets[3] = 0;
        expected_widths[0] = 8;
        expected_widths[1] = 8;
        expected_widths[2] = 8;
        expected_widths[3] = 0;
        break;
    case 30:
        expected_render_format = glamor_priv->is_gles ?
            PIXMAN_x2b10g10r10 : PIXMAN_x2r10g10b10;
        expected_internalformat = GL_RGB10_A2;
        expected_format = glamor_priv->is_gles ? GL_RGBA : GL_BGRA;
        expected_type = GL_UNSIGNED_INT_2_10_10_10_REV;
        expected_offsets[0] = glamor_priv->is_gles ? 0 : 20;
        expected_offsets[1] = 10;
        expected_offsets[2] = glamor_priv->is_gles ? 20 : 0;
        expected_offsets[3] = 0;
        expected_widths[0] = 10;
        expected_widths[1] = 10;
        expected_widths[2] = 10;
        expected_widths[3] = 0;
        break;
    case 32:
        expected_render_format = PIXMAN_a8r8g8b8;
        expected_internalformat = glamor_priv->is_gles ? GL_BGRA : GL_RGBA;
        expected_format = GL_BGRA;
        expected_type = glamor_priv->is_gles ?
            GL_UNSIGNED_BYTE : GL_UNSIGNED_INT_8_8_8_8_REV;
        expected_offsets[0] = 16;
        expected_offsets[1] = 8;
        expected_offsets[2] = 0;
        expected_offsets[3] = 24;
        expected_widths[0] = 8;
        expected_widths[1] = 8;
        expected_widths[2] = 8;
        expected_widths[3] = 8;
        break;
    default:
        return false;
    }

    if (format->render_format != expected_render_format ||
        format->internalformat != expected_internalformat ||
        format->format != expected_format || format->type != expected_type) {
        return false;
    }

    for (unsigned int channel = 0; channel < 4; channel++) {
        if (offsets[channel] != expected_offsets[channel] ||
            widths[channel] != expected_widths[channel]) {
            return false;
        }
    }

    return true;
}

/**
 * Transform an RGB Pixmap into the buffer's linear BT.2020/D65 RGBA16F target.
 * The source texture exposes normalized R/G/B components. Studio-Swing is
 * supported for equal-width channels from 8 through 16 bits. The matrix is
 * column-major. PQ relative_scale is 1/203; relative-light sources use their
 * selected white level divided by 203. GPU commands are queued on the GLAMOR
 * context; the exported producer fence orders them for consumer access.
 */
bool glamor_hdr_buffer_transform_rgb(ScreenPtr screen,
                                GlamorHDRBufferPtr buffer,
                                PixmapPtr source,
                                const float source_to_working[9],
                                float relative_scale,
                                enum GlamorHDRTransferFunction transfer,
                                enum GlamorHDRComponentRange range,
                                unsigned int component_bits,
                                enum GlamorHDRAlphaMode alpha_mode)
{
    glamor_screen_private *glamor_priv;
    GLuint source_texture;
    GLint old_draw_framebuffer;
    GLint old_read_framebuffer;
    GLint old_program;
    GLint old_vao;
    GLint old_array_buffer;
    GLint old_active_texture;
    GLint old_texture0;
    GLint old_viewport[4];
    GLboolean old_blend;
    GLboolean old_logic_op = GL_FALSE;
    GLboolean old_scissor;
    GLboolean old_depth;
    GLboolean old_stencil;
    GLboolean old_cull;
    GLboolean old_dither;
    GLboolean old_rasterizer_discard;
    GLboolean old_sample_alpha_to_coverage;
    GLboolean old_sample_coverage;
    GLboolean old_color_mask[4];
    GLenum error;
    bool success = false;

    if (!screen || !buffer || !source || !source_to_working ||
        buffer->glamor_priv != glamor_get_screen_private(screen) ||
        source->drawable.pScreen != screen ||
        source->drawable.width != buffer->width ||
        source->drawable.height != buffer->height ||
        !isfinite(relative_scale) || relative_scale <= 0.0f ||
        transfer < GLAMOR_HDR_TRANSFER_LINEAR ||
        transfer > GLAMOR_HDR_TRANSFER_PQ ||
        range < GLAMOR_HDR_COMPONENT_RANGE_FULL ||
        range > GLAMOR_HDR_COMPONENT_RANGE_STUDIO_SWING ||
        alpha_mode < GLAMOR_HDR_ALPHA_NONE ||
        alpha_mode > GLAMOR_HDR_ALPHA_PREMULTIPLIED_LINEAR ||
        (range == GLAMOR_HDR_COMPONENT_RANGE_STUDIO_SWING &&
         (component_bits < 8 || component_bits > 16))) {
        return false;
    }

    for (unsigned int i = 0; i < 9; i++) {
        if (!isfinite(source_to_working[i])) {
            return false;
        }
    }

    source_texture = glamor_get_pixmap_texture(source);
    if (!source_texture || source_texture == buffer->texture) {
        return false;
    }

    glamor_priv = buffer->glamor_priv;
    if (!glamor_priv->hdr_program || !glamor_priv->hdr_vao) {
        return false;
    }

    glamor_make_current(glamor_priv);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &old_draw_framebuffer);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &old_read_framebuffer);
    glGetIntegerv(GL_CURRENT_PROGRAM, &old_program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &old_vao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &old_array_buffer);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &old_active_texture);
    glGetIntegerv(GL_VIEWPORT, old_viewport);
    old_blend = glIsEnabled(GL_BLEND);
    if (!glamor_priv->is_gles) {
        old_logic_op = glIsEnabled(GL_COLOR_LOGIC_OP);
    }
    old_scissor = glIsEnabled(GL_SCISSOR_TEST);
    old_depth = glIsEnabled(GL_DEPTH_TEST);
    old_stencil = glIsEnabled(GL_STENCIL_TEST);
    old_cull = glIsEnabled(GL_CULL_FACE);
    old_dither = glIsEnabled(GL_DITHER);
    old_rasterizer_discard = glIsEnabled(GL_RASTERIZER_DISCARD);
    old_sample_alpha_to_coverage = glIsEnabled(GL_SAMPLE_ALPHA_TO_COVERAGE);
    old_sample_coverage = glIsEnabled(GL_SAMPLE_COVERAGE);
    glGetBooleanv(GL_COLOR_WRITEMASK, old_color_mask);

    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &old_texture0);

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, buffer->framebuffer);
    glViewport(0, 0, buffer->width, buffer->height);
    glDisable(GL_BLEND);
    if (!glamor_priv->is_gles) {
        glDisable(GL_COLOR_LOGIC_OP);
    }
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_DITHER);
    glDisable(GL_RASTERIZER_DISCARD);
    glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    glDisable(GL_SAMPLE_COVERAGE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

    glUseProgram(glamor_priv->hdr_program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, source_texture);
    glUniform1i(glamor_priv->hdr_source_texture_uniform, 0);
    glUniformMatrix3fv(glamor_priv->hdr_source_to_working_uniform, 1, GL_FALSE,
                       source_to_working);
    glUniform1f(glamor_priv->hdr_relative_scale_uniform, relative_scale);
    glUniform1i(glamor_priv->hdr_transfer_function_uniform, transfer);
    glUniform1i(glamor_priv->hdr_component_range_uniform, range);
    glUniform1i(glamor_priv->hdr_component_bits_uniform, component_bits);
    glUniform1i(glamor_priv->hdr_alpha_mode_uniform, alpha_mode);
    glBindVertexArray(glamor_priv->hdr_vao);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    /* The exported native fence orders this work for the consumer. */
    error = glGetError();
    success = error == GL_NO_ERROR;

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, old_draw_framebuffer);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, old_read_framebuffer);
    glViewport(old_viewport[0], old_viewport[1],
               old_viewport[2], old_viewport[3]);
    glColorMask(old_color_mask[0], old_color_mask[1],
                old_color_mask[2], old_color_mask[3]);
    if (old_blend) {
        glEnable(GL_BLEND);
    } else {
        glDisable(GL_BLEND);
    }
    if (!glamor_priv->is_gles) {
        if (old_logic_op) {
            glEnable(GL_COLOR_LOGIC_OP);
        } else {
            glDisable(GL_COLOR_LOGIC_OP);
        }
    }
    if (old_scissor) {
        glEnable(GL_SCISSOR_TEST);
    } else {
        glDisable(GL_SCISSOR_TEST);
    }
    if (old_depth) {
        glEnable(GL_DEPTH_TEST);
    } else {
        glDisable(GL_DEPTH_TEST);
    }
    if (old_stencil) {
        glEnable(GL_STENCIL_TEST);
    } else {
        glDisable(GL_STENCIL_TEST);
    }
    if (old_cull) {
        glEnable(GL_CULL_FACE);
    } else {
        glDisable(GL_CULL_FACE);
    }
    if (old_dither) {
        glEnable(GL_DITHER);
    } else {
        glDisable(GL_DITHER);
    }
    if (old_rasterizer_discard) {
        glEnable(GL_RASTERIZER_DISCARD);
    } else {
        glDisable(GL_RASTERIZER_DISCARD);
    }
    if (old_sample_alpha_to_coverage) {
        glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    } else {
        glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    }
    if (old_sample_coverage) {
        glEnable(GL_SAMPLE_COVERAGE);
    } else {
        glDisable(GL_SAMPLE_COVERAGE);
    }

    glUseProgram(old_program);
    glBindVertexArray(old_vao);
    glBindBuffer(GL_ARRAY_BUFFER, old_array_buffer);
    glBindTexture(GL_TEXTURE_2D, old_texture0);
    glActiveTexture(old_active_texture);

    return success;
}

void
glamor_destroy_fbo(glamor_screen_private *glamor_priv,
                   glamor_pixmap_fbo *fbo)
{
    glamor_make_current(glamor_priv);

    if (fbo->fb)
        glDeleteFramebuffers(1, &fbo->fb);
    if (fbo->tex)
        glDeleteTextures(1, &fbo->tex);

    free(fbo);
}

static int
glamor_pixmap_ensure_fb(glamor_screen_private *glamor_priv,
                        glamor_pixmap_fbo *fbo)
{
    int status, err = 0;

    glamor_make_current(glamor_priv);

    if (!fbo->tex) {
        ErrorF("glamor: refusing to attach an empty HDR texture\n");
        return -1;
    }
    if (fbo->fb == 0)
        glGenFramebuffers(1, &fbo->fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo->fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, fbo->tex, 0);
    status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        const char *str;

        switch (status) {
        case GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT:
            str = "incomplete attachment";
            break;
        case GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT:
            str = "incomplete/missing attachment";
            break;
        case GL_FRAMEBUFFER_INCOMPLETE_DRAW_BUFFER:
            str = "incomplete draw buffer";
            break;
        case GL_FRAMEBUFFER_INCOMPLETE_READ_BUFFER:
            str = "incomplete read buffer";
            break;
        case GL_FRAMEBUFFER_UNSUPPORTED:
            str = "unsupported";
            break;
        case GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE:
            str = "incomplete multiple";
            break;
        default:
            str = "unknown error";
            break;
        }

        glamor_fallback("glamor: Failed to create fbo, %s\n", str);
        err = -1;
    }

    return err;
}

glamor_pixmap_fbo *
glamor_create_fbo_from_tex(glamor_screen_private *glamor_priv,
                           PixmapPtr pixmap, int w, int h, GLint tex, int flag)
{
    const struct glamor_format *f = glamor_format_for_pixmap(pixmap);
    glamor_pixmap_fbo *fbo;

    fbo = calloc(1, sizeof(*fbo));
    if (fbo == NULL)
        return NULL;

    fbo->tex = tex;
    fbo->width = w;
    fbo->height = h;
    fbo->is_red = f->format == GL_RED;

    if (flag != GLAMOR_CREATE_FBO_NO_FBO) {
        if (glamor_pixmap_ensure_fb(glamor_priv, fbo) != 0) {
            glamor_destroy_fbo(glamor_priv, fbo);
            fbo = NULL;
        }
    }

    return fbo;
}

static int
_glamor_create_tex(glamor_screen_private *glamor_priv,
                   PixmapPtr pixmap, int w, int h)
{
    const struct glamor_format *f = glamor_format_for_pixmap(pixmap);
    unsigned int tex;
    GLenum error;

    glamor_make_current(glamor_priv);
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    if (f->format == GL_RED)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_RED);
    glamor_priv->suppress_gl_out_of_memory_logging = true;
    glTexImage2D(GL_TEXTURE_2D, 0, f->internalformat, w, h, 0,
                 f->format, f->type, NULL);
    glamor_priv->suppress_gl_out_of_memory_logging = false;
    error = glGetError();

    if (error != GL_NO_ERROR) {
        if (error == GL_OUT_OF_MEMORY &&
            !glamor_priv->logged_any_fbo_allocation_failure) {
            LogMessageVerb(X_WARNING, 0, "glamor: Failed to allocate %dx%d "
                           "FBO due to GL_OUT_OF_MEMORY.\n", w, h);
            LogMessageVerb(X_WARNING, 0,
                           "glamor: Expect reduced performance.\n");
            glamor_priv->logged_any_fbo_allocation_failure = true;
        }
        glDeleteTextures(1, &tex);
        return 0;
    }

    return tex;
}

glamor_pixmap_fbo *
glamor_create_fbo(glamor_screen_private *glamor_priv,
                  PixmapPtr pixmap, int w, int h, int flag)
{
    GLint tex = _glamor_create_tex(glamor_priv, pixmap, w, h);

    if (!tex) /* Texture creation failed due to GL_OUT_OF_MEMORY */
        return NULL;

    return glamor_create_fbo_from_tex(glamor_priv, pixmap, w, h,
                                      tex, flag);
}

/**
 * Create storage for the w * h region, using FBOs of the GL's maximum
 * supported size.
 */
glamor_pixmap_fbo *
glamor_create_fbo_array(glamor_screen_private *glamor_priv,
                        PixmapPtr pixmap, int flag,
                         int block_w, int block_h,
                         glamor_pixmap_private *priv)
{
    int w = pixmap->drawable.width;
    int h = pixmap->drawable.height;
    int block_wcnt;
    int block_hcnt;
    glamor_pixmap_fbo **fbo_array;
    BoxPtr box_array;
    int i, j;

    priv->block_w = block_w;
    priv->block_h = block_h;

    block_wcnt = (w + block_w - 1) / block_w;
    block_hcnt = (h + block_h - 1) / block_h;

    box_array = calloc(block_wcnt * block_hcnt, sizeof(box_array[0]));
    if (box_array == NULL)
        return NULL;

    fbo_array = calloc(block_wcnt * block_hcnt, sizeof(glamor_pixmap_fbo *));
    if (fbo_array == NULL) {
        free(box_array);
        return FALSE;
    }
    for (i = 0; i < block_hcnt; i++) {
        int block_y1, block_y2;
        int fbo_w, fbo_h;

        block_y1 = i * block_h;
        block_y2 = (block_y1 + block_h) > h ? h : (block_y1 + block_h);
        fbo_h = block_y2 - block_y1;

        for (j = 0; j < block_wcnt; j++) {
            box_array[i * block_wcnt + j].x1 = j * block_w;
            box_array[i * block_wcnt + j].y1 = block_y1;
            box_array[i * block_wcnt + j].x2 =
                (j + 1) * block_w > w ? w : (j + 1) * block_w;
            box_array[i * block_wcnt + j].y2 = block_y2;
            fbo_w =
                box_array[i * block_wcnt + j].x2 - box_array[i * block_wcnt +
                                                             j].x1;
            fbo_array[i * block_wcnt + j] = glamor_create_fbo(glamor_priv,
                                                              pixmap,
                                                              fbo_w, fbo_h,
                                                              GLAMOR_CREATE_PIXMAP_FIXUP);
            if (fbo_array[i * block_wcnt + j] == NULL)
                goto cleanup;
        }
    }

    priv->box = box_array[0];
    priv->box_array = box_array;
    priv->fbo_array = fbo_array;
    priv->block_wcnt = block_wcnt;
    priv->block_hcnt = block_hcnt;
    return fbo_array[0];

 cleanup:
    for (i = 0; i < block_wcnt * block_hcnt; i++)
        if (fbo_array[i])
            glamor_destroy_fbo(glamor_priv, fbo_array[i]);
    free(box_array);
    free(fbo_array);
    return NULL;
}

void
glamor_pixmap_clear_fbo(glamor_screen_private *glamor_priv, glamor_pixmap_fbo *fbo,
                        const struct glamor_format *pixmap_format)
{
    if (!fbo || !fbo->fb || !fbo->tex) {
        ErrorF("glamor: refusing to clear an incomplete framebuffer\n");
        return;
    }

    glamor_make_current(glamor_priv);

    if (glamor_priv->has_clear_texture) {
        glClearTexImage(fbo->tex, 0, pixmap_format->format, pixmap_format->type, NULL);
    }
    else {
        glamor_set_destination_pixmap_fbo(glamor_priv, fbo, 0, 0, fbo->width, fbo->height);

        glClearColor(0.0, 0.0, 0.0, 0.0);
        glClear(GL_COLOR_BUFFER_BIT);
    }
}

glamor_pixmap_fbo *
glamor_pixmap_detach_fbo(glamor_pixmap_private *pixmap_priv)
{
    glamor_pixmap_fbo *fbo;

    if (pixmap_priv == NULL)
        return NULL;

    fbo = pixmap_priv->fbo;
    if (fbo == NULL)
        return NULL;

    pixmap_priv->fbo = NULL;
    pixmap_priv->gl_fbo = GLAMOR_FBO_UNATTACHED;
    return fbo;
}

/* The pixmap must not be attached to another fbo. */
void
glamor_pixmap_attach_fbo(PixmapPtr pixmap, glamor_pixmap_fbo *fbo)
{
    glamor_pixmap_private *pixmap_priv;

    pixmap_priv = glamor_get_pixmap_private(pixmap);
    BUG_RETURN(!pixmap_priv);

    if (pixmap_priv->fbo)
        return;

    pixmap_priv->fbo = fbo;

    switch (pixmap_priv->type) {
    case GLAMOR_TEXTURE_ONLY:
    case GLAMOR_TEXTURE_DRM:
        pixmap_priv->gl_fbo = GLAMOR_FBO_NORMAL;
        pixmap->devPrivate.ptr = NULL;
    default:
        break;
    }
}

void
glamor_pixmap_destroy_fbo(PixmapPtr pixmap)
{
    ScreenPtr screen = pixmap->drawable.pScreen;
    glamor_screen_private *glamor_priv = glamor_get_screen_private(screen);
    glamor_pixmap_private *priv = glamor_get_pixmap_private(pixmap);
    glamor_pixmap_fbo *fbo;

    if (glamor_pixmap_priv_is_large(priv)) {
        int i;
        BUG_RETURN(!priv);

        for (i = 0; i < priv->block_wcnt * priv->block_hcnt; i++)
            glamor_destroy_fbo(glamor_priv, priv->fbo_array[i]);
        free(priv->fbo_array);
        priv->fbo_array = NULL;
    }
    else {
        fbo = glamor_pixmap_detach_fbo(priv);
        if (fbo)
            glamor_destroy_fbo(glamor_priv, fbo);
    }
}

Bool
glamor_pixmap_ensure_fbo(PixmapPtr pixmap, int flag)
{
    glamor_screen_private *glamor_priv;
    glamor_pixmap_private *pixmap_priv;
    glamor_pixmap_fbo *fbo;

    glamor_priv = glamor_get_screen_private(pixmap->drawable.pScreen);
    pixmap_priv = glamor_get_pixmap_private(pixmap);

    BUG_RETURN_VAL(!pixmap_priv, FALSE);

    if (pixmap_priv->fbo == NULL) {

        fbo = glamor_create_fbo(glamor_priv, pixmap, pixmap->drawable.width,
                                pixmap->drawable.height, flag);
        if (fbo == NULL)
            return false;

        glamor_pixmap_attach_fbo(pixmap, fbo);
    }
    else {
        /* We do have a fbo, but it may lack of fb or tex. */
        if (!pixmap_priv->fbo->tex)
            pixmap_priv->fbo->tex =
                _glamor_create_tex(glamor_priv, pixmap, pixmap->drawable.width,
                                   pixmap->drawable.height);

        if (flag != GLAMOR_CREATE_FBO_NO_FBO && pixmap_priv->fbo->fb == 0)
            if (glamor_pixmap_ensure_fb(glamor_priv, pixmap_priv->fbo) != 0)
                return false;
    }

    return TRUE;
}

void
glamor_pixmap_exchange_fbos(PixmapPtr front, PixmapPtr back)
{
    glamor_pixmap_private *front_priv, *back_priv;
    glamor_pixmap_fbo *temp_fbo;

    front_priv = glamor_get_pixmap_private(front);
    back_priv = glamor_get_pixmap_private(back);
    BUG_RETURN(!front_priv);
    BUG_RETURN(!back_priv);
    temp_fbo = front_priv->fbo;
    front_priv->fbo = back_priv->fbo;
    back_priv->fbo = temp_fbo;
}
