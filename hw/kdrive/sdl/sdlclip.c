/* SPDX-License-Identifier: MIT OR X11
 *
 * Copyright © 2026 Antoni Sawicki
 *
 * Xsdl - copy and paste between the host computer and the X programs.
 *
 * The X server does this work itself; there is no helper program.
 *
 * Host -> X: when the clipboard of the host gets new text, the server
 * becomes the owner of the X selections CLIPBOARD and PRIMARY. When an X
 * program asks for the selection, the server answers with the text of
 * the host clipboard (hook: SelectionFilterCallback).
 *
 * X -> host: when an X program becomes the owner of CLIPBOARD (with the
 * option -primary: also of PRIMARY), the server asks that program for
 * the text, as a requestor does, and puts it on the host clipboard. The
 * program writes the text to a property of the root window; the server
 * sees that through PropertyFilterCallback. Long texts come in parts
 * (INCR).
 *
 * Text only. The callbacks only set flags; sdlClipboardBlock() does the
 * work before the server sleeps, when no request is in progress.
 */
#include <kdrive-config.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <X11/Xatom.h>

#include "dix/dix_priv.h"
#include "dix/property_priv.h"
#include "dix/selection_priv.h"
#include "dix/window_priv.h"

#include "propertyst.h"
#include "sdl.h"

Bool sdlClipboardOff;           /* -noclipboard */
Bool sdlClipboardPrimary;       /* -primary */

#define FETCH_TIMEOUT_MS    5000
#define FETCH_MAX_BYTES     (64 * 1024 * 1024)

enum { IDLE, WAIT_TARGETS, WAIT_DATA, WAIT_INCR };

static WindowPtr clipWin;       /* the root window: owner and requestor */
static Window clipWid;

static Atom aClipboard, aTargets, aTimestamp, aUtf8, aText, aIncr, aProp,
    aTextPlain, aTextPlainUtf8;

static Bool started;            /* clipInit() was done */
static Bool active;             /* the callbacks are in place */
static Bool wantOwnClipboard;   /* give the host text to the X programs */
static Bool wantOwnPrimary;
static Bool hostChanged;        /* the host clipboard can have new text */
static Atom hostChangedKeep;    /* but an X program took this selection
                                   after that: it keeps it */
static uint32_t lastHostHash;   /* the host text that this file saw last */
static Atom wantFetch;          /* get the text of this selection */
static Bool propReady;          /* an X program wrote the property */

/*
 * Host -> X, for a long text: the text goes to the requestor in parts
 * (ICCCM: INCR). Some programs (Tk) do not take a long text in one
 * property. The requestor deletes the property when it has a part; then
 * the next part comes. A part with the length 0 is the end.
 */
#define SEND_ONE_MAX    (128 * 1024)    /* longer texts go in parts */
#define SEND_PART       (64 * 1024)
#define SEND_SLOTS      8
#define SEND_TIMEOUT_MS 30000

typedef struct {
    Bool active;
    Window requestor;
    Atom property;
    Atom type;                  /* of the parts */
    char *data;
    size_t len, sent;
    Bool end;                   /* the part with the length 0 was written */
    CARD32 time;                /* the time of the last step */
} ClipSend;

static ClipSend sends[SEND_SLOTS];
static int sendsActive;
static Bool sendCheck;          /* a requestor did something with a part */
static CARD32 sendLook;         /* the time of the last look without that */

static struct {
    int stage;
    Atom selection;
    Atom target;
    Bool triedString;
    CARD32 start;
    char *buf;                  /* the parts of an INCR transfer */
    size_t len;
} fetch;

/* ---- text ---- */

/* UTF-8 to ISO 8859-1. The result has the length *outLen and no end 0. */
static char *utf8ToLatin1(const char *in, size_t *outLen)
{
    size_t n = strlen(in), o = 0, i = 0;
    char *out = malloc(n + 1);

    if (!out) {
        return NULL;
    }
    while (i < n) {
        unsigned c = (unsigned char) in[i];
        unsigned cp;
        int more;

        if (c < 0x80) {
            cp = c;
            more = 0;
        }
        else if ((c & 0xe0) == 0xc0) {
            cp = c & 0x1f;
            more = 1;
        }
        else if ((c & 0xf0) == 0xe0) {
            cp = c & 0x0f;
            more = 2;
        }
        else if ((c & 0xf8) == 0xf0) {
            cp = c & 0x07;
            more = 3;
        }
        else {
            cp = '?';
            more = 0;
        }
        i++;
        while (more > 0 && i < n && ((unsigned char) in[i] & 0xc0) == 0x80) {
            cp = (cp << 6) | ((unsigned char) in[i] & 0x3f);
            i++;
            more--;
        }
        out[o++] = (char) (more == 0 && cp <= 0xff ? cp : '?');
    }
    *outLen = o;
    return out;
}

/* ISO 8859-1 to UTF-8, with an end 0. */
static char *latin1ToUtf8(const char *in, size_t len)
{
    char *out = malloc(len * 2 + 1);
    size_t i, o = 0;

    if (!out) {
        return NULL;
    }
    for (i = 0; i < len; i++) {
        unsigned c = (unsigned char) in[i];

        if (c == 0) {
            break;
        }
        if (c < 0x80) {
            out[o++] = (char) c;
        }
        else {
            out[o++] = (char) (0xc0 | (c >> 6));
            out[o++] = (char) (0x80 | (c & 0x3f));
        }
    }
    out[o] = 0;
    return out;
}

static uint32_t textHash(const char *text)
{
    uint32_t h = 2166136261u;

    for (; *text; text++) {
        h = (h ^ (unsigned char) *text) * 16777619u;
    }
    return h ? h : 1;
}

/* The text of the host clipboard, with X line ends. NULL: no text. */
static char *hostText(void)
{
    char *text = sdlHostClipboardGet();
    char *in, *out;

    if (!text) {
        return NULL;
    }
    /* Windows has CR LF, X has LF */
    for (in = out = text; *in; in++) {
        if (!(in[0] == '\r' && in[1] == '\n')) {
            *out++ = *in;
        }
    }
    *out = 0;
    if (!*text) {
        free(text);
        return NULL;
    }
    return text;
}

/* ---- host -> X ---- */

/*
 * The window of the bridge is the root window: it is the owner window of
 * the selections and the requestor of the conversions. The bridge must
 * not make a window of its own below the root window: xdm removes all the
 * children of the root window before it shows the login (XKillClient for
 * each), and it cannot remove a window of the server; then no login comes.
 */
static Bool clipWindow(void)
{
    ScreenPtr pScreen = screenInfo.screens[0];

    if (clipWin) {
        return TRUE;
    }
    if (!pScreen || !pScreen->root) {
        return FALSE;
    }
    clipWin = pScreen->root;
    clipWid = clipWin->drawable.id;
    return TRUE;
}

static Bool clipOwns(Selection *pSel)
{
    return clipWid != None && pSel->client == serverClient &&
        pSel->window == clipWid;
}

/* Make the server the owner of a selection, as SetSelectionOwner does. */
static void clipOwn(Atom selection)
{
    Selection *pSel;

    if (dixLookupSelection(&pSel, selection, serverClient,
                           DixSetAttrAccess) != Success) {
        return;
    }
    if (clipOwns(pSel)) {
        return;
    }
    if (pSel->client && pSel->client != serverClient &&
        !pSel->client->clientGone) {
        xEvent event = {
            .u.selectionClear.time = currentTime.milliseconds,
            .u.selectionClear.window = pSel->window,
            .u.selectionClear.atom = pSel->selection,
        };
        event.u.u.type = SelectionClear;
        WriteEventsToClient(pSel->client, 1, &event);
    }
    pSel->lastTimeChanged = currentTime;
    pSel->window = clipWid;
    pSel->pWin = clipWin;
    pSel->client = serverClient;
    {
        SelectionInfoRec info = { pSel, serverClient, SelectionSetOwner };

        CallCallbacks(&SelectionCallback, &info);
    }
}

static void sendFree(ClipSend *send)
{
    free(send->data);
    memset(send, 0, sizeof(*send));
    sendsActive--;
}

/**
 * Start to give a long text to a requestor in parts. This function owns
 * data from now on.
 */
static int sendStart(WindowPtr pWin, Atom property, Atom type, char *data,
                     size_t len)
{
    ClipSend *send = NULL;
    CARD32 size = (CARD32) len;
    int i, rc;

    for (i = 0; i < SEND_SLOTS; i++) {
        /* a new request for the same property stops the old transfer */
        if (sends[i].active && sends[i].requestor == pWin->drawable.id &&
            sends[i].property == property) {
            sendFree(&sends[i]);
        }
    }
    for (i = 0; i < SEND_SLOTS && !send; i++) {
        if (!sends[i].active) {
            send = &sends[i];
        }
    }
    if (!send) {
        free(data);
        return BadAlloc;
    }

    rc = dixChangeWindowProperty(serverClient, pWin, property, aIncr, 32,
                                 PropModeReplace, 1, &size, TRUE);
    if (rc != Success) {
        free(data);
        return rc;
    }
    send->active = TRUE;
    send->requestor = pWin->drawable.id;
    send->property = property;
    send->type = type;
    send->data = data;
    send->len = len;
    send->time = GetTimeInMillis();
    sendsActive++;
    return Success;
}

/* Give the next part to each requestor that took the part before. */
static void sendStep(void)
{
    CARD32 now = GetTimeInMillis();
    int i;

    for (i = 0; i < SEND_SLOTS; i++) {
        ClipSend *send = &sends[i];
        WindowPtr pWin;
        PropertyPtr prop;
        size_t n;

        if (!send->active) {
            continue;
        }
        if (dixLookupWindow(&pWin, send->requestor, serverClient,
                            DixSetPropAccess) != Success) {
            sendFree(send);     /* the window is gone */
            continue;
        }
        if (dixLookupProperty(&prop, pWin, send->property, serverClient,
                              DixReadAccess) == Success) {
            /* the requestor did not take the last part */
            if (now - send->time > SEND_TIMEOUT_MS) {
                sendFree(send);
            }
            continue;
        }
        if (send->end) {
            sendFree(send);     /* complete */
            continue;
        }
        n = send->len - send->sent;
        if (n > SEND_PART) {
            n = SEND_PART;
        }
        if (dixChangeWindowProperty(serverClient, pWin, send->property,
                                    send->type, 8, PropModeReplace, n,
                                    send->data + send->sent,
                                    TRUE) != Success) {
            sendFree(send);
            continue;
        }
        send->sent += n;
        send->end = n == 0;
        send->time = now;
    }
}

/* Put text into a property of the requestor: at once, or in parts. This
   function owns data. */
static int clipGive(WindowPtr pWin, Atom property, Atom type, char *data,
                    size_t len)
{
    int rc;

    if (len > SEND_ONE_MAX) {
        return sendStart(pWin, property, type, data, len);
    }
    rc = dixChangeWindowProperty(serverClient, pWin, property, type, 8,
                                 PropModeReplace, len, data, TRUE);
    free(data);
    return rc;
}

/* An X program asks the server for the selection: give the host text. */
static int clipConvert(ClientPtr client, Selection *pSel, Atom target,
                       Atom property, Window requestor, CARD32 time)
{
    WindowPtr pWin;
    xEvent event;
    Atom prop = property != None ? property : target;
    int rc;

    rc = dixLookupWindow(&pWin, requestor, client, DixSetAttrAccess);
    if (rc != Success) {
        return rc;
    }

    rc = BadMatch;
    if (target == aTargets) {
        CARD32 list[] = {
            aTargets, aTimestamp, aUtf8, XA_STRING, aText, aTextPlainUtf8,
            aTextPlain
        };
        rc = dixChangeWindowProperty(serverClient, pWin, prop, XA_ATOM, 32,
                                     PropModeReplace,
                                     sizeof(list) / sizeof(list[0]), list,
                                     TRUE);
    }
    else if (target == aTimestamp) {
        CARD32 stamp = pSel->lastTimeChanged.milliseconds;

        rc = dixChangeWindowProperty(serverClient, pWin, prop, XA_INTEGER, 32,
                                     PropModeReplace, 1, &stamp, TRUE);
    }
    else if (target == aUtf8 || target == aTextPlainUtf8) {
        char *text = hostText();

        if (text) {
            rc = clipGive(pWin, prop, target, text, strlen(text));
        }
    }
    else if (target == XA_STRING || target == aText || target == aTextPlain) {
        char *text = hostText();
        size_t len = 0;
        char *latin = text ? utf8ToLatin1(text, &len) : NULL;

        if (latin) {
            rc = clipGive(pWin, prop, target == aTextPlain ? target :
                          XA_STRING, latin, len);
        }
        free(text);
    }

    memset(&event, 0, sizeof(event));
    event.u.u.type = SelectionNotify;
    event.u.selectionNotify.time = time;
    event.u.selectionNotify.requestor = requestor;
    event.u.selectionNotify.selection = pSel->selection;
    event.u.selectionNotify.target = target;
    event.u.selectionNotify.property = rc == Success ? prop : None;
    WriteEventsToClient(client, 1, &event);
    return Success;
}

static Selection *clipFind(Atom selection)
{
    Selection *pSel;

    for (pSel = CurrentSelections; pSel; pSel = pSel->next) {
        if (pSel->selection == selection) {
            return pSel;
        }
    }
    return NULL;
}

static void clipFilter(CallbackListPtr *pcbl, void *closure, void *args)
{
    SelectionFilterParamPtr p = args;
    Selection *pSel;

    if (p->op != SELECTION_FILTER_CONVERT || p->skip) {
        return;
    }
    pSel = clipFind(p->selection);
    if (!pSel || !clipOwns(pSel)) {
        char *text;
        uint32_t hash;

        /*
         * An X program owns the selection, or no one does. On some hosts
         * SDL does not tell about each change of the host clipboard
         * (macOS, Windows: only when the window gets the focus). Look
         * now: when the host has text that this file did not see before,
         * that text is newer and the paste gets it.
         */
        if ((p->selection != aClipboard && p->selection != XA_PRIMARY) ||
            !sdlHostClipboardNoEvents()) {
            return;
        }
        text = hostText();
        hash = text ? textHash(text) : 0;
        free(text);
        if (!hash || hash == lastHostHash || !clipWindow()) {
            return;
        }
        lastHostHash = hash;
        hostChanged = FALSE;
        UpdateCurrentTimeIf();
        clipOwn(aClipboard);
        clipOwn(XA_PRIMARY);
        pSel = clipFind(p->selection);
        if (!pSel || !clipOwns(pSel)) {
            return;
        }
    }
    p->status = clipConvert(p->client, pSel, p->target, p->property,
                            p->requestor, p->time);
    p->skip = TRUE;
}

/* ---- X -> host ---- */

static void fetchStop(void)
{
    free(fetch.buf);
    memset(&fetch, 0, sizeof(fetch));
    if (clipWin) {
        DeleteProperty(serverClient, clipWin, aProp);
    }
}

/* Ask the owner of the selection to convert it to the target. */
static Bool fetchRequest(Atom target)
{
    Selection *pSel;
    xEvent event;

    if (dixLookupSelection(&pSel, fetch.selection, serverClient,
                           DixGetAttrAccess) != Success) {
        return FALSE;
    }
    if (!pSel->client || pSel->client == serverClient ||
        pSel->client->clientGone || pSel->window == None) {
        return FALSE;
    }

    DeleteProperty(serverClient, clipWin, aProp);
    memset(&event, 0, sizeof(event));
    event.u.u.type = SelectionRequest;
    event.u.selectionRequest.owner = pSel->window;
    event.u.selectionRequest.time = currentTime.milliseconds;
    event.u.selectionRequest.requestor = clipWid;
    event.u.selectionRequest.selection = fetch.selection;
    event.u.selectionRequest.target = target;
    event.u.selectionRequest.property = aProp;
    WriteEventsToClient(pSel->client, 1, &event);
    fetch.target = target;
    fetch.start = GetTimeInMillis();
    return TRUE;
}

static void fetchStart(Atom selection)
{
    fetchStop();
    if (!clipWindow()) {
        return;
    }
    fetch.selection = selection;
    if (fetchRequest(aTargets)) {
        fetch.stage = WAIT_TARGETS;
    }
}

/* The text is complete: put it on the host clipboard. */
static void fetchDone(const char *data, size_t len, Atom type)
{
    char *text;

    if (type == XA_STRING || fetch.target == XA_STRING ||
        fetch.target == aText) {
        text = latin1ToUtf8(data, len);
    }
    else {
        text = malloc(len + 1);
        if (text) {
            memcpy(text, data, len);
            text[len] = 0;
        }
    }
    if (text && *text) {
        /* the host tells about this change too: do not take the selection
           away from the X program because of it */
        lastHostHash = textHash(text);
        sdlHostClipboardSet(text);
    }
    free(text);
    fetchStop();
}

/* The owner of the selection wrote the property. */
static void fetchProperty(void)
{
    PropertyPtr prop;

    if (fetch.stage == IDLE || !clipWin) {
        return;
    }
    if (dixLookupProperty(&prop, clipWin, aProp, serverClient,
                          DixReadAccess) != Success) {
        return;
    }

    switch (fetch.stage) {
    case WAIT_TARGETS: {
        /* the best text format first */
        Atom want[4] = { aUtf8, aTextPlainUtf8, XA_STRING, aText };
        Atom best = None;
        unsigned i, k;

        if (prop->format == 32 && prop->data) {
            const CARD32 *atoms = prop->data;

            for (k = 0; k < 4 && best == None; k++) {
                for (i = 0; i < prop->size; i++) {
                    if (atoms[i] == want[k]) {
                        best = want[k];
                        break;
                    }
                }
            }
        }
        if (best == None) {
            fetchStop();
            return;
        }
        if (fetchRequest(best)) {
            fetch.stage = WAIT_DATA;
        }
        else {
            fetchStop();
        }
        return;
    }

    case WAIT_DATA:
        if (prop->type == aIncr) {
            /* the text comes in parts: each delete asks for the next */
            fetch.stage = WAIT_INCR;
            fetch.start = GetTimeInMillis();
            DeleteProperty(serverClient, clipWin, aProp);
            return;
        }
        if (prop->format != 8) {
            fetchStop();
            return;
        }
        fetchDone(prop->data, prop->size, prop->type);
        return;

    case WAIT_INCR:
        if (prop->format != 8) {
            fetchStop();
            return;
        }
        if (prop->size == 0) {      /* an empty part is the end */
            fetchDone(fetch.buf ? fetch.buf : "", fetch.len, prop->type);
            return;
        }
        if (fetch.len + prop->size > FETCH_MAX_BYTES) {
            fetchStop();
            return;
        }
        {
            char *buf = realloc(fetch.buf, fetch.len + prop->size);

            if (!buf) {
                fetchStop();
                return;
            }
            memcpy(buf + fetch.len, prop->data, prop->size);
            fetch.buf = buf;
            fetch.len += prop->size;
        }
        fetch.start = GetTimeInMillis();
        DeleteProperty(serverClient, clipWin, aProp);
        return;

    default:
        return;
    }
}

static void clipPropertyFilter(CallbackListPtr *pcbl, void *closure,
                               void *args)
{
    PropertyFilterParam *p = args;

    /* only ChangeProperty has a value */
    if (clipWid != None && p->window == clipWid && p->property == aProp &&
        p->value && p->client != serverClient && fetch.stage != IDLE) {
        propReady = TRUE;
    }

    /* a requestor reads or deletes a part of a long text: the request is
       not done at this time, so look at the property later */
    if (sendsActive > 0 && p->client != serverClient) {
        int i;

        for (i = 0; i < SEND_SLOTS; i++) {
            if (sends[i].active && sends[i].requestor == p->window &&
                sends[i].property == p->property) {
                sendCheck = TRUE;
            }
        }
    }
}

static void clipSelection(CallbackListPtr *pcbl, void *closure, void *args)
{
    SelectionInfoRec *info = args;
    Atom selection = info->selection->selection;

    if (selection != aClipboard && selection != XA_PRIMARY) {
        return;
    }
    if (info->client == serverClient) {
        return;
    }

    if (info->kind == SelectionSetOwner && info->selection->window != None) {
        /* an X program has new text */
        if (selection == aClipboard || sdlClipboardPrimary) {
            wantFetch = selection;
        }
        /* Without events from the host, look at the host clipboard now.
           Text that is there is older than the text of the X program:
           the other selection gets it, this one does not. */
        if (sdlHostClipboardNoEvents()) {
            hostChanged = TRUE;
            hostChangedKeep = selection;
        }
    }
    else {
        /* the owner is gone: the host text is the selection again */
        if (fetch.stage != IDLE && fetch.selection == selection) {
            fetch.stage = IDLE;
        }
        if (selection == aClipboard) {
            wantOwnClipboard = TRUE;
        }
        else {
            wantOwnPrimary = TRUE;
        }
    }
}

/* ---- interface ---- */

/**
 * The host clipboard can have new text: SDL said so, or the window got
 * the focus (on macOS, SDL looks at the clipboard only at that time).
 */
void sdlClipboardHostChanged(void)
{
    hostChanged = TRUE;
    hostChangedKeep = None;
}

static void clipInit(void)
{
    started = TRUE;
    if (sdlClipboardOff || sdlHostOptions.headless) {
        return;
    }

    aClipboard = dixAddAtom("CLIPBOARD");
    aTargets = dixAddAtom("TARGETS");
    aTimestamp = dixAddAtom("TIMESTAMP");
    aUtf8 = dixAddAtom("UTF8_STRING");
    aText = dixAddAtom("TEXT");
    aIncr = dixAddAtom("INCR");
    aProp = dixAddAtom("XSDL_SELECTION");
    aTextPlain = dixAddAtom("text/plain");
    aTextPlainUtf8 = dixAddAtom("text/plain;charset=utf-8");

    if (!AddCallback(&SelectionCallback, clipSelection, NULL) ||
        !AddCallback(&SelectionFilterCallback, clipFilter, NULL) ||
        !AddCallback(&PropertyFilterCallback, clipPropertyFilter, NULL)) {
        return;
    }
    active = TRUE;
    hostChanged = TRUE;         /* the host can have text now */
}

/** Call this before the server sleeps. */
void sdlClipboardBlock(void *timeout)
{
    if (!started) {
        clipInit();
    }
    if (!active) {
        return;
    }

    if (hostChanged) {
        char *text = hostText();

        uint32_t hash = text ? textHash(text) : 0;

        hostChanged = FALSE;
        /* Only text that is new. This is also not the text that an X
           program gave to the host a moment ago. */
        if (text && hash != lastHostHash) {
            if (hostChangedKeep != aClipboard) {
                wantOwnClipboard = TRUE;
            }
            if (hostChangedKeep != XA_PRIMARY) {
                wantOwnPrimary = TRUE;
            }
        }
        hostChangedKeep = None;
        lastHostHash = hash;
        free(text);
    }
    if (wantOwnClipboard || wantOwnPrimary) {
        char *text = hostText();

        if (text && clipWindow()) {
            UpdateCurrentTimeIf();
            /* a selection that an X program owns stays, but not when the
               host has new text */
            if (wantOwnClipboard) {
                clipOwn(aClipboard);
            }
            if (wantOwnPrimary) {
                clipOwn(XA_PRIMARY);
            }
        }
        wantOwnClipboard = wantOwnPrimary = FALSE;
        free(text);
    }
    if (wantFetch != None) {
        Atom selection = wantFetch;

        wantFetch = None;
        propReady = FALSE;
        UpdateCurrentTimeIf();
        fetchStart(selection);
    }
    if (propReady) {
        propReady = FALSE;
        fetchProperty();
    }
    if (sendsActive > 0) {
        if (sendCheck) {
            sendCheck = FALSE;
            sendStep();
        }
        /* also look from time to time: for the timeout, and for a window
           that is gone */
        else if (GetTimeInMillis() - sendLook >= 1000) {
            sendLook = GetTimeInMillis();
            sendStep();
        }
        if (sendsActive > 0) {
            AdjustWaitForDelay(timeout, 1000);
        }
    }
    if (fetch.stage != IDLE) {
        CARD32 waited = GetTimeInMillis() - fetch.start;

        if (waited >= FETCH_TIMEOUT_MS) {
            /* a program that does not know TARGETS can know STRING */
            if (fetch.stage == WAIT_TARGETS && !fetch.triedString) {
                fetch.triedString = TRUE;
                if (fetchRequest(XA_STRING)) {
                    fetch.stage = WAIT_DATA;
                }
                else {
                    fetchStop();
                }
            }
            else {
                fetchStop();
            }
        }
        if (fetch.stage != IDLE) {
            AdjustWaitForDelay(timeout, 250);
        }
    }
}
