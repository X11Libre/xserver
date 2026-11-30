/*
 * SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright (C) 2026 by the Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 */

#include <dix-config.h>

#include "xsixel.h"
#include "dix/dix_priv.h"
#include "dix/input_priv.h"
#include "mi/mi_priv.h"
#include "exevents.h"
#include "inputstr.h"
#include "xserver-properties.h"

/* Motion comes from terminal reports. There is no hardware feedback to set. */
static void
pointerControl(DeviceIntPtr device, PtrCtrl *settings)
{
}

static int
devicePower(DeviceIntPtr device, int request)
{
    switch (request) {
    case DEVICE_ON:
    case DEVICE_OFF:
    case DEVICE_CLOSE:
        device->public.on = request == DEVICE_ON;
        break;
    default:
        return BadMatch;
    }
    return Success;
}

static int
pointerControlProc(DeviceIntPtr device, int request)
{
    if (request != DEVICE_INIT)
        return devicePower(device, request);
    static const char *const buttonNames[] = {
        BTN_LABEL_PROP_BTN_LEFT, BTN_LABEL_PROP_BTN_MIDDLE, BTN_LABEL_PROP_BTN_RIGHT,
        BTN_LABEL_PROP_BTN_WHEEL_UP, BTN_LABEL_PROP_BTN_WHEEL_DOWN,
        BTN_LABEL_PROP_BTN_HWHEEL_LEFT, BTN_LABEL_PROP_BTN_HWHEEL_RIGHT,
    };
    enum { buttons = 13 };
    Atom labels[buttons];
    CARD8 mapping[1 + buttons] = { 0 }; /* X button numbers start at one. */
    Atom unknown = XIGetKnownProperty(BTN_LABEL_PROP_BTN_UNKNOWN);
    Atom axes[] = { XIGetKnownProperty(AXIS_LABEL_PROP_REL_X),
                    XIGetKnownProperty(AXIS_LABEL_PROP_REL_Y) };

    for (unsigned i = 0; i < buttons; i++) {
        mapping[i + 1] = i + 1;
        labels[i] = i < ARRAY_SIZE(buttonNames) ? XIGetKnownProperty(buttonNames[i]) : unknown;
    }
    if (!InitPointerDeviceStruct(&device->public, mapping, buttons, labels,
                                 pointerControl, GetMotionHistorySize(), ARRAY_SIZE(axes), axes))
        FatalError("Xsixel could not initialize the terminal pointer\n");
    return Success;
}

static int
keyboardControlProc(DeviceIntPtr device, int request)
{
    if (request != DEVICE_INIT)
        return devicePower(device, request);
    if (CoreKeyboardProc(device, DEVICE_INIT) != Success)
        FatalError("Xsixel could not initialize the terminal keyboard\n");
    return Success;
}

static DeviceIntPtr
terminalDevice(const char *type, const char *name, DeviceProc control)
{
    Atom atom = dixAddAtom(type);
    DeviceIntPtr device = AddInputDevice(serverClient, control, TRUE);
    if (!device || atom == None || atom == BAD_RESOURCE)
        FatalError("Xsixel could not register %s\n", name);
    AssignTypeAndName(device, atom, name);
    return device;
}

void
InitInput(int argc, char **argv)
{
    DeviceIntPtr pointer = terminalDevice(XI_MOUSE, "Xsixel mouse", pointerControlProc);
    DeviceIntPtr keyboard = terminalDevice(XI_KEYBOARD, "Xsixel keyboard", keyboardControlProc);

    mieqInit();
    xsixelInput(keyboard, pointer);
}

void
ProcessInputEvents(void)
{
    mieqProcessInputEvents();
}

void
CloseInput(void)
{
    xsixelClose();
    mieqFini();
}

void
DDXRingBell(int volume, int pitch, int duration)
{
    /* A bell byte would enter the display stream in the middle of a frame. */
}
