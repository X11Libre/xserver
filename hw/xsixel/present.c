/*
 * SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright (C) 2026 by the Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 */
#include <dix-config.h>
#include "xsixel.h"
#include "pacing.h"
#include "rgb24.h"
#include "sixel-plus.h"
#include "scroll-copy.h"
#include "cursorstr.h"
#include "pixmapstr.h"
#include "servermd.h"
#include "shadow.h"
#include "os.h"
#include "os/ddx_priv.h"
#include <errno.h>
#include <fcntl.h>
#include <sixel.h>
#include <unistd.h>

static unsigned char *rgb;
static sixel_output_t *output;
static sixel_dither_t *palette;
/** Fixed and high-color encoders are reusable. Adaptive palettes belong to one frame. */
static enum { COLOR_FIXED, COLOR_ADAPTIVE, COLOR_HIGH } colorMode = COLOR_FIXED;

static Bool damageUpdates = TRUE;
Bool xsixelRGB;
Bool xsixelScroll;
static enum { SIXEL_AUTO, SIXEL_ONLY, SIXEL_PLUS_REQUIRED } protocolMode;
static unsigned requestedFeatures, disabledFeatures;
static unsigned char *reference;
static unsigned referenceId, acknowledgedReference;
static Bool localCursor;
static Bool frameAcks;
static Bool autoResize, sizePending;
static int columns, lines;
static int width, height, cellWidth, cellHeight, textWidth, textHeight;
static Bool firstFrame;
static BoxRec pending;
static int tty = -1;
static char *packet;
static size_t packetSize, sent;
static FILE *stream;
static OsTimerPtr frameTimer;
static struct xsixel_pacing pacing;
enum { MAX_CURSOR_SIZE = 128 };
static struct {
    int width, height, hotX, hotY;
    CARD32 pixels[MAX_CURSOR_SIZE * MAX_CURSOR_SIZE];
    Bool pending;
} pointerShape;

static void drainOutput(int fd, int ready, void *data);

static void
watchOutput(ScreenPtr screen)
{
    if (!SetNotifyFd(tty, drainOutput, X_NOTIFY_WRITE, screen))
        FatalError("Could not monitor terminal output\n");
}

/** Select how the RGB framebuffer is represented in SIXEL. */
int
ddxProcessArgument(int argc, char *argv[], int i)
{
    if (!strcmp(argv[i], "-sixel") || !strcmp(argv[i], "-no-sixel-plus")) {
        protocolMode = SIXEL_ONLY;
        return 1;
    }
    if (!strcmp(argv[i], "-sixel-plus")) {
        protocolMode = SIXEL_PLUS_REQUIRED;
        return 1;
    }
    if (!strcmp(argv[i], "-sixel-auto")) {
        protocolMode = SIXEL_AUTO;
        return 1;
    }
    static const struct { const char *name; unsigned bit; } features[] = {
        { "rgb24", SIXEL_PLUS_RGB },
        { "scroll-copy", SIXEL_PLUS_SCROLL },
        { "frame-acks", SIXEL_PLUS_ACKS },
        { "localcursor", SIXEL_PLUS_CURSOR },
        { "autoresize", SIXEL_PLUS_RESIZE },
    };
    if (argv[i][0] != '-')
        return 0;
    const char *option = argv[i] + 1;
    Bool disable = !strncmp(option, "no-", 3);
    if (disable)
        option += 3;
    for (size_t j = 0; j < sizeof(features) / sizeof(*features); ++j) {
        if (strcmp(option, features[j].name))
            continue;
        unsigned bit = features[j].bit;
        if (disable) {
            requestedFeatures &= ~bit;
            disabledFeatures |= bit;
        } else {
            requestedFeatures |= bit;
            disabledFeatures &= ~bit;
        }
        return 1;
    }
    if (!strcmp(argv[i], "-damage")) {
        damageUpdates = TRUE;
        return 1;
    }
    if (!strcmp(argv[i], "-nodamage")) {
        damageUpdates = FALSE;
        return 1;
    }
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
    ErrorF("%s", XSIXEL_LICENSE_NOTICE);
    ErrorF("-sixel-auto | -sixel | -sixel-plus   auto-negotiate (default), plain SIXEL, or require SIXEL+\n");
    ErrorF("-no-sixel-plus   alias for -sixel\n");
    ErrorF("-damage | -nodamage   automatic cell-aligned patches (default) or full frames\n");
    ErrorF("-colors fixed|adaptive|high   fixed xterm palette (default), per-frame palette or 15-bit SIXEL\n");
    ErrorF("-rgb24 | -no-rgb24   lossless RGB rectangles and client DPI\n");
    ErrorF("-scroll-copy | -no-scroll-copy   reuse pixels from acknowledged RGB frames\n");
    ErrorF("-frame-acks | -no-frame-acks   adapt pacing using decoded-frame acknowledgements\n");
    ErrorF("-localcursor | -no-localcursor   send cursor shapes for local display\n");
    ErrorF("-autoresize | -no-autoresize   follow PTY size changes\n");
}

Bool
xsixelWantsSixelPlus(void)
{
    return protocolMode != SIXEL_ONLY;
}

Bool
xsixelWantsLegacyRGB(void)
{
    return protocolMode == SIXEL_AUTO && (requestedFeatures & SIXEL_PLUS_RGB);
}

unsigned
xsixelSelectFeatures(Bool announced, unsigned offered, Bool rgbFits)
{
    if (!announced && protocolMode == SIXEL_PLUS_REQUIRED)
        FatalError("Terminal did not announce SIXEL+ version 1 support\n");

    unsigned features = 0;
    if (announced && xsixelWantsSixelPlus()) {
        features = offered & SIXEL_PLUS_ALL;
    } else if (xsixelWantsLegacyRGB() && (offered & SIXEL_PLUS_RGB)) {
        unsigned legacy = requestedFeatures | SIXEL_PLUS_SCROLL;
        if (legacy & SIXEL_PLUS_RESIZE)
            legacy |= SIXEL_PLUS_CURSOR;
        features = offered & legacy;
    }
    features &= ~disabledFeatures;
    if (!rgbFits)
        features &= ~SIXEL_PLUS_RGB;
    if (!(features & SIXEL_PLUS_RGB) || !(features & SIXEL_PLUS_ACKS))
        features &= ~SIXEL_PLUS_SCROLL;

    xsixelRGB = (features & SIXEL_PLUS_RGB) != 0;
    xsixelScroll = (features & SIXEL_PLUS_SCROLL) != 0;
    frameAcks = (features & SIXEL_PLUS_ACKS) != 0;
    localCursor = (features & SIXEL_PLUS_CURSOR) != 0;
    autoResize = (features & SIXEL_PLUS_RESIZE) != 0;
    return features;
}

Bool
xsixelUsesLocalCursor(void)
{
    return localCursor;
}

Bool
xsixelUsesAutoResize(void)
{
    return autoResize;
}

Bool
xsixelUsesFrameAcks(void)
{
    return frameAcks;
}

void
xsixelAcknowledgeFrame(ScreenPtr screen, unsigned id)
{
    if (xsixel_ack_frame(&pacing, id)) {
        if (id == referenceId)
            acknowledgedReference = id;
        if (pending.x1 != pending.x2)
            watchOutput(screen);
    }
}

void
xsixelRejectFrame(ScreenPtr screen, unsigned id)
{
    if (xsixel_ack_frame(&pacing, id)) {
        referenceId = acknowledgedReference = 0;
        firstFrame = TRUE;
        pending = (BoxRec){0, 0, width, height};
        watchOutput(screen);
    }
}

/** Only the fixed palette can safely be shared by independently painted patches. */
Bool
xsixelWantsCellSize(void)
{
    return damageUpdates && colorMode == COLOR_FIXED;
}

/** Collect the current SIXEL packet without blocking the X server on a tty write. */
static int
writePixels(char *data, int size, void *closure)
{
    return fwrite(data, 1, size, stream);
}

static void
setOutputGeometry(int w, int h, int cols, int rows, int cw, int ch)
{
    width = w;
    height = h;
    columns = cols;
    lines = rows;
    /* Some ptys include border pixels in their reported window dimensions. */
    cellWidth = cw;
    cellHeight = ch;
    if (cw > width / cols || ch > height / rows)
        cellWidth = cellHeight = 0;
    if (xsixelWantsCellSize() && (!cellWidth || !cellHeight))
        LogMessage(X_INFO, "Xsixel: using full frames (terminal cell dimensions unknown)\n");
    textWidth = cols * cellWidth;
    textHeight = rows * cellHeight;
    firstFrame = TRUE;
    sizePending = autoResize || xsixelRGB;
    referenceId = acknowledgedReference = 0;
    if (xsixelScroll) {
        unsigned char *pixels = realloc(reference, (size_t)w * h * 3);
        if (!pixels)
            free(reference);
        reference = pixels;
    }
}

/** Reset per-display presentation state and allocate the encoder. */
void
xsixelStartOutput(int w, int h, int cols, int rows, int cw, int ch)
{
    setOutputGeometry(w, h, cols, rows, cw, ch);
    pending = (BoxRec){0};
    pacing = (struct xsixel_pacing){0};
    pointerShape.pending = FALSE;
    const char *path = ttyname(STDOUT_FILENO);
    if (!path || (tty = open(path, O_WRONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC)) < 0)
        FatalError("Could not open the terminal for nonblocking SIXEL output\n");
    rgb = calloc((size_t)width * height, 3);
    if (!rgb)
        FatalError("Could not allocate the framebuffer snapshot\n");
    if (xsixelRGB)
        return;
    if (colorMode == COLOR_FIXED)
        palette = sixel_dither_get(SIXEL_BUILTIN_XTERM256);
    else if (colorMode == COLOR_HIGH && SIXEL_FAILED(sixel_dither_new(&palette, -1, NULL)))
        FatalError("Could not initialize high-color SIXEL palette\n");
    if ((colorMode != COLOR_ADAPTIVE && !palette) ||
        SIXEL_FAILED(sixel_output_new(&output, writePixels, NULL, NULL)))
        FatalError("Could not initialize SIXEL output\n");
    if (palette) {
        sixel_dither_set_pixelformat(palette, SIXEL_PIXELFORMAT_RGB888);
        sixel_dither_set_diffusion_type(palette, SIXEL_DIFFUSE_NONE);
    }
}

/** Keep an already-started packet intact, then announce the size and send a full frame. */
void
xsixelResizeOutput(ScreenPtr screen, int w, int h, int cols, int rows)
{
    unsigned char *pixels = realloc(rgb, (size_t)w * h * 3);
    if (!pixels)
        FatalError("Could not resize the SIXEL buffer\n");
    rgb = pixels;
    setOutputGeometry(w, h, cols, rows, w / cols, h / rows);
    pending = (BoxRec){0, 0, w, h};
    watchOutput(screen);
}

static Bool
cursorBit(const unsigned char *bits, int x)
{
    unsigned mask = screenInfo.bitmapBitOrder == LSBFirst ? 1u << (x & 7) : 0x80u >> (x & 7);
    return (bits[x / 8] & mask) != 0;
}

static CARD32
cursorColor(unsigned red, unsigned green, unsigned blue)
{
    return 0xff000000u | ((red >> 8) << 16) | ((green >> 8) << 8) | (blue >> 8);
}

/* RENDER stores premultiplied ARGB. Send straight alpha for SDL cursor surfaces. */
static CARD32
straightAlpha(CARD32 value)
{
    unsigned alpha = value >> 24;
    if (alpha == 0) return 0;
    if (alpha == 255) return value;
    unsigned red = min(255, (((value >> 16) & 255) * 255 + alpha / 2) / alpha);
    unsigned green = min(255, (((value >> 8) & 255) * 255 + alpha / 2) / alpha);
    unsigned blue = min(255, ((value & 255) * 255 + alpha / 2) / alpha);
    return (alpha << 24) | (red << 16) | (green << 8) | blue;
}

/** Snapshot the cursor before returning to X11, since it can free the original. */
void
xsixelQueueCursor(ScreenPtr screen, CursorPtr cursor)
{
    if (tty < 0)
        return;
    pointerShape.width = pointerShape.height = pointerShape.hotX = pointerShape.hotY = 0;
    if (cursor && !cursor->bits->emptyMask) {
        CursorBitsPtr bits = cursor->bits;
        if (bits->width > MAX_CURSOR_SIZE || bits->height > MAX_CURSOR_SIZE ||
            bits->xhot >= bits->width || bits->yhot >= bits->height) {
            pointerShape.hotX = 1; /* Use the client's default arrow. */
        } else {
            pointerShape.width = bits->width;
            pointerShape.height = bits->height;
            pointerShape.hotX = bits->xhot;
            pointerShape.hotY = bits->yhot;
            const CARD32 fg = cursorColor(cursor->foreRed, cursor->foreGreen, cursor->foreBlue);
            const CARD32 bg = cursorColor(cursor->backRed, cursor->backGreen, cursor->backBlue);
            const int stride = BitmapBytePad(bits->width);
            for (int y = 0; y < bits->height; ++y) {
                for (int x = 0; x < bits->width; ++x) {
                    int index = y * bits->width + x;
                    if (bits->argb)
                        pointerShape.pixels[index] = straightAlpha(bits->argb[index]);
                    else if (cursorBit(bits->mask + y * stride, x))
                        pointerShape.pixels[index] = cursorBit(bits->source + y * stride, x) ? fg : bg;
                    else
                        pointerShape.pixels[index] = 0;
                }
            }
        }
    }
    pointerShape.pending = TRUE;
    watchOutput(screen);
}

/** Drop queued damage and cancel a partial DCS before ncurses restores the terminal. */
void
xsixelStopOutput(void)
{
    if (frameTimer) {
        TimerFree(frameTimer);
        frameTimer = NULL;
    }
    if (tty >= 0) {
        RemoveNotifyFd(tty);
        close(tty);
        tty = -1;
        if (sent)
            fputs("\030\033\\", stdout);
    }
    free(packet);
    packet = NULL;
    packetSize = sent = 0;
    if (output)
        sixel_output_unref(output);
    if (palette)
        sixel_dither_unref(palette);
    output = NULL;
    palette = NULL;
    free(rgb);
    rgb = NULL;
    free(reference);
    reference = NULL;
}

/** Create a fresh color lookup for adaptive frames so cached indices cannot go stale. */
static SIXELSTATUS
encodeFrame(int w, int h)
{
    if (colorMode != COLOR_ADAPTIVE)
        return sixel_encode(rgb, w, h, 3, palette, output);

    sixel_dither_t *framePalette = NULL;
    SIXELSTATUS status = sixel_dither_new(&framePalette, 256, NULL);
    if (SIXEL_FAILED(status))
        return status;
    status = sixel_dither_initialize(framePalette, rgb, w, h, SIXEL_PIXELFORMAT_RGB888,
                                     SIXEL_LARGE_AUTO, SIXEL_REP_AUTO, SIXEL_QUALITY_LOW);
    if (SIXEL_SUCCEEDED(status)) {
        sixel_dither_set_diffusion_type(framePalette, SIXEL_DIFFUSE_NONE);
        status = sixel_encode(rgb, w, h, 3, framePalette, output);
    }
    sixel_dither_unref(framePalette);
    return status;
}

static Bool
encodeRGB(BoxRec box, unsigned id)
{
    int x = box.x1, y = box.y1, w = box.x2 - x, h = box.y2 - y;
    if (!reference)
        return xsixel_write_rgb24(stream, x, y, w, h, rgb);
    size_t stride = (size_t)width * 3, patchStride = (size_t)w * 3;
    unsigned char *prior = reference + (size_t)y * stride + (size_t)x * 3;
    Span span = {0};
    if (referenceId && referenceId == acknowledgedReference)
        span = search(prior, rgb, stride, w, h);
    Bool ok;
    if (span.rows) {
        char *base = NULL, *moved = NULL;
        size_t baseSize = 0, moveSize = 0;
        FILE *baseline = open_memstream(&base, &baseSize);
        FILE *candidate = open_memstream(&moved, &moveSize);
        Bool baseOK = baseline && xsixel_write_rgb24(baseline, x, y, w, h, rgb);
        Bool moveOK = FALSE;
        if (baseOK && candidate) {
            int after = span.first + span.rows;
            moveOK = fprintf(candidate, "\033[=1;%u;%d;%d;%d;%d;%d;%d;%dv",
                             referenceId, x, y, w, h, span.first, span.rows,
                             span.first + span.shift) >= 0;
            if (span.first)
                moveOK = xsixel_write_rgb24(candidate, x, y, w, span.first, rgb) && moveOK;
            if (after < h)
                moveOK = xsixel_write_rgb24(candidate, x, y + after, w, h - after,
                                            rgb + (size_t)after * patchStride) && moveOK;
        }
        if (baseline)
            baseOK = fclose(baseline) == 0 && baseOK;
        if (candidate)
            moveOK = fclose(candidate) == 0 && moveOK;
        ok = FALSE;
        if (baseOK) {
            Bool useCopy = moveOK && moveSize < baseSize;
            size_t size = useCopy ? moveSize : baseSize;
            ok = fwrite(useCopy ? moved : base, 1, size, stream) == size;
        }
        free(base);
        free(moved);
        if (!baseOK)
            ok = xsixel_write_rgb24(stream, x, y, w, h, rgb);
    } else {
        ok = xsixel_write_rgb24(stream, x, y, w, h, rgb);
    }
    if (ok) {
        for (int row = 0; row < h; ++row)
            memcpy(prior + row * stride, rgb + row * patchStride, patchStride);
        referenceId = id;
        acknowledgedReference = 0;
    }
    return ok;
}

/** Snapshot the most recent pixels inside the accumulated damage bounds. */
static SIXELSTATUS
encodeDamage(ScreenPtr screen, unsigned id)
{
    BoxRec box = pending;
    pending = (BoxRec){0};
    Bool patch = !firstFrame && damageUpdates && (xsixelRGB || (cellWidth && cellHeight));
    firstFrame = FALSE;
    if (patch && !xsixelRGB) {
        box.x1 -= box.x1 % cellWidth;
        box.y1 -= box.y1 % cellHeight;
        box.x2 = min(width, ((box.x2 + cellWidth - 1) / cellWidth) * cellWidth);
        int bottom = ((box.y2 + cellHeight - 1) / cellHeight) * cellHeight;
        /* Include whole sixel bands so padding cannot overwrite undamaged pixels. */
        while ((bottom - box.y1) % 6 && bottom < textHeight)
            bottom += cellHeight;
        /* Cursor-relative SIXEL can scroll at the bottom margin. */
        patch = bottom + cellHeight <= textHeight && box.x2 <= textWidth;
        if (patch)
            box.y2 = bottom;
    }
    if (!patch)
        box = (BoxRec){0, 0, width, height};

    PixmapPtr pix = screen->GetScreenPixmap(screen);
    unsigned char *dst = rgb;
    for (int y = box.y1; y < box.y2; y++) {
        const CARD32 *row = (const CARD32 *)((const char *)pix->devPrivate.ptr + (size_t)y * pix->devKind);
        for (int x = box.x1; x < box.x2; x++) {
            *dst++ = row[x] >> 16;
            *dst++ = row[x] >> 8;
            *dst++ = row[x];
        }
    }
    if (xsixelRGB)
        return encodeRGB(box, id)
            ? SIXEL_OK : SIXEL_RUNTIME_ERROR;
    if (patch)
        fprintf(stream, "\033[?80l\033[%d;%dH", box.y1 / cellHeight + 1, box.x1 / cellWidth + 1);
    else
        fputs("\033[?80h\033[H", stream);
    return encodeFrame(box.x2 - box.x1, box.y2 - box.y1);
}

static void
preparePacket(ScreenPtr screen, Bool frame)
{
    stream = open_memstream(&packet, &packetSize);
    if (!stream)
        FatalError("Could not allocate terminal output packet\n");
    if (pointerShape.pending) {
        fprintf(stream, "\033P=1;%d;%d;%d;%dp", pointerShape.width, pointerShape.height,
                pointerShape.hotX, pointerShape.hotY);
        for (int i = 0; i < pointerShape.width * pointerShape.height; ++i)
            fprintf(stream, "%08x", (unsigned)pointerShape.pixels[i]);
        fputs("\033\\", stream);
        pointerShape.pending = FALSE;
    }
    if (frame && sizePending) {
        if (xsixelScroll)
            fputs("\033[=1w", stream);
        fprintf(stream, "\033[=1;%d;%d;%d;%dt", width, height, columns, lines);
        sizePending = FALSE;
    }
    Bool encoded = TRUE;
    if (frame) {
        unsigned id = xsixel_begin_frame(&pacing, GetTimeInMillis(), frameAcks);
        encoded = SIXEL_SUCCEEDED(encodeDamage(screen, id));
        if (encoded && id)
            fprintf(stream, "\033[=%un", id);
    }
    int failed = ferror(stream);
    if (fclose(stream) || failed || !encoded)
        FatalError("Could not encode terminal output packet\n");
}

static CARD32
wakeOutput(OsTimerPtr timer, CARD32 now, void *data)
{
    watchOutput(data);
    return 0;
}

/** Send one chunk per writable notification, then return to X11 and tty input. */
static void
drainOutput(int fd, int ready, void *data)
{
    if (ready & X_NOTIFY_ERROR) {
        GiveUp(0);
        return;
    }
    if (!packet) {
        Bool damage = pending.x1 != pending.x2;
        CARD32 delay = damage ? xsixel_frame_delay(&pacing, GetTimeInMillis()) : 0;
        if (delay) {
            frameTimer = TimerSet(frameTimer, 0, delay, wakeOutput, data);
            if (!frameTimer)
                FatalError("Could not schedule terminal output\n");
        } else if (frameTimer) {
            TimerCancel(frameTimer);
        }
        if (!(damage && !delay) && !pointerShape.pending) {
            RemoveNotifyFd(fd);
            return;
        }
        preparePacket(data, damage && !delay);
    }
    ssize_t n = write(fd, packet + sent, min(packetSize - sent, 65536));
    if (n < 0 && (errno == EAGAIN || errno == EINTR))
        return;
    if (n <= 0) {
        GiveUp(0);
        return;
    }
    sent += n;
    if (sent == packetSize) {
        free(packet);
        packet = NULL;
        sent = packetSize = 0;
        if (pending.x1 == pending.x2 && !pointerShape.pending)
            RemoveNotifyFd(fd);
    }
}

/** Coalesce damage until the terminal can accept the next image. */
static void
sixelUpdate(ScreenPtr screen, shadowBufPtr buf)
{
    PixmapPtr pix = buf->pPixmap;
    if (pix->drawable.width != width || pix->drawable.height != height ||
        pix->drawable.bitsPerPixel != 32)
        return;
    BoxPtr box = RegionExtents(DamageRegion(buf->pDamage));
    if (pending.x1 == pending.x2)
        pending = *box;
    else {
        pending.x1 = min(pending.x1, box->x1);
        pending.y1 = min(pending.y1, box->y1);
        pending.x2 = max(pending.x2, box->x2);
        pending.y2 = max(pending.y2, box->y2);
    }
    watchOutput(screen);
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
