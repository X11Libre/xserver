/* SPDX-License-Identifier: MIT */
#include <dix-config.h>
#include "xsixel.h"
#include "pixmapstr.h"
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
static int width, height, cellWidth, cellHeight, textWidth, textHeight;
static Bool firstFrame;
static BoxRec pending;
static int tty = -1;
static char *packet;
static size_t packetSize, sent;
static FILE *stream;

/** Select how the RGB framebuffer is represented in SIXEL. */
int
ddxProcessArgument(int argc, char *argv[], int i)
{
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
    ErrorF("-damage | -nodamage   automatic cell-aligned patches (default) or full frames\n");
    ErrorF("-colors fixed|adaptive|high   fixed xterm palette (default), per-frame palette or 15-bit SIXEL\n");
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

/** Reset per-display presentation state and allocate the encoder. */
void
xsixelStartOutput(int w, int h, int cols, int rows, int cw, int ch)
{
    width = w;
    height = h;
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
    pending = (BoxRec){0};
    const char *path = ttyname(STDOUT_FILENO);
    if (!path || (tty = open(path, O_WRONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC)) < 0)
        FatalError("Could not open the terminal for nonblocking SIXEL output\n");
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
}

/** Drop queued damage and cancel a partial DCS before ncurses restores the terminal. */
void
xsixelStopOutput(void)
{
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

/** Snapshot the most recent pixels inside the accumulated damage bounds. */
static void
preparePacket(ScreenPtr screen)
{
    BoxRec box = pending;
    pending = (BoxRec){0};
    Bool patch = !firstFrame && cellWidth && cellHeight;
    firstFrame = FALSE;
    if (patch) {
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
    stream = open_memstream(&packet, &packetSize);
    if (!stream)
        FatalError("Could not allocate SIXEL packet\n");
    if (patch)
        fprintf(stream, "\033[?80l\033[%d;%dH", box.y1 / cellHeight + 1, box.x1 / cellWidth + 1);
    else
        fputs("\033[?80h\033[H", stream);
    SIXELSTATUS status = encodeFrame(box.x2 - box.x1, box.y2 - box.y1);
    int failed = ferror(stream);
    if (fclose(stream) || failed || SIXEL_FAILED(status))
        FatalError("Could not encode SIXEL packet\n");
}

/** Send one chunk per writable notification, then return to X11 and tty input. */
static void
drainOutput(int fd, int ready, void *data)
{
    if (ready & X_NOTIFY_ERROR) {
        GiveUp(0);
        return;
    }
    if (!packet)
        preparePacket(data);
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
        if (pending.x1 == pending.x2)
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
    if (!SetNotifyFd(tty, drainOutput, X_NOTIFY_WRITE, screen))
        FatalError("Could not monitor terminal output\n");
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
