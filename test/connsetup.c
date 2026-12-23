/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */

#undef NDEBUG

#include <dix-config.h>
#include <assert.h>

#include "include/dixstruct.h"
#include "dix/dix_priv.h"
#include "tests-common.h"

static Bool testScreenView(ClientPtr client,
                           ScreenPtr const *available,
                           unsigned int num_available,
                           ScreenPtr *visible,
                           unsigned int *num_visible)
{
    (void) client;
    (void) available;
    (void) num_available;
    (void) visible;
    (void) num_visible;
    return TRUE;
}

static Bool otherScreenView(ClientPtr client,
                            ScreenPtr const *available,
                            unsigned int num_available,
                            ScreenPtr *visible,
                            unsigned int *num_visible)
{
    return testScreenView(client, available, num_available, visible, num_visible);
}

static Bool testScreenSetup(ClientPtr client,
                            x_rpcbuf_t *rpcbuf,
                            ScreenPtr const *screens,
                            unsigned int numScreens)
{
    (void) client;
    (void) rpcbuf;
    (void) screens;
    (void) numScreens;
    return TRUE;
}

static Bool otherScreenSetup(ClientPtr client,
                             x_rpcbuf_t *rpcbuf,
                             ScreenPtr const *screens,
                             unsigned int numScreens)
{
    return testScreenSetup(client, rpcbuf, screens, numScreens);
}

static void
screen_view_provider_registration(void)
{
    assert(dixSetClientScreenViewProc(testScreenView));
    assert(dixSetClientScreenViewProc(testScreenView));
    assert(!dixSetClientScreenViewProc(otherScreenView));

    assert(dixSetClientScreenSetupProc(testScreenSetup));
    assert(dixSetClientScreenSetupProc(testScreenSetup));
    assert(!dixSetClientScreenSetupProc(otherScreenSetup));
}

const testfunc_t*
connsetup_test(void)
{
    static const testfunc_t testfuncs[] = {
        screen_view_provider_registration,
        NULL,
    };

    return testfuncs;
}
