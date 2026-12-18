/* SPDX-License-Identifier: MIT OR X11 OR AGPLv3+
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#ifndef _XSERVER_COMPOSITEEXT_PRIV_H_
#define _XSERVER_COMPOSITEEXT_PRIV_H_

#include <X11/X.h>
#include <stdbool.h>

#include "include/xlibre_ptrtypes.h"

void compSetRedirectBorderClip(WindowPtr pWin, RegionPtr pRegion);
RegionPtr compGetRedirectBorderClip(WindowPtr pWin);

/**
 * Check whether a client owns the manual Composite redirection of a Window.
 *
 * @param client Client to check.
 * @param window Window whose redirect ownership is queried.
 * @return true if @p client owns manual redirection of @p window.
 */
bool CompositeWindowManualRedirectOwner(ClientPtr client, WindowPtr window);

void PanoramiXCompositeInit(void);
void PanoramiXCompositeReset(void);

#endif /* _XSERVER_COMPOSITEEXT_PRIV_H_ */
