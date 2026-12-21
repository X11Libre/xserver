/* SPDX-License-Identifier: X11 OR AGPL-3.0-or-later */
/* Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net> */
/*
 * Virtual video driver.
 *
 * The device has no physical hardware. It provides an in-memory framebuffer
 * and virtual RandR outputs for headless rendering and testing.
 *
 */
#include <dix-config.h>
#include <xorg-config.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include <X11/Xatom.h>

#include "xf86.h"
#include "xf86_OSproc.h"
#include "xf86Crtc.h"
#include "xf86Cursor.h"
#include "xf86cmap.h"
#include "xf86fbman.h"
#include "xf86Module.h"
#include "micmap.h"
#include "mipointer.h"
#include "fb.h"
#include "picturestr.h"
#include "window.h"
#include "cursorstr.h"
#include "xorgVersion.h"

#define NULL_NAME "NULL"
#define NULL_DRIVER_NAME "null"
#define NULL_VERSION 1
#define NULL_MAX_OUTPUTS 16
#define NULL_MAX_WIDTH 32767
#define NULL_MAX_HEIGHT 32767
#define NULL_DEFAULT_MEMORY 4096
#ifndef HW_SKIP_CONSOLE
#define HW_SKIP_CONSOLE 4
#endif

typedef enum {
    NULL_OPTION_SW_CURSOR
} NullOption;

typedef struct {
    CloseScreenProcPtr close_screen;
    CreateWindowProcPtr create_window;
    xf86CursorInfoPtr cursor_info;
    OptionInfoPtr options;
    bool sw_cursor;
    bool cursor_visible;
    bool vfb_property_set;
    int cursor_x;
    int cursor_y;
    int cursor_fg;
    int cursor_bg;
    int video_ram;
    int max_clock;
    uint32_t connected;
    xf86CrtcPtr crtcs[NULL_MAX_OUTPUTS];
    xf86OutputPtr outputs[NULL_MAX_OUTPUTS];
    unsigned long colors[1024];
} NullRec, *NullPtr;

#define NULL_PRIVATE(p) ((NullPtr)((p)->driverPrivate))

static const OptionInfoRec null_options[] = {
    { NULL_OPTION_SW_CURSOR, "SWcursor", OPTV_BOOLEAN, {0}, FALSE },
    { -1, NULL, OPTV_NONE, {0}, FALSE }
};

static SymTabRec null_chipsets[] = {
    { 0, "virtual framebuffer" },
    { -1, NULL }
};

static Atom vfb_ident_atom;
static Atom width_mm_atom;
static Atom height_mm_atom;
static int pix24bpp;

static const OptionInfoRec *null_available_options(int chipid, int busid);
static void null_identify(int flags);
static Bool null_probe(DriverPtr driver, int flags);
static Bool null_preinit(ScrnInfoPtr scrn, int flags);
static Bool null_screen_init(ScreenPtr screen, int argc, char **argv);
static Bool null_enter_vt(ScrnInfoPtr scrn);
static void null_leave_vt(ScrnInfoPtr scrn);
static void null_free_screen(ScrnInfoPtr scrn);
static Bool null_close_screen(ScreenPtr screen);
static Bool null_create_window(WindowPtr win);
static Bool null_save_screen(ScreenPtr screen, int mode);
static Bool null_switch_mode(ScrnInfoPtr scrn, DisplayModePtr mode);
static void null_adjust_frame(ScrnInfoPtr scrn, int x, int y);
static ModeStatus null_valid_mode(ScrnInfoPtr scrn, DisplayModePtr mode,
                                   Bool verbose, int flags);
static Bool null_driver_func(ScrnInfoPtr scrn, xorgDriverFuncOp op,
                              void *data);

_X_EXPORT DriverRec NULLDRV = {
    .driverVersion = NULL_VERSION,
    .driverName = NULL_DRIVER_NAME,
    .Identify = null_identify,
    .Probe = null_probe,
    .AvailableOptions = null_available_options,
    .driverFunc = null_driver_func
};

static XF86ModuleVersionInfo null_version = {
    .modname = NULL_DRIVER_NAME,
    .vendor = MODULEVENDORSTRING,
    ._modinfo1_ = MODINFOSTRING1,
    ._modinfo2_ = MODINFOSTRING2,
    .xf86version = XORG_VERSION_CURRENT,
    .majorversion = XORG_VERSION_MAJOR,
    .minorversion = XORG_VERSION_MINOR,
    .patchlevel = XORG_VERSION_PATCH,
    .abiclass = ABI_CLASS_VIDEODRV,
    .abiversion = ABI_VIDEODRV_VERSION,
    .moduleclass = MOD_CLASS_VIDEODRV
};

static MODULESETUPPROTO(null_setup);

_X_EXPORT XF86ModuleData nullModuleData = {
    .vers = &null_version,
    .setup = null_setup
};

XF86_MODULE_VERSION_SUFFIX(null, PACKAGE_VERSION_SUFFIX);

static void *null_setup(void *module,
                        void *opts,
                        int *errmaj,
                        int *errmin)
{
    static bool registered;

    if (registered) {
        if (errmaj)
            *errmaj = LDR_ONCEONLY;
        return NULL;
    }

    registered = true;
    xf86AddDriver(&NULLDRV, module, HaveDriverFuncs);
    return (void *)1;
}

static const OptionInfoRec *null_available_options(int chipid,
                                                   int busid)
{
    return null_options;
}

static void null_identify(int flags)
{
    xf86PrintChipsets(NULL_NAME, "In-memory virtual display driver",
                      null_chipsets);
}

static Bool null_driver_func(ScrnInfoPtr scrn,
                             xorgDriverFuncOp op,
                             void *data)
{
    switch (op) {
    case GET_REQUIRED_HW_INTERFACES:
        *(CARD32 *)data = HW_SKIP_CONSOLE;
        return TRUE;
    default:
        return FALSE;
    }
}

static void null_set_hooks(ScrnInfoPtr scrn)
{
    scrn->driverVersion = NULL_VERSION;
    scrn->driverName = NULL_DRIVER_NAME;
    scrn->name = NULL_NAME;
    scrn->Probe = null_probe;
    scrn->PreInit = null_preinit;
    scrn->ScreenInit = null_screen_init;
    scrn->SwitchMode = null_switch_mode;
    scrn->AdjustFrame = null_adjust_frame;
    scrn->EnterVT = null_enter_vt;
    scrn->LeaveVT = null_leave_vt;
    scrn->FreeScreen = null_free_screen;
    scrn->ValidMode = null_valid_mode;
}

static Bool null_probe(DriverPtr driver, int flags)
{
    GDevPtr *sections = NULL;
    bool found = false;

    if (flags & PROBE_DETECT)
        return FALSE;

    int count = xf86MatchDevice(NULL_DRIVER_NAME, &sections);

    if (count <= 0)
        return FALSE;

    for (int i = 0; i < count; i++) {
        int entity = xf86ClaimNoSlot(driver, 0, sections[i], TRUE);
        ScrnInfoPtr scrn = xf86AllocateScreen(driver, 0);

        if (!scrn)
            continue;

        xf86AddEntityToScreen(scrn, entity);
        null_set_hooks(scrn);
        found = true;
    }

    free(sections);
    return found;
}

static Bool null_preinit(ScrnInfoPtr scrn, int flags)
{
    NullPtr priv;

    if (flags & PROBE_DETECT)
        return TRUE;

    priv = calloc(1, sizeof(*priv));
    if (!priv)
        return FALSE;
    scrn->driverPrivate = priv;

    GDevPtr device = xf86GetDevFromEntity(scrn->entityList[0], 0);
    if (!device)
        goto fail;

    scrn->chipset = (char *)"virtual framebuffer";
    scrn->monitor = scrn->confScreen->monitor;

    if (!xf86SetDepthBpp(scrn, 0, 0, 0, Support24bppFb | Support32bppFb))
        goto fail;

    switch (scrn->depth) {
    case 8:
    case 15:
    case 16:
    case 24:
    case 30:
        break;
    default:
        xf86DrvMsg(scrn->scrnIndex, X_ERROR,
                   "Unsupported framebuffer depth %d\n", scrn->depth);
        goto fail;
    }

    xf86PrintDepthBpp(scrn);
    if (scrn->depth == 8)
        scrn->rgbBits = 8;
    if (scrn->depth == 24 && pix24bpp == 0)
        pix24bpp = xf86GetBppFromDepth(scrn, 24);

    if (scrn->depth > 8) {
        rgb zeros = {0, 0, 0};
        if (!xf86SetWeight(scrn, zeros, zeros))
            goto fail;
    }
    if (!xf86SetDefaultVisual(scrn, -1))
        goto fail;
    if (scrn->depth > 1) {
        Gamma zeros = {0.0, 0.0, 0.0};
        if (!xf86SetGamma(scrn, zeros))
            goto fail;
    }

    xf86CollectOptions(scrn, device->options);
    priv->video_ram = device->videoRam ? device->videoRam : NULL_DEFAULT_MEMORY;
    priv->max_clock = device->dacSpeeds[0] ? device->dacSpeeds[0] : 300000;
    priv->sw_cursor = false;
    priv->options = calloc(1, sizeof(null_options));
    if (!priv->options)
        goto fail;
    memcpy(priv->options, null_options, sizeof(null_options));
    xf86ProcessOptions(scrn->scrnIndex, scrn->options, priv->options);
    {
        Bool sw_cursor = FALSE;

        xf86GetOptValBool(priv->options, NULL_OPTION_SW_CURSOR, &sw_cursor);
        priv->sw_cursor = sw_cursor;
    }
    scrn->videoRam = priv->video_ram;
    scrn->progClock = TRUE;

    {
        ClockRange clocks = { 0 };
        int modes;

        clocks.minClock = 11000;
        clocks.maxClock = priv->max_clock;
        clocks.clockIndex = -1;
        clocks.ClockMulFactor = 1;
        clocks.interlaceAllowed = TRUE;
        clocks.doubleScanAllowed = TRUE;

        modes = xf86ValidateModes(scrn, scrn->monitor->Modes,
                                  scrn->display->modes, &clocks, NULL,
                                  256, NULL_MAX_WIDTH, 8 * scrn->bitsPerPixel,
                                  128, NULL_MAX_HEIGHT,
                                  scrn->display->virtualX, scrn->display->virtualY,
                                  (unsigned long)priv->video_ram * 1024,
                                  LOOKUP_BEST_REFRESH);
        if (modes < 0)
            goto fail;

        xf86PruneDriverModes(scrn);
        if (modes == 0 || !scrn->modes) {
            xf86DrvMsg(scrn->scrnIndex, X_ERROR, "No usable display modes\n");
            goto fail;
        }
    }

    xf86SetCrtcForModes(scrn, 0);
    scrn->currentMode = scrn->modes;
    xf86PrintModes(scrn);
    xf86SetDpi(scrn, 0, 0);

    if (!xf86LoadSubModule(scrn, "fb"))
        goto fail;

    scrn->memPhysBase = 0;
    scrn->fbOffset = 0;
    return TRUE;

fail:
    if (priv->options)
        free(priv->options);
    free(scrn->driverPrivate);
    scrn->driverPrivate = NULL;
    return FALSE;
}

static void null_crtc_noop(xf86CrtcPtr crtc)
{
}

static void null_crtc_mode_set(xf86CrtcPtr crtc,
                               DisplayModePtr mode,
                               DisplayModePtr adjusted,
                               int x,
                               int y)
{
}

static void null_crtc_dpms(xf86CrtcPtr crtc, int mode)
{
}

static Bool null_crtc_lock(xf86CrtcPtr crtc)
{
    return FALSE;
}

static Bool null_crtc_mode_fixup(xf86CrtcPtr crtc,
                                 DisplayModePtr mode,
                                 DisplayModePtr adjusted)
{
    return TRUE;
}

static void null_crtc_gamma(xf86CrtcPtr crtc,
                            CARD16 *red,
                            CARD16 *green,
                            CARD16 *blue,
                            int size)
{
}

static void *null_crtc_shadow_allocate(xf86CrtcPtr crtc,
                                       int width,
                                       int height)
{
    return NULL;
}

static const xf86CrtcFuncsRec null_crtc_funcs = {
    .dpms = null_crtc_dpms,
    .lock = null_crtc_lock,
    .mode_fixup = null_crtc_mode_fixup,
    .prepare = null_crtc_noop,
    .mode_set = null_crtc_mode_set,
    .commit = null_crtc_noop,
    .gamma_set = null_crtc_gamma,
    .shadow_allocate = null_crtc_shadow_allocate,
    .destroy = null_crtc_noop
};

static void null_output_noop(xf86OutputPtr output)
{
}

static void null_output_dpms(xf86OutputPtr output, int mode)
{
}

static int null_output_mode_valid(xf86OutputPtr output,
                                  DisplayModePtr mode)
{
    return MODE_OK;
}

static Bool null_output_mode_fixup(xf86OutputPtr output,
                                   DisplayModePtr mode,
                                   DisplayModePtr adjusted)
{
    return TRUE;
}

static void null_output_mode_set(xf86OutputPtr output,
                                 DisplayModePtr mode,
                                 DisplayModePtr adjusted)
{
    NullPtr priv = NULL_PRIVATE(output->scrn);
    unsigned int index = (uintptr_t)output->driver_private;

    priv->connected |= 1U << index;
}

static xf86OutputStatus null_output_detect(xf86OutputPtr output)
{
    NullPtr priv = NULL_PRIVATE(output->scrn);
    unsigned int index = (uintptr_t)output->driver_private;

    return (priv->connected & (1U << index)) ?
        XF86OutputStatusConnected : XF86OutputStatusDisconnected;
}

static DisplayModePtr null_output_get_modes(xf86OutputPtr output)
{
    DisplayModePtr result = NULL;

    for (DisplayModePtr source = output->scrn->modes;
         source; source = source->next) {
        DisplayModePtr mode = calloc(1, sizeof(*mode));

        if (!mode)
            break;
        *mode = *source;
        mode->name = strdup(source->name);
        if (!mode->name) {
            free(mode);
            break;
        }
        mode->next = NULL;
        mode->prev = NULL;
        result = xf86ModesAdd(result, mode);
        if (source->next == output->scrn->modes)
            break;
    }
    return result;
}

static void null_output_register_property(xf86OutputPtr output,
                                          Atom property)
{
    INT32 range_values[2] = { 0, 65535 };

    RRConfigureOutputProperty(output->randr_output, property, FALSE, TRUE,
                              FALSE, 2, range_values);
    INT32 *dimension = property == width_mm_atom ?
        &output->mm_width : &output->mm_height;

    RRChangeOutputProperty(output->randr_output, property, XA_INTEGER, 32,
                           PropModeReplace, 1, dimension, FALSE, FALSE);
}

static void null_output_create_resources(xf86OutputPtr output)
{
    if (!ValidAtom(width_mm_atom))
        width_mm_atom = MakeAtom("WIDTH_MM", 7, TRUE);
    if (!ValidAtom(height_mm_atom))
        height_mm_atom = MakeAtom("HEIGHT_MM", 8, TRUE);

    null_output_register_property(output, width_mm_atom);
    null_output_register_property(output, height_mm_atom);
}

static Bool null_output_set_property(xf86OutputPtr output,
                                     Atom property,
                                     RRPropertyValuePtr value)
{
    INT32 dimension;

    if (property != width_mm_atom && property != height_mm_atom)
        return TRUE;
    if (value->type != XA_INTEGER || value->format != 32 || value->size != 1)
        return FALSE;

    dimension = *(INT32 *)value->data;
    if (property == width_mm_atom)
        output->mm_width = dimension;
    else
        output->mm_height = dimension;
    return TRUE;
}

static const xf86OutputFuncsRec null_output_funcs = {
    .create_resources = null_output_create_resources,
    .dpms = null_output_dpms,
    .mode_valid = null_output_mode_valid,
    .mode_fixup = null_output_mode_fixup,
    .prepare = null_output_noop,
    .commit = null_output_noop,
    .mode_set = null_output_mode_set,
    .detect = null_output_detect,
    .get_modes = null_output_get_modes,
    .set_property = null_output_set_property,
    .destroy = null_output_noop
};

static Bool null_resize(ScrnInfoPtr scrn,
                        int width,
                        int height)
{
    if (!scrn->vtSema)
        return TRUE;

    int bpp = xf86GetBppFromDepth(scrn, scrn->depth);
    uint64_t stride = ((uint64_t)width * bpp / 8 + 3) & ~3ULL;

    if (stride > UINT32_MAX || stride * height > (uint64_t)scrn->videoRam * 1024)
        return FALSE;

    PixmapPtr pixmap = scrn->pScreen->GetScreenPixmap(scrn->pScreen);
    int display_width = stride * 8 / bpp;

    if (!pixmap)
        return FALSE;
    if (!scrn->pScreen->ModifyPixmapHeader(pixmap,
                                           width,
                                           height,
                                           scrn->depth,
                                           bpp,
                                           stride,
                                           pixmap->devPrivate.ptr))
        return FALSE;
    scrn->virtualX = width;
    scrn->virtualY = height;
    scrn->displayWidth = display_width;
    return TRUE;
}

static const xf86CrtcConfigFuncsRec null_crtc_config_funcs = {
    .resize = null_resize
};

static void null_cursor_show(ScrnInfoPtr scrn)
{
    NULL_PRIVATE(scrn)->cursor_visible = true;
}

static void null_cursor_hide(ScrnInfoPtr scrn)
{
    NULL_PRIVATE(scrn)->cursor_visible = false;
}

static void null_cursor_position(ScrnInfoPtr scrn, int x, int y)
{
    NullPtr priv = NULL_PRIVATE(scrn);
    priv->cursor_x = x;
    priv->cursor_y = y;
}

static void null_cursor_colors(ScrnInfoPtr scrn,
                               int background,
                               int foreground)
{
    NullPtr priv = NULL_PRIVATE(scrn);
    priv->cursor_bg = background;
    priv->cursor_fg = foreground;
}

static void null_cursor_load(ScrnInfoPtr scrn,
                             unsigned char *image)
{
}

static Bool null_cursor_use_hw(ScreenPtr screen, CursorPtr cursor)
{
    return !NULL_PRIVATE(xf86ScreenToScrn(screen))->sw_cursor;
}

static Bool null_cursor_init(ScreenPtr screen)
{
    NullPtr priv = NULL_PRIVATE(xf86ScreenToScrn(screen));
    xf86CursorInfoPtr info = xf86CreateCursorInfoRec();

    if (!info)
        return FALSE;
    priv->cursor_info = info;
    info->MaxWidth = 64;
    info->MaxHeight = 64;
    info->Flags = HARDWARE_CURSOR_TRUECOLOR_AT_8BPP;
    info->SetCursorColors = null_cursor_colors;
    info->SetCursorPosition = null_cursor_position;
    info->LoadCursorImage = null_cursor_load;
    info->HideCursor = null_cursor_hide;
    info->ShowCursor = null_cursor_show;
    info->UseHWCursor = null_cursor_use_hw;
    return xf86InitCursor(screen, info);
}

static void null_load_palette(ScrnInfoPtr scrn, int count, int *indices,
                              LOCO *colors, VisualPtr visual)
{
    NullPtr priv = NULL_PRIVATE(scrn);
    int shift = scrn->depth == 15 ? 1 : 0;
    for (int i = 0; i < count; i++) {
        int index = indices[i];
        priv->colors[index] = ((unsigned long)(colors[index].red << shift) << 16) |
                              ((unsigned long)(colors[index].green << shift) << 8) |
                              (colors[index].blue << shift);
    }
}

static Bool null_create_window(WindowPtr win)
{
    ScreenPtr screen = win->drawable.pScreen;
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
    NullPtr priv = NULL_PRIVATE(scrn);
    screen->CreateWindow = priv->create_window;
    bool result = screen->CreateWindow(win);
    priv->create_window = screen->CreateWindow;
    screen->CreateWindow = null_create_window;

    if (result && !priv->vfb_property_set) {
        if (!ValidAtom(vfb_ident_atom))
            vfb_ident_atom = MakeAtom("VFB_IDENT", 9, TRUE);
        if (dixChangeWindowProperty(serverClient,
                                    scrn->pScreen->root,
                                    vfb_ident_atom,
                                    XA_STRING,
                                    8,
                                    PropModeReplace,
                                    4,
                                    (void *)"TRUE",
                                    FALSE) == Success)
            priv->vfb_property_set = TRUE;
    }
    return result;
}

static Bool null_screen_init(ScreenPtr screen,
                             int argc,
                             char **argv)
{
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
    NullPtr priv = NULL_PRIVATE(scrn);
    void *framebuffer = calloc(1, (size_t)priv->video_ram * 1024);
    if (!framebuffer)
        return FALSE;

    miClearVisualTypes();
    if (!miSetVisualTypes(scrn->depth, miGetDefaultVisualMask(scrn->depth),
                          scrn->rgbBits, scrn->defaultVisual) ||
        !miSetPixmapDepths()) {
        free(framebuffer);
        return FALSE;
    }

    if (!fbScreenInit(screen, framebuffer, scrn->virtualX, scrn->virtualY,
                      scrn->xDpi, scrn->yDpi, scrn->displayWidth,
                      scrn->bitsPerPixel)) {
        free(framebuffer);
        return FALSE;
    }

    if (scrn->depth > 8) {
        VisualPtr visual = screen->visuals + screen->numVisuals;
        while (--visual >= screen->visuals) {
            if ((visual->class | DynamicClass) == DirectColor) {
                visual->offsetRed = scrn->offset.red;
                visual->offsetGreen = scrn->offset.green;
                visual->offsetBlue = scrn->offset.blue;
                visual->redMask = scrn->mask.red;
                visual->greenMask = scrn->mask.green;
                visual->blueMask = scrn->mask.blue;
            }
        }
    }

    fbPictureInit(screen, 0, 0);
    xf86SetBlackWhitePixels(screen);

    xf86CrtcConfigInit(scrn, &null_crtc_config_funcs);
    for (int i = 0; i < NULL_MAX_OUTPUTS; i++) {
        char name[24];

        priv->crtcs[i] = xf86CrtcCreate(scrn, &null_crtc_funcs);
        if (!priv->crtcs[i])
            return FALSE;
        priv->crtcs[i]->driver_private = (void *)(uintptr_t)i;

        snprintf(name, sizeof(name), "NULL%u", i);
        priv->outputs[i] = xf86OutputCreate(scrn, &null_output_funcs, name);
        if (!priv->outputs[i])
            return FALSE;
        xf86OutputUseScreenMonitor(priv->outputs[i], FALSE);
        priv->outputs[i]->possible_crtcs = 1U << i;
        priv->outputs[i]->possible_clones = 0;
        priv->outputs[i]->driver_private = (void *)(uintptr_t)i;
    }
    priv->connected = 1;
    xf86CrtcSetSizeRange(scrn, 64, 64, NULL_MAX_WIDTH, NULL_MAX_HEIGHT);
    if (!xf86InitialConfiguration(scrn, TRUE) ||
        !xf86CrtcScreenInit(screen) || !xf86SetDesiredModes(scrn))
        return FALSE;

    int lines = scrn->videoRam * 1024 /
        (scrn->displayWidth * (scrn->bitsPerPixel >> 3));
    BoxRec area;

    area.x1 = 0;
    area.y1 = 0;
    area.x2 = scrn->displayWidth;
    area.y2 = lines;
    xf86InitFBManager(screen, &area);
    xf86SetBackingStore(screen);
    xf86SetSilkenMouse(screen);
    miDCInitialize(screen, xf86GetPointerScreenFuncs());

    if (!priv->sw_cursor && !null_cursor_init(screen))
        return FALSE;
    if (!miCreateDefColormap(screen))
        return FALSE;
    if (!xf86HandleColormaps(screen, 1024, scrn->rgbBits, null_load_palette,
                             NULL, CMAP_PALETTED_TRUECOLOR |
                             CMAP_RELOAD_ON_MODE_SWITCH))
        return FALSE;

    priv->close_screen = screen->CloseScreen;
    screen->CloseScreen = null_close_screen;
    priv->create_window = screen->CreateWindow;
    screen->CreateWindow = null_create_window;
    screen->SaveScreen = null_save_screen;
    return TRUE;
}

static Bool null_close_screen(ScreenPtr screen)
{
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
    NullPtr priv = NULL_PRIVATE(scrn);
    PixmapPtr pixmap = screen->GetScreenPixmap(screen);

    if (pixmap)
        free(pixmap->devPrivate.ptr);
    if (priv->cursor_info)
        xf86DestroyCursorInfoRec(priv->cursor_info);
    scrn->vtSema = FALSE;
    screen->CloseScreen = priv->close_screen;
    return (*screen->CloseScreen)(screen);
}

static Bool null_enter_vt(ScrnInfoPtr scrn)
{
    return TRUE;
}

static void null_leave_vt(ScrnInfoPtr scrn)
{
}

static void null_free_screen(ScrnInfoPtr scrn)
{
    NullPtr priv = NULL_PRIVATE(scrn);
    if (priv && priv->options)
        free(priv->options);
    free(priv);
    scrn->driverPrivate = NULL;
}

static Bool null_save_screen(ScreenPtr screen, int mode)
{
    return TRUE;
}

static Bool null_switch_mode(ScrnInfoPtr scrn,
                             DisplayModePtr mode)
{
    return TRUE;
}

static void null_adjust_frame(ScrnInfoPtr scrn, int x, int y)
{
}

static ModeStatus null_valid_mode(ScrnInfoPtr scrn,
                                  DisplayModePtr mode,
                                  Bool verbose,
                                  int flags)
{
    return MODE_OK;
}
