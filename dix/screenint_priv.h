/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#ifndef _XSERVER_DIX_SCREENINT_PRIV_H
#define _XSERVER_DIX_SCREENINT_PRIV_H

#include <stdbool.h>
#include <X11/Xdefs.h>

#include "include/callback.h"
#include "include/screenint.h"
#include "include/scrnintstr.h" /* for screenInfo */

#include "Xext/panoramiX/panoramiX_priv.h"

typedef bool (*ScreenInitProcPtr)(ScreenPtr pScreen, int argc, char **argv, void *closure);

int AddScreen(ScreenInitProcPtr pfnInit, int argc, char **argv, void *closure);
int AddGPUScreen(ScreenInitProcPtr pfnInit, int argc, char **argv, void *closure);

void RemoveGPUScreen(ScreenPtr pScreen);

void AttachUnboundGPU(ScreenPtr pScreen, ScreenPtr newScreen);
void DetachUnboundGPU(ScreenPtr unbound);

void AttachOffloadGPU(ScreenPtr pScreen, ScreenPtr newScreen);
void DetachOffloadGPU(ScreenPtr slave);

void InitOutput(int argc, char **argv);

static inline ScreenPtr dixGetMasterScreen(void) {
    return screenInfo.screens[0];
}

/*
 * retrieve pointer to screen by it's index. If index is above the total
 * number of screens, returns NULL
 *
 * @param idx screen index
 * @return pointer to idx'th screen or NULL
 */
static inline ScreenPtr dixGetScreenPtr(unsigned int idx) {
    if (idx < (unsigned int)screenInfo.numScreens)
        return screenInfo.screens[idx];
    return NULL;
}

/*
 * check whether screen with given index exists
 *
 * @param idx screen index
 * @return TRUE if the screen at this index exists
 */
static inline bool dixScreenExists(unsigned int idx) {
    return ((idx < (unsigned int)screenInfo.numScreens) &&
            (screenInfo.screens[idx] != NULL));
}

/*
 * macro for looping over all screens (up to `screenInfo.numScreens`).
 * Makes a new scopes and declares `walkScreenIdx` as the current screen's
 * index number as well as `walkScreen` as poiner to current ScreenRec
 *
 * @param __LAMBDA__ the code to be executed in each iteration step.
 */
#define DIX_FOR_EACH_SCREEN(__LAMBDA__) \
    do { \
        for (int walkScreenIdx = 0; walkScreenIdx < screenInfo.numScreens; walkScreenIdx++) { \
            ScreenPtr walkScreen = screenInfo.screens[walkScreenIdx]; \
            (void)walkScreen; \
            __LAMBDA__; \
        } \
    } while (0);

/*
 * macro for looping over a range of screens (up to `start + num`,
 * limited by `screenInfo.numScreens`).
 * Makes a new scope and declares `walkScreenIdx` as the current screen's
 * index number as well as `walkScreen` as pointer to current ScreenRec
 *
 * @param start starting screen index
 * @param num number of screens to walk (limited by screenInfo.numScreens)
 * @param __LAMBDA__ the code to be executed in each iteration step.
 */
#define DIX_FOR_N_SCREENS(start, num, __LAMBDA__) \
    do { \
        unsigned walkStop = (unsigned)(start + num); \
        if (walkStop > screenInfo.numScreens) \
            walkStop = screenInfo.numScreens; \
        for (unsigned walkScreenIdx = start; walkScreenIdx < walkStop; walkScreenIdx++) { \
            ScreenPtr walkScreen = screenInfo.screens[walkScreenIdx]; \
            (void)walkScreen; \
            __LAMBDA__; \
        } \
    } while (0);

/*
 * macro for looping over all screens (up to `screenInfo.numScreens`),
 * but if XINERAMA is enabled only hit the logical master screen.
 *
 * @param __LAMBDA__ the code to be executed in each iteration step.
 */
#ifdef XINERAMA
#define DIX_FOR_EACH_SCREEN_XINERAMA(__LAMBDA__) \
    do { \
        if (PanoramiXIsEnabled()) { \
            ScreenPtr walkScreen = dixGetMasterScreen(); \
            if (walkScreen) { \
                unsigned walkScreenIdx = walkScreen->myNum; \
                (void)walkScreen; \
                (void)walkScreenIdx; \
                __LAMBDA__; \
            } \
        } \
        else { \
            DIX_FOR_EACH_SCREEN(__LAMBDA__); \
        } \
    } while (0);
#else
#define DIX_FOR_EACH_SCREEN_XINERAMA DIX_FOR_EACH_SCREEN
#endif

/*
 * macro for looping over all GPU screens (up to `screenInfo.numScreens`).
 * Makes a new scopes and declares `walkScreenIdx` as the current screen's
 * index number as well as `walkScreen` as poiner to current ScreenRec
 *
 * @param __LAMBDA__ the code to be executed in each iteration step.
 */
#define DIX_FOR_EACH_GPU_SCREEN(__LAMBDA__) \
    do { \
        for (int walkScreenIdx = 0; walkScreenIdx < screenInfo.numGPUScreens; walkScreenIdx++) { \
            ScreenPtr walkScreen = screenInfo.gpuscreens[walkScreenIdx]; \
            (void)walkScreen; \
            __LAMBDA__; \
        } \
    } while (0);

extern CallbackListPtr ScreenAccessCallback;

typedef struct {
    ClientPtr client;
    ScreenPtr screen;
    Mask access_mode;
    int status;
} ScreenAccessCallbackParam;

static inline int dixCallScreenAccessCallback(ClientPtr client, ScreenPtr screen, Mask access_mode)
{
    ScreenAccessCallbackParam rec = { client, screen, access_mode, Success };
    CallCallbacks(&ScreenAccessCallback, &rec);
    return rec.status;
}

#endif /* _XSERVER_DIX_SCREENINT_PRIV_H */
