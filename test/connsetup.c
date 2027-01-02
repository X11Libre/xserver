/* SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */

#undef NDEBUG

#include <dix-config.h>
#include <assert.h>

#include "include/dixstruct.h"
#include "dix/dix_priv.h"
#include "scrnintstr.h"
#include "windowstr.h"
#include "tests-common.h"

/** Return a valid test client screen view. */
static bool testScreenView(ClientPtr client,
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
    return true;
}

/** Return a distinct test view provider. */
static bool otherScreenView(ClientPtr client,
                            ScreenPtr const *available,
                            unsigned int num_available,
                            ScreenPtr *visible,
                            unsigned int *num_visible)
{
    return testScreenView(client, available, num_available, visible, num_visible);
}

/** Accept a test connection-setup projection. */
static bool testScreenSetup(ClientPtr client,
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

/** Return a distinct test setup provider. */
static bool otherScreenSetup(ClientPtr client,
                             x_rpcbuf_t *rpcbuf,
                             ScreenPtr const *screens,
                             unsigned int numScreens)
{
    return testScreenSetup(client, rpcbuf, screens, numScreens);
}

/** Check idempotent and exclusive provider registration. */
static void screen_view_provider_registration(void)
{
    assert(dixSetClientScreenViewProc(testScreenView));
    assert(dixSetClientScreenViewProc(testScreenView));
    assert(!dixSetClientScreenViewProc(otherScreenView));

    assert(dixSetClientScreenSetupProc(testScreenSetup));
    assert(dixSetClientScreenSetupProc(testScreenSetup));
    assert(!dixSetClientScreenSetupProc(otherScreenSetup));
}

/** Check root-XID resolution independently of server myNum values. */
static void screen_root_lookup(void)
{
    WindowRec roots[2] = { 0 };
    ScreenRec screens[2] = { 0 };
    ScreenPtr view[] = { &screens[0], &screens[1] };
    ScreenPtr resolved = NULL;

    roots[0].drawable.id = 0x100;
    roots[1].drawable.id = 0x200;
    screens[0].root = &roots[0];
    screens[1].root = &roots[1];
    screens[0].myNum = 1;
    screens[1].myNum = 0;

    assert(dixGetScreenPtrForRoot(view, 2, roots[0].drawable.id, &resolved));
    assert(resolved == &screens[0]);
    assert(dixGetScreenPtrForRoot(view, 2, roots[1].drawable.id, &resolved));
    assert(resolved == &screens[1]);
    assert(!dixGetScreenPtrForRoot(view, 2, 0x300, &resolved));
}

/** Return the DIX connection-setup unit tests. */
const testfunc_t *connsetup_test(void)
{
    static const testfunc_t testfuncs[] = {
        screen_view_provider_registration,
        screen_root_lookup,
        NULL,
    };

    return testfuncs;
}
