/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#include <dix-config.h>

#include <stdbool.h>
#include <stddef.h>
#include <version-config.h>

#include <X11/Xproto.h>

#include "include/misc.h"
#include "include/privates.h"
#include "include/windowstr.h"
#include "dix/client_priv.h"
#include "dix/dix_priv.h"
#include "dix/rpcbuf_priv.h"
#include "dix/screenint_priv.h"
#include "dix/server_priv.h"
#include "dix/window_priv.h"
#include "Xext/panoramiX/panoramiXsrv.h"
#include "Xext/panoramiX/panoramiX_priv.h"

size_t ConnectionInfoSize = 0;

typedef struct {
    ScreenPtr *screens;
    unsigned int numScreens;
} ClientScreenViewRec, *ClientScreenViewPtr;

static DevPrivateKeyRec ClientScreenViewPrivateKey;
static DixClientScreenViewProc ClientScreenViewProc;
static DixClientScreenSetupProc ClientScreenSetupProc;
static bool ClientScreenViewResolved;
static bool ClientScreenViewDestroyCallbackRegistered;

/** Release a client's retained screen view at client destruction. */
static void dixDestroyClientScreenView(CallbackListPtr *pcbl, void *unused, void *calldata)
{
    ClientPtr client = calldata;
    ClientScreenViewPtr view =
        dixLookupPrivate(&client->devPrivates, &ClientScreenViewPrivateKey);

    if (view) {
        free(view->screens);
        free(view);
        dixSetPrivate(&client->devPrivates, &ClientScreenViewPrivateKey, NULL);
    }
}

bool dixSetClientScreenViewProc(DixClientScreenViewProc proc)
{
    if (!proc) {
        return false;
    }

    if (ClientScreenViewProc == proc) {
        return true;
    }

    if (ClientScreenViewResolved || ClientScreenViewProc) {
        return false;
    }

    ClientScreenViewProc = proc;
    return true;
}

bool dixSetClientScreenSetupProc(DixClientScreenSetupProc proc)
{
    if (!proc)
        return false;

    if (ClientScreenSetupProc == proc) {
        return true;
    }

    if (ClientScreenViewResolved || ClientScreenSetupProc) {
        return false;
    }

    ClientScreenSetupProc = proc;
    return TRUE;
}

bool dixGetClientScreenView(ClientPtr client,
                            ScreenPtr const **screens,
                            unsigned int *numScreens)
{
    if (!client || !screens || !numScreens ||
        !dixPrivateKeyRegistered(&ClientScreenViewPrivateKey)) {
        return false;
    }

    ClientScreenViewPtr view =
        dixLookupPrivate(&client->devPrivates, &ClientScreenViewPrivateKey);

    if (!view) {
        if (screenInfo.numScreens <= 0) {
            return false;
        }

        unsigned int num_available = screenInfo.numScreens;
        unsigned int num_visible = 0;

        view = calloc(1, sizeof(*view));
        if (!view) {
            return false;
        }

        view->screens = calloc(num_available, sizeof(*view->screens));
        if (!view->screens) {
            free(view);
            return FALSE;
        }

        if (ClientScreenViewProc) {
            if (!ClientScreenViewProc(client, screenInfo.screens,
                                      num_available, view->screens,
                                      &num_visible)) {
                goto failed;
            }
        }
        else {
            memcpy(view->screens, screenInfo.screens,
                   num_available * sizeof(*view->screens));
            num_visible = num_available;
        }

        if (!num_visible || num_visible > num_available) {
            goto failed;
        }

        for (unsigned int i = 0; i < num_visible; i++) {
            bool found = false;

            for (unsigned int j = 0; j < num_available; j++) {
                if (view->screens[i] == screenInfo.screens[j]) {
                    found = true;
                    break;
                }
            }

            if (!found) {
                goto failed;
            }

            for (unsigned int j = 0; j < i; j++) {
                if (view->screens[i] == view->screens[j]) {
                    goto failed;
                }
            }
        }

        view->numScreens = num_visible;
        dixSetPrivate(&client->devPrivates, &ClientScreenViewPrivateKey, view);
        ClientScreenViewResolved = true;
    }

    *screens = view->screens;
    *numScreens = view->numScreens;
    return TRUE;

failed:
    free(view->screens);
    free(view);
    return FALSE;
}

bool dixGetScreenPtrForRoot(ScreenPtr const *screens, unsigned int numScreens,
                            XID rootID, ScreenPtr *pScreen)
{
    if (!screens || !rootID || !pScreen) {
        return false;
    }

    for (unsigned int i = 0; i < numScreens; i++) {
        ScreenPtr screen = screens[i];

        if (screen && screen->root && screen->root->drawable.id == rootID) {
            *pScreen = screen;
            return true;
        }
    }

    return false;
}

bool dixGetClientScreenPtrForRoot(ClientPtr client, XID rootID, ScreenPtr *pScreen)
{
    ScreenPtr const *screens = NULL;
    unsigned int numScreens = 0;

    if (!dixGetClientScreenView(client, &screens, &numScreens)) {
        return false;
    }

    return dixGetScreenPtrForRoot(screens, numScreens, rootID, pScreen);
}

bool dixGetClientScreenPtr(ClientPtr client, int clientScreen, ScreenPtr *pScreen)
{
    ScreenPtr const *screens = NULL;
    unsigned int numScreens = 0;

    if (clientScreen < 0 ||
        !dixGetClientScreenView(client, &screens, &numScreens) ||
        (unsigned int) clientScreen >= numScreens ||
        !screens[clientScreen] || !screens[clientScreen]->root) {
        return false;
    }

    return dixGetClientScreenPtrForRoot(client,
                                        screens[clientScreen]->root->drawable.id,
                                        pScreen);
}

void dixSendConnAbort(ClientPtr pClient, const char *reason)
{
    xConnSetupPrefix csp = {
        .success = xFalse,
        .lengthReason = strlen(reason),
        .length = bytes_to_int32(csp.lengthReason),
        .majorVersion = X_PROTOCOL,
        .minorVersion = X_PROTOCOL_REVISION,
    };

    if (pClient->swapped) {
        swaps(&csp.majorVersion);
        swaps(&csp.minorVersion);
        swaps(&csp.length);
    }

    dixWriteToClient(pClient, sizeof(csp), &csp);
    dixWriteToClient(pClient, (int) csp.lengthReason, reason);
    pClient->noClientException = -1;
}

size_t dixConnBlockScreenStart(const char *connInfo)
{
    const xConnSetup *setup = (const xConnSetup *)connInfo;
    return (
        sizeof(xConnSetup) +
        pad_to_int32(setup->nbytesVendor) +
        setup->numFormats * sizeof(xPixmapFormat));
}

void dixInitConnectionBlock(void)
{
    if (!dixRegisterPrivateKey(&ClientScreenViewPrivateKey, PRIVATE_CLIENT, 0)) {
        FatalError("could not register client screen view private key");
    }

    if (!ClientScreenViewDestroyCallbackRegistered) {
        if (!AddCallback(&ClientDestroyCallback, dixDestroyClientScreenView, NULL)) {
            FatalError("could not register client screen view destroy callback");
        }
        ClientScreenViewDestroyCallbackRegistered = true;
    }
    free(ConnectionInfo);
    ConnectionInfo = NULL;
    ConnectionInfoSize = 0;

    x_rpcbuf_t rpcbuf = { 0 };

#ifdef XINERAMA
    if (PanoramiXIsEnabled()) {
        screenInfo.numRoots = 1;
        rpcbuf = PanoramiXCreateConnectionBlock();
    } else
#endif /* XINERAMA */
    {
        screenInfo.numRoots = screenInfo.numScreens;
        rpcbuf = dixBuildConnectionBlock(screenInfo.numScreens);
    }

    if (rpcbuf.error)
        FatalError("could not create connection block info");

    /* must not free the rpcbuf here, because we store the data elsewhere */
    ConnectionInfo = rpcbuf.buffer;
    ConnectionInfoSize = rpcbuf.wpos;
}

void x_rpcbuf_write_xWindowRoot(x_rpcbuf_t *rpcbuf, ScreenPtr pScreen)
{
    xWindowRoot root = {
        .windowId = pScreen->root->drawable.id,
        .defaultColormap = pScreen->defColormap,
        .whitePixel = pScreen->whitePixel,
        .blackPixel = pScreen->blackPixel,
        .currentInputMask = 0,      /* filled in when sent */
        .pixWidth = pScreen->width,
        .pixHeight = pScreen->height,
        .mmWidth = pScreen->mmWidth,
        .mmHeight = pScreen->mmHeight,
        .minInstalledMaps = pScreen->minInstalledCmaps,
        .maxInstalledMaps = pScreen->maxInstalledCmaps,
        .rootVisualID = pScreen->rootVisual,
        .backingStore = pScreen->backingStoreSupport,
        .saveUnders = FALSE,
        .rootDepth = pScreen->rootDepth,
        .nDepths = pScreen->numDepths,
    };
    x_rpcbuf_write_CARD8s(rpcbuf, (CARD8*)&root, sizeof(root));
};

void x_rpcbuf_write_xDepth(x_rpcbuf_t *rpcbuf, DepthPtr pDepth)
{
    /* write the xDepth header */
    xDepth depth = {
        .depth = pDepth->depth,
        .nVisuals = pDepth->numVids,
    };
    x_rpcbuf_write_CARD8s(rpcbuf, (CARD8*)&depth, sizeof(depth));
}

void x_rpcbuf_write_xVisualInfo(x_rpcbuf_t *rpcbuf, VisualPtr pVisual)
{
    xVisualType visual = {
        .visualID = pVisual->vid,
        .class = pVisual->class,
        .bitsPerRGB = pVisual->bitsPerRGBValue,
        .colormapEntries = pVisual->ColormapEntries,
        .redMask = pVisual->redMask,
        .greenMask = pVisual->greenMask,
        .blueMask = pVisual->blueMask,
    };
    x_rpcbuf_write_CARD8s(rpcbuf, (CARD8*)&visual, sizeof(visual));
}

void x_rpcbuf_write_xPixmapFormat(x_rpcbuf_t *rpcbuf, PixmapFormatPtr pPixmapFormat)
{
    xPixmapFormat format = {
        .depth = pPixmapFormat->depth,
        .bitsPerPixel = pPixmapFormat->bitsPerPixel,
        .scanLinePad = pPixmapFormat->scanlinePad,
    };
    x_rpcbuf_write_CARD8s(rpcbuf, (CARD8*)&format, sizeof(format));
}

x_rpcbuf_t dixBuildConnectionBlockForScreens(ScreenPtr const *screens,
                                             int numScreens)
{
    const char VendorString[] = "XLibre";
    x_rpcbuf_t rpcbuf = { 0 };

    if (!screens || numScreens <= 0)
        return (x_rpcbuf_t) { .error = true };

    xConnSetup setup = {
        /* Leave off the ridBase and ridMask, these must be sent with
           connection */
        .release = VENDOR_RELEASE,
        /*
         * per-server image and bitmap parameters are defined in Xmd.h
         */
        .imageByteOrder = screenInfo.imageByteOrder,

        .bitmapScanlineUnit = screenInfo.bitmapScanlineUnit,
        .bitmapScanlinePad = screenInfo.bitmapScanlinePad,

        .bitmapBitOrder = screenInfo.bitmapBitOrder,
        .motionBufferSize = NumMotionEvents(),
        .numRoots = numScreens,
        .nbytesVendor = strlen(VendorString),
        .numFormats = screenInfo.numPixmapFormats,
        .maxRequestSize = MAX_REQUEST_SIZE,
    };
    QueryMinMaxKeyCodes(&setup.minKeyCode, &setup.maxKeyCode);
    x_rpcbuf_write_CARD8s(&rpcbuf, (CARD8*)&setup, sizeof(setup));

    x_rpcbuf_write_string_pad(&rpcbuf, VendorString);

    for (int i = 0; i < screenInfo.numPixmapFormats; i++) {
        x_rpcbuf_write_xPixmapFormat(&rpcbuf, &(screenInfo.formats[i]));
    }

    for (int i = 0; i < numScreens; i++) {
        ScreenPtr walkScreen = screens[i];

        x_rpcbuf_write_xWindowRoot(&rpcbuf, walkScreen);

        DepthPtr pDepth = walkScreen->allowedDepths;
        for (int j = 0; j < walkScreen->numDepths; j++, pDepth++) {
            x_rpcbuf_write_xDepth(&rpcbuf, pDepth);
            for (int k = 0; k < pDepth->numVids; k++) {
                unsigned long vid = pDepth->vids[k];
                VisualPtr pVisual;
                for (pVisual = walkScreen->visuals;
                     pVisual->vid != vid; pVisual++);
                x_rpcbuf_write_xVisualInfo(&rpcbuf, pVisual);
            }
        }
    }

    return rpcbuf;
}

x_rpcbuf_t dixBuildConnectionBlock(int maxscreens)
{
    if (maxscreens <= 0) {
        maxscreens = screenInfo.numScreens;
    }
    else if (maxscreens > screenInfo.numScreens) {
        maxscreens = screenInfo.numScreens;
    }

    return dixBuildConnectionBlockForScreens(screenInfo.screens, maxscreens);
}

/** Fill per-root currentInputMask fields in a projected connection setup. */
static void dixFillConnectionInfoInputMasks(char *connInfo,
                                               ScreenPtr const *screens,
                                               unsigned int numScreens)
{
    xWindowRoot *root =
        (xWindowRoot *) (connInfo + dixConnBlockScreenStart(connInfo));

    for (unsigned int i = 0; i < numScreens; i++) {
        WindowPtr pRoot = screens[i]->root;
        root->currentInputMask = pRoot->eventMask | wOtherEventMasks(pRoot);

        xDepth *pDepth = (xDepth *) (root + 1);
        for (unsigned int j = 0; j < root->nDepths; j++) {
            pDepth = (xDepth *) (((char *) (pDepth + 1)) +
                                 pDepth->nVisuals * sizeof(xVisualType));
        }
        root = (xWindowRoot *) pDepth;
    }
}

char *dixNewConnectionInfoBlock(ClientPtr pClient, size_t *sz, size_t *scrOffset)
{
    ScreenPtr const *screens = NULL;
    unsigned int numScreens = 0;
    x_rpcbuf_t rpcbuf = { 0 };
    char *newone;
    size_t blocksize;

    if (!dixGetClientScreenView(pClient, &screens, &numScreens)) {
        return NULL;
    }

    rpcbuf = dixBuildConnectionBlockForScreens(screens, (int) numScreens);
    if (rpcbuf.error) {
        x_rpcbuf_clear(&rpcbuf);
        return NULL;
    }

    if (ClientScreenSetupProc &&
        !ClientScreenSetupProc(pClient, &rpcbuf, screens, numScreens)) {
        x_rpcbuf_clear(&rpcbuf);
        return NULL;
    }

    if (rpcbuf.error || !rpcbuf.buffer || rpcbuf.wpos > rpcbuf.size) {
        x_rpcbuf_clear(&rpcbuf);
        return NULL;
    }

    newone = rpcbuf.buffer;
    blocksize = rpcbuf.wpos;
    rpcbuf.buffer = NULL;
    x_rpcbuf_clear(&rpcbuf);

    ((xConnSetup *)newone)->ridBase = pClient->clientAsMask;
    ((xConnSetup *)newone)->ridMask = RESOURCE_ID_MASK;

    dixFillConnectionInfoInputMasks(newone, screens, numScreens);

    if (sz)
        *sz = blocksize;
    if (scrOffset)
        *scrOffset = dixConnBlockScreenStart(newone);

    return newone;
}
