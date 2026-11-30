/*
 * SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright (C) 2026 by the Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 */

#include <dix-config.h>
#include <limits.h>

#include "xsixel.h"
#include "dix/dix_priv.h"
#include "dix/screenint_priv.h"
#include "mi/mi_priv.h"
#include "mi/mipointer_priv.h"
#include "os/ddx_priv.h"
#include "fb.h"
#include "glx_extinit.h"
#include "miline.h"
#include "mipointer.h"
#include "randrstr.h"
#include "servermd.h"

enum { rootDepth = 24, pixelBits = 32 };
typedef struct {
    int width, height;
} TerminalSize;

/* The root pixmap borrows this storage. Its identity must survive a resize
 * because windows and the shadow damage tracker reference the pixmap. */
static struct {
    unsigned char *pixels;
    CloseScreenProcPtr close;
} surface;

void
ddxInit(void)
{
    ErrorF("Xsixel\n" XSIXEL_LICENSE_NOTICE);
}

void
ddxGiveUp(enum ExitCode reason)
{
    xsixelClose();
    free(surface.pixels);
    surface.pixels = NULL;
}

void
ddxFatalError(const char *format, va_list args)
{
    /* The OS layer writes the diagnostic and calls ddxGiveUp. */
}

#if INPUTTHREAD
void
ddxInputThreadInit(void)
{
}
#endif

static Bool
stayOnTerminal(ScreenPtr *screen, int *x, int *y)
{
    return FALSE;
}

static void
crossTerminal(ScreenPtr screen, Bool entering)
{
}

/* A SIXEL+ peer owns the visible cursor and follows motion locally. Only a
 * change of shape needs to enter the output stream. */
static Bool
cursorShapeReady(DeviceIntPtr device, ScreenPtr screen, CursorPtr cursor)
{
    return TRUE;
}

static void
sendShape(DeviceIntPtr device, ScreenPtr screen, CursorPtr cursor, int x, int y)
{
    xsixelQueueCursor(screen, cursor);
}

static void
localMotion(DeviceIntPtr device, ScreenPtr screen, int x, int y)
{
}

static Bool
cursorDeviceReady(DeviceIntPtr device, ScreenPtr screen)
{
    return TRUE;
}

static void
releaseCursorDevice(DeviceIntPtr device, ScreenPtr screen)
{
}

static Bool
installCursor(ScreenPtr screen)
{
    static miPointerScreenFuncRec terminal = {
        .WarpCursor = miPointerWarpCursor,
        .CrossScreen = crossTerminal,
        .CursorOffScreen = stayOnTerminal,
    };
    static miPointerSpriteFuncRec peer = {
        .SetCursor = sendShape,
        .MoveCursor = localMotion,
        .RealizeCursor = cursorShapeReady,
        .UnrealizeCursor = cursorShapeReady,
        .DeviceCursorInitialize = cursorDeviceReady,
        .DeviceCursorCleanup = releaseCursorDevice,
    };

    if (xsixelUsesLocalCursor())
        return miPointerInitialize(screen, &peer, &terminal, FALSE);
    return miDCInitialize(screen, &terminal);
}

static Bool
closeTerminalScreen(ScreenPtr screen)
{
    screen->CloseScreen = surface.close;
    dixDestroyPixmap(screen->GetScreenPixmap(screen), 0);
    screen->devPrivate = NULL;
    Bool closed = screen->CloseScreen(screen);
    free(surface.pixels);
    surface.pixels = NULL;
    return closed;
}

static Bool
terminalRotations(ScreenPtr screen, Rotation *supported)
{
    *supported = RR_Rotate_0;
    return TRUE;
}

static Bool
configureCrtc(ScreenPtr screen, RRCrtcPtr crtc, RRModePtr mode, int x, int y,
              Rotation rotation, int count, RROutputPtr *outputs)
{
    return RRCrtcNotify(crtc, mode, x, y, rotation, NULL, count, outputs);
}

static Bool
acceptMode(ScreenPtr screen, RROutputPtr output, RRModePtr mode)
{
    rrScrPrivPtr limits = rrGetScrPriv(screen);
    return mode->mode.width >= limits->minWidth && mode->mode.width <= limits->maxWidth &&
           mode->mode.height >= limits->minHeight && mode->mode.height <= limits->maxHeight;
}

/* RROutputSetModes takes the reference from RRModeGet on success. */
static RRModePtr
setTerminalMode(RROutputPtr output, int width, int height)
{
    char name[32];
    xRRModeInfo timing = { .width = width, .height = height };
    timing.nameLength = snprintf(name, sizeof(name), "%dx%d", width, height);
    RRModePtr mode = RRModeGet(&timing, name);
    if (mode && !RROutputSetModes(output, &mode, 1, 0)) {
        RRModeDestroy(mode);
        return NULL;
    }
    return mode;
}

static void
publishGeometry(ScreenPtr screen, int width, int height, int mmWidth, int mmHeight)
{
    screen->width = width;
    screen->height = height;
    screen->mmWidth = mmWidth;
    screen->mmHeight = mmHeight;
    RROutputSetPhysicalSize(rrGetScrPriv(screen)->outputs[0], mmWidth, mmHeight);
    SetRootClip(screen, ROOT_CLIP_FULL);
    RRScreenSizeNotify(screen);
    RRTellChanged(screen);
}

static Bool
requestSize(ScreenPtr screen, CARD16 width, CARD16 height, CARD32 mmWidth, CARD32 mmHeight)
{
    if (xsixelUsesAutoResize())
        return width == screen->width && height == screen->height;

    PixmapPtr root = screen->GetScreenPixmap(screen);
    if (!width || !height || width > root->drawable.width || height > root->drawable.height ||
        !mmWidth || !mmHeight || mmWidth > SHRT_MAX || mmHeight > SHRT_MAX)
        return FALSE;

    SetRootClip(screen, ROOT_CLIP_NONE);
    publishGeometry(screen, width, height, mmWidth, mmHeight);
    return TRUE;
}

/* Match miScreenInit's rounding. RandR and ScreenRec need a nonzero,
 * representable physical size even for a very small terminal. */
static int
millimeters(int pixels)
{
    int mm = (pixels * 254 + monitorResolution * 5) / (monitorResolution * 10);
    return max(1, min(mm, SHRT_MAX));
}

static Bool
installRandR(ScreenPtr screen)
{
    if (!RRScreenInit(screen))
        return FALSE;
    rrScrPrivPtr rr = rrGetScrPriv(screen);
    rr->rrScreenSetSize = requestSize;
    rr->rrOutputValidateMode = acceptMode;
    rr->rrGetInfo = terminalRotations;
    rr->rrCrtcSet = configureCrtc;

    Bool live = xsixelUsesAutoResize();
    RRScreenSetSizeRange(screen, 1, 1, live ? XSIXEL_MAX_WIDTH : screen->width,
                         live ? XSIXEL_MAX_HEIGHT : screen->height);
    RRCrtcPtr crtc = RRCrtcCreate(screen, NULL);
    if (!crtc || !RRCrtcGammaSetSize(crtc, 256))
        return FALSE;

    RROutputPtr output = RROutputCreate(screen, "screen", strlen("screen"), NULL);
    if (!output || !RROutputSetCrtcs(output, &crtc, 1))
        return FALSE;
    RROutputSetConnection(output, RR_Connected);
    RROutputSetPhysicalSize(output, screen->mmWidth, screen->mmHeight);
    RRModePtr mode = setTerminalMode(output, screen->width, screen->height);
    return mode && RRCrtcNotify(crtc, mode, 0, 0, RR_Rotate_0, NULL, 1, &output);
}

Bool
xsixelResizeScreen(int width, int height, int cols, int rows)
{
    if (width <= 0 || width > XSIXEL_MAX_WIDTH || height <= 0 || height > XSIXEL_MAX_HEIGHT ||
        cols <= 0 || rows <= 0 || width % cols || height % rows)
        return FALSE;

    ScreenPtr screen = dixGetMasterScreen();
    if (width == screen->width && height == screen->height) {
        /* Only the cell grid changed. Keep the root pixmap and RandR mode. */
        xsixelResizeOutput(screen, width, height, cols, rows);
        return TRUE;
    }

    PixmapPtr root = screen->GetScreenPixmap(screen);
    int stride = PixmapBytePad(width, rootDepth);
    unsigned char *next = calloc(height, stride);
    if (!next)
        return FALSE;

    rrScrPrivPtr rr = rrGetScrPriv(screen);
    RROutputPtr output = rr->outputs[0];
    RRModePtr mode = setTerminalMode(output, width, height);
    if (!mode) {
        free(next);
        return FALSE;
    }

    /* Preserve the overlap, leaving newly exposed pixels zeroed. */
    SetRootClip(screen, ROOT_CLIP_NONE);
    size_t lines = min(height, root->drawable.height);
    if (width == root->drawable.width) {
        memcpy(next, surface.pixels, lines * stride);
    } else {
        size_t bytes = min(width, root->drawable.width) * (pixelBits / 8);
        for (size_t y = 0; y < lines; y++)
            memcpy(next + y * stride, surface.pixels + y * root->devKind, bytes);
    }
    if (!screen->ModifyPixmapHeader(root, width, height, -1, -1, stride, next))
        FatalError("Xsixel could not rebind the root pixmap\n");
    free(surface.pixels);
    surface.pixels = next;

    xsixelResizeOutput(screen, width, height, cols, rows);
    if (!RRCrtcNotify(rr->crtcs[0], mode, 0, 0, RR_Rotate_0, NULL, 1, &output))
        FatalError("Xsixel could not publish the terminal mode\n");
    publishGeometry(screen, width, height, millimeters(width), millimeters(height));
    return TRUE;
}

static bool
openTerminalScreen(ScreenPtr screen, int argc, char **argv, void *closure)
{
    const TerminalSize *size = closure;
    int stride = PixmapBytePad(size->width, rootDepth);

    if (!miSetVisualTypesAndMasks(rootDepth, (1 << TrueColor) | (1 << DirectColor),
                                  8, TrueColor, 0xff0000, 0xff00, 0xff) ||
        !miSetPixmapDepths())
        return false;
    surface.pixels = calloc(size->height, stride);
    if (!surface.pixels ||
        !fbScreenInit(screen, surface.pixels, size->width, size->height,
                      monitorResolution, monitorResolution, stride / (pixelBits / 8), pixelBits))
        return false;

    screen->mmWidth = millimeters(size->width);
    screen->mmHeight = millimeters(size->height);
    screen->blackPixel = 0;
    screen->whitePixel = 1;
    miSetZeroLineBias(screen, 0);
    if (!fbPictureInit(screen, NULL, 0) || !installRandR(screen) ||
        !installCursor(screen) || !fbCreateDefColormap(screen) || !xsixelAttach(screen))
        return false;
    surface.close = screen->CloseScreen;
    screen->CloseScreen = closeTerminalScreen;
    return true;
}

void
InitOutput(int argc, char **argv)
{
    TerminalSize initial;
    xsixelOpen(&initial.width, &initial.height);
    if (!monitorResolution)
        monitorResolution = 96;
    if (monitorResolution < 1 || monitorResolution > INT_MAX / 10)
        FatalError("Xsixel needs a positive, representable screen DPI\n");

    screenInfo.bitmapBitOrder = BITMAP_BIT_ORDER;
    screenInfo.bitmapScanlinePad = BITMAP_SCANLINE_PAD;
    screenInfo.bitmapScanlineUnit = BITMAP_SCANLINE_UNIT;
    screenInfo.imageByteOrder = IMAGE_BYTE_ORDER;

    /* X11 bitmap, indexed, RGB565, native RGB and RENDER alpha formats. */
    static const struct { CARD8 depth, bits; } formats[] = {
        {1, 1}, {4, 8}, {8, 8}, {16, 16}, {rootDepth, pixelBits}, {32, 32},
    };
    screenInfo.numPixmapFormats = ARRAY_SIZE(formats);
    for (unsigned i = 0; i < ARRAY_SIZE(formats); i++) {
        screenInfo.formats[i] = (PixmapFormatRec) {
            .depth = formats[i].depth,
            .bitsPerPixel = formats[i].bits,
            .scanlinePad = BITMAP_SCANLINE_PAD,
        };
    }

    xorgGlxCreateVendor();
    if (AddScreen(openTerminalScreen, argc, argv, &initial) < 0)
        FatalError("Xsixel could not open the terminal screen\n");
}
