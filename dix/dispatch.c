/************************************************************

Copyright 1987, 1989, 1998  The Open Group

Permission to use, copy, modify, distribute, and sell this software and its
documentation for any purpose is hereby granted without fee, provided that
the above copyright notice appear in all copies and that both that
copyright notice and this permission notice appear in supporting
documentation.

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
OPEN GROUP BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN
AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

Except as contained in this notice, the name of The Open Group shall not be
used in advertising or otherwise to promote the sale, use or other dealings
in this Software without prior written authorization from The Open Group.

Copyright 1987, 1989 by Digital Equipment Corporation, Maynard, Massachusetts.

                        All Rights Reserved

Permission to use, copy, modify, and distribute this software and its
documentation for any purpose and without fee is hereby granted,
provided that the above copyright notice appear in all copies and that
both that copyright notice and this permission notice appear in
supporting documentation, and that the name of Digital not be
used in advertising or publicity pertaining to distribution of the
software without specific, written prior permission.

DIGITAL DISCLAIMS ALL WARRANTIES WITH REGARD TO THIS SOFTWARE, INCLUDING
ALL IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS, IN NO EVENT SHALL
DIGITAL BE LIABLE FOR ANY SPECIAL, INDIRECT OR CONSEQUENTIAL DAMAGES OR
ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS,
WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION,
ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS
SOFTWARE.

********************************************************/

/* The panoramix components contained the following notice */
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

/* XSERVER_DTRACE additions:
 * Copyright (c) 2005-2006, Oracle and/or its affiliates.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice (including the next
 * paragraph) shall be included in all copies or substantial portions of the
 * Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 */

#include <dix-config.h>

#include <stdbool.h>
#include <version-config.h>

#include <assert.h>
#include <stddef.h>
#include <X11/fonts/fontstruct.h>
#include <X11/fonts/libxfont2.h>

#include "dix/client_priv.h"
#include "dix/colormap_priv.h"
#include "dix/cursor_priv.h"
#include "dix/dix_priv.h"
#include "dix/extension_priv.h"
#include "dix/input_priv.h"
#include "dix/gc_priv.h"
#include "dix/registry_priv.h"
#include "dix/request_priv.h"
#include "dix/resource_priv.h"
#include "dix/screenint_priv.h"
#include "dix/screensaver_priv.h"
#include "dix/selection_priv.h"
#include "dix/server_priv.h"
#include "dix/settings_priv.h"
#include "dix/window_priv.h"
#include "dix/pixmap_priv.h"
#include "include/resource.h"
#include "miext/extinit_priv.h"
#include "os/auth.h"
#include "os/client_priv.h"
#include "os/ddx_priv.h"
#include "os/io_priv.h"
#include "os/mathx_priv.h"
#include "os/osdep.h"
#include "os/probes_priv.h"
#include "os/screensaver.h"
#include "Xext/panoramiX/panoramiX_priv.h"
#include "Xext/xfixes/xfixesint.h"
#include "Xext/xfixes/xfixes_priv.h"

#include "windowstr.h"
#include "dixfontstr.h"
#include "gcstruct.h"
#include "cursorstr.h"
#include "scrnintstr.h"
#include "servermd.h"
#include "extnsionst.h"
#include "dixfont.h"
#include "dispatch.h"
#include "swaprep.h"
#include "swapreq.h"
#include "privates.h"
#include "xace.h"
#include "inputstr.h"
#include "xkbsrv.h"
#include "dixstruct_priv.h"

#define mskcnt ((MAXCLIENTS + 31) / 32)
#define BITMASK(i) (1U << ((i) & 31))
#define MASKIDX(i) ((i) >> 5)
#define MASKWORD(buf, i) (buf)[MASKIDX((i))]
#define BITSET(buf, i) MASKWORD((buf), (i)) |= BITMASK((i))
#define BITCLEAR(buf, i) MASKWORD((buf), (i)) &= ~BITMASK((i))
#define GETBIT(buf, i) (MASKWORD((buf), (i)) & BITMASK((i)))

PaddingInfo PixmapWidthPaddingInfo[33];

static ClientPtr grabClient;
static ClientPtr currentClient; /* Client for the request currently being dispatched */

#define GrabNone 0
#define GrabActive 1
static int grabState = GrabNone;
static long grabWaiters[mskcnt];
CallbackListPtr ServerGrabCallback = NULL;
HWEventQueuePtr checkForInput[2];

static void KillAllClients(void);

static int nextFreeClientID;    /* always MIN free client ID */

static int nClients;            /* number of authorized clients */

CallbackListPtr ClientStateCallback = NULL;
CallbackListPtr ServerAccessCallback = NULL;
CallbackListPtr ClientAccessCallback = NULL;

OsTimerPtr dispatchExceptionTimer;

/* dispatchException & isItTimeToYield must be declared volatile since they
 * are modified by signal handlers - otherwise optimizer may assume it doesn't
 * need to actually check value in memory when used and may miss changes from
 * signal handlers.
 */
volatile char dispatchException = 0;
volatile char isItTimeToYield;

#define SAME_SCREENS(a, b) (\
    ((a).pScreen == (b).pScreen))

ClientPtr
GetCurrentClient(void)
{
    if (in_input_thread()) {
        static Bool warned;

        if (!warned) {
            ErrorF("[dix] Error GetCurrentClient called from input-thread\n");
            warned = TRUE;
        }

        return NULL;
    }

    return currentClient;
}

void
UpdateCurrentTime(void)
{
    /* To avoid time running backwards, we must call GetTimeInMillis before
     * calling ProcessInputEvents.
     */
    TimeStamp systime = {
        .months = currentTime.months,
        .milliseconds = GetTimeInMillis(),
    };
    if (systime.milliseconds < currentTime.milliseconds)
        systime.months++;
    if (InputCheckPending())
        ProcessInputEvents();
    if (CompareTimeStamps(systime, currentTime) == LATER)
        currentTime = systime;
}

/* Like UpdateCurrentTime, but can't call ProcessInputEvents */
void
UpdateCurrentTimeIf(void)
{
    TimeStamp systime = {
        .months = currentTime.months,
        .milliseconds = GetTimeInMillis(),
    };
    if (systime.milliseconds < currentTime.milliseconds)
        systime.months++;
    if (CompareTimeStamps(systime, currentTime) == LATER)
        currentTime = systime;
}

#undef SMART_DEBUG

/* in milliseconds */
#define SMART_SCHEDULE_DEFAULT_INTERVAL	5
#define SMART_SCHEDULE_MAX_SLICE	15

#ifdef HAVE_SETITIMER
Bool SmartScheduleSignalEnable = TRUE;
#endif

long SmartScheduleSlice = SMART_SCHEDULE_DEFAULT_INTERVAL;
long SmartScheduleInterval = SMART_SCHEDULE_DEFAULT_INTERVAL;
long SmartScheduleMaxSlice = SMART_SCHEDULE_MAX_SLICE;
long SmartScheduleTime;
int SmartScheduleLatencyLimited = 0;
static ClientPtr SmartLastClient;
static int SmartLastIndex[SMART_MAX_PRIORITY - SMART_MIN_PRIORITY + 1];

#ifdef SMART_DEBUG
long SmartLastPrint;
#endif

void Dispatch(void);

static struct xorg_list ready_clients;
static struct xorg_list saved_ready_clients;
struct xorg_list output_pending_clients;

static void
init_client_ready(void)
{
    xorg_list_init(&ready_clients);
    xorg_list_init(&saved_ready_clients);
    xorg_list_init(&output_pending_clients);
}

Bool
clients_are_ready(void)
{
    return !xorg_list_is_empty(&ready_clients);
}

/* Client has requests queued or data on the network */
void
mark_client_ready(ClientPtr client)
{
    if (xorg_list_is_empty(&client->ready))
        xorg_list_append(&client->ready, &ready_clients);
}

/*
 * Client has requests queued or data on the network, but awaits a
 * server grab release
 */
void mark_client_saved_ready(ClientPtr client)
{
    if (xorg_list_is_empty(&client->ready))
        xorg_list_append(&client->ready, &saved_ready_clients);
}

/* Client has no requests queued and no data on network */
void
mark_client_not_ready(ClientPtr client)
{
    xorg_list_del(&client->ready);
}

static void
mark_client_grab(ClientPtr grab)
{
    ClientPtr   client, tmp;

    xorg_list_for_each_entry_safe(client, tmp, &ready_clients, ready) {
        if (client != grab) {
            xorg_list_del(&client->ready);
            xorg_list_append(&client->ready, &saved_ready_clients);
        }
    }
}

static void
mark_client_ungrab(void)
{
    ClientPtr   client, tmp;

    xorg_list_for_each_entry_safe(client, tmp, &saved_ready_clients, ready) {
        xorg_list_del(&client->ready);
        xorg_list_append(&client->ready, &ready_clients);
    }
}

static ClientPtr
SmartScheduleClient(void)
{
    ClientPtr pClient, best = NULL;
    long now = SmartScheduleTime;
    int nready = 0;
    int bestRobin = 0;
    long idle = 2 * SmartScheduleSlice;

    xorg_list_for_each_entry(pClient, &ready_clients, ready) {
        nready++;

        /* Praise clients which haven't run in a while */
        if ((now - pClient->smart_stop_tick) >= idle) {
            if (pClient->smart_priority < 0)
                pClient->smart_priority++;
        }

        /* check priority to select best client */
        int robin =
            (pClient->index -
             SmartLastIndex[pClient->smart_priority -
                            SMART_MIN_PRIORITY]) & 0xff;

        /* pick the best client */
        if (!best ||
            pClient->priority > best->priority ||
            (pClient->priority == best->priority &&
             (pClient->smart_priority > best->smart_priority ||
              (pClient->smart_priority == best->smart_priority && robin > bestRobin))))
        {
            best = pClient;
            bestRobin = robin;
        }
#ifdef SMART_DEBUG
        if ((now - SmartLastPrint) >= 5000)
            fprintf(stderr, " %2d: %3d", pClient->index, pClient->smart_priority);
#endif
    }
#ifdef SMART_DEBUG
    if ((now - SmartLastPrint) >= 5000) {
        fprintf(stderr, " use %2d\n", best->index);
        SmartLastPrint = now;
    }
#endif
    SmartLastIndex[best->smart_priority - SMART_MIN_PRIORITY] = best->index;
    /*
     * Set current client pointer
     */
    if (SmartLastClient != best) {
        best->smart_start_tick = now;
        SmartLastClient = best;
    }
    /*
     * Adjust slice
     */
    if (nready == 1 && SmartScheduleLatencyLimited == 0) {
        /*
         * If it's been a long time since another client
         * has run, bump the slice up to get maximal
         * performance from a single client
         */
        if ((now - best->smart_start_tick) > 1000 &&
            SmartScheduleSlice < SmartScheduleMaxSlice) {
            SmartScheduleSlice += SmartScheduleInterval;
        }
    }
    else {
        SmartScheduleSlice = SmartScheduleInterval;
    }
    return best;
}

static CARD32
DispatchExceptionCallback(OsTimerPtr timer, CARD32 time, void *arg)
{
    dispatchException |= dispatchExceptionAtReset;

    /* Don't re-arm the timer */
    return 0;
}

static void
CancelDispatchExceptionTimer(void)
{
    TimerFree(dispatchExceptionTimer);
    dispatchExceptionTimer = NULL;
}

static void
SetDispatchExceptionTimer(void)
{
    /* The timer delay is only for terminate, not reset */
    if (!(dispatchExceptionAtReset & DE_TERMINATE)) {
        dispatchException |= dispatchExceptionAtReset;
        return;
    }

    CancelDispatchExceptionTimer();

    if (terminateDelay == 0)
        dispatchException |= dispatchExceptionAtReset;
    else
        dispatchExceptionTimer = TimerSet(dispatchExceptionTimer,
                                          0, terminateDelay * 1000 /* msec */,
                                          &DispatchExceptionCallback,
                                          NULL);
}

static Bool
ShouldDisconnectRemainingClients(void)
{
    for (int i = 1; i < currentMaxClients; i++) {
        if (clients[i]) {
            if (!XFixesShouldDisconnectClient(clients[i]))
                return FALSE;
        }
    }

    /* All remaining clients can be safely ignored */
    return TRUE;
}

void
EnableLimitedSchedulingLatency(void)
{
    ++SmartScheduleLatencyLimited;
    SmartScheduleSlice = SmartScheduleInterval;
}

void
DisableLimitedSchedulingLatency(void)
{
    --SmartScheduleLatencyLimited;

    /* protect against bugs */
    if (SmartScheduleLatencyLimited < 0)
        SmartScheduleLatencyLimited = 0;
}

void
Dispatch(void)
{
    nextFreeClientID = 1;
    nClients = 0;

    SmartScheduleSlice = SmartScheduleInterval;
    init_client_ready();

    while (!dispatchException) {
        if (InputCheckPending()) {
            ProcessInputEvents();
            FlushIfCriticalOutputPending();
        }

        if (!WaitForSomething(clients_are_ready()))
            continue;

        /*****************
         *  Handle events in round robin fashion, doing input between
         *  each round
         *****************/

        if (!dispatchException && clients_are_ready()) {
            ClientPtr client = SmartScheduleClient();

            isItTimeToYield = FALSE;

            long start_tick = SmartScheduleTime;
            while (!isItTimeToYield) {
                if (InputCheckPending())
                    ProcessInputEvents();

                FlushIfCriticalOutputPending();
                if ((SmartScheduleTime - start_tick) >= SmartScheduleSlice)
                {
                    /* Penalize clients which consume ticks */
                    if (client->smart_priority > SMART_MIN_PRIORITY)
                        client->smart_priority--;
                    break;
                }

                /* now, finally, deal with client requests */
                long read_result = ReadRequestFromClient(client);
                if (read_result == 0)
                    break;
                else if (read_result == -1) {
                    CloseDownClient(client);
                    break;
                }

                client->sequence++;
                client->majorOp = ((xReq *) client->requestBuffer)->reqType;
                client->minorOp = 0;
                if (client->majorOp >= EXTENSION_BASE) {
                    ExtensionEntry *ext = GetExtensionEntry(client->majorOp);

                    if (ext)
                        client->minorOp = ext->MinorOpcode(client);
                }
#ifdef XSERVER_DTRACE
                if (XSERVER_REQUEST_START_ENABLED())
                    XSERVER_REQUEST_START(LookupMajorName(client->majorOp),
                                          client->majorOp,
                                          ((xReq *) client->requestBuffer)->length,
                                          client->index,
                                          client->requestBuffer);
#endif
                int result;
                if (read_result < 0 || read_result > (maxBigRequestSize << 2))
                    result = BadLength;
                else {
                    result = Success;
                    /* On extension requests, call the extension dispatch hook */
                    if ((client->majorOp >= EXTENSION_BASE) && ExtensionDispatchCallback) {
                        ExtensionEntry *ext = GetExtensionEntry(client->majorOp);
                        if (ext) {
                            ExtensionAccessCallbackParam erec = { client, ext, DixUseAccess, Success };
                            CallCallbacks(&ExtensionDispatchCallback, &erec);
                            result = erec.status;
                        }
                    }
                    if (result == Success) {
                        currentClient = client;
                        result =
                            (*client->requestVector[client->majorOp]) (client);
                        currentClient = NULL;
                    }
                }
                if (!SmartScheduleSignalEnable)
                    SmartScheduleTime = GetTimeInMillis();

#ifdef XSERVER_DTRACE
                if (XSERVER_REQUEST_DONE_ENABLED())
                    XSERVER_REQUEST_DONE(LookupMajorName(client->majorOp),
                                         client->majorOp, client->sequence,
                                         client->index, result);
#endif

                if (client->noClientException != Success) {
                    CloseDownClient(client);
                    break;
                }
                else if (result != Success) {
                    SendErrorToClient(client, client->majorOp,
                                      client->minorOp,
                                      client->errorValue, result);
                    break;
                }
            }
            FlushAllOutput();
            if (client == SmartLastClient)
                client->smart_stop_tick = SmartScheduleTime;
        }
        dispatchException &= ~DE_PRIORITYCHANGE;
    }
    ddxBeforeReset();
    KillAllClients();
    SmartScheduleLatencyLimited = 0;
    ResetOsBuffers();
}

int DoCreateWindowReq(ClientPtr client, XID wid, XID parent, int x, int y,
                      unsigned int width, unsigned int height,
                      unsigned int borderWidth, unsigned int windowClass,
                      Mask mask, XID *xids, int depth, VisualID visual)
{
    LEGAL_NEW_RESOURCE(wid, client);

    WindowPtr pParent;
    int rc = dixLookupWindow(&pParent, parent, client, DixAddAccess);
    if (rc != Success)
        return rc;
    if (!width || !height) {
        client->errorValue = 0;
        return BadValue;
    }
    WindowPtr pWin = dixCreateWindow(wid, pParent, x, y, width, height,
                                     borderWidth, windowClass, mask, xids,
                                     depth, client, visual, &rc);
    if (pWin) {
        Mask eventMask = pWin->eventMask;

        pWin->eventMask = 0;    /* subterfuge in case AddResource fails */
        if (!AddResource(wid, X11_RESTYPE_WINDOW, (void *) pWin))
            return BadAlloc;
        pWin->eventMask = eventMask;
    }
    return rc;
}

int
ProcCreateWindow(ClientPtr client)
{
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

    int len = client->req_len - bytes_to_int32(sizeof(xCreateWindowReq));
    if (Ones(stuff->mask) != len)
        return BadLength;

    return DoCreateWindowReq(client, stuff->wid, stuff->parent, stuff->x,
                             stuff->y, stuff->width, stuff->height,
                             stuff->borderWidth, stuff->class, stuff->mask,
                             (XID *)&stuff[1], stuff->depth, stuff->visual);
}

int
ProcChangeWindowAttributes(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xChangeWindowAttributesReq);
    X_REQUEST_FIELD_CARD32(window);
    X_REQUEST_FIELD_CARD32(valueMask);
    X_REQUEST_REST_CARD32();
    Mask access_mode = (stuff->valueMask & CWEventMask) ? DixReceiveAccess : 0;
    access_mode |= (stuff->valueMask & ~CWEventMask) ? DixSetAttrAccess : 0;

    WindowPtr pWin;
    int rc = dixLookupWindow(&pWin, stuff->window, client, access_mode);
    if (rc != Success)
        return rc;
    int len = client->req_len - bytes_to_int32(sizeof(xChangeWindowAttributesReq));
    if (len != Ones(stuff->valueMask))
        return BadLength;
    return ChangeWindowAttributes(pWin,
                                  stuff->valueMask, (XID *) &stuff[1], client);
}

int
DoDestroyWindowReq(ClientPtr client, WindowPtr pWin)
{
    if (pWin->parent) {
        WindowPtr pParent;
        int rc = dixLookupWindow(&pParent, pWin->parent->drawable.id, client,
                                 DixRemoveAccess);
        if (rc != Success)
            return rc;
        FreeResource(pWin->drawable.id, X11_RESTYPE_NONE);
    }
    return Success;
}

int
ProcDestroyWindow(ClientPtr client)
{
    WindowPtr pWin;

    X_REQUEST_HEAD_STRUCT(xResourceReq);
    X_REQUEST_FIELD_CARD32(id);

    int rc = dixLookupWindow(&pWin, stuff->id, client, DixDestroyAccess);
    if (rc != Success)
        return rc;
    return DoDestroyWindowReq(client, pWin);
}

int
ProcDestroySubwindows(ClientPtr client)
{
    WindowPtr pWin;

    X_REQUEST_HEAD_STRUCT(xResourceReq);

    X_REQUEST_FIELD_CARD32(id);

    int rc;

    rc = dixLookupWindow(&pWin, stuff->id, client, DixRemoveAccess);
    if (rc != Success)
        return rc;
    return DestroySubwindows(pWin, client);
}

int
DoChangeSaveSetReq(ClientPtr client, WindowPtr pWin, CARD8 mode)
{
    if (client->clientAsMask == CLIENT_BITS(pWin->drawable.id))
        return BadMatch;
    if ((mode == SetModeInsert) || (mode == SetModeDelete))
        return AlterSaveSetForClient(client, pWin, mode, FALSE, TRUE);
    client->errorValue = mode;
    return BadValue;
}

int
ProcChangeSaveSet(ClientPtr client)
{
    WindowPtr pWin;

    X_REQUEST_HEAD_STRUCT(xChangeSaveSetReq);

    X_REQUEST_FIELD_CARD32(window);

    int rc;

    rc = dixLookupWindow(&pWin, stuff->window, client, DixManageAccess);
    if (rc != Success)
        return rc;
    return DoChangeSaveSetReq(client, pWin, stuff->mode);
}

int
DoReparentWindowReq(ClientPtr client, XID window, XID parent, int x, int y)
{
    WindowPtr pWin;
    int rc = dixLookupWindow(&pWin, window, client, DixManageAccess);
    if (rc != Success)
        return rc;

    WindowPtr pParent;
    rc = dixLookupWindow(&pParent, parent, client, DixAddAccess);
    if (rc != Success)
        return rc;
    if (!SAME_SCREENS(pWin->drawable, pParent->drawable))
        return BadMatch;
    if ((pWin->backgroundState == ParentRelative) &&
        (pParent->drawable.depth != pWin->drawable.depth))
        return BadMatch;
    if ((pWin->drawable.class != InputOnly) &&
        (pParent->drawable.class == InputOnly))
        return BadMatch;
    return ReparentWindow(pWin, pParent, (short) x, (short) y, client);
}

int
ProcReparentWindow(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xReparentWindowReq);
    X_REQUEST_FIELD_CARD32(window);
    X_REQUEST_FIELD_CARD32(parent);
    X_REQUEST_FIELD_CARD16(x);
    X_REQUEST_FIELD_CARD16(y);

    return DoReparentWindowReq(client, stuff->window, stuff->parent,
                               stuff->x, stuff->y);
}

int
ProcMapWindow(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xResourceReq);

    X_REQUEST_FIELD_CARD32(id);

    WindowPtr pWin;
    int rc = dixLookupWindow(&pWin, stuff->id, client, DixShowAccess);
    if (rc != Success)
        return rc;
    MapWindow(pWin, client);
    /* update cache to say it is mapped */
    return Success;
}

int
ProcMapSubwindows(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xResourceReq);

    X_REQUEST_FIELD_CARD32(id);

    WindowPtr pWin;
    int rc = dixLookupWindow(&pWin, stuff->id, client, DixListAccess);
    if (rc != Success)
        return rc;
    MapSubwindows(pWin, client);
    /* update cache to say it is mapped */
    return Success;
}

int
ProcUnmapWindow(ClientPtr client)
{
    WindowPtr pWin;

    X_REQUEST_HEAD_STRUCT(xResourceReq);

    X_REQUEST_FIELD_CARD32(id);

    int rc;

    rc = dixLookupWindow(&pWin, stuff->id, client, DixHideAccess);
    if (rc != Success)
        return rc;
    UnmapWindow(pWin, FALSE);
    /* update cache to say it is mapped */
    return Success;
}

int
ProcUnmapSubwindows(ClientPtr client)
{
    WindowPtr pWin;

    X_REQUEST_HEAD_STRUCT(xResourceReq);

    X_REQUEST_FIELD_CARD32(id);

    int rc;

    rc = dixLookupWindow(&pWin, stuff->id, client, DixListAccess);
    if (rc != Success)
        return rc;
    UnmapSubwindows(pWin);
    return Success;
}

int
ProcConfigureWindow(ClientPtr client)
{
    WindowPtr pWin;

    X_REQUEST_HEAD_AT_LEAST(xConfigureWindowReq);
    X_REQUEST_FIELD_CARD32(window);
    X_REQUEST_FIELD_CARD16(mask);
    X_REQUEST_REST_CARD32();
    int len, rc;

    rc = dixLookupWindow(&pWin, stuff->window, client,
                         DixManageAccess | DixSetAttrAccess);
    if (rc != Success)
        return rc;
    len = client->req_len - bytes_to_int32(sizeof(xConfigureWindowReq));
    if (Ones((Mask) stuff->mask) != len)
        return BadLength;
    return ConfigureWindow(pWin, (Mask) stuff->mask, (XID *) &stuff[1], client);
}

int
ProcCirculateWindow(ClientPtr client)
{
    WindowPtr pWin;

    X_REQUEST_HEAD_STRUCT(xCirculateWindowReq);

    X_REQUEST_FIELD_CARD32(window);

    int rc;

    if ((stuff->direction != RaiseLowest) && (stuff->direction != LowerHighest)) {
        client->errorValue = stuff->direction;
        return BadValue;
    }
    rc = dixLookupWindow(&pWin, stuff->window, client, DixManageAccess);
    if (rc != Success)
        return rc;
    CirculateWindow(pWin, (int) stuff->direction, client);
    return Success;
}

int
ProcGetGeometry(ClientPtr client)
{
    DrawablePtr pDraw;
    int rc;

    X_REQUEST_HEAD_STRUCT(xResourceReq);

    X_REQUEST_FIELD_CARD32(id);

    rc = dixLookupDrawable(&pDraw, stuff->id, client, M_ANY, DixGetAttrAccess);
    if (rc != Success)
        return rc;

    xGetGeometryReply reply = {
        .root = pDraw->pScreen->root->drawable.id,
        .depth = pDraw->depth,
        .width = pDraw->width,
        .height = pDraw->height,
    };

    if (WindowDrawable(pDraw->type)) {
        WindowPtr pWin = (WindowPtr) pDraw;

        reply.x = pWin->origin.x - wBorderWidth(pWin);
        reply.y = pWin->origin.y - wBorderWidth(pWin);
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
ProcQueryTree(ClientPtr client)
{
    int rc;
    WindowPtr pWin, pHead;

    X_REQUEST_HEAD_STRUCT(xResourceReq);

    X_REQUEST_FIELD_CARD32(id);

    rc = dixLookupWindow(&pWin, stuff->id, client, DixListAccess);
    if (rc != Success)
        return rc;

    pHead = RealChildHead(pWin);

    x_rpcbuf_t rpcbuf = { .swapped = client->swapped, .err_clear = TRUE };

    CARD32 numChildren = 0;
    for (WindowPtr pChild = pWin->lastChild; pChild != pHead; pChild = pChild->prevSib) {
        x_rpcbuf_write_CARD32(&rpcbuf, pChild->drawable.id);
        numChildren++;
    }

    xQueryTreeReply reply = {
        .root = pWin->drawable.pScreen->root->drawable.id,
        .parent = (pWin->parent) ? pWin->parent->drawable.id : (Window) None,
        .nChildren = numChildren,
    };

    X_REPLY_FIELD_CARD32(root);
    X_REPLY_FIELD_CARD32(parent);
    X_REPLY_FIELD_CARD16(nChildren);

    return X_SEND_REPLY_WITH_RPCBUF(client, reply, rpcbuf);
}

int
ProcInternAtom(ClientPtr client)
{
    Atom atom;
    char *tchar;

    X_REQUEST_HEAD_AT_LEAST(xInternAtomReq);
    X_REQUEST_FIELD_CARD16(nbytes);

    X_REQUEST_VAR_BEGIN();
    X_REQUEST_VAR_FIELD(tchar, stuff->nbytes);
    X_REQUEST_VAR_END();
    if ((stuff->onlyIfExists != xTrue) && (stuff->onlyIfExists != xFalse)) {
        client->errorValue = stuff->onlyIfExists;
        return BadValue;
    }
    atom = MakeAtom(tchar, stuff->nbytes, !stuff->onlyIfExists);
    if (atom == BAD_RESOURCE)
        return BadAlloc;

    xInternAtomReply reply = {
        .atom = atom
    };

    X_REPLY_FIELD_CARD32(atom);

    return X_SEND_REPLY_SIMPLE(client, reply);
}

int
ProcGetAtomName(ClientPtr client)
{
    const char *str;

    X_REQUEST_HEAD_STRUCT(xResourceReq);

    X_REQUEST_FIELD_CARD32(id);

    if (!(str = NameForAtom(stuff->id))) {
        client->errorValue = stuff->id;
        return BadAtom;
    }

    const int len = strlen(str);

    x_rpcbuf_t rpcbuf = { .swapped = client->swapped, .err_clear = TRUE };
    x_rpcbuf_write_CARD8s(&rpcbuf, (CARD8*)str, len);

    xGetAtomNameReply reply = {
        .nameLength = len
    };

    X_REPLY_FIELD_CARD16(nameLength);

    return X_SEND_REPLY_WITH_RPCBUF(client, reply, rpcbuf);
}

int
ProcGrabServer(ClientPtr client)
{
    int rc;

    X_REQUEST_HEAD_STRUCT(xReq);
    if (grabState != GrabNone && client != grabClient) {
        ResetCurrentRequest(client);
        client->sequence--;
        BITSET(grabWaiters, client->index);
        IgnoreClient(client);
        return Success;
    }
    rc = OnlyListenToOneClient(client);
    if (rc != Success)
        return rc;
    grabState = GrabActive;
    grabClient = client;
    mark_client_grab(client);

    if (ServerGrabCallback) {
        ServerGrabInfoRec grabinfo;

        grabinfo.client = client;
        grabinfo.grabstate = SERVER_GRABBED;
        CallCallbacks(&ServerGrabCallback, (void *) &grabinfo);
    }

    return Success;
}

static void
UngrabServer(ClientPtr client)
{
    int i;

    grabState = GrabNone;
    grabClient = NULL;
    ListenToAllClients();
    mark_client_ungrab();
    for (i = mskcnt; --i >= 0 && !grabWaiters[i];);
    if (i >= 0) {
        i <<= 5;
        while (!GETBIT(grabWaiters, i))
            i++;
        BITCLEAR(grabWaiters, i);
        AttendClient(clients[i]);
    }

    if (ServerGrabCallback) {
        ServerGrabInfoRec grabinfo;

        grabinfo.client = client;
        grabinfo.grabstate = SERVER_UNGRABBED;
        CallCallbacks(&ServerGrabCallback, (void *) &grabinfo);
    }
}

int
ProcUngrabServer(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xReq);
    UngrabServer(client);
    return Success;
}

int
ProcTranslateCoords(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xTranslateCoordsReq);
    X_REQUEST_FIELD_CARD32(srcWid);
    X_REQUEST_FIELD_CARD32(dstWid);
    X_REQUEST_FIELD_CARD16(srcX);
    X_REQUEST_FIELD_CARD16(srcY);

    WindowPtr pWin, pDst;
    int rc;

    rc = dixLookupWindow(&pWin, stuff->srcWid, client, DixGetAttrAccess);
    if (rc != Success)
        return rc;
    rc = dixLookupWindow(&pDst, stuff->dstWid, client, DixGetAttrAccess);
    if (rc != Success)
        return rc;

    xTranslateCoordsReply reply = { 0 };
    if (!SAME_SCREENS(pWin->drawable, pDst->drawable)) {
        reply.sameScreen = xFalse;
        reply.child = None;
        reply.dstX = reply.dstY = 0;
    }
    else {
        INT16 x, y;

        reply.sameScreen = xTrue;
        reply.child = None;
        /* computing absolute coordinates -- adjust to destination later */
        x = pWin->drawable.x + stuff->srcX;
        y = pWin->drawable.y + stuff->srcY;
        pWin = pDst->firstChild;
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
                    RegionContainsPoint(&pWin->borderSize, x, y, &box))

                && (!wInputShape(pWin) ||
                    RegionContainsPoint(wInputShape(pWin),
                                        x - pWin->drawable.x,
                                        y - pWin->drawable.y, &box))
                ) {
                reply.child = pWin->drawable.id;
                pWin = (WindowPtr) NULL;
            }
            else
                pWin = pWin->nextSib;
        }
        /* adjust to destination coordinates */
        reply.dstX = x - pDst->drawable.x;
        reply.dstY = y - pDst->drawable.y;
    }

    X_REPLY_FIELD_CARD32(child);
    X_REPLY_FIELD_CARD16(dstX);
    X_REPLY_FIELD_CARD16(dstY);

    return X_SEND_REPLY_SIMPLE(client, reply);
}

int
ProcOpenFont(ClientPtr client)
{
    int err;

    X_REQUEST_HEAD_AT_LEAST(xOpenFontReq);
    X_REQUEST_FIELD_CARD32(fid);
    X_REQUEST_FIELD_CARD16(nbytes);

    char *name;
    X_REQUEST_VAR_BEGIN();
    X_REQUEST_VAR_FIELD(name, stuff->nbytes);
    X_REQUEST_VAR_END();
    client->errorValue = stuff->fid;
    LEGAL_NEW_RESOURCE(stuff->fid, client);
    err = OpenFont(client, stuff->fid, (Mask) 0,
                   stuff->nbytes, name);
    if (err == Success) {
        return Success;
    }
    else
        return err;
}

int
ProcCloseFont(ClientPtr client)
{
    FontPtr pFont;
    int rc;

    X_REQUEST_HEAD_STRUCT(xResourceReq);

    X_REQUEST_FIELD_CARD32(id);

    rc = dixLookupResourceByType((void **) &pFont, stuff->id, X11_RESTYPE_FONT,
                                 client, DixDestroyAccess);
    if (rc == Success) {
        FreeResource(stuff->id, X11_RESTYPE_NONE);
        return Success;
    }
    else {
        client->errorValue = stuff->id;
        return rc;
    }
}

int
ProcQueryFont(ClientPtr client)
{
    xQueryFontReply *reply;
    FontPtr pFont;
    int rc;

    X_REQUEST_HEAD_STRUCT(xResourceReq);

    X_REQUEST_FIELD_CARD32(id);

    rc = dixLookupFontable(&pFont, stuff->id, client, DixGetAttrAccess);
    if (rc != Success)
        return rc;

    {
        xCharInfo *pmax = FONTINKMAX(pFont);
        xCharInfo *pmin = FONTINKMIN(pFont);
        int nprotoxcistructs;
        int rlength;

        nprotoxcistructs = (pmax->rightSideBearing == pmin->rightSideBearing &&
                            pmax->leftSideBearing == pmin->leftSideBearing &&
                            pmax->descent == pmin->descent &&
                            pmax->ascent == pmin->ascent &&
                            pmax->characterWidth == pmin->characterWidth) ?
            0 : N2dChars(pFont);

        rlength = sizeof(xQueryFontReply) +
            FONTINFONPROPS(FONTCHARSET(pFont)) * sizeof(xFontProp) +
            nprotoxcistructs * sizeof(xCharInfo);
        reply = calloc(1, rlength);
        if (!reply) {
            return BadAlloc;
        }

        reply->type = X_Reply;
        reply->length = bytes_to_int32(rlength - sizeof(xGenericReply));
        reply->sequenceNumber = client->sequence;
        QueryFont(pFont, reply, nprotoxcistructs);

        if (client->swapped) {
            SwapFont(reply, TRUE);
        }

        dixWriteToClient(client, rlength, reply);
        free(reply);
        return Success;
    }
}

int
ProcQueryTextExtents(ClientPtr client)
{
    FontPtr pFont;
    ExtentInfoRec info;
    unsigned long length;
    int rc;

    X_REQUEST_HEAD_AT_LEAST(xQueryTextExtentsReq);

    X_REQUEST_FIELD_CARD32(fid);

    rc = dixLookupFontable(&pFont, stuff->fid, client, DixGetAttrAccess);
    if (rc != Success)
        return rc;

    length = client->req_len - bytes_to_int32(sizeof(xQueryTextExtentsReq));
    length = length << 1;
    if (stuff->oddLength) {
        if (length == 0)
            return BadLength;
        length--;
    }
    if (!xfont2_query_text_extents(pFont, length, (unsigned char *) &stuff[1], &info))
        return BadAlloc;

    xQueryTextExtentsReply reply = {
        .drawDirection = info.drawDirection,
        .fontAscent = info.fontAscent,
        .fontDescent = info.fontDescent,
        .overallAscent = info.overallAscent,
        .overallDescent = info.overallDescent,
        .overallWidth = info.overallWidth,
        .overallLeft = info.overallLeft,
        .overallRight = info.overallRight
    };

    X_REPLY_FIELD_CARD16(fontAscent);
    X_REPLY_FIELD_CARD16(fontDescent);
    X_REPLY_FIELD_CARD16(overallAscent);
    X_REPLY_FIELD_CARD16(overallDescent);
    X_REPLY_FIELD_CARD32(overallWidth);
    X_REPLY_FIELD_CARD32(overallLeft);
    X_REPLY_FIELD_CARD32(overallRight);

    return X_SEND_REPLY_SIMPLE(client, reply);
}

int
ProcListFonts(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xListFontsReq);
    X_REQUEST_FIELD_CARD16(maxNames);
    X_REQUEST_FIELD_CARD16(nbytes);

    char *pattern;
    X_REQUEST_VAR_BEGIN();
    X_REQUEST_VAR_FIELD(pattern, stuff->nbytes);
    X_REQUEST_VAR_END();

    return ListFonts(client, (unsigned char *) pattern, stuff->nbytes,
                     stuff->maxNames);
}

int
ProcListFontsWithInfo(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xListFontsWithInfoReq);
    X_REQUEST_FIELD_CARD16(maxNames);
    X_REQUEST_FIELD_CARD16(nbytes);

    char *pattern;
    X_REQUEST_VAR_BEGIN();
    X_REQUEST_VAR_FIELD(pattern, stuff->nbytes);
    X_REQUEST_VAR_END();

    return StartListFontsWithInfo(client, stuff->nbytes,
                                  (unsigned char *) pattern, stuff->maxNames);
}

/**
 *
 *  \param value must conform to DeleteType
 */
int
dixDestroyPixmap(void *value, XID pid)
{
    PixmapPtr pPixmap = (PixmapPtr) value;
    if (pPixmap && pPixmap->refcnt == 1)
        dixScreenRaisePixmapDestroy(pPixmap);
    if (pPixmap && pPixmap->drawable.pScreen && pPixmap->drawable.pScreen->DestroyPixmap)
        return pPixmap->drawable.pScreen->DestroyPixmap(pPixmap);
    return TRUE;
}

int
DoCreatePixmapReq(ClientPtr client, XID pid, XID drawable, CARD8 depth,
                  CARD16 width, CARD16 height)
{
    PixmapPtr pMap;
    DrawablePtr pDraw;
    DepthPtr pDepth;
    int rc;

    client->errorValue = pid;
    LEGAL_NEW_RESOURCE(pid, client);

    rc = dixLookupDrawable(&pDraw, drawable, client, M_ANY, DixGetAttrAccess);
    if (rc != Success)
        return rc;

    if (!width || !height) {
        client->errorValue = 0;
        return BadValue;
    }
    if (width > 32767 || height > 32767) {
        /* It is allowed to try and allocate a pixmap which is larger than
         * 32767 in either dimension. However, all of the framebuffer code
         * is buggy and does not reliably draw to such big pixmaps, basically
         * because the Region data structure operates with signed shorts
         * for the rectangles in it.
         *
         * Furthermore, several places in the X server computes the
         * size in bytes of the pixmap and tries to store it in an
         * integer. This integer can overflow and cause the allocated size
         * to be much smaller.
         *
         * So, such big pixmaps are rejected here with a BadAlloc
         */
        return BadAlloc;
    }
    if (depth != 1) {
        pDepth = pDraw->pScreen->allowedDepths;
        for (int i = 0; i < pDraw->pScreen->numDepths; i++, pDepth++) {
            if (pDepth->depth == depth)
                goto CreatePmap;
        }
        client->errorValue = depth;
        return BadValue;
    }
 CreatePmap:
    pMap = (PixmapPtr) (*pDraw->pScreen->CreatePixmap)
        (pDraw->pScreen, width, height, depth, 0);
    if (pMap) {
        pMap->drawable.serialNumber = NEXT_SERIAL_NUMBER;
        pMap->drawable.id = pid;
        /* security creation/labeling check */
        rc = XaceHookResourceAccess(client, pid, X11_RESTYPE_PIXMAP,
                                    pMap, X11_RESTYPE_NONE, NULL,
                                    DixCreateAccess);
        if (rc != Success) {
            dixDestroyPixmap(pMap, 0);
            return rc;
        }
        if (AddResource(pid, X11_RESTYPE_PIXMAP, (void *) pMap)) {
            return Success;
        }
        dixDestroyPixmap(pMap, 0);
    }
    return BadAlloc;
}

int
ProcCreatePixmap(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xCreatePixmapReq);
    X_REQUEST_FIELD_CARD32(pid);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD16(width);
    X_REQUEST_FIELD_CARD16(height);

    return DoCreatePixmapReq(client, stuff->pid, stuff->drawable, stuff->depth,
                             stuff->width, stuff->height);
}

int
ProcFreePixmap(ClientPtr client)
{
    PixmapPtr pMap;
    int rc;

    X_REQUEST_HEAD_STRUCT(xResourceReq);

    X_REQUEST_FIELD_CARD32(id);

    rc = dixLookupResourceByType((void **) &pMap, stuff->id, X11_RESTYPE_PIXMAP,
                                 client, DixDestroyAccess);
    if (rc == Success) {
        FreeResource(stuff->id, X11_RESTYPE_NONE);
        return Success;
    }
    else {
        client->errorValue = stuff->id;
        return rc;
    }
}

int
ProcCreateGC(ClientPtr client)
{
    int error, rc;
    GCPtr pGC;
    DrawablePtr pDraw;
    unsigned len;

    X_REQUEST_HEAD_AT_LEAST(xCreateGCReq);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(mask);
    X_REQUEST_REST_CARD32();

    client->errorValue = stuff->gc;
    LEGAL_NEW_RESOURCE(stuff->gc, client);
    rc = dixLookupDrawable(&pDraw, stuff->drawable, client, 0,
                           DixGetAttrAccess);
    if (rc != Success)
        return rc;

    len = client->req_len - bytes_to_int32(sizeof(xCreateGCReq));
    if (len != Ones(stuff->mask))
        return BadLength;
    pGC = (GCPtr) CreateGC(pDraw, stuff->mask, (XID *) &stuff[1], &error,
                          stuff->gc, client);
    if (error != Success)
        return error;
    if (!AddResource(stuff->gc, X11_RESTYPE_GC, (void *) pGC))
        return BadAlloc;
    return Success;
}

int
ProcChangeGC(ClientPtr client)
{
    GCPtr pGC;
    int result;
    unsigned len;

    X_REQUEST_HEAD_AT_LEAST(xChangeGCReq);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_FIELD_CARD32(mask);
    X_REQUEST_REST_CARD32();

    result = dixLookupGC(&pGC, stuff->gc, client, DixSetAttrAccess);
    if (result != Success)
        return result;

    len = client->req_len - bytes_to_int32(sizeof(xChangeGCReq));
    if (len != Ones(stuff->mask))
        return BadLength;

    return ChangeGCXIDs(client, pGC, stuff->mask, (CARD32 *) &stuff[1]);
}

int
ProcCopyGC(ClientPtr client)
{
    GCPtr dstGC;
    GCPtr pGC;
    int result;

    X_REQUEST_HEAD_STRUCT(xCopyGCReq);
    X_REQUEST_FIELD_CARD32(srcGC);
    X_REQUEST_FIELD_CARD32(dstGC);
    X_REQUEST_FIELD_CARD32(mask);

    result = dixLookupGC(&pGC, stuff->srcGC, client, DixGetAttrAccess);
    if (result != Success)
        return result;
    result = dixLookupGC(&dstGC, stuff->dstGC, client, DixSetAttrAccess);
    if (result != Success)
        return result;
    if ((dstGC->pScreen != pGC->pScreen) || (dstGC->depth != pGC->depth))
        return BadMatch;
    if (stuff->mask & ~GCAllBits) {
        client->errorValue = stuff->mask;
        return BadValue;
    }
    return CopyGC(pGC, dstGC, stuff->mask);
}

int
ProcSetDashes(ClientPtr client)
{
    GCPtr pGC;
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

    result = dixLookupGC(&pGC, stuff->gc, client, DixSetAttrAccess);
    if (result != Success)
        return result;

    /* If there's an error, either there's no sensible errorValue,
     * or there was a dash segment of 0. */
    client->errorValue = 0;
    return SetDashes(pGC, stuff->dashOffset, stuff->nDashes,
                     (unsigned char *) &stuff[1]);
}

int
ProcSetClipRectangles(ClientPtr client)
{
    int result;
    GCPtr pGC;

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
    result = dixLookupGC(&pGC, stuff->gc, client, DixSetAttrAccess);
    if (result != Success)
        return result;

    size_t nr = (client->req_len << 2) - sizeof(xSetClipRectanglesReq);
    if (nr & 4)
        return BadLength;
    nr >>= 3;
    return SetClipRects(pGC, stuff->xOrigin, stuff->yOrigin,
                        nr, (xRectangle *) &stuff[1], stuff->ordering);
}

int
ProcFreeGC(ClientPtr client)
{
    GCPtr pGC;
    int rc;

    X_REQUEST_HEAD_STRUCT(xResourceReq);

    if (client->swapped)
    X_REQUEST_FIELD_CARD32(id);

    rc = dixLookupGC(&pGC, stuff->id, client, DixDestroyAccess);
    if (rc != Success)
        return rc;

    FreeResource(stuff->id, X11_RESTYPE_NONE);
    return Success;
}

int
ProcClearToBackground(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xClearAreaReq);
    X_REQUEST_FIELD_CARD32(window);
    X_REQUEST_FIELD_CARD16(x);
    X_REQUEST_FIELD_CARD16(y);
    X_REQUEST_FIELD_CARD16(width);
    X_REQUEST_FIELD_CARD16(height);
    WindowPtr pWin;
    int rc;

    rc = dixLookupWindow(&pWin, stuff->window, client, DixWriteAccess);
    if (rc != Success)
        return rc;
    if (pWin->drawable.class == InputOnly) {
        client->errorValue = stuff->window;
        return BadMatch;
    }
    if ((stuff->exposures != xTrue) && (stuff->exposures != xFalse)) {
        client->errorValue = stuff->exposures;
        return BadValue;
    }
    (*pWin->drawable.pScreen->ClearToBackground) (pWin, stuff->x, stuff->y,
                                                  stuff->width, stuff->height,
                                                  (Bool) stuff->exposures);
    return Success;
}

/* send GraphicsExpose events, or a NoExpose event, based on the region */
void
SendGraphicsExpose(ClientPtr client, RegionPtr pRgn, XID drawable,
                     CARD8 major, CARD16 minor)
{
    if (pRgn && !RegionNil(pRgn)) {
        xEvent *pEvent;
        xEvent *pe;
        BoxPtr pBox;
        int numRects;

        numRects = RegionNumRects(pRgn);
        pBox = RegionRects(pRgn);
        if (!(pEvent = calloc(numRects, sizeof(xEvent))))
            return;
        pe = pEvent;

        for (int i = 1; i <= numRects; i++, pe++, pBox++) {
            pe->u.u.type = GraphicsExpose;
            pe->u.graphicsExposure.drawable = drawable;
            pe->u.graphicsExposure.x = pBox->x1;
            pe->u.graphicsExposure.y = pBox->y1;
            pe->u.graphicsExposure.width = pBox->x2 - pBox->x1;
            pe->u.graphicsExposure.height = pBox->y2 - pBox->y1;
            pe->u.graphicsExposure.count = numRects - i;
            pe->u.graphicsExposure.majorEvent = major;
            pe->u.graphicsExposure.minorEvent = minor;
        }
        /* GraphicsExpose is a "critical event", which TryClientEvents
         * handles specially. */
        TryClientEvents(client, NULL, pEvent, numRects,
                        (Mask) 0, NoEventMask, NullGrab);
        free(pEvent);
    }
    else {
        xEvent event = {
            .u.noExposure.drawable = drawable,
            .u.noExposure.majorEvent = major,
            .u.noExposure.minorEvent = minor
        };
        event.u.u.type = NoExpose;
        WriteEventsToClient(client, 1, &event);
    }
}

/**
 * @brief Apply decoded CopyArea fields to one physical drawable pair.
 */
int DoCopyAreaReq(ClientPtr client, XID srcDrawable, XID dstDrawable, XID gc,
                  int srcX, int srcY, int width, int height, int dstX, int dstY)
{
    DrawablePtr pDst;
    DrawablePtr pSrc;
    GCPtr pGC;
    RegionPtr pRgn;
    int rc = dixLookupDrawable(&pDst, dstDrawable, client, M_ANY, DixWriteAccess);

    if (rc != Success)
        return rc;
    rc = dixLookupGC(&pGC, gc, client, DixUseAccess);
    if (rc != Success)
        return rc;
    if ((pGC->depth != pDst->depth) || (pGC->pScreen != pDst->pScreen))
        return BadMatch;
    if (pGC->serialNumber != pDst->serialNumber)
        ValidateGC(pDst, pGC);

    if (dstDrawable != srcDrawable) {
        rc = dixLookupDrawable(&pSrc, srcDrawable, client, 0, DixReadAccess);
        if (rc != Success)
            return rc;
        if ((pDst->pScreen != pSrc->pScreen) || (pDst->depth != pSrc->depth)) {
            client->errorValue = dstDrawable;
            return BadMatch;
        }
    }
    else {
        pSrc = pDst;
    }

    pRgn = (*pGC->ops->CopyArea)(pSrc, pDst, pGC, srcX, srcY, width, height,
                                dstX, dstY);
    if (pGC->graphicsExposures) {
        SendGraphicsExpose(client, pRgn, dstDrawable, X_CopyArea, 0);
        if (pRgn)
            RegionDestroy(pRgn);
    }
    return Success;
}

int
ProcCopyArea(ClientPtr client)
{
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

    return DoCopyAreaReq(client, stuff->srcDrawable, stuff->dstDrawable,
                         stuff->gc, stuff->srcX, stuff->srcY, stuff->width,
                         stuff->height, stuff->dstX, stuff->dstY);
}

/**
 * @brief Apply decoded CopyPlane fields to one physical drawable pair.
 */
int DoCopyPlaneReq(ClientPtr client, XID srcDrawable, XID dstDrawable, XID gc,
                   int srcX, int srcY, int width, int height, int dstX,
                   int dstY, CARD32 bitPlane)
{
    DrawablePtr psrcDraw, pdstDraw;
    GCPtr pGC;
    RegionPtr pRgn;
    int rc = dixLookupDrawable(&pdstDraw, dstDrawable, client, M_ANY,
                               DixWriteAccess);

    if (rc != Success)
        return rc;
    rc = dixLookupGC(&pGC, gc, client, DixUseAccess);
    if (rc != Success)
        return rc;
    if ((pGC->depth != pdstDraw->depth) || (pGC->pScreen != pdstDraw->pScreen))
        return BadMatch;
    if (pGC->serialNumber != pdstDraw->serialNumber)
        ValidateGC(pdstDraw, pGC);

    if (dstDrawable != srcDrawable) {
        rc = dixLookupDrawable(&psrcDraw, srcDrawable, client, 0, DixReadAccess);
        if (rc != Success)
            return rc;
        if (pdstDraw->pScreen != psrcDraw->pScreen) {
            client->errorValue = dstDrawable;
            return BadMatch;
        }
    }
    else {
        psrcDraw = pdstDraw;
    }

    if (bitPlane == 0 || (bitPlane & (bitPlane - 1)) ||
        (bitPlane > (1L << (psrcDraw->depth - 1)))) {
        client->errorValue = bitPlane;
        return BadValue;
    }

    pRgn = (*pGC->ops->CopyPlane)(psrcDraw, pdstDraw, pGC, srcX, srcY, width,
                                 height, dstX, dstY, bitPlane);
    if (pGC->graphicsExposures) {
        SendGraphicsExpose(client, pRgn, dstDrawable, X_CopyPlane, 0);
        if (pRgn)
            RegionDestroy(pRgn);
    }
    return Success;
}

int
ProcCopyPlane(ClientPtr client)
{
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

    return DoCopyPlaneReq(client, stuff->srcDrawable, stuff->dstDrawable,
                          stuff->gc, stuff->srcX, stuff->srcY, stuff->width,
                          stuff->height, stuff->dstX, stuff->dstY,
                          stuff->bitPlane);
}

int DoPolyPointReq(ClientPtr client, XID drawable, XID gc,
                    CARD8 coordMode, int npoint, xPoint *points)
{
    DrawablePtr pDraw;
    GCPtr pGC;
    int rc;

    if ((coordMode != CoordModeOrigin) && (coordMode != CoordModePrevious)) {
        client->errorValue = coordMode;
        return BadValue;
    }

    rc = dixLookupDrawable(&pDraw, drawable, client, M_ANY, DixWriteAccess);
    if (rc != Success)
        return rc;
    rc = dixLookupGC(&pGC, gc, client, DixUseAccess);
    if (rc != Success)
        return rc;
    if ((pGC->depth != pDraw->depth) || (pGC->pScreen != pDraw->pScreen))
        return BadMatch;
    if (pGC->serialNumber != pDraw->serialNumber)
        ValidateGC(pDraw, pGC);
    if (npoint)
        (*pGC->ops->PolyPoint)(pDraw, pGC, coordMode, npoint, points);
    return Success;
}

int DoPolyLineReq(ClientPtr client, XID drawable, XID gc,
                  CARD8 coordMode, int npoint, xPoint *points)
{
    DrawablePtr pDraw;
    GCPtr pGC;
    int rc;

    if ((coordMode != CoordModeOrigin) && (coordMode != CoordModePrevious)) {
        client->errorValue = coordMode;
        return BadValue;
    }

    rc = dixLookupDrawable(&pDraw, drawable, client, M_ANY, DixWriteAccess);
    if (rc != Success)
        return rc;
    rc = dixLookupGC(&pGC, gc, client, DixUseAccess);
    if (rc != Success)
        return rc;
    if ((pGC->depth != pDraw->depth) || (pGC->pScreen != pDraw->pScreen))
        return BadMatch;
    if (pGC->serialNumber != pDraw->serialNumber)
        ValidateGC(pDraw, pGC);
    if (npoint > 1)
        (*pGC->ops->Polylines)(pDraw, pGC, coordMode, npoint,
                                 (DDXPointPtr) points);
    return Success;
}

int
ProcPolyPoint(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xPolyPointReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_REST_CARD16();

    int npoint = bytes_to_int32((client->req_len << 2) - sizeof(xPolyPointReq));
    return DoPolyPointReq(client, stuff->drawable, stuff->gc,
                          stuff->coordMode, npoint, (xPoint *) &stuff[1]);
}

int
ProcPolyLine(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xPolyLineReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_REST_CARD16();

    int npoint = bytes_to_int32((client->req_len << 2) - sizeof(xPolyLineReq));
    return DoPolyLineReq(client, stuff->drawable, stuff->gc,
                         stuff->coordMode, npoint, (xPoint *) &stuff[1]);
}

int ProcPolySegment(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xPolySegmentReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_REST_CARD16();

    int nsegs = ((client->req_len << 2) - sizeof(xPolySegmentReq)) >> 3;
    return DoPolySegmentReq(client, stuff->drawable, stuff->gc, nsegs,
                            (xSegment *) &stuff[1]);
}

int ProcPolyRectangle(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xPolyRectangleReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_REST_CARD16();

    int nrects = ((client->req_len << 2) - sizeof(xPolyRectangleReq)) >> 3;
    return DoPolyRectangleReq(client, stuff->drawable, stuff->gc, nrects,
                              (xRectangle *) &stuff[1]);
}

int ProcPolyArc(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xPolyArcReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_REST_CARD16();

    int narcs = ((client->req_len << 2) - sizeof(xPolyArcReq)) / sizeof(xArc);
    return DoPolyArcReq(client, stuff->drawable, stuff->gc, narcs,
                        (xArc *) &stuff[1]);
}

int ProcFillPoly(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xFillPolyReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_REST_CARD16();

    int count = bytes_to_int32((client->req_len << 2) - sizeof(xFillPolyReq));
    return DoFillPolyReq(client, stuff->drawable, stuff->gc, stuff->shape,
                         stuff->coordMode, count, (xPoint *) &stuff[1]);
}

int
DoPolyFillRectangleReq(ClientPtr client, XID drawable, XID gc,
                       int nrects, xRectangle *rects)
{
    DrawablePtr pDraw;
    GCPtr pGC;
    int rc;

    rc = dixLookupDrawable(&pDraw, drawable, client, M_ANY, DixWriteAccess);
    if (rc != Success)
        return rc;
    rc = dixLookupGC(&pGC, gc, client, DixUseAccess);
    if (rc != Success)
        return rc;
    if ((pGC->depth != pDraw->depth) || (pGC->pScreen != pDraw->pScreen))
        return BadMatch;
    if (pGC->serialNumber != pDraw->serialNumber)
        ValidateGC(pDraw, pGC);
    if (nrects)
        (*pGC->ops->PolyFillRect)(pDraw, pGC, nrects, rects);
    return Success;
}

int DoPolySegmentReq(ClientPtr client, XID drawable, XID gc,
                     int nsegs, xSegment *segs)
{
    DrawablePtr pDraw;
    GCPtr pGC;
    int rc;

    rc = dixLookupDrawable(&pDraw, drawable, client, M_ANY, DixWriteAccess);
    if (rc != Success)
        return rc;
    rc = dixLookupGC(&pGC, gc, client, DixUseAccess);
    if (rc != Success)
        return rc;
    if ((pGC->depth != pDraw->depth) || (pGC->pScreen != pDraw->pScreen))
        return BadMatch;
    if (pGC->serialNumber != pDraw->serialNumber)
        ValidateGC(pDraw, pGC);
    if (((client->req_len << 2) - sizeof(xPolySegmentReq)) & 4)
        return BadLength;
    if (nsegs)
        (*pGC->ops->PolySegment)(pDraw, pGC, nsegs, segs);
    return Success;
}

int DoPolyRectangleReq(ClientPtr client, XID drawable, XID gc,
                       int nrects, xRectangle *rects)
{
    DrawablePtr pDraw;
    GCPtr pGC;
    int rc;

    rc = dixLookupDrawable(&pDraw, drawable, client, M_ANY, DixWriteAccess);
    if (rc != Success)
        return rc;
    rc = dixLookupGC(&pGC, gc, client, DixUseAccess);
    if (rc != Success)
        return rc;
    if ((pGC->depth != pDraw->depth) || (pGC->pScreen != pDraw->pScreen))
        return BadMatch;
    if (pGC->serialNumber != pDraw->serialNumber)
        ValidateGC(pDraw, pGC);
    if (((client->req_len << 2) - sizeof(xPolyRectangleReq)) & 4)
        return BadLength;
    if (nrects)
        (*pGC->ops->PolyRectangle)(pDraw, pGC, nrects, rects);
    return Success;
}

int DoPolyArcReq(ClientPtr client, XID drawable, XID gc,
                 int narcs, xArc *arcs)
{
    DrawablePtr pDraw;
    GCPtr pGC;
    int rc;

    rc = dixLookupDrawable(&pDraw, drawable, client, M_ANY, DixWriteAccess);
    if (rc != Success)
        return rc;
    rc = dixLookupGC(&pGC, gc, client, DixUseAccess);
    if (rc != Success)
        return rc;
    if ((pGC->depth != pDraw->depth) || (pGC->pScreen != pDraw->pScreen))
        return BadMatch;
    if (pGC->serialNumber != pDraw->serialNumber)
        ValidateGC(pDraw, pGC);
    if (((client->req_len << 2) - sizeof(xPolyArcReq)) % sizeof(xArc))
        return BadLength;
    if (narcs)
        (*pGC->ops->PolyArc)(pDraw, pGC, narcs, arcs);
    return Success;
}

int DoFillPolyReq(ClientPtr client, XID drawable, XID gc, CARD8 shape,
                  CARD8 coordMode, int count, xPoint *points)
{
    DrawablePtr pDraw;
    GCPtr pGC;
    int rc;

    if ((shape != Complex) && (shape != Nonconvex) && (shape != Convex)) {
        client->errorValue = shape;
        return BadValue;
    }
    if ((coordMode != CoordModeOrigin) && (coordMode != CoordModePrevious)) {
        client->errorValue = coordMode;
        return BadValue;
    }

    rc = dixLookupDrawable(&pDraw, drawable, client, M_ANY, DixWriteAccess);
    if (rc != Success)
        return rc;
    rc = dixLookupGC(&pGC, gc, client, DixUseAccess);
    if (rc != Success)
        return rc;
    if ((pGC->depth != pDraw->depth) || (pGC->pScreen != pDraw->pScreen))
        return BadMatch;
    if (pGC->serialNumber != pDraw->serialNumber)
        ValidateGC(pDraw, pGC);
    if (count)
        (*pGC->ops->FillPolygon)(pDraw, pGC, shape, coordMode, count,
                                 (DDXPointPtr) points);
    return Success;
}

int DoPolyFillArcReq(ClientPtr client, XID drawable, XID gc,
                     int narcs, xArc *arcs)
{
    DrawablePtr pDraw;
    GCPtr pGC;
    int rc;

    rc = dixLookupDrawable(&pDraw, drawable, client, M_ANY, DixWriteAccess);
    if (rc != Success)
        return rc;
    rc = dixLookupGC(&pGC, gc, client, DixUseAccess);
    if (rc != Success)
        return rc;
    if ((pGC->depth != pDraw->depth) || (pGC->pScreen != pDraw->pScreen))
        return BadMatch;
    if (pGC->serialNumber != pDraw->serialNumber)
        ValidateGC(pDraw, pGC);
    if (((client->req_len << 2) - sizeof(xPolyFillArcReq)) % sizeof(xArc))
        return BadLength;
    if (narcs)
        (*pGC->ops->PolyFillArc)(pDraw, pGC, narcs, arcs);
    return Success;
}

int
ProcPolyFillRectangle(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xPolyPointReq);

    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_REST_CARD16();

    int things = (client->req_len << 2) - sizeof(xPolyFillRectangleReq);
    if (things & 4)
        return BadLength;
    things >>= 3;
    return DoPolyFillRectangleReq(client, stuff->drawable, stuff->gc, things,
                                  (xRectangle *) &stuff[1]);
}

int ProcPolyFillArc(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xPolyFillArcReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_REST_CARD16();

    int narcs = ((client->req_len << 2) - sizeof(xPolyFillArcReq)) / sizeof(xArc);
    return DoPolyFillArcReq(client, stuff->drawable, stuff->gc, narcs,
                            (xArc *) &stuff[1]);
}

/* 64-bit server notes: the protocol restricts padding of images to
 * 8-, 16-, or 32-bits. We would like to have 64-bits for the server
 * to use internally. Removes need for internal alignment checking.
 * All of the PutImage functions could be changed individually, but
 * as currently written, they call other routines which require things
 * to be 64-bit padded on scanlines, so we changed things here.
 * If an image would be padded differently for 64- versus 32-, then
 * copy each scanline to a 64-bit padded scanline.
 * Also, we need to make sure that the image is aligned on a 64-bit
 * boundary, even if the scanlines are padded to our satisfaction.
 */
int DoPutImageReq(ClientPtr client, XID drawable, XID gc, CARD8 depth,
              int dstX, int dstY, int width, int height,
              CARD8 leftPad, CARD8 format, char *image)
{
    GCPtr pGC;
    DrawablePtr pDraw;
    int rc = dixLookupDrawable(&pDraw, drawable, client, M_ANY, DixWriteAccess);

    if (rc != Success)
        return rc;
    rc = dixLookupGC(&pGC, gc, client, DixUseAccess);
    if (rc != Success)
        return rc;
    if ((pGC->depth != pDraw->depth) || (pGC->pScreen != pDraw->pScreen))
        return BadMatch;
    if (pGC->serialNumber != pDraw->serialNumber)
        ValidateGC(pDraw, pGC);

    size_t length;                /* length of scanline server padded */

    if (format == XYBitmap) {
        if ((depth != 1) ||
            (leftPad >= (unsigned int) screenInfo.bitmapScanlinePad))
            return BadMatch;
        length = BitmapBytePad(width + leftPad);
    }
    else if (format == XYPixmap) {
        if ((pDraw->depth != depth) ||
            (leftPad >= (unsigned int) screenInfo.bitmapScanlinePad))
            return BadMatch;
        length = BitmapBytePad(width + leftPad);
        length *= depth;
    }
    else if (format == ZPixmap) {
        if ((pDraw->depth != depth) || (leftPad != 0))
            return BadMatch;
        length = PixmapBytePad(width, depth);
    }
    else {
        client->errorValue = format;
        return BadValue;
    }

    if (height != 0 && length >= (INT32_MAX / height))
        return BadLength;

    if ((bytes_to_int32(length * height) +
         bytes_to_int32(sizeof(xPutImageReq))) != client->req_len)
        return BadLength;

    (*pGC->ops->PutImage) (pDraw, pGC, depth, dstX, dstY,
                           width, height, leftPad, format, image);

    return Success;
}

int
ProcPutImage(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xPutImageReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_FIELD_CARD16(width);
    X_REQUEST_FIELD_CARD16(height);
    X_REQUEST_FIELD_CARD16(dstX);
    X_REQUEST_FIELD_CARD16(dstY);

    return DoPutImageReq(client, stuff->drawable, stuff->gc, stuff->depth,
                         stuff->dstX, stuff->dstY, stuff->width, stuff->height,
                         stuff->leftPad, stuff->format, (char *) &stuff[1]);
}

/* size of buffer to use with GetImage, measured in bytes. There's obviously
 * a trade-off between the amount of heap used and the number of times the
 * ddx routine has to be called.
 */
#define IMAGE_BUFSIZE                (64*1024)

int
DoGetImage(ClientPtr client, int format, Drawable drawable,
           int x, int y, int width, int height,
           Mask planemask)
{
    DrawablePtr pDraw, pBoundingDraw;
    int linesPerBuf, rc;
    int linesDone;

    /* coordinates relative to the bounding drawable */
    int relx, rely;
    Mask plane = 0;
    RegionPtr pVisibleRegion = NULL;

    if ((format != XYPixmap) && (format != ZPixmap)) {
        client->errorValue = format;
        return BadValue;
    }
    rc = dixLookupDrawable(&pDraw, drawable, client, 0, DixReadAccess);
    if (rc != Success)
        return rc;

    xGetImageReply reply = { 0 };

    relx = x;
    rely = y;

    if (pDraw->type == DRAWABLE_WINDOW) {
        WindowPtr pWin = (WindowPtr) pDraw;

        /* "If the drawable is a window, the window must be viewable ... or a
         * BadMatch error results" */
        if (!pWin->viewable)
            return BadMatch;

        /* If the drawable is a window, the rectangle must be contained within
         * its bounds (including the border). */
        if (x < -wBorderWidth(pWin) ||
            x + width > wBorderWidth(pWin) + (int) pDraw->width ||
            y < -wBorderWidth(pWin) ||
            y + height > wBorderWidth(pWin) + (int) pDraw->height)
            return BadMatch;

        relx += pDraw->x;
        rely += pDraw->y;

        if (pDraw->pScreen->GetWindowPixmap) {
            PixmapPtr pPix = (*pDraw->pScreen->GetWindowPixmap) (pWin);

            pBoundingDraw = &pPix->drawable;
            relx -= pPix->screen_x;
            rely -= pPix->screen_y;
        }
        else {
            pBoundingDraw = (DrawablePtr) pDraw->pScreen->root;
        }

        reply.visual = wVisual(pWin);
    }
    else {
        pBoundingDraw = pDraw;
        reply.visual = None;
    }

    /* "If the drawable is a pixmap, the given rectangle must be wholly
     *  contained within the pixmap, or a BadMatch error results.  If the
     *  drawable is a window [...] it must be the case that if there were no
     *  inferiors or overlapping windows, the specified rectangle of the window
     *  would be fully visible on the screen and wholly contained within the
     *  outside edges of the window, or a BadMatch error results."
     *
     * We relax the window case slightly to mean that the rectangle must exist
     * within the bounds of the window's backing pixmap.  In particular, this
     * means that a GetImage request may succeed or fail with BadMatch depending
     * on whether any of its ancestor windows are redirected.  */
    if (relx < 0 || relx + width > (int) pBoundingDraw->width ||
        rely < 0 || rely + height > (int) pBoundingDraw->height)
        return BadMatch;

    reply.depth = pDraw->depth;

    size_t widthBytesLine, length;
    if (format == ZPixmap) {
        widthBytesLine = PixmapBytePad(width, pDraw->depth);
        length = widthBytesLine * height;
    }
    else {
        widthBytesLine = BitmapBytePad(width);
        plane = ((Mask) 1) << (pDraw->depth - 1);
        /* only planes asked for */
        length = widthBytesLine * height *
            Ones(planemask & (plane | (plane - 1)));
    }

    reply.length = bytes_to_int32(length);

    if (widthBytesLine == 0 || height == 0)
        linesPerBuf = 0;
    else if (widthBytesLine >= IMAGE_BUFSIZE)
        linesPerBuf = 1;
    else {
        linesPerBuf = IMAGE_BUFSIZE / widthBytesLine;
        if (linesPerBuf > height)
            linesPerBuf = height;
    }
    length = linesPerBuf * widthBytesLine;
    if (linesPerBuf < height) {
        /* we have to make sure intermediate buffers don't need padding */
        while ((linesPerBuf > 1) &&
               (length & ((1L << LOG2_BYTES_PER_SCANLINE_PAD) - 1))) {
            linesPerBuf--;
            length -= widthBytesLine;
        }
        while (length & ((1L << LOG2_BYTES_PER_SCANLINE_PAD) - 1)) {
            linesPerBuf++;
            length += widthBytesLine;
        }
    }

    if (pDraw->type == DRAWABLE_WINDOW) {
        pVisibleRegion = &((WindowPtr) pDraw)->borderClip;
        pDraw->pScreen->SourceValidate(pDraw, x, y, width, height,
                                       IncludeInferiors);
    }

    x_rpcbuf_t rpcbuf = { .swapped = client->swapped, .err_clear = TRUE };

    if (linesPerBuf == 0) {
        /* nothing to do */
    }
    else if (format == ZPixmap) {
        linesDone = 0;
        while (height - linesDone > 0) {
            size_t nlines = MIN(linesPerBuf, height - linesDone);

            char *pBuf = x_rpcbuf_reserve(&rpcbuf, (nlines * widthBytesLine));
            if (!pBuf) {
                x_rpcbuf_clear(&rpcbuf);
                return BadAlloc;
            }

            (*pDraw->pScreen->GetImage) (pDraw,
                                         x,
                                         y + linesDone,
                                         width,
                                         nlines,
                                         format, planemask, (void *) pBuf);
            if (pVisibleRegion)
                XaceCensorImage(client, pVisibleRegion, widthBytesLine,
                                pDraw, x, y + linesDone, width,
                                nlines, format, pBuf);

            /* Note that we DO NOT byte swap here */
            linesDone += nlines;
        }
    }
    else {                      /* XYPixmap */

        for (; plane; plane >>= 1) {
            if (planemask & plane) {
                linesDone = 0;
                while (height - linesDone > 0) {
                    size_t nlines = MIN(linesPerBuf, height - linesDone);

                    char *pBuf = x_rpcbuf_reserve(&rpcbuf, (nlines * widthBytesLine));
                    if (!pBuf) {
                        x_rpcbuf_clear(&rpcbuf);
                        return BadAlloc;
                    }

                    (*pDraw->pScreen->GetImage) (pDraw,
                                                 x,
                                                 y + linesDone,
                                                 width,
                                                 nlines,
                                                 format, plane, (void *) pBuf);
                    if (pVisibleRegion)
                        XaceCensorImage(client, pVisibleRegion,
                                        widthBytesLine,
                                        pDraw, x, y + linesDone, width,
                                        nlines, format, pBuf);

                    /* Note that we DO NOT byte swap here */
                    linesDone += nlines;
                }
            }
        }
    }

    X_REPLY_FIELD_CARD32(visual);

    return X_SEND_REPLY_WITH_RPCBUF(client, reply, rpcbuf);
}

int
ProcGetImage(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xGetImageReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD16(x);
    X_REQUEST_FIELD_CARD16(y);
    X_REQUEST_FIELD_CARD16(width);
    X_REQUEST_FIELD_CARD16(height);
    X_REQUEST_FIELD_CARD32(planeMask);

    return DoGetImage(client, stuff->format, stuff->drawable,
                      stuff->x, stuff->y,
                      (int) stuff->width, (int) stuff->height,
                      stuff->planeMask);
}

/**
 * @brief Apply a decoded PolyText request to one physical drawable.
 *
 * Shared by ProcPolyText() and PanoramiXPolyText{8,16}().
 */
int DoPolyTextReq(ClientPtr client, XID drawable, XID gc, int x, int y,
                  CARD8 reqType, unsigned char *text, unsigned char *endReq)
{
    DrawablePtr pDraw;
    GCPtr pGC;
    int rc = dixLookupDrawable(&pDraw, drawable, client, M_ANY, DixWriteAccess);

    if (rc != Success)
        return rc;
    rc = dixLookupGC(&pGC, gc, client, DixUseAccess);
    if (rc != Success)
        return rc;
    if ((pGC->depth != pDraw->depth) || (pGC->pScreen != pDraw->pScreen))
        return BadMatch;
    if (pGC->serialNumber != pDraw->serialNumber)
        ValidateGC(pDraw, pGC);

    return PolyText(client, pDraw, pGC, text, endReq, x, y, reqType, drawable);
}

int ProcPolyText(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xPolyTextReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_FIELD_CARD16(x);
    X_REQUEST_FIELD_CARD16(y);

    char *text;
    size_t text_len;
    X_REQUEST_VAR_BEGIN();
    X_REQUEST_VAR_REST(text, text_len);
    X_REQUEST_VAR_END();

    return DoPolyTextReq(client, stuff->drawable, stuff->gc, stuff->x,
                         stuff->y, stuff->reqType, (unsigned char *) text,
                         (unsigned char *) text + text_len);
}

/**
 * @brief Apply a decoded ImageText request to one physical drawable.
 *
 * Shared by ProcImageText{8,16}() and PanoramiXImageText{8,16}().
 */
int DoImageTextReq(ClientPtr client, XID drawable, XID gc, int nChars,
                   unsigned char *text, int x, int y, CARD8 reqType)
{
    DrawablePtr pDraw;
    GCPtr pGC;
    int rc = dixLookupDrawable(&pDraw, drawable, client, M_ANY, DixWriteAccess);

    if (rc != Success)
        return rc;
    rc = dixLookupGC(&pGC, gc, client, DixUseAccess);
    if (rc != Success)
        return rc;
    if ((pGC->depth != pDraw->depth) || (pGC->pScreen != pDraw->pScreen))
        return BadMatch;
    if (pGC->serialNumber != pDraw->serialNumber)
        ValidateGC(pDraw, pGC);

    return ImageText(client, pDraw, pGC, nChars, text, x, y, reqType, drawable);
}

int ProcImageText8(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xImageTextReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_FIELD_CARD16(x);
    X_REQUEST_FIELD_CARD16(y);

    char *chars;
    X_REQUEST_VAR_BEGIN();
    X_REQUEST_VAR_FIELD(chars, stuff->nChars);
    X_REQUEST_VAR_END();

    return DoImageTextReq(client, stuff->drawable, stuff->gc, stuff->nChars,
                          (unsigned char *) chars, stuff->x, stuff->y,
                          stuff->reqType);
}

int ProcImageText16(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xImageTextReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD32(gc);
    X_REQUEST_FIELD_CARD16(x);
    X_REQUEST_FIELD_CARD16(y);

    char *chars;
    X_REQUEST_VAR_BEGIN();
    X_REQUEST_VAR_FIELD(chars, stuff->nChars << 1);
    X_REQUEST_VAR_END();

    return DoImageTextReq(client, stuff->drawable, stuff->gc, stuff->nChars,
                          (unsigned char *) chars, stuff->x, stuff->y,
                          stuff->reqType);
}

int
DoCreateColormapReq(ClientPtr client, XID mid, XID window, VisualID visual,
                    CARD8 alloc)
{
    ColormapPtr pmap;
    WindowPtr pWin;
    ScreenPtr pScreen;
    int result;

    if ((alloc != AllocNone) && (alloc != AllocAll)) {
        client->errorValue = alloc;
        return BadValue;
    }
    LEGAL_NEW_RESOURCE(mid, client);
    result = dixLookupWindow(&pWin, window, client, DixGetAttrAccess);
    if (result != Success) {
        return result;
    }

    pScreen = pWin->drawable.pScreen;
    for (int i = 0; i < pScreen->numVisuals; i++) {
        VisualPtr pVisual = &pScreen->visuals[i];

        if (pVisual->vid != visual) {
            continue;
        }
        return dixCreateColormap(mid, pScreen, pVisual, &pmap, (int) alloc,
                                 client);
    }
    client->errorValue = visual;
    return BadMatch;
}

int
ProcCreateColormap(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xCreateColormapReq);
    X_REQUEST_FIELD_CARD32(mid);
    X_REQUEST_FIELD_CARD32(window);
    X_REQUEST_FIELD_CARD32(visual);

    return DoCreateColormapReq(client, stuff->mid, stuff->window,
                               stuff->visual, stuff->alloc);
}

int
DoFreeColormapReq(ClientPtr client, XID id)
{
    ColormapPtr pmap;
    int rc;

    rc = dixLookupResourceByType((void **) &pmap, id, X11_RESTYPE_COLORMAP,
                                 client, DixDestroyAccess);
    if (rc != Success) {
        client->errorValue = id;
        return rc;
    }
    /* Freeing a default colormap is a no-op */
    if (!(pmap->flags & CM_IsDefault)) {
        FreeResource(id, X11_RESTYPE_NONE);
    }
    return Success;
}

int
ProcFreeColormap(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xResourceReq);
    X_REQUEST_FIELD_CARD32(id);

    return DoFreeColormapReq(client, stuff->id);
}

int
DoCopyColormapAndFreeReq(ClientPtr client, XID mid, XID srcCmap)
{
    ColormapPtr pSrcMap;
    int rc;

    LEGAL_NEW_RESOURCE(mid, client);
    rc = dixLookupResourceByType((void **) &pSrcMap, srcCmap,
                                 X11_RESTYPE_COLORMAP, client,
                                 DixReadAccess | DixRemoveAccess);
    if (rc == Success) {
        return CopyColormapAndFree(mid, pSrcMap, client->index);
    }
    client->errorValue = srcCmap;
    return rc;
}

int
ProcCopyColormapAndFree(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xCopyColormapAndFreeReq);
    X_REQUEST_FIELD_CARD32(mid);
    X_REQUEST_FIELD_CARD32(srcCmap);

    return DoCopyColormapAndFreeReq(client, stuff->mid, stuff->srcCmap);
}

int
DoInstallColormapReq(ClientPtr client, XID id)
{
    ColormapPtr pcmp;
    int rc;

    rc = dixLookupResourceByType((void **) &pcmp, id, X11_RESTYPE_COLORMAP,
                                 client, DixInstallAccess);
    if (rc != Success) {
        goto out;
    }

    rc = dixCallScreenAccessCallback(client, pcmp->pScreen, DixSetAttrAccess);
    if (rc != Success) {
        if (rc == BadValue) {
            rc = BadColor;
        }
        goto out;
    }

    (*(pcmp->pScreen->InstallColormap)) (pcmp);
    return Success;

 out:
    client->errorValue = id;
    return rc;
}

int
ProcInstallColormap(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xResourceReq);
    X_REQUEST_FIELD_CARD32(id);

    return DoInstallColormapReq(client, stuff->id);
}

int
DoUninstallColormapReq(ClientPtr client, XID id)
{
    ColormapPtr pcmp;
    int rc;

    rc = dixLookupResourceByType((void **) &pcmp, id, X11_RESTYPE_COLORMAP,
                                 client, DixUninstallAccess);
    if (rc != Success) {
        goto out;
    }

    rc = dixCallScreenAccessCallback(client, pcmp->pScreen, DixSetAttrAccess);
    if (rc != Success) {
        if (rc == BadValue) {
            rc = BadColor;
        }
        goto out;
    }

    if (pcmp->mid != pcmp->pScreen->defColormap) {
        (*(pcmp->pScreen->UninstallColormap)) (pcmp);
    }
    return Success;

 out:
    client->errorValue = id;
    return rc;
}

int
ProcUninstallColormap(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xResourceReq);
    X_REQUEST_FIELD_CARD32(id);

    return DoUninstallColormapReq(client, stuff->id);
}

int
ProcListInstalledColormaps(ClientPtr client)
{
    int rc;
    WindowPtr pWin;

    X_REQUEST_HEAD_STRUCT(xResourceReq);

    X_REQUEST_FIELD_CARD32(id);

    rc = dixLookupWindow(&pWin, stuff->id, client, DixGetAttrAccess);
    if (rc != Success)
        return rc;

    rc = dixCallScreenAccessCallback(client, pWin->drawable.pScreen, DixGetAttrAccess);
    if (rc != Success)
        return rc;

    Colormap *cm = calloc(pWin->drawable.pScreen->maxInstalledCmaps,
                          sizeof(Colormap));
    if (!cm)
        return BadAlloc;

    const ScreenPtr pScreen = pWin->drawable.pScreen;
    const int nummaps = pScreen->ListInstalledColormaps(pScreen, cm);

    x_rpcbuf_t rpcbuf = { .swapped = client->swapped, .err_clear = TRUE };
    x_rpcbuf_write_CARD32s(&rpcbuf, cm, nummaps); /* Colormap is an XID, thus CARD32  */
    free(cm);

    xListInstalledColormapsReply reply = {
        .nColormaps = nummaps,
    };

    X_REPLY_FIELD_CARD16(nColormaps);

    return X_SEND_REPLY_WITH_RPCBUF(client, reply, rpcbuf);
}

int dixAllocColor(ClientPtr client, Colormap cmap, CARD16 *red,
                  CARD16 *green, CARD16 *blue, CARD32 *pixel)
{
    ColormapPtr pmap;
    int rc = dixLookupResourceByType((void **) &pmap,
                                     cmap,
                                     X11_RESTYPE_COLORMAP,
                                     client,
                                     DixAddAccess);
    if (rc != Success)
        return rc;

    return AllocColor(pmap, red, green, blue, pixel, client->index);
}

int
ProcAllocColor(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xAllocColorReq);

    X_REQUEST_FIELD_CARD32(cmap);
    X_REQUEST_FIELD_CARD16(red);
    X_REQUEST_FIELD_CARD16(green);
    X_REQUEST_FIELD_CARD16(blue);

    xAllocColorReply reply = {
        .red = stuff->red,
        .green = stuff->green,
        .blue = stuff->blue,
    };

    int rc = dixAllocColor(client, stuff->cmap,
                           &reply.red, &reply.green, &reply.blue, &reply.pixel);
    if (rc != Success) {
        client->errorValue = stuff->cmap;
        return rc;
    }

    X_REPLY_FIELD_CARD16(red);
    X_REPLY_FIELD_CARD16(green);
    X_REPLY_FIELD_CARD16(blue);
    X_REPLY_FIELD_CARD32(pixel);

    return X_SEND_REPLY_SIMPLE(client, reply);
}

int DoAllocNamedColorReq(ClientPtr client, XID cmap, CARD16 nbytes, char *name)
{
    ColormapPtr pcmp;
    int rc;

    rc = dixLookupResourceByType((void **) &pcmp, cmap, X11_RESTYPE_COLORMAP,
                                 client, DixAddAccess);
    if (rc != Success) {
        client->errorValue = cmap;
        return rc;
    }

    xAllocNamedColorReply reply = { 0 };
    if (!dixLookupBuiltinColor(name, nbytes,
                               &reply.exactRed, &reply.exactGreen,
                               &reply.exactBlue)) {
        return BadName;
    }

    reply.screenRed = reply.exactRed;
    reply.screenGreen = reply.exactGreen;
    reply.screenBlue = reply.exactBlue;

    rc = AllocColor(pcmp, &reply.screenRed, &reply.screenGreen,
                    &reply.screenBlue, &reply.pixel, client->index);
    if (rc != Success) {
        return rc;
    }

    X_REPLY_FIELD_CARD32(pixel);
    X_REPLY_FIELD_CARD16(exactRed);
    X_REPLY_FIELD_CARD16(exactGreen);
    X_REPLY_FIELD_CARD16(exactBlue);
    X_REPLY_FIELD_CARD16(screenRed);
    X_REPLY_FIELD_CARD16(screenGreen);
    X_REPLY_FIELD_CARD16(screenBlue);

    /* if PanoramiX is active, and this isn't the master screen, keep radio silence */
    if (PanoramiXIsSlaveScreen(pcmp->pScreen)) {
        return Success;
    }
    return X_SEND_REPLY_SIMPLE(client, reply);
}

int ProcAllocNamedColor(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xAllocNamedColorReq);
    X_REQUEST_FIELD_CARD32(cmap);
    X_REQUEST_FIELD_CARD16(nbytes);

    char *name;
    X_REQUEST_VAR_BEGIN();
    X_REQUEST_VAR_FIELD(name, stuff->nbytes);
    X_REQUEST_VAR_END();

    return DoAllocNamedColorReq(client, stuff->cmap, stuff->nbytes, name);
}

int DoAllocColorCellsReq(ClientPtr client, XID cmap, CARD16 colors, CARD16 planes,
                     CARD8 contiguous)
{
    ColormapPtr pcmp;
    int rc;

    rc = dixLookupResourceByType((void **) &pcmp, cmap, X11_RESTYPE_COLORMAP,
                                 client, DixAddAccess);
    if (rc != Success) {
        client->errorValue = cmap;
        return rc;
    }

    int npixels = colors;
    if (!npixels) {
        client->errorValue = npixels;
        return BadValue;
    }
    if (contiguous != xTrue && contiguous != xFalse) {
        client->errorValue = contiguous;
        return BadValue;
    }
    int nmasks = planes;

    x_rpcbuf_t rpcbuf = { .swapped = client->swapped, .err_clear = TRUE };
    Pixel *ppixels = x_rpcbuf_reserve_CARD32s(
        &rpcbuf, (size_t) npixels + (size_t) nmasks);
    if (!ppixels) {
        return BadAlloc;
    }
    Pixel *pmasks = ppixels + npixels;

    rc = AllocColorCells(client, pcmp, npixels, nmasks, (Bool) contiguous,
                         ppixels, pmasks);
    if (rc != Success) {
        x_rpcbuf_clear(&rpcbuf);
        return rc;
    }

    if (!PanoramiXIsMasterScreen(pcmp->pScreen)) {
        x_rpcbuf_clear(&rpcbuf);
        return Success;
    }
    xAllocColorCellsReply reply = {
        .nPixels = npixels,
        .nMasks = nmasks
    };
    X_REPLY_FIELD_CARD16(nPixels);
    X_REPLY_FIELD_CARD16(nMasks);
    return X_SEND_REPLY_WITH_RPCBUF(client, reply, rpcbuf);
}

int ProcAllocColorCells(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xAllocColorCellsReq);
    X_REQUEST_FIELD_CARD32(cmap);
    X_REQUEST_FIELD_CARD16(colors);
    X_REQUEST_FIELD_CARD16(planes);

    return DoAllocColorCellsReq(client, stuff->cmap, stuff->colors,
                                stuff->planes, stuff->contiguous);
}

int DoAllocColorPlanesReq(ClientPtr client, XID cmap, CARD16 colors, CARD16 red,
                      CARD16 green, CARD16 blue, CARD8 contiguous)
{
    ColormapPtr pcmp;
    int rc;

    rc = dixLookupResourceByType((void **) &pcmp, cmap, X11_RESTYPE_COLORMAP,
                                 client, DixAddAccess);
    if (rc != Success) {
        client->errorValue = cmap;
        return rc;
    }

    int npixels = colors;
    if (!npixels) {
        client->errorValue = npixels;
        return BadValue;
    }
    if (contiguous != xTrue && contiguous != xFalse) {
        client->errorValue = contiguous;
        return BadValue;
    }

    xAllocColorPlanesReply reply = {
        .nPixels = npixels
    };
    x_rpcbuf_t rpcbuf = { .swapped = client->swapped, .err_clear = TRUE };
    Pixel *ppixels = x_rpcbuf_reserve_CARD32s(&rpcbuf, (size_t) npixels);
    if (!ppixels) {
        return BadAlloc;
    }

    rc = AllocColorPlanes(client->index, pcmp, npixels, (int) red, (int) green,
                          (int) blue, (Bool) contiguous, ppixels,
                          &reply.redMask, &reply.greenMask, &reply.blueMask);
    if (rc != Success) {
        x_rpcbuf_clear(&rpcbuf);
        return rc;
    }

    if (!PanoramiXIsMasterScreen(pcmp->pScreen)) {
        x_rpcbuf_clear(&rpcbuf);
        return Success;
    }
    X_REPLY_FIELD_CARD16(nPixels);
    X_REPLY_FIELD_CARD32(redMask);
    X_REPLY_FIELD_CARD32(greenMask);
    X_REPLY_FIELD_CARD32(blueMask);
    return X_SEND_REPLY_WITH_RPCBUF(client, reply, rpcbuf);
}

int ProcAllocColorPlanes(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xAllocColorPlanesReq);
    X_REQUEST_FIELD_CARD32(cmap);
    X_REQUEST_FIELD_CARD16(colors);
    X_REQUEST_FIELD_CARD16(red);
    X_REQUEST_FIELD_CARD16(green);
    X_REQUEST_FIELD_CARD16(blue);

    return DoAllocColorPlanesReq(client, stuff->cmap, stuff->colors,
                                 stuff->red, stuff->green, stuff->blue,
                                 stuff->contiguous);
}

int DoFreeColorsReq(ClientPtr client, XID cmap, CARD32 planeMask, int count,
                Pixel *pixels)
{
    ColormapPtr pcmp;
    int rc;

    rc = dixLookupResourceByType((void **) &pcmp, cmap, X11_RESTYPE_COLORMAP,
                                 client, DixRemoveAccess);
    if (rc != Success) {
        client->errorValue = cmap;
        return rc;
    }
    if (pcmp->flags & CM_AllAllocated) {
        return BadAccess;
    }

    return FreeColors(pcmp, client->index, count, pixels, (Pixel) planeMask);
}

int ProcFreeColors(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xFreeColorsReq);
    X_REQUEST_FIELD_CARD32(cmap);
    X_REQUEST_FIELD_CARD32(planeMask);
    X_REQUEST_REST_CARD32();

    int count = bytes_to_int32((client->req_len << 2) - sizeof(xFreeColorsReq));
    return DoFreeColorsReq(client, stuff->cmap, stuff->planeMask, count,
                           (Pixel *) &stuff[1]);
}

int DoStoreColorsReq(ClientPtr client, XID cmap, int count, xColorItem *items)
{
    ColormapPtr pcmp;
    int rc;

    rc = dixLookupResourceByType((void **) &pcmp, cmap, X11_RESTYPE_COLORMAP,
                                 client, DixWriteAccess);
    if (rc != Success) {
        client->errorValue = cmap;
        return rc;
    }

    return StoreColors(pcmp, count, items, client);
}

int ProcStoreColors(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xStoreColorsReq);
    X_REQUEST_FIELD_CARD32(cmap);

    ColormapPtr pcmp;
    int rc = dixLookupResourceByType((void **) &pcmp, stuff->cmap,
                                     X11_RESTYPE_COLORMAP, client,
                                     DixWriteAccess);
    if (rc != Success) {
        client->errorValue = stuff->cmap;
        return rc;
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

    return DoStoreColorsReq(client, stuff->cmap, count, items);
}

int DoStoreNamedColorReq(ClientPtr client, XID cmap, CARD32 pixel, CARD8 flags,
                     CARD16 nbytes, char *name)
{
    ColormapPtr pcmp;
    int rc;

    rc = dixLookupResourceByType((void **) &pcmp, cmap, X11_RESTYPE_COLORMAP,
                                 client, DixWriteAccess);
    if (rc != Success) {
        client->errorValue = cmap;
        return rc;
    }

    xColorItem def;
    if (dixLookupBuiltinColor(name, nbytes, &def.red, &def.green, &def.blue)) {
        def.flags = flags;
        def.pixel = pixel;
        return StoreColors(pcmp, 1, &def, client);
    }

    return BadName;
}

int ProcStoreNamedColor(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xStoreNamedColorReq);
    X_REQUEST_FIELD_CARD32(cmap);
    X_REQUEST_FIELD_CARD32(pixel);
    X_REQUEST_FIELD_CARD16(nbytes);

    char *name;
    X_REQUEST_VAR_BEGIN();
    X_REQUEST_VAR_FIELD(name, stuff->nbytes);
    X_REQUEST_VAR_END();

    return DoStoreNamedColorReq(client, stuff->cmap, stuff->pixel,
                                stuff->flags, stuff->nbytes, name);
}

int
ProcQueryColors(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xQueryColorsReq);

    X_REQUEST_FIELD_CARD32(cmap);
    X_REQUEST_REST_CARD32();

    ColormapPtr pcmp;
    int rc;

    rc = dixLookupResourceByType((void **) &pcmp, stuff->cmap, X11_RESTYPE_COLORMAP,
                                 client, DixReadAccess);
    if (rc == Success) {
        int count;
        count =
            bytes_to_int32((client->req_len << 2) - sizeof(xQueryColorsReq));

        x_rpcbuf_t rpcbuf = { .swapped = client->swapped, .err_clear = TRUE };
        xrgb *prgbs = (xrgb *) x_rpcbuf_reserve_CARD16s(&rpcbuf, (size_t) count * 4);
        if (!prgbs && count)
            return BadAlloc;
        if ((rc =
             QueryColors(pcmp, count, (Pixel *) &stuff[1], prgbs, client))) {
            x_rpcbuf_clear(&rpcbuf);
            return rc;
        }

        xQueryColorsReply reply = {
            .nColors = count
        };

        if (client->swapped) {
            swaps(&reply.nColors);
        }

        return X_SEND_REPLY_WITH_RPCBUF(client, reply, rpcbuf);
    }
    else {
        client->errorValue = stuff->cmap;
        return rc;
    }
}

int
ProcLookupColor(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xLookupColorReq);

    X_REQUEST_FIELD_CARD32(cmap);
    X_REQUEST_FIELD_CARD16(nbytes);

    char *name;
    X_REQUEST_VAR_BEGIN();
    X_REQUEST_VAR_FIELD(name, stuff->nbytes);
    X_REQUEST_VAR_END();

    ColormapPtr pcmp;
    int rc = dixLookupResourceByType((void **) &pcmp, stuff->cmap, X11_RESTYPE_COLORMAP,
                                 client, DixReadAccess);
    if (rc != Success) {
        client->errorValue = stuff->cmap;
        return rc;
    }

    CARD16 exactRed, exactGreen, exactBlue;
    if (!dixLookupBuiltinColor(name,
                               stuff->nbytes,
                               &exactRed,
                               &exactGreen,
                               &exactBlue))
        return BadName;

    xLookupColorReply reply = {
        .exactRed = exactRed,
        .exactGreen = exactGreen,
        .exactBlue = exactBlue,
        .screenRed = exactRed,
        .screenGreen = exactGreen,
        .screenBlue = exactBlue
    };

    pcmp->pScreen->ResolveColor(&reply.screenRed,
                                &reply.screenGreen,
                                &reply.screenBlue,
                                pcmp->pVisual);

    X_REPLY_FIELD_CARD16(exactRed);
    X_REPLY_FIELD_CARD16(exactGreen);
    X_REPLY_FIELD_CARD16(exactBlue);
    X_REPLY_FIELD_CARD16(screenRed);
    X_REPLY_FIELD_CARD16(screenGreen);
    X_REPLY_FIELD_CARD16(screenBlue);

    return X_SEND_REPLY_SIMPLE(client, reply);
}

int
ProcCreateCursor(ClientPtr client)
{
    CursorPtr pCursor;
    PixmapPtr src;
    PixmapPtr msk;
    unsigned char *srcbits;
    unsigned short width, height;
    CursorMetricRec cm;
    int rc;

    X_REQUEST_HEAD_STRUCT(xCreateCursorReq);
    X_REQUEST_FIELD_CARD32(cid);
    X_REQUEST_FIELD_CARD32(source);
    X_REQUEST_FIELD_CARD32(mask);
    X_REQUEST_FIELD_CARD16(foreRed);
    X_REQUEST_FIELD_CARD16(foreGreen);
    X_REQUEST_FIELD_CARD16(foreBlue);
    X_REQUEST_FIELD_CARD16(backRed);
    X_REQUEST_FIELD_CARD16(backGreen);
    X_REQUEST_FIELD_CARD16(backBlue);
    X_REQUEST_FIELD_CARD16(x);
    X_REQUEST_FIELD_CARD16(y);
    LEGAL_NEW_RESOURCE(stuff->cid, client);

    rc = dixLookupResourceByType((void **) &src, stuff->source, X11_RESTYPE_PIXMAP,
                                 client, DixReadAccess);
    if (rc != Success) {
        client->errorValue = stuff->source;
        return rc;
    }

    if (src->drawable.depth != 1)
        return (BadMatch);

    /* Find and validate cursor mask pixmap, if one is provided */
    if (stuff->mask != None) {
        rc = dixLookupResourceByType((void **) &msk, stuff->mask, X11_RESTYPE_PIXMAP,
                                     client, DixReadAccess);
        if (rc != Success) {
            client->errorValue = stuff->mask;
            return rc;
        }

        if (src->drawable.width != msk->drawable.width
            || src->drawable.height != msk->drawable.height
            || src->drawable.depth != 1 || msk->drawable.depth != 1)
            return BadMatch;
    }
    else
        msk = NULL;

    width = src->drawable.width;
    height = src->drawable.height;

    if (stuff->x > width || stuff->y > height)
        return BadMatch;

    srcbits = calloc(BitmapBytePad(width), height);
    if (!srcbits)
        return BadAlloc;

    size_t n = BitmapBytePad(width) * height;

    unsigned char *mskbits = calloc(1, n);
    if (!mskbits) {
        free(srcbits);
        return BadAlloc;
    }

    (*src->drawable.pScreen->GetImage) ((DrawablePtr) src, 0, 0, width, height,
                                        XYPixmap, 1, (void *) srcbits);
    if (msk == (PixmapPtr) NULL) {
        unsigned char *bits = mskbits;

        while (--n >= 0)
            *bits++ = ~0;
    }
    else {
        /* zeroing the (pad) bits helps some ddx cursor handling */
        memset((char *) mskbits, 0, n);
        (*msk->drawable.pScreen->GetImage) ((DrawablePtr) msk, 0, 0, width,
                                            height, XYPixmap, 1,
                                            (void *) mskbits);
    }
    cm.width = width;
    cm.height = height;
    cm.xhot = stuff->x;
    cm.yhot = stuff->y;
    rc = AllocARGBCursor(srcbits, mskbits, NULL, &cm,
                         stuff->foreRed, stuff->foreGreen, stuff->foreBlue,
                         stuff->backRed, stuff->backGreen, stuff->backBlue,
                         &pCursor, client, stuff->cid);

    if (rc != Success)
        return rc;
    if (!AddResource(stuff->cid, X11_RESTYPE_CURSOR, (void *) pCursor))
        return BadAlloc;

    return Success;
}

int
ProcCreateGlyphCursor(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xCreateGlyphCursorReq);

    X_REQUEST_FIELD_CARD32(cid);
    X_REQUEST_FIELD_CARD32(source);
    X_REQUEST_FIELD_CARD32(mask);
    X_REQUEST_FIELD_CARD16(sourceChar);
    X_REQUEST_FIELD_CARD16(maskChar);
    X_REQUEST_FIELD_CARD16(foreRed);
    X_REQUEST_FIELD_CARD16(foreGreen);
    X_REQUEST_FIELD_CARD16(foreBlue);
    X_REQUEST_FIELD_CARD16(backRed);
    X_REQUEST_FIELD_CARD16(backGreen);
    X_REQUEST_FIELD_CARD16(backBlue);

    CursorPtr pCursor;
    int res;

    LEGAL_NEW_RESOURCE(stuff->cid, client);

    res = AllocGlyphCursor(stuff->source, stuff->sourceChar,
                           stuff->mask, stuff->maskChar,
                           stuff->foreRed, stuff->foreGreen, stuff->foreBlue,
                           stuff->backRed, stuff->backGreen, stuff->backBlue,
                           &pCursor, client, stuff->cid);
    if (res != Success)
        return res;
    if (AddResource(stuff->cid, X11_RESTYPE_CURSOR, (void *) pCursor))
        return Success;
    return BadAlloc;
}

int
ProcFreeCursor(ClientPtr client)
{
    CursorPtr pCursor;
    int rc;

    X_REQUEST_HEAD_STRUCT(xResourceReq);

    X_REQUEST_FIELD_CARD32(id);

    rc = dixLookupResourceByType((void **) &pCursor, stuff->id, X11_RESTYPE_CURSOR,
                                 client, DixDestroyAccess);
    if (rc == Success) {
        if (pCursor == rootCursor) {
            client->errorValue = stuff->id;
            return BadCursor;
        }
        FreeResource(stuff->id, X11_RESTYPE_NONE);
        return Success;
    }
    else {
        client->errorValue = stuff->id;
        return rc;
    }
}

int
ProcQueryBestSize(ClientPtr client)
{
    DrawablePtr pDraw;
    ScreenPtr pScreen;
    int rc;

    X_REQUEST_HEAD_STRUCT(xQueryBestSizeReq);
    X_REQUEST_FIELD_CARD32(drawable);
    X_REQUEST_FIELD_CARD16(width);
    X_REQUEST_FIELD_CARD16(height);

    if ((stuff->class != CursorShape) &&
        (stuff->class != TileShape) && (stuff->class != StippleShape)) {
        client->errorValue = stuff->class;
        return BadValue;
    }

    rc = dixLookupDrawable(&pDraw, stuff->drawable, client, M_ANY,
                           DixGetAttrAccess);
    if (rc != Success)
        return rc;
    if (stuff->class != CursorShape && pDraw->type == UNDRAWABLE_WINDOW)
        return BadMatch;
    pScreen = pDraw->pScreen;
    rc = dixCallScreenAccessCallback(client, pScreen, DixGetAttrAccess);
    if (rc != Success)
        return rc;
    (*pScreen->QueryBestSize) (stuff->class, &stuff->width,
                               &stuff->height, pScreen);

    xQueryBestSizeReply reply = {
        .width = stuff->width,
        .height = stuff->height
    };

    X_REPLY_FIELD_CARD16(width);
    X_REPLY_FIELD_CARD16(height);

    return X_SEND_REPLY_SIMPLE(client, reply);
}

int
ProcSetScreenSaver(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xSetScreenSaverReq);

    X_REQUEST_FIELD_CARD16(timeout);
    X_REQUEST_FIELD_CARD16(interval);

    int blankingOption, exposureOption;

    DIX_FOR_EACH_SCREEN({
        int rc = dixCallScreensaverAccessCallback(client, walkScreen, DixSetAttrAccess);
        if (rc != Success)
            return rc;
    });

    blankingOption = stuff->preferBlank;
    if ((blankingOption != DontPreferBlanking) &&
        (blankingOption != PreferBlanking) &&
        (blankingOption != DefaultBlanking)) {
        client->errorValue = blankingOption;
        return BadValue;
    }
    exposureOption = stuff->allowExpose;
    if ((exposureOption != DontAllowExposures) &&
        (exposureOption != AllowExposures) &&
        (exposureOption != DefaultExposures)) {
        client->errorValue = exposureOption;
        return BadValue;
    }
    if (stuff->timeout < -1) {
        client->errorValue = stuff->timeout;
        return BadValue;
    }
    if (stuff->interval < -1) {
        client->errorValue = stuff->interval;
        return BadValue;
    }

    if (blankingOption == DefaultBlanking)
        ScreenSaverBlanking = defaultScreenSaverBlanking;
    else
        ScreenSaverBlanking = blankingOption;
    if (exposureOption == DefaultExposures)
        ScreenSaverAllowExposures = defaultScreenSaverAllowExposures;
    else
        ScreenSaverAllowExposures = exposureOption;

    if (stuff->timeout >= 0)
        ScreenSaverTime = stuff->timeout * MILLI_PER_SECOND;
    else
        ScreenSaverTime = defaultScreenSaverTime;
    if (stuff->interval >= 0)
        ScreenSaverInterval = stuff->interval * MILLI_PER_SECOND;
    else
        ScreenSaverInterval = defaultScreenSaverInterval;

    SetScreenSaverTimer();
    return Success;
}

int
ProcGetScreenSaver(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xReq);

    DIX_FOR_EACH_SCREEN({
        int rc = dixCallScreensaverAccessCallback(client, walkScreen, DixGetAttrAccess);
        if (rc != Success)
            return rc;
    });

    xGetScreenSaverReply reply = {
        .timeout = ScreenSaverTime / MILLI_PER_SECOND,
        .interval = ScreenSaverInterval / MILLI_PER_SECOND,
        .preferBlanking = ScreenSaverBlanking,
        .allowExposures = ScreenSaverAllowExposures
    };

    X_REPLY_FIELD_CARD16(timeout);
    X_REPLY_FIELD_CARD16(interval);

    return X_SEND_REPLY_SIMPLE(client, reply);
}

int
ProcChangeHosts(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xChangeHostsReq);
    X_REQUEST_FIELD_CARD16(hostLength);

    void *host;
    X_REQUEST_VAR_BEGIN();
    X_REQUEST_VAR_FIELD(host, stuff->hostLength);
    X_REQUEST_VAR_END();

    if (stuff->mode == HostInsert)
        return AddHost(client, (int) stuff->hostFamily,
                       stuff->hostLength, host);
    if (stuff->mode == HostDelete)
        return RemoveHost(client, (int) stuff->hostFamily,
                          stuff->hostLength, host);
    client->errorValue = stuff->mode;
    return BadValue;
}

int
ProcListHosts(ClientPtr client)
{
    int len, nHosts, result;
    BOOL enabled;
    void *pdata;

    X_REQUEST_HEAD_STRUCT(xListHostsReq);

    /* untrusted clients can't list hosts */
    result = dixCallServerAccessCallback(client, DixReadAccess);
    if (result != Success)
        return result;

    result = GetHosts(&pdata, &nHosts, &len, &enabled);
    if (result != Success)
        return result;

    xListHostsReply reply = {
        .enabled = enabled,
        .nHosts = nHosts
    };

    x_rpcbuf_t rpcbuf = { .swapped = client->swapped, .err_clear = TRUE };

    if (client->swapped) {
        char *bufT = pdata;
        char *endbuf = bufT + len;

        while (bufT < endbuf) {
            xHostEntry *host = (xHostEntry *) bufT;
            int l1 = host->length;
            swaps(&host->length);
            bufT += sizeof(xHostEntry) + pad_to_int32(l1);
        }

        swaps(&reply.nHosts);
    }

    x_rpcbuf_write_CARD8s(&rpcbuf, pdata, len);
    free(pdata);

    return X_SEND_REPLY_WITH_RPCBUF(client, reply, rpcbuf);
}

int
ProcChangeAccessControl(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xSetAccessControlReq);
    if ((stuff->mode != EnableAccess) && (stuff->mode != DisableAccess)) {
        client->errorValue = stuff->mode;
        return BadValue;
    }
    return ChangeAccessControl(client, stuff->mode == EnableAccess);
}

/*********************
 * CloseDownRetainedResources
 *
 *    Find all clients that are gone and have terminated in RetainTemporary
 *    and destroy their resources.
 *********************/

static void
CloseDownRetainedResources(void)
{
    ClientPtr client;

    for (int i = 1; i < currentMaxClients; i++) {
        client = clients[i];
        if (client && (client->closeDownMode == RetainTemporary)
            && (client->clientGone))
            CloseDownClient(client);
    }
}

int
ProcKillClient(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xResourceReq);

    X_REQUEST_FIELD_CARD32(id);

    ClientPtr killclient;
    int rc;

    if (stuff->id == AllTemporary) {
        CloseDownRetainedResources();
        return Success;
    }

    rc = dixLookupResourceOwner(&killclient, stuff->id, client, DixDestroyAccess);
    if (rc == Success) {
        CloseDownClient(killclient);
        if (client == killclient) {
            /* force yield and return Success, so that Dispatch()
             * doesn't try to touch client
             */
            isItTimeToYield = TRUE;
        }
        return Success;
    }
    else
        return rc;
}

int
ProcSetFontPath(ClientPtr client)
{
    unsigned char *ptr;
    unsigned long nbytes, total;
    long nfonts;
    int n;

    X_REQUEST_HEAD_AT_LEAST(xSetFontPathReq);
    X_REQUEST_FIELD_CARD16(nFonts);

    nbytes = (client->req_len << 2) - sizeof(xSetFontPathReq);
    total = nbytes;
    ptr = (unsigned char *) &stuff[1];
    nfonts = stuff->nFonts;
    while (--nfonts >= 0) {
        if ((total == 0) || (total < (n = (*ptr + 1))))
            return BadLength;
        total -= n;
        ptr += n;
    }
    if (total >= 4)
        return BadLength;
    return SetFontPath(client, stuff->nFonts, (unsigned char *) &stuff[1]);
}

int
ProcGetFontPath(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xReq);

    int rc = dixCallServerAccessCallback(client, DixGetAttrAccess);
    if (rc != Success)
        return rc;

    x_rpcbuf_t rpcbuf = { .swapped = client->swapped, .err_clear = TRUE };

    xGetFontPathReply reply = {
        .nPaths = FillFontPath(&rpcbuf)
    };

    X_REPLY_FIELD_CARD16(nPaths);

    return X_SEND_REPLY_WITH_RPCBUF(client, reply, rpcbuf);
}

int
ProcChangeCloseDownMode(ClientPtr client)
{
    int rc;

    X_REQUEST_HEAD_STRUCT(xSetCloseDownModeReq);

    rc = dixCallClientAccessCallback(client, client, DixManageAccess);
    if (rc != Success)
        return rc;

    if ((stuff->mode == AllTemporary) ||
        (stuff->mode == RetainPermanent) || (stuff->mode == RetainTemporary)) {
        client->closeDownMode = stuff->mode;
        return Success;
    }
    else {
        client->errorValue = stuff->mode;
        return BadValue;
    }
}

int
ProcForceScreenSaver(ClientPtr client)
{
    int rc;

    X_REQUEST_HEAD_STRUCT(xForceScreenSaverReq);

    if ((stuff->mode != ScreenSaverReset) && (stuff->mode != ScreenSaverActive)) {
        client->errorValue = stuff->mode;
        return BadValue;
    }
    rc = dixSaveScreens(client, SCREEN_SAVER_FORCER, (int) stuff->mode);
    if (rc != Success)
        return rc;
    return Success;
}

int
ProcNoOperation(ClientPtr client)
{
    X_REQUEST_HEAD_AT_LEAST(xReq);

    /* noop -- don't do anything */
    return Success;
}

/**********************
 * CloseDownClient
 *
 *  Client can either mark his resources destroy or retain.  If retained and
 *  then killed again, the client is really destroyed.
 *********************/

char dispatchExceptionAtReset = 0;
int terminateDelay = 0;

void
CloseDownClient(ClientPtr client)
{
    Bool really_close_down = client->clientGone ||
        client->closeDownMode == DestroyAll;

    if (XFixesMustTerminateServerOnDisconnect(client)) {
        ErrorF("Critical client disconnected, aborting the server.");
        dispatchException |= DE_TERMINATE | DE_DROP_EVENTS;
    }

    if (!client->clientGone) {
        /* ungrab server if grabbing client dies */
        if (grabState != GrabNone && grabClient == client) {
            UngrabServer(client);
        }
        BITCLEAR(grabWaiters, client->index);
        DeleteClientFromAnySelections(client);
        ReleaseActiveGrabs(client);
        DeleteClientFontStuff(client);
        if (!really_close_down) {
            /*  This frees resources that should never be retained
             *  no matter what the close down mode is.  Actually we
             *  could do this unconditionally, but it's probably
             *  better not to traverse all the client's resources
             *  twice (once here, once a few lines down in
             *  FreeClientResources) in the common case of
             *  really_close_down == TRUE.
             */
            FreeClientNeverRetainResources(client);
            client->clientState = ClientStateRetained;
            if (ClientStateCallback) {
                NewClientInfoRec clientinfo = {
                    .client = client,
                };
                CallCallbacks((&ClientStateCallback), (void *) &clientinfo);
            }
        }
        client->clientGone = TRUE;      /* so events aren't sent to client */
        if (ClientIsAsleep(client))
            dixClientSignal(client);
        ProcessWorkQueueZombies();
        CloseDownConnection(client);
        output_pending_clear(client);
        mark_client_not_ready(client);

        /* If the client made it to the Running stage, nClients has
         * been incremented on its behalf, so we need to decrement it
         * now.  If it hasn't gotten to Running, nClients has *not*
         * been incremented, so *don't* decrement it.
         */
        if (client->clientState != ClientStateInitial) {
            --nClients;
        }
    }

    if (really_close_down) {
        if (client->clientState == ClientStateRunning && nClients == 0)
            SetDispatchExceptionTimer();

        client->clientState = ClientStateGone;
        if (ClientStateCallback) {
            NewClientInfoRec clientinfo = {
                .client = client,
            };
            CallCallbacks((&ClientStateCallback), (void *) &clientinfo);
        }
        TouchListenerGone(client->clientAsMask);
        GestureListenerGone(client->clientAsMask);
        FreeClientResources(client);
        CallCallbacks(&ClientDestroyCallback, client);
        /* Disable client ID tracking. This must be done after
         * ClientStateCallback. */
        ReleaseClientIds(client);
#ifdef XSERVER_DTRACE
        XSERVER_CLIENT_DISCONNECT(client->index);
#endif
        if (client->index < nextFreeClientID)
            nextFreeClientID = client->index;
        clients[client->index] = NULL;
        SmartLastClient = NULL;
        dixFreeObjectWithPrivates(client, PRIVATE_CLIENT);

        while (!clients[currentMaxClients - 1])
            currentMaxClients--;
    }

    if (ShouldDisconnectRemainingClients())
        SetDispatchExceptionTimer();
}

static void
KillAllClients(void)
{
    for (int i = 1; i < currentMaxClients; i++)
        if (clients[i]) {
            /* Make sure Retained clients are released. */
            clients[i]->closeDownMode = DestroyAll;
            CloseDownClient(clients[i]);
        }
}

void
InitClient(ClientPtr client, int i, void *ospriv)
{
    client->index = i;
    xorg_list_init(&client->ready);
    xorg_list_init(&client->output_pending);
    xorg_list_init(&client->saveSets);
    client->clientAsMask = ((Mask) i) << CLIENTOFFSET;
    client->closeDownMode = i ? DestroyAll : RetainPermanent;
    client->requestVector = InitialVector;
    client->osPrivate = ospriv;
    QueryMinMaxKeyCodes(&client->minKC, &client->maxKC);
    client->smart_start_tick = SmartScheduleTime;
    client->smart_stop_tick = SmartScheduleTime;
    client->clientIds = NULL;
}

/************************
 * int NextAvailableClient(ospriv)
 *
 * OS dependent portion can't assign client id's because of CloseDownModes.
 * Returns NULL if there are no free clients.
 *************************/

ClientPtr
NextAvailableClient(void *ospriv)
{
    int i;
    ClientPtr client;
    xReq data;

    i = nextFreeClientID;
    if (i == LimitClients)
        return (ClientPtr) NULL;
    clients[i] = client =
        dixAllocateObjectWithPrivates(ClientRec, PRIVATE_CLIENT);
    if (!client)
        return (ClientPtr) NULL;
    InitClient(client, i, ospriv);
    if (!InitClientResources(client)) {
        clients[i] = NULL;
        dixFreeObjectWithPrivates(client, PRIVATE_CLIENT);
        return (ClientPtr) NULL;
    }
    data.reqType = 1;
    data.length = bytes_to_int32(sz_xReq + sz_xConnClientPrefix);
    if (!InsertFakeRequest(client, (char *) &data, sz_xReq)) {
        FreeClientResources(client);
        clients[i] = NULL;
        dixFreeObjectWithPrivates(client, PRIVATE_CLIENT);
        return (ClientPtr) NULL;
    }
    if (i == currentMaxClients)
        currentMaxClients++;
    while ((nextFreeClientID < LimitClients) && clients[nextFreeClientID])
        nextFreeClientID++;

    /* Enable client ID tracking. This must be done before
     * ClientStateCallback. */
    ReserveClientIds(client);

    if (ClientStateCallback) {
        NewClientInfoRec clientinfo = {
            .client = client,
        };
        CallCallbacks((&ClientStateCallback), (void *) &clientinfo);
    }
    return client;
}

int
ProcInitialConnection(ClientPtr client)
{
    REQUEST(xReq);
    xConnClientPrefix *prefix;
    int whichbyte = 1;
    char order;

    prefix = (xConnClientPrefix *) ((char *)stuff + sz_xReq);
    order = prefix->byteOrder;
    if (order != 'l' && order != 'B' && order != 'r' && order != 'R')
        return client->noClientException = -1;
    if (((*(char *) &whichbyte) && (order == 'B' || order == 'R')) ||
        (!(*(char *) &whichbyte) && (order == 'l' || order == 'r'))) {
        client->swapped = TRUE;
        SwapConnClientPrefix(prefix);
    }
    stuff->reqType = 2;
    stuff->length += bytes_to_int32(prefix->nbytesAuthProto) +
        bytes_to_int32(prefix->nbytesAuthString);
    if (client->swapped) {
        swaps(&stuff->length);
    }
    if (order == 'r' || order == 'R') {
        client->local = FALSE;
    }
    ResetCurrentRequest(client);
    return Success;
}

static void SendConnSetup(ClientPtr client)
{
    /* We're about to start speaking X protocol back to the client by
     * sending the connection setup info.  This means the authorization
     * step is complete, and we can count the client as an
     * authorized one.
     */
    nClients++;

    client->requestVector = client->swapped ? SwappedProcVector : ProcVector;
    client->sequence = 0;

    size_t blocksize = 0;
    size_t scrOffset = 0;
    char *lConnectionInfo = dixNewConnectionInfoBlock(client, &blocksize, &scrOffset);
    if (!lConnectionInfo)
        FatalError("failed to allocate connection info block for new client\n");

    xConnSetupPrefix csp = {
        .success = xTrue,
        .length = bytes_to_int32(ConnectionInfoSize),
        .majorVersion = X_PROTOCOL,
        .minorVersion = X_PROTOCOL_REVISION,
    };

    /* keep an unswapped copy for the ClientStateCallback */
    xConnSetupPrefix csp2 = csp;

    if (client->swapped) {
        swaps(&csp.majorVersion);
        swaps(&csp.minorVersion);
        swaps(&csp.length);
    }

    dixWriteToClient(client, sizeof(csp), &csp);

    if (client->swapped) {
        WriteSConnectionInfo(client, ConnectionInfoSize, lConnectionInfo);
    }
    else {
        dixWriteToClient(client, ConnectionInfoSize, lConnectionInfo);
    }
    client->clientState = ClientStateRunning;
    if (ClientStateCallback) {
        NewClientInfoRec clientinfo = {
            .client = client,
            .prefix = &csp2, /* needs to be the unswapped one */
            .setup = (xConnSetup *) lConnectionInfo,
        };
        CallCallbacks((&ClientStateCallback), (void *) &clientinfo);
    }
    CancelDispatchExceptionTimer();

    free(lConnectionInfo);
}

int
ProcEstablishConnection(ClientPtr client)
{
    REQUEST(xReq);

    xConnClientPrefix *prefix = (xConnClientPrefix *) ((char *) stuff + sz_xReq);

    const char *reason = NULL;

    if (client->swapped && !dixSettingAllowByteSwappedClients) {
        reason = "Prohibited client endianness, see the Xserver man page ";
    } else if ((client->req_len << 2) != sz_xReq + sz_xConnClientPrefix +
            pad_to_int32(prefix->nbytesAuthProto) +
            pad_to_int32(prefix->nbytesAuthString))
        reason = "Bad length";
    else if ((prefix->majorVersion != X_PROTOCOL) ||
        (prefix->minorVersion != X_PROTOCOL_REVISION))
        reason = "Protocol version mismatch";
    else {
        char *auth_proto = (char *) prefix + sz_xConnClientPrefix;
        char *auth_string = auth_proto + pad_to_int32(prefix->nbytesAuthProto);
        reason = ClientAuthorized(client,
                                  (unsigned short) prefix->nbytesAuthProto,
                                  auth_proto,
                                  (unsigned short) prefix->nbytesAuthString,
                                  auth_string);
    }

    if (reason) {
        dixSendConnAbort(client, reason);
        return -1;
    }

    SendConnSetup(client);
    return Success;
}

void
SendErrorToClient(ClientPtr client, CARD8 majorCode, CARD16 minorCode,
                  XID resId, BYTE errorCode)
{
    xError reply = {
        .type = X_Error,
        .errorCode = errorCode,
        .resourceID = resId,
        .minorCode = minorCode,
        .majorCode = majorCode
    };

    WriteEventsToClient(client, 1, (xEvent *) &reply);
}

void
dixMarkClientException(ClientPtr client)
{
    client->noClientException = -1;
}

/*
 * This array encodes the answer to the question "what is the log base 2
 * of the number of pixels that fit in a scanline pad unit?"
 * Note that ~0 is an invalid entry (mostly for the benefit of the reader).
 */
static const int answer[6][4] = {
    /* pad   pad   pad     pad */
    /*  8     16    32    64 */

    {3, 4, 5, 6},               /* 1 bit per pixel */
    {1, 2, 3, 4},               /* 4 bits per pixel */
    {0, 1, 2, 3},               /* 8 bits per pixel */
    {~0, 0, 1, 2},              /* 16 bits per pixel */
    {~0, ~0, 0, 1},             /* 24 bits per pixel */
    {~0, ~0, 0, 1}              /* 32 bits per pixel */
};

/*
 * This array gives the answer to the question "what is the first index for
 * the answer array above given the number of bits per pixel?"
 * Note that ~0 is an invalid entry (mostly for the benefit of the reader).
 */
static const int indexForBitsPerPixel[33] = {
    ~0, 0, ~0, ~0,              /* 1 bit per pixel */
    1, ~0, ~0, ~0,              /* 4 bits per pixel */
    2, ~0, ~0, ~0,              /* 8 bits per pixel */
    ~0, ~0, ~0, ~0,
    3, ~0, ~0, ~0,              /* 16 bits per pixel */
    ~0, ~0, ~0, ~0,
    4, ~0, ~0, ~0,              /* 24 bits per pixel */
    ~0, ~0, ~0, ~0,
    5                           /* 32 bits per pixel */
};

/*
 * This array gives the bytesperPixel value for cases where the number
 * of bits per pixel is a multiple of 8 but not a power of 2.
 */
static const int answerBytesPerPixel[33] = {
    ~0, 0, ~0, ~0,              /* 1 bit per pixel */
    0, ~0, ~0, ~0,              /* 4 bits per pixel */
    0, ~0, ~0, ~0,              /* 8 bits per pixel */
    ~0, ~0, ~0, ~0,
    0, ~0, ~0, ~0,              /* 16 bits per pixel */
    ~0, ~0, ~0, ~0,
    3, ~0, ~0, ~0,              /* 24 bits per pixel */
    ~0, ~0, ~0, ~0,
    0                           /* 32 bits per pixel */
};

/*
 * This array gives the answer to the question "what is the second index for
 * the answer array above given the number of bits per scanline pad unit?"
 * Note that ~0 is an invalid entry (mostly for the benefit of the reader).
 */
static const int indexForScanlinePad[65] = {
    ~0, ~0, ~0, ~0,
    ~0, ~0, ~0, ~0,
    0, ~0, ~0, ~0,              /* 8 bits per scanline pad unit */
    ~0, ~0, ~0, ~0,
    1, ~0, ~0, ~0,              /* 16 bits per scanline pad unit */
    ~0, ~0, ~0, ~0,
    ~0, ~0, ~0, ~0,
    ~0, ~0, ~0, ~0,
    2, ~0, ~0, ~0,              /* 32 bits per scanline pad unit */
    ~0, ~0, ~0, ~0,
    ~0, ~0, ~0, ~0,
    ~0, ~0, ~0, ~0,
    ~0, ~0, ~0, ~0,
    ~0, ~0, ~0, ~0,
    ~0, ~0, ~0, ~0,
    ~0, ~0, ~0, ~0,
    3                           /* 64 bits per scanline pad unit */
};

/*
	grow the array of screenRecs if necessary.
	call the device-supplied initialization procedure
with its screen number, a pointer to its ScreenRec, argc, and argv.
	return the number of successfully installed screens.

*/

static int init_screen(ScreenPtr pScreen, int i, Bool gpu)
{
    int scanlinepad, depth, bitsPerPixel, j, k;

    dixInitScreenSpecificPrivates(pScreen);

    if (!dixAllocatePrivates(&pScreen->devPrivates, PRIVATE_SCREEN)) {
        return -1;
    }
    pScreen->myNum = i;
    if (gpu) {
        pScreen->myNum += GPU_SCREEN_OFFSET;
        pScreen->isGPU = TRUE;
    }
    pScreen->totalPixmapSize = 0;       /* computed in CreateScratchPixmapForScreen */
    pScreen->ClipNotify = 0;    /* for R4 ddx compatibility */
    pScreen->CreateScreenResources = 0;

    xorg_list_init(&pScreen->pixmap_dirty_list);
    xorg_list_init(&pScreen->secondary_list);

    /*
     * This loop gets run once for every Screen that gets added,
     * but that's ok.  If the ddx layer initializes the formats
     * one at a time calling AddScreen() after each, then each
     * iteration will make it a little more accurate.  Worst case
     * we do this loop N * numPixmapFormats where N is # of screens.
     * Anyway, this must be called after InitOutput and before the
     * screen init routine is called.
     */
    for (int format = 0; format < screenInfo.numPixmapFormats; format++) {
        depth = screenInfo.formats[format].depth;
        bitsPerPixel = screenInfo.formats[format].bitsPerPixel;
        scanlinepad = screenInfo.formats[format].scanlinePad;
        j = indexForBitsPerPixel[bitsPerPixel];
        k = indexForScanlinePad[scanlinepad];
        PixmapWidthPaddingInfo[depth].padPixelsLog2 = answer[j][k];
        PixmapWidthPaddingInfo[depth].padRoundUp =
            (scanlinepad / bitsPerPixel) - 1;
        j = indexForBitsPerPixel[8];    /* bits per byte */
        PixmapWidthPaddingInfo[depth].padBytesLog2 = answer[j][k];
        PixmapWidthPaddingInfo[depth].bitsPerPixel = bitsPerPixel;
        if (answerBytesPerPixel[bitsPerPixel]) {
            PixmapWidthPaddingInfo[depth].notPower2 = 1;
            PixmapWidthPaddingInfo[depth].bytesPerPixel =
                answerBytesPerPixel[bitsPerPixel];
        }
        else {
            PixmapWidthPaddingInfo[depth].notPower2 = 0;
        }
    }
    return 0;
}

int AddScreen(ScreenInitProcPtr pfnInit, int argc, char **argv, void *closure)
{
    int i;
    ScreenPtr pScreen;
    bool ret;

    i = screenInfo.numScreens;
    if (i == MAXSCREENS)
        return -1;

    pScreen = (ScreenPtr) calloc(1, sizeof(ScreenRec));
    if (!pScreen)
        return -1;

    ret = init_screen(pScreen, i, FALSE);
    if (ret != 0) {
        free(pScreen);
        return ret;
    }
    /* This is where screen specific stuff gets initialized.  Load the
       screen structure, call the hardware, whatever.
       This is also where the default colormap should be allocated and
       also pixel values for blackPixel, whitePixel, and the cursor
       Note that InitScreen is NOT allowed to modify argc, argv, or
       any of the strings pointed to by argv.  They may be passed to
       multiple screens.
     */
    screenInfo.screens[i] = pScreen;
    screenInfo.numScreens++;
    if (!(*pfnInit) (pScreen, argc, argv, closure)) {
        screenInfo.screens[i] = NULL;
        dixFreeScreenSpecificPrivates(pScreen);
        dixFreePrivates(pScreen->devPrivates, PRIVATE_SCREEN);
        free(pScreen);
        screenInfo.numScreens--;
        return -1;
    }

    update_desktop_dimensions();

    return i;
}

int AddGPUScreen(ScreenInitProcPtr pfnInit, int argc, char **argv, void *closure)
{
    int i;
    ScreenPtr pScreen;
    bool ret;

    i = screenInfo.numGPUScreens;
    if (i == MAXGPUSCREENS)
        return -1;

    pScreen = (ScreenPtr) calloc(1, sizeof(ScreenRec));
    if (!pScreen)
        return -1;

    ret = init_screen(pScreen, i, TRUE);
    if (ret != 0) {
        free(pScreen);
        return ret;
    }

    /* This is where screen specific stuff gets initialized.  Load the
       screen structure, call the hardware, whatever.
       This is also where the default colormap should be allocated and
       also pixel values for blackPixel, whitePixel, and the cursor
       Note that InitScreen is NOT allowed to modify argc, argv, or
       any of the strings pointed to by argv.  They may be passed to
       multiple screens.
     */
    screenInfo.gpuscreens[i] = pScreen;
    screenInfo.numGPUScreens++;
    if (!(*pfnInit) (pScreen, argc, argv, closure)) {
        dixFreePrivates(pScreen->devPrivates, PRIVATE_SCREEN);
        free(pScreen);
        screenInfo.numGPUScreens--;
        return -1;
    }

    update_desktop_dimensions();

    return i;
}

void
RemoveGPUScreen(ScreenPtr pScreen)
{
    int idx;
    if (!pScreen->isGPU)
        return;

    idx = pScreen->myNum - GPU_SCREEN_OFFSET;
    for (int j = idx; j < screenInfo.numGPUScreens - 1; j++) {
        screenInfo.gpuscreens[j] = screenInfo.gpuscreens[j + 1];
        screenInfo.gpuscreens[j]->myNum = j + GPU_SCREEN_OFFSET;
    }
    screenInfo.numGPUScreens--;

    /* this gets freed later in the resource list, but without
     * the screen existing it causes crashes - so remove it here */
    if (pScreen->defColormap)
        FreeResource(pScreen->defColormap, X11_RESTYPE_COLORMAP);
    free(pScreen);

}

void
AttachUnboundGPU(ScreenPtr pScreen, ScreenPtr new)
{
    assert(new->isGPU);
    assert(!new->current_primary);
    xorg_list_add(&new->secondary_head, &pScreen->secondary_list);
    new->current_primary = pScreen;
}

void
DetachUnboundGPU(ScreenPtr secondary)
{
    assert(secondary->isGPU);
    assert(!secondary->is_output_secondary);
    assert(!secondary->is_offload_secondary);
    xorg_list_del(&secondary->secondary_head);
    secondary->current_primary = NULL;
}

void
AttachOutputGPU(ScreenPtr pScreen, ScreenPtr new)
{
    assert(new->isGPU);
    assert(!new->is_output_secondary);
    assert(new->current_primary == pScreen);
    new->is_output_secondary = TRUE;
    new->current_primary->output_secondarys++;
}

void
DetachOutputGPU(ScreenPtr secondary)
{
    assert(secondary->isGPU);
    assert(secondary->is_output_secondary);
    secondary->current_primary->output_secondarys--;
    secondary->is_output_secondary = FALSE;
}

void
AttachOffloadGPU(ScreenPtr pScreen, ScreenPtr new)
{
    assert(new->isGPU);
    assert(!new->is_offload_secondary);
    assert(new->current_primary == pScreen);
    new->is_offload_secondary = TRUE;
}

void
DetachOffloadGPU(ScreenPtr secondary)
{
    assert(secondary->isGPU);
    assert(secondary->is_offload_secondary);
    secondary->is_offload_secondary = FALSE;
}

bool dixAnyOtherGrabbed(ClientPtr client)
{
    return ((grabState == GrabActive) &&
            (grabClient != NULL) &&
            (grabClient != client));
}


