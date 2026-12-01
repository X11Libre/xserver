/* SPDX-License-Identifier: MIT */
/*
 * Copyright 2026 Enrico Weigelt <info@metux.net>
 * Pure pageflip completion state, shared with the Xorg unit tests.
 */
#ifndef _XLIBRE_XSERVER_MODESETTING_PAGEFLIP_STATE_H
#define _XLIBRE_XSERVER_MODESETTING_PAGEFLIP_STATE_H

#include <stdbool.h>
#include <stdint.h>

static inline uint64_t
ms_pageflip_next_stream_id(uint64_t stream_id)
{
    stream_id++;
    if (!stream_id) {
        stream_id++;
    }

    return stream_id;
}

static inline uint64_t
ms_pageflip_stream_id_after_fd_close(uint64_t stream_id,
                                     bool underlying_stream_alive)
{
    return underlying_stream_alive ? stream_id :
           ms_pageflip_next_stream_id(stream_id);
}

struct ms_pageflip_stream_open_result {
    uint64_t stream_id;
    bool changed;
};

static inline struct ms_pageflip_stream_open_result
ms_pageflip_stream_after_fd_open(uint64_t stream_id, int old_fd, int new_fd)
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


static inline bool
ms_pageflip_event_matches(uint64_t record_stream, uint32_t record_seq,
                          uint64_t stream, uint32_t seq)
{
    return record_stream == stream && record_seq == seq;
}

struct ms_pageflip_state {
    int pending_flips;
    bool submission_done;
    bool any_submitted;
    bool aborted;
    bool reference_event_received;
    bool callback_done;
};

enum ms_pageflip_state_result {
    MS_PAGEFLIP_STATE_WAIT,
    MS_PAGEFLIP_STATE_NO_SUBMISSION,
    MS_PAGEFLIP_STATE_COMPLETE,
    MS_PAGEFLIP_STATE_ABORT,
};

static inline enum ms_pageflip_state_result
ms_pageflip_state_finish(struct ms_pageflip_state *state)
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

static inline bool
ms_pageflip_pending_targets_fb(uint64_t record_stream, uint32_t record_fb,
                               uint64_t stream, uint32_t fb_id)
{
    return record_stream == stream && record_fb == fb_id;
}

typedef bool (*ms_pageflip_get_crtc_fb_proc)(void *data, uint32_t crtc_id,
                                             uint32_t *fb_id);

static inline enum ms_pageflip_physical_result
ms_pageflip_physical_complete(uint64_t record_stream, uint32_t record_seq,
                              bool accepted, uint64_t stream, uint32_t seq,
                              uint32_t crtc_id,
                              ms_pageflip_get_crtc_fb_proc get_crtc_fb,
                              void *data, uint32_t *current_fb)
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

static inline bool
ms_pageflip_scanout_uses_fb(bool valid, uint32_t current_fb, uint32_t fb_id)
{
    return valid && fb_id && current_fb == fb_id;
}

#endif /* _XLIBRE_XSERVER_MODESETTING_PAGEFLIP_STATE_H */
