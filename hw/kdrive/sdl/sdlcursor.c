/* SPDX-License-Identifier: MIT OR X11
 *
 * Copyright © 2026 Antoni Sawicki
 *
 * Xsdl - cursor: the host OS draws the X cursor.
 *
 * Each X cursor becomes an SDL cursor. The host moves it with the mouse, so
 * the pointer does not wait for the X server.
 */
#include <kdrive-config.h>

#include "mi/mipointer_priv.h"

#include "sdl.h"
#include "cursorstr.h"
#include "mipointer.h"
#include "servermd.h"

typedef struct {
    void *hostCursor;
    int refcnt;
} SdlCursorRec, *SdlCursorPtr;

static DevPrivateKeyRec sdlCursorPrivateKey;
static Bool sdlCursorEnabled;

static SdlCursorPtr sdlGetCursor(CursorPtr cursor)
{
    return dixGetPrivateAddr(&cursor->devPrivates, &sdlCursorPrivateKey);
}

/** Read one bit from a cursor bitmap. Each line is padded to 32 bits. */
static Bool sdlBitmapBit(const unsigned char *bits, int stride, int x, int y)
{
    unsigned char byte = bits[y * stride + (x >> 3)];

#if BITMAP_BIT_ORDER == LSBFirst
    return (byte >> (x & 7)) & 1;
#else
    return (byte >> (7 - (x & 7))) & 1;
#endif
}

/** A two colour cursor: a source bitmap and a mask bitmap. */
static void sdlCoreCursorToArgb(CursorPtr cursor, CARD32 *argb)
{
    CursorBitsPtr bits = cursor->bits;
    int stride = BitmapBytePad(bits->width);
    CARD32 fore = 0xff000000 | ((cursor->foreRed >> 8) << 16) |
        ((cursor->foreGreen >> 8) << 8) | (cursor->foreBlue >> 8);
    CARD32 back = 0xff000000 | ((cursor->backRed >> 8) << 16) |
        ((cursor->backGreen >> 8) << 8) | (cursor->backBlue >> 8);
    int x, y;

    for (y = 0; y < bits->height; y++) {
        for (x = 0; x < bits->width; x++) {
            if (!sdlBitmapBit(bits->mask, stride, x, y)) {
                *argb++ = 0;
            }
            else if (sdlBitmapBit(bits->source, stride, x, y)) {
                *argb++ = fore;
            }
            else {
                *argb++ = back;
            }
        }
    }
}

/** The X server keeps ARGB cursors with the alpha multiplied into the
 *  colours. SDL wants the colours without the alpha. */
static void sdlArgbCursorToArgb(CursorPtr cursor, CARD32 *argb)
{
    CursorBitsPtr bits = cursor->bits;
    int n = bits->width * bits->height;
    const CARD32 *src = bits->argb;

    while (n--) {
        CARD32 p = *src++;
        CARD32 a = p >> 24;

        if (a != 0 && a != 0xff) {
            CARD32 r = ((p >> 16) & 0xff) * 0xff / a;
            CARD32 g = ((p >> 8) & 0xff) * 0xff / a;
            CARD32 b = (p & 0xff) * 0xff / a;

            p = (a << 24) | (min(r, 0xff) << 16) | (min(g, 0xff) << 8) |
                min(b, 0xff);
        }
        *argb++ = p;
    }
}

static Bool sdlRealizeCursor(DeviceIntPtr dev, ScreenPtr pScreen,
                             CursorPtr cursor)
{
    SdlCursorPtr priv = sdlGetCursor(cursor);
    CursorBitsPtr bits = cursor->bits;
    CARD32 *argb;

    /* the server realizes a cursor one time for each pointer device */
    if (priv->refcnt++ > 0) {
        return TRUE;
    }

    if (!bits->width || !bits->height) {
        return TRUE;
    }

    argb = calloc((size_t) bits->width * bits->height, sizeof(CARD32));
    if (!argb) {
        return TRUE;
    }

    if (bits->argb) {
        sdlArgbCursorToArgb(cursor, argb);
    }
    else {
        sdlCoreCursorToArgb(cursor, argb);
    }

    /* if this fails, the cursor is not visible, but the server can go on */
    /* CARD32 is "unsigned long" on a system with a 32-bit long */
    priv->hostCursor = sdlHostCursorCreate((const uint32_t *) argb,
                                           bits->width, bits->height,
                                           bits->xhot, bits->yhot);
    free(argb);
    return TRUE;
}

static Bool sdlUnrealizeCursor(DeviceIntPtr dev, ScreenPtr pScreen,
                               CursorPtr cursor)
{
    SdlCursorPtr priv = sdlGetCursor(cursor);

    if (priv->refcnt > 0 && --priv->refcnt == 0) {
        sdlHostCursorDestroy(priv->hostCursor);
        priv->hostCursor = NULL;
    }
    return TRUE;
}

static void sdlSetCursor(DeviceIntPtr dev, ScreenPtr pScreen, CursorPtr cursor,
                         int x, int y)
{
    sdlHostCursorSet(cursor ? sdlGetCursor(cursor)->hostCursor : NULL);
}

static void sdlMoveCursor(DeviceIntPtr dev, ScreenPtr pScreen, int x, int y)
{
}

static Bool sdlDeviceCursorInitialize(DeviceIntPtr dev, ScreenPtr pScreen)
{
    return TRUE;
}

static void sdlDeviceCursorCleanup(DeviceIntPtr dev, ScreenPtr pScreen)
{
}

static miPointerSpriteFuncRec sdlPointerSpriteFuncs = {
    sdlRealizeCursor,
    sdlUnrealizeCursor,
    sdlSetCursor,
    sdlMoveCursor,
    sdlDeviceCursorInitialize,
    sdlDeviceCursorCleanup,
};

static Bool sdlCursorOffScreen(ScreenPtr *ppScreen, int *x, int *y)
{
    return FALSE;
}

static void sdlCrossScreen(ScreenPtr pScreen, Bool entering)
{
}

static void sdlWarpCursor(DeviceIntPtr pDev, ScreenPtr pScreen, int x, int y)
{
    input_lock();
    miPointerWarpCursor(pDev, pScreen, x, y);
    input_unlock();
}

static miPointerScreenFuncRec sdlPointerScreenFuncs = {
    sdlCursorOffScreen,
    sdlCrossScreen,
    sdlWarpCursor,
};

Bool sdlCursorInit(ScreenPtr pScreen)
{
    if (!dixRegisterPrivateKey(&sdlCursorPrivateKey, PRIVATE_CURSOR,
                               sizeof(SdlCursorRec))) {
        return FALSE;
    }

    sdlCursorEnabled = TRUE;
    return miPointerInitialize(pScreen, &sdlPointerSpriteFuncs,
                               &sdlPointerScreenFuncs, FALSE);
}
