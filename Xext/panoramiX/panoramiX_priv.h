/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#ifndef _XSERVER_PANORAMIX_PRIV_H_
#define _XSERVER_PANORAMIX_PRIV_H_

#include <stdbool.h>

#include "include/extinit.h"
#include "include/screenint.h"
#include "include/scrnintstr.h"

/*
 * @brief return TRUE if panoramiX / xinerama extension is enabled
 */
static inline bool PanoramiXIsEnabled(void) {
#ifdef XINERAMA
    return !noPanoramiXExtension;
#else
    return FALSE;
#endif
}

/*
 * @brief return TRUE if panoramiX / xinerama extension is disabled
 */
static inline bool PanoramiXIsDisabled(void) {
    return !PanoramiXIsEnabled();
}

/* Return TRUE for the master screen, or when PanoramiX is disabled. */
static inline bool PanoramiXIsMasterScreen(ScreenPtr pScreen) {
    return PanoramiXIsDisabled() || (pScreen->myNum == 0);
}

/* Return TRUE only for a PanoramiX slave screen. */
static inline bool PanoramiXIsSlaveScreen(ScreenPtr pScreen) {
    return PanoramiXIsEnabled() && (pScreen->myNum != 0);
}

#endif /* _XSERVER_PANORAMIX_PRIV_H_ */
