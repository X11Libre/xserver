/**
 * Copyright © 2009 Red Hat, Inc.
 *
 *  Permission is hereby granted, free of charge, to any person obtaining a
 *  copy of this software and associated documentation files (the "Software"),
 *  to deal in the Software without restriction, including without limitation
 *  the rights to use, copy, modify, merge, publish, distribute, sublicense,
 *  and/or sell copies of the Software, and to permit persons to whom the
 *  Software is furnished to do so, subject to the following conditions:
 *
 *  The above copyright notice and this permission notice (including the next
 *  paragraph) shall be included in all copies or substantial portions of the
 *  Software.
 *
 *  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 *  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 *  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 *  THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 *  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 *  FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 *  DEALINGS IN THE SOFTWARE.
 */

/* Test relies on assert() */
#undef NDEBUG

#include <assert.h>
#include <dix-config.h>

#include <stdint.h>
#include <X11/Xatom.h>

#include "dix/atom_priv.h"
#include "dix/dix_priv.h"
#include "dix/input_priv.h"
#include "miext/extinit_priv.h"

#include "input.h"
#include "inputstr.h"
#include "scrnintstr.h"
#include "windowstr.h"
#include "exevents.h"
#include "xkbsrv.h"
#include "xserver-properties.h"
#include "Xext/sync/syncsrv.h"
#include "tests-common.h"

#include <X11/extensions/XIproto.h>

#include "Xext/xtest/xtest_priv.h"

/**
 */

/* from Xext/xtest.c */
extern DeviceIntPtr xtestpointer, xtestkeyboard;

/* Needed for the screen setup, otherwise we crash during sprite initialization */
static Bool
device_cursor_init(DeviceIntPtr dev, ScreenPtr screen)
{
    return TRUE;
}

static void
device_cursor_cleanup(DeviceIntPtr dev, ScreenPtr screen)
{
}

static void
xtest_init(void)
{
    static ScreenRec screen = {0};
    static ClientRec server_client = {0};
    static WindowRec root = {{0}};
    static WindowOptRec optional = {0};

    /* random stuff that needs initialization */
    root.drawable.id = 0xab;
    root.optional = &optional;
    screen.root = &root;
    screenInfo.numScreens = 1;
    screenInfo.screens[0] = &screen;
    screen.myNum = 0;
    screen.id = 100;
    screen.width = 640;
    screen.height = 480;
    screen.DeviceCursorInitialize = device_cursor_init;
    screen.DeviceCursorCleanup = device_cursor_cleanup;
    dixResetPrivates();
    serverClient = &server_client;
    InitClient(serverClient, 0, (void *) NULL);
    if (!InitClientResources(serverClient)) /* for root resources */
        FatalError("couldn't init server resources");
    InitAtoms();
    SyncExtensionInit();

    /* this also inits the xtest devices */
    InitCoreDevices();
}

static void
xtest_cleanup(void)
{
    CloseDownDevices();
}

static void
xtest_init_devices(void)
{
    xtest_init();

    assert(xtestpointer);
    assert(xtestkeyboard);
    assert(IsXTestDevice(xtestpointer, NULL));
    assert(IsXTestDevice(xtestkeyboard, NULL));
    assert(IsXTestDevice(xtestpointer, inputInfo.pointer));

    assert(IsXTestDevice(xtestkeyboard, inputInfo.keyboard));
    assert(GetXTestDevice(inputInfo.pointer) == xtestpointer);

    assert(GetXTestDevice(inputInfo.keyboard) == xtestkeyboard);

    xtest_cleanup();
}

/**
 * Each xtest devices has a property attached marking it. This property
 * cannot be changed.
 */
static void
xtest_properties(void)
{
    int rc;
    char value = 1;
    XIPropertyValuePtr prop;
    Atom xtest_prop;

    xtest_init();

    xtest_prop = XIGetKnownProperty(XI_PROP_XTEST_DEVICE);
    rc = XIGetDeviceProperty(xtestpointer, xtest_prop, &prop);
    assert(rc == Success);
    assert(prop);

    rc = XIGetDeviceProperty(xtestkeyboard, xtest_prop, &prop);
    assert(rc == Success);
    assert(prop != NULL);

    rc = XIChangeDeviceProperty(xtestpointer, xtest_prop,
                                XA_INTEGER, 8, PropModeReplace, 1, &value,
                                FALSE);
    assert(rc == BadAccess);
    rc = XIChangeDeviceProperty(xtestkeyboard, xtest_prop,
                                XA_INTEGER, 8, PropModeReplace, 1, &value,
                                FALSE);
    assert(rc == BadAccess);

    xtest_cleanup();
}

/**
 * xtest_valuator_bounds - exercise XTestCopyValuators at the MAX_VALUATORS
 * stack boundary. The vulnerable code accepted firstValuator == numAxes ==
 * MAX_VALUATORS and wrote valuators[MAX_VALUATORS] before rejecting the
 * request, smashing the stack. A sentinel placed immediately after the
 * array makes any out-of-bounds write observable.
 */
static void
xtest_valuator_bounds(void)
{
    const int sentinel = 0x12345678;
    int valuators[MAX_VALUATORS + 1];
    deviceValuator dv = {
        .num_valuators = 1,
        .valuator0 = 0xdeadbeef,
    };
    int i;

    for (i = 0; i <= MAX_VALUATORS; i++)
        valuators[i] = sentinel;

    /*
     * Vulnerable equality boundary: base == numAxes == MAX_VALUATORS.
     * Even a single valuator must be rejected; valuators[MAX_VALUATORS]
     * (the sentinel) must remain untouched.
     */
    assert(XTestCopyValuators(valuators, MAX_VALUATORS, MAX_VALUATORS,
                              &dv) == BadValue);
    assert(valuators[MAX_VALUATORS] == sentinel);

    /* The final six slots are valid, but the following slot is not. */
    dv.num_valuators = 6;
    dv.valuator0 = 10;
    dv.valuator1 = 11;
    dv.valuator2 = 12;
    dv.valuator3 = 13;
    dv.valuator4 = 14;
    dv.valuator5 = 15;
    assert(XTestCopyValuators(valuators, MAX_VALUATORS - 6,
                              MAX_VALUATORS, &dv) == Success);
    for (i = 0; i < 6; i++)
        assert(valuators[MAX_VALUATORS - 6 + i] == 10 + i);
    assert(valuators[MAX_VALUATORS] == sentinel);

    /* One more value would cross both the device and stack-array bounds. */
    for (i = 0; i <= MAX_VALUATORS; i++)
        valuators[i] = sentinel;
    assert(XTestCopyValuators(valuators, MAX_VALUATORS - 5,
                              MAX_VALUATORS, &dv) == BadValue);
    assert(valuators[MAX_VALUATORS - 5] == sentinel);
    assert(valuators[MAX_VALUATORS] == sentinel);

    /* Invalid counts: 0 and 7. */
    dv.num_valuators = 0;
    assert(XTestCopyValuators(valuators, 0, MAX_VALUATORS, &dv) == BadValue);
    for (i = 0; i <= MAX_VALUATORS; i++)
        assert(valuators[i] == sentinel);

    dv.num_valuators = 7;
    assert(XTestCopyValuators(valuators, 0, MAX_VALUATORS, &dv) == BadValue);
    for (i = 0; i <= MAX_VALUATORS; i++)
        assert(valuators[i] == sentinel);

    /* Negative base and out-of-range base. */
    for (i = 0; i <= MAX_VALUATORS; i++)
        valuators[i] = sentinel;
    dv.num_valuators = 1;
    assert(XTestCopyValuators(valuators, -1, MAX_VALUATORS, &dv) == BadValue);
    for (i = 0; i <= MAX_VALUATORS; i++)
        assert(valuators[i] == sentinel);

    assert(XTestCopyValuators(valuators, MAX_VALUATORS + 1, MAX_VALUATORS, &dv) == BadValue);
    for (i = 0; i <= MAX_VALUATORS; i++)
        assert(valuators[i] == sentinel);

    /* Multi-record: valid 6+6 chain (second record writes indices 6..11). */
    for (i = 0; i <= MAX_VALUATORS; i++)
        valuators[i] = sentinel;
    dv.num_valuators = 6;
    dv.valuator0 = 1;
    dv.valuator1 = 2;
    dv.valuator2 = 3;
    dv.valuator3 = 4;
    dv.valuator4 = 5;
    dv.valuator5 = 6;
    assert(XTestCopyValuators(valuators, 0, MAX_VALUATORS, &dv) == Success);
    for (i = 0; i < 6; i++)
        assert(valuators[i] == i + 1);
    assert(valuators[6] == sentinel);

    dv.valuator0 = 10;
    dv.valuator1 = 11;
    dv.valuator2 = 12;
    dv.valuator3 = 13;
    dv.valuator4 = 14;
    dv.valuator5 = 15;
    assert(XTestCopyValuators(valuators, 6, MAX_VALUATORS, &dv) == Success);
    for (i = 0; i < 6; i++)
        assert(valuators[6 + i] == 10 + i);
    assert(valuators[12] == sentinel);

    /* Later record crossing MAX_VALUATORS: base=35, count=2 -> would write 35,36. */
    for (i = 0; i <= MAX_VALUATORS; i++)
        valuators[i] = sentinel;
    dv.num_valuators = 2;
    dv.valuator0 = 100;
    dv.valuator1 = 101;
    assert(XTestCopyValuators(valuators, 35, MAX_VALUATORS, &dv) == BadValue);
    assert(valuators[35] == sentinel);
    assert(valuators[MAX_VALUATORS] == sentinel);

    /* Later record device-axis overrun: base=34, numAxes=35, count=2.
     * Stack check: MAX_VALUATORS - base = 2, count=2 <= 2 -> passes.
     * Device-axis check: numAxes - base = 1, count=2 > 1 -> fails.
     * This isolates the device-axis check from the stack check. */
    for (i = 0; i <= MAX_VALUATORS; i++)
        valuators[i] = sentinel;
    dv.num_valuators = 2;
    dv.valuator0 = 200;
    dv.valuator1 = 201;
    assert(XTestCopyValuators(valuators, 34, 35, &dv) == BadValue);
    assert(valuators[34] == sentinel);
    assert(valuators[35] == sentinel);
    assert(valuators[MAX_VALUATORS] == sentinel);

    /* Isolated MAX_VALUATORS stack-bound guard: device-axis room passes,
     * stack room fails.
     * base=35, numAxes=37, count=2:
     *   numAxes - base = 2, count=2 <= 2 -> device-axis check passes.
     *   MAX_VALUATORS - base = 1, count=2 > 1 -> stack-bound check fails.
     * If the MAX_VALUATORS check were removed, this would write indices 35,36.
     * This is a synthetic helper-level boundary test; a real device cannot
     * have numAxes > MAX_VALUATORS. */
    for (i = 0; i <= MAX_VALUATORS; i++)
        valuators[i] = sentinel;
    dv.num_valuators = 2;
    dv.valuator0 = 300;
    dv.valuator1 = 301;
    assert(XTestCopyValuators(valuators, 35, 37, &dv) == BadValue);
    assert(valuators[35] == sentinel);
    assert(valuators[MAX_VALUATORS] == sentinel);

    /* Isolated base >= MAX_VALUATORS check: base=36, numAxes=37, count=1.
     * base >= MAX_VALUATORS is checked first and must reject before any
     * destination write. This directly exercises the base >= MAX_VALUATORS
     * guard; real devices cannot have numAxes > MAX_VALUATORS. */
    for (i = 0; i <= MAX_VALUATORS; i++)
        valuators[i] = sentinel;
    dv.num_valuators = 1;
    dv.valuator0 = 400;
    assert(XTestCopyValuators(valuators, 36, 37, &dv) == BadValue);
    assert(valuators[MAX_VALUATORS] == sentinel);

    /* Original firstValuator == numAxes == MAX_VALUATORS equality boundary (base=36, numAxes=36). */
    for (i = 0; i <= MAX_VALUATORS; i++)
        valuators[i] = sentinel;
    dv.num_valuators = 1;
    assert(XTestCopyValuators(valuators, 36, 36, &dv) == BadValue);
    assert(valuators[MAX_VALUATORS] == sentinel);
}

const testfunc_t*
xtest_test(void)
{
    static const testfunc_t testfuncs[] = {
        xtest_init_devices,
        xtest_properties,
        xtest_valuator_bounds,
        NULL,
    };
    return testfuncs;
}
