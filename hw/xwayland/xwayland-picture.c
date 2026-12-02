/*
 * Copyright © 2026 Red Hat, Inc.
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
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 *
 * Authors:
 *      Olivier Fourdan <ofourdan@redhat.com>
 */

#include <xwayland-config.h>

#include "xwayland-window.h"
#include "xwayland-window-buffers.h"
#include "xwayland-picture.h"

static void
xwl_picture_ensure_dst_server_pixmap(PicturePtr pDst, int *n_items)
{
    DrawablePtr drawable = pDst->pDrawable;

    if (*n_items <= 0)
        return;

    if (!WindowDrawable(drawable->type))
        return;

    xwl_window_ensure_server_pixmap(xwl_window_from_window((WindowPtr) drawable));
}

static void
xwl_composite_rects(CARD8 op,
                    PicturePtr pDst,
                    xRenderColor *color,
                    int nRect,
                    xRectangle *rects)
{
    ScreenPtr screen = pDst->pDrawable->pScreen;
    PictureScreenPtr ps = GetPictureScreen(screen);
    struct xwl_screen *xwl_screen = xwl_screen_get(screen);

    xwl_picture_ensure_dst_server_pixmap(pDst, &nRect);

    ps->CompositeRects = xwl_screen->CompositeRects;
    (*ps->CompositeRects) (op, pDst, color, nRect, rects);
    ps->CompositeRects = xwl_composite_rects;
}

void
xwl_picture_init(struct xwl_screen *xwl_screen)
{
    PictureScreenPtr ps = GetPictureScreenIfSet(xwl_screen->screen);

    if (!ps)
        return;

    xwl_screen->CompositeRects = ps->CompositeRects;
    ps->CompositeRects = xwl_composite_rects;
}

void
xwl_picture_close(struct xwl_screen *xwl_screen)
{
    PictureScreenPtr ps = GetPictureScreenIfSet(xwl_screen->screen);

    if (!ps || !xwl_screen->CompositeRects)
        return;

    ps->CompositeRects = xwl_screen->CompositeRects;
    xwl_screen->CompositeRects = NULL;
}
