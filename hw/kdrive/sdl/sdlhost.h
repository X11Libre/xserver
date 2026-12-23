/* SPDX-License-Identifier: MIT OR X11
 *
 * Copyright © 2026 Antoni Sawicki
 *
 * Xsdl - the SDL side of the server.
 *
 * Only sdlhost.c includes the SDL headers and only the other files include
 * the X server headers. The two sides talk through the plain C interface in
 * this file, so the type names of SDL, of the host OS and of the X server
 * never meet in one compilation unit.
 */
#ifndef XSDL_SDLHOST_H
#define XSDL_SDLHOST_H

#include <stdbool.h>
#include <stdint.h>

/** Options from the command line. Set them before sdlHostInit(). */
typedef struct {
    bool headless;          /**< no window: for tests */
    bool fullscreen;        /**< start in a fullscreen window */
    bool swCursor;          /**< the X server draws the cursor itself */
    bool resizeable;        /**< the X screen gets the size of the window */
    int zoom;               /**< initial window size = screen size * zoom */
    int fps;                /**< maximum number of presents per second */
    const char *title;      /**< window title, NULL for the default */
    const char *display;    /**< X display number, for the default title */
    const char *target;     /**< the computer that the display asks, for
                                 the default title, or NULL */
} SdlHostOptions;

extern SdlHostOptions sdlHostOptions;

/** The framebuffer that the host gives to the X server. */
typedef struct {
    uint8_t *pixels;
    int width, height;
    int depth;
    int bitsPerPixel;
    int byteStride;
    uint32_t redMask, greenMask, blueMask;
} SdlHostFb;

enum SdlHostEventType {
    XSDL_EV_QUIT = 1,   /**< the user closed the window */
    XSDL_EV_KEY,        /**< code = X keycode, down */
    XSDL_EV_MOTION,     /**< x, y in screen pixels */
    XSDL_EV_BUTTON,     /**< code = X button number, down, x, y */
    XSDL_EV_WHEEL,      /**< x, y = number of steps (y > 0 is up) */
    XSDL_EV_FOCUS,      /**< down = the window got the keyboard focus */
    XSDL_EV_CLIPBOARD,  /**< the clipboard of the host has new contents */
    XSDL_EV_RESIZE,     /**< the user gave the window a new size: x, y =
                             the screen size that fits, in pixels */
};

typedef struct {
    int type;
    int code;
    bool down;
    int x, y;
} SdlHostEvent;

/**
 * Write a printf style message to the X server log.
 * The X server side supplies this function.
 */
void sdlHostLog(const char *fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

/** Start SDL. @return false on failure (the reason is logged) */
bool sdlHostInit(void);

/** Close the window and stop SDL. Safe to call more than once. */
void sdlHostFini(void);

/**
 * Create the window and the framebuffer for one X screen.
 *
 * @param width  screen width in pixels
 * @param height screen height in pixels
 * @param depth  1, 8, 15, 16 or 24
 * @param fb     filled in on success; the host owns fb->pixels
 */
bool sdlHostScreenInit(int width, int height, int depth, SdlHostFb *fb);

/**
 * Give the screen a new size. The depth stays. On failure the old
 * framebuffer stays.
 *
 * @param setWindow  also give the window the size of the screen
 * @param fb         filled in on success
 */
bool sdlHostScreenResize(int width, int height, bool setWindow,
                         SdlHostFb *fb);

/** Free the framebuffer. The window stays until sdlHostFini(). */
void sdlHostScreenFini(void);

/** Set one palette entry (depth <= 8). Each component is 0..255. */
void sdlHostSetColor(unsigned index, unsigned red, unsigned green,
                     unsigned blue);

/** Read one palette entry back. */
void sdlHostGetColor(unsigned index, unsigned *red, unsigned *green,
                     unsigned *blue);

/** Copy a framebuffer rectangle to the window texture. */
void sdlHostUpdate(int x1, int y1, int x2, int y2);

/** Show the window texture. */
void sdlHostPresent(void);

/** @return true if the window must be drawn again (expose, resize) */
bool sdlHostNeedsPresent(void);

/** @return true if SDL has events for sdlHostPollEvent() */
bool sdlHostEventsPending(void);

/** Get the next input event. @return false if there is none */
bool sdlHostPollEvent(SdlHostEvent *ev);

/**
 * @return the number of milliseconds the server can sleep before it must
 *         look for SDL events again
 */
int sdlHostPollDelay(void);

/** Milliseconds since sdlHostInit(). */
uint32_t sdlHostTicks(void);

/**
 * Make a host cursor from 32 bit ARGB pixels (not premultiplied).
 * @return an opaque handle, NULL on failure
 */
void *sdlHostCursorCreate(const uint32_t *argb, int width, int height,
                          int xhot, int yhot);

void sdlHostCursorDestroy(void *cursor);

/** Show the given cursor in the window. NULL hides the cursor. */
void sdlHostCursorSet(void *cursor);

/** The full path of this program. */
const char *sdlExePath(const char *argv0);
/** Start this program again with new arguments (argv ends with NULL).
 *  Returns only if that fails. */
void sdlReExec(char **argv);

/** The place of the window when it was closed. false: there was none. */
bool sdlHostLastWindowPos(int *x, int *y);

/** The directory of the program file, with no separator at the end. */
bool sdlExeDir(char *dir, size_t size);

/** Windows: connect the messages to the console that started Xsdl. */
void sdlConsoleInit(void);

/**
 * Make the sound of the X bell.
 *
 * @param volume     0 (no sound) to 100
 * @param frequency  in Hz
 * @param duration   in ms
 */
void sdlHostBell(int volume, int frequency, int duration);

/**
 * The text of the host clipboard in UTF-8, or NULL when it has no text.
 * The caller frees the result with free().
 */
char *sdlHostClipboardGet(void);
bool sdlHostClipboardSet(const char *utf8);
/** True when SDL on this host does not report each clipboard change. */
bool sdlHostClipboardNoEvents(void);

/*
 * OpenGL contexts of the host, for the GLX extension. A context is a
 * pointer with no type here. All contexts use one window that is not
 * shown; the drawing goes to framebuffer objects.
 */
bool sdlHostGlInit(void);
void sdlHostGlFini(void);
/** @param share  a context to share objects with, or NULL */
void *sdlHostGlContextCreate(void *share);
void sdlHostGlContextDestroy(void *ctx);
/** @param ctx  NULL: no context is current after the call */
bool sdlHostGlMakeCurrent(void *ctx);
/** The address of an OpenGL function; a context must be current. */
void *sdlHostGlProc(const char *name);

#endif /* XSDL_SDLHOST_H */
