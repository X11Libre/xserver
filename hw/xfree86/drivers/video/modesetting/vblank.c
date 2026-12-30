/*
 * Copyright © 2013 Keith Packard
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

/** @file vblank.c
 *
 * Support for tracking the DRM's vblank events.
 */

#include "dix-config.h"

#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <unistd.h>

#include <xf86.h>
#include <xf86Crtc.h>
#include "driver.h"
#include "pageflip_state.h"
#include "drmmode_display.h"

/**
 * Tracking for outstanding events queued to the kernel.
 *
 * Each list entry is a struct ms_drm_queue, which has a uint32_t
 * value generated from drm_seq that identifies the event and a
 * reference back to the crtc/screen associated with the event.  It's
 * done this way rather than in the screen because we want to be able
 * to drain the list of event handlers that should be called at server
 * regen time, even though we don't close the drm fd and have no way
 * to actually drain the kernel events.
 */
struct ms_drm_pending_flip {
    struct xorg_list list;
    uint32_t seq;
    uint32_t crtc_id;
    uint32_t old_fb_id;
    uint32_t fb_id;
    uint64_t stream_id;
    bool retire_old_fb;
    bool accepted;
    bool shared_pixmap;
};

struct ms_drm_current_scanout {
    struct xorg_list list;
    uint32_t crtc_id;
    uint32_t fb_id;
    bool valid;
};

static struct xorg_list ms_drm_entities;
static bool ms_drm_entities_initialized;
static struct xorg_list ms_drm_queue;
static bool ms_drm_queue_initialized;
static x_server_generation_t ms_drm_queue_generation;
static uint32_t ms_drm_seq;

static void ms_drm_abort_one(struct ms_drm_queue *q);

/* Entity records outlive individual Screens; index them independently of
 * the generation-scoped logical DRM queue. */
void ms_drm_entity_register(modesettingEntPtr entity)
{
    if (!ms_drm_entities_initialized) {
        xorg_list_init(&ms_drm_entities);
        ms_drm_entities_initialized = true;
    }

    if (!entity->entity_registered) {
        xorg_list_append(&entity->entity_list, &ms_drm_entities);
        entity->entity_registered = true;
    }
}

static void ms_drm_entity_invalidate_scanout(modesettingEntPtr entity);

/*
 * A final DRM fd close destroys the kernel event stream and its FB
 * registrations. Unlike a passed-fd detach, no physical completion can
 * arrive later, so discard all entity-owned records for that stream.
 */
static void ms_drm_entity_clear_physical_state(modesettingEntPtr entity)
{
    struct ms_drm_pending_flip *physical, *physical_tmp;
    struct ms_drm_current_scanout *scanout, *scanout_tmp;

    xorg_list_for_each_entry_safe(physical, physical_tmp,
                                  &entity->pending_flips, list) {
        xorg_list_del(&physical->list);
        free(physical);
    }

    xorg_list_for_each_entry_safe(scanout, scanout_tmp,
                                  &entity->current_scanout, list) {
        xorg_list_del(&scanout->list);
        free(scanout);
    }

    ms_drm_forget_retired_fbs(entity);
}

void ms_drm_entity_fd_open(modesettingEntPtr entity, int fd)
{
    struct ms_pageflip_stream_open_result stream;

    stream = ms_pageflip_stream_after_fd_open(entity->drm_stream_id,
                                              entity->drm_stream_fd, fd);
    entity->drm_stream_id = stream.stream_id;
    if (stream.changed) {
        ms_drm_entity_invalidate_scanout(entity);
    }

    entity->drm_stream_fd = fd;
}

void ms_drm_entity_fd_closed(modesettingEntPtr entity)
{
    entity->drm_stream_id =
        ms_pageflip_stream_id_after_fd_close(entity->drm_stream_id, false);
    entity->drm_stream_fd = -1;
    entity->has_drm_master = false;
    ms_drm_entity_clear_physical_state(entity);
}

/* The inherited -masterfd keeps the underlying DRM file and event queue alive. */
void ms_drm_entity_fd_detached(modesettingEntPtr entity)
{
    entity->drm_stream_id =
        ms_pageflip_stream_id_after_fd_close(entity->drm_stream_id, true);
    entity->drm_stream_fd = -1;
    ms_drm_entity_invalidate_scanout(entity);
}

static void ms_drm_entity_invalidate_scanout(modesettingEntPtr entity)
{
    struct ms_drm_current_scanout *scanout;

    xorg_list_for_each_entry(scanout, &entity->current_scanout, list) {
        scanout->valid = false;
    }
}

/* A borrowed server FD remains open, but scanout may change while detached. */
void ms_drm_entity_fd_borrowed_detached(modesettingEntPtr entity)
{
    ms_drm_entity_invalidate_scanout(entity);
}

static struct ms_drm_current_scanout * ms_drm_entity_find_crtc(modesettingEntPtr entity, uint32_t crtc_id)
{
    struct ms_drm_current_scanout *scanout;

    xorg_list_for_each_entry(scanout, &entity->current_scanout, list) {
        if (scanout->crtc_id == crtc_id) {
            return scanout;
        }
    }

    return NULL;
}

static void ms_drm_entity_invalidate_crtc(modesettingEntPtr entity, uint32_t crtc_id)
{
    struct ms_drm_current_scanout *scanout;

    scanout = ms_drm_entity_find_crtc(entity, crtc_id);
    if (scanout) {
        scanout->valid = false;
    }
}

static bool ms_drm_entity_set_current_fb(modesettingEntPtr entity, uint32_t crtc_id,
                             uint32_t fb_id)
{
    struct ms_drm_current_scanout *scanout;

    scanout = ms_drm_entity_find_crtc(entity, crtc_id);
    if (!scanout) {
        scanout = calloc(1, sizeof(*scanout));
        if (!scanout) {
            return false;
        }

        scanout->crtc_id = crtc_id;
        xorg_list_append(&scanout->list, &entity->current_scanout);
    }

    scanout->fb_id = fb_id;
    scanout->valid = true;
    return true;
}

bool ms_drm_entity_crtc_uses_fb(modesettingEntPtr entity, uint32_t fb_id)
{
    struct ms_drm_current_scanout *scanout;

    if (!fb_id) {
        return false;
    }

    xorg_list_for_each_entry(scanout, &entity->current_scanout, list) {
        if (ms_pageflip_scanout_uses_fb(scanout->valid, scanout->fb_id,
                                        fb_id)) {
            return true;
        }
    }

    return false;
}

/* Called after stream attach and synchronous modeset/disable completion. */
void ms_drm_entity_refresh_scanout(modesettingEntPtr entity)
{
    drmModeResPtr resources;
    int i;

    if (entity->fd_ref <= 0) {
        return;
    }

    resources = drmModeGetResources(entity->fd);
    if (!resources) {
        return;
    }

    ms_drm_entity_invalidate_scanout(entity);

    for (i = 0; i < resources->count_crtcs; i++) {
        drmModeCrtcPtr crtc = drmModeGetCrtc(entity->fd, resources->crtcs[i]);

        if (!crtc) {
            continue;
        }

        if (!ms_drm_entity_set_current_fb(entity, resources->crtcs[i],
                                          crtc->mode_valid ? crtc->buffer_id : 0)) {
            xf86Msg(X_WARNING,
                    "modesetting: unable to cache scanout for CRTC %u; "
                    "retirement will use live DRM queries\n",
                    resources->crtcs[i]);
        }
        drmModeFreeCrtc(crtc);
    }

    drmModeFreeResources(resources);
}

static struct ms_drm_pending_flip * ms_drm_entity_find_pending_flip(modesettingEntPtr entity, uint32_t seq)
{
    struct ms_drm_pending_flip *physical;

    xorg_list_for_each_entry(physical, &entity->pending_flips, list) {
        if (ms_pageflip_event_matches(physical->stream_id,
                                      physical->seq,
                                      entity->drm_stream_id, seq)) {
            return physical;
        }
    }

    return NULL;
}

static modesettingEntPtr ms_drm_entity_for_event(int fd, uint32_t seq)
{
    modesettingEntPtr entity;
    struct ms_drm_queue *q;

    if (!ms_drm_entities_initialized) {
        return NULL;
    }

    xorg_list_for_each_entry(entity, &ms_drm_entities, entity_list) {
        if (entity->fd_ref <= 0 || entity->fd != fd) {
            continue;
        }

        if (ms_drm_entity_find_pending_flip(entity, seq)) {
            return entity;
        }

        if (ms_drm_queue_initialized) {
            xorg_list_for_each_entry(q, &ms_drm_queue, list) {
                if (q->entity == entity && q->seq == seq) {
                    return entity;
                }
            }
        }
    }

    return NULL;
}

static void ms_drm_entity_cancel_pageflip(modesettingEntPtr entity, uint32_t seq)
{
    struct ms_drm_pending_flip *physical;

    physical = ms_drm_entity_find_pending_flip(entity, seq);
    if (!physical || physical->accepted) {
        return;
    }

    xorg_list_del(&physical->list);
    free(physical);
}


/* The logical queue is scoped to one server generation. Physical
 * submissions live in the entity ledger and do not need queue records kept. */
static void ms_drm_queue_init(void)
{
    struct xorg_list old_queue;
    struct ms_drm_queue *q, *tmp;

    if (ms_drm_queue_initialized) {
        if (ms_drm_queue_generation == serverGeneration) {
            return;
        }

        xorg_list_init(&old_queue);
        xorg_list_for_each_entry_safe(q, tmp, &ms_drm_queue, list) {
            xorg_list_del(&q->list);
            xorg_list_append(&q->list, &old_queue);
        }
        ms_drm_queue_generation = serverGeneration;

        xorg_list_for_each_entry_safe(q, tmp, &old_queue, list) {
            if (q->kernel_queued) {
                if (!q->aborted) {
                    ms_drm_abort_one(q);
                }
                xorg_list_del(&q->list);
                free(q);
            } else {
                ms_drm_abort_one(q);
            }
        }
        return;
    }

    xorg_list_init(&ms_drm_queue);
    ms_drm_queue_initialized = true;
    ms_drm_queue_generation = serverGeneration;
}

static void box_intersect(BoxPtr dest, BoxPtr a, BoxPtr b)
{
    dest->x1 = a->x1 > b->x1 ? a->x1 : b->x1;
    dest->x2 = a->x2 < b->x2 ? a->x2 : b->x2;
    if (dest->x1 >= dest->x2) {
        dest->x1 = dest->x2 = dest->y1 = dest->y2 = 0;
        return;
    }

    dest->y1 = a->y1 > b->y1 ? a->y1 : b->y1;
    dest->y2 = a->y2 < b->y2 ? a->y2 : b->y2;
    if (dest->y1 >= dest->y2)
        dest->x1 = dest->x2 = dest->y1 = dest->y2 = 0;
}

static void rr_crtc_box(RRCrtcPtr crtc, BoxPtr crtc_box)
{
    if (crtc->mode) {
        crtc_box->x1 = crtc->x;
        crtc_box->y1 = crtc->y;
        switch (crtc->rotation) {
            case RR_Rotate_0:
            case RR_Rotate_180:
            default:
                crtc_box->x2 = crtc->x + crtc->mode->mode.width;
                crtc_box->y2 = crtc->y + crtc->mode->mode.height;
                break;
            case RR_Rotate_90:
            case RR_Rotate_270:
                crtc_box->x2 = crtc->x + crtc->mode->mode.height;
                crtc_box->y2 = crtc->y + crtc->mode->mode.width;
                break;
        }
    } else
        crtc_box->x1 = crtc_box->x2 = crtc_box->y1 = crtc_box->y2 = 0;
}

static int box_area(BoxPtr box)
{
    return (int)(box->x2 - box->x1) * (int)(box->y2 - box->y1);
}

static Bool rr_crtc_on(RRCrtcPtr crtc, Bool crtc_is_xf86_hint)
{
    if (!crtc) {
        return FALSE;
    }
    if (crtc_is_xf86_hint && crtc->devPrivate) {
         return xf86_crtc_on(crtc->devPrivate);
    } else {
        return !!crtc->mode;
    }
}

Bool
xf86_crtc_on(xf86CrtcPtr crtc)
{
    drmmode_crtc_private_ptr drmmode_crtc = crtc->driver_private;

    return crtc->enabled && drmmode_crtc->dpms_mode == DPMSModeOn;
}


/*
 * Return the crtc covering 'box'. If two crtcs cover a portion of
 * 'box', then prefer the crtc with greater coverage.
 */
static RRCrtcPtr
rr_crtc_covering_box(ScreenPtr pScreen, BoxPtr box, Bool screen_is_xf86_hint)
{
    rrScrPrivPtr pScrPriv;
    RROutputPtr primary_output;
    RRCrtcPtr crtc, best_crtc, primary_crtc;
    int coverage, best_coverage;
    int c;
    BoxRec crtc_box, cover_box;

    best_crtc = NULL;
    best_coverage = 0;

    if (!dixPrivateKeyRegistered(rrPrivKey))
        return NULL;

    pScrPriv = rrGetScrPriv(pScreen);

    if (!pScrPriv)
        return NULL;

    primary_crtc = NULL;
    primary_output = RRFirstOutput(pScreen);
    if (primary_output)
        primary_crtc = primary_output->crtc;

    for (c = 0; c < pScrPriv->numCrtcs; c++) {
        crtc = pScrPriv->crtcs[c];

        /* If the CRTC is off, treat it as not covering */
        if (!rr_crtc_on(crtc, screen_is_xf86_hint))
            continue;

        rr_crtc_box(crtc, &crtc_box);
        box_intersect(&cover_box, &crtc_box, box);
        coverage = box_area(&cover_box);
        if ((coverage > best_coverage) ||
            (coverage == best_coverage && crtc == primary_crtc)) {
            best_crtc = crtc;
            best_coverage = coverage;
        }
    }

    return best_crtc;
}

static RRCrtcPtr
rr_crtc_covering_box_on_secondary(ScreenPtr pScreen, BoxPtr box)
{
    if (!pScreen->isGPU) {
        ScreenPtr secondary;
        RRCrtcPtr crtc = NULL;

        xorg_list_for_each_entry(secondary, &pScreen->secondary_list, secondary_head) {
            if (!secondary->is_output_secondary)
                continue;

            crtc = rr_crtc_covering_box(secondary, box, FALSE);
            if (crtc)
                return crtc;
        }
    }

    return NULL;
}

xf86CrtcPtr
ms_dri2_crtc_covering_drawable(DrawablePtr pDraw)
{
    ScreenPtr pScreen = pDraw->pScreen;
    RRCrtcPtr crtc = NULL;
    BoxRec box;

    box.x1 = pDraw->x;
    box.y1 = pDraw->y;
    box.x2 = box.x1 + pDraw->width;
    box.y2 = box.y1 + pDraw->height;

    crtc = rr_crtc_covering_box(pScreen, &box, TRUE);
    if (crtc) {
        return crtc->devPrivate;
    }
    return NULL;
}

RRCrtcPtr
ms_randr_crtc_covering_drawable(DrawablePtr pDraw)
{
    ScreenPtr pScreen = pDraw->pScreen;
    RRCrtcPtr crtc = NULL;
    BoxRec box;

    box.x1 = pDraw->x;
    box.y1 = pDraw->y;
    box.x2 = box.x1 + pDraw->width;
    box.y2 = box.y1 + pDraw->height;

    crtc = rr_crtc_covering_box(pScreen, &box, TRUE);
    if (!crtc) {
        crtc = rr_crtc_covering_box_on_secondary(pScreen, &box);
    }
    return crtc;
}

static Bool
ms_get_kernel_ust_msc(xf86CrtcPtr crtc,
                      uint64_t *msc, uint64_t *ust)
{
    ScreenPtr screen = crtc->randr_crtc->pScreen;
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
    modesettingPtr ms = modesettingPTR(scrn);
    drmmode_crtc_private_ptr drmmode_crtc = crtc->driver_private;
    drmVBlank vbl;
    int ret;

    if (ms->has_queue_sequence || !ms->tried_queue_sequence) {
        uint64_t ns;
        ms->tried_queue_sequence = TRUE;

        ret = drmCrtcGetSequence(ms->fd, drmmode_crtc->mode_crtc->crtc_id,
                                 msc, &ns);
        if (ret != -1 || (errno != ENOTTY && errno != EINVAL)) {
            ms->has_queue_sequence = TRUE;
            if (ret == 0)
                *ust = ns / 1000;
            return ret == 0;
        }
    }
    /* Get current count */
    vbl.request.type = DRM_VBLANK_RELATIVE | drmmode_crtc->vblank_pipe;
    vbl.request.sequence = 0;
    vbl.request.signal = 0;
    ret = drmWaitVBlank(ms->fd, &vbl);
    if (ret) {
        *msc = 0;
        *ust = 0;
        return FALSE;
    } else {
        *msc = vbl.reply.sequence;
        *ust = (CARD64) vbl.reply.tval_sec * 1000000 + vbl.reply.tval_usec;
        return TRUE;
    }
}

static void
ms_drm_set_seq_msc(modesettingEntPtr entity, uint32_t seq, uint64_t msc)
{
    struct ms_drm_queue *q;

    xorg_list_for_each_entry(q, &ms_drm_queue, list) {
        if (q->seq == seq && q->entity == entity &&
            q->event_epoch == entity->event_epoch) {
            q->msc = msc;
            break;
        }
    }
}

static void
ms_drm_set_seq_queued(modesettingEntPtr entity, uint32_t seq, uint64_t msc)
{
    drmmode_crtc_private_ptr drmmode_crtc;
    struct ms_drm_queue *q;

    xorg_list_for_each_entry(q, &ms_drm_queue, list) {
        if (q->seq == seq && q->entity == entity &&
            q->event_epoch == entity->event_epoch) {
            drmmode_crtc = q->crtc->driver_private;
            if (msc < drmmode_crtc->next_msc)
                drmmode_crtc->next_msc = msc;
            q->msc = msc;
            q->kernel_queued = TRUE;
            break;
        }
    }
}

/*
 * Prepare the entity-owned physical record before asking KMS to accept a
 * pageflip. This makes allocation failure synchronous and leaves no accepted
 * submission without a stable completion identity.
 */
bool ms_drm_queue_prepare_pageflip(xf86CrtcPtr crtc, uint32_t seq,
                              uint32_t old_fb_id, uint32_t fb_id,
                              bool retire_old_fb)
{
    modesettingEntPtr entity = ms_ent_priv(crtc->scrn);
    drmmode_crtc_private_ptr drmmode_crtc = crtc->driver_private;
    struct ms_drm_pending_flip *physical;
    struct ms_drm_queue *q;

    if (!drmmode_crtc->mode_crtc) {
        return false;
    }

    xorg_list_for_each_entry(q, &ms_drm_queue, list) {
        if (q->seq == seq && q->entity == entity &&
            q->event_epoch == entity->event_epoch) {
            if (ms_drm_entity_find_pending_flip(entity, seq)) {
                return false;
            }

            physical = calloc(1, sizeof(*physical));
            if (!physical) {
                return false;
            }

            physical->seq = seq;
            physical->crtc_id = drmmode_crtc->mode_crtc->crtc_id;
            physical->old_fb_id = old_fb_id;
            physical->fb_id = fb_id;
            physical->stream_id = entity->drm_stream_id;
            physical->retire_old_fb = retire_old_fb;
            physical->shared_pixmap = q->shared_pixmap;
            xorg_list_append(&physical->list, &entity->pending_flips);
            return true;
        }
    }

    return false;
}

/*
 * Mark a successfully submitted KMS pageflip as kernel-owned. Unlike vblank
 * requests, pageflip submissions do not pass through ms_drm_set_seq_queued().
 */
void ms_drm_queue_mark_kernel_queued(ScrnInfoPtr scrn, uint32_t seq)
{
    modesettingEntPtr entity = ms_ent_priv(scrn);
    struct ms_drm_pending_flip *physical;
    struct ms_drm_queue *q;

    xorg_list_for_each_entry(q, &ms_drm_queue, list) {
        if (q->seq == seq && q->entity == entity &&
            q->event_epoch == entity->event_epoch) {
            q->kernel_queued = TRUE;
            break;
        }
    }

    physical = ms_drm_entity_find_pending_flip(entity, seq);
    if (!physical) {
        return;
    }

    physical->accepted = true;
    if (physical->retire_old_fb) {
        ms_drm_retire_fb(entity, physical->old_fb_id);
    }
}

/**
 * Check whether a queued or accepted KMS submission still targets an FB.
 */
bool ms_drm_entity_has_pending_fb(modesettingEntPtr entity, uint32_t fb_id)
{
    struct ms_drm_pending_flip *physical;

    xorg_list_for_each_entry(physical, &entity->pending_flips, list) {
        if (ms_pageflip_pending_uses_fb(physical->stream_id,
                                          physical->old_fb_id, physical->fb_id,
                                          entity->drm_stream_id, fb_id)) {
            return true;
        }
    }

    return false;
}

/* Read the live CRTC framebuffer after a physical pageflip event. */
static bool ms_drm_query_current_crtc_fb(void *data, uint32_t crtc_id, uint32_t *fb_id)
{
    modesettingEntPtr entity = data;
    drmModeCrtcPtr crtc = drmModeGetCrtc(entity->fd, crtc_id);

    if (!crtc) {
        return false;
    }

    *fb_id = crtc->mode_valid ? crtc->buffer_id : 0;
    drmModeFreeCrtc(crtc);
    return true;
}

/* Consume physical completion without consulting a Screen or logical queue. */
static void ms_drm_entity_complete_physical_flip(modesettingEntPtr entity, uint32_t seq)
{
    struct ms_drm_pending_flip *physical;
    uint32_t current_fb = 0;
    enum ms_pageflip_physical_result result;

    physical = ms_drm_entity_find_pending_flip(entity, seq);
    if (!physical) {
        return;
    }

    result = ms_pageflip_physical_complete(physical->stream_id,
                                           physical->seq,
                                           physical->accepted,
                                           entity->drm_stream_id, seq,
                                           physical->crtc_id,
                                           ms_drm_query_current_crtc_fb,
                                           entity, &current_fb);
    if (result == MS_PAGEFLIP_PHYSICAL_MISMATCH ||
        result == MS_PAGEFLIP_PHYSICAL_NOT_ACCEPTED) {
        return;
    }

    if (result == MS_PAGEFLIP_PHYSICAL_COMPLETED) {
        if (!ms_drm_entity_set_current_fb(entity, physical->crtc_id, current_fb)) {
            xf86Msg(X_WARNING,
                    "modesetting: unable to cache scanout for CRTC %u; "
                    "retirement will use live DRM queries\n",
                    physical->crtc_id);
        }
    } else {
        ms_drm_entity_invalidate_crtc(entity, physical->crtc_id);
    }

    xorg_list_del(&physical->list);
    free(physical);
    ms_drm_retire_fbs(entity);
}


static Bool
ms_queue_coalesce(xf86CrtcPtr crtc, uint32_t seq, uint64_t msc)
{
    drmmode_crtc_private_ptr drmmode_crtc = crtc->driver_private;
    modesettingEntPtr entity = ms_ent_priv(crtc->scrn);

    /* If the next MSC is too late, then this event can't be coalesced */
    if (msc < drmmode_crtc->next_msc)
        return FALSE;

    /* Set the target MSC on this sequence number */
    ms_drm_set_seq_msc(entity, seq, msc);
    return TRUE;
}

static Bool
ms_queue_vblank_internal(xf86CrtcPtr crtc, ms_queue_flag flags,
                         uint64_t msc, uint64_t *msc_queued, uint32_t seq,
                         Bool abort_on_fail)
{
    ScreenPtr screen = crtc->randr_crtc->pScreen;
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
    modesettingPtr ms = modesettingPTR(scrn);
    modesettingEntPtr entity = ms_ent_priv(scrn);
    drmmode_crtc_private_ptr drmmode_crtc = crtc->driver_private;
    drmVBlank vbl;
    int ret;

    /* Try coalescing this event into another to avoid event queue exhaustion */
    if (flags == MS_QUEUE_ABSOLUTE && ms_queue_coalesce(crtc, seq, msc))
        return TRUE;

    for (;;) {
        /* Queue an event at the specified sequence */
        if (ms->has_queue_sequence || !ms->tried_queue_sequence) {
            uint32_t drm_flags = 0;
            uint64_t kernel_queued;

            ms->tried_queue_sequence = TRUE;

            if (flags & MS_QUEUE_RELATIVE)
                drm_flags |= DRM_CRTC_SEQUENCE_RELATIVE;
            if (flags & MS_QUEUE_NEXT_ON_MISS)
                drm_flags |= DRM_CRTC_SEQUENCE_NEXT_ON_MISS;

            ret = drmCrtcQueueSequence(ms->fd, drmmode_crtc->mode_crtc->crtc_id,
                                       drm_flags, msc, &kernel_queued, seq);
            if (ret == 0) {
                msc = ms_kernel_msc_to_crtc_msc(crtc, kernel_queued, TRUE);
                ms_drm_set_seq_queued(entity, seq, msc);
                if (msc_queued)
                    *msc_queued = msc;
                ms->has_queue_sequence = TRUE;
                return TRUE;
            }

            if (ret != -1 || (errno != ENOTTY && errno != EINVAL)) {
                ms->has_queue_sequence = TRUE;
                goto check;
            }
        }
        vbl.request.type = DRM_VBLANK_EVENT | drmmode_crtc->vblank_pipe;
        if (flags & MS_QUEUE_RELATIVE)
            vbl.request.type |= DRM_VBLANK_RELATIVE;
        else
            vbl.request.type |= DRM_VBLANK_ABSOLUTE;
        if (flags & MS_QUEUE_NEXT_ON_MISS)
            vbl.request.type |= DRM_VBLANK_NEXTONMISS;

        vbl.request.sequence = msc;
        vbl.request.signal = seq;
        ret = drmWaitVBlank(ms->fd, &vbl);
        if (ret == 0) {
            msc = ms_kernel_msc_to_crtc_msc(crtc, vbl.reply.sequence, FALSE);
            ms_drm_set_seq_queued(entity, seq, msc);
            if (msc_queued)
                *msc_queued = msc;
            return TRUE;
        }
    check:
        if (errno != EBUSY) {
            if (abort_on_fail)
                ms_drm_abort_seq(scrn, seq);
            return FALSE;
        }
        ms_flush_drm_events(screen);
    }
}

Bool
ms_queue_vblank(xf86CrtcPtr crtc, ms_queue_flag flags,
                uint64_t msc, uint64_t *msc_queued, uint32_t seq)
{
    return ms_queue_vblank_internal(crtc, flags, msc, msc_queued, seq, TRUE);
}

/**
 * Convert a 32-bit or 64-bit kernel MSC sequence number to a 64-bit local
 * sequence number, adding in the high 32 bits, and dealing with 32-bit
 * wrapping if needed.
 */
uint64_t
ms_kernel_msc_to_crtc_msc(xf86CrtcPtr crtc, uint64_t sequence, Bool is64bit)
{
    drmmode_crtc_private_rec *drmmode_crtc = crtc->driver_private;

    if (!is64bit) {
        /* sequence is provided as a 32 bit value from one of the 32 bit apis,
         * e.g., drmWaitVBlank(), classic vblank events, or pageflip events.
         *
         * Track and handle 32-Bit wrapping, somewhat robust against occasional
         * out-of-order not always monotonically increasing sequence values.
         */
        if ((int64_t) sequence < ((int64_t) drmmode_crtc->msc_prev - 0x40000000))
            drmmode_crtc->msc_high += 0x100000000L;

        if ((int64_t) sequence > ((int64_t) drmmode_crtc->msc_prev + 0x40000000))
            drmmode_crtc->msc_high -= 0x100000000L;

        drmmode_crtc->msc_prev = sequence;

        return drmmode_crtc->msc_high + sequence;
    }

    /* True 64-Bit sequence from Linux 4.15+ 64-Bit drmCrtcGetSequence /
     * drmCrtcQueueSequence apis and events. Pass through sequence unmodified,
     * but update the 32-bit tracking variables with reliable ground truth.
     *
     * With 64-Bit api in use, the only !is64bit input is from pageflip events,
     * and any pageflip event is usually preceded by some is64bit input from
     * swap scheduling, so this should provide reliable mapping for pageflip
     * events based on true 64-bit input as baseline as well.
     */
    drmmode_crtc->msc_prev = sequence;
    drmmode_crtc->msc_high = sequence & 0xffffffff00000000;

    return sequence;
}

int
ms_get_crtc_ust_msc(xf86CrtcPtr crtc, CARD64 *ust, CARD64 *msc)
{
    ScreenPtr screen = crtc->randr_crtc->pScreen;
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
    modesettingPtr ms = modesettingPTR(scrn);
    uint64_t kernel_msc;

    if (!ms_get_kernel_ust_msc(crtc, &kernel_msc, ust))
        return BadMatch;
    *msc = ms_kernel_msc_to_crtc_msc(crtc, kernel_msc, ms->has_queue_sequence);

    return Success;
}

/**
 * Check for pending DRM events and process them.
 */
static void
ms_drm_socket_handler(int fd, int ready, void *data)
{
    modesettingEntPtr ms_ent = data;

    /* An earlier callback in this poll batch may already have drained the
     * fd, and drmHandleEvent() would then block in read().
     */
    (void) ready;
    if (ms_ent)
        drmHandleEvent(fd, &ms_ent->event_context);
}

static bool ms_drm_queue_seq_in_use(uint32_t seq)
{
    struct ms_drm_queue *q;

    xorg_list_for_each_entry(q, &ms_drm_queue, list) {
        if (q->seq == seq)
            return true;
    }

    if (ms_drm_entities_initialized) {
        modesettingEntPtr entity;

        xorg_list_for_each_entry(entity, &ms_drm_entities, entity_list) {
            if (ms_drm_entity_find_pending_flip(entity, seq))
                return true;
        }
    }

    return false;
}

/*
 * Enqueue a potential drm response; when the associated response
 * appears, we've got data to pass to the handler from here
 */
static uint32_t ms_drm_queue_alloc_internal(xf86CrtcPtr crtc, void *data,
                            ms_drm_handler_proc handler,
                            ms_drm_abort_proc abort, bool shared_pixmap)
{
    ScreenPtr screen = crtc->randr_crtc->pScreen;
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
    struct ms_drm_queue *q;

    ms_drm_queue_init();
    q = calloc(1, sizeof(struct ms_drm_queue));

    if (!q)
        return 0;
    do {
        if (!ms_drm_seq)
            ++ms_drm_seq;
        q->seq = ms_drm_seq++;
    } while (ms_drm_queue_seq_in_use(q->seq));
    q->msc = UINT64_MAX;
    q->scrn = scrn;
    q->entity = ms_ent_priv(scrn);
    q->event_epoch = q->entity->event_epoch;
    q->crtc = crtc;
    q->data = data;
    q->handler = handler;
    q->abort = abort;
    q->shared_pixmap = shared_pixmap;

    /* Keep the list formatted in ascending order of sequence number */
    xorg_list_append(&q->list, &ms_drm_queue);

    return q->seq;
}

uint32_t
ms_drm_queue_alloc(xf86CrtcPtr crtc, void *data,
                   ms_drm_handler_proc handler,
                   ms_drm_abort_proc abort)
{
    return ms_drm_queue_alloc_internal(crtc, data, handler, abort, false);
}

uint32_t ms_drm_queue_alloc_shared_pixmap(xf86CrtcPtr crtc, void *data,
                                 ms_drm_handler_proc handler,
                                 ms_drm_abort_proc abort)
{
    return ms_drm_queue_alloc_internal(crtc, data, handler, abort, true);
}

/**
 * Abort one queued DRM entry, removing it
 * from the list, calling the abort function and
 * freeing the memory
 */
static void
ms_drm_abort_one(struct ms_drm_queue *q)
{
    ms_drm_abort_proc abort;
    void *data;

    if (q->aborted) {
        return;
    }

    /* Don't remove vblank events if they were queued in the kernel. */
    if (q->kernel_queued) {
        abort = q->abort;
        data = q->data;
        q->data = NULL;
        q->handler = NULL;
        q->abort = NULL;
        q->aborted = TRUE;
        if (abort) {
            abort(data);
        }
    } else {
        abort = q->abort;
        data = q->data;
        xorg_list_del(&q->list);
        ms_drm_entity_cancel_pageflip(q->entity, q->seq);
        free(q);
        if (abort) {
            abort(data);
        }
    }
}

/**
 * Abort all queued entries on a specific scrn, used
 * when resetting the X server
 */
static void
ms_drm_abort_scrn(ScrnInfoPtr scrn)
{
    modesettingEntPtr entity = ms_ent_priv(scrn);
    struct ms_drm_queue *q, *tmp;

    xorg_list_for_each_entry_safe(q, tmp, &ms_drm_queue, list) {
        if (q->scrn == scrn && q->entity == entity &&
            q->event_epoch == entity->event_epoch) {
            if (q->kernel_queued) {
                ms_drm_abort_one(q);
                q->crtc = NULL;
                q->scrn = NULL;
            } else {
                ms_drm_abort_one(q);
            }
        }
    }
}

/**
 * Abort by drm queue sequence number.
 */
void
ms_drm_abort_seq(ScrnInfoPtr scrn, uint32_t seq)
{
    modesettingEntPtr entity = ms_ent_priv(scrn);
    struct ms_drm_queue *q, *tmp;

    xorg_list_for_each_entry_safe(q, tmp, &ms_drm_queue, list) {
        if (q->seq == seq && q->entity == entity &&
            q->event_epoch == entity->event_epoch) {
            ms_drm_abort_one(q);
            break;
        }
    }
}

/*
 * Externally usable abort function that uses a callback to match a single
 * queued entry to abort
 */
void
ms_drm_abort(ScrnInfoPtr scrn, Bool (*match)(void *data, void *match_data),
             void *match_data)
{
    modesettingEntPtr entity = ms_ent_priv(scrn);
    struct ms_drm_queue *q;

    xorg_list_for_each_entry(q, &ms_drm_queue, list) {
        if (q->entity == entity && q->event_epoch == entity->event_epoch &&
            !q->aborted && match(q->data, match_data)) {
            ms_drm_abort_one(q);
            break;
        }
    }
}

/*
 * General DRM kernel handler. Looks for the matching sequence number in the
 * drm event queue and calls the handler for it.
 */
static void
ms_drm_sequence_handler(int fd, uint64_t frame, uint64_t ns, Bool is64bit, uint64_t user_data)
{
    struct ms_drm_queue *q, *tmp;
    modesettingEntPtr entity;
    uint32_t seq = (uint32_t) user_data;
    xf86CrtcPtr crtc = NULL;
    drmmode_crtc_private_ptr drmmode_crtc;
    uint64_t msc, next_msc = UINT64_MAX;

    entity = ms_drm_entity_for_event(fd, seq);
    if (!entity) {
        return;
    }

    /* Physical completion is independent of the generation-scoped queue. */
    ms_drm_entity_complete_physical_flip(entity, seq);

    xorg_list_for_each_entry(q, &ms_drm_queue, list) {
        if (q->seq != seq || q->entity != entity) {
            continue;
        }

        if (q->event_epoch != entity->event_epoch) {
            xorg_list_del(&q->list);
            free(q);
            return;
        }

        crtc = q->crtc;
        if (!crtc) {
            xorg_list_del(&q->list);
            free(q);
            return;
        }

        msc = ms_kernel_msc_to_crtc_msc(crtc, frame, is64bit);
        q->msc = msc;
        break;
    }

    /* A late physical event can outlive its logical queue record. */
    if (!crtc) {
        return;
    }

    xorg_list_for_each_entry_safe(q, tmp, &ms_drm_queue, list) {
        if (q->entity == entity && q->event_epoch == entity->event_epoch &&
            q->crtc == crtc && q->msc <= msc) {
            xorg_list_del(&q->list);
            if (!q->aborted) {
                q->handler(msc, ns / 1000, q->data);
            }
            free(q);
        }
    }

    msc = UINT64_MAX;
    xorg_list_for_each_entry(q, &ms_drm_queue, list) {
        if (q->entity == entity && q->event_epoch == entity->event_epoch &&
            q->crtc == crtc) {
            if (q->kernel_queued) {
                if (q->msc < next_msc) {
                    next_msc = q->msc;
                }
            } else if (q->msc < msc) {
                msc = q->msc;
                seq = q->seq;
            }
        }
    }

    drmmode_crtc = crtc->driver_private;
    drmmode_crtc->next_msc = next_msc;

    if (!crtc->randr_crtc) {
        return;
    }

    if (msc < next_msc &&
        !ms_queue_vblank_internal(crtc, MS_QUEUE_ABSOLUTE, msc, NULL, seq, FALSE)) {
        struct xorg_list expired;

        xorg_list_init(&expired);
        xorg_list_for_each_entry_safe(q, tmp, &ms_drm_queue, list) {
            if (q->entity == entity && q->event_epoch == entity->event_epoch &&
                q->crtc == crtc && !q->kernel_queued && q->msc < next_msc) {
                xorg_list_del(&q->list);
                xorg_list_append(&q->list, &expired);
            }
        }
        xorg_list_for_each_entry_safe(q, tmp, &expired, list) {
            xorg_list_del(&q->list);
            if (!q->aborted) {
                q->handler(msc, ns / 1000, q->data);
            }
            free(q);
        }
    }
}static void
ms_drm_sequence_handler_64bit(int fd, uint64_t frame, uint64_t ns, uint64_t user_data)
{
    /* frame is true 64 bit wrapped into 64 bit */
    ms_drm_sequence_handler(fd, frame, ns, TRUE, user_data);
}

static void
ms_drm_handler(int fd, uint32_t frame, uint32_t sec, uint32_t usec,
               void *user_ptr)
{
    /* frame is 32 bit wrapped into 64 bit */
    ms_drm_sequence_handler(fd, frame, ((uint64_t) sec * 1000000 + usec) * 1000,
                            FALSE, (uint32_t) (uintptr_t) user_ptr);
}

bool ms_drm_queue_is_empty(ScrnInfoPtr scrn, xf86CrtcPtr target_crtc)
{
    modesettingEntPtr entity = ms_ent_priv(scrn);
    struct ms_drm_queue *q;

    xorg_list_for_each_entry(q, &ms_drm_queue, list) {
        if (q->scrn == scrn && q->entity == entity &&
            q->event_epoch == entity->event_epoch &&
            ms_pageflip_drain_event_is_relevant(q->shared_pixmap, q->aborted,
                                                target_crtc != NULL,
                                                q->crtc == target_crtc)) {
            return false;
        }
    }
    return true;
}

/*
 * Check physical flips assigned to this Screen. During an individual CRTC
 * modeset, unrelated PRIME flips on other CRTCs are independent; aggregate
 * Present/DRI2 flips remain part of the drain.
 */
bool ms_drm_entity_has_pending_flips(ScrnInfoPtr scrn,
                                      xf86CrtcPtr target_crtc)
{
    modesettingEntPtr entity = ms_ent_priv(scrn);
    xf86CrtcConfigPtr config = XF86_CRTC_CONFIG_PTR(scrn);
    drmmode_crtc_private_ptr target_private = target_crtc ?
        target_crtc->driver_private : NULL;
    bool target_crtc_set = target_private && target_private->mode_crtc;
    uint32_t target_crtc_id = target_crtc_set ?
        target_private->mode_crtc->crtc_id : 0;
    struct ms_drm_pending_flip *physical;
    int c;

    if (!config) {
        return !xorg_list_is_empty(&entity->pending_flips);
    }

    xorg_list_for_each_entry(physical, &entity->pending_flips, list) {
        if (!ms_pageflip_drain_event_is_relevant(
                physical->shared_pixmap, target_crtc_set,
                target_crtc_set && ms_pageflip_drain_matches_crtc(
                    physical->crtc_id, target_crtc_id))) {
            continue;
        }

        for (c = 0; c < config->num_crtc; c++) {
            xf86CrtcPtr crtc = config->crtc[c];
            drmmode_crtc_private_ptr drmmode_crtc = crtc->driver_private;

            if (drmmode_crtc && drmmode_crtc->mode_crtc &&
                ms_pageflip_drain_matches_crtc(
                    physical->crtc_id, drmmode_crtc->mode_crtc->crtc_id)) {
                return true;
            }
        }
    }
    return false;
}

Bool
ms_vblank_screen_init(ScreenPtr screen)
{
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
    modesettingPtr ms = modesettingPTR(scrn);
    modesettingEntPtr ms_ent = ms_ent_priv(scrn);
    xf86CrtcConfigPtr xf86_config = XF86_CRTC_CONFIG_PTR(scrn);
    int c;

    ms_drm_queue_init();

    /* A new event epoch must not coalesce waits with MSCs from a detached
     * Screen whose kernel events may still be pending. */
    for (c = 0; c < xf86_config->num_crtc; c++) {
        drmmode_crtc_private_ptr drmmode_crtc =
            xf86_config->crtc[c]->driver_private;

        drmmode_crtc->next_msc = UINT64_MAX;
    }

    ms_ent->event_context.version = 4;
    ms_ent->event_context.vblank_handler = ms_drm_handler;
    ms_ent->event_context.page_flip_handler = ms_drm_handler;
    ms_ent->event_context.sequence_handler = ms_drm_sequence_handler_64bit;

    /* We need to re-register the DRM fd for the synchronisation
     * feedback on every server generation, so perform the
     * registration within ScreenInit and not PreInit.
     */
    if (ms_ent->fd_wakeup_registered != serverGeneration) {
        SetNotifyFd(ms->fd, ms_drm_socket_handler, X_NOTIFY_READ, ms_ent);
        ms_ent->fd_wakeup_registered = serverGeneration;
        ms_ent->fd_wakeup_ref = 1;
    } else
        ms_ent->fd_wakeup_ref++;

    ms_drm_retire_fbs(ms_ent);
    return TRUE;
}

void
ms_vblank_close_screen(ScreenPtr screen)
{
    ScrnInfoPtr scrn = xf86ScreenToScrn(screen);
    modesettingPtr ms = modesettingPTR(scrn);
    modesettingEntPtr ms_ent = ms_ent_priv(scrn);

    ms_drm_abort_scrn(scrn);

    if (ms_ent->fd_wakeup_registered == serverGeneration &&
        !--ms_ent->fd_wakeup_ref) {
        RemoveNotifyFd(ms->fd);
        ms_ent->fd_wakeup_registered = 0;
        if (++ms_ent->event_epoch == 0)
            ++ms_ent->event_epoch;
    }
}
