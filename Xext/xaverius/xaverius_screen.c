/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 *
 * Xaverius per-screen private state management.
 *
 * Phase A: ScreenInit/ScreenFini are strictly Screen-local. They manage
 * the per-screen Xaverius private record only. PhysicalDevice discovery
 * and registration is handled by the DDX-wide registration entry point
 * (XaveriusRegisterDeviceDirect in xaverius_registry.h), not through
 * Screen callbacks. Screen close must not unregister a shared
 * PhysicalDevice or release a DDX-wide discovery context.
 */

#include "xaverius.h"
#include "xaverius_priv.h"
#include "xaverius_registry.h"

#include <stdlib.h>

#include "dixstruct.h"
#include "extnsionst.h"
#include "globals.h"
#include "dix/dix_priv.h"

/* Screen private key - backing storage for the extern declaration in
 * xaverius_priv.h. Registered by Xaverius extension at init time.
 */
DevPrivateKeyRec XaveriusScreenPrivateKeyRec;

/*
 * XaveriusScreenInit - register per-screen private state.
 *
 * Called by the DDX during ScreenInit. Strictly Screen-local: allocates
 * and installs the per-screen Xaverius private record. Does not discover,
 * register, or unregister any PhysicalDevice.
 */
bool
XaveriusScreenInit(ScreenPtr pScreen, const XaveriusDDXOps *ops)
{
    XaveriusScreenPtr xav_screen;

    if (pScreen == NULL || ops == NULL)
        return false;

    xav_screen = calloc(1, sizeof(*xav_screen));
    if (xav_screen == NULL)
        return false;

    xav_screen->pScreen = pScreen;
    xav_screen->ops = ops;
    xav_screen->driver_private = NULL;
    xav_screen->initialized = false;

    dixSetPrivate(&pScreen->devPrivates, XaveriusScreenPrivateKey,
                  xav_screen);

    /* Invoke the DDX's ScreenInit callback with the allocated screen record. */
    if (ops->ScreenInit != NULL && !ops->ScreenInit(xav_screen)) {
        dixSetPrivate(&pScreen->devPrivates, XaveriusScreenPrivateKey, NULL);
        free(xav_screen);
        return false;
    }

    xav_screen->initialized = true;
    return true;
}

/*
 * XaveriusScreenFini - clean up per-screen private state.
 *
 * Called by the server when the Screen is closed. Strictly Screen-local:
 * releases the per-screen private record and invokes the DDX's ScreenFini
 * callback. Must not unregister a shared PhysicalDevice or release a
 * DDX-wide discovery context.
 */
void
XaveriusScreenFini(ScreenPtr pScreen)
{
    XaveriusScreenPtr xav_screen;

    if (pScreen == NULL)
        return;

    xav_screen = dixLookupPrivate(&pScreen->devPrivates, XaveriusScreenPrivateKey);
    if (xav_screen != NULL) {
        /* Invoke the DDX's ScreenFini callback. */
        if (xav_screen->ops != NULL && xav_screen->ops->ScreenFini != NULL)
            xav_screen->ops->ScreenFini(xav_screen);

        dixSetPrivate(&pScreen->devPrivates, XaveriusScreenPrivateKey, NULL);
        free(xav_screen);
    }
}
