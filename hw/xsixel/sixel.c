/*
 * SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright (C) 2026 by the Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 */
#include <dix-config.h>
#include "xsixel.h"
#include "sixel-plus.h"
#include "globals.h"
#include "dix/input_priv.h"
#include "dix/inpututils_priv.h"
#include "inputstr.h"
#include "os.h"
#include "xkbsrv.h"

#include <X11/keysym.h>
#include <curses.h>
#include <sys/ioctl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <unistd.h>

static SCREEN *terminal;
static OsTimerPtr resizeTimer;
static struct sigaction savedWinch;
static Bool winchOverridden;
static DeviceIntPtr keyboard;
static DeviceIntPtr pointer;
static int width, height, cols, rows;
static Bool pixelMouse;
/* Outside the range of ncurses' built-in keys and extended terminfo keys. */
#define KEY_SGR_MOUSE (KEY_MAX + 4096)
#define KEY_FRAME_ACK (KEY_MAX + 4097)
static char sgrReport[32];
static int sgrLength = -1;
static int ackDigits = -1;
static unsigned ackId;
static int cellWidth, cellHeight;
/** Restore the terminal modes and release the encoder and pixel buffer. */
void
xsixelClose(void)
{
    if (resizeTimer) {
        TimerFree(resizeTimer);
        resizeTimer = NULL;
    }
    xsixelStopOutput();
    if (terminal) {
        RemoveNotifyFd(STDIN_FILENO);
        fputs("\033[?1003l\033[?1016l\033[?1006l\033[?80r", stdout);
        sgrLength = -1;
        ackDigits = -1;
        endwin();
        delscreen(terminal);
        terminal = NULL;
    }
    if (winchOverridden) {
        sigaction(SIGWINCH, &savedWinch, NULL);
        winchOverridden = FALSE;
    }
}

/** Read one CSI reply before the shared startup deadline, including fragmented replies. */
static Bool
readReply(char *reply, size_t capacity, CARD32 start)
{
    size_t length = 0;
    enum { IDLE, ESCAPE, CSI } state = IDLE;
    CARD32 elapsed;

    while ((elapsed = GetTimeInMillis() - start) < 1000) {
        timeout(1000 - elapsed);
        int ch = getch();
        if (ch == ERR)
            break;
        if (ch == 0x1b)
            state = ESCAPE;
        else if (ch == 0x9b || (state == ESCAPE && ch == '[')) {
            state = CSI;
            length = 0;
        }
        else if (state == CSI && ch >= 0x20 && ch <= 0x7e && length + 1 < capacity) {
            reply[length++] = ch;
            if (ch >= 0x40) {
                reply[length] = '\0';
                return TRUE;
            }
        }
        else
            state = IDLE;
    }
    return FALSE;
}

/** Parse the DA1 option list. The VT100 reports a bitmask instead of options. */
static Bool
deviceAttributes(const char *reply, Bool *sixel)
{
    if (*reply++ != '?')
        return FALSE;
    size_t digits = strspn(reply, "0123456789");
    if (!digits)
        return FALSE;
    Bool vt100 = digits == 1 && *reply == '1';
    Bool found = FALSE;
    reply += digits;
    while (*reply == ';') {
        reply++;
        digits = strspn(reply, "0123456789");
        if (!digits)
            return FALSE;
        if (digits == 1 && *reply == '4')
            found = TRUE;
        reply += digits;
    }
    if (strcmp(reply, "c") != 0)
        return FALSE;
    *sixel = found && !vt100;
    return TRUE;
}

/** Confirm SIXEL and pixel mouse support on the actual tty, including over SSH. */
static void
probeTerminal(struct winsize *ws)
{
    Bool haveSize = ws->ws_xpixel && ws->ws_ypixel;
    Bool haveDA = FALSE, haveMouse = FALSE, sixel = FALSE;
    Bool announced = FALSE;
    unsigned features = 0, dpi = 0, legacyDpi = 0;
    Bool legacyScroll = FALSE;
    char reply[256];

    cellWidth = cellHeight = 0;
    if (xsixelWantsSixelPlus())
        fputs(SIXEL_PLUS_QUERY, stdout);
    if (xsixelWantsLegacyRGB())
        fputs("\033[=1u", stdout);
    Bool wantCell = xsixelWantsCellSize() &&
        (!haveSize || ws->ws_xpixel % cols || ws->ws_ypixel % rows);
    if (wantCell)
        fputs("\033[16t", stdout);
    pixelMouse = FALSE;
    if (!haveSize)
        fputs("\033[14t", stdout);
    /* Try SGR-Pixels, then ask whether it actually took effect. */
    fputs("\033[?1016h\033[?1016$p\033[c", stdout);
    fflush(stdout);
    CARD32 start = GetTimeInMillis();
    while (!(haveDA && haveMouse && haveSize && !wantCell) && readReply(reply, sizeof(reply), start)) {
        unsigned int h, w;
        int consumed = 0;
        char mask[6], resolution[6];

        if (xsixelWantsSixelPlus() &&
            sscanf(reply, "=1;%5[0-9];%5[0-9]s%n", mask, resolution, &consumed) == 2 &&
            consumed == strlen(reply) && atoi(resolution) >= 48 && atoi(resolution) <= 768) {
            announced = TRUE;
            features = atoi(mask);
            dpi = atoi(resolution);
        }
        else if (xsixelWantsLegacyRGB() && sscanf(reply, "=1;%5uu%n", &h, &consumed) == 1 &&
                 consumed == strlen(reply) && h >= 48 && h <= 768) {
            legacyDpi = h;
        }
        else if (xsixelWantsLegacyRGB() && strcmp(reply, "=1;1w") == 0) {
            legacyScroll = TRUE;
        }
        else if (deviceAttributes(reply, &sixel)) {
            haveDA = TRUE;
            if (!sixel)
                break;
        }
        else if (strncmp(reply, "?1016;", 6) == 0 &&
                 reply[6] >= '0' && reply[6] <= '4' && strcmp(reply + 7, "$y") == 0) {
            haveMouse = TRUE;
            pixelMouse = reply[6] == '1' || reply[6] == '3';
        }
        else if (wantCell && sscanf(reply, "6;%5u;%5ut%n", &h, &w, &consumed) == 2 &&
                 consumed == strlen(reply) && h && h <= UINT16_MAX && w && w <= UINT16_MAX) {
            cellWidth = w;
            cellHeight = h;
            wantCell = FALSE;
        }
        else if (!haveSize && sscanf(reply, "4;%5u;%5ut%n", &h, &w, &consumed) == 2 &&
                 consumed == strlen(reply) && h && h <= UINT16_MAX && w && w <= UINT16_MAX) {
            ws->ws_xpixel = w;
            ws->ws_ypixel = h;
            haveSize = TRUE;
        }
    }
    if (!sixel) {
        /* Leave the alternate screen before printing the diagnostic on the tty. */
        xsixelClose();
        FatalError("%s\n", haveDA ? "Terminal does not advertise SIXEL support" :
                   "Could not confirm SIXEL support: no valid primary device attributes reply");
    }
    if (!haveSize && cellWidth && cellHeight) {
        if (cellWidth > UINT16_MAX / cols || cellHeight > UINT16_MAX / rows)
            FatalError("Unsupported SIXEL terminal cell dimensions\n");
        ws->ws_xpixel = cols * cellWidth;
        ws->ws_ypixel = rows * cellHeight;
    }
    if (xsixelWantsCellSize() && !cellWidth && haveSize &&
        ws->ws_xpixel % cols == 0 && ws->ws_ypixel % rows == 0) {
        cellWidth = ws->ws_xpixel / cols;
        cellHeight = ws->ws_ypixel / rows;
    }
    if (!announced && legacyDpi) {
        features = SIXEL_PLUS_ALL;
        if (!legacyScroll)
            features &= ~SIXEL_PLUS_SCROLL;
        dpi = legacyDpi;
    }
    int w = ws->ws_xpixel ? ws->ws_xpixel : cols * 8;
    int h = ws->ws_ypixel ? ws->ws_ypixel : rows * 16;
    unsigned selected = xsixelSelectFeatures(announced, features,
                                            w <= XSIXEL_MAX_WIDTH && h <= XSIXEL_MAX_HEIGHT);
    if (xsixelRGB && !monitorResolution)
        monitorResolution = dpi;
    if (announced)
        fprintf(stdout, "\033[=1;%us", selected);
    if (!pixelMouse)
        fputs("\033[?1016l", stdout);
}

/** Enter terminal mode and return the pixel dimensions for the X screen. */
void
xsixelOpen(int *screenWidth, int *screenHeight)
{
    struct winsize ws;
    if (terminal || !isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO) ||
        ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) < 0 || !ws.ws_row || !ws.ws_col)
        FatalError("Xsixel requires one screen and an interactive terminal\n");
    cols = ws.ws_col;
    rows = ws.ws_row;
    terminal = newterm(NULL, stdout, stdin);
    if (!terminal)
        FatalError("Could not initialize terminal (check TERM)\n");
    cbreak();
    noecho();
    fputs("\033[?80s", stdout);
    probeTerminal(&ws);
    if (xsixelUsesAutoResize()) {
        /* ncurses' implicit resize can write escape sequences between SIXEL chunks. */
        struct sigaction ignore = {.sa_handler = SIG_IGN};
        sigemptyset(&ignore.sa_mask);
        if (sigaction(SIGWINCH, &ignore, &savedWinch) < 0)
            FatalError("Could not manage terminal resize notifications\n");
        winchOverridden = TRUE;
    }
    width = ws.ws_xpixel ? ws.ws_xpixel : ws.ws_col * 8;
    height = ws.ws_ypixel ? ws.ws_ypixel : ws.ws_row * 16;
    if (width < 1 || height < 1 || width > 16384 || height > 16384 ||
        (size_t)width * height > 64 * 1024 * 1024)
        FatalError("Unsupported SIXEL terminal dimensions %d x %d\n", width, height);

    *screenWidth = width;
    *screenHeight = height;
    xsixelStartOutput(width, height, cols, rows, cellWidth, cellHeight);
    keypad(stdscr, TRUE);
    nodelay(stdscr, TRUE);
    curs_set(0);
    mouseinterval(0);
    mousemask(ALL_MOUSE_EVENTS | REPORT_MOUSE_POSITION, NULL);
    /* Decode both SGR modes here. Ncurses can discard cell-mode releases. */
    if (define_key("\033[<", KEY_SGR_MOUSE) == ERR)
        FatalError("Could not register SGR mouse input\n");
    if (xsixelUsesFrameAcks() && define_key("\033[=", KEY_FRAME_ACK) == ERR)
        FatalError("Could not register frame acknowledgements\n");
    refresh();
    /* Anchor full-screen images at the top instead of scrolling the viewport. */
    fputs("\033[?80h\033[?1003h", stdout);
    fputs(pixelMouse ? "\033[?1016h" : "\033[?1006h", stdout);
    fflush(stdout);
}

/** Synthesize a key press and release using group zero of the active XKB map. */
static void
keyStroke(KeySym sym)
{
    if (!keyboard || !keyboard->public.on || !keyboard->key)
        return;
    XkbDescPtr map = keyboard->key->xkbInfo->desc;
    int shift = 0, code = 0, level = 0;
    for (int k = map->min_key_code; k <= map->max_key_code; k++) {
        if (!XkbKeyNumGroups(map, k))
            continue;
        if (XkbKeySymEntry(map, k, 0, 0) == XK_Shift_L)
            shift = k;
        for (int l = 0; l < 2 && l < XkbKeyGroupWidth(map, k, 0); l++) {
            if (!code && XkbKeySymEntry(map, k, l, 0) == sym) {
                code = k;
                level = l;
            }
        }
    }
    if (!code || (level && !shift))
        return;
    if (level)
        QueueKeyboardEvents(keyboard, KeyPress, shift);
    QueueKeyboardEvents(keyboard, KeyPress, code);
    QueueKeyboardEvents(keyboard, KeyRelease, code);
    if (level)
        QueueKeyboardEvents(keyboard, KeyRelease, shift);
}

/** Map a cell to its first pixel, with the outer edges reachable. */
static int
cellPixel(int cell, int cells, int pixels)
{
    if (cell <= 0)
        return 0;
    if (cell >= cells - 1)
        return pixels - 1;
    return (int64_t)cell * pixels / cells;
}

/** Position the pointer using the tty geometry that sized the X screen. */
static void
movePointer(int x, int y, Bool pixels)
{
    int coords[] = {pixels ? min(x, width - 1) : cellPixel(x, cols, width),
                    pixels ? min(y, height - 1) : cellPixel(y, rows, height)};
    ValuatorMask mask;
    valuator_mask_set_range(&mask, 0, 2, coords);
    QueuePointerEvents(pointer, MotionNotify, 0, POINTER_ABSOLUTE | POINTER_SCREEN, &mask);
}

/** Dispatch an event decoded by ncurses. */
static void
mouseEvent(void)
{
    MEVENT m;
    if (getmouse(&m) != OK || !pointer->public.on)
        return;
    movePointer(m.x, m.y, FALSE);
    const mmask_t press[] = {BUTTON1_PRESSED, BUTTON2_PRESSED, BUTTON3_PRESSED};
    const mmask_t release[] = {BUTTON1_RELEASED, BUTTON2_RELEASED, BUTTON3_RELEASED};
    const mmask_t click[] = {BUTTON1_CLICKED, BUTTON2_CLICKED, BUTTON3_CLICKED};
    for (int b = 0; b < 3; b++) {
        if (m.bstate & (press[b] | click[b]))
            QueuePointerEvents(pointer, ButtonPress, b + 1, 0, NULL);
        if (m.bstate & (release[b] | click[b]))
            QueuePointerEvents(pointer, ButtonRelease, b + 1, 0, NULL);
    }
    int wheel = 0;
    if (m.bstate & BUTTON4_PRESSED)
        wheel = 4;
    else if (m.bstate & BUTTON5_PRESSED)
        wheel = 5;
    if (wheel) {
        QueuePointerEvents(pointer, ButtonPress, wheel, 0, NULL);
        QueuePointerEvents(pointer, ButtonRelease, wheel, 0, NULL);
    }
}

/** Collect an SGR cell or pixel report across reads. */
static Bool
sgrMouseInput(int key)
{
    if (key == KEY_SGR_MOUSE) {
        sgrLength = 0;
        return TRUE;
    }
    if (sgrLength < 0)
        return FALSE;

    if ((key >= '0' && key <= '9') || key == ';') {
        if (sgrLength < sizeof(sgrReport))
            sgrReport[sgrLength++] = key;
        return TRUE;
    }

    int length = sgrLength;
    sgrLength = -1;
    if (key != 'M' && key != 'm')
        return FALSE;
    if (length >= sizeof(sgrReport) || !pointer->public.on)
        return TRUE;

    unsigned int code, x, y;
    int consumed = 0;
    sgrReport[length] = '\0';
    if (sscanf(sgrReport, "%3u;%5u;%5u%n", &code, &x, &y, &consumed) != 3 ||
        consumed != length || x == 0 || y == 0 || code >= 128)
        return TRUE;

    movePointer(x - 1, y - 1, pixelMouse);
    unsigned int button = (code & 3) + 1;
    if (code & 32) /* Hover or drag: button state is already in the X event queue. */
        return TRUE;
    if (code & 64) {
        if (key == 'M') {
            QueuePointerEvents(pointer, ButtonPress, button + 3, 0, NULL);
            QueuePointerEvents(pointer, ButtonRelease, button + 3, 0, NULL);
        }
    }
    else if (button <= 3) {
        QueuePointerEvents(pointer, key == 'M' ? ButtonPress : ButtonRelease,
                           button, 0, NULL);
    }
    return TRUE;
}

static Bool
frameAckInput(int key)
{
    if (key == KEY_FRAME_ACK) {
        ackDigits = 0;
        ackId = 0;
        return TRUE;
    }
    if (ackDigits < 0)
        return FALSE;
    if (key >= '0' && key <= '9') {
        if (ackDigits < 6) {
            ++ackDigits;
            ackId = ackId * 10 + (key - '0');
        } else
            ackDigits = 7;
        return TRUE;
    }
    if (key == 'n' && ackDigits <= 6 && ackId)
        xsixelAcknowledgeFrame(screenInfo.screens[0], ackId);
    if (key == 'x' && xsixelScroll && ackDigits <= 6 && ackId)
        xsixelRejectFrame(screenInfo.screens[0], ackId);
    ackDigits = -1;
    return key == 'n' || (key == 'x' && xsixelScroll);
}

/** Drain pending terminal events when the server reports readable input. */
static void
readInput(int fd, int ready, void *data)
{
    struct pollfd tty = { .fd = fd, .events = POLLIN };
    if (poll(&tty, 1, 0) > 0 && (tty.revents & (POLLHUP | POLLERR))) {
        GiveUp(0);
        return;
    }
    int key;
    while ((key = getch()) != ERR) {
        if (frameAckInput(key) || sgrMouseInput(key))
            continue;
        switch (key) {
        case KEY_MOUSE: mouseEvent(); break;
        case KEY_LEFT: keyStroke(XK_Left); break;
        case KEY_RIGHT: keyStroke(XK_Right); break;
        case KEY_UP: keyStroke(XK_Up); break;
        case KEY_DOWN: keyStroke(XK_Down); break;
        case KEY_BACKSPACE: case 127: keyStroke(XK_BackSpace); break;
        case KEY_ENTER: case '\n': case '\r': keyStroke(XK_Return); break;
        case '\t': keyStroke(XK_Tab); break;
        case 27: keyStroke(XK_Escape); break;
        default: if (key >= 32 && key <= 126) keyStroke(key); break;
        }
    }
}

/* SSH window-change does not make the tty readable. Check its geometry in the
 * X server event loop, with no framebuffer work in a signal handler. */
static CARD32
checkTerminalSize(OsTimerPtr timer, CARD32 now, void *data)
{
    struct winsize size;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 &&
        size.ws_col && size.ws_row && size.ws_xpixel && size.ws_ypixel &&
        size.ws_xpixel <= XSIXEL_MAX_WIDTH && size.ws_ypixel <= XSIXEL_MAX_HEIGHT &&
        size.ws_xpixel % size.ws_col == 0 && size.ws_ypixel % size.ws_row == 0 &&
        (size.ws_xpixel != width || size.ws_ypixel != height || size.ws_col != cols || size.ws_row != rows)) {
        if (!xsixelResizeScreen(size.ws_xpixel, size.ws_ypixel, size.ws_col, size.ws_row))
            FatalError("Could not allocate the resized Xsixel screen\n");
        width = size.ws_xpixel;
        height = size.ws_ypixel;
        cols = size.ws_col;
        rows = size.ws_row;
    }
    return 40;
}

/** Deliver tty input to the framebuffer server's keyboard and pointer devices. */
void
xsixelInput(DeviceIntPtr k, DeviceIntPtr p)
{
    keyboard = k;
    pointer = p;
    if (!SetNotifyFd(STDIN_FILENO, readInput, X_NOTIFY_READ, NULL))
        FatalError("Could not register terminal input\n");
    if (xsixelUsesAutoResize() && !(resizeTimer = TimerSet(NULL, 0, 40, checkTerminalSize, NULL)))
        FatalError("Could not monitor the terminal size\n");
}
