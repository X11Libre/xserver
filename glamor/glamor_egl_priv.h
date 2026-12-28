/* SPDX-License-Identifier: MIT OR X11
 *
 * Copyright © 2026 stefan11111 <stefan11111@shitposting.expert>
 */

/**
 * Private definitions to be used by glamor and the xf86 server
 */

#ifndef GLAMOR_EGL_PRIV_H
#define GLAMOR_EGL_PRIV_H

#include <stdbool.h>
#include <stdint.h>

#define MESA_EGL_NO_X11_HEADERS
#define EGL_NO_X11
#include <epoxy/gl.h>
#include <epoxy/egl.h>

#include "scrnintstr.h"
#include "glamor_egl.h"
#include "glamor_egl_ext.h"

#ifdef DRI3
#include "dri3.h"
#endif

#ifdef GLAMOR_HAS_GBM
#include <gbm.h>
#endif

typedef struct {
    uint32_t fourcc;
    uint64_t modifier;
    uint32_t stride;
    uint32_t offset;
    int fd;
} GlamorEGLBufferExportRec;

struct glamor_egl_screen_private {
    EGLDisplay display;
    EGLContext context;
    char *device_path;
    char *glvnd_vendor; /* glvnd vendor library name or driver name */
    int exact_glvnd_vendor; /* If the glvnd vendor should be assumed valid with no checks */
    void* server_private;

#ifdef DRI3
    dri3_screen_info_rec dri3_info;
#endif

#ifdef GLAMOR_HAS_GBM
    struct gbm_device *gbm;
    int fast_gbm_import;
    int can_texture_gbm_bo;
    int gbm_borrowed; /* If glamor borrowed the gbm device, and should not destroy it */
#endif

    int has_image_dma_buf_export;
    int has_native_fence_sync;
    int has_wait_sync;
    int has_EXT_EGL_image_storage;
    int has_OES_EGL_image;

    int fd;
    int dmabuf_capable;
    int syncobj_supported; /* -1 until probed */
};

/**
 * Deinitialize an egl context created by glamor egl
 * and free associated resources.
 */
void glamor_egl_cleanup(glamor_egl_priv_t *glamor_egl);

/**
 * Deinitialize an egl context created by glamor egl
 * and free associated resources.
 */
void glamor_egl_cleanup_screen(ScreenPtr screen);

/**
 * Export a GL texture as a single-plane DMA-BUF.
 *
 * The caller owns the returned FD and must close it. Multi-plane images are
 * rejected by this initial HDR export path.
 */
bool glamor_egl_export_texture(ScreenPtr screen, GLuint texture,
                               GlamorEGLBufferExportRec *export);

/**
 * Queue a native-fence dependency in the GLAMOR context without a blocking
 * CPU wait. Ownership of fd transfers on every path.
 */
bool glamor_egl_queue_fence_wait(ScreenPtr screen, int fd);

#endif /* GLAMOR_EGL_PRIV_H */
