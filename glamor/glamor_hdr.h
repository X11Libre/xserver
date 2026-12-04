/*
 * SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */

#ifndef _XLIBRE_XSERVER_GLAMOR_HDR_H
#define _XLIBRE_XSERVER_GLAMOR_HDR_H

#include <X11/Xfuncproto.h>
#include <scrnintstr.h>

typedef struct _GlamorHDRBufferRec *GlamorHDRBufferPtr;

/*
 * Private in-tree interface between the modesetting HDR provider and GLAMOR.
 * The object owns a non-X-Pixmap RGBA16F render target in the GLAMOR context.
 * The HDR pipeline writes linear BT.2020/D65 premultiplied samples.
 */
_X_EXPORT GlamorHDRBufferPtr glamor_hdr_buffer_create(ScreenPtr screen,
                                                       int width, int height);

/* Compatible with IrisObjectDestroyProc; call on the X server thread. */
_X_EXPORT void glamor_hdr_buffer_destroy(void *data);

_X_EXPORT unsigned int glamor_hdr_buffer_texture(GlamorHDRBufferPtr buffer);
_X_EXPORT unsigned int glamor_hdr_buffer_framebuffer(GlamorHDRBufferPtr buffer);
_X_EXPORT int glamor_hdr_buffer_width(GlamorHDRBufferPtr buffer);
_X_EXPORT int glamor_hdr_buffer_height(GlamorHDRBufferPtr buffer);

#endif /* _XLIBRE_XSERVER_GLAMOR_HDR_H */
