/*
 * Xplugin rootless implementation frame functions
 *
 * Copyright (c) 2002-2012 Apple Computer, Inc. All rights reserved.
 * Copyright (c) 2003 Torrey T. Lyons. All Rights Reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE ABOVE LISTED COPYRIGHT HOLDER(S) BE LIABLE FOR ANY CLAIM, DAMAGES OR
 * OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 * ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 *
 * Except as contained in this notice, the name(s) of the above copyright
 * holders shall not be used in advertising or otherwise to promote the sale,
 * use or other dealings in this Software without prior written authorization.
 */

#include <dix-config.h>

#include <stdbool.h>
#include <assert.h>

#include "dix/dix_priv.h"
#include "dix/property_priv.h"
#include "dix/screenint_priv.h"

#include "xpr.h"
#include "rootlessCommon.h"
#include <Xplugin.h>
#include "x-hash.h"
#include "applewmExt.h"

#include "propertyst.h"
#include "dix.h"
#include <X11/Xatom.h>
#include "windowstr.h"
#include "quartz.h"
#include "osxcompat.h"

#ifdef HAS_LIBDISPATCH
#include <dispatch/dispatch.h>
#else
#include <pthread.h>
#endif

#define DEFINE_ATOM_HELPER(func, atom_name)                      \
    static Atom (func)(void) {                                   \
        return dixAddAtom((atom_name));                          \
    }

DEFINE_ATOM_HELPER(xa_native_window_id, "_NATIVE_WINDOW_ID")

typedef struct _WindowHashInsertCtx {
    xp_window_id wid;
    RootlessWindowPtr frame;
} WindowHashInsertCtx;

/* Maps xp_window_id -> RootlessWindowRec */
static x_hash_table * window_hash;

/* Guards window_hash, because xprIsX11Window() runs on other threads. Only the server thread frees and changes frame
 * records, so other threads must not dereference a record that they find in the hash.
 */
#ifdef HAS_LIBDISPATCH
static dispatch_queue_t window_hash_serial_q;
#else
static pthread_rwlock_t window_hash_rwlock;
#endif

/* Prototypes for static functions */
static Bool
xprCreateFrame(RootlessWindowPtr pFrame, ScreenPtr pScreen, int newX,
               int newY,
               RegionPtr pShape);
static void
xprDestroyFrame(RootlessFrameID wid);
static void
xprMoveFrame(RootlessFrameID wid, ScreenPtr pScreen, int newX, int newY);
static void
xprResizeFrame(RootlessFrameID wid, ScreenPtr pScreen, int newX, int newY,
               unsigned int newW, unsigned int newH,
               unsigned int gravity);
static void
xprRestackFrame(RootlessFrameID wid, RootlessFrameID nextWid);
static void
xprReshapeFrame(RootlessFrameID wid, RegionPtr pShape);
static void
xprUnmapFrame(RootlessFrameID wid);
static void
xprStartDrawing(RootlessFrameID wid, char **pixelData, int *bytesPerRow);
static void
xprStopDrawing(RootlessFrameID wid, Bool flush);
static void
xprUpdateRegion(RootlessFrameID wid, RegionPtr pDamage);
static void
xprDamageRects(RootlessFrameID wid, int nrects, const BoxRec *rects,
               int shift_x,
               int shift_y);
static void
xprSwitchWindow(RootlessWindowPtr pFrame, WindowPtr oldWin);
static Bool
xprDoReorderWindow(RootlessWindowPtr pFrame);
static void
xprHideWindow(RootlessFrameID wid);
static void
xprUpdateColormap(RootlessFrameID wid, ScreenPtr pScreen);
static void
xprCopyWindow(RootlessFrameID wid, int dstNrects, const BoxRec *dstRects,
              int dx,
              int dy);

static inline void
xprConfigureWindow(xp_window_id id, unsigned int mask,
                   const xp_window_changes *values)
{
    xp_error err = xp_configure_window(id, mask, values);

    /* The implementation rejects every reconfigure of a frame that is locked for drawing. */
    if (err != Success)
        ErrorF("Could not configure window %d, mask 0x%x (%d).\n", (int)id, mask, (int)err);
}

static void
xprSetNativeProperty(RootlessWindowPtr pFrame)
{
    xp_error err;
    unsigned int native_id;
    long data;

    err = xp_get_native_window(x_cvt_vptr_to_uint(pFrame->wid), &native_id);
    if (err == Success) {
        /* FIXME: move this to AppleWM extension */

        data = native_id;
        dixChangeWindowProperty(serverClient, pFrame->win,
                                xa_native_window_id(),
                                XA_INTEGER, 32, PropModeReplace, 1, &data,
                                TRUE);
    }
}

static xp_error
xprColormapCallback(void *data, int first_color, int n_colors,
                    uint32_t *colors)
{
    return (RootlessResolveColormap(data, first_color, n_colors,
                                    colors) ? XP_Success : XP_BadMatch);
}

#ifdef HAS_LIBDISPATCH
static void
windowHashInsert(void *arg)
{
    WindowHashInsertCtx *ctx = arg;
    x_hash_table_insert(window_hash, x_cvt_uint_to_vptr(ctx->wid), ctx->frame);
    free(ctx);
}
#endif

/*
 * Create and display a new frame.
 */
static Bool
xprCreateFrame(RootlessWindowPtr pFrame, ScreenPtr pScreen,
               int newX, int newY, RegionPtr pShape)
{
    WindowPtr pWin = pFrame->win;
    xp_window_changes wc;
    unsigned int mask = 0;
    xp_error err;

    wc.x = newX;
    wc.y = newY;
    wc.width = pFrame->width;
    wc.height = pFrame->height;
    wc.bit_gravity = XP_GRAVITY_NONE;
    mask |= XP_BOUNDS;

    if (pWin->drawable.depth == 8) {
        wc.depth = XP_DEPTH_INDEX8;
        wc.colormap = xprColormapCallback;
        wc.colormap_data = pScreen;
        mask |= XP_COLORMAP;
    }
    else if (pWin->drawable.depth == 15)
        wc.depth = XP_DEPTH_RGB555;
    else if (pWin->drawable.depth == 24)
        wc.depth = XP_DEPTH_ARGB8888;
    else
        wc.depth = XP_DEPTH_NIL;
    mask |= XP_DEPTH;

    if (pShape != NULL) {
        wc.shape_nrects = RegionNumRects(pShape);
        wc.shape_rects = RegionRects(pShape);
        wc.shape_tx = wc.shape_ty = 0;
        mask |= XP_SHAPE;
    }

    pFrame->level =
        !IsRoot(pWin) ? AppleWMWindowLevelNormal : AppleWMNumWindowLevels;

    if (XQuartzIsRootless)
        wc.window_level = normal_window_levels[pFrame->level];
    else if (XQuartzShieldingWindowLevel)
        wc.window_level = XQuartzShieldingWindowLevel + 1;
    else
        wc.window_level = rooted_window_levels[pFrame->level];
    mask |= XP_WINDOW_LEVEL;

    /* xp_create_window() writes a 32-bit xp_window_id.  Writing it straight
     * into the 64-bit (void *) pFrame->wid via a truncating cast pointer
     * leaves the other half of the word uninitialized, and on a big-endian
     * LP64 target (ppc64) even lands the id in the wrong half.  The value is
     * later stored into / looked up from window_hash, which compares keys by
     * exact pointer identity, so a dirty high word makes lookups miss and
     * trips the assert() in x_cvt_vptr_to_uint().  Go through a real
     * xp_window_id and zero-extend it so pFrame->wid is well-defined on every
     * ABI and endianness. */
    xp_window_id wid = 0;
    err = xp_create_window(mask, &wc, &wid);

    if (err != Success) {
        return FALSE;
    }

    pFrame->wid = x_cvt_uint_to_vptr(wid);

#ifdef HAS_LIBDISPATCH
    WindowHashInsertCtx *ctx = malloc(sizeof(WindowHashInsertCtx));
    if (!ctx) return FALSE;

    ctx->wid = wid;
    ctx->frame = pFrame;

    dispatch_sync_f(window_hash_serial_q, ctx, windowHashInsert);
#else
    pthread_rwlock_wrlock(&window_hash_rwlock);
    x_hash_table_insert(window_hash, x_cvt_uint_to_vptr(wid), pFrame);
    pthread_rwlock_unlock(&window_hash_rwlock);
#endif

    xprSetNativeProperty(pFrame);

    return TRUE;
}

/* For heap allocation */
typedef struct _WindowHashRemoveCtx {
    RootlessFrameID wid;
} WindowHashRemoveCtx;

typedef struct _WindowLookupCtx {
    RootlessFrameID wid;
    RootlessWindowRec **winrec;
} WindowLookupCtx;

/* the members are gonna be the same, so no reason to duplicate code */
typedef WindowLookupCtx WindowGetCtx;

#ifdef HAS_LIBDISPATCH
static void windowHashRemove(void *arg) {
    WindowHashRemoveCtx *ctx = arg;
    x_hash_table_remove(window_hash, ctx->wid);
    free(ctx);
}

static void windowLookup(void *arg) {
    WindowLookupCtx *ctx = (WindowLookupCtx *)arg;
    *(ctx->winrec) = x_hash_table_lookup(window_hash, ctx->wid, NULL);
}
#endif

/*
 * Destroy a frame.
 */
static void
xprDestroyFrame(RootlessFrameID wid)
{
#ifdef HAS_LIBDISPATCH
    WindowHashRemoveCtx *ctx = malloc(sizeof(WindowHashRemoveCtx));
    if (!ctx) FatalError("Could not allocate memory for the hash removal context.");

    ctx->wid = wid;

    dispatch_sync_f(window_hash_serial_q, ctx, windowHashRemove);
#else
    pthread_rwlock_wrlock(&window_hash_rwlock);
    x_hash_table_remove(window_hash, wid);
    pthread_rwlock_unlock(&window_hash_rwlock);
#endif

    xp_error err = xp_destroy_window(x_cvt_vptr_to_uint(wid));
    /* Leak the window rather than end every client session. */
    if (err != Success)
        ErrorF("Could not destroy window %d (%d).\n", (int)x_cvt_vptr_to_uint(wid), (int)err);
}

/*
 * Move a frame on screen.
 */
static void
xprMoveFrame(RootlessFrameID wid, ScreenPtr pScreen, int newX, int newY)
{
    xp_window_changes wc;

    wc.x = newX;
    wc.y = newY;
    //    ErrorF("xprMoveFrame(%d, %p, %d, %d)\n", wid, pScreen, newX, newY);
    xprConfigureWindow(x_cvt_vptr_to_uint(wid), XP_ORIGIN, &wc);
}

/*
 * Resize and move a frame.
 */
static void
xprResizeFrame(RootlessFrameID wid, ScreenPtr pScreen,
               int newX, int newY, unsigned int newW, unsigned int newH,
               unsigned int gravity)
{
    xp_window_changes wc;

    wc.x = newX;
    wc.y = newY;
    wc.width = newW;
    wc.height = newH;
    wc.bit_gravity = gravity;

    /* It's unlikely that being async will save us anything here.
       But it can't hurt. */

    xprConfigureWindow(x_cvt_vptr_to_uint(wid), XP_BOUNDS, &wc);
}

/*
 * Change frame stacking.
 */
static void
xprRestackFrame(RootlessFrameID wid, RootlessFrameID nextWid)
{
    xp_window_changes wc;
    unsigned int mask = XP_STACKING;
    RootlessWindowRec * winRec;

    /* Stack frame below nextWid it if it exists, or raise
       frame above everything otherwise. */

    if (nextWid == NULL) {
        wc.stack_mode = XP_MAPPED_ABOVE;
        wc.sibling = 0;
    }
    else {
        wc.stack_mode = XP_MAPPED_BELOW;
        wc.sibling = x_cvt_vptr_to_uint(nextWid);
    }

#ifdef HAS_LIBDISPATCH
    WindowLookupCtx ctx = {
        .wid = wid,
        .winrec = &winRec
    };

    dispatch_sync_f(window_hash_serial_q, &ctx, windowLookup);
#else
    pthread_rwlock_rdlock(&window_hash_rwlock);
    winRec = x_hash_table_lookup(window_hash, wid, NULL);
    pthread_rwlock_unlock(&window_hash_rwlock);
#endif

    if (winRec) {
        if (XQuartzIsRootless)
            wc.window_level = normal_window_levels[winRec->level];
        else if (XQuartzShieldingWindowLevel)
            wc.window_level = XQuartzShieldingWindowLevel + 1;
        else
            wc.window_level = rooted_window_levels[winRec->level];
        mask |= XP_WINDOW_LEVEL;
    }

    xprConfigureWindow(x_cvt_vptr_to_uint(wid), mask, &wc);
}

/*
 * Change the frame's shape.
 */
static void
xprReshapeFrame(RootlessFrameID wid, RegionPtr pShape)
{
    xp_window_changes wc;

    if (pShape != NULL) {
        wc.shape_nrects = RegionNumRects(pShape);
        wc.shape_rects = RegionRects(pShape);
    }
    else {
        wc.shape_nrects = -1;
        wc.shape_rects = NULL;
    }

    wc.shape_tx = wc.shape_ty = 0;

    xprConfigureWindow(x_cvt_vptr_to_uint(wid), XP_SHAPE, &wc);
}

/*
 * Unmap a frame.
 */
static void
xprUnmapFrame(RootlessFrameID wid)
{
    xp_window_changes wc;

    wc.stack_mode = XP_UNMAPPED;
    wc.sibling = 0;

    xprConfigureWindow(x_cvt_vptr_to_uint(wid), XP_STACKING, &wc);
}

/*
 * Start drawing to a frame.
 *  Prepare for direct access to its backing buffer.
 */
static void
xprStartDrawing(RootlessFrameID wid, char **pixelData, int *bytesPerRow)
{
    void *data[2];
    unsigned int rowbytes[2];
    xp_error err;

#ifdef DEBUG_XP_LOCK_WINDOW
    ErrorF("=== LOCK %d ===\n", (int)x_cvt_vptr_to_uint(wid));
    xorg_backtrace();
#endif

    err = xp_lock_window(x_cvt_vptr_to_uint(
                             wid), NULL, NULL, data, rowbytes, NULL);
    /* Keep this fatal: on failure the implementation leaves data[] unset, and RootlessStartDrawing() cannot report an
     * error, so fb would draw through an uninitialized pointer.
     */
    if (err != Success)
        FatalError("Could not lock window %d for drawing (%d).",
                   (int)x_cvt_vptr_to_uint(
                       wid), (int)err);

#ifdef DEBUG_XP_LOCK_WINDOW
    ErrorF("  bits: %p\n", *data);
#endif

    *pixelData = data[0];
    *bytesPerRow = rowbytes[0];
}

/*
 * Stop drawing to a frame.
 */
static void
xprStopDrawing(RootlessFrameID wid, Bool flush)
{
    xp_error err;

#ifdef DEBUG_XP_LOCK_WINDOW
    ErrorF("=== UNLOCK %d ===\n", (int)x_cvt_vptr_to_uint(wid));
    xorg_backtrace();
#endif

    err = xp_unlock_window(x_cvt_vptr_to_uint(wid), flush);
    /* This should be a FatalError, but we started tripping over it.  Make it a
     * FatalError after http://xquartz.macosforge.org/trac/ticket/482 is fixed.
     */
    if (err != Success)
        ErrorF("Could not unlock window %d after drawing (%d).\n",
               (int)x_cvt_vptr_to_uint(
                   wid), (int)err);
}

/*
 * Flush drawing updates to the screen.
 */
static void
xprUpdateRegion(RootlessFrameID wid, RegionPtr pDamage)
{
    xp_flush_window(x_cvt_vptr_to_uint(wid));
}

/*
 * Mark damaged rectangles as requiring redisplay to screen.
 */
static void
xprDamageRects(RootlessFrameID wid, int nrects, const BoxRec *rects,
               int shift_x, int shift_y)
{
    xp_mark_window(x_cvt_vptr_to_uint(wid), nrects, rects, shift_x, shift_y);
}

/*
 * Called after the window associated with a frame has been switched
 * to a new top-level parent.
 */
static void
xprSwitchWindow(RootlessWindowPtr pFrame, WindowPtr oldWin)
{
    DeleteProperty(serverClient, oldWin, xa_native_window_id());

    xprSetNativeProperty(pFrame);
}

/*
 * Called to check if the frame should be reordered when it is restacked.
 */
static Bool
xprDoReorderWindow(RootlessWindowPtr pFrame)
{
    WindowPtr pWin = pFrame->win;

    return AppleWMDoReorderWindow(pWin);
}

/*
 * Copy area in frame to another part of frame.
 *  Used to accelerate scrolling.
 */
static void
xprCopyWindow(RootlessFrameID wid, int dstNrects, const BoxRec *dstRects,
              int dx, int dy)
{
    xp_copy_window(x_cvt_vptr_to_uint(wid), x_cvt_vptr_to_uint(wid),
                   dstNrects, dstRects, dx, dy);
}

static RootlessFrameProcsRec xprRootlessProcs = {
    xprCreateFrame,
    xprDestroyFrame,
    xprMoveFrame,
    xprResizeFrame,
    xprRestackFrame,
    xprReshapeFrame,
    xprUnmapFrame,
    xprStartDrawing,
    xprStopDrawing,
    xprUpdateRegion,
    xprDamageRects,
    xprSwitchWindow,
    xprDoReorderWindow,
    xprHideWindow,
    xprUpdateColormap,
    xp_copy_bytes,
    xprCopyWindow
};

/*
 * Initialize XPR implementation
 */
Bool
xprInit(ScreenPtr pScreen)
{
    RootlessInit(pScreen, &xprRootlessProcs);

    rootless_CopyBytes_threshold = xp_copy_bytes_threshold;
    rootless_CopyWindow_threshold = xp_scroll_area_threshold;

    /* Create these once. This runs for each screen and each server generation, and other threads read them. */
    if (window_hash == NULL) {
        window_hash = x_hash_table_new(NULL, NULL, NULL, NULL);
        if (window_hash == NULL)
            FatalError("Could not allocate window hash.");

#ifdef HAS_LIBDISPATCH
        window_hash_serial_q = dispatch_queue_create(BUNDLE_ID_PREFIX ".X11.xpr_window_hash", NULL);
        if (window_hash_serial_q == NULL)
            FatalError("Could not create window hash queue.");
#else
        assert(0 == pthread_rwlock_init(&window_hash_rwlock, NULL));
#endif
    }

    return TRUE;
}

#ifdef HAS_LIBDISPATCH
static void windowGet(void *arg) {
    WindowGetCtx *ctx = arg;
    *(ctx->winrec) = x_hash_table_lookup(window_hash, ctx->wid, NULL);
}
#endif

/*
 * Given the id of a physical window, try to find the top-level (or root)
 * X window that it represents. Call this only on the server thread.
 */
WindowPtr
xprGetXWindow(xp_window_id wid)
{
    RootlessWindowRec *winRec;
#ifdef HAS_LIBDISPATCH
    WindowGetCtx ctx = {
        .wid = x_cvt_uint_to_vptr(wid),
        .winrec = &winRec
    };

    dispatch_sync_f(window_hash_serial_q, &ctx, windowGet);
#else
    pthread_rwlock_rdlock(&window_hash_rwlock);
    winRec = x_hash_table_lookup(window_hash, x_cvt_uint_to_vptr(wid), NULL);
    pthread_rwlock_unlock(&window_hash_rwlock);
#endif

    return winRec != NULL ? winRec->win : NULL;
}

/*
 * The windowNumber is an AppKit window number. Returns TRUE if xpr is
 * displaying a window with that number.
 */
Bool
xprIsX11Window(int windowNumber)
{
    __block bool ret = FALSE;
    xp_window_id wid;

    if (!xp_lookup_native_window(windowNumber, &wid))
        return FALSE;

    dispatch_sync(window_hash_serial_q, ^ {
                      ret = x_hash_table_lookup(window_hash, x_cvt_uint_to_vptr(wid), NULL) != NULL;
                  });

    return ret;
}

/*
 * xprHideWindows
 *  Hide or unhide all top level windows. This is called for application hide/
 *  unhide events if the window manager is not Apple-WM aware. Xplugin windows
 *  do not hide or unhide themselves.
 */
void
xprHideWindows(Bool hide)
{
    WindowPtr pWin;

    DIX_FOR_EACH_SCREEN({
        RootlessFrameID prevWid = NULL;
        WindowPtr pRoot = walkScreen->root;

        for (pWin = pRoot->firstChild; pWin; pWin = pWin->nextSib) {
            RootlessWindowRec *winRec = WINREC(pWin);

            if (winRec != NULL) {
                if (hide) {
                    xprUnmapFrame(winRec->wid);
                }
                else {
                    BoxRec box;

                    // xprDamageRects below needs the real frame size.
                    RootlessFlushPendingResize(winRec);
                    xprRestackFrame(winRec->wid, prevWid);
                    prevWid = winRec->wid;

                    box.x1 = 0;
                    box.y1 = 0;
                    box.x2 = winRec->width;
                    box.y2 = winRec->height;

                    xprDamageRects(winRec->wid, 1, &box, 0, 0);
                    RootlessQueueRedisplay(walkScreen);
                }
            }
        }
    });
}

// XXX: identical to x_cvt_vptr_to_uint ?
#define MAKE_WINDOW_ID(x) ((xp_window_id)((size_t)(x)))

Bool no_configure_window;

/* As xprConfigureWindow(), but honors no_configure_window, so that a response to a native window change does not echo
 * back to the implementation.
 */
static inline void
configure_window(xp_window_id id, unsigned int mask,
                 const xp_window_changes *values)
{
    if (!no_configure_window)
        xprConfigureWindow(id, mask, values);
}

static
void
xprUpdateColormap(RootlessFrameID wid, ScreenPtr pScreen)
{
    /* This is how we tell xp that the colormap may have changed. */
    xp_window_changes wc;
    wc.colormap = xprColormapCallback;
    wc.colormap_data = pScreen;

    configure_window(MAKE_WINDOW_ID(wid), XP_COLORMAP, &wc);
}

static
void
xprHideWindow(RootlessFrameID wid)
{
    xp_window_changes wc;
    wc.stack_mode = XP_UNMAPPED;
    wc.sibling = 0;
    configure_window(MAKE_WINDOW_ID(wid), XP_STACKING, &wc);
}
