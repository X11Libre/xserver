/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later */
/*
 * Copyright 2026 Enrico Weigelt <info@metux.net>
 * Pure pageflip completion state, shared with the Xorg unit tests.
 */
#ifndef _XLIBRE_XSERVER_MODESETTING_PAGEFLIP_STATE_H
#define _XLIBRE_XSERVER_MODESETTING_PAGEFLIP_STATE_H

#include <stdbool.h>

struct ms_pageflip_state {
    int pending_flips;
    bool submission_done;
    bool any_submitted;
    bool aborted;
    bool reference_event_required;
    bool reference_event_received;
    bool callback_done;
};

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
    if (state->aborted ||
        (state->reference_event_required &&
         !state->reference_event_received)) {
        return MS_PAGEFLIP_STATE_ABORT;
    }

    return MS_PAGEFLIP_STATE_COMPLETE;
}

#endif /* _XLIBRE_XSERVER_MODESETTING_PAGEFLIP_STATE_H */
