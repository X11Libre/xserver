/* SPDX-License-Identifier: AGPL-3.0-or-later */
/*
 * Copyright 2026 Enrico Weigelt <info@metux.net>
 * Regression tests for modesetting pageflip completion accounting.
 */

#undef NDEBUG

#include <dix-config.h>

#include <assert.h>
#include <stddef.h>

#include "tests-common.h"

#include "../hw/xfree86/drivers/video/modesetting/pageflip_state.h"
static void test_waits_for_submission_and_all_crtcs(void)
{
    struct ms_pageflip_state state = {
        .pending_flips = 2,
        .any_submitted = true,
        .reference_event_required = true,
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

static void test_reference_event_can_arrive_last(void)
{
    struct ms_pageflip_state state = {
        .pending_flips = 2,
        .submission_done = true,
        .any_submitted = true,
        .reference_event_required = true,
    };

    /* A secondary CRTC can complete before the timing/reference CRTC. */
    state.pending_flips--;
    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_WAIT);

    state.reference_event_received = true;
    state.pending_flips--;
    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_COMPLETE);
}

static void test_partial_success_then_queue_allocation_failure_aborts(void)
{
    struct ms_pageflip_state state = {
        .submission_done = true,
        .any_submitted = true,
        .aborted = true,
        .reference_event_received = true,
        .reference_event_required = true,
    };

    /* The reference CRTC completed, but a later CRTC could not be queued. */
    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_ABORT);
    assert(state.callback_done);
}

static void test_partial_success_waits_for_remaining_crtc(void)
{
    struct ms_pageflip_state state = {
        .pending_flips = 1,
        .submission_done = true,
        .any_submitted = true,
        .aborted = true,
        .reference_event_required = true,
    };

    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_WAIT);
    state.pending_flips--;
    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_ABORT);
}

static void test_missing_reference_event_aborts(void)
{
    struct ms_pageflip_state state = {
        .submission_done = true,
        .any_submitted = true,
        .reference_event_required = true,
    };

    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_ABORT);
    assert(state.callback_done);
}

static void test_no_reference_crtc_completes(void)
{
    struct ms_pageflip_state state = {
        .submission_done = true,
        .any_submitted = true,
    };

    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_COMPLETE);
    assert(state.callback_done);
}

static void test_no_accepted_submission_leaves_event_to_rollback_path(void)
{
    struct ms_pageflip_state state = {
        .submission_done = true,
        .aborted = true,
    };

    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_NO_SUBMISSION);
    assert(!state.callback_done);
}

const testfunc_t *modesetting_pageflip_state_test(void)
{
    static const testfunc_t testfuncs[] = {
        test_waits_for_submission_and_all_crtcs,
        test_reference_event_can_arrive_last,
        test_partial_success_then_queue_allocation_failure_aborts,
        test_partial_success_waits_for_remaining_crtc,
        test_missing_reference_event_aborts,
        test_no_reference_crtc_completes,
        test_no_accepted_submission_leaves_event_to_rollback_path,
        NULL,
    };

    return testfuncs;
}
