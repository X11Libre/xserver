/*
 * SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */

#ifndef _XLIBRE_XSERVER_GLAMOR_HDR_H
#define _XLIBRE_XSERVER_GLAMOR_HDR_H

#include <stdbool.h>
#include <stdint.h>
#include <X11/Xfuncproto.h>
#include <scrnintstr.h>
#include "include/pixmap.h"

typedef struct _GlamorHDRBufferRec *GlamorHDRBufferPtr;

typedef struct {
    uint32_t fourcc;
    uint64_t modifier;
    uint32_t stride;
    uint32_t offset;
    int dma_buf_fd;
    int producer_fence_fd;
} GlamorHDRBufferExportRec;

/*
 * Private in-tree interface between the modesetting HDR provider and GLAMOR.
 * The object owns a non-X-Pixmap RGBA16F render target in the GLAMOR context.
 * The HDR pipeline writes linear BT.2020/D65 premultiplied samples.
 */
_X_EXPORT GlamorHDRBufferPtr glamor_hdr_buffer_create(ScreenPtr screen,
                                                       int width, int height);

/* Compatible with IrisObjectDestroyProc; call on the X server thread. */
_X_EXPORT void glamor_hdr_buffer_destroy(void *data);

/* Release the shared shader pipeline before the GLAMOR context is destroyed. */
_X_EXPORT void glamor_hdr_fini(ScreenPtr screen);

_X_EXPORT unsigned int glamor_hdr_buffer_texture(GlamorHDRBufferPtr buffer);
_X_EXPORT unsigned int glamor_hdr_buffer_framebuffer(GlamorHDRBufferPtr buffer);
_X_EXPORT int glamor_hdr_buffer_width(GlamorHDRBufferPtr buffer);
_X_EXPORT int glamor_hdr_buffer_height(GlamorHDRBufferPtr buffer);

/**
 * Export the immutable RGBA16F target as a single-plane DMA-BUF and producer
 * sync-file fence. The caller owns both returned FDs and must close them.
 */
_X_EXPORT bool glamor_hdr_buffer_export(
    ScreenPtr screen, GlamorHDRBufferPtr buffer,
    GlamorHDRBufferExportRec *export);

/**
 * Queue a consumer release fence in the GLAMOR producer context.
 * Ownership of fd transfers on every path; failure requires quarantine.
 */
_X_EXPORT bool glamor_hdr_buffer_queue_release_fence(ScreenPtr screen, int fd);

enum GlamorHDRTransferFunction {
    GLAMOR_HDR_TRANSFER_LINEAR,
    GLAMOR_HDR_TRANSFER_SRGB,
    GLAMOR_HDR_TRANSFER_PQ,
};

enum GlamorHDRComponentRange {
    GLAMOR_HDR_COMPONENT_RANGE_FULL,
    GLAMOR_HDR_COMPONENT_RANGE_STUDIO_SWING,
};

enum GlamorHDRAlphaMode {
    GLAMOR_HDR_ALPHA_NONE,
    GLAMOR_HDR_ALPHA_STRAIGHT,
    GLAMOR_HDR_ALPHA_PREMULTIPLIED_ENCODED,
    GLAMOR_HDR_ALPHA_PREMULTIPLIED_LINEAR,
};

/**
 * Check that a Pixmap's GLAMOR texture has the canonical normalized RGB
 * channel mapping described by the supplied native packed layout.
 */
_X_EXPORT bool glamor_hdr_pixmap_rgb_layout_supported(
    PixmapPtr source, unsigned int bits_per_pixel,
    const uint8_t offsets[4], const uint8_t widths[4]);

/**
 * Transform a normalized RGB source Pixmap into the linear BT.2020/D65
 * RGBA16F target. Transfer decoding, Full/Studio-Swing range normalization
 * and alpha association are handled by the shader. Studio-Swing requires
 * equal component widths from 8 through 16 bits. The matrix is column-major.
 * For PQ, relative_scale must be 1/203; otherwise it is the selected relative
 * white level divided by 203. GPU commands are queued on return, not completed;
 * consumers must wait on the producer fence returned by buffer export.
 */
_X_EXPORT bool glamor_hdr_buffer_transform_rgb(
    ScreenPtr screen, GlamorHDRBufferPtr buffer, PixmapPtr source,
    const float source_to_working[9], float relative_scale,
    enum GlamorHDRTransferFunction transfer,
    enum GlamorHDRComponentRange range, unsigned int component_bits,
    enum GlamorHDRAlphaMode alpha_mode);

#endif /* _XLIBRE_XSERVER_GLAMOR_HDR_H */
