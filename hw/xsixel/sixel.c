/* SPDX-License-Identifier: MIT */
#include <dix-config.h>
#include "xsixel.h"
#include "dix/input_priv.h"
#include "dix/inpututils_priv.h"
#include "pixmapstr.h"
#include "inputstr.h"
#include "shadow.h"
#include "scrnintstr.h"
#include "os.h"
#include "os/ddx_priv.h"
#include "xkbsrv.h"

#include <X11/keysym.h>
#include <curses.h>
#include <sixel.h>
#include <sys/ioctl.h>
#include <poll.h>
#include <unistd.h>

static SCREEN *terminal;
static DeviceIntPtr keyboard;
static DeviceIntPtr pointer;
static int width, height, cols, rows;
static Bool pixelMouse;
/* Outside the range of ncurses' built-in keys and extended terminfo keys. */
#define KEY_SGR_MOUSE (KEY_MAX + 4096)
static char sgrReport[32];
static int sgrLength = -1;
static unsigned char *rgb;
static sixel_output_t *output;
static sixel_dither_t *palette;
/** Fixed and high-color encoders are reusable. Adaptive palettes belong to one frame. */
static enum { COLOR_FIXED, COLOR_ADAPTIVE, COLOR_HIGH } colorMode = COLOR_FIXED;

/** Select how the RGB framebuffer is represented in SIXEL. */
int
ddxProcessArgument(int argc, char *argv[], int i)
{
    if (strcmp(argv[i], "-colors") != 0)
        return 0;
    if (i + 1 == argc)
        FatalError("-colors requires fixed, adaptive or high\n");
    const char *mode = argv[i + 1];
    if (!strcmp(mode, "fixed"))
        colorMode = COLOR_FIXED;
    else if (!strcmp(mode, "adaptive"))
        colorMode = COLOR_ADAPTIVE;
    else if (!strcmp(mode, "high"))
        colorMode = COLOR_HIGH;
    else
        FatalError("Unknown -colors mode '%s' (use fixed, adaptive or high)\n", mode);
    return 2;
}

/** Describe the tty requirements in the server help output. */
void
ddxUseMsg(void)
{
    ErrorF("Xsixel uses the foreground SIXEL terminal for its screen, keyboard and pointer.\n");
    ErrorF("-colors fixed|adaptive|high   fixed xterm palette (default), per-frame palette or 15-bit SIXEL\n");
}

/** Restore the terminal modes and release the encoder and pixel buffer. */
void
xsixelClose(void)
{
    if (terminal) {
        RemoveNotifyFd(STDIN_FILENO);
        fputs("\033[?1003l\033[?1016l\033[?1006l\033[?80r", stdout);
        sgrLength = -1;
        endwin();
        delscreen(terminal);
        terminal = NULL;
    }
    if (output)
        sixel_output_unref(output);
    if (palette)
        sixel_dither_unref(palette);
    output = NULL;
    palette = NULL;
    free(rgb);
    rgb = NULL;
}

/** Write a chunk of encoded SIXEL data to the foreground terminal. */
static int
writePixels(char *data, int size, void *closure)
{
    return fwrite(data, 1, size, stdout);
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
    char reply[256];

    pixelMouse = FALSE;
    if (!haveSize)
        fputs("\033[14t", stdout);
    /* Try SGR-Pixels, then ask whether it actually took effect. */
    fputs("\033[?1016h\033[?1016$p\033[c", stdout);
    fflush(stdout);
    CARD32 start = GetTimeInMillis();
    while (!(haveDA && haveMouse && haveSize) && readReply(reply, sizeof(reply), start)) {
        unsigned int h, w;
        int consumed = 0;

        if (deviceAttributes(reply, &sixel)) {
            haveDA = TRUE;
            if (!sixel)
                break;
        }
        else if (strncmp(reply, "?1016;", 6) == 0 &&
                 reply[6] >= '0' && reply[6] <= '4' && strcmp(reply + 7, "$y") == 0) {
            haveMouse = TRUE;
            pixelMouse = reply[6] == '1' || reply[6] == '3';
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
    width = ws.ws_xpixel ? ws.ws_xpixel : ws.ws_col * 8;
    height = ws.ws_ypixel ? ws.ws_ypixel : ws.ws_row * 16;
    if (width < 1 || height < 1 || width > 16384 || height > 16384 ||
        (size_t)width * height > 64 * 1024 * 1024)
        FatalError("Unsupported SIXEL terminal dimensions %d x %d\n", width, height);

    *screenWidth = width;
    *screenHeight = height;
    rgb = calloc((size_t)width * height, 3);
    if (colorMode == COLOR_FIXED)
        palette = sixel_dither_get(SIXEL_BUILTIN_XTERM256);
    else if (colorMode == COLOR_HIGH && SIXEL_FAILED(sixel_dither_new(&palette, -1, NULL)))
        FatalError("Could not initialize high-color SIXEL palette\n");
    if (!rgb || (colorMode != COLOR_ADAPTIVE && !palette) ||
        SIXEL_FAILED(sixel_output_new(&output, writePixels, NULL, NULL)))
        FatalError("Could not initialize SIXEL output\n");
    if (palette) {
        sixel_dither_set_pixelformat(palette, SIXEL_PIXELFORMAT_RGB888);
        sixel_dither_set_diffusion_type(palette, SIXEL_DIFFUSE_NONE);
    }
    keypad(stdscr, TRUE);
    nodelay(stdscr, TRUE);
    curs_set(0);
    mouseinterval(0);
    if (!(mousemask(ALL_MOUSE_EVENTS | REPORT_MOUSE_POSITION, NULL) & BUTTON1_PRESSED))
        FatalError("Xsixel requires terminal mouse reporting (check TERM)\n");
    /* Decode pixels ourselves. Older terminfo entries also need our SGR decoder. */
    if ((pixelMouse || key_defined("\033[<") != KEY_MOUSE) &&
        define_key("\033[<", KEY_SGR_MOUSE) == ERR)
        FatalError("Could not register SGR mouse input\n");
    refresh();
    /* Anchor full-screen images at the top instead of scrolling the viewport. */
    fputs("\033[?80h\033[?1003h", stdout);
    fputs(pixelMouse ? "\033[?1016h" : "\033[?1006h", stdout);
    fflush(stdout);
}

/** Create a fresh color lookup for adaptive frames so cached indices cannot go stale. */
static SIXELSTATUS
encodeFrame(void)
{
    if (colorMode != COLOR_ADAPTIVE)
        return sixel_encode(rgb, width, height, 3, palette, output);

    sixel_dither_t *framePalette = NULL;
    SIXELSTATUS status = sixel_dither_new(&framePalette, 256, NULL);
    if (SIXEL_FAILED(status))
        return status;
    status = sixel_dither_initialize(framePalette, rgb, width, height, SIXEL_PIXELFORMAT_RGB888,
                                     SIXEL_LARGE_AUTO, SIXEL_REP_AUTO, SIXEL_QUALITY_LOW);
    if (SIXEL_SUCCEEDED(status)) {
        sixel_dither_set_diffusion_type(framePalette, SIXEL_DIFFUSE_NONE);
        status = sixel_encode(rgb, width, height, 3, framePalette, output);
    }
    sixel_dither_unref(framePalette);
    return status;
}

/** Convert the damaged screen pixmap to RGB and present one full SIXEL frame. */
static void
sixelUpdate(ScreenPtr screen, shadowBufPtr buf)
{
    PixmapPtr pix = buf->pPixmap;
    if (!terminal || pix->drawable.width != width || pix->drawable.height != height ||
        pix->drawable.bitsPerPixel != 32)
        return;
    for (int y = 0; y < height; y++) {
        const CARD32 *row = (const CARD32 *)((const char *)pix->devPrivate.ptr + (size_t)y * pix->devKind);
        unsigned char *dst = rgb + (size_t)y * width * 3;
        for (int x = 0; x < width; x++) {
            *dst++ = row[x] >> 16;
            *dst++ = row[x] >> 8;
            *dst++ = row[x];
        }
    }
    fputs("\033[H", stdout);
    if (SIXEL_FAILED(encodeFrame()) ||
        fflush(stdout) == EOF || ferror(stdout))
        GiveUp(0);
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
        if (sgrMouseInput(key))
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

/** Deliver tty input to the framebuffer server's keyboard and pointer devices. */
void
xsixelInput(DeviceIntPtr k, DeviceIntPtr p)
{
    keyboard = k;
    pointer = p;
    if (!SetNotifyFd(STDIN_FILENO, readInput, X_NOTIFY_READ, NULL))
        FatalError("Could not register terminal input\n");
}

static CreateScreenResourcesProcPtr createResources;

/** Register the screen pixmap for damage notifications once resources exist. */
static Bool
attachPixmap(ScreenPtr screen)
{
    screen->CreateScreenResources = createResources;
    if (!createResources(screen))
        return FALSE;
    return shadowAdd(screen, screen->GetScreenPixmap(screen), sixelUpdate, NULL, 0, NULL);
}

/** Install the shadow update hook before the server creates screen resources. */
Bool
xsixelAttach(ScreenPtr screen)
{
    if (!shadowSetup(screen))
        return FALSE;
    createResources = screen->CreateScreenResources;
    screen->CreateScreenResources = attachPixmap;
    return TRUE;
}
