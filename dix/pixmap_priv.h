/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Private DIX pixmap request helpers.
 */
#ifndef _XSERVER_DIX_PIXMAP_PRIV_H
#define _XSERVER_DIX_PIXMAP_PRIV_H

#include <X11/Xproto.h>

#include "include/dix.h"

int DoCreatePixmapReq(ClientPtr client, XID pid, XID drawable, CARD8 depth,
                      CARD16 width, CARD16 height);

#endif /* _XSERVER_DIX_PIXMAP_PRIV_H */
