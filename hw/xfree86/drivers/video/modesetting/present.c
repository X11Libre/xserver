/*
 * Copyright © 2014 Intel Corporation
 *
 * Permission to use, copy, modify, distribute, and sell this software and its
 * documentation for any purpose is hereby granted without fee, provided that
 * the above copyright notice appear in all copies and that both that copyright
 * notice and this permission notice appear in supporting documentation, and
 * that the name of the copyright holders not be used in advertising or
 * publicity pertaining to distribution of the software without specific,
 * written prior permission.  The copyright holders make no representations
 * about the suitability of this software for any purpose.  It is provided "as
 * is" without express or implied warranty.
 *
 * THE COPYRIGHT HOLDERS DISCLAIM ALL WARRANTIES WITH REGARD TO THIS SOFTWARE,
 * INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS, IN NO
 * EVENT SHALL THE COPYRIGHT HOLDERS BE LIABLE FOR ANY SPECIAL, INDIRECT OR
 * CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE,
 * DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER
 * TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE
 * OF THIS SOFTWARE.
 */

#include "dix-config.h"

#include <stdbool.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>

#include "include/present.h"

#include <xf86.h>
#include <xf86Crtc.h>
#include <xf86drm.h>
#include <xf86str.h>

#include "driver.h"
#include "drmmode_bo.h"
#include "drmmode_display.h"

#if 0
#define DebugPresent(x) ErrorF x
#else
#define DebugPresent(x)
#endif

struct ms_present_vblank_event {
    uint64_t        event_id;
    uint32_t        old_fb_id;
    ScreenPtr       screen;
    bool            unflip;
};

static RRCrtcPtr
ms_present_get_crtc(WindowPtr window)
{
    return ms_randr_crtc_covering_drawable(&window->drawable);
}

static int
ms_present_get_ust_msc(RRCrtcPtr crtc, CARD64 *ust, CARD64 *msc)
{
    xf86CrtcPtr xf86_crtc = crtc->devPrivate;

    return ms_get_crtc_ust_msc(xf86_crtc, ust, msc);
}

/*
 * Changes the variable refresh state for every CRTC on the screen.
 */
void
ms_present_set_screen_vrr(ScrnInfoPtr scrn, Bool vrr_enabled)
{
    xf86CrtcConfigPtr config = XF86_CRTC_CONFIG_PTR(scrn);
    xf86CrtcPtr crtc;
    int i;

    for (i = 0; i < config->num_crtc; i++) {
        crtc = config->crtc[i];
        drmmode_crtc_set_vrr(crtc, vrr_enabled);
    }
}

/*
 * Called when the queued vblank event has occurred
 */
static void
ms_present_vblank_handler(uint64_t msc, uint64_t usec, void *data)
{
    struct ms_present_vblank_event *event = data;

    DebugPresent(("\t\tmh %lld msc %llu\n",
                 (long long) event->event_id, (long long) msc));

    present_event_notify(event->event_id, usec, msc);
    free(event);
}

/*
 * Called when the queued vblank is aborted
 */
static void
ms_present_vblank_abort(void *data)
{
    struct ms_present_vblank_event *event = data;

    DebugPresent(("\t\tma %lld\n", (long long) event->event_id));

    free(event);
}

/*
 * Queue an event to report back to the Present extension when the specified
 * MSC has past
 */
static int
ms_present_queue_vblank(RRCrtcPtr crtc,
                        uint64_t event_id,
                        uint64_t msc)
{
    xf86CrtcPtr xf86_crtc = crtc->devPrivate;
    struct ms_present_vblank_event *event;
    uint32_t seq;

    event = calloc(1, sizeof(struct ms_present_vblank_event));
    if (!event)
        return BadAlloc;
    event->event_id = event_id;
    seq = ms_drm_queue_alloc(xf86_crtc, event,
                             ms_present_vblank_handler,
                             ms_present_vblank_abort);
    if (!seq) {
        free(event);
        return BadAlloc;
    }

    if (!ms_queue_vblank(xf86_crtc, MS_QUEUE_ABSOLUTE, msc, NULL, seq))
        return BadAlloc;

    DebugPresent(("\t\tmq %lld seq %u msc %llu\n",
                 (long long) event_id, seq, (long long) msc));
    return Success;
}

static Bool
ms_present_event_match(void *data, void *match_data)
{
    struct ms_present_vblank_event *event = data;
    uint64_t *match = match_data;

    return *match == event->event_id;
}

/*
 * Remove a pending vblank event from the DRM queue so that it is not reported
 * to the extension
 */
static void
ms_present_abort_vblank(RRCrtcPtr crtc, uint64_t event_id, uint64_t msc)
{
    ScreenPtr screen = crtc->pScreen;
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
#ifdef GLAMOR
    xf86CrtcPtr xf86_crtc = crtc->devPrivate;

    /* Check if this is a fake flip routed through TearFree and abort it */
    if (ms_tearfree_dri_abort(xf86_crtc, ms_present_event_match, &event_id))
        return;
#endif

    ms_drm_abort(scrn, ms_present_event_match, &event_id);
}

/*
 * Flush our batch buffer when requested by the Present extension.
 */
static void
ms_present_flush(WindowPtr window)
{
#ifdef GLAMOR
    ScreenPtr screen = window->drawable.pScreen;
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
    modesettingPtr ms = modesettingPTR(scrn);

    if (ms->drmmode.glamor)
        ms->glamor.block_handler(screen);
#endif
}

#ifdef GLAMOR
/*
 * Flush rendering for an explicitly synchronized copy. Returns a sync_file
 * fd that signals when it completes, or -1 once it has completed.
 */
static int
ms_present_flush_fenced(WindowPtr window)
{
    ScreenPtr screen = window->drawable.pScreen;
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
    modesettingPtr ms = modesettingPTR(scrn);
    int fd = -1;

    if (!ms->drmmode.glamor)
        return -1;

    if (ms->glamor.egl_flush_fence_fd)
        fd = ms->glamor.egl_flush_fence_fd(screen);
    if (fd < 0)
        glamor_finish(screen);

    return fd;
}
#endif

#ifdef GLAMOR

/**
 * Callback for the DRM event queue when a flip has completed on all pipes
 *
 * Notify the extension code
 */
static void
ms_present_flip_handler(modesettingPtr ms, uint64_t msc,
                        uint64_t ust, void *data)
{
    struct ms_present_vblank_event *event = data;

    DebugPresent(("\t\tms:fc %lld msc %llu ust %llu\n",
                  (long long) event->event_id,
                  (long long) msc, (long long) ust));

    if (event->unflip)
        ms->drmmode.present_flipping = FALSE;

    ms_present_vblank_handler(msc, ust, event);
}

/*
 * Restore the normal framebuffer after an unflip submission was rejected.
 */
static void
ms_present_unflip_fallback(ScreenPtr screen, uint64_t event_id,
                            uint32_t old_fb_id)
{
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
    modesettingPtr ms = modesettingPTR(scrn);
    xf86CrtcConfigPtr config = XF86_CRTC_CONFIG_PTR(scrn);
    uint32_t target_fb_id = ms->drmmode.fb_id;
    int i;

    ms->drmmode.present_flipping = FALSE;

    for (i = 0; i < config->num_crtc; i++) {
        xf86CrtcPtr crtc = config->crtc[i];
        drmmode_crtc_private_ptr drmmode_crtc = crtc->driver_private;

        if (!crtc->enabled) {
            continue;
        }

        if (drmmode_crtc->drmmode->fb_id) {
            ms_drm_retire_fb(ms_ent_priv(scrn), drmmode_crtc->drmmode->fb_id);
            drmmode_crtc->drmmode->fb_id = 0;
        }

        if (drmmode_crtc->dpms_mode == DPMSModeOn) {
            crtc->funcs->set_mode_major(crtc, &crtc->mode, crtc->rotation,
                                        crtc->x, crtc->y);
        } else {
            drmmode_crtc->need_modeset = TRUE;
        }
    }

    if (old_fb_id && old_fb_id != target_fb_id) {
        ms_drm_retire_fb(ms_ent_priv(scrn), old_fb_id);
    }

    present_event_notify(event_id, 0, 0);
}

/*
 * Callback for the DRM queue abort code. A flip has been aborted.
 */
static void
ms_present_flip_abort(modesettingPtr ms, void *data)
{
    struct ms_present_vblank_event *event = data;

    DebugPresent(("\t\tms:fa %lld\n", (long long) event->event_id));

    if (event->unflip && !ms->closing) {
        ScrnInfoPtr scrn = xf86ScreenToScrn(event->screen);
        modesettingEntPtr ms_ent = ms_ent_priv(scrn);

        if (!scrn->vtSema || !ms_ent->has_drm_master ||
            !xorg_list_is_empty(&ms_ent->pending_flips)) {
            ms->pending_unflip_event_id = event->event_id;
            ms->pending_unflip_old_fb_id = event->old_fb_id;
            ms->pending_unflip_fallback = true;
        } else {
            ms_present_unflip_fallback(event->screen, event->event_id,
                                       event->old_fb_id);
        }
    }

    free(event);
}

/*
 * Test to see if page flipping is possible on the target crtc
 *
 * We ignore sw-cursors when *disabling* flipping, we may very well be
 * returning to scanning out the normal framebuffer *because* we just
 * switched to sw-cursor mode and check_flip just failed because of that.
 */
static Bool
ms_present_check_unflip(RRCrtcPtr crtc,
                        WindowPtr window,
                        PixmapPtr pixmap,
                        Bool sync_flip,
                        PresentFlipReason *reason)
{
    ScreenPtr screen = window->drawable.pScreen;
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
    modesettingPtr ms = modesettingPTR(scrn);
    xf86CrtcConfigPtr config = XF86_CRTC_CONFIG_PTR(scrn);
    int num_crtcs_on = 0;
    int i;
    struct gbm_bo *gbm;

    if (!ms->drmmode.pageflip)
        return FALSE;

    if (ms->drmmode.dri2_flipping || ms->drmmode.pageflip_pending)
        return FALSE;

    if (!scrn->vtSema || !ms_ent_priv(scrn)->has_drm_master) {
        return FALSE;
    }

    for (i = 0; i < config->num_crtc; i++) {
        drmmode_crtc_private_ptr drmmode_crtc = config->crtc[i]->driver_private;

        /* Don't do pageflipping if CRTCs are rotated. */
        if (drmmode_crtc->rotate_bo)
            return FALSE;

        if (xf86_crtc_on(config->crtc[i]))
            num_crtcs_on++;
    }

    /* We can't do pageflipping if all the CRTCs are off. */
    if (num_crtcs_on == 0)
        return FALSE;

    /*
     * Check stride, can't change that reliably on flip on some drivers, unless
     * the kms driver is atomic_modeset_capable.
     */
    if (!ms->atomic_modeset_capable &&
        pixmap->devKind != drmmode_bo_get_stride(ms->drmmode.front_bo))
        return FALSE;

    if (!ms->drmmode.glamor)
        return FALSE;

#ifdef GBM_BO_WITH_MODIFIERS
    /* Check if buffer format/modifier is supported by all active CRTCs */
    gbm = ms->glamor.gbm_bo_from_pixmap(screen, pixmap);
    if (gbm) {
        uint32_t format;
        uint64_t modifier;

        format = gbm_bo_get_format(gbm);
        modifier = gbm_bo_get_modifier(gbm);
        gbm_bo_destroy(gbm);

        if (!drmmode_is_format_supported(scrn, format, modifier, !sync_flip)) {
            if (reason)
                *reason = PRESENT_FLIP_REASON_BUFFER_FORMAT;
            return FALSE;
        }
    }
#endif

    /* Make sure there's a bo we can get to */
    /* XXX: actually do this.  also...is it sufficient?
     * if (!glamor_get_pixmap_private(pixmap))
     *     return FALSE;
     */

    return TRUE;
}

static Bool
ms_present_check_flip(RRCrtcPtr crtc,
                      WindowPtr window,
                      PixmapPtr pixmap,
                      Bool sync_flip,
                      PresentFlipReason *reason)
{
    ScreenPtr screen = window->drawable.pScreen;
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
    modesettingPtr ms = modesettingPTR(scrn);
    bool async_flip = !sync_flip;

    if (reason)
        *reason = PRESENT_FLIP_REASON_UNKNOWN;

    if (ms->drmmode.sprites_visible > 0)
        goto no_flip;

    if (ms->drmmode.pending_modeset)
        goto no_flip;

    /**
     * Does the window match the pixmap exactly?
     *
     * We need to check here too, despite also
     * checking in the generic present check_flip,
     * because we need to be able to give info
     * about tearfree, even if we can't flip.
     *
     * See: https://github.com/X11Libre/xserver/issues/1812
     * See: https://github.com/X11Libre/xserver/issues/1754
     */
    if (window->drawable.x != 0 || window->drawable.y != 0 ||
        window->drawable.x != pixmap->screen_x || window->drawable.y != pixmap->screen_y ||
        window->drawable.width != pixmap->drawable.width ||
        window->drawable.height != pixmap->drawable.height) {
        goto no_flip;
    }

    if (!ms_present_check_unflip(crtc, window, pixmap, sync_flip, reason)) {
        if (reason && *reason == PRESENT_FLIP_REASON_BUFFER_FORMAT)
            ms_window_update_async_flip(window, async_flip);
        goto no_flip;
    }

    ms_window_update_async_flip(window, async_flip);

    /*
     * Force a format renegotiation when switching between sync and async,
     * otherwise we may end up with a working but suboptimal modifier.
     */
    if (reason && async_flip != ms_window_has_async_flip_modifiers(window)) {
        *reason = PRESENT_FLIP_REASON_BUFFER_FORMAT;
        goto no_flip;
    }

    ms->flip_window = window;

    return TRUE;

no_flip:
    /* Export some info about TearFree if Present can't flip anyway */
    if (reason && *reason == PRESENT_FLIP_REASON_UNKNOWN) {
        xf86CrtcPtr xf86_crtc = crtc->devPrivate;
        drmmode_crtc_private_ptr drmmode_crtc = xf86_crtc->driver_private;
        drmmode_tearfree_ptr trf = &drmmode_crtc->tearfree;

        if (ms_tearfree_is_active_on_crtc(xf86_crtc)) {
            if (trf->flip_seq)
                /* The driver has a TearFree flip pending */
                *reason = PRESENT_FLIP_REASON_DRIVER_TEARFREE_FLIPPING;
            else
                /* The driver uses TearFree flips and there's no flip pending */
                *reason = PRESENT_FLIP_REASON_DRIVER_TEARFREE;
        }
    }
    return FALSE;
}

/*
 * Queue a flip on 'crtc' to 'pixmap' at 'target_msc'. If 'sync_flip' is true,
 * then wait for vblank. Otherwise, flip immediately
 */
static Bool
ms_present_flip(RRCrtcPtr crtc,
                uint64_t event_id,
                uint64_t target_msc,
                PixmapPtr pixmap,
                Bool sync_flip)
{
    ScreenPtr screen = crtc->pScreen;
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
    modesettingPtr ms = modesettingPTR(scrn);
    xf86CrtcPtr xf86_crtc = crtc->devPrivate;
    bool ret;
    struct ms_present_vblank_event *event;

    if (ms->drmmode.pageflip_pending)
        return FALSE;

    /* A NULL pixmap means this is a fake flip to be routed through TearFree */
    if (pixmap &&
        !ms_present_check_flip(crtc, ms->flip_window, pixmap, sync_flip, NULL))
        return FALSE;

    event = calloc(1, sizeof(struct ms_present_vblank_event));
    if (!event)
        return FALSE;

    DebugPresent(("\t\tms:pf %lld msc %llu\n",
                  (long long) event_id, (long long) target_msc));

    event->event_id = event_id;
    event->unflip = FALSE;

    /* Register the fake flip (indicated by a NULL pixmap) with TearFree */
    if (!pixmap)
        return ms_do_pageflip(screen, NULL, event, xf86_crtc, FALSE,
                              ms_present_flip_handler, ms_present_flip_abort,
                              "Present-TearFree-flip", FALSE, NULL);

    /* A window can only flip if it covers the entire X screen.
     * Only one window can flip at a time.
     *
     * If the window also has the variable refresh property then
     * variable refresh supported can be enabled on every CRTC.
     */
    if (ms->vrr_support && ms->is_connector_vrr_capable &&
          ms_window_has_variable_refresh(ms, ms->flip_window)) {
        ms_present_set_screen_vrr(scrn, TRUE);
    }

    ret = ms_do_pageflip(screen, pixmap, event, xf86_crtc, !sync_flip,
                         ms_present_flip_handler, ms_present_flip_abort,
                         "Present-flip", TRUE, NULL);
    if (ret)
        ms->drmmode.present_flipping = TRUE;

    return ret;
}

/*
 * Complete an unflip after all accepted physical pageflips have settled.
 */
static void ms_present_unflip_continue(ScreenPtr screen, uint64_t event_id)
{
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
    modesettingPtr ms = modesettingPTR(scrn);
    PixmapPtr pixmap = screen->GetScreenPixmap(screen);
    uint32_t old_fb_id = ms->drmmode.fb_id;

    ms_present_set_screen_vrr(scrn, FALSE);

    if (ms_present_check_unflip(NULL, screen->root, pixmap, TRUE, NULL)) {
        struct ms_present_vblank_event *event;
        bool deferred = false;

        event = calloc(1, sizeof(struct ms_present_vblank_event));
        if (!event) {
            ms_present_unflip_fallback(screen, event_id, old_fb_id);
            return;
        }

        event->event_id = event_id;
        event->old_fb_id = old_fb_id;
        event->screen = screen;
        event->unflip = TRUE;

        if (ms_do_pageflip(screen, pixmap, event, NULL, FALSE,
                           ms_present_flip_handler, ms_present_flip_abort,
                           "Present-unflip", FALSE, &deferred)) {
            return;
        }

        if (deferred) {
            return;
        }
    }

    ms_present_unflip_fallback(screen, event_id, old_fb_id);
}

/*
 * Queue a flip back to the normal frame buffer. If an accepted physical
 * pageflip cannot yet be drained, retain the Present event ID and retry from
 * the BlockHandler rather than leaving Present permanently wedged.
 */
static void ms_present_unflip(ScreenPtr screen, uint64_t event_id)
{
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
    modesettingPtr ms = modesettingPTR(scrn);

    if (ms->closing) {
        return;
    }

    if (!scrn->vtSema || !ms_ent_priv(scrn)->has_drm_master ||
        !ms_drain_drm_pageflips_nonblock(screen)) {
        ms->pending_unflip_event_id = event_id;
        ms->pending_unflip_old_fb_id = 0;
        ms->pending_unflip_fallback = false;
        if (!scrn->vtSema) {
            DebugPresent(("deferring Present unflip until VT is active\n"));
        } else if (!ms_ent_priv(scrn)->has_drm_master) {
            xf86DrvMsg(scrn->scrnIndex, X_WARNING,
                       "DRM master unavailable; deferring Present unflip\n");
        } else {
            xf86DrvMsg(scrn->scrnIndex, X_WARNING,
                       "DRM pageflips pending; deferring Present unflip\n");
        }
        return;
    }

    ms_present_unflip_continue(screen, event_id);
}

void ms_present_retry_unflip(ScreenPtr screen)
{
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
    modesettingPtr ms = modesettingPTR(scrn);
    uint64_t event_id = ms->pending_unflip_event_id;
    uint32_t old_fb_id = ms->pending_unflip_old_fb_id;
    bool fallback = ms->pending_unflip_fallback;

    if (!event_id || ms->closing || !scrn->vtSema ||
        !ms_ent_priv(scrn)->has_drm_master ||
        !ms_drain_drm_pageflips_nonblock(screen)) {
        return;
    }

    ms->pending_unflip_event_id = 0;
    ms->pending_unflip_old_fb_id = 0;
    ms->pending_unflip_fallback = false;

    if (fallback) {
        ms_present_unflip_fallback(screen, event_id, old_fb_id);
    } else {
        ms_present_unflip_continue(screen, event_id);
    }
}
#endif

static const present_screen_info_rec ms_present_screen_info = {
    .version = PRESENT_SCREEN_INFO_VERSION,

    .get_crtc = ms_present_get_crtc,
    .get_ust_msc = ms_present_get_ust_msc,
    .queue_vblank = ms_present_queue_vblank,
    .abort_vblank = ms_present_abort_vblank,
    .flush = ms_present_flush,

    .capabilities = PresentCapabilityNone,
#ifdef GLAMOR
    .check_flip = NULL,
    .check_flip2 = ms_present_check_flip,
    .flip = ms_present_flip,
    .unflip = ms_present_unflip,
#endif
};

Bool
ms_present_screen_init(ScreenPtr screen)
{
    present_screen_info_rec info = ms_present_screen_info;
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
    modesettingPtr ms = modesettingPTR(scrn);
    uint64_t value;
    int ret;

    ret = drmGetCap(ms->fd, ms->atomic_modeset ?
                            DRM_CAP_ATOMIC_ASYNC_PAGE_FLIP :
                            DRM_CAP_ASYNC_PAGE_FLIP, &value);
    if (ret == 0 && value == 1) {
        info.capabilities |= PresentCapabilityAsync;
        ms->drmmode.can_async_flip = TRUE;
        xf86DrvMsg(screen->myNum, X_INFO, "Async flip capable\n");
    }

#if defined(GLAMOR) && defined(DRI3)
    {
        const char *reason = NULL;

        if (!ms->drmmode.glamor)
            reason = "no glamor";
        else if (!ms->glamor.egl_flush_fence_fd || !ms->glamor.egl_syncobj_supported)
            reason = "glamor too old";
        else if (!ms->glamor.egl_syncobj_supported(screen))
            reason = "no DRI3 sync objects";

        if (reason) {
            xf86DrvMsg(scrn->scrnIndex, X_INFO,
                       "Present explicit sync: disabled (%s)\n", reason);
        } else {
            info.capabilities |= PresentCapabilitySyncobj;
            xf86DrvMsg(scrn->scrnIndex, X_INFO, "Present explicit sync: enabled\n");
        }
    }
#endif

    if (!present_screen_init(screen, &info))
        return FALSE;

#ifdef GLAMOR
    present_screen_set_flush_fenced(screen, ms_present_flush_fenced);
#endif

    return TRUE;
}
