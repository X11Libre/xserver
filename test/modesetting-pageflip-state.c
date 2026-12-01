/* SPDX-License-Identifier: MIT */
/*
 * Copyright 2026 Enrico Weigelt <info@metux.net>
 * Regression tests for modesetting pageflip completion accounting.
 */

#undef NDEBUG

#include <dix-config.h>

#include <assert.h>
#include <stddef.h>

#include "../hw/xfree86/drivers/video/modesetting/pageflip_state.h"
#include "tests-common.h"

static void
test_waits_for_submission_and_all_crtcs(void)
{
    struct ms_pageflip_state state = {
        .pending_flips = 2,
        .any_submitted = true,
    };

    /* Events may arrive before the submission loop has returned. */
    state.reference_event_received = true;
    state.pending_flips--;
    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_WAIT);

    state.pending_flips--;
    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_WAIT);

    state.submission_done = true;
    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_COMPLETE);
    assert(state.callback_done);
    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_WAIT);
}

static void
test_reference_event_can_arrive_last(void)
{
    struct ms_pageflip_state state = {
        .pending_flips = 2,
        .submission_done = true,
        .any_submitted = true,
    };

    /* A secondary CRTC can complete before the timing/reference CRTC. */
    state.pending_flips--;
    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_WAIT);

    state.reference_event_received = true;
    state.pending_flips--;
    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_COMPLETE);
}

static void
test_partial_success_then_queue_allocation_failure_aborts(void)
{
    struct ms_pageflip_state state = {
        .submission_done = true,
        .any_submitted = true,
        .aborted = true,
        .reference_event_received = true,
    };

    /* The reference CRTC completed, but a later CRTC could not be queued. */
    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_ABORT);
    assert(state.callback_done);
}

static void
test_partial_success_waits_for_remaining_crtc(void)
{
    struct ms_pageflip_state state = {
        .pending_flips = 1,
        .submission_done = true,
        .any_submitted = true,
        .aborted = true,
    };

    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_WAIT);
    state.pending_flips--;
    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_ABORT);
}

static void
test_missing_reference_event_aborts(void)
{
    struct ms_pageflip_state state = {
        .submission_done = true,
        .any_submitted = true,
    };

    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_ABORT);
    assert(state.callback_done);
}

static void
test_no_accepted_submission_leaves_event_to_rollback_path(void)
{
    struct ms_pageflip_state state = {
        .submission_done = true,
        .aborted = true,
    };

    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_NO_SUBMISSION);
    assert(!state.callback_done);
}


static void
test_pending_target_is_protected_before_plane_latch(void)
{
    const uint64_t stream = 9;
    const uint32_t target_fb = 77;
    const uint32_t current_fb = 66;

    /* Plane state is still old, but the prepared target remains pinned. */
    assert(!ms_pageflip_scanout_uses_fb(true, current_fb, target_fb));
    assert(ms_pageflip_pending_targets_fb(stream, target_fb, stream,
                                          target_fb));
}

static void
test_late_physical_event_completes_after_logical_abort(void)
{
    uint32_t current_fb = 11;

    /* Logical queue state is deliberately absent; physical state is enough. */
    assert(ms_pageflip_physical_complete(3, 42, true, 3, 42, true, 99,
                                         &current_fb) ==
           MS_PAGEFLIP_PHYSICAL_COMPLETED);
    assert(current_fb == 99);
}

static void
test_old_stream_event_cannot_complete_new_submission(void)
{
    uint32_t current_fb = 11;

    assert(ms_pageflip_physical_complete(4, 42, true, 5, 42, true, 99,
                                         &current_fb) ==
           MS_PAGEFLIP_PHYSICAL_MISMATCH);
    assert(current_fb == 11);
}

static void
test_wrong_sequence_event_cannot_complete_submission(void)
{
    uint32_t current_fb = 11;

    assert(ms_pageflip_physical_complete(4, 42, true, 4, 43, true, 99,
                                         &current_fb) ==
           MS_PAGEFLIP_PHYSICAL_MISMATCH);
    assert(current_fb == 11);
}

static void
test_unaccepted_event_cannot_advance_scanout(void)
{
    uint32_t current_fb = 11;

    assert(ms_pageflip_physical_complete(4, 42, false, 4, 42, true, 99,
                                         &current_fb) ==
           MS_PAGEFLIP_PHYSICAL_NOT_ACCEPTED);
    assert(current_fb == 11);
}


static void
test_late_event_uses_observed_scanout_after_newer_modeset(void)
{
    uint32_t current_fb = 55;

    /* The event's target was 99, but a newer modeset now owns scanout 55. */
    assert(ms_pageflip_physical_complete(7, 81, true, 7, 81, true, 55,
                                         &current_fb) ==
           MS_PAGEFLIP_PHYSICAL_COMPLETED);
    assert(current_fb == 55);
}

static void
test_event_query_failure_does_not_guess_scanout(void)
{
    uint32_t current_fb = 55;

    assert(ms_pageflip_physical_complete(7, 81, true, 7, 81, false, 99,
                                         &current_fb) ==
           MS_PAGEFLIP_PHYSICAL_QUERY_FAILED);
    assert(current_fb == 55);
}

static void
test_current_scanout_blocks_fb_retirement(void)
{
    assert(ms_pageflip_scanout_uses_fb(true, 99, 99));
    assert(!ms_pageflip_scanout_uses_fb(true, 99, 100));
    assert(!ms_pageflip_scanout_uses_fb(false, 99, 99));
}

const testfunc_t *
modesetting_pageflip_state_test(void)
{
    static const testfunc_t testfuncs[] = {
        test_waits_for_submission_and_all_crtcs,
        test_reference_event_can_arrive_last,
        test_partial_success_then_queue_allocation_failure_aborts,
        test_partial_success_waits_for_remaining_crtc,
        test_missing_reference_event_aborts,
        test_no_accepted_submission_leaves_event_to_rollback_path,
        test_pending_target_is_protected_before_plane_latch,
        test_late_physical_event_completes_after_logical_abort,
        test_old_stream_event_cannot_complete_new_submission,
        test_wrong_sequence_event_cannot_complete_submission,
        test_unaccepted_event_cannot_advance_scanout,
        test_late_event_uses_observed_scanout_after_newer_modeset,
        test_event_query_failure_does_not_guess_scanout,
        test_current_scanout_blocks_fb_retirement,
        NULL,
    };

    return testfuncs;
}
