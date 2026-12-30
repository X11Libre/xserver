/* SPDX-License-Identifier: MIT */
/*
 * Copyright 2026 Enrico Weigelt <info@metux.net>
 * Pure pageflip completion state, shared with the Xorg unit tests.
 */
#ifndef _XLIBRE_XSERVER_MODESETTING_PAGEFLIP_STATE_H
#define _XLIBRE_XSERVER_MODESETTING_PAGEFLIP_STATE_H

#include <stdbool.h>
#include <stdint.h>

/* Advance the DRM stream epoch, reserving zero for the uninitialized state. */
static inline uint64_t ms_pageflip_next_stream_id(uint64_t stream_id)
{
    stream_id++;
    if (!stream_id) {
        stream_id++;
    }

    return stream_id;
}

/* Preserve the epoch when another descriptor still owns the same DRM file. */
static inline uint64_t ms_pageflip_stream_id_after_fd_close(
    uint64_t stream_id, bool underlying_stream_alive)
{
    return underlying_stream_alive ? stream_id :
           ms_pageflip_next_stream_id(stream_id);
}

/* Result of attaching a descriptor to an existing or new DRM event stream. */
typedef struct ms_pageflip_stream_open_result {
    uint64_t stream_id;
    bool changed;
} ms_pageflip_stream_open_result;

/* Resolve whether a new descriptor refers to a different DRM event stream. */
static inline ms_pageflip_stream_open_result ms_pageflip_stream_after_fd_open(
    uint64_t stream_id, int old_fd, int new_fd)
{
    if (!stream_id) {
        return (struct ms_pageflip_stream_open_result) {
            .stream_id = 1,
        };
    }

    if (old_fd >= 0 && old_fd != new_fd) {
        return (struct ms_pageflip_stream_open_result) {
            .stream_id = ms_pageflip_next_stream_id(stream_id),
            .changed = true,
        };
    }

    return (struct ms_pageflip_stream_open_result) {
        .stream_id = stream_id,
    };
}


/* Match a kernel event to its exact physical stream and sequence. */
static inline bool ms_pageflip_event_matches(uint64_t record_stream,
                                             uint32_t record_seq,
                                             uint64_t stream, uint32_t seq)
{
    return record_stream == stream && record_seq == seq;
}

/* Decide whether a modeset must drain outstanding DRM events. */
static inline bool ms_pageflip_modeset_needs_drain(bool pending_modeset,
                                                    bool present_flipping,
                                                    bool pageflip_pending,
                                                    bool entity_pending_flips,
                                                    bool screen_queue_pending)
{
    return !pending_modeset &&
        (present_flipping || pageflip_pending || entity_pending_flips ||
         screen_queue_pending);
}

/* Match a physical event to a CRTC owned by the Screen being restored. */
static inline bool ms_pageflip_drain_matches_crtc(uint32_t pending_crtc_id,
                                                   uint32_t screen_crtc_id)
{
    return pending_crtc_id == screen_crtc_id;
}

/* Ignore only unrelated PRIME work during an individual CRTC modeset. */
/* Aborted callbacks no longer gate a drain; accepted flips are tracked separately. */
static inline bool ms_pageflip_drain_event_is_relevant(
    bool shared_pixmap, bool aborted, bool target_crtc_set, bool same_crtc)
{
    return !aborted &&
        (!target_crtc_set || !shared_pixmap || same_crtc);
}

/* Wait only for this Screen's logical and physical pageflip work. */
static inline bool ms_pageflip_screen_drain_needs_wait(
    bool screen_queue_pending, bool screen_physical_flips_pending)
{
    return screen_queue_pending || screen_physical_flips_pending;
}

/* Clear need_modeset only after the atomic DPMS commit applies its plane. */
static inline bool ms_pageflip_dpms_should_clear_need_modeset(
    bool commit_succeeded, bool plane_added)
{
    return commit_succeeded && plane_added;
}

/* Resume a quiesced PRIME chain when the attempted transition failed. */
static inline bool ms_pageflip_shared_pixmap_should_resume(
    bool was_active, bool operation_succeeded)
{
    return was_active && !operation_succeeded;
}

/* Restart PRIME shared-pixmap flipping when hardware modes are restored. */
static inline bool ms_pageflip_shared_pixmap_should_reset(
    bool set_hw, bool enabled, bool active)
{
    return set_hw && enabled && active;
}

struct ms_pageflip_state {
    int pending_flips;
    bool submission_done;
    bool any_submitted;
    bool aborted;
    bool submission_failed;
    bool reference_event_received;
    bool callback_done;
};

static inline bool ms_pageflip_state_defer_abort(
    const struct ms_pageflip_state *state)
{
    return state->any_submitted;
}

static inline bool ms_pageflip_state_needs_rollback(
    const struct ms_pageflip_state *state, bool rollback_partial)
{
    return rollback_partial && state->submission_failed &&
        state->any_submitted;
}

enum ms_pageflip_state_result {
    MS_PAGEFLIP_STATE_WAIT,
    MS_PAGEFLIP_STATE_NO_SUBMISSION,
    MS_PAGEFLIP_STATE_COMPLETE,
    MS_PAGEFLIP_STATE_ABORT,
};

/* Finish the logical callback only after submission and all events settle. */
static inline enum ms_pageflip_state_result ms_pageflip_state_finish(
    struct ms_pageflip_state *state)
{
    if (!state->submission_done || state->pending_flips ||
        state->callback_done) {
        return MS_PAGEFLIP_STATE_WAIT;
    }

    if (!state->any_submitted) {
        return MS_PAGEFLIP_STATE_NO_SUBMISSION;
    }

    state->callback_done = true;
    if (state->aborted || !state->reference_event_received) {
        return MS_PAGEFLIP_STATE_ABORT;
    }

    return MS_PAGEFLIP_STATE_COMPLETE;
}


enum ms_pageflip_physical_result {
    MS_PAGEFLIP_PHYSICAL_MISMATCH,
    MS_PAGEFLIP_PHYSICAL_NOT_ACCEPTED,
    MS_PAGEFLIP_PHYSICAL_QUERY_FAILED,
    MS_PAGEFLIP_PHYSICAL_COMPLETED,
};

/* Keep both sides of a pending pageflip pinned until its physical event. */
static inline bool ms_pageflip_pending_uses_fb(uint64_t record_stream,
                                                uint32_t old_fb_id,
                                                uint32_t target_fb_id,
                                                uint64_t stream,
                                                uint32_t fb_id)
{
    return fb_id && record_stream == stream &&
        (old_fb_id == fb_id || target_fb_id == fb_id);
}

typedef bool (*ms_pageflip_get_crtc_fb_proc)(void *data, uint32_t crtc_id,
                                             uint32_t *fb_id);

/* Validate an event before querying and committing the observed CRTC FB. */
static inline enum ms_pageflip_physical_result ms_pageflip_physical_complete(
    uint64_t record_stream, uint32_t record_seq, bool accepted,
    uint64_t stream, uint32_t seq, uint32_t crtc_id,
    ms_pageflip_get_crtc_fb_proc get_crtc_fb, void *data,
    uint32_t *current_fb)
{
    if (record_stream != stream || record_seq != seq) {
        return MS_PAGEFLIP_PHYSICAL_MISMATCH;
    }

    if (!accepted) {
        return MS_PAGEFLIP_PHYSICAL_NOT_ACCEPTED;
    }

    if (!get_crtc_fb(data, crtc_id, current_fb)) {
        return MS_PAGEFLIP_PHYSICAL_QUERY_FAILED;
    }

    return MS_PAGEFLIP_PHYSICAL_COMPLETED;
}

/* Check whether the confirmed CRTC scanout snapshot references an FB. */
static inline bool ms_pageflip_scanout_uses_fb(bool valid,
                                               uint32_t current_fb,
                                               uint32_t fb_id)
{
    return valid && fb_id && current_fb == fb_id;
}

#endif /* _XLIBRE_XSERVER_MODESETTING_PAGEFLIP_STATE_H */
