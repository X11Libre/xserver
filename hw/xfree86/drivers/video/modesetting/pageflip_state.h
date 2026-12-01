/* SPDX-License-Identifier: MIT */
/*
 * Pure pageflip completion state, shared with the Xorg unit tests.
 */
#ifndef MODESETTING_PAGEFLIP_STATE_H
#define MODESETTING_PAGEFLIP_STATE_H

#include <stdbool.h>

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

#endif /* MODESETTING_PAGEFLIP_STATE_H */
