/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2024 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#ifndef XORG_FB_PRIV_H
#define XORG_FB_PRIV_H

#include <X11/Xdefs.h>

#include "include/fb.h"
#include "include/scrnintstr.h"

#define FbBitsStrideToStipStride(s) (((s) << (FB_SHIFT - FB_STIP_SHIFT)))

/* NVIDIA ABI export: required by the proprietary legacy NVIDIA 340 driver. */
extern _X_EXPORT DevPrivateKey
fbGetGCPrivateKey(GCPtr pGC);

static inline DevPrivateKey
fbGetGCPrivateKeyPriv(GCPtr pGC)
{
    return &fbGetScreenPrivate(pGC->pScreen)->gcPrivateKeyRec;
}

static inline FbGCPrivPtr
fbGetGCPrivate(GCPtr pGC)
{
    return (FbGCPrivPtr)dixLookupPrivate(
        &pGC->devPrivates, fbGetGCPrivateKeyPriv(pGC));
}

#define fbGetScreenPixmap(s)    ((PixmapPtr) (s)->devPrivate)

#ifdef FB_DEBUG

#define FB_HEAD_BITS   (FbStip) (0xbaadf00d)
#define FB_TAIL_BITS   (FbStip) (0xbaddf0ad)

void fbValidateDrawable(DrawablePtr d);
void fbSetBits(FbStip * bits, int stride, FbStip data);

#else

static inline void fbValidateDrawable(DrawablePtr d) {}

#endif /* FB_DEBUG */

Bool fbAllocatePrivates(ScreenPtr pScreen);
int  fbListInstalledColormaps(ScreenPtr pScreen, Colormap* pmaps);

#endif /* XORG_FB_PRIV_H */
