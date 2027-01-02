/* SPDX-License-Identifier: MIT OR X11
 *
 * Copyright © 2026 Antoni Sawicki
 *
 * Xsdl - the SDL side: window, texture, palette, input events, cursors.
 *
 * Do not include X server headers here. See sdlhost.h.
 */
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>
/* main() is in sdlinit.c; this only declares SDL_SetMainReady() */
#define SDL_MAIN_HANDLED
#include <SDL3/SDL_main.h>

#include "sdlhost.h"

SdlHostOptions sdlHostOptions = {
    .zoom = 1,
    .fps = 60,
};

/* poll intervals in milliseconds, see sdlHostPollDelay() */
#define POLL_ACTIVE_MS  4
#define POLL_FOCUS_MS   10
#define POLL_IDLE_MS    50
#define ACTIVE_TIME_MS  1000

static struct {
    bool inited;
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture;
    SDL_PixelFormat format;     /* of the texture */
    SdlHostFb fb;
    bool resizePending;         /* the user changed the window size */
    int resizeW, resizeH;       /* the new window size */
    Uint64 resizeTime;          /* when the size changed last */
    Uint64 resizeOwn;           /* when this program set the window size */
    uint32_t palette[256];      /* XRGB8888 */
    bool needPresent;
    bool dumpStale;             /* debug: the dump file is not current */
    Uint64 dumpDue;             /* debug: when to write the dump file */
    Uint64 lastActivity;
    float wheelX, wheelY;       /* fractions of a wheel step */
    int pendingWheelX, pendingWheelY;
    int mouseX, mouseY;
} host;

/* The user changed the window size: wait this long for the last size. */
#define RESIZE_SETTLE_MS    150
/* This program changed the window size: for this long, a size change is
   not from the user. */
#define RESIZE_OWN_MS       700
/* The smallest and the largest X screen that the window can make. */
#define RESIZE_MIN          160
#define RESIZE_MAX          8192

static int clampInt(float v, int max);

/* The bell: see sdlHostBell(). */
static SDL_AudioStream *bellStream;
static bool bellFailed;         /* no sound device: do not try again */
static Uint64 bellTime;         /* the time of the last bell */
static void bellIdle(void);

/* OpenGL for the GLX extension: see the end of this file. The contexts
   need a window. It is not shown: all drawing goes to framebuffer
   objects. */
static SDL_Window *glWindow;
static SDL_GLContext glWanted;  /* the context that the GLX code uses now */

/* The renderer of SDL can use OpenGL and make its own context current.
   Give the GLX code its context back. */
static void sdlHostGlRestore(void)
{
    if (glWindow && glWanted && SDL_GL_GetCurrentContext() != glWanted) {
        SDL_GL_MakeCurrent(glWindow, glWanted);
    }
}


/*
 * SDL scancodes are USB HID usage numbers. The X server uses the "evdev" XKB
 * rules, where the keycode is the Linux input event code plus 8. This table
 * gives the Linux input event code for each SDL scancode.
 */
static const unsigned char scancodeToEvdev[SDL_SCANCODE_COUNT] = {
    [SDL_SCANCODE_ESCAPE] = 1,
    [SDL_SCANCODE_1] = 2,
    [SDL_SCANCODE_2] = 3,
    [SDL_SCANCODE_3] = 4,
    [SDL_SCANCODE_4] = 5,
    [SDL_SCANCODE_5] = 6,
    [SDL_SCANCODE_6] = 7,
    [SDL_SCANCODE_7] = 8,
    [SDL_SCANCODE_8] = 9,
    [SDL_SCANCODE_9] = 10,
    [SDL_SCANCODE_0] = 11,
    [SDL_SCANCODE_MINUS] = 12,
    [SDL_SCANCODE_EQUALS] = 13,
    [SDL_SCANCODE_BACKSPACE] = 14,
    [SDL_SCANCODE_TAB] = 15,
    [SDL_SCANCODE_Q] = 16,
    [SDL_SCANCODE_W] = 17,
    [SDL_SCANCODE_E] = 18,
    [SDL_SCANCODE_R] = 19,
    [SDL_SCANCODE_T] = 20,
    [SDL_SCANCODE_Y] = 21,
    [SDL_SCANCODE_U] = 22,
    [SDL_SCANCODE_I] = 23,
    [SDL_SCANCODE_O] = 24,
    [SDL_SCANCODE_P] = 25,
    [SDL_SCANCODE_LEFTBRACKET] = 26,
    [SDL_SCANCODE_RIGHTBRACKET] = 27,
    [SDL_SCANCODE_RETURN] = 28,
    [SDL_SCANCODE_LCTRL] = 29,
    [SDL_SCANCODE_A] = 30,
    [SDL_SCANCODE_S] = 31,
    [SDL_SCANCODE_D] = 32,
    [SDL_SCANCODE_F] = 33,
    [SDL_SCANCODE_G] = 34,
    [SDL_SCANCODE_H] = 35,
    [SDL_SCANCODE_J] = 36,
    [SDL_SCANCODE_K] = 37,
    [SDL_SCANCODE_L] = 38,
    [SDL_SCANCODE_SEMICOLON] = 39,
    [SDL_SCANCODE_APOSTROPHE] = 40,
    [SDL_SCANCODE_GRAVE] = 41,
    [SDL_SCANCODE_LSHIFT] = 42,
    [SDL_SCANCODE_BACKSLASH] = 43,
    [SDL_SCANCODE_NONUSHASH] = 43,
    [SDL_SCANCODE_Z] = 44,
    [SDL_SCANCODE_X] = 45,
    [SDL_SCANCODE_C] = 46,
    [SDL_SCANCODE_V] = 47,
    [SDL_SCANCODE_B] = 48,
    [SDL_SCANCODE_N] = 49,
    [SDL_SCANCODE_M] = 50,
    [SDL_SCANCODE_COMMA] = 51,
    [SDL_SCANCODE_PERIOD] = 52,
    [SDL_SCANCODE_SLASH] = 53,
    [SDL_SCANCODE_RSHIFT] = 54,
    [SDL_SCANCODE_KP_MULTIPLY] = 55,
    [SDL_SCANCODE_LALT] = 56,
    [SDL_SCANCODE_SPACE] = 57,
    [SDL_SCANCODE_CAPSLOCK] = 58,
    [SDL_SCANCODE_F1] = 59,
    [SDL_SCANCODE_F2] = 60,
    [SDL_SCANCODE_F3] = 61,
    [SDL_SCANCODE_F4] = 62,
    [SDL_SCANCODE_F5] = 63,
    [SDL_SCANCODE_F6] = 64,
    [SDL_SCANCODE_F7] = 65,
    [SDL_SCANCODE_F8] = 66,
    [SDL_SCANCODE_F9] = 67,
    [SDL_SCANCODE_F10] = 68,
    [SDL_SCANCODE_NUMLOCKCLEAR] = 69,
    [SDL_SCANCODE_SCROLLLOCK] = 70,
    [SDL_SCANCODE_KP_7] = 71,
    [SDL_SCANCODE_KP_8] = 72,
    [SDL_SCANCODE_KP_9] = 73,
    [SDL_SCANCODE_KP_MINUS] = 74,
    [SDL_SCANCODE_KP_4] = 75,
    [SDL_SCANCODE_KP_5] = 76,
    [SDL_SCANCODE_KP_6] = 77,
    [SDL_SCANCODE_KP_PLUS] = 78,
    [SDL_SCANCODE_KP_1] = 79,
    [SDL_SCANCODE_KP_2] = 80,
    [SDL_SCANCODE_KP_3] = 81,
    [SDL_SCANCODE_KP_0] = 82,
    [SDL_SCANCODE_KP_PERIOD] = 83,
    [SDL_SCANCODE_LANG5] = 85,
    [SDL_SCANCODE_NONUSBACKSLASH] = 86,
    [SDL_SCANCODE_F11] = 87,
    [SDL_SCANCODE_F12] = 88,
    [SDL_SCANCODE_INTERNATIONAL1] = 89,
    [SDL_SCANCODE_LANG3] = 90,
    [SDL_SCANCODE_LANG4] = 91,
    [SDL_SCANCODE_INTERNATIONAL4] = 92,
    [SDL_SCANCODE_INTERNATIONAL2] = 93,
    [SDL_SCANCODE_INTERNATIONAL5] = 94,
    [SDL_SCANCODE_INTERNATIONAL6] = 95,
    [SDL_SCANCODE_KP_ENTER] = 96,
    [SDL_SCANCODE_RCTRL] = 97,
    [SDL_SCANCODE_KP_DIVIDE] = 98,
    [SDL_SCANCODE_PRINTSCREEN] = 99,
    [SDL_SCANCODE_RALT] = 100,
    [SDL_SCANCODE_HOME] = 102,
    [SDL_SCANCODE_UP] = 103,
    [SDL_SCANCODE_PAGEUP] = 104,
    [SDL_SCANCODE_LEFT] = 105,
    [SDL_SCANCODE_RIGHT] = 106,
    [SDL_SCANCODE_END] = 107,
    [SDL_SCANCODE_DOWN] = 108,
    [SDL_SCANCODE_PAGEDOWN] = 109,
    [SDL_SCANCODE_INSERT] = 110,
    [SDL_SCANCODE_DELETE] = 111,
    [SDL_SCANCODE_MUTE] = 113,
    [SDL_SCANCODE_VOLUMEDOWN] = 114,
    [SDL_SCANCODE_VOLUMEUP] = 115,
    [SDL_SCANCODE_POWER] = 116,
    [SDL_SCANCODE_KP_EQUALS] = 117,
    [SDL_SCANCODE_PAUSE] = 119,
    [SDL_SCANCODE_KP_COMMA] = 121,
    [SDL_SCANCODE_LANG1] = 122,
    [SDL_SCANCODE_LANG2] = 123,
    [SDL_SCANCODE_INTERNATIONAL3] = 124,
    [SDL_SCANCODE_LGUI] = 125,
    [SDL_SCANCODE_RGUI] = 126,
    [SDL_SCANCODE_APPLICATION] = 127,
    [SDL_SCANCODE_STOP] = 128,
    [SDL_SCANCODE_AGAIN] = 129,
    [SDL_SCANCODE_UNDO] = 131,
    [SDL_SCANCODE_COPY] = 133,
    [SDL_SCANCODE_PASTE] = 135,
    [SDL_SCANCODE_FIND] = 136,
    [SDL_SCANCODE_CUT] = 137,
    [SDL_SCANCODE_HELP] = 138,
    [SDL_SCANCODE_MENU] = 139,
    [SDL_SCANCODE_F13] = 183,
    [SDL_SCANCODE_F14] = 184,
    [SDL_SCANCODE_F15] = 185,
    [SDL_SCANCODE_F16] = 186,
    [SDL_SCANCODE_F17] = 187,
    [SDL_SCANCODE_F18] = 188,
    [SDL_SCANCODE_F19] = 189,
    [SDL_SCANCODE_F20] = 190,
    [SDL_SCANCODE_F21] = 191,
    [SDL_SCANCODE_F22] = 192,
    [SDL_SCANCODE_F23] = 193,
    [SDL_SCANCODE_F24] = 194,
};

bool sdlHostInit(void)
{
    if (host.inited) {
        return true;
    }

    /* the X server has its own signal handlers and its own main() */
    SDL_SetMainReady();
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    /* the click that gives the window the focus is also a click for X */
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
    SDL_SetAppMetadata("Xsdl", NULL, "org.xlibre.Xsdl");

    /* headless: no window, so no video part of SDL (it also works on a
       computer with no display) */
    if (!SDL_Init(sdlHostOptions.headless ? 0 : SDL_INIT_VIDEO)) {
        sdlHostLog("Xsdl: SDL_Init: %s\n", SDL_GetError());
        return false;
    }

    /* black and white until the X server installs a colormap */
    memset(host.palette, 0xff, sizeof(host.palette));
    host.palette[0] = 0;

    host.inited = true;
    return true;
}

static bool lastPosValid;
static int lastPosX, lastPosY;

void sdlHostFini(void)
{
    if (!host.inited) {
        return;
    }

    if (bellStream) {
        SDL_DestroyAudioStream(bellStream);
        bellStream = NULL;
    }
    sdlHostGlFini();
    sdlHostScreenFini();
    if (host.texture) {
        SDL_DestroyTexture(host.texture);
    }
    if (host.renderer) {
        SDL_DestroyRenderer(host.renderer);
    }
    if (host.window) {
        lastPosValid = !sdlHostOptions.fullscreen &&
            SDL_GetWindowPosition(host.window, &lastPosX, &lastPosY);
        SDL_DestroyWindow(host.window);
    }
    SDL_Quit();
    memset(&host, 0, sizeof(host));
}

bool sdlHostLastWindowPos(int *x, int *y)
{
    *x = lastPosX;
    *y = lastPosY;
    return lastPosValid;
}

/* Make the window fit on the display. */
static void fitWindowSize(int *w, int *h)
{
    SDL_Rect bounds;
    /* space for the window title bar, which SDL does not report */
    const int margin = 40;

    if (!SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &bounds)) {
        return;
    }
    bounds.h -= margin;
    if (bounds.w <= 0 || bounds.h <= 0) {
        return;
    }

    if (*w > bounds.w) {
        *h = (int) ((Sint64) *h * bounds.w / *w);
        *w = bounds.w;
    }
    if (*h > bounds.h) {
        *w = (int) ((Sint64) *w * bounds.h / *h);
        *h = bounds.h;
    }
}

/**
 * The size of the window for an X screen.
 *
 * One pixel of the X screen is one pixel of the window (-zoom n: n pixels).
 * So the window has the size of the screen, and the user cannot change it:
 * SDL would scale the picture and the pixels would not be sharp. Only with
 * -resizeable can the window have a different size, because the X screen
 * then follows the window: a window that does not fit on the display
 * becomes smaller, and the screen gets that size a moment later.
 */
static void windowSize(int width, int height, int *w, int *h)
{
    int zoom = sdlHostOptions.zoom > 0 ? sdlHostOptions.zoom : 1;

    *w = width * zoom;
    *h = height * zoom;
    if (!sdlHostOptions.resizeable) {
        return;
    }
    fitWindowSize(w, h);
    if (*w != width * zoom || *h != height * zoom) {
        host.resizePending = true;
        host.resizeW = *w;
        host.resizeH = *h;
        host.resizeTime = SDL_GetTicks();
    }
}

static bool createWindow(int width, int height)
{
    SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY;
    SDL_Rect bounds;
    char title[256];
    int w = width, h = height;

    if (sdlHostOptions.resizeable) {
        flags |= SDL_WINDOW_RESIZABLE;
    }
    if (sdlHostOptions.fullscreen) {
        flags |= SDL_WINDOW_FULLSCREEN;
    }
    else {
        windowSize(width, height, &w, &h);
        if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &bounds) &&
            (w > bounds.w || h > bounds.h)) {
            sdlHostLog("Xsdl: the window (%dx%d) is larger than the display "
                       "(%dx%d): a part of the X screen is not visible. Use "
                       "a smaller -geometry, or -fullscreen or -resizeable\n",
                       w, h, bounds.w, bounds.h);
        }
    }

    if (sdlHostOptions.title) {
        SDL_snprintf(title, sizeof(title), "%s", sdlHostOptions.title);
    }
    else {
        SDL_snprintf(title, sizeof(title), "Xsdl :%s%s%s",
                     sdlHostOptions.display ? sdlHostOptions.display : "0",
                     sdlHostOptions.target ? " - " : "",
                     sdlHostOptions.target ? sdlHostOptions.target : "");
    }

    host.window = SDL_CreateWindow(title, w, h, flags);
    if (!host.window) {
        sdlHostLog("Xsdl: SDL_CreateWindow: %s\n", SDL_GetError());
        return false;
    }
    /* after a restart: the window comes back where it was */
    {
        const char *pos = SDL_getenv("XSDL_WINDOW_POS");
        int x, y;

        if (pos && !sdlHostOptions.fullscreen &&
            SDL_sscanf(pos, "%d,%d", &x, &y) == 2) {
            SDL_SetWindowPosition(host.window, x, y);
        }
    }

    host.renderer = SDL_CreateRenderer(host.window, NULL);
    if (!host.renderer) {
        sdlHostLog("Xsdl: SDL_CreateRenderer: %s\n", SDL_GetError());
        return false;
    }
    /* a present that waits for vsync would stop the whole X server */
    SDL_SetRenderVSync(host.renderer, 0);

    return true;
}

/* Make the texture that holds the picture of the screen. The old
   texture stays when this fails. */
static bool textureCreate(int width, int height)
{
    SDL_Texture *texture = SDL_CreateTexture(host.renderer, host.format,
                                             SDL_TEXTUREACCESS_STREAMING,
                                             width, height);
    bool pixelArt = false;

    if (!texture) {
        sdlHostLog("Xsdl: SDL_CreateTexture: %s\n", SDL_GetError());
        return false;
    }
    if (host.texture) {
        SDL_DestroyTexture(host.texture);
    }
    host.texture = texture;
#if SDL_VERSION_ATLEAST(3, 4, 0)
    /* sharp pixels at integer scales, smooth edges at the other scales */
    pixelArt = SDL_SetTextureScaleMode(host.texture, SDL_SCALEMODE_PIXELART);
#endif
    if (!pixelArt) {
        SDL_SetTextureScaleMode(host.texture, SDL_SCALEMODE_NEAREST);
    }

    /* Full screen: SDL scales the screen to the display and keeps the
       aspect ratio. A window: only whole pixels, also if the system gave
       the window a size that this program did not ask for (a tiling
       window manager, or the time before the X screen follows the window
       with -resizeable). */
    SDL_SetRenderLogicalPresentation(host.renderer, width, height,
                                     sdlHostOptions.fullscreen ?
                                     SDL_LOGICAL_PRESENTATION_LETTERBOX :
                                     SDL_LOGICAL_PRESENTATION_INTEGER_SCALE);
    return true;
}

bool sdlHostScreenInit(int width, int height, int depth, SdlHostFb *fb)
{
    SDL_PixelFormat format = SDL_PIXELFORMAT_XRGB8888;

    if (!host.inited || width <= 0 || height <= 0) {
        return false;
    }

    sdlHostScreenFini();

    memset(&host.fb, 0, sizeof(host.fb));
    host.fb.width = width;
    host.fb.height = height;
    host.fb.depth = depth;

    switch (depth) {
    case 1:
        host.fb.bitsPerPixel = 1;
        break;
    case 8:
        host.fb.bitsPerPixel = 8;
        break;
    case 15:
        host.fb.bitsPerPixel = 16;
        host.fb.redMask = 0x7c00;
        host.fb.greenMask = 0x03e0;
        host.fb.blueMask = 0x001f;
        format = SDL_PIXELFORMAT_XRGB1555;
        break;
    case 16:
        host.fb.bitsPerPixel = 16;
        host.fb.redMask = 0xf800;
        host.fb.greenMask = 0x07e0;
        host.fb.blueMask = 0x001f;
        format = SDL_PIXELFORMAT_RGB565;
        break;
    case 24:
        host.fb.bitsPerPixel = 32;
        host.fb.redMask = 0xff0000;
        host.fb.greenMask = 0x00ff00;
        host.fb.blueMask = 0x0000ff;
        break;
    default:
        sdlHostLog("Xsdl: depth %d is not supported (use 1, 8, 15, 16, 24)\n",
                   depth);
        return false;
    }

    /* the X server wants each line padded to 32 bits */
    host.fb.byteStride = ((width * host.fb.bitsPerPixel + 31) >> 5) << 2;
    host.fb.pixels = calloc(height, host.fb.byteStride);
    if (!host.fb.pixels) {
        return false;
    }

    if (sdlHostOptions.headless) {
        *fb = host.fb;
        return true;
    }

    if (!host.window && !createWindow(width, height)) {
        return false;
    }

    host.format = format;
    host.resizeOwn = SDL_GetTicks();
    if (!textureCreate(width, height)) {
        return false;
    }

    host.needPresent = true;
    host.lastActivity = SDL_GetTicks();
    *fb = host.fb;
    return true;
}

bool sdlHostScreenResize(int width, int height, bool setWindow, SdlHostFb *fb)
{
    uint8_t *pixels;
    int stride;

    if (!host.inited || !host.fb.pixels || width <= 0 || height <= 0) {
        return false;
    }

    stride = ((width * host.fb.bitsPerPixel + 31) >> 5) << 2;
    pixels = calloc(height, stride);
    if (!pixels) {
        return false;
    }

    if (!sdlHostOptions.headless) {
        if (!textureCreate(width, height)) {
            free(pixels);
            return false;
        }
        if (setWindow && !sdlHostOptions.fullscreen) {
            int w, h;

            /* SDL tells about this change too: that is not the user */
            host.resizeOwn = SDL_GetTicks();
            host.resizePending = false;
            windowSize(width, height, &w, &h);
            SDL_SetWindowSize(host.window, w, h);
        }
        host.needPresent = true;
    }

    free(host.fb.pixels);
    host.fb.pixels = pixels;
    host.fb.width = width;
    host.fb.height = height;
    host.fb.byteStride = stride;
    host.mouseX = clampInt(host.mouseX, width);
    host.mouseY = clampInt(host.mouseY, height);
    *fb = host.fb;
    return true;
}

void sdlHostScreenFini(void)
{
    free(host.fb.pixels);
    host.fb.pixels = NULL;
}

void sdlHostSetColor(unsigned index, unsigned red, unsigned green,
                     unsigned blue)
{
    if (index < 256) {
        host.palette[index] = ((red & 0xff) << 16) | ((green & 0xff) << 8) |
                              (blue & 0xff);
    }
}

void sdlHostGetColor(unsigned index, unsigned *red, unsigned *green,
                     unsigned *blue)
{
    uint32_t rgb = index < 256 ? host.palette[index] : 0;

    *red = (rgb >> 16) & 0xff;
    *green = (rgb >> 8) & 0xff;
    *blue = rgb & 0xff;
}

void sdlHostUpdate(int x1, int y1, int x2, int y2)
{
    const SdlHostFb *fb = &host.fb;
    SDL_Rect rect;
    void *pixels;
    int pitch, x, y;

    if (!host.texture || !fb->pixels) {
        return;
    }

    if (x1 < 0) {
        x1 = 0;
    }
    if (y1 < 0) {
        y1 = 0;
    }
    if (x2 > fb->width) {
        x2 = fb->width;
    }
    if (y2 > fb->height) {
        y2 = fb->height;
    }
    if (x1 >= x2 || y1 >= y2) {
        return;
    }

    rect.x = x1;
    rect.y = y1;
    rect.w = x2 - x1;
    rect.h = y2 - y1;
    if (!SDL_LockTexture(host.texture, &rect, &pixels, &pitch)) {
        return;
    }

    for (y = 0; y < rect.h; y++) {
        const uint8_t *src = fb->pixels + (size_t) (y1 + y) * fb->byteStride;
        uint8_t *dst = (uint8_t *) pixels + (size_t) y * pitch;

        switch (fb->bitsPerPixel) {
        case 1: {
            /* the X server packs the bits in 32 bit units */
            const uint32_t *bits = (const uint32_t *) (const void *) src;
            uint32_t *out = (uint32_t *) (void *) dst;

            for (x = x1; x < x2; x++) {
#if SDL_BYTEORDER == SDL_LIL_ENDIAN
                unsigned bit = (bits[x >> 5] >> (x & 31)) & 1;
#else
                unsigned bit = (bits[x >> 5] >> (31 - (x & 31))) & 1;
#endif
                *out++ = host.palette[bit];
            }
            break;
        }
        case 8: {
            uint32_t *out = (uint32_t *) (void *) dst;

            for (x = x1; x < x2; x++) {
                *out++ = host.palette[src[x]];
            }
            break;
        }
        case 16:
            memcpy(dst, src + (size_t) x1 * 2, (size_t) rect.w * 2);
            break;
        default:
            memcpy(dst, src + (size_t) x1 * 4, (size_t) rect.w * 4);
            break;
        }
    }

    SDL_UnlockTexture(host.texture);
    host.needPresent = true;
    sdlHostGlRestore();
}

/*
 * Debug aid: if the environment variable XSDL_DEBUG_DUMP has a file name,
 * save what the window shows to that file (BMP), at most one time a second.
 */
static void debugDumpFrame(void)
{
    static const char *path;
    static bool checked;
    static Uint64 last;
    SDL_Surface *surface;
    Uint64 now;

    if (!checked) {
        path = SDL_getenv("XSDL_DEBUG_DUMP");
        checked = true;
    }
    if (!path || !*path) {
        return;
    }

    now = SDL_GetTicks();
    if (last && now - last < 1000) {
        /* sdlHostNeedsPresent() asks for one more present later */
        host.dumpStale = true;
        host.dumpDue = last + 1000;
        return;
    }
    last = now;
    host.dumpStale = false;

    surface = SDL_RenderReadPixels(host.renderer, NULL);
    if (surface) {
        SDL_SaveBMP(surface, path);
        SDL_DestroySurface(surface);
    }
}

void sdlHostPresent(void)
{
    if (!host.renderer || !host.texture) {
        return;
    }

    SDL_SetRenderDrawColor(host.renderer, 0, 0, 0, SDL_ALPHA_OPAQUE);
    SDL_RenderClear(host.renderer);
    SDL_RenderTexture(host.renderer, host.texture, NULL, NULL);
    debugDumpFrame();
    SDL_RenderPresent(host.renderer);
    host.needPresent = false;
    sdlHostGlRestore();
}

bool sdlHostNeedsPresent(void)
{
    if (host.dumpStale && SDL_GetTicks() >= host.dumpDue) {
        return true;
    }
    return host.needPresent;
}

bool sdlHostEventsPending(void)
{
    if (!host.inited || sdlHostOptions.headless) {
        return false;
    }
    if (host.pendingWheelX || host.pendingWheelY) {
        return true;
    }
    SDL_PumpEvents();
    /* the new window size is ready for sdlHostPollEvent() */
    if (host.resizePending &&
        SDL_GetTicks() - host.resizeTime >= RESIZE_SETTLE_MS) {
        return true;
    }
    return SDL_PeepEvents(NULL, 0, SDL_PEEKEVENT,
                          SDL_EVENT_FIRST, SDL_EVENT_LAST) > 0;
}

static int clampInt(float v, int max)
{
    int i = (int) v;

    if (i < 0) {
        return 0;
    }
    if (i >= max) {
        return max - 1;
    }
    return i;
}

/* Take the whole steps out of a wheel accumulator. */
static int wheelSteps(float *acc)
{
    int steps = (int) *acc;

    *acc -= (float) steps;
    return steps;
}

bool sdlHostPollEvent(SdlHostEvent *ev)
{
    SDL_Event e;

    if (!host.inited) {
        return false;
    }

    memset(ev, 0, sizeof(*ev));

    /* one wheel event from SDL can give steps on the two axes */
    if (host.pendingWheelX || host.pendingWheelY) {
        ev->type = XSDL_EV_WHEEL;
        ev->x = host.pendingWheelX;
        ev->y = host.pendingWheelY;
        host.pendingWheelX = host.pendingWheelY = 0;
        return true;
    }

    while (SDL_PollEvent(&e)) {
        /* the window for OpenGL is not shown: it has no events for X */
        if (glWindow && e.type >= SDL_EVENT_WINDOW_FIRST &&
            e.type <= SDL_EVENT_WINDOW_LAST &&
            e.window.windowID == SDL_GetWindowID(glWindow)) {
            continue;
        }
        host.lastActivity = SDL_GetTicks();

        switch (e.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            ev->type = XSDL_EV_QUIT;
            return true;

        case SDL_EVENT_WINDOW_RESIZED:
            /* The X screen follows the window. Wait until the size stays
               the same for a moment: a drag gives many sizes. */
            if (sdlHostOptions.resizeable &&
                SDL_GetTicks() - host.resizeOwn > RESIZE_OWN_MS) {
                host.resizePending = true;
                host.resizeW = e.window.data1;
                host.resizeH = e.window.data2;
                host.resizeTime = SDL_GetTicks();
            }
            host.needPresent = true;
            break;

        case SDL_EVENT_WINDOW_EXPOSED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
        case SDL_EVENT_WINDOW_RESTORED:
        case SDL_EVENT_WINDOW_SHOWN:
            host.needPresent = true;
            break;

        case SDL_EVENT_CLIPBOARD_UPDATE:
            /* not the changes that this program made itself */
            if (e.clipboard.owner) {
                break;
            }
            ev->type = XSDL_EV_CLIPBOARD;
            return true;

        case SDL_EVENT_WINDOW_FOCUS_GAINED:
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            ev->type = XSDL_EV_FOCUS;
            ev->down = e.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
            return true;

        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            /* the X server makes its own key repeat */
            if (e.key.repeat) {
                break;
            }
            if (e.key.scancode >= SDL_SCANCODE_COUNT ||
                !scancodeToEvdev[e.key.scancode]) {
                break;
            }
            ev->type = XSDL_EV_KEY;
            ev->code = scancodeToEvdev[e.key.scancode] + 8;
            ev->down = e.key.down;
            return true;

        case SDL_EVENT_MOUSE_MOTION:
            SDL_ConvertEventToRenderCoordinates(host.renderer, &e);
            host.mouseX = clampInt(e.motion.x, host.fb.width);
            host.mouseY = clampInt(e.motion.y, host.fb.height);
            ev->type = XSDL_EV_MOTION;
            ev->x = host.mouseX;
            ev->y = host.mouseY;
            return true;

        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            SDL_ConvertEventToRenderCoordinates(host.renderer, &e);
            switch (e.button.button) {
            case SDL_BUTTON_LEFT:
                ev->code = 1;
                break;
            case SDL_BUTTON_MIDDLE:
                ev->code = 2;
                break;
            case SDL_BUTTON_RIGHT:
                ev->code = 3;
                break;
            case SDL_BUTTON_X1:
                ev->code = 8;
                break;
            default:
                ev->code = 0;
                break;
            }
            if (!ev->code) {
                break;
            }
            host.mouseX = clampInt(e.button.x, host.fb.width);
            host.mouseY = clampInt(e.button.y, host.fb.height);
            ev->type = XSDL_EV_BUTTON;
            ev->down = e.button.down;
            ev->x = host.mouseX;
            ev->y = host.mouseY;
            return true;

        case SDL_EVENT_MOUSE_WHEEL: {
            float dx = e.wheel.x, dy = e.wheel.y;

            if (e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) {
                dx = -dx;
                dy = -dy;
            }
            /* trackpads send fractions of a step */
            host.wheelX += dx;
            host.wheelY += dy;
            ev->x = wheelSteps(&host.wheelX);
            ev->y = wheelSteps(&host.wheelY);
            if (!ev->x && !ev->y) {
                break;
            }
            ev->type = XSDL_EV_WHEEL;
            return true;
        }

        default:
            break;
        }
    }

    /* SDL can use its own OpenGL context when it handles an event */
    bellIdle();

    if (host.resizePending &&
        SDL_GetTicks() - host.resizeTime >= RESIZE_SETTLE_MS) {
        int zoom = sdlHostOptions.zoom > 0 ? sdlHostOptions.zoom : 1;
        int w = host.resizeW / zoom, h = host.resizeH / zoom;

        host.resizePending = false;
        w = SDL_clamp(w, RESIZE_MIN, RESIZE_MAX);
        h = SDL_clamp(h, RESIZE_MIN, RESIZE_MAX);
        if (w != host.fb.width || h != host.fb.height) {
            ev->type = XSDL_EV_RESIZE;
            ev->x = w;
            ev->y = h;
            sdlHostGlRestore();
            return true;
        }
    }

    sdlHostGlRestore();
    return false;
}

int sdlHostPollDelay(void)
{
    SDL_WindowFlags flags;

    /* no window: there are no SDL events to look for */
    if (sdlHostOptions.headless) {
        return -1;
    }
    if (!host.window) {
        return POLL_IDLE_MS;
    }

    /* the user is active: answer fast */
    if (SDL_GetTicks() - host.lastActivity < ACTIVE_TIME_MS) {
        return POLL_ACTIVE_MS;
    }

    flags = SDL_GetWindowFlags(host.window);
    if (flags & (SDL_WINDOW_INPUT_FOCUS | SDL_WINDOW_MOUSE_FOCUS)) {
        return POLL_FOCUS_MS;
    }

    return POLL_IDLE_MS;
}

uint32_t sdlHostTicks(void)
{
    return (uint32_t) SDL_GetTicks();
}

void *sdlHostCursorCreate(const uint32_t *argb, int width, int height,
                          int xhot, int yhot)
{
    SDL_Surface *surface;
    SDL_Cursor *cursor;

    if (!host.inited || sdlHostOptions.headless || width <= 0 || height <= 0) {
        return NULL;
    }

    /* SDL does not change the pixels, it only reads them */
    surface = SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_ARGB8888,
                                    (void *) (uintptr_t) argb, width * 4);
    if (!surface) {
        return NULL;
    }

    cursor = SDL_CreateColorCursor(surface, xhot, yhot);
    SDL_DestroySurface(surface);
    return cursor;
}

void sdlHostCursorDestroy(void *cursor)
{
    if (host.inited && !sdlHostOptions.headless && cursor) {
        SDL_DestroyCursor(cursor);
    }
}

void sdlHostCursorSet(void *cursor)
{
    if (!host.inited || sdlHostOptions.headless) {
        return;
    }

    if (cursor) {
        SDL_SetCursor(cursor);
        SDL_ShowCursor();
    }
    else {
        SDL_HideCursor();
    }
}

/* ---- the bell ---- */

#define BELL_RATE       22050   /* samples in one second */
#define BELL_IDLE_MS    3000    /* close the sound device after this time */

/* Close the sound device when the bell did not ring for some time. */
static void bellIdle(void)
{
    if (!bellStream || SDL_GetTicks() - bellTime < BELL_IDLE_MS ||
        SDL_GetAudioStreamQueued(bellStream) > 0) {
        return;
    }
    SDL_DestroyAudioStream(bellStream);
    bellStream = NULL;
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

void sdlHostBell(int volume, int frequency, int duration)
{
    const SDL_AudioSpec spec = { SDL_AUDIO_S16, 1, BELL_RATE };
    Sint16 *samples;
    int count, i, amplitude, period, fade;

    if (!host.inited || sdlHostOptions.headless || bellFailed || volume <= 0) {
        return;
    }

    if (!bellStream) {
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
            bellFailed = true;
            return;
        }
        bellStream = SDL_OpenAudioDeviceStream(
            SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
        if (!bellStream) {
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
            bellFailed = true;
            return;
        }
        SDL_ResumeAudioStreamDevice(bellStream);
    }
    bellTime = SDL_GetTicks();

    /* many bells do not make a long line of sound */
    if (SDL_GetAudioStreamQueued(bellStream) > BELL_RATE) {   /* 0.5 s */
        return;
    }

    volume = SDL_min(volume, 100);
    frequency = SDL_clamp(frequency, 40, 8000);
    duration = SDL_clamp(duration, 10, 1000);
    count = BELL_RATE * duration / 1000;
    period = SDL_max(BELL_RATE / frequency, 2);
    fade = SDL_min(BELL_RATE / 200, count / 2);     /* 5 ms: no click */
    amplitude = 12000 * volume / 100;

    samples = malloc((size_t) count * sizeof(*samples));
    if (!samples) {
        return;
    }
    for (i = 0; i < count; i++) {
        /* a triangle wave: no mathematics library is necessary */
        int phase = (i % period) * 4 * amplitude / period;
        int v = phase < 2 * amplitude ? phase - amplitude :
            3 * amplitude - phase;

        if (i < fade) {
            v = v * i / fade;
        }
        else if (count - 1 - i < fade) {
            v = v * (count - 1 - i) / fade;
        }
        samples[i] = (Sint16) v;
    }
    SDL_PutAudioStreamData(bellStream, samples,
                           count * (int) sizeof(*samples));
    free(samples);
}

/* ---- the clipboard of the host (sdlclip.c) ---- */

char *sdlHostClipboardGet(void)
{
    char *text, *copy = NULL;

    if (!host.inited || sdlHostOptions.headless || !SDL_HasClipboardText()) {
        return NULL;
    }
    text = SDL_GetClipboardText();
    if (text && *text) {
        size_t n = strlen(text) + 1;

        copy = malloc(n);
        if (copy) {
            memcpy(copy, text, n);
        }
    }
    SDL_free(text);
    return copy;
}

bool sdlHostClipboardNoEvents(void)
{
    /* SDL looks at the clipboard of these systems only when the window
       gets the focus. On X11 and Wayland the system tells SDL. */
#if defined(SDL_PLATFORM_MACOS) || defined(SDL_PLATFORM_WINDOWS)
    return true;
#else
    return false;
#endif
}

bool sdlHostClipboardSet(const char *utf8)
{
    if (!host.inited || sdlHostOptions.headless) {
        return false;
    }
    return SDL_SetClipboardText(utf8);
}

/* ---- OpenGL contexts, for the GLX extension (sdlglx.c) ---- */


bool sdlHostGlInit(void)
{
    if (!host.inited || sdlHostOptions.headless) {
        return false;
    }
    if (glWindow) {
        return true;
    }

    /* The GLX protocol is OpenGL 1.x and 2.x with the old functions.
       No profile: SDL then makes the context in the old way, which all
       OpenGL libraries have. */
    SDL_GL_ResetAttributes();
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    glWindow = SDL_CreateWindow("Xsdl GLX", 16, 16,
                                SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!glWindow) {
        sdlHostLog("Xsdl: no OpenGL window, so no GLX: %s\n", SDL_GetError());
        return false;
    }
    return true;
}

void *sdlHostGlContextCreate(void *share)
{
    SDL_GLContext ctx;

    if (!glWindow) {
        return NULL;
    }
    /* SDL shares with the current context, and makes the new one current */
    if (!SDL_GL_MakeCurrent(glWindow, (SDL_GLContext) share)) {
        sdlHostGlRestore();
        return NULL;
    }
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, share ? 1 : 0);
    ctx = SDL_GL_CreateContext(glWindow);
    if (!ctx) {
        sdlHostLog("Xsdl: SDL_GL_CreateContext: %s\n", SDL_GetError());
    }
    SDL_GL_MakeCurrent(glWindow, glWanted);
    return ctx;
}

void sdlHostGlContextDestroy(void *ctx)
{
    if (!ctx) {
        return;
    }
    if (glWanted == (SDL_GLContext) ctx) {
        glWanted = NULL;
    }
    if (SDL_GL_GetCurrentContext() == (SDL_GLContext) ctx) {
        SDL_GL_MakeCurrent(glWindow, NULL);
    }
    SDL_GL_DestroyContext((SDL_GLContext) ctx);
}

bool sdlHostGlMakeCurrent(void *ctx)
{
    if (!glWindow) {
        return false;
    }
    if (!SDL_GL_MakeCurrent(glWindow, (SDL_GLContext) ctx)) {
        sdlHostLog("Xsdl: SDL_GL_MakeCurrent: %s\n", SDL_GetError());
        glWanted = NULL;
        return false;
    }
    glWanted = (SDL_GLContext) ctx;
    return true;
}

void *sdlHostGlProc(const char *name)
{
    return (void *) SDL_GL_GetProcAddress(name);
}

void sdlHostGlFini(void)
{
    glWanted = NULL;
    if (glWindow) {
        SDL_GL_MakeCurrent(glWindow, NULL);
        SDL_DestroyWindow(glWindow);
        glWindow = NULL;
    }
}
