/* SPDX-License-Identifier: MIT OR X11
 *
 * Copyright © 2026 Antoni Sawicki
 *
 * Xsdl - input: moves SDL keyboard and mouse events into the X server.
 */
#include <kdrive-config.h>

#include "dix/dix_priv.h"

#include "sdl.h"

/* X keycodes are 8 to 255 */
#define SDL_MIN_KEYCODE 8
#define SDL_MAX_KEYCODE 255

/* X button numbers for the mouse wheel */
#define SDL_WHEEL_UP    4
#define SDL_WHEEL_DOWN  5
#define SDL_WHEEL_LEFT  6
#define SDL_WHEEL_RIGHT 7

Bool sdlUserQuit;

static KdKeyboardInfo *sdlKbd;
static KdPointerInfo *sdlMouse;
static Bool sdlKbdEnabled;
static Bool sdlMouseEnabled;
static unsigned long sdlButtons;    /* KD_BUTTON_x bits that are down */
static Bool sdlKeyDown[SDL_MAX_KEYCODE + 1];

/* Option -emulate3, for a pointer device with one or two buttons: button 1
   with an Alt (Option) key is button 2, and button 1 with a Super
   (Command, Windows) key is button 3. */
Bool sdlEmulate3;
/* The user holds these keys down, but for X they are released: a program
   must see button 2 and not Alt + button 2. */
static Bool sdlKeyHeld[SDL_MAX_KEYCODE + 1];
static int sdlFakeButton;       /* what button 1 is until its release, or 0 */

/* X keycodes (the Linux input event code + 8) */
#define SDL_KEY_ALT_L   64
#define SDL_KEY_ALT_R   108
#define SDL_KEY_SUPER_L 133
#define SDL_KEY_SUPER_R 134

static void sdlKey(int keycode, Bool down)
{
    if (!sdlKbd || !sdlKbdEnabled) {
        return;
    }
    if (keycode < SDL_MIN_KEYCODE || keycode > SDL_MAX_KEYCODE) {
        return;
    }
    if (sdlKeyHeld[keycode]) {
        /* the release for X was sent before */
        if (!down) {
            sdlKeyHeld[keycode] = FALSE;
        }
        return;
    }
    if (sdlKeyDown[keycode] == down) {
        return;
    }

    sdlKeyDown[keycode] = down;
    KdEnqueueKeyboardEvent(sdlKbd, keycode, !down);
}

/** Release all keys, so that no modifier stays down when the window
 *  loses the focus (for example after Alt-Tab or Cmd-Tab). */
static void sdlReleaseAllKeys(void)
{
    int keycode;

    for (keycode = SDL_MIN_KEYCODE; keycode <= SDL_MAX_KEYCODE; keycode++) {
        sdlKey(keycode, FALSE);
    }
}

/** The button that button 1 is at this time (option -emulate3): 2 or 3
 *  when the user holds an Alt or a Super key, else 1. */
static int sdlEmulatedButton(void)
{
    static const int alt[2] = { SDL_KEY_ALT_L, SDL_KEY_ALT_R };
    static const int super[2] = { SDL_KEY_SUPER_L, SDL_KEY_SUPER_R };
    const int *keys;
    int i, button;

    if (sdlKeyDown[alt[0]] || sdlKeyDown[alt[1]] ||
        sdlKeyHeld[alt[0]] || sdlKeyHeld[alt[1]]) {
        keys = alt;
        button = 2;
    }
    else if (sdlKeyDown[super[0]] || sdlKeyDown[super[1]] ||
             sdlKeyHeld[super[0]] || sdlKeyHeld[super[1]]) {
        keys = super;
        button = 3;
    }
    else {
        return 1;
    }

    /* release the key for X, and know that the user holds it */
    for (i = 0; i < 2; i++) {
        if (sdlKeyDown[keys[i]]) {
            sdlKey(keys[i], FALSE);
            sdlKeyHeld[keys[i]] = TRUE;
        }
    }
    return button;
}

static void sdlMotion(int x, int y)
{
    if (!sdlMouse || !sdlMouseEnabled) {
        return;
    }
    KdEnqueuePointerEvent(sdlMouse, sdlButtons | KD_POINTER_DESKTOP, x, y, 0);
}

/** Press and release one button without a pointer move. */
static void sdlClick(int button, int count)
{
    unsigned long bit = 1UL << (button - 1);

    if (!sdlMouse || !sdlMouseEnabled) {
        return;
    }

    while (count-- > 0) {
        KdEnqueuePointerEvent(sdlMouse, sdlButtons | bit | KD_MOUSE_DELTA,
                              0, 0, 0);
        KdEnqueuePointerEvent(sdlMouse, sdlButtons | KD_MOUSE_DELTA,
                              0, 0, 0);
    }
}

Bool sdlProcessEvents(void)
{
    SdlHostEvent ev;
    Bool any = FALSE;

    if (!sdlHostEventsPending()) {
        return FALSE;
    }

    input_lock();
    while (sdlHostPollEvent(&ev)) {
        any = TRUE;

        switch (ev.type) {
        case XSDL_EV_QUIT:
            sdlUserQuit = TRUE;
            dispatchException |= DE_TERMINATE;
            isItTimeToYield = TRUE;
            break;

        case XSDL_EV_KEY:
            sdlKey(ev.code, ev.down);
            break;

        case XSDL_EV_MOTION:
            sdlMotion(ev.x, ev.y);
            break;

        case XSDL_EV_BUTTON:
            if (ev.code < 1 || ev.code > 8) {
                break;
            }
            if (ev.code == 1 && ev.down && sdlEmulate3) {
                sdlFakeButton = sdlEmulatedButton();
            }
            if (ev.code == 1 && sdlFakeButton) {
                /* the release is for the same button as the press */
                ev.code = sdlFakeButton;
                if (!ev.down) {
                    sdlFakeButton = 0;
                }
            }
            if (ev.down) {
                sdlButtons |= 1UL << (ev.code - 1);
            }
            else {
                sdlButtons &= ~(1UL << (ev.code - 1));
            }
            sdlMotion(ev.x, ev.y);
            break;

        case XSDL_EV_WHEEL:
            if (ev.y > 0) {
                sdlClick(SDL_WHEEL_UP, ev.y);
            }
            else if (ev.y < 0) {
                sdlClick(SDL_WHEEL_DOWN, -ev.y);
            }
            if (ev.x > 0) {
                sdlClick(SDL_WHEEL_RIGHT, ev.x);
            }
            else if (ev.x < 0) {
                sdlClick(SDL_WHEEL_LEFT, -ev.x);
            }
            break;

        case XSDL_EV_FOCUS:
            if (!ev.down) {
                sdlReleaseAllKeys();
                memset(sdlKeyHeld, 0, sizeof(sdlKeyHeld));
            }
            else {
                sdlClipboardHostChanged();
            }
            break;

        case XSDL_EV_CLIPBOARD:
            sdlClipboardHostChanged();
            break;

        case XSDL_EV_RESIZE:
            sdlScreenResizeFromHost(ev.x, ev.y);
            break;

        default:
            break;
        }
    }
    input_unlock();

    return any;
}

/* Pointer driver */

static Status sdlMouseInit(KdPointerInfo *pi)
{
    pi->nAxes = 3;
    pi->nButtons = 8;
    free(pi->name);
    pi->name = strdup("Xsdl virtual mouse");
    sdlMouse = pi;
    return Success;
}

static Status sdlMouseEnable(KdPointerInfo *pi)
{
    sdlMouseEnabled = TRUE;
    return Success;
}

static void sdlMouseDisable(KdPointerInfo *pi)
{
    sdlMouseEnabled = FALSE;
}

static void sdlMouseFini(KdPointerInfo *pi)
{
    sdlMouse = NULL;
}

KdPointerDriver sdlPointerDriver = {
    .name    = "sdl",
    .Init    = sdlMouseInit,
    .Enable  = sdlMouseEnable,
    .Disable = sdlMouseDisable,
    .Fini    = sdlMouseFini,
};

/* Keyboard driver */

static Status sdlKeyboardInit(KdKeyboardInfo *ki)
{
    ki->minScanCode = SDL_MIN_KEYCODE;
    ki->maxScanCode = SDL_MAX_KEYCODE;
    free(ki->name);
    ki->name = strdup("Xsdl virtual keyboard");
    sdlKbd = ki;
    return Success;
}

static Status sdlKeyboardEnable(KdKeyboardInfo *ki)
{
    sdlKbdEnabled = TRUE;
    return Success;
}

static void sdlKeyboardDisable(KdKeyboardInfo *ki)
{
    sdlKbdEnabled = FALSE;
}

static void sdlKeyboardFini(KdKeyboardInfo *ki)
{
    sdlKbd = NULL;
}

static void sdlKeyboardLeds(KdKeyboardInfo *ki, int leds)
{
}

static void sdlKeyboardBell(KdKeyboardInfo *ki, int volume, int frequency,
                            int duration)
{
    if (!sdlNoBell) {
        sdlHostBell(volume, frequency, duration);
    }
}

KdKeyboardDriver sdlKeyboardDriver = {
    .name    = "sdl",
    .Init    = sdlKeyboardInit,
    .Enable  = sdlKeyboardEnable,
    .Leds    = sdlKeyboardLeds,
    .Bell    = sdlKeyboardBell,
    .Disable = sdlKeyboardDisable,
    .Fini    = sdlKeyboardFini,
};
