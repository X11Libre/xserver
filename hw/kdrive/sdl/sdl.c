/* SPDX-License-Identifier: MIT OR X11
 *
 * Copyright © 2026 Antoni Sawicki
 *
 * Xsdl - screen: framebuffer, damage, colormap, RandR.
 *
 * The clients draw into a framebuffer in normal memory. A damage record
 * collects the changed area. Before the server goes to sleep, the block
 * handler copies the changed area to the SDL window.
 */
#include <kdrive-config.h>

#include "sdl.h"

static KdScreenInfo *sdlScreen;

/** The size of the screen after the last resize. 0: no resize. */
int sdlResizedWidth, sdlResizedHeight;

/** Use one rectangle if the damage has more boxes than this. */
#define SDL_MAX_UPDATE_BOXES 64

Bool sdlScreenInitialize(KdScreenInfo *screen)
{
    SdlHostFb fb;

    if (sdlScreen && sdlScreen != screen) {
        ErrorF("Xsdl: only one screen is supported\n");
        return FALSE;
    }

    if (!screen->driver) {
        screen->driver = calloc(1, sizeof(SdlScrPriv));
        if (!screen->driver) {
            return FALSE;
        }
    }

    if (screen->width <= 0 || screen->height <= 0) {
        screen->width = 1024;
        screen->height = 768;
    }

    if (screen->fb.depth <= 0) {
        screen->fb.depth = 24;
    }
    else if (screen->fb.depth == 1) {
        ;
    }
    else if (screen->fb.depth <= 8) {
        screen->fb.depth = 8;
    }
    else if (screen->fb.depth <= 15) {
        screen->fb.depth = 15;
    }
    else if (screen->fb.depth <= 16) {
        screen->fb.depth = 16;
    }
    else {
        screen->fb.depth = 24;
    }

    if (!sdlHostScreenInit(screen->width, screen->height, screen->fb.depth,
                           &fb)) {
        return FALSE;
    }

    switch (fb.depth) {
    case 1:
        screen->fb.visuals = (1 << StaticGray);
        break;
    case 8:
        /* PseudoColor becomes the default visual, see miVisualPriority */
        screen->fb.visuals = ((1 << StaticGray) |
                              (1 << GrayScale) |
                              (1 << StaticColor) |
                              (1 << PseudoColor) |
                              (1 << TrueColor) |
                              (1 << DirectColor));
        break;
    default:
        screen->fb.visuals = (1 << TrueColor);
        break;
    }

    screen->rate = 60;
    screen->fb.depth = fb.depth;
    screen->fb.bitsPerPixel = fb.bitsPerPixel;
    screen->fb.redMask = fb.redMask;
    screen->fb.greenMask = fb.greenMask;
    screen->fb.blueMask = fb.blueMask;
    screen->fb.frameBuffer = fb.pixels;
    screen->fb.byteStride = fb.byteStride;
    screen->fb.pixelStride = fb.byteStride * 8 / fb.bitsPerPixel;

    sdlScreen = screen;
    return TRUE;
}

/** Copy the damaged area to the window, at most sdlHostOptions.fps times
 *  each second. If it is too early, ask the server to wake up in time. */
static void sdlRedisplay(ScreenPtr pScreen, void *timeout)
{
    KdScreenPriv(pScreen);
    KdScreenInfo *screen = pScreenPriv->screen;
    SdlScrPriv *scrpriv = screen->driver;
    RegionPtr pRegion = scrpriv->pDamage ?
        DamageRegion(scrpriv->pDamage) : NULL;
    Bool dirty = pRegion && RegionNotEmpty(pRegion);
    int fps = sdlHostOptions.fps > 0 ? sdlHostOptions.fps : 60;
    CARD32 interval = 1000 / fps;
    CARD32 now, elapsed;

    if (!dirty && !sdlHostNeedsPresent()) {
        return;
    }

    now = sdlHostTicks();
    elapsed = now - scrpriv->lastPresent;
    if (scrpriv->presented && elapsed < interval) {
        AdjustWaitForDelay(timeout, interval - elapsed);
        return;
    }

    if (dirty) {
        int nbox = RegionNumRects(pRegion);
        BoxPtr pbox = RegionRects(pRegion);

        if (nbox > SDL_MAX_UPDATE_BOXES) {
            nbox = 1;
            pbox = RegionExtents(pRegion);
        }
        while (nbox--) {
            sdlHostUpdate(pbox->x1, pbox->y1, pbox->x2, pbox->y2);
            pbox++;
        }
        DamageEmpty(scrpriv->pDamage);
    }

    sdlHostPresent();
    scrpriv->lastPresent = now;
    scrpriv->presented = TRUE;
}

static void sdlScreenBlockHandler(ScreenPtr pScreen, void *timeout)
{
    KdScreenPriv(pScreen);
    KdScreenInfo *screen = pScreenPriv->screen;
    SdlScrPriv *scrpriv = screen->driver;

    pScreen->BlockHandler = scrpriv->BlockHandler;
    (*pScreen->BlockHandler) (pScreen, timeout);
    scrpriv->BlockHandler = pScreen->BlockHandler;
    pScreen->BlockHandler = sdlScreenBlockHandler;

    /*
     * SDL has no file descriptor that the server can wait on, and on macOS
     * SDL works only in the main thread. Thus look for SDL events each time
     * before the server sleeps, and do not sleep for a long time.
     */
    if (sdlProcessEvents()) {
        AdjustWaitForDelay(timeout, 0);
    }
    else {
        int delay = sdlHostPollDelay();

        /* less than 0: headless, there is nothing to look for */
        if (delay >= 0) {
            AdjustWaitForDelay(timeout, delay);
        }
    }

    /* copy and paste with the host */
    sdlClipboardBlock(timeout);

    sdlRedisplay(pScreen, timeout);
}

/** Mark the full screen as changed. */
static void sdlDamageAll(ScreenPtr pScreen)
{
    KdScreenPriv(pScreen);
    SdlScrPriv *scrpriv = pScreenPriv->screen->driver;
    BoxRec box = { 0, 0, pScreen->width, pScreen->height };
    RegionRec region;

    if (!scrpriv->pDamage) {
        return;
    }

    RegionInit(&region, &box, 1);
    DamageReportDamage(scrpriv->pDamage, &region);
    RegionUninit(&region);
}

/** The size of the screen in mm, for a size in pixels: the dots per
 *  inch stay the same as at the start. */
static void sdlMmSize(ScreenPtr pScreen, int width, int height, int *mmWidth,
                      int *mmHeight)
{
    KdScreenPriv(pScreen);
    KdScreenInfo *screen = pScreenPriv->screen;
    SdlScrPriv *scrpriv = screen->driver;

    if (!scrpriv->baseWidth) {
        /* the first call: the screen has its first size */
        scrpriv->baseWidth = screen->width;
        scrpriv->baseHeight = screen->height;
        scrpriv->baseWidthMm = pScreen->mmWidth;
        scrpriv->baseHeightMm = pScreen->mmHeight;
    }
    *mmWidth = scrpriv->baseWidth > 0 ?
        (width * scrpriv->baseWidthMm + scrpriv->baseWidth / 2) /
        scrpriv->baseWidth : 0;
    *mmHeight = scrpriv->baseHeight > 0 ?
        (height * scrpriv->baseHeightMm + scrpriv->baseHeight / 2) /
        scrpriv->baseHeight : 0;
}

/**
 * Give the X screen a new size. The contents of the old screen are lost:
 * the clients get Expose events and draw again.
 *
 * @param fromHost  TRUE: the user changed the window size. FALSE: a
 *                  client asked (RandR); the window gets the new size.
 */
Bool sdlScreenResize(ScreenPtr pScreen, int width, int height, Bool fromHost)
{
    KdScreenPriv(pScreen);
    KdScreenInfo *screen = pScreenPriv->screen;
    Bool wasEnabled = pScreenPriv->enabled;
    SdlHostFb fb;
    int mmWidth, mmHeight;

    if (width == screen->width && height == screen->height) {
        return TRUE;
    }
    if (width < 1 || height < 1 || width > 16384 || height > 16384) {
        return FALSE;
    }

    sdlMmSize(pScreen, width, height, &mmWidth, &mmHeight);

    if (wasEnabled) {
        KdDisableScreen(pScreen);
    }

    if (!sdlHostScreenResize(width, height, !fromHost, &fb)) {
        if (wasEnabled) {
            KdEnableScreen(pScreen);
        }
        return FALSE;
    }

    screen->width = width;
    screen->height = height;
    screen->width_mm = mmWidth;
    screen->height_mm = mmHeight;
    screen->fb.frameBuffer = fb.pixels;
    screen->fb.byteStride = fb.byteStride;
    screen->fb.pixelStride = fb.byteStride * 8 / fb.bitsPerPixel;

    pScreen->width = width;
    pScreen->height = height;
    pScreen->mmWidth = mmWidth;
    pScreen->mmHeight = mmHeight;
    (*pScreen->ModifyPixmapHeader) ((*pScreen->GetScreenPixmap) (pScreen),
                                    width, height, screen->fb.depth,
                                    screen->fb.bitsPerPixel,
                                    screen->fb.byteStride,
                                    screen->fb.frameBuffer);

    /* this gives the root window the new size */
    if (wasEnabled) {
        KdEnableScreen(pScreen);
    }

    sdlResizedWidth = width;
    sdlResizedHeight = height;

    sdlDamageAll(pScreen);
    return TRUE;
}

#ifdef RANDR
/* The sizes that a client can select, together with the current size. */
static const struct {
    short width, height;
} sdlSizes[] = {
    {1920, 1200}, {1920, 1080}, {1680, 1050}, {1600, 1200}, {1600, 900},
    {1440, 900}, {1400, 1050}, {1366, 768}, {1280, 1024}, {1280, 960},
    {1280, 800}, {1280, 720}, {1152, 864}, {1024, 768}, {800, 600},
    {640, 480}, {640, 400}, {320, 240},
};

static Bool sdlRandRGetInfo(ScreenPtr pScreen, Rotation *rotations)
{
    KdScreenPriv(pScreen);
    KdScreenInfo *screen = pScreenPriv->screen;
    RRScreenSizePtr pSize;
    unsigned i;

    *rotations = RR_Rotate_0;

    for (i = 0; i < sizeof(sdlSizes) / sizeof(sdlSizes[0]); i++) {
        int mmWidth, mmHeight;

        sdlMmSize(pScreen, sdlSizes[i].width, sdlSizes[i].height,
                  &mmWidth, &mmHeight);
        pSize = RRRegisterSize(pScreen, sdlSizes[i].width,
                               sdlSizes[i].height, mmWidth, mmHeight);
        if (pSize) {
            RRRegisterRate(pScreen, pSize, screen->rate);
        }
    }

    pSize = RRRegisterSize(pScreen, screen->width, screen->height,
                           pScreen->mmWidth, pScreen->mmHeight);
    if (!pSize) {
        return FALSE;
    }
    RRRegisterRate(pScreen, pSize, screen->rate);
    RRSetCurrentConfig(pScreen, RR_Rotate_0, screen->rate, pSize);
    return TRUE;
}

/** A client selected a size (for example "xrandr -s 800x600"). */
static Bool sdlRandRSetConfig(ScreenPtr pScreen, Rotation randr, int rate,
                              RRScreenSizePtr pSize)
{
    if (randr != RR_Rotate_0) {
        return FALSE;
    }
    if (pSize->width == pScreen->width && pSize->height == pScreen->height) {
        return TRUE;
    }
    if (!sdlScreenResize(pScreen, pSize->width, pSize->height, FALSE)) {
        return FALSE;
    }
    RRGetInfo(pScreen, TRUE);
    RRScreenSizeNotify(pScreen);
    return TRUE;
}

static Bool sdlRandRInit(ScreenPtr pScreen)
{
    rrScrPrivPtr pScrPriv;

    if (!RRScreenInit(pScreen)) {
        return FALSE;
    }

    pScrPriv = rrGetScrPriv(pScreen);
    pScrPriv->rrGetInfo = sdlRandRGetInfo;
    pScrPriv->rrSetConfig = sdlRandRSetConfig;
    return TRUE;
}
#endif

/** The user gave the window a new size (option -resizeable). */
void sdlScreenResizeFromHost(int width, int height)
{
    ScreenPtr pScreen = sdlScreen ? sdlScreen->pScreen : NULL;

    if (!pScreen) {
        return;
    }
    if (!sdlScreenResize(pScreen, width, height, TRUE)) {
        return;
    }
#ifdef RANDR
    {
        RROutputPtr output = RRFirstOutput(pScreen);

        /* make the list of sizes again: the old "current size" is not
           one of the sizes now */
        if (output) {
            RROutputSetModes(output, NULL, 0, 0);
        }
        RRGetInfo(pScreen, TRUE);
        RRScreenSizeNotify(pScreen);
    }
#endif
}

Bool sdlInitScreen(ScreenPtr pScreen)
{
    /* fb does not set these for a 1 bit screen */
    if (pScreen->rootDepth == 1) {
        pScreen->blackPixel = 0;
        pScreen->whitePixel = 1;
    }
    return TRUE;
}

Bool sdlFinishInitScreen(ScreenPtr pScreen)
{
    KdScreenPriv(pScreen);
    SdlScrPriv *scrpriv = pScreenPriv->screen->driver;

#ifdef RANDR
    if (!sdlRandRInit(pScreen)) {
        return FALSE;
    }
#endif

    scrpriv->BlockHandler = pScreen->BlockHandler;
    pScreen->BlockHandler = sdlScreenBlockHandler;

    return TRUE;
}

Bool sdlCreateResources(ScreenPtr pScreen)
{
    KdScreenPriv(pScreen);
    SdlScrPriv *scrpriv = pScreenPriv->screen->driver;
    PixmapPtr pPixmap = (*pScreen->GetScreenPixmap) (pScreen);

    scrpriv->pDamage = DamageCreate((DamageReportFunc) 0,
                                    (DamageDestroyFunc) 0,
                                    DamageReportNone, TRUE, pScreen, pScreen);
    if (!scrpriv->pDamage) {
        return FALSE;
    }

    DamageRegister(&pPixmap->drawable, scrpriv->pDamage);
    sdlDamageAll(pScreen);

    return TRUE;
}

void sdlCloseScreen(ScreenPtr pScreen)
{
    KdScreenPriv(pScreen);
    SdlScrPriv *scrpriv = pScreenPriv->screen->driver;

    if (scrpriv && scrpriv->pDamage) {
        DamageDestroy(scrpriv->pDamage);
        scrpriv->pDamage = NULL;
    }
}

void sdlScreenFini(KdScreenInfo *screen)
{
    sdlHostScreenFini();
    screen->fb.frameBuffer = NULL;
    free(screen->driver);
    screen->driver = NULL;
    if (sdlScreen == screen) {
        sdlScreen = NULL;
    }
}

void sdlGetColors(ScreenPtr pScreen, int n, xColorItem *pdefs)
{
    while (n--) {
        unsigned r, g, b;

        sdlHostGetColor(pdefs->pixel, &r, &g, &b);
        /* 8 bits to 16 bits: 0xff becomes 0xffff */
        pdefs->red = r * 0x101;
        pdefs->green = g * 0x101;
        pdefs->blue = b * 0x101;
        pdefs++;
    }
}

void sdlPutColors(ScreenPtr pScreen, int n, xColorItem *pdefs)
{
    while (n--) {
        sdlHostSetColor(pdefs->pixel, pdefs->red >> 8, pdefs->green >> 8,
                        pdefs->blue >> 8);
        pdefs++;
    }

    /* a palette change gives a new colour to pixels that did not change */
    sdlDamageAll(pScreen);
}
