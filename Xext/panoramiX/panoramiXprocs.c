/*****************************************************************
Copyright (c) 1991, 1997 Digital Equipment Corporation, Maynard, Massachusetts.
Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software.

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
DIGITAL EQUIPMENT CORPORATION BE LIABLE FOR ANY CLAIM, DAMAGES, INCLUDING,
BUT NOT LIMITED TO CONSEQUENTIAL OR INCIDENTAL DAMAGES, OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

Except as contained in this notice, the name of Digital Equipment Corporation
shall not be used in advertising or otherwise to promote the sale, use or other
dealings in this Software without prior written authorization from Digital
Equipment Corporation.
******************************************************************/

/* Massively rewritten by Mark Vojkovich <markv@valinux.com> */

#include <dix-config.h>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <X11/X.h>
#include <X11/Xproto.h>

#include "dix/colormap_priv.h"
#include "dix/dix_priv.h"
#include "dix/request_priv.h"
#include "dix/rpcbuf_priv.h"
#include "dix/screenint_priv.h"
#include "dix/server_priv.h"
#include "dix/swapreq.h"
#include "dix/window_priv.h"
#include "dix/pixmap_priv.h"
#include "dix/gc_priv.h"
#include "include/misc.h"
#include "os/osdep.h"
#include "os/mathx_priv.h"

#include "panoramiX.h"
#include "panoramiXsrv.h"

#include "windowstr.h"
#include "dixfontstr.h"
#include "gcstruct.h"
#include "scrnintstr.h"
#include "opaque.h"
#include "inputstr.h"
#include "migc.h"
#include "dixstruct.h"
#include "resource.h"
#include "panoramiXh.h"

#define XINERAMA_IMAGE_BUFSIZE (256*1024)
#define INPUTONLY_LEGAL_MASK (CWWinGravity | CWEventMask | \
                              CWDontPropagate | CWOverrideRedirect | CWCursor )

int
PanoramiXCreateWindow(ClientPtr client)
{
    PanoramiXRes *parent, *newWin;
    PanoramiXRes *backPix = NULL;
    PanoramiXRes *bordPix = NULL;
    PanoramiXRes *cmap = NULL;

    X_REQUEST_HEAD_AT_LEAST(xCreateWindowReq);
    X_REQUEST_FIELD_CARD32(wid);
    X_REQUEST_FIELD_CARD32(parent);
    X_REQUEST_FIELD_CARD16(x);
    X_REQUEST_FIELD_CARD16(y);
    X_REQUEST_FIELD_CARD16(width);
    X_REQUEST_FIELD_CARD16(height);
    X_REQUEST_FIELD_CARD16(borderWidth);
    X_REQUEST_FIELD_CARD16(class);
    X_REQUEST_FIELD_CARD32(visual);
    X_REQUEST_FIELD_CARD32(mask);
    X_REQUEST_REST_CARD32();

    int pback_offset = 0, pbord_offset = 0, cmap_offset = 0;
    int result, len;
    int orig_x, orig_y;
    XID orig_visual, tmp;
    CARD16 win_class = stuff->class;

    len = client->req_len - bytes_to_int32(sizeof(xCreateWindowReq));
    if (Ones(stuff->mask) != len)
        return BadLength;

    result = dixLookupResourceByType((void **) &parent, stuff->parent,
                                     XRT_WINDOW, client, DixWriteAccess);
    if (result != Success)
        return result;

    if (win_class == CopyFromParent) {
        win_class = parent->u.win.class;
    }

    if ((win_class == InputOnly) && (stuff->mask & (~INPUTONLY_LEGAL_MASK))) {
        return BadMatch;
    }

    if ((Mask) stuff->mask & CWBackPixmap) {
        pback_offset = Ones((Mask) stuff->mask & (CWBackPixmap - 1));
        tmp = *((CARD32 *) &stuff[1] + pback_offset);
        if ((tmp != None) && (tmp != ParentRelative)) {
            result = dixLookupResourceByType((void **) &backPix, tmp,
                                             XRT_PIXMAP, client, DixReadAccess);
            if (result != Success)
                return result;
        }
    }
    if ((Mask) stuff->mask & CWBorderPixmap) {
        pbord_offset = Ones((Mask) stuff->mask & (CWBorderPixmap - 1));
        tmp = *((CARD32 *) &stuff[1] + pbord_offset);
        if (tmp != CopyFromParent) {
            result = dixLookupResourceByType((void **) &bordPix, tmp,
                                             XRT_PIXMAP, client, DixReadAccess);
            if (result != Success)
                return result;
        }
    }
    if ((Mask) stuff->mask & CWColormap) {
        cmap_offset = Ones((Mask) stuff->mask & (CWColormap - 1));
        tmp = *((CARD32 *) &stuff[1] + cmap_offset);
        if (tmp != CopyFromParent) {
            result = dixLookupResourceByType((void **) &cmap, tmp,
                                             XRT_COLORMAP, client,
                                             DixReadAccess);
            if (result != Success)
                return result;
        }
    }

    if (!(newWin = calloc(1, sizeof(PanoramiXRes))))
        return BadAlloc;

    newWin->type = XRT_WINDOW;
    newWin->u.win.visibility = VisibilityNotViewable;
    newWin->u.win.class = win_class;
    newWin->u.win.root = FALSE;
    panoramix_setup_ids(newWin, client, stuff->wid);

    orig_visual = win_class == InputOnly ? CopyFromParent : stuff->visual;
    orig_x = stuff->x;
    orig_y = stuff->y;

    XID *orig_xids = NULL;
    XID *screen_xids = NULL;
    if (len) {
        orig_xids = malloc((size_t)len * sizeof(*orig_xids));
        screen_xids = malloc((size_t)len * sizeof(*screen_xids));
        if (!orig_xids || !screen_xids) {
            free(orig_xids);
            free(screen_xids);
            free(newWin);
            return BadAlloc;
        }
        memcpy(orig_xids, &stuff[1], (size_t)len * sizeof(*orig_xids));
    }

    ScreenPtr masterScreen = dixGetMasterScreen();
    Bool parentIsRoot = (stuff->parent == masterScreen->root->drawable.id)
                     || (stuff->parent == masterScreen->screensaver.wid);

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        if (len) {
            memcpy(screen_xids, orig_xids, (size_t)len * sizeof(*screen_xids));
        }
        if (backPix) {
            screen_xids[pback_offset] = backPix->info[walkScreenIdx].id;
        }
        if (bordPix) {
            screen_xids[pbord_offset] = bordPix->info[walkScreenIdx].id;
        }
        if (cmap) {
            screen_xids[cmap_offset] = cmap->info[walkScreenIdx].id;
        }
        VisualID visual = orig_visual == CopyFromParent ? CopyFromParent :
            PanoramiXTranslateVisualID(walkScreenIdx, orig_visual);
        int x = parentIsRoot ? orig_x - walkScreen->x : orig_x;
        int y = parentIsRoot ? orig_y - walkScreen->y : orig_y;
        result = DoCreateWindowReq(client, newWin->info[walkScreenIdx].id,
                                   parent->info[walkScreenIdx].id, x, y,
                                   stuff->width, stuff->height,
                                   stuff->borderWidth, win_class, stuff->mask,
                                   screen_xids, stuff->depth, visual);
        if (result != Success) {
            break;
        }
    });

    free(orig_xids);
    free(screen_xids);
    if (result == Success)
        AddResource(newWin->info[0].id, XRT_WINDOW, newWin);
    else
        free(newWin);

    return result;
}

int
PanoramiXChangeWindowAttributes(ClientPtr client)
{
    PanoramiXRes *win;
    PanoramiXRes *backPix = NULL;
    PanoramiXRes *bordPix = NULL;
    PanoramiXRes *cmap = NULL;

    X_REQUEST_HEAD_AT_LEAST(xChangeWindowAttributesReq);
    X_REQUEST_FIELD_CARD32(window);
    X_REQUEST_FIELD_CARD32(valueMask);
    X_REQUEST_REST_CARD32();

    int pback_offset = 0, pbord_offset = 0, cmap_offset = 0;
    int result, len;
    XID tmp;
    XID *screen_values = NULL;
    Mask access_mode;

    len = client->req_len - bytes_to_int32(sizeof(xChangeWindowAttributesReq));
    if (Ones(stuff->valueMask) != len)
        return BadLength;

    result = dixLookupResourceByType((void **) &win, stuff->window,
                                     XRT_WINDOW, client, DixWriteAccess);
    if (result != Success)
        return result;

    if ((win->u.win.class == InputOnly) &&
        (stuff->valueMask & (~INPUTONLY_LEGAL_MASK)))
        return BadMatch;

    if ((Mask) stuff->valueMask & CWBackPixmap) {
        pback_offset = Ones((Mask) stuff->valueMask & (CWBackPixmap - 1));
        tmp = *((CARD32 *) &stuff[1] + pback_offset);
        if ((tmp != None) && (tmp != ParentRelative)) {
            result = dixLookupResourceByType((void **) &backPix, tmp,
                                             XRT_PIXMAP, client, DixReadAccess);
            if (result != Success)
                return result;
        }
    }
    if ((Mask) stuff->valueMask & CWBorderPixmap) {
        pbord_offset = Ones((Mask) stuff->valueMask & (CWBorderPixmap - 1));
        tmp = *((CARD32 *) &stuff[1] + pbord_offset);
        if (tmp != CopyFromParent) {
            result = dixLookupResourceByType((void **) &bordPix, tmp,
                                             XRT_PIXMAP, client, DixReadAccess);
            if (result != Success)
                return result;
        }
    }
    if ((Mask) stuff->valueMask & CWColormap) {
        cmap_offset = Ones((Mask) stuff->valueMask & (CWColormap - 1));
        tmp = *((CARD32 *) &stuff[1] + cmap_offset);
        if (tmp != CopyFromParent) {
            result = dixLookupResourceByType((void **) &cmap, tmp,
                                             XRT_COLORMAP, client,
                                             DixReadAccess);
            if (result != Success)
                return result;
        }
    }

    if (len) {
        screen_values = malloc((size_t)len * sizeof(*screen_values));
        if (!screen_values) {
            return BadAlloc;
        }
    }

    access_mode = (stuff->valueMask & CWEventMask) ? DixReceiveAccess : 0;
    access_mode |= (stuff->valueMask & ~CWEventMask) ? DixSetAttrAccess : 0;

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        WindowPtr pWin;

        result = dixLookupWindow(&pWin, win->info[walkScreenIdx].id,
                                 client, access_mode);
        if (result != Success)
            break;

        if (len) {
            memcpy(screen_values, &stuff[1],
                   (size_t)len * sizeof(*screen_values));
        }
        if (backPix) {
            screen_values[pback_offset] = backPix->info[walkScreenIdx].id;
        }
        if (bordPix) {
            screen_values[pbord_offset] = bordPix->info[walkScreenIdx].id;
        }
        if (cmap) {
            screen_values[cmap_offset] = cmap->info[walkScreenIdx].id;
        }

        result = ChangeWindowAttributes(pWin, stuff->valueMask,
                                        screen_values, client);
        if (result != Success)
            break;
    });

    free(screen_values);
    return result;
}

int
PanoramiXDestroyWindow(ClientPtr client)
{
    PanoramiXRes *win;
    int result;

    X_REQUEST_HEAD_STRUCT(xResourceReq);
    X_REQUEST_FIELD_CARD32(id);

    result = dixLookupResourceByType((void **) &win, stuff->id, XRT_WINDOW,
                                     client, DixDestroyAccess);
    if (result != Success)
        return result;

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        WindowPtr pWin;

        result = dixLookupWindow(&pWin, win->info[walkScreenIdx].id,
                                 client, DixDestroyAccess);
        if (result != Success)
            break;
        result = DoDestroyWindowReq(client, pWin);
        if (result != Success)
            break;
    });

    return result;
}

int
PanoramiXDestroySubwindows(ClientPtr client)
{
    PanoramiXRes *win;
    int result;

    X_REQUEST_HEAD_STRUCT(xResourceReq);
    X_REQUEST_FIELD_CARD32(id);

    result = dixLookupResourceByType((void **) &win, stuff->id, XRT_WINDOW,
                                     client, DixDestroyAccess);
    if (result != Success)
        return result;

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        WindowPtr pWin;

        result = dixLookupWindow(&pWin, win->info[walkScreenIdx].id,
                                 client, DixRemoveAccess);
        if (result != Success)
            break;
        result = DestroySubwindows(pWin, client);
        if (result != Success)
            break;
    });

    return result;
}

int
PanoramiXChangeSaveSet(ClientPtr client)
{
    PanoramiXRes *win;
    int result;

    X_REQUEST_HEAD_STRUCT(xChangeSaveSetReq);
    X_REQUEST_FIELD_CARD32(window);

    result = dixLookupResourceByType((void **) &win, stuff->window,
                                     XRT_WINDOW, client, DixReadAccess);
    if (result != Success)
        return result;

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        WindowPtr pWin;

        result = dixLookupWindow(&pWin, win->info[walkScreenIdx].id,
                                 client, DixManageAccess);
        if (result != Success)
            break;
        result = DoChangeSaveSetReq(client, pWin, stuff->mode);
        if (result != Success)
            break;
    });

    return result;
}

int
PanoramiXReparentWindow(ClientPtr client)
{
    PanoramiXRes *win, *parent;
    int result;

    X_REQUEST_HEAD_STRUCT(xReparentWindowReq);
    X_REQUEST_FIELD_CARD32(window);
    X_REQUEST_FIELD_CARD32(parent);
    X_REQUEST_FIELD_CARD16(x);
    X_REQUEST_FIELD_CARD16(y);

    result = dixLookupResourceByType((void **) &win, stuff->window,
                                     XRT_WINDOW, client, DixWriteAccess);
    if (result != Success)
        return result;

    result = dixLookupResourceByType((void **) &parent, stuff->parent,
                                     XRT_WINDOW, client, DixWriteAccess);
    if (result != Success)
        return result;

    ScreenPtr masterScreen = dixGetMasterScreen();
    Bool parentIsRoot = (stuff->parent == masterScreen->root->drawable.id)
                     || (stuff->parent == masterScreen->screensaver.wid);
    int x = stuff->x;
    int y = stuff->y;

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        int screen_x = parentIsRoot ? x - walkScreen->x : x;
        int screen_y = parentIsRoot ? y - walkScreen->y : y;

        result = DoReparentWindowReq(client, win->info[walkScreenIdx].id,
                                     parent->info[walkScreenIdx].id,
                                     screen_x, screen_y);
        if (result != Success)
            break;
    });

    return result;
}

int
PanoramiXMapWindow(ClientPtr client)
{
    PanoramiXRes *win;
    int result;

    X_REQUEST_HEAD_STRUCT(xResourceReq);
    X_REQUEST_FIELD_CARD32(id);

    result = dixLookupResourceByType((void **) &win, stuff->id,
                                     XRT_WINDOW, client, DixReadAccess);
    if (result != Success)
        return result;

    XINERAMA_FOR_EACH_SCREEN_FORWARD({
        WindowPtr pWin;

        result = dixLookupWindow(&pWin, win->info[walkScreenIdx].id,
                                 client, DixShowAccess);
        if (result != Success)
            break;
        MapWindow(pWin, client);
    });

    return result;
}

int
PanoramiXMapSubwindows(ClientPtr client)
{
    PanoramiXRes *win;
    int result;

    X_REQUEST_HEAD_STRUCT(xResourceReq);
    X_REQUEST_FIELD_CARD32(id);

    result = dixLookupResourceByType((void **) &win, stuff->id,
                                     XRT_WINDOW, client, DixReadAccess);
    if (result != Success)
        return result;

    XINERAMA_FOR_EACH_SCREEN_FORWARD({
        WindowPtr pWin;

        result = dixLookupWindow(&pWin, win->info[walkScreenIdx].id,
                                 client, DixListAccess);
        if (result != Success)
            break;
        MapSubwindows(pWin, client);
    });

    return result;
}

int
PanoramiXUnmapWindow(ClientPtr client)
{
    PanoramiXRes *win;
    int result;

    X_REQUEST_HEAD_STRUCT(xResourceReq);
    X_REQUEST_FIELD_CARD32(id);

    result = dixLookupResourceByType((void **) &win, stuff->id,
                                     XRT_WINDOW, client, DixReadAccess);
    if (result != Success)
        return result;

    XINERAMA_FOR_EACH_SCREEN_FORWARD({
        WindowPtr pWin;

        result = dixLookupWindow(&pWin, win->info[walkScreenIdx].id,
                                 client, DixHideAccess);
        if (result != Success)
            break;
        UnmapWindow(pWin, FALSE);
    });

    return result;
}

int
PanoramiXUnmapSubwindows(ClientPtr client)
{
    PanoramiXRes *win;
    int result;

    X_REQUEST_HEAD_STRUCT(xResourceReq);
    X_REQUEST_FIELD_CARD32(id);

    result = dixLookupResourceByType((void **) &win, stuff->id,
                                     XRT_WINDOW, client, DixReadAccess);
    if (result != Success)
        return result;

    XINERAMA_FOR_EACH_SCREEN_FORWARD({
        WindowPtr pWin;

        result = dixLookupWindow(&pWin, win->info[walkScreenIdx].id,
                                 client, DixListAccess);
        if (result != Success)
            break;
        UnmapSubwindows(pWin);
    });

    return result;
}

int
PanoramiXConfigureWindow(ClientPtr client)
{
    PanoramiXRes *win;
    PanoramiXRes *sib = NULL;
    WindowPtr masterWin;
    int result, len, sib_offset = 0, x = 0, y = 0;
    int x_offset = -1;
    int y_offset = -1;
    XID *screen_values = NULL;

    X_REQUEST_HEAD_AT_LEAST(xConfigureWindowReq);
    X_REQUEST_FIELD_CARD32(window);
    X_REQUEST_FIELD_CARD16(mask);
    X_REQUEST_REST_CARD32();

    len = client->req_len - bytes_to_int32(sizeof(xConfigureWindowReq));
    if (Ones(stuff->mask) != len)
        return BadLength;

    result = dixLookupResourceByType((void **) &masterWin, stuff->window,
                                     X11_RESTYPE_WINDOW, client, DixWriteAccess);
    if (result != Success)
        return result;

    result = dixLookupResourceByType((void **) &win, stuff->window,
                                     XRT_WINDOW, client, DixWriteAccess);
    if (result != Success)
        return result;

    if ((Mask) stuff->mask & CWSibling) {
        XID tmp;

        sib_offset = Ones((Mask) stuff->mask & (CWSibling - 1));
        if ((tmp = *((CARD32 *) &stuff[1] + sib_offset))) {
            result = dixLookupResourceByType((void **) &sib, tmp, XRT_WINDOW,
                                             client, DixReadAccess);
            if (result != Success)
                return result;
        }
    }

    ScreenPtr masterScreen = dixGetMasterScreen();

    if (masterWin->parent &&
        ((masterWin->parent == masterScreen->root) ||
         (masterWin->parent->drawable.id == masterScreen->screensaver.wid))) {
        if ((Mask) stuff->mask & CWX) {
            x_offset = Ones((Mask) stuff->mask & (CWX - 1));
            x = *((CARD32 *) &stuff[1] + x_offset);
        }
        if ((Mask) stuff->mask & CWY) {
            y_offset = Ones((Mask) stuff->mask & (CWY - 1));
            y = *((CARD32 *) &stuff[1] + y_offset);
        }
    }

    if (len) {
        screen_values = malloc((size_t)len * sizeof(*screen_values));
        if (!screen_values)
            return BadAlloc;
    }

    /* have to go forward or you get expose events before
       ConfigureNotify events */
    XINERAMA_FOR_EACH_SCREEN_FORWARD({
        WindowPtr pWin;

        result = dixLookupWindow(&pWin, win->info[walkScreenIdx].id, client,
                                 DixManageAccess | DixSetAttrAccess);
        if (result != Success)
            break;

        if (len) {
            memcpy(screen_values, &stuff[1],
                   (size_t)len * sizeof(*screen_values));
        }
        if (sib) {
            screen_values[sib_offset] = sib->info[walkScreenIdx].id;
        }
        if (x_offset >= 0) {
            screen_values[x_offset] = x - walkScreen->x;
        }
        if (y_offset >= 0) {
            screen_values[y_offset] = y - walkScreen->y;
        }
        result = ConfigureWindow(pWin, (Mask) stuff->mask, screen_values, client);
        if (result != Success)
            break;
    });

    free(screen_values);
    return result;
}

int
PanoramiXCirculateWindow(ClientPtr client)
{
    PanoramiXRes *win;
    int result;

    X_REQUEST_HEAD_STRUCT(xCirculateWindowReq);
    X_REQUEST_FIELD_CARD32(window);

    if ((stuff->direction != RaiseLowest) &&
        (stuff->direction != LowerHighest)) {
        client->errorValue = stuff->direction;
        return BadValue;
    }

    result = dixLookupResourceByType((void **) &win, stuff->window,
                                     XRT_WINDOW, client, DixWriteAccess);
    if (result != Success)
        return result;

    XINERAMA_FOR_EACH_SCREEN_FORWARD({
        WindowPtr pWin;

        result = dixLookupWindow(&pWin, win->info[walkScreenIdx].id, client,
                                 DixManageAccess);
        if (result != Success)
            break;
        CirculateWindow(pWin, (int) stuff->direction, client);
    });

    return result;
}

int
PanoramiXGetGeometry(ClientPtr client)
{
    DrawablePtr pDraw;

    X_REQUEST_HEAD_STRUCT(xResourceReq);
    X_REQUEST_FIELD_CARD32(id);

    X_CALL_CHECK_ERR(dixLookupDrawable(&pDraw, stuff->id, client, M_ANY, DixGetAttrAccess));

    ScreenPtr masterScreen = dixGetMasterScreen();

    xGetGeometryReply reply = {
        .root = masterScreen->root->drawable.id,
        .depth = pDraw->depth,
        .width = pDraw->width,
        .height = pDraw->height,
        .x = 0,
        .y = 0,
        .borderWidth = 0
    };

    if (stuff->id == reply.root) {
        reply.width = PanoramiXPixWidth;
        reply.height = PanoramiXPixHeight;
    }
    else if (WindowDrawable(pDraw->type)) {
        WindowPtr pWin = (WindowPtr) pDraw;

        reply.x = pWin->origin.x - wBorderWidth(pWin);
        reply.y = pWin->origin.y - wBorderWidth(pWin);
        if ((pWin->parent == masterScreen->root) ||
            (pWin->parent->drawable.id == masterScreen->screensaver.wid)) {
            reply.x += masterScreen->x;
            reply.y += masterScreen->y;
        }
        reply.borderWidth = pWin->borderWidth;
    }

    X_REPLY_FIELD_CARD32(root);
    X_REPLY_FIELD_CARD16(x);
    X_REPLY_FIELD_CARD16(y);
    X_REPLY_FIELD_CARD16(width);
    X_REPLY_FIELD_CARD16(height);
    X_REPLY_FIELD_CARD16(borderWidth);

    return X_SEND_REPLY_SIMPLE(client, reply);
}

int
PanoramiXTranslateCoords(ClientPtr client)
{
    INT16 x, y;

    X_REQUEST_HEAD_STRUCT(xTranslateCoordsReq);
    X_REQUEST_FIELD_CARD32(srcWid);
    X_REQUEST_FIELD_CARD32(dstWid);
    X_REQUEST_FIELD_CARD16(srcX);
    X_REQUEST_FIELD_CARD16(srcY);
    WindowPtr pWin, pDst;

    X_CALL_CHECK_ERR(dixLookupWindow(&pWin, stuff->srcWid, client, DixReadAccess));
    X_CALL_CHECK_ERR(dixLookupWindow(&pDst, stuff->dstWid, client, DixReadAccess));

    ScreenPtr masterScreen = dixGetMasterScreen();

    if ((pWin == masterScreen->root) ||
        (pWin->drawable.id == masterScreen->screensaver.wid)) {
        x = stuff->srcX - masterScreen->x;
        y = stuff->srcY - masterScreen->y;
    }
    else {
        x = pWin->drawable.x + stuff->srcX;
        y = pWin->drawable.y + stuff->srcY;
    }
    pWin = pDst->firstChild;

    XID child = None;
    while (pWin) {
        BoxRec box;

        if ((pWin->mapped) &&
            (x >= pWin->drawable.x - wBorderWidth(pWin)) &&
            (x < pWin->drawable.x + (int) pWin->drawable.width +
             wBorderWidth(pWin)) &&
            (y >= pWin->drawable.y - wBorderWidth(pWin)) &&
            (y < pWin->drawable.y + (int) pWin->drawable.height +
             wBorderWidth(pWin))
            /* When a window is shaped, a further check
             * is made to see if the point is inside
             * borderSize
             */
            && (!wBoundingShape(pWin) ||
                RegionContainsPoint(wBoundingShape(pWin),
                                    x - pWin->drawable.x,
                                    y - pWin->drawable.y, &box))
            ) {
            child = pWin->drawable.id;
            pWin = (WindowPtr) NULL;
        }
        else
            pWin = pWin->nextSib;
    }

    INT16 dstX = x - pDst->drawable.x;
    INT16 dstY = y - pDst->drawable.y;
    if ((pDst == masterScreen->root) ||
        (pDst->drawable.id == masterScreen->screensaver.wid)) {
        dstX += masterScreen->x;
        dstY += masterScreen->y;
    }

    xTranslateCoordsReply reply = {
        .sameScreen = xTrue,
        .dstX = dstX,
        .dstY = dstY,
        .child = child
    };

    X_REPLY_FIELD_CARD32(child);
    X_REPLY_FIELD_CARD16(dstX);
    X_REPLY_FIELD_CARD16(dstY);

    return X_SEND_REPLY_SIMPLE(client, reply);
}

int
PanoramiXCreatePixmap(ClientPtr client)
{
    PanoramiXRes *refDraw, *newPix;
    int result;

    X_REQUEST_HEAD_STRUCT(xCreatePixmapReq);
    X_REQUEST_FIELD_CARD32(pid);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD16(width);
    X_REQUEST_FIELD_CARD16(height);

    client->errorValue = stuff->pid;
    LEGAL_NEW_RESOURCE(stuff->pid, client);

    result = dixLookupResourceByClass((void **) &refDraw, stuff->drawable,
                                      XRC_DRAWABLE, client, DixReadAccess);
    if (result != Success)
        return (result == BadValue) ? BadDrawable : result;

    if (!(newPix = calloc(1, sizeof(PanoramiXRes))))
        return BadAlloc;

    newPix->type = XRT_PIXMAP;
    newPix->u.pix.shared = FALSE;
    panoramix_setup_ids(newPix, client, stuff->pid);

    int created = 0;
    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        result = DoCreatePixmapReq(client, newPix->info[walkScreenIdx].id,
                                   refDraw->info[walkScreenIdx].id,
                                   stuff->depth, stuff->width, stuff->height);
        if (result != Success) {
            break;
        }
        created++;
    });

    if (result != Success) {
        int remaining = created;

        XINERAMA_FOR_EACH_SCREEN_BACKWARD({
            if (remaining > 0) {
                FreeResource(newPix->info[walkScreenIdx].id, X11_RESTYPE_NONE);
                remaining--;
            }
        });
        free(newPix);
        return result;
    }
    if (!AddResource(newPix->info[0].id, XRT_PIXMAP, newPix)) {
        XINERAMA_FOR_EACH_SCREEN_BACKWARD({
            FreeResource(newPix->info[walkScreenIdx].id, X11_RESTYPE_NONE);
        });
        free(newPix);
        return BadAlloc;
    }

    return Success;
}

int
PanoramiXFreePixmap(ClientPtr client)
{
    PanoramiXRes *pix;
    int result;

    X_REQUEST_HEAD_STRUCT(xResourceReq);
    X_REQUEST_FIELD_CARD32(id);

    client->errorValue = stuff->id;

    result = dixLookupResourceByType((void **) &pix, stuff->id, XRT_PIXMAP,
                                     client, DixDestroyAccess);
    if (result != Success)
        return result;

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        PixmapPtr pMap;

        client->errorValue = pix->info[walkScreenIdx].id;
        result = dixLookupResourceByType((void **) &pMap,
                                         pix->info[walkScreenIdx].id,
                                         X11_RESTYPE_PIXMAP, client,
                                         DixDestroyAccess);
        if (result != Success)
            break;
        FreeResource(pix->info[walkScreenIdx].id, X11_RESTYPE_NONE);
    });

    return result;
}

int
PanoramiXCreateGC(ClientPtr client)
{
    PanoramiXRes *refDraw;
    PanoramiXRes *newGC;
    PanoramiXRes *stip = NULL;
    PanoramiXRes *tile = NULL;
    PanoramiXRes *clip = NULL;

    X_REQUEST_HEAD_AT_LEAST(xCreateGCReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_FIELD_CARD32(mask);
    X_REQUEST_REST_CARD32();
    int tile_offset = 0, stip_offset = 0, clip_offset = 0;
    int result, len;
    XID tmp;

    client->errorValue = stuff->gc;
    len = client->req_len - bytes_to_int32(sizeof(xCreateGCReq));
    if (Ones(stuff->mask) != len)
        return BadLength;

    result = dixLookupResourceByClass((void **) &refDraw, stuff->drawable,
                                      XRC_DRAWABLE, client, DixReadAccess);
    if (result != Success)
        return (result == BadValue) ? BadDrawable : result;

    if ((Mask) stuff->mask & GCTile) {
        tile_offset = Ones((Mask) stuff->mask & (GCTile - 1));
        if ((tmp = *((CARD32 *) &stuff[1] + tile_offset))) {
            result = dixLookupResourceByType((void **) &tile, tmp, XRT_PIXMAP,
                                             client, DixReadAccess);
            if (result != Success)
                return result;
        }
    }
    if ((Mask) stuff->mask & GCStipple) {
        stip_offset = Ones((Mask) stuff->mask & (GCStipple - 1));
        if ((tmp = *((CARD32 *) &stuff[1] + stip_offset))) {
            result = dixLookupResourceByType((void **) &stip, tmp, XRT_PIXMAP,
                                             client, DixReadAccess);
            if (result != Success)
                return result;
        }
    }
    if ((Mask) stuff->mask & GCClipMask) {
        clip_offset = Ones((Mask) stuff->mask & (GCClipMask - 1));
        if ((tmp = *((CARD32 *) &stuff[1] + clip_offset))) {
            result = dixLookupResourceByType((void **) &clip, tmp, XRT_PIXMAP,
                                             client, DixReadAccess);
            if (result != Success)
                return result;
        }
    }

    if (!(newGC = calloc(1, sizeof(PanoramiXRes))))
        return BadAlloc;

    XID *screen_values = NULL;
    if (len) {
        screen_values = malloc((size_t) len * sizeof(*screen_values));
        if (!screen_values) {
            free(newGC);
            return BadAlloc;
        }
    }

    newGC->type = XRT_GC;
    panoramix_setup_ids(newGC, client, stuff->gc);

    int created = 0;
    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        DrawablePtr pDraw;
        GCPtr pGC;
        XID gcid = newGC->info[walkScreenIdx].id;
        int error;

        client->errorValue = gcid;
        if (!LegalNewID(gcid, client)) {
            result = BadIDChoice;
            break;
        }
        result = dixLookupDrawable(&pDraw, refDraw->info[walkScreenIdx].id,
                                   client, 0, DixGetAttrAccess);
        if (result != Success)
            break;

        if (len) {
            memcpy(screen_values, &stuff[1],
                   (size_t) len * sizeof(*screen_values));
        }
        if (tile)
            screen_values[tile_offset] = tile->info[walkScreenIdx].id;
        if (stip)
            screen_values[stip_offset] = stip->info[walkScreenIdx].id;
        if (clip)
            screen_values[clip_offset] = clip->info[walkScreenIdx].id;

        pGC = CreateGC(pDraw, stuff->mask, screen_values, &error, gcid, client);
        if (error != Success) {
            result = error;
            break;
        }
        if (!AddResource(gcid, X11_RESTYPE_GC, pGC)) {
            FreeGC(pGC, gcid);
            result = BadAlloc;
            break;
        }
        created++;
    });

    free(screen_values);
    if (result != Success) {
        int remaining = created;

        XINERAMA_FOR_EACH_SCREEN_BACKWARD({
            if (remaining > 0) {
                FreeResource(newGC->info[walkScreenIdx].id, X11_RESTYPE_NONE);
                remaining--;
            }
        });
        free(newGC);
        return result;
    }
    if (!AddResource(newGC->info[0].id, XRT_GC, newGC)) {
        XINERAMA_FOR_EACH_SCREEN_BACKWARD({
            FreeResource(newGC->info[walkScreenIdx].id, X11_RESTYPE_NONE);
        });
        free(newGC);
        return BadAlloc;
    }

    return Success;
}

int
PanoramiXChangeGC(ClientPtr client)
{
    PanoramiXRes *gc;
    PanoramiXRes *stip = NULL;
    PanoramiXRes *tile = NULL;
    PanoramiXRes *clip = NULL;

    X_REQUEST_HEAD_AT_LEAST(xChangeGCReq);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_FIELD_CARD32(mask);
    X_REQUEST_REST_CARD32();

    int tile_offset = 0, stip_offset = 0, clip_offset = 0;
    int result, len;
    XID tmp;

    len = client->req_len - bytes_to_int32(sizeof(xChangeGCReq));
    if (Ones(stuff->mask) != len)
        return BadLength;

    result = dixLookupResourceByType((void **) &gc, stuff->gc, XRT_GC,
                                     client, DixReadAccess);
    if (result != Success)
        return result;

    if ((Mask) stuff->mask & GCTile) {
        tile_offset = Ones((Mask) stuff->mask & (GCTile - 1));
        if ((tmp = *((CARD32 *) &stuff[1] + tile_offset))) {
            result = dixLookupResourceByType((void **) &tile, tmp, XRT_PIXMAP,
                                             client, DixReadAccess);
            if (result != Success)
                return result;
        }
    }
    if ((Mask) stuff->mask & GCStipple) {
        stip_offset = Ones((Mask) stuff->mask & (GCStipple - 1));
        if ((tmp = *((CARD32 *) &stuff[1] + stip_offset))) {
            result = dixLookupResourceByType((void **) &stip, tmp, XRT_PIXMAP,
                                             client, DixReadAccess);
            if (result != Success)
                return result;
        }
    }
    if ((Mask) stuff->mask & GCClipMask) {
        clip_offset = Ones((Mask) stuff->mask & (GCClipMask - 1));
        if ((tmp = *((CARD32 *) &stuff[1] + clip_offset))) {
            result = dixLookupResourceByType((void **) &clip, tmp, XRT_PIXMAP,
                                             client, DixReadAccess);
            if (result != Success)
                return result;
        }
    }

    XID *screen_values = malloc((size_t)(len ? len : 1) * sizeof(*screen_values));
    if (!screen_values)
        return BadAlloc;

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        GCPtr pGC;

        result = dixLookupGC(&pGC, gc->info[walkScreenIdx].id, client,
                             DixSetAttrAccess);
        if (result != Success) {
            break;
        }

        if (len) {
            memcpy(screen_values, &stuff[1],
                   (size_t)len * sizeof(*screen_values));
        }
        if (tile) {
            screen_values[tile_offset] = tile->info[walkScreenIdx].id;
        }
        if (stip) {
            screen_values[stip_offset] = stip->info[walkScreenIdx].id;
        }
        if (clip) {
            screen_values[clip_offset] = clip->info[walkScreenIdx].id;
        }

        result = ChangeGCXIDs(client, pGC, stuff->mask,
                              (CARD32 *)screen_values);
        if (result != Success) {
            break;
        }
    });

    free(screen_values);
    return result;
}

int
PanoramiXCopyGC(ClientPtr client)
{
    PanoramiXRes *srcGC, *dstGC;
    int result;

    X_REQUEST_HEAD_STRUCT(xCopyGCReq);
    X_REQUEST_FIELD_CARD32(srcGC);
    X_REQUEST_FIELD_CARD32(dstGC);
    X_REQUEST_FIELD_CARD32(mask);

    result = dixLookupResourceByType((void **) &srcGC, stuff->srcGC, XRT_GC,
                                     client, DixReadAccess);
    if (result != Success)
        return result;

    result = dixLookupResourceByType((void **) &dstGC, stuff->dstGC, XRT_GC,
                                     client, DixWriteAccess);
    if (result != Success)
        return result;

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        GCPtr pSrcGC, pDstGC;

        result = dixLookupGC(&pSrcGC, srcGC->info[walkScreenIdx].id, client,
                             DixGetAttrAccess);
        if (result != Success) {
            break;
        }
        result = dixLookupGC(&pDstGC, dstGC->info[walkScreenIdx].id, client,
                             DixSetAttrAccess);
        if (result != Success) {
            break;
        }
        if ((pDstGC->pScreen != pSrcGC->pScreen) ||
            (pDstGC->depth != pSrcGC->depth)) {
            result = BadMatch;
            break;
        }
        if (stuff->mask & ~((CARD32) GCAllBits)) {
            client->errorValue = stuff->mask;
            result = BadValue;
            break;
        }
        result = CopyGC(pSrcGC, pDstGC, stuff->mask);
        if (result != Success) {
            break;
        }
    });

    return result;
}

int
PanoramiXSetDashes(ClientPtr client)
{
    PanoramiXRes *gc;
    int result;

    X_REQUEST_HEAD_AT_LEAST(xSetDashesReq);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_FIELD_CARD16(dashOffset);
    X_REQUEST_FIELD_CARD16(nDashes);

    REQUEST_FIXED_SIZE(xSetDashesReq, stuff->nDashes);
    if (stuff->nDashes == 0) {
        client->errorValue = 0;
        return BadValue;
    }

    result = dixLookupResourceByType((void **) &gc, stuff->gc, XRT_GC,
                                     client, DixWriteAccess);
    if (result != Success)
        return result;

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        GCPtr pGC;

        result = dixLookupGC(&pGC, gc->info[walkScreenIdx].id, client,
                             DixSetAttrAccess);
        if (result != Success) {
            break;
        }

        client->errorValue = 0;
        result = SetDashes(pGC, stuff->dashOffset, stuff->nDashes,
                           (unsigned char *) &stuff[1]);
        if (result != Success) {
            break;
        }
    });

    return result;
}

int
PanoramiXSetClipRectangles(ClientPtr client)
{
    PanoramiXRes *gc;
    int result;

    X_REQUEST_HEAD_AT_LEAST(xSetClipRectanglesReq);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_FIELD_CARD16(xOrigin);
    X_REQUEST_FIELD_CARD16(yOrigin);
    X_REQUEST_REST_CARD16();

    if ((stuff->ordering != Unsorted) && (stuff->ordering != YSorted) &&
        (stuff->ordering != YXSorted) && (stuff->ordering != YXBanded)) {
        client->errorValue = stuff->ordering;
        return BadValue;
    }

    result = dixLookupResourceByType((void **) &gc, stuff->gc, XRT_GC,
                                     client, DixWriteAccess);
    if (result != Success)
        return result;

    size_t nr = (client->req_len << 2) - sizeof(xSetClipRectanglesReq);
    if (nr & 4) {
        return BadLength;
    }
    nr >>= 3;

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        GCPtr pGC;

        result = dixLookupGC(&pGC, gc->info[walkScreenIdx].id, client,
                             DixSetAttrAccess);
        if (result != Success) {
            break;
        }
        result = SetClipRects(pGC, stuff->xOrigin, stuff->yOrigin, nr,
                              (xRectangle *) &stuff[1], stuff->ordering);
        if (result != Success) {
            break;
        }
    });

    return result;
}

int
PanoramiXFreeGC(ClientPtr client)
{
    PanoramiXRes *gc;
    int result;

    X_REQUEST_HEAD_STRUCT(xResourceReq);
    X_REQUEST_FIELD_CARD32(id);

    result = dixLookupResourceByType((void **) &gc, stuff->id, XRT_GC,
                                     client, DixDestroyAccess);
    if (result != Success)
        return result;

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        GCPtr pGC;

        result = dixLookupGC(&pGC, gc->info[walkScreenIdx].id, client,
                             DixDestroyAccess);
        if (result != Success)
            break;
        FreeResource(gc->info[walkScreenIdx].id, X11_RESTYPE_NONE);
    });

    return result;
}

int
PanoramiXClearToBackground(ClientPtr client)
{
    PanoramiXRes *win;
    int result;
    bool isRoot;

    X_REQUEST_HEAD_STRUCT(xClearAreaReq);
    X_REQUEST_FIELD_CARD32(window);
    X_REQUEST_FIELD_CARD16(x);
    X_REQUEST_FIELD_CARD16(y);
    X_REQUEST_FIELD_CARD16(width);
    X_REQUEST_FIELD_CARD16(height);

    result = dixLookupResourceByType((void **) &win, stuff->window, XRT_WINDOW,
                                     client, DixWriteAccess);
    if (result != Success)
        return result;

    isRoot = win->u.win.root;

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        WindowPtr pWin;
        INT16 x = stuff->x;
        INT16 y = stuff->y;

        result = dixLookupWindow(&pWin, win->info[walkScreenIdx].id, client,
                                 DixWriteAccess);
        if (result != Success) {
            break;
        }
        if (pWin->drawable.class == InputOnly) {
            client->errorValue = win->info[walkScreenIdx].id;
            result = BadMatch;
            break;
        }
        if ((stuff->exposures != xTrue) && (stuff->exposures != xFalse)) {
            client->errorValue = stuff->exposures;
            result = BadValue;
            break;
        }
        if (isRoot) {
            x -= walkScreen->x;
            y -= walkScreen->y;
        }
        (*pWin->drawable.pScreen->ClearToBackground)
            (pWin, x, y, stuff->width, stuff->height,
             (Bool) stuff->exposures);
        result = Success;
    });

    return result;
}

/*
    For Window to Pixmap copies you're screwed since each screen's
    pixmap will look like what it sees on its screen.  Unless the
    screens overlap and the window lies on each, the two copies
    will be out of sync.  To remedy this we do a GetImage and PutImage
    in place of the copy.  Doing this as a single Image isn't quite
    correct since it will include the obscured areas but we will
    have to fix this later. (MArk).
*/

int
PanoramiXCopyArea(ClientPtr client)
{
    int result, srcx, srcy, dstx, dsty, width, height;
    PanoramiXRes *gc, *src, *dst;
    bool srcIsRoot = FALSE;
    bool dstIsRoot = FALSE;
    bool srcShared, dstShared;

    X_REQUEST_HEAD_STRUCT(xCopyAreaReq);
    X_REQUEST_FIELD_CARD32(srcDrawable);
    X_REQUEST_FIELD_CARD32(dstDrawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_FIELD_CARD16(srcX);
    X_REQUEST_FIELD_CARD16(srcY);
    X_REQUEST_FIELD_CARD16(dstX);
    X_REQUEST_FIELD_CARD16(dstY);
    X_REQUEST_FIELD_CARD16(width);
    X_REQUEST_FIELD_CARD16(height);

    result = dixLookupResourceByClass((void **) &src, stuff->srcDrawable,
                                      XRC_DRAWABLE, client, DixReadAccess);
    if (result != Success)
        return (result == BadValue) ? BadDrawable : result;

    srcShared = IS_SHARED_PIXMAP(src);

    result = dixLookupResourceByClass((void **) &dst, stuff->dstDrawable,
                                      XRC_DRAWABLE, client, DixWriteAccess);
    if (result != Success)
        return (result == BadValue) ? BadDrawable : result;

    dstShared = IS_SHARED_PIXMAP(dst);

    if (dstShared && srcShared)
        return DoCopyAreaReq(client, stuff->srcDrawable, stuff->dstDrawable,
                             stuff->gc, stuff->srcX, stuff->srcY, stuff->width,
                             stuff->height, stuff->dstX, stuff->dstY);

    result = dixLookupResourceByType((void **) &gc, stuff->gc, XRT_GC,
                                     client, DixReadAccess);
    if (result != Success)
        return result;

    if ((dst->type == XRT_WINDOW) && dst->u.win.root)
        dstIsRoot = TRUE;
    if ((src->type == XRT_WINDOW) && src->u.win.root)
        srcIsRoot = TRUE;

    srcx = stuff->srcX;
    srcy = stuff->srcY;
    dstx = stuff->dstX;
    dsty = stuff->dstY;
    width = stuff->width;
    height = stuff->height;
    if ((dst->type == XRT_PIXMAP) && (src->type == XRT_WINDOW)) {
        DrawablePtr drawables[MAXSCREENS];
        DrawablePtr pDst;
        GCPtr pGC = NULL;
        char *data;
        int pitch;

        XINERAMA_FOR_EACH_SCREEN_BACKWARD({
            X_CALL_CHECK_ERR(dixLookupDrawable(drawables + walkScreenIdx, src->info[walkScreenIdx].id, client, 0,
                                   DixGetAttrAccess));
            drawables[walkScreenIdx]->pScreen->SourceValidate(drawables[walkScreenIdx], 0, 0,
                                                  drawables[walkScreenIdx]->width,
                                                  drawables[walkScreenIdx]->height,
                                                  IncludeInferiors);
        });

        pitch = PixmapBytePad(width, drawables[0]->depth);
        if (!(data = calloc(height, pitch)))
            return BadAlloc;

        XineramaGetImageData(drawables, srcx, srcy, width, height, ZPixmap, ~0,
                             data, pitch, srcIsRoot);

        XINERAMA_FOR_EACH_SCREEN_BACKWARD({
            stuff->gc = gc->info[walkScreenIdx].id;
            VALIDATE_DRAWABLE_AND_GC(dst->info[walkScreenIdx].id, pDst, DixWriteAccess);
            if (drawables[0]->depth != pDst->depth) {
                client->errorValue = stuff->dstDrawable;
                free(data);
                return BadMatch;
            }

            (*pGC->ops->PutImage) (pDst, pGC, pDst->depth, dstx, dsty,
                                   width, height, 0, ZPixmap, data);
            if (dstShared)
                break;
        });
        free(data);

        if (pGC && pGC->graphicsExposures) {
            RegionRec rgn;
            int dx, dy;
            BoxRec sourceBox;

            dx = drawables[0]->x;
            dy = drawables[0]->y;
            if (srcIsRoot) {
                ScreenPtr masterScreen = dixGetMasterScreen();
                dx += masterScreen->x;
                dy += masterScreen->y;
            }

            sourceBox.x1 = MIN(srcx + dx, 0);
            sourceBox.y1 = MIN(srcy + dy, 0);
            sourceBox.x2 = MAX(sourceBox.x1 + width, 32767);
            sourceBox.y2 = MAX(sourceBox.y1 + height, 32767);

            RegionInit(&rgn, &sourceBox, 1);

            /* subtract the (screen-space) clips of the source drawables */
            XINERAMA_FOR_EACH_SCREEN_BACKWARD({
                RegionPtr sd;

                if (pGC->subWindowMode == IncludeInferiors)
                    sd = NotClippedByChildren((WindowPtr)drawables[walkScreenIdx]);
                else
                    sd = &((WindowPtr)drawables[walkScreenIdx])->clipList;

                if (srcIsRoot)
                    RegionTranslate(&rgn, -walkScreen->x, -walkScreen->y);

                RegionSubtract(&rgn, &rgn, sd);

                if (srcIsRoot)
                    RegionTranslate(&rgn, walkScreen->x, walkScreen->y);

                if (pGC->subWindowMode == IncludeInferiors)
                    RegionDestroy(sd);
            });

            /* -dx/-dy to get back to dest-relative, plus request offsets */
            RegionTranslate(&rgn, -dx + dstx, -dy + dsty);

            /* intersect with gc clip; just one screen is fine because pixmap */
            RegionIntersect(&rgn, &rgn, pGC->pCompositeClip);

            /* and expose */
            SendGraphicsExpose(client, &rgn, dst->info[0].id, X_CopyArea, 0);
            RegionUninit(&rgn);
        }
    }
    else {
        DrawablePtr pDst = NULL, pSrc = NULL;
        GCPtr pGC = NULL;
        RegionRec totalReg;

        RegionNull(&totalReg);

        XINERAMA_FOR_EACH_SCREEN_BACKWARD({
            RegionPtr pRgn;

            stuff->dstDrawable = dst->info[walkScreenIdx].id;
            stuff->srcDrawable = src->info[walkScreenIdx].id;
            stuff->gc = gc->info[walkScreenIdx].id;
            if (srcIsRoot) {
                stuff->srcX = srcx - walkScreen->x;
                stuff->srcY = srcy - walkScreen->y;
            }
            if (dstIsRoot) {
                stuff->dstX = dstx - walkScreen->x;
                stuff->dstY = dsty - walkScreen->y;
            }

            VALIDATE_DRAWABLE_AND_GC(stuff->dstDrawable, pDst, DixWriteAccess);

            if (stuff->dstDrawable != stuff->srcDrawable) {
                X_CALL_CHECK_ERR(dixLookupDrawable(&pSrc, stuff->srcDrawable, client, 0,
                                           DixReadAccess));
                if ((pDst->pScreen != pSrc->pScreen) ||
                    (pDst->depth != pSrc->depth)) {
                    client->errorValue = stuff->dstDrawable;
                    return BadMatch;
                }
            }
            else
                pSrc = pDst;

            pRgn = (*pGC->ops->CopyArea) (pSrc, pDst, pGC,
                                          stuff->srcX, stuff->srcY,
                                          stuff->width, stuff->height,
                                          stuff->dstX, stuff->dstY);
            if (pGC->graphicsExposures && pRgn) {
                if (srcIsRoot) {
                    RegionTranslate(pRgn, walkScreen->x, walkScreen->y);
                }
                RegionAppend(&totalReg, pRgn);
                RegionDestroy(pRgn);
            }

            if (dstShared)
                break;
        });

        if (pGC->graphicsExposures) {
            Bool overlap;

            RegionValidate(&totalReg, &overlap);
            SendGraphicsExpose(client, &totalReg, stuff->dstDrawable,
                               X_CopyArea, 0);
            RegionUninit(&totalReg);
        }
    }

    return Success;
}

int
PanoramiXCopyPlane(ClientPtr client)
{
    int srcx, srcy, dstx, dsty;
    PanoramiXRes *gc, *src, *dst;
    bool srcIsRoot = FALSE;
    bool dstIsRoot = FALSE;
    bool srcShared, dstShared;
    DrawablePtr psrcDraw, pdstDraw = NULL;
    GCPtr pGC = NULL;
    RegionRec totalReg;

    X_REQUEST_HEAD_STRUCT(xCopyPlaneReq);
    X_REQUEST_FIELD_CARD32(srcDrawable);
    X_REQUEST_FIELD_CARD32(dstDrawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_FIELD_CARD16(srcX);
    X_REQUEST_FIELD_CARD16(srcY);
    X_REQUEST_FIELD_CARD16(dstX);
    X_REQUEST_FIELD_CARD16(dstY);
    X_REQUEST_FIELD_CARD16(width);
    X_REQUEST_FIELD_CARD16(height);
    X_REQUEST_FIELD_CARD32(bitPlane);

    int rc = dixLookupResourceByClass((void **) &src, stuff->srcDrawable,
                                      XRC_DRAWABLE, client, DixReadAccess);
    if (rc != Success)
        return (rc == BadValue) ? BadDrawable : rc;

    srcShared = IS_SHARED_PIXMAP(src);

    rc = dixLookupResourceByClass((void **) &dst, stuff->dstDrawable,
                                  XRC_DRAWABLE, client, DixWriteAccess);
    if (rc != Success)
        return (rc == BadValue) ? BadDrawable : rc;

    dstShared = IS_SHARED_PIXMAP(dst);

    if (dstShared && srcShared)
        return DoCopyPlaneReq(client, stuff->srcDrawable, stuff->dstDrawable,
                              stuff->gc, stuff->srcX, stuff->srcY, stuff->width,
                              stuff->height, stuff->dstX, stuff->dstY,
                              stuff->bitPlane);

    X_CALL_CHECK_ERR(dixLookupResourceByType((void **) &gc, stuff->gc, XRT_GC,
                                 client, DixReadAccess));

    if ((dst->type == XRT_WINDOW) && dst->u.win.root)
        dstIsRoot = TRUE;
    if ((src->type == XRT_WINDOW) && src->u.win.root)
        srcIsRoot = TRUE;

    srcx = stuff->srcX;
    srcy = stuff->srcY;
    dstx = stuff->dstX;
    dsty = stuff->dstY;

    RegionNull(&totalReg);

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        RegionPtr pRgn;

        stuff->dstDrawable = dst->info[walkScreenIdx].id;
        stuff->srcDrawable = src->info[walkScreenIdx].id;
        stuff->gc = gc->info[walkScreenIdx].id;
        if (srcIsRoot) {
            stuff->srcX = srcx - walkScreen->x;
            stuff->srcY = srcy - walkScreen->y;
        }
        if (dstIsRoot) {
            stuff->dstX = dstx - walkScreen->x;
            stuff->dstY = dsty - walkScreen->y;
        }

        VALIDATE_DRAWABLE_AND_GC(stuff->dstDrawable, pdstDraw, DixWriteAccess);
        if (stuff->dstDrawable != stuff->srcDrawable) {
            X_CALL_CHECK_ERR(dixLookupDrawable(&psrcDraw, stuff->srcDrawable, client, 0,
                                   DixReadAccess));
            if (pdstDraw->pScreen != psrcDraw->pScreen) {
                client->errorValue = stuff->dstDrawable;
                return BadMatch;
            }
        }
        else
            psrcDraw = pdstDraw;

        if (stuff->bitPlane == 0 || (stuff->bitPlane & (stuff->bitPlane - 1)) ||
            (stuff->bitPlane > (1L << (psrcDraw->depth - 1)))) {
            client->errorValue = stuff->bitPlane;
            return BadValue;
        }

        pRgn = (*pGC->ops->CopyPlane) (psrcDraw, pdstDraw, pGC,
                                       stuff->srcX, stuff->srcY,
                                       stuff->width, stuff->height,
                                       stuff->dstX, stuff->dstY,
                                       stuff->bitPlane);
        if (pGC->graphicsExposures && pRgn) {
            RegionAppend(&totalReg, pRgn);
            RegionDestroy(pRgn);
        }

        if (dstShared)
            break;
    });

    if (pGC->graphicsExposures) {
        Bool overlap;

        RegionValidate(&totalReg, &overlap);
        SendGraphicsExpose(client, &totalReg, stuff->dstDrawable,
                           X_CopyPlane, 0);
        RegionUninit(&totalReg);
    }

    return Success;
}

int
PanoramiXPolyPoint(ClientPtr client)
{
    PanoramiXRes *gc, *draw;
    int result, npoint;
    bool isRoot;

    X_REQUEST_HEAD_AT_LEAST(xPolyPointReq);

    result = dixLookupResourceByClass((void **) &draw, stuff->drawable,
                                      XRC_DRAWABLE, client, DixWriteAccess);
    if (result != Success)
        return (result == BadValue) ? BadDrawable : result;

    if (IS_SHARED_PIXMAP(draw))
        return (*SavedProcVector[X_PolyPoint]) (client);

    result = dixLookupResourceByType((void **) &gc, stuff->gc, XRT_GC,
                                     client, DixReadAccess);
    if (result != Success)
        return result;

    isRoot = (draw->type == XRT_WINDOW) && draw->u.win.root;
    npoint = bytes_to_int32((client->req_len << 2) - sizeof(xPolyPointReq));
    if (npoint > 0) {
        xPoint *origPts = calloc(npoint, sizeof(xPoint));
        if (!origPts)
            return BadAlloc;

        memcpy((char *) origPts, (char *) &stuff[1], npoint * sizeof(xPoint));

        XINERAMA_FOR_EACH_SCREEN_FORWARD({
            if (walkScreenIdx)
                memcpy(&stuff[1], origPts, npoint * sizeof(xPoint));

            if (isRoot) {
                int x_off = walkScreen->x;
                int y_off = walkScreen->y;

                if (x_off || y_off) {
                    xPoint *pnts = (xPoint *) &stuff[1];
                    int i =
                        (stuff->coordMode == CoordModePrevious) ? 1 : npoint;

                    while (i--) {
                        pnts->x -= x_off;
                        pnts->y -= y_off;
                        pnts++;
                    }
                }
            }

            stuff->drawable = draw->info[walkScreenIdx].id;
            stuff->gc = gc->info[walkScreenIdx].id;
            result = (*SavedProcVector[X_PolyPoint]) (client);
            if (result != Success)
                break;
        });

        free(origPts);
        return result;
    }
    else
        return Success;
}

int
PanoramiXPolyLine(ClientPtr client)
{
    PanoramiXRes *gc, *draw;
    int result, npoint;
    bool isRoot;

    X_REQUEST_HEAD_AT_LEAST(xPolyLineReq);

    result = dixLookupResourceByClass((void **) &draw, stuff->drawable,
                                      XRC_DRAWABLE, client, DixWriteAccess);
    if (result != Success)
        return (result == BadValue) ? BadDrawable : result;

    if (IS_SHARED_PIXMAP(draw))
        return (*SavedProcVector[X_PolyLine]) (client);

    result = dixLookupResourceByType((void **) &gc, stuff->gc, XRT_GC,
                                     client, DixReadAccess);
    if (result != Success)
        return result;

    isRoot = IS_ROOT_DRAWABLE(draw);
    npoint = bytes_to_int32((client->req_len << 2) - sizeof(xPolyLineReq));
    if (npoint > 0) {
        xPoint *origPts = calloc(npoint, sizeof(xPoint));
        if (!origPts)
            return BadAlloc;
        memcpy((char *) origPts, (char *) &stuff[1], npoint * sizeof(xPoint));

        XINERAMA_FOR_EACH_SCREEN_FORWARD({
            if (walkScreenIdx)
                memcpy(&stuff[1], origPts, npoint * sizeof(xPoint));

            if (isRoot) {
                int x_off = walkScreen->x;
                int y_off = walkScreen->y;

                if (x_off || y_off) {
                    xPoint *pnts = (xPoint *) &stuff[1];
                    int i =
                        (stuff->coordMode == CoordModePrevious) ? 1 : npoint;

                    while (i--) {
                        pnts->x -= x_off;
                        pnts->y -= y_off;
                        pnts++;
                    }
                }
            }

            stuff->drawable = draw->info[walkScreenIdx].id;
            stuff->gc = gc->info[walkScreenIdx].id;
            result = (*SavedProcVector[X_PolyLine]) (client);
            if (result != Success)
                break;
        });

        free(origPts);
        return result;
    }
    else
        return Success;
}

int PanoramiXPolySegment(ClientPtr client)
{
    PanoramiXRes *gc, *draw;
    bool isRoot;
    int result;

    X_REQUEST_HEAD_AT_LEAST(xPolySegmentReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_REST_CARD16();

    result = dixLookupResourceByClass((void **) &draw, stuff->drawable,
                                      XRC_DRAWABLE, client, DixWriteAccess);
    if (result != Success)
        return (result == BadValue) ? BadDrawable : result;

    int nsegs = ((client->req_len << 2) - sizeof(xPolySegmentReq)) >> 3;
    xSegment *segs = (xSegment *) &stuff[1];
    if (IS_SHARED_PIXMAP(draw))
        return DoPolySegmentReq(client, stuff->drawable, stuff->gc, nsegs,
                                segs);

    result = dixLookupResourceByType((void **) &gc, stuff->gc, XRT_GC,
                                     client, DixReadAccess);
    if (result != Success)
        return result;
    if (((client->req_len << 2) - sizeof(xPolySegmentReq)) & 4)
        return BadLength;
    if (!nsegs)
        return Success;

    xSegment *origSegs = malloc((size_t) nsegs * sizeof(*origSegs));
    if (!origSegs)
        return BadAlloc;
    memcpy(origSegs, segs, (size_t) nsegs * sizeof(*origSegs));
    isRoot = IS_ROOT_DRAWABLE(draw);

    XINERAMA_FOR_EACH_SCREEN_FORWARD({
        if (walkScreenIdx)
            memcpy(segs, origSegs, (size_t) nsegs * sizeof(*origSegs));
        if (isRoot) {
            for (int i = 0; i < nsegs; i++) {
                segs[i].x1 -= walkScreen->x;
                segs[i].x2 -= walkScreen->x;
                segs[i].y1 -= walkScreen->y;
                segs[i].y2 -= walkScreen->y;
            }
        }
        result = DoPolySegmentReq(client, draw->info[walkScreenIdx].id,
                                  gc->info[walkScreenIdx].id, nsegs, segs);
        if (result != Success)
            break;
    });

    free(origSegs);
    return result;
}

int PanoramiXPolyRectangle(ClientPtr client)
{
    PanoramiXRes *gc, *draw;
    bool isRoot;
    int result;

    X_REQUEST_HEAD_AT_LEAST(xPolyRectangleReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_REST_CARD16();

    result = dixLookupResourceByClass((void **) &draw, stuff->drawable,
                                      XRC_DRAWABLE, client, DixWriteAccess);
    if (result != Success)
        return (result == BadValue) ? BadDrawable : result;

    int nrects = ((client->req_len << 2) - sizeof(xPolyRectangleReq)) >> 3;
    xRectangle *rects = (xRectangle *) &stuff[1];
    if (IS_SHARED_PIXMAP(draw))
        return DoPolyRectangleReq(client, stuff->drawable, stuff->gc, nrects,
                                  rects);

    result = dixLookupResourceByType((void **) &gc, stuff->gc, XRT_GC,
                                     client, DixReadAccess);
    if (result != Success)
        return result;
    if (((client->req_len << 2) - sizeof(xPolyRectangleReq)) & 4)
        return BadLength;
    if (!nrects)
        return Success;

    xRectangle *origRects = malloc((size_t) nrects * sizeof(*origRects));
    if (!origRects)
        return BadAlloc;
    memcpy(origRects, rects, (size_t) nrects * sizeof(*origRects));
    isRoot = IS_ROOT_DRAWABLE(draw);

    XINERAMA_FOR_EACH_SCREEN_FORWARD({
        if (walkScreenIdx)
            memcpy(rects, origRects, (size_t) nrects * sizeof(*origRects));
        if (isRoot) {
            for (int i = 0; i < nrects; i++) {
                rects[i].x -= walkScreen->x;
                rects[i].y -= walkScreen->y;
            }
        }
        result = DoPolyRectangleReq(client, draw->info[walkScreenIdx].id,
                                    gc->info[walkScreenIdx].id, nrects, rects);
        if (result != Success)
            break;
    });

    free(origRects);
    return result;
}

int PanoramiXPolyArc(ClientPtr client)
{
    PanoramiXRes *gc, *draw;
    bool isRoot;
    int result;

    X_REQUEST_HEAD_AT_LEAST(xPolyArcReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_REST_CARD16();

    result = dixLookupResourceByClass((void **) &draw, stuff->drawable,
                                      XRC_DRAWABLE, client, DixWriteAccess);
    if (result != Success)
        return (result == BadValue) ? BadDrawable : result;

    int narcs = ((client->req_len << 2) - sizeof(xPolyArcReq)) / sizeof(xArc);
    xArc *arcs = (xArc *) &stuff[1];
    if (IS_SHARED_PIXMAP(draw))
        return DoPolyArcReq(client, stuff->drawable, stuff->gc, narcs, arcs);

    result = dixLookupResourceByType((void **) &gc, stuff->gc, XRT_GC,
                                     client, DixReadAccess);
    if (result != Success)
        return result;
    if (((client->req_len << 2) - sizeof(xPolyArcReq)) % sizeof(xArc))
        return BadLength;
    if (!narcs)
        return Success;

    xArc *origArcs = malloc((size_t) narcs * sizeof(*origArcs));
    if (!origArcs)
        return BadAlloc;
    memcpy(origArcs, arcs, (size_t) narcs * sizeof(*origArcs));
    isRoot = IS_ROOT_DRAWABLE(draw);

    XINERAMA_FOR_EACH_SCREEN_FORWARD({
        if (walkScreenIdx)
            memcpy(arcs, origArcs, (size_t) narcs * sizeof(*origArcs));
        if (isRoot) {
            for (int i = 0; i < narcs; i++) {
                arcs[i].x -= walkScreen->x;
                arcs[i].y -= walkScreen->y;
            }
        }
        result = DoPolyArcReq(client, draw->info[walkScreenIdx].id,
                              gc->info[walkScreenIdx].id, narcs, arcs);
        if (result != Success)
            break;
    });

    free(origArcs);
    return result;
}

int PanoramiXFillPoly(ClientPtr client)
{
    PanoramiXRes *gc, *draw;
    bool isRoot;
    int result;

    X_REQUEST_HEAD_AT_LEAST(xFillPolyReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_REST_CARD16();

    result = dixLookupResourceByClass((void **) &draw, stuff->drawable,
                                      XRC_DRAWABLE, client, DixWriteAccess);
    if (result != Success)
        return (result == BadValue) ? BadDrawable : result;

    int count = bytes_to_int32((client->req_len << 2) - sizeof(xFillPolyReq));
    xPoint *points = (xPoint *) &stuff[1];
    if (IS_SHARED_PIXMAP(draw))
        return DoFillPolyReq(client, stuff->drawable, stuff->gc, stuff->shape,
                             stuff->coordMode, count, points);

    result = dixLookupResourceByType((void **) &gc, stuff->gc, XRT_GC,
                                     client, DixReadAccess);
    if (result != Success)
        return result;
    if (!count)
        return Success;

    xPoint *origPoints = malloc((size_t) count * sizeof(*origPoints));
    if (!origPoints)
        return BadAlloc;
    memcpy(origPoints, points, (size_t) count * sizeof(*origPoints));
    isRoot = IS_ROOT_DRAWABLE(draw);

    XINERAMA_FOR_EACH_SCREEN_FORWARD({
        if (walkScreenIdx)
            memcpy(points, origPoints, (size_t) count * sizeof(*origPoints));
        if (isRoot) {
            int npoints = (stuff->coordMode == CoordModePrevious) ? 1 : count;
            for (int i = 0; i < npoints; i++) {
                points[i].x -= walkScreen->x;
                points[i].y -= walkScreen->y;
            }
        }
        result = DoFillPolyReq(client, draw->info[walkScreenIdx].id,
                               gc->info[walkScreenIdx].id, stuff->shape,
                               stuff->coordMode, count, points);
        if (result != Success)
            break;
    });

    free(origPoints);
    return result;
}

int
PanoramiXPolyFillRectangle(ClientPtr client)
{
    int result, things, i;
    PanoramiXRes *gc, *draw;
    bool isRoot;

    X_REQUEST_HEAD_AT_LEAST(xPolyFillRectangleReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_REST_CARD16();

    things = (client->req_len << 2) - sizeof(xPolyFillRectangleReq);
    if (things & 4)
        return BadLength;
    things >>= 3;

    result = dixLookupResourceByClass((void **) &draw, stuff->drawable,
                                      XRC_DRAWABLE, client, DixWriteAccess);
    if (result != Success)
        return (result == BadValue) ? BadDrawable : result;

    if (IS_SHARED_PIXMAP(draw))
        return DoPolyFillRectangleReq(client, stuff->drawable, stuff->gc,
                                      things, (xRectangle *) &stuff[1]);

    result = dixLookupResourceByType((void **) &gc, stuff->gc, XRT_GC,
                                     client, DixReadAccess);
    if (result != Success)
        return result;

    isRoot = IS_ROOT_DRAWABLE(draw);

    if (things > 0) {
        xRectangle *origRects = calloc(things, sizeof(xRectangle));
        if (!origRects)
            return BadAlloc;
        memcpy((char *) origRects, (char *) &stuff[1],
               things * sizeof(xRectangle));

        XINERAMA_FOR_EACH_SCREEN_FORWARD({
            if (walkScreenIdx) /* skip screen #0 */
                memcpy(&stuff[1], origRects, things * sizeof(xRectangle));

            if (isRoot) {
                int x_off = walkScreen->x;
                int y_off = walkScreen->y;

                if (x_off || y_off) {
                    xRectangle *rects = (xRectangle *) &stuff[1];

                    for (i = things; i--; rects++) {
                        rects->x -= x_off;
                        rects->y -= y_off;
                    }
                }
            }

            result = DoPolyFillRectangleReq(client,
                                            draw->info[walkScreenIdx].id,
                                            gc->info[walkScreenIdx].id,
                                            things, (xRectangle *) &stuff[1]);
            if (result != Success)
                break;
        });

        free(origRects);
        return result;
    }
    else
        return Success;
}

int PanoramiXPolyFillArc(ClientPtr client)
{
    PanoramiXRes *gc, *draw;
    bool isRoot;
    int result;

    X_REQUEST_HEAD_AT_LEAST(xPolyFillArcReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_REST_CARD16();

    result = dixLookupResourceByClass((void **) &draw, stuff->drawable,
                                      XRC_DRAWABLE, client, DixWriteAccess);
    if (result != Success)
        return (result == BadValue) ? BadDrawable : result;

    int narcs = ((client->req_len << 2) - sizeof(xPolyFillArcReq)) / sizeof(xArc);
    xArc *arcs = (xArc *) &stuff[1];
    if (IS_SHARED_PIXMAP(draw))
        return DoPolyFillArcReq(client, stuff->drawable, stuff->gc, narcs,
                                arcs);

    result = dixLookupResourceByType((void **) &gc, stuff->gc, XRT_GC,
                                     client, DixReadAccess);
    if (result != Success)
        return result;
    if (((client->req_len << 2) - sizeof(xPolyFillArcReq)) % sizeof(xArc))
        return BadLength;
    if (!narcs)
        return Success;

    xArc *origArcs = malloc((size_t) narcs * sizeof(*origArcs));
    if (!origArcs)
        return BadAlloc;
    memcpy(origArcs, arcs, (size_t) narcs * sizeof(*origArcs));
    isRoot = IS_ROOT_DRAWABLE(draw);

    XINERAMA_FOR_EACH_SCREEN_FORWARD({
        if (walkScreenIdx)
            memcpy(arcs, origArcs, (size_t) narcs * sizeof(*origArcs));
        if (isRoot) {
            for (int i = 0; i < narcs; i++) {
                arcs[i].x -= walkScreen->x;
                arcs[i].y -= walkScreen->y;
            }
        }
        result = DoPolyFillArcReq(client, draw->info[walkScreenIdx].id,
                                  gc->info[walkScreenIdx].id, narcs, arcs);
        if (result != Success)
            break;
    });

    free(origArcs);
    return result;
}

int
PanoramiXPutImage(ClientPtr client)
{
    PanoramiXRes *gc, *draw;
    bool isRoot;
    int result, orig_x, orig_y;

    X_REQUEST_HEAD_AT_LEAST(xPutImageReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_FIELD_CARD16(width);
    X_REQUEST_FIELD_CARD16(height);
    X_REQUEST_FIELD_CARD16(dstX);
    X_REQUEST_FIELD_CARD16(dstY);

    result = dixLookupResourceByClass((void **) &draw, stuff->drawable,
                                      XRC_DRAWABLE, client, DixWriteAccess);
    if (result != Success)
        return (result == BadValue) ? BadDrawable : result;

    if (IS_SHARED_PIXMAP(draw))
        return DoPutImageReq(client, stuff->drawable, stuff->gc, stuff->depth,
                             stuff->dstX, stuff->dstY, stuff->width,
                             stuff->height, stuff->leftPad, stuff->format,
                             (char *) &stuff[1]);

    result = dixLookupResourceByType((void **) &gc, stuff->gc, XRT_GC,
                                     client, DixReadAccess);
    if (result != Success)
        return result;

    isRoot = IS_ROOT_DRAWABLE(draw);

    orig_x = stuff->dstX;
    orig_y = stuff->dstY;

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        if (isRoot) {
            stuff->dstX = orig_x - walkScreen->x;
            stuff->dstY = orig_y - walkScreen->y;
        }
        stuff->drawable = draw->info[walkScreenIdx].id;
        stuff->gc = gc->info[walkScreenIdx].id;
        result = DoPutImageReq(client, stuff->drawable, stuff->gc,
                               stuff->depth, stuff->dstX, stuff->dstY,
                               stuff->width, stuff->height, stuff->leftPad,
                               stuff->format, (char *) &stuff[1]);
        if (result != Success)
            break;
    });

    return result;
}

int
PanoramiXGetImage(ClientPtr client)
{
    DrawablePtr drawables[MAXSCREENS];
    DrawablePtr pDraw;
    PanoramiXRes *draw;
    bool isRoot;
    int x, y, w, h, format;
    Mask plane = 0, planemask;
    int linesDone, nlines, linesPerBuf;

    X_REQUEST_HEAD_STRUCT(xGetImageReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD16(x);
    X_REQUEST_FIELD_CARD16(y);
    X_REQUEST_FIELD_CARD16(width);
    X_REQUEST_FIELD_CARD16(height);
    X_REQUEST_FIELD_CARD32(planeMask);

    if ((stuff->format != XYPixmap) && (stuff->format != ZPixmap)) {
        client->errorValue = stuff->format;
        return BadValue;
    }

    int rc = dixLookupResourceByClass((void **) &draw, stuff->drawable,
                                      XRC_DRAWABLE, client, DixReadAccess);
    if (rc != Success)
        return (rc == BadValue) ? BadDrawable : rc;

    if (draw->type == XRT_PIXMAP)
        return DoGetImage(client, stuff->format, stuff->drawable,
                          stuff->x, stuff->y, stuff->width, stuff->height,
                          stuff->planeMask);

    X_CALL_CHECK_ERR(dixLookupDrawable(&pDraw, stuff->drawable, client, 0, DixReadAccess));

    if (!((WindowPtr) pDraw)->realized)
        return BadMatch;

    x = stuff->x;
    y = stuff->y;
    w = stuff->width;
    h = stuff->height;
    format = stuff->format;
    planemask = stuff->planeMask;

    isRoot = IS_ROOT_DRAWABLE(draw);

    if (isRoot) {
        /* check for being onscreen */
        if (x < 0 || x + w > PanoramiXPixWidth ||
            y < 0 || y + h > PanoramiXPixHeight)
            return BadMatch;
    }
    else {
        ScreenPtr masterScreen = dixGetMasterScreen();
        /* check for being onscreen and inside of border */
        if (masterScreen->x + pDraw->x + x < 0 ||
            masterScreen->x + pDraw->x + x + w > PanoramiXPixWidth ||
            masterScreen->y + pDraw->y + y < 0 ||
            masterScreen->y + pDraw->y + y + h > PanoramiXPixHeight ||
            x < -wBorderWidth((WindowPtr) pDraw) ||
            x + w > wBorderWidth((WindowPtr) pDraw) + (int) pDraw->width ||
            y < -wBorderWidth((WindowPtr) pDraw) ||
            y + h > wBorderWidth((WindowPtr) pDraw) + (int) pDraw->height)
            return BadMatch;
    }

    drawables[0] = pDraw;

    XINERAMA_FOR_EACH_SCREEN_FORWARD_SKIP0({
        X_CALL_CHECK_ERR(dixLookupDrawable(drawables + walkScreenIdx,
                               draw->info[walkScreenIdx].id,
                               client, 0,
                               DixGetAttrAccess));
    });

    XINERAMA_FOR_EACH_SCREEN_FORWARD({
        DrawablePtr d = drawables[walkScreenIdx];
        d->pScreen->SourceValidate(d, 0, 0, d->width, d->height, IncludeInferiors);
    });

    size_t length;
    size_t widthBytesLine;

    if (format == ZPixmap) {
        widthBytesLine = PixmapBytePad(w, pDraw->depth);
        length = widthBytesLine * h;
    }
    else {
        widthBytesLine = BitmapBytePad(w);
        plane = ((Mask) 1) << (pDraw->depth - 1);
        /* only planes asked for */
        length = widthBytesLine * h * Ones(planemask & (plane | (plane - 1)));
    }

    if (widthBytesLine == 0 || h == 0)
        linesPerBuf = 0;
    else if (widthBytesLine >= XINERAMA_IMAGE_BUFSIZE)
        linesPerBuf = 1;
    else {
        linesPerBuf = XINERAMA_IMAGE_BUFSIZE / widthBytesLine;
        if (linesPerBuf > h)
            linesPerBuf = h;
    }

    x_rpcbuf_t rpcbuf = { .swapped = client->swapped, .err_clear = TRUE };

    /* can become quite big, so make enough room so we don't need to relloc */
    if (!x_rpcbuf_makeroom(&rpcbuf, length))
        return BadAlloc;

    if (linesPerBuf == 0) {
        /* nothing to do */
    }
    else if (format == ZPixmap) {
        linesDone = 0;
        while (h - linesDone > 0) {
            nlines = MIN(linesPerBuf, h - linesDone);

            char *pBuf = x_rpcbuf_reserve(&rpcbuf, nlines * widthBytesLine);
            if (!pBuf)
                return BadAlloc;
            XineramaGetImageData(drawables, x, y + linesDone, w, nlines,
                                 format, planemask, pBuf, widthBytesLine,
                                 isRoot);

            linesDone += nlines;
        }
    }
    else {                      /* XYPixmap */
        for (; plane; plane >>= 1) {
            if (planemask & plane) {
                linesDone = 0;
                while (h - linesDone > 0) {
                    nlines = MIN(linesPerBuf, h - linesDone);

                    char *pBuf = x_rpcbuf_reserve(&rpcbuf, nlines * widthBytesLine);
                    if (!pBuf)
                        return BadAlloc;
                    XineramaGetImageData(drawables, x, y + linesDone, w,
                                         nlines, format, plane, pBuf,
                                         widthBytesLine, isRoot);

                    linesDone += nlines;
                }
            }
        }
    }

    xGetImageReply reply = {
        .visual = wVisual(((WindowPtr) pDraw)),
        .depth = pDraw->depth,
    };

    X_REPLY_FIELD_CARD32(visual);

    return X_SEND_REPLY_WITH_RPCBUF(client, reply, rpcbuf);
}

/* The text stuff should be rewritten so that duplication happens
   at the GlyphBlt level.  That is, loading the font and getting
   the glyphs should only happen once */

int PanoramiXPolyText8(ClientPtr client)
{
    PanoramiXRes *draw, *gc;
    bool isRoot;
    int result;
    int orig_x, orig_y;
    char *text;
    size_t text_len;

    X_REQUEST_HEAD_AT_LEAST(xPolyTextReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_FIELD_CARD16(x);
    X_REQUEST_FIELD_CARD16(y);
    X_REQUEST_VAR_BEGIN();
    X_REQUEST_VAR_REST(text, text_len);
    X_REQUEST_VAR_END();

    result = dixLookupResourceByClass((void **) &draw, stuff->drawable,
                                      XRC_DRAWABLE, client, DixWriteAccess);
    if (result != Success)
        return (result == BadValue) ? BadDrawable : result;
    if (IS_SHARED_PIXMAP(draw))
        return DoPolyTextReq(client, stuff->drawable, stuff->gc, stuff->x,
                             stuff->y, stuff->reqType, (unsigned char *) text,
                             (unsigned char *) text + text_len);

    result = dixLookupResourceByType((void **) &gc, stuff->gc, XRT_GC,
                                     client, DixReadAccess);
    if (result != Success)
        return result;

    isRoot = IS_ROOT_DRAWABLE(draw);
    orig_x = stuff->x;
    orig_y = stuff->y;

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        int x = orig_x;
        int y = orig_y;

        if (isRoot) {
            x -= walkScreen->x;
            y -= walkScreen->y;
        }
        result = DoPolyTextReq(client, draw->info[walkScreenIdx].id,
                               gc->info[walkScreenIdx].id, x, y,
                               stuff->reqType, (unsigned char *) text,
                               (unsigned char *) text + text_len);
        if (result != Success)
            break;
    });

    return result;
}

int PanoramiXPolyText16(ClientPtr client)
{
    PanoramiXRes *draw, *gc;
    bool isRoot;
    int result;
    int orig_x, orig_y;
    char *text;
    size_t text_len;

    X_REQUEST_HEAD_AT_LEAST(xPolyTextReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_FIELD_CARD16(x);
    X_REQUEST_FIELD_CARD16(y);
    X_REQUEST_VAR_BEGIN();
    X_REQUEST_VAR_REST(text, text_len);
    X_REQUEST_VAR_END();

    result = dixLookupResourceByClass((void **) &draw, stuff->drawable,
                                      XRC_DRAWABLE, client, DixWriteAccess);
    if (result != Success)
        return (result == BadValue) ? BadDrawable : result;
    if (IS_SHARED_PIXMAP(draw))
        return DoPolyTextReq(client, stuff->drawable, stuff->gc, stuff->x,
                             stuff->y, stuff->reqType, (unsigned char *) text,
                             (unsigned char *) text + text_len);

    result = dixLookupResourceByType((void **) &gc, stuff->gc, XRT_GC,
                                     client, DixReadAccess);
    if (result != Success)
        return result;

    isRoot = IS_ROOT_DRAWABLE(draw);
    orig_x = stuff->x;
    orig_y = stuff->y;

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        int x = orig_x;
        int y = orig_y;

        if (isRoot) {
            x -= walkScreen->x;
            y -= walkScreen->y;
        }
        result = DoPolyTextReq(client, draw->info[walkScreenIdx].id,
                               gc->info[walkScreenIdx].id, x, y,
                               stuff->reqType, (unsigned char *) text,
                               (unsigned char *) text + text_len);
        if (result != Success)
            break;
    });

    return result;
}

int PanoramiXImageText8(ClientPtr client)
{
    PanoramiXRes *draw, *gc;
    bool isRoot;
    int result;
    int orig_x, orig_y;
    char *text;

    X_REQUEST_HEAD_AT_LEAST(xImageTextReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_FIELD_CARD16(x);
    X_REQUEST_FIELD_CARD16(y);
    X_REQUEST_VAR_BEGIN();
    X_REQUEST_VAR_FIELD(text, stuff->nChars);
    X_REQUEST_VAR_END();

    result = dixLookupResourceByClass((void **) &draw, stuff->drawable,
                                      XRC_DRAWABLE, client, DixWriteAccess);
    if (result != Success)
        return (result == BadValue) ? BadDrawable : result;
    if (IS_SHARED_PIXMAP(draw))
        return DoImageTextReq(client, stuff->drawable, stuff->gc,
                              stuff->nChars, (unsigned char *) text,
                              stuff->x, stuff->y, stuff->reqType);

    result = dixLookupResourceByType((void **) &gc, stuff->gc, XRT_GC,
                                     client, DixReadAccess);
    if (result != Success)
        return result;

    isRoot = IS_ROOT_DRAWABLE(draw);
    orig_x = stuff->x;
    orig_y = stuff->y;

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        int x = orig_x;
        int y = orig_y;

        if (isRoot) {
            x -= walkScreen->x;
            y -= walkScreen->y;
        }
        result = DoImageTextReq(client, draw->info[walkScreenIdx].id,
                                gc->info[walkScreenIdx].id, stuff->nChars,
                                (unsigned char *) text, x, y, stuff->reqType);
        if (result != Success)
            break;
    });

    return result;
}

int PanoramiXImageText16(ClientPtr client)
{
    PanoramiXRes *draw, *gc;
    bool isRoot;
    int result;
    int orig_x, orig_y;
    char *text;

    X_REQUEST_HEAD_AT_LEAST(xImageTextReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_FIELD_CARD16(x);
    X_REQUEST_FIELD_CARD16(y);
    X_REQUEST_VAR_BEGIN();
    X_REQUEST_VAR_FIELD(text, stuff->nChars << 1);
    X_REQUEST_VAR_END();

    result = dixLookupResourceByClass((void **) &draw, stuff->drawable,
                                      XRC_DRAWABLE, client, DixWriteAccess);
    if (result != Success)
        return (result == BadValue) ? BadDrawable : result;
    if (IS_SHARED_PIXMAP(draw))
        return DoImageTextReq(client, stuff->drawable, stuff->gc,
                              stuff->nChars, (unsigned char *) text,
                              stuff->x, stuff->y, stuff->reqType);

    result = dixLookupResourceByType((void **) &gc, stuff->gc, XRT_GC,
                                     client, DixReadAccess);
    if (result != Success)
        return result;

    isRoot = IS_ROOT_DRAWABLE(draw);
    orig_x = stuff->x;
    orig_y = stuff->y;

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        int x = orig_x;
        int y = orig_y;

        if (isRoot) {
            x -= walkScreen->x;
            y -= walkScreen->y;
        }
        result = DoImageTextReq(client, draw->info[walkScreenIdx].id,
                                gc->info[walkScreenIdx].id, stuff->nChars,
                                (unsigned char *) text, x, y, stuff->reqType);
        if (result != Success)
            break;
    });

    return result;
}

int
PanoramiXCreateColormap(ClientPtr client)
{
    PanoramiXRes *win, *newCmap;
    int result;

    X_REQUEST_HEAD_STRUCT(xCreateColormapReq);
    X_REQUEST_FIELD_CARD32(mid);
    X_REQUEST_FIELD_CARD32(window);
    X_REQUEST_FIELD_CARD32(visual);

    result = dixLookupResourceByType((void **) &win, stuff->window,
                                     XRT_WINDOW, client, DixReadAccess);
    if (result != Success) {
        return result;
    }

    if (!(newCmap = calloc(1, sizeof(PanoramiXRes)))) {
        return BadAlloc;
    }

    newCmap->type = XRT_COLORMAP;
    panoramix_setup_ids(newCmap, client, stuff->mid);

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        result = DoCreateColormapReq(client, newCmap->info[walkScreenIdx].id,
                                     win->info[walkScreenIdx].id,
                                     PanoramiXTranslateVisualID(walkScreenIdx,
                                                                stuff->visual),
                                     stuff->alloc);
        if (result != Success) {
            break;
        }
    });

    if (result == Success) {
        AddResource(newCmap->info[0].id, XRT_COLORMAP, newCmap);
    } else {
        free(newCmap);
    }

    return result;
}

int
PanoramiXFreeColormap(ClientPtr client)
{
    PanoramiXRes *cmap;
    int result;

    X_REQUEST_HEAD_STRUCT(xResourceReq);
    X_REQUEST_FIELD_CARD32(id);

    client->errorValue = stuff->id;

    result = dixLookupResourceByType((void **) &cmap, stuff->id, XRT_COLORMAP,
                                     client, DixDestroyAccess);
    if (result != Success) {
        return result;
    }

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        result = DoFreeColormapReq(client, cmap->info[walkScreenIdx].id);
        if (result != Success) {
            break;
        }
    });

    /* DoFreeColormapReq() uses FreeResource(), which frees our resource
       on the last pass through the loop above. */

    return result;
}

int
PanoramiXCopyColormapAndFree(ClientPtr client)
{
    PanoramiXRes *cmap, *newCmap;
    int result;

    X_REQUEST_HEAD_STRUCT(xCopyColormapAndFreeReq);
    X_REQUEST_FIELD_CARD32(mid);
    X_REQUEST_FIELD_CARD32(srcCmap);

    client->errorValue = stuff->srcCmap;

    result = dixLookupResourceByType((void **) &cmap, stuff->srcCmap,
                                     XRT_COLORMAP, client,
                                     DixReadAccess | DixWriteAccess);
    if (result != Success) {
        return result;
    }

    if (!(newCmap = calloc(1, sizeof(PanoramiXRes)))) {
        return BadAlloc;
    }

    newCmap->type = XRT_COLORMAP;
    panoramix_setup_ids(newCmap, client, stuff->mid);

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        result = DoCopyColormapAndFreeReq(client,
                                          newCmap->info[walkScreenIdx].id,
                                          cmap->info[walkScreenIdx].id);
        if (result != Success) {
            break;
        }
    });

    if (result == Success) {
        AddResource(newCmap->info[0].id, XRT_COLORMAP, newCmap);
    } else {
        free(newCmap);
    }

    return result;
}

int
PanoramiXInstallColormap(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xResourceReq);
    X_REQUEST_FIELD_CARD32(id);
    int result;
    PanoramiXRes *cmap;

    client->errorValue = stuff->id;

    result = dixLookupResourceByType((void **) &cmap, stuff->id, XRT_COLORMAP,
                                     client, DixReadAccess);
    if (result != Success) {
        return result;
    }

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        result = DoInstallColormapReq(client, cmap->info[walkScreenIdx].id);
        if (result != Success) {
            break;
        }
    });

    return result;
}

int
PanoramiXUninstallColormap(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xResourceReq);
    X_REQUEST_FIELD_CARD32(id);
    int result;
    PanoramiXRes *cmap;

    client->errorValue = stuff->id;

    result = dixLookupResourceByType((void **) &cmap, stuff->id, XRT_COLORMAP,
                                     client, DixReadAccess);
    if (result != Success) {
        return result;
    }

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        result = DoUninstallColormapReq(client, cmap->info[walkScreenIdx].id);
        if (result != Success) {
            break;
        }
    });

    return result;
}

int PanoramiXAllocColor(ClientPtr client)
{
    int result;
    PanoramiXRes *cmap;

    X_REQUEST_HEAD_STRUCT(xAllocColorReq);
    X_REQUEST_FIELD_CARD32(cmap);
    X_REQUEST_FIELD_CARD16(red);
    X_REQUEST_FIELD_CARD16(green);
    X_REQUEST_FIELD_CARD16(blue);

    client->errorValue = stuff->cmap;
    result = dixLookupResourceByType((void **) &cmap, stuff->cmap,
                                     XRT_COLORMAP, client, DixWriteAccess);
    if (result != Success) {
        return result;
    }

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        Colormap childCmap = cmap->info[walkScreenIdx].id;
        CARD16 red = stuff->red;
        CARD16 green = stuff->green;
        CARD16 blue = stuff->blue;
        CARD32 pixel = 0;

        result = dixAllocColor(client, childCmap, &red, &green, &blue, &pixel);
        if (result != Success) {
            return result;
        }

        if (!walkScreenIdx) {
            /* only send out reply for on first screen */
            /* Designated initialiser zeroes the reply's pad/reserved bytes,
               which were previously left uninitialised and sent to the
               client. (The XINERAMA_FOR_EACH_SCREEN_* macros are variadic, so
               the initialiser's commas no longer confuse the preprocessor.) */
            xAllocColorReply reply = {
                .red = red,
                .green = green,
                .blue = blue,
                .pixel = pixel,
            };

            X_REPLY_FIELD_CARD16(red);
            X_REPLY_FIELD_CARD16(green);
            X_REPLY_FIELD_CARD16(blue);
            X_REPLY_FIELD_CARD32(pixel);

            /* iterating backwards, first screen comes last, so we can return here */
            return X_SEND_REPLY_SIMPLE(client, reply);
        }
    });

    /* shouldn't ever reach here, because we already returned from within the loop
       if this ever happens, PanoramiXNumScreens must be 0 */
    return BadImplementation;
}

int PanoramiXAllocNamedColor(ClientPtr client)
{
    int result;
    PanoramiXRes *cmap;

    X_REQUEST_HEAD_AT_LEAST(xAllocNamedColorReq);
    X_REQUEST_FIELD_CARD32(cmap);
    X_REQUEST_FIELD_CARD16(nbytes);

    char *name;
    X_REQUEST_VAR_BEGIN();
    X_REQUEST_VAR_FIELD(name, stuff->nbytes);
    X_REQUEST_VAR_END();

    client->errorValue = stuff->cmap;
    result = dixLookupResourceByType((void **) &cmap, stuff->cmap,
                                     XRT_COLORMAP, client, DixWriteAccess);
    if (result != Success) {
        return result;
    }

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        result = DoAllocNamedColorReq(client, cmap->info[walkScreenIdx].id,
                                      stuff->nbytes, name);
        if (result != Success) {
            break;
        }
    });

    return result;
}

int PanoramiXAllocColorCells(ClientPtr client)
{
    int result;
    PanoramiXRes *cmap;

    X_REQUEST_HEAD_STRUCT(xAllocColorCellsReq);
    X_REQUEST_FIELD_CARD32(cmap);
    X_REQUEST_FIELD_CARD16(colors);
    X_REQUEST_FIELD_CARD16(planes);

    client->errorValue = stuff->cmap;
    result = dixLookupResourceByType((void **) &cmap, stuff->cmap,
                                     XRT_COLORMAP, client, DixWriteAccess);
    if (result != Success) {
        return result;
    }

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        result = DoAllocColorCellsReq(client, cmap->info[walkScreenIdx].id,
                                      stuff->colors, stuff->planes,
                                      stuff->contiguous);
        if (result != Success) {
            break;
        }
    });

    return result;
}

int PanoramiXAllocColorPlanes(ClientPtr client)
{
    int result;
    PanoramiXRes *cmap;

    X_REQUEST_HEAD_STRUCT(xAllocColorPlanesReq);
    X_REQUEST_FIELD_CARD32(cmap);
    X_REQUEST_FIELD_CARD16(colors);
    X_REQUEST_FIELD_CARD16(red);
    X_REQUEST_FIELD_CARD16(green);
    X_REQUEST_FIELD_CARD16(blue);

    client->errorValue = stuff->cmap;
    result = dixLookupResourceByType((void **) &cmap, stuff->cmap,
                                     XRT_COLORMAP, client, DixWriteAccess);
    if (result != Success) {
        return result;
    }

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        result = DoAllocColorPlanesReq(client, cmap->info[walkScreenIdx].id,
                                       stuff->colors, stuff->red, stuff->green,
                                       stuff->blue, stuff->contiguous);
        if (result != Success) {
            break;
        }
    });

    return result;
}

int PanoramiXFreeColors(ClientPtr client)
{
    int result;
    PanoramiXRes *cmap;

    X_REQUEST_HEAD_AT_LEAST(xFreeColorsReq);
    X_REQUEST_FIELD_CARD32(cmap);
    X_REQUEST_FIELD_CARD32(planeMask);
    X_REQUEST_REST_CARD32();

    client->errorValue = stuff->cmap;
    result = dixLookupResourceByType((void **) &cmap, stuff->cmap,
                                     XRT_COLORMAP, client, DixWriteAccess);
    if (result != Success) {
        return result;
    }

    int count = bytes_to_int32((client->req_len << 2) - sizeof(xFreeColorsReq));
    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        result = DoFreeColorsReq(client, cmap->info[walkScreenIdx].id,
                                 stuff->planeMask, count, (Pixel *) &stuff[1]);
        if (result != Success) {
            break;
        }
    });

    return result;
}

int PanoramiXStoreColors(ClientPtr client)
{
    int result;
    PanoramiXRes *cmap;

    X_REQUEST_HEAD_AT_LEAST(xStoreColorsReq);
    X_REQUEST_FIELD_CARD32(cmap);

    client->errorValue = stuff->cmap;
    result = dixLookupResourceByType((void **) &cmap, stuff->cmap,
                                     XRT_COLORMAP, client, DixWriteAccess);
    if (result != Success) {
        return result;
    }

    xColorItem *items;
    int count;
    X_REQUEST_VAR_BEGIN();
    X_REQUEST_VAR_ARRAY(items, count, sizeof(xColorItem));
    X_REQUEST_VAR_END();
    if (client->swapped) {
        for (int i = 0; i < count; i++) {
            SwapColorItem(&items[i]);
        }
    }

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        result = DoStoreColorsReq(client, cmap->info[walkScreenIdx].id,
                                  count, items);
        if (result != Success) {
            break;
        }
    });

    return result;
}


int PanoramiXStoreNamedColor(ClientPtr client)
{
    int result;
    PanoramiXRes *cmap;

    X_REQUEST_HEAD_AT_LEAST(xStoreNamedColorReq);
    X_REQUEST_FIELD_CARD32(cmap);
    X_REQUEST_FIELD_CARD32(pixel);
    X_REQUEST_FIELD_CARD16(nbytes);

    char *name;
    X_REQUEST_VAR_BEGIN();
    X_REQUEST_VAR_FIELD(name, stuff->nbytes);
    X_REQUEST_VAR_END();

    client->errorValue = stuff->cmap;
    result = dixLookupResourceByType((void **) &cmap, stuff->cmap,
                                     XRT_COLORMAP, client, DixWriteAccess);
    if (result != Success) {
        return result;
    }

    XINERAMA_FOR_EACH_SCREEN_BACKWARD({
        result = DoStoreNamedColorReq(client, cmap->info[walkScreenIdx].id,
                                      stuff->pixel, stuff->flags,
                                      stuff->nbytes, name);
        if (result != Success) {
            break;
        }
    });

    return result;
}

