/**************************************************************************

Copyright 1998-1999 Precision Insight, Inc., Cedar Park, Texas.
Copyright 2000 VA Linux Systems, Inc.
All Rights Reserved.

Permission is hereby granted, free of charge, to any person obtaining a
copy of this software and associated documentation files (the
"Software"), to deal in the Software without restriction, including
without limitation the rights to use, copy, modify, merge, publish,
distribute, sub license, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to
the following conditions:

The above copyright notice and this permission notice (including the
next paragraph) shall be included in all copies or substantial portions
of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT.
IN NO EVENT SHALL PRECISION INSIGHT AND/OR ITS SUPPLIERS BE LIABLE FOR
ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

**************************************************************************/
/*
 * Authors:
 *   Kevin E. Martin <martin@valinux.com>
 *   Jens Owen <jens@tungstengraphics.com>
 *   Rickard E. (Rik) Faith <faith@valinux.com>
 *
 */
#include <xorg-config.h>

#include <string.h>
#include <X11/X.h>
#include <X11/Xproto.h>
#include <X11/dri/xf86driproto.h>

#include "dix/dix_priv.h"
#include "include/misc.h"
#include "dix/request_priv.h"
#include "dix/screenint_priv.h"
#include "include/dristruct.h"
#include "include/sarea.h"
#include "os/mathx_priv.h"

#include "xf86.h"
#include "dixstruct.h"
#include "extnsionst.h"
#include "cursorstr.h"
#include "scrnintstr.h"
#include "servermd.h"
#include "swaprep.h"
#include "xf86str.h"
#include "dri_priv.h"
#include "xf86drm.h"
#include "protocol-versions.h"
#include "xf86Extensions.h"

static int DRIErrorBase;

static void XF86DRIResetProc(ExtensionEntry *extEntry);

/*ARGSUSED*/
static void
XF86DRIResetProc(ExtensionEntry *extEntry)
{
    DRIReset();
}

static int
ProcXF86DRIQueryVersion(register ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXF86DRIQueryVersionReq);

    xXF86DRIQueryVersionReply reply = {
        .majorVersion = SERVER_XF86DRI_MAJOR_VERSION,
        .minorVersion = SERVER_XF86DRI_MINOR_VERSION,
        .patchVersion = SERVER_XF86DRI_PATCH_VERSION
    };

    X_REPLY_FIELD_CARD16(majorVersion);
    X_REPLY_FIELD_CARD16(minorVersion);
    X_REPLY_FIELD_CARD32(patchVersion);

    return X_SEND_REPLY_SIMPLE(client, reply);
}

static int
ProcXF86DRIQueryDirectRenderingCapable(register ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXF86DRIQueryDirectRenderingCapableReq);
    X_REQUEST_FIELD_CARD32(screen);

    ScreenPtr pScreen = dixGetScreenPtr(stuff->screen);

    if (!pScreen) {
        client->errorValue = stuff->screen;
        return BadValue;
    }

    Bool isCapable;

    if (!DRIQueryDirectRenderingCapable(pScreen,
                                        &isCapable)) {
        return BadValue;
    }

    if (!client->local || client->swapped)
        isCapable = 0;

    xXF86DRIQueryDirectRenderingCapableReply reply = {
        .isCapable = isCapable
    };

    return X_SEND_REPLY_SIMPLE(client, reply);
}

static int
ProcXF86DRIOpenConnection(register ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXF86DRIOpenConnectionReq);

    drm_handle_t hSAREA;
    char *busIdString;
    CARD32 busIdStringLength = 0;

    ScreenPtr pScreen = dixGetScreenPtr(stuff->screen);
    if (!pScreen) {
        client->errorValue = stuff->screen;
        return BadValue;
    }

    if (!DRIOpenConnection(pScreen,
                           &hSAREA, &busIdString)) {
        return BadValue;
    }

    x_rpcbuf_t rpcbuf = { .swapped = client->swapped, .err_clear = TRUE };
    if (busIdString) {
        busIdStringLength = strlen(busIdString);
        x_rpcbuf_write_CARD8s(&rpcbuf, (CARD8*)busIdString, strlen(busIdString));
    }

    xXF86DRIOpenConnectionReply reply = {
        .busIdStringLength = busIdStringLength,
        .hSAREALow = (CARD32) (hSAREA & 0xffffffff),
#if defined(LONG64) && !defined(__linux__)
        .hSAREAHigh = (CARD32) (hSAREA >> 32),
#endif
    };

    return X_SEND_REPLY_WITH_RPCBUF(client, reply, rpcbuf);
}

static int
ProcXF86DRIAuthConnection(register ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXF86DRIAuthConnectionReq);

    ScreenPtr pScreen = dixGetScreenPtr(stuff->screen);
    if (!pScreen) {
        client->errorValue = stuff->screen;
        return BadValue;
    }

    CARD8 authenticated = 1;
    if (!DRIAuthConnection(pScreen, stuff->magic)) {
        ErrorF("Failed to authenticate %lu\n", (unsigned long) stuff->magic);
        authenticated = 0;
    }

    xXF86DRIAuthConnectionReply reply = {
        .authenticated = authenticated
    };

    return X_SEND_REPLY_SIMPLE(client, reply);
}

static int
ProcXF86DRICloseConnection(register ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXF86DRICloseConnectionReq);

    ScreenPtr pScreen = dixGetScreenPtr(stuff->screen);
    if (!pScreen) {
        client->errorValue = stuff->screen;
        return BadValue;
    }

    DRICloseConnection(pScreen);
    return Success;
}

static int
ProcXF86DRIGetClientDriverName(register ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXF86DRIGetClientDriverNameReq);

    ScreenPtr pScreen = dixGetScreenPtr(stuff->screen);
    if (!pScreen) {
        client->errorValue = stuff->screen;
        return BadValue;
    }

    xXF86DRIGetClientDriverNameReply reply = { 0 };

    char *clientDriverName = NULL;

    DRIGetClientDriverName(pScreen,
                           (int *) &reply.ddxDriverMajorVersion,
                           (int *) &reply.ddxDriverMinorVersion,
                           (int *) &reply.ddxDriverPatchVersion,
                           &clientDriverName);

    x_rpcbuf_t rpcbuf = { .swapped = client->swapped, .err_clear = TRUE };
    if (clientDriverName) {
        reply.clientDriverNameLength = strlen(clientDriverName);
        x_rpcbuf_write_CARD8s(&rpcbuf, (CARD8*)clientDriverName, reply.clientDriverNameLength);
    }

    return X_SEND_REPLY_WITH_RPCBUF(client, reply, rpcbuf);
}

static int
ProcXF86DRICreateContext(register ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXF86DRICreateContextReq);

    ScreenPtr pScreen = dixGetScreenPtr(stuff->screen);
    if (!pScreen) {
        client->errorValue = stuff->screen;
        return BadValue;
    }

    xXF86DRICreateContextReply reply = { 0 };

    if (!DRICreateContext(pScreen,
                          NULL,
                          stuff->context,
                          (drm_context_t *) &reply.hHWContext)) {
        return BadValue;
    }

    return X_SEND_REPLY_SIMPLE(client, reply);
}

static int
ProcXF86DRIDestroyContext(register ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXF86DRIDestroyContextReq);

    ScreenPtr pScreen = dixGetScreenPtr(stuff->screen);
    if (!pScreen) {
        client->errorValue = stuff->screen;
        return BadValue;
    }

    if (!DRIDestroyContext(pScreen, stuff->context)) {
        return BadValue;
    }

    return Success;
}

static int
ProcXF86DRICreateDrawable(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXF86DRICreateDrawableReq);

    DrawablePtr pDrawable;
    int rc;

    ScreenPtr pScreen = dixGetScreenPtr(stuff->screen);
    if (!pScreen) {
        client->errorValue = stuff->screen;
        return BadValue;
    }

    rc = dixLookupDrawable(&pDrawable, stuff->drawable, client, 0,
                           DixReadAccess);
    if (rc != Success)
        return rc;

    xXF86DRICreateDrawableReply reply = { 0 };
    if (!DRICreateDrawable(pScreen, client,
                           pDrawable,
                           (drm_drawable_t *) &reply.hHWDrawable)) {
        return BadValue;
    }

    return X_SEND_REPLY_SIMPLE(client, reply);
}

static int
ProcXF86DRIDestroyDrawable(register ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXF86DRIDestroyDrawableReq);

    DrawablePtr pDrawable;
    int rc;

    ScreenPtr pScreen = dixGetScreenPtr(stuff->screen);
    if (!pScreen) {
        client->errorValue = stuff->screen;
        return BadValue;
    }

    rc = dixLookupDrawable(&pDrawable, stuff->drawable, client, 0,
                           DixReadAccess);
    if (rc != Success)
        return rc;

    if (!DRIDestroyDrawable(pScreen, client,
                            pDrawable)) {
        return BadValue;
    }

    return Success;
}

static int
ProcXF86DRIGetDrawableInfo(register ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXF86DRIGetDrawableInfoReq);

    DrawablePtr pDrawable;
    int X, Y, W, H;
    drm_clip_rect_t *pClipRects;
    drm_clip_rect_t *pBackClipRects;
    int backX, backY, rc;

    ScreenPtr pScreen = dixGetScreenPtr(stuff->screen);
    if (!pScreen) {
        client->errorValue = stuff->screen;
        return BadValue;
    }

    rc = dixLookupDrawable(&pDrawable, stuff->drawable, client, 0,
                           DixReadAccess);
    if (rc != Success)
        return rc;

    xXF86DRIGetDrawableInfoReply reply = { 0 };

    if (!DRIGetDrawableInfo(pScreen,
                            pDrawable,
                            (unsigned int *) &reply.drawableTableIndex,
                            (unsigned int *) &reply.drawableTableStamp,
                            (int *) &X,
                            (int *) &Y,
                            (int *) &W,
                            (int *) &H,
                            (int *) &reply.numClipRects,
                            &pClipRects,
                            &backX,
                            &backY,
                            (int *) &reply.numBackClipRects,
                            &pBackClipRects)) {
        return BadValue;
    }

    reply.drawableX = X;
    reply.drawableY = Y;
    reply.drawableWidth = W;
    reply.drawableHeight = H;
    reply.backX = backX;
    reply.backY = backY;

    x_rpcbuf_t rpcbuf = { .swapped = client->swapped, .err_clear = TRUE };

    if (reply.numClipRects) {
        int j = 0;

        for (int i = 0; i < reply.numClipRects; i++) {
            /* Clip cliprects to screen dimensions (redirected windows) */
            CARD16 x1 = MAX(pClipRects[i].x1, 0);
            CARD16 y1 = MAX(pClipRects[i].y1, 0);
            CARD16 x2 = MIN(pClipRects[i].x2, pScreen->width);
            CARD16 y2 = MIN(pClipRects[i].y2, pScreen->height);

            /* only write visible ones */
            if (x1 < x2 && y1 < y2) {
                x_rpcbuf_write_CARD16(&rpcbuf, x1);
                x_rpcbuf_write_CARD16(&rpcbuf, y1);
                x_rpcbuf_write_CARD16(&rpcbuf, x2);
                x_rpcbuf_write_CARD16(&rpcbuf, y2);
                j++;
            }
        }

        reply.numClipRects = j;
    }

    if (reply.numBackClipRects > 0) {
        CARD16 *rects = x_rpcbuf_reserve_CARD16s(
            &rpcbuf, 4 * (size_t) reply.numBackClipRects);

        if (rects) {
            for (int i = 0; i < reply.numBackClipRects; i++) {
                size_t offset = 4 * (size_t) i;
                rects[offset] = pBackClipRects[i].x1;
                rects[offset + 1] = pBackClipRects[i].y1;
                rects[offset + 2] = pBackClipRects[i].x2;
                rects[offset + 3] = pBackClipRects[i].y2;
            }
        }
    }

    return X_SEND_REPLY_WITH_RPCBUF(client, reply, rpcbuf);
}

static int
ProcXF86DRIGetDeviceInfo(register ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXF86DRIGetDeviceInfoReq);

    drm_handle_t hFrameBuffer;
    void *pDevPrivate;

    ScreenPtr pScreen = dixGetScreenPtr(stuff->screen);
    if (!pScreen) {
        client->errorValue = stuff->screen;
        return BadValue;
    }

    xXF86DRIGetDeviceInfoReply reply = { 0 };

    if (!DRIGetDeviceInfo(pScreen,
                          &hFrameBuffer,
                          (int *) &reply.framebufferOrigin,
                          (int *) &reply.framebufferSize,
                          (int *) &reply.framebufferStride,
                          (int *) &reply.devPrivateSize,
                          &pDevPrivate)) {
        return BadValue;
    }

    reply.hFrameBufferLow = (CARD32) (hFrameBuffer & 0xffffffff);
#if defined(LONG64) && !defined(__linux__)
    reply.hFrameBufferHigh = (CARD32) (hFrameBuffer >> 32);
#endif

    x_rpcbuf_t rpcbuf = { .swapped = client->swapped, .err_clear = TRUE };
    x_rpcbuf_write_CARD8s(&rpcbuf, pDevPrivate, reply.devPrivateSize);

    return X_SEND_REPLY_WITH_RPCBUF(client, reply, rpcbuf);
}

static int
ProcXF86DRIDispatch(register ClientPtr client)
{
    REQUEST(xReq);

    switch (stuff->data) {
    case X_XF86DRIQueryVersion:
        return ProcXF86DRIQueryVersion(client);
    case X_XF86DRIQueryDirectRenderingCapable:
        return ProcXF86DRIQueryDirectRenderingCapable(client);
    }

    if (!client->local)
        return DRIErrorBase + XF86DRIClientNotLocal;

    switch (stuff->data) {
    case X_XF86DRIOpenConnection:
        return ProcXF86DRIOpenConnection(client);
    case X_XF86DRICloseConnection:
        return ProcXF86DRICloseConnection(client);
    case X_XF86DRIGetClientDriverName:
        return ProcXF86DRIGetClientDriverName(client);
    case X_XF86DRICreateContext:
        return ProcXF86DRICreateContext(client);
    case X_XF86DRIDestroyContext:
        return ProcXF86DRIDestroyContext(client);
    case X_XF86DRICreateDrawable:
        return ProcXF86DRICreateDrawable(client);
    case X_XF86DRIDestroyDrawable:
        return ProcXF86DRIDestroyDrawable(client);
    case X_XF86DRIGetDrawableInfo:
        return ProcXF86DRIGetDrawableInfo(client);
    case X_XF86DRIGetDeviceInfo:
        return ProcXF86DRIGetDeviceInfo(client);
    case X_XF86DRIAuthConnection:
        return ProcXF86DRIAuthConnection(client);
        /* {Open,Close}FullScreen are deprecated now */
    default:
        return BadRequest;
    }
}

void
XFree86DRIExtensionInit(void)
{
    ExtensionEntry *extEntry;

    if (DRIExtensionInit() &&
        (extEntry = AddExtension(XF86DRINAME,
                                 XF86DRINumberEvents,
                                 XF86DRINumberErrors,
                                 ProcXF86DRIDispatch,
                                 ProcXF86DRIDispatch,
                                 XF86DRIResetProc, StandardMinorOpcode))) {
        DRIErrorBase = extEntry->errorBase;
    }
}
