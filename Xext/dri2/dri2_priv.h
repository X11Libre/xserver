/* SPDX-License-Identifier: MIT OR X11
 *
 * Copyright © 2024 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#ifndef _XLIBRE_XSERVER_DRI2_PRIV_H
#define _XLIBRE_XSERVER_DRI2_PRIV_H

#include "dri2.h"

/**
 * Invalidate cached DRI2 buffers for every drawable sharing a Pixmap.
 *
 * @param pDraw Window or Pixmap whose backing is changing.
 */
void DRI2InvalidateDrawableBuffersAll(DrawablePtr pDraw);

extern CARD8 dri2_major;        /* version of DRI2 supported by DDX */
extern CARD8 dri2_minor;

#endif /* _XLIBRE_XSERVER_DRI2_PRIV_H */
