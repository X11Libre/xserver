/* SPDX-License-Identifier: MIT OR X11
 *
 * Copyright © 2026 Antoni Sawicki
 *
 * Xsdl - a kdrive X server that shows its screen in an SDL window.
 */
#ifndef XSDL_SDL_H
#define XSDL_SDL_H

#include "kdrive.h"
#include "damage.h"

#include "sdlhost.h"

/** Per screen data, kept in KdScreenInfo::driver. */
typedef struct _SdlScrPriv {
    DamagePtr pDamage;          /**< collects what the clients have drawn */
    ScreenBlockHandlerProcPtr BlockHandler;
    CARD32 lastPresent;         /**< time of the last present, in ms */
    Bool presented;             /**< FALSE until the first present */
    int baseWidth, baseHeight;  /**< the first size, in pixels and in mm: */
    int baseWidthMm, baseHeightMm;      /**< these give the dots per inch */
} SdlScrPriv;

extern KdCardFuncs sdlFuncs;
extern KdKeyboardDriver sdlKeyboardDriver;
extern KdPointerDriver sdlPointerDriver;

/** Option -emulate3: button 1 with Alt or Super is button 2 or 3. */
extern Bool sdlEmulate3;

/** Option -nobell: the X bell makes no sound. */
extern Bool sdlNoBell;

/** TRUE after the user closed the window. */
extern Bool sdlUserQuit;

/* sdl.c */
Bool sdlScreenInitialize(KdScreenInfo *screen);
Bool sdlScreenResize(ScreenPtr pScreen, int width, int height, Bool fromHost);
void sdlScreenResizeFromHost(int width, int height);
extern int sdlResizedWidth, sdlResizedHeight;
Bool sdlInitScreen(ScreenPtr pScreen);
Bool sdlFinishInitScreen(ScreenPtr pScreen);
Bool sdlCreateResources(ScreenPtr pScreen);
void sdlScreenFini(KdScreenInfo *screen);
void sdlCloseScreen(ScreenPtr pScreen);
void sdlGetColors(ScreenPtr pScreen, int n, xColorItem *pdefs);
void sdlPutColors(ScreenPtr pScreen, int n, xColorItem *pdefs);

/* sdlinput.c */

/**
 * Move all waiting SDL events into the X server input queue.
 * @return TRUE if there was at least one event
 */
Bool sdlProcessEvents(void);

/* sdlcursor.c */
void sdlFontsInit(void);
/* sdlclip.c: copy and paste between the host and the X programs */
extern Bool sdlClipboardOff;        /* option -noclipboard */
extern Bool sdlClipboardPrimary;    /* option -primary */
void sdlClipboardHostChanged(void);
void sdlClipboardBlock(void *timeout);
/** Register the GLX provider (sdlglx.c). Call it before the extensions start. */
void sdlGlxInit(void);
/** TRUE if Xsdl starts again after this server stops (XDMCP session end). */
Bool sdlWillRestart(void);

Bool sdlCursorInit(ScreenPtr pScreen);

#endif /* XSDL_SDL_H */
