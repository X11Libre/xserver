/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later */
/*
 * Copyright 2026 Enrico Weigelt <info@metux.net>
 * Testable pageflip framebuffer retirement decision.
 */
#ifndef _XLIBRE_XSERVER_MODESETTING_PAGEFLIP_RETIREMENT
#define _XLIBRE_XSERVER_MODESETTING_PAGEFLIP_RETIREMENT

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct ms_pageflip_retirement_ops {
    bool (*get_crtc_fb)(void *data, uint32_t crtc_id, uint32_t *fb_id);
    bool (*get_plane_fb)(void *data, uint32_t plane_id, uint32_t *fb_id);
};

enum ms_pageflip_retirement_result {
    MS_PAGEFLIP_RETIREMENT_NO_FB,
    MS_PAGEFLIP_RETIREMENT_STREAM_MISMATCH,
    MS_PAGEFLIP_RETIREMENT_IN_USE,
    MS_PAGEFLIP_RETIREMENT_QUERY_FAILED,
    MS_PAGEFLIP_RETIREMENT_READY,
};

/*
 * Query callbacks make the production retirement decision independently
 * testable. A failed query is never interpreted as an unused CRTC or plane.
 */
static inline enum ms_pageflip_retirement_result ms_pageflip_fb_retirement_check(
    bool same_stream, bool cached_scanout_uses, bool pending_target,
    uint32_t fb_id, const uint32_t *crtc_ids, size_t num_crtcs,
    const uint32_t *plane_ids, size_t num_planes,
    const struct ms_pageflip_retirement_ops *ops, void *data)
{
    size_t i;
    uint32_t current_fb;

    if (!fb_id) {
        return MS_PAGEFLIP_RETIREMENT_NO_FB;
    }

    if (!same_stream) {
        return MS_PAGEFLIP_RETIREMENT_STREAM_MISMATCH;
    }

    if (cached_scanout_uses || pending_target) {
        return MS_PAGEFLIP_RETIREMENT_IN_USE;
    }

    for (i = 0; i < num_crtcs; i++) {
        if (!ops->get_crtc_fb(data, crtc_ids[i], &current_fb)) {
            return MS_PAGEFLIP_RETIREMENT_QUERY_FAILED;
        }

        if (current_fb == fb_id) {
            return MS_PAGEFLIP_RETIREMENT_IN_USE;
        }
    }

    for (i = 0; i < num_planes; i++) {
        if (!ops->get_plane_fb(data, plane_ids[i], &current_fb)) {
            return MS_PAGEFLIP_RETIREMENT_QUERY_FAILED;
        }

        if (current_fb == fb_id) {
            return MS_PAGEFLIP_RETIREMENT_IN_USE;
        }
    }

    return MS_PAGEFLIP_RETIREMENT_READY;
}

/* The userspace BO handle can be dropped only after KMS stops using it. */
static inline bool ms_pageflip_cursor_bo_release_safe(bool cursor_disabled,
                                                       bool crtc_disabled,
                                                       bool cursor_replaced,
                                                       bool stream_closed)
{
    return cursor_disabled || crtc_disabled || cursor_replaced || stream_closed;
}

#endif /* _XLIBRE_XSERVER_MODESETTING_PAGEFLIP_RETIREMENT */
