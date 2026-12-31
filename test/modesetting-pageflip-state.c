/* SPDX-License-Identifier: AGPL-3.0-or-later */
/*
 * Copyright 2026 Enrico Weigelt <info@metux.net>
 * Regression tests for modesetting pageflip completion accounting.
 */

#undef NDEBUG

#include <dix-config.h>

#include <assert.h>
#include <stddef.h>

#include "../hw/xfree86/drivers/video/modesetting/pageflip_state.h"
#include "../hw/xfree86/drivers/video/modesetting/pageflip_stream.h"
#include "tests-common.h"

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
        .reference_event_required = true,
        .aborted = true,
        .reference_event_received = true,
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
        .reference_event_required = true,
        .aborted = true,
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

struct fake_physical_crtc_query {
    bool succeeds;
    uint32_t fb_id;
    uint32_t crtc_id;
    unsigned int calls;
};

/* Supply a controllable CRTC query for physical-event tests. */
static bool fake_get_physical_crtc_fb(void *data, uint32_t crtc_id, uint32_t *fb_id)
{
    struct fake_physical_crtc_query *query = data;

    query->calls++;
    query->crtc_id = crtc_id;
    if (!query->succeeds) {
        return false;
    }

    *fb_id = query->fb_id;
    return true;
}

static void test_late_physical_event_completes_after_logical_abort(void)
{
    struct fake_physical_crtc_query query = {
        .succeeds = true,
        .fb_id = 99,
    };
    uint32_t current_fb = 11;

    /* Logical queue state is deliberately absent; physical state is enough. */
    assert(ms_pageflip_physical_complete(3, 42, true, 3, 42, 7,
                                         fake_get_physical_crtc_fb, &query,
                                         &current_fb) ==
           MS_PAGEFLIP_PHYSICAL_COMPLETED);
    assert(current_fb == 99);
    assert(query.calls == 1);
    assert(query.crtc_id == 7);
}

static void test_old_stream_event_cannot_complete_new_submission(void)
{
    struct fake_physical_crtc_query query = {
        .succeeds = true,
        .fb_id = 99,
    };
    uint32_t current_fb = 11;

    assert(ms_pageflip_physical_complete(4, 42, true, 5, 42, 7,
                                         fake_get_physical_crtc_fb, &query,
                                         &current_fb) ==
           MS_PAGEFLIP_PHYSICAL_MISMATCH);
    assert(current_fb == 11);
    assert(query.calls == 0);
}

static void test_wrong_sequence_event_cannot_complete_submission(void)
{
    struct fake_physical_crtc_query query = { .succeeds = true, .fb_id = 99 };
    uint32_t current_fb = 11;

    assert(ms_pageflip_physical_complete(4, 42, true, 4, 43, 7,
                                         fake_get_physical_crtc_fb, &query,
                                         &current_fb) ==
           MS_PAGEFLIP_PHYSICAL_MISMATCH);
    assert(current_fb == 11);
    assert(query.calls == 0);
}

static void test_unaccepted_event_cannot_advance_scanout(void)
{
    struct fake_physical_crtc_query query = { .succeeds = true, .fb_id = 99 };
    uint32_t current_fb = 11;

    assert(ms_pageflip_physical_complete(4, 42, false, 4, 42, 7,
                                         fake_get_physical_crtc_fb, &query,
                                         &current_fb) ==
           MS_PAGEFLIP_PHYSICAL_NOT_ACCEPTED);
    assert(current_fb == 11);
    assert(query.calls == 0);
}

static void test_late_event_uses_observed_scanout_after_newer_modeset(void)
{
    struct fake_physical_crtc_query query = {
        .succeeds = true,
        .fb_id = 55,
    };
    uint32_t current_fb = 11;

    /* The event's target was 99, but a newer modeset now owns scanout 55. */
    assert(ms_pageflip_physical_complete(7, 81, true, 7, 81, 8,
                                         fake_get_physical_crtc_fb, &query,
                                         &current_fb) ==
           MS_PAGEFLIP_PHYSICAL_COMPLETED);
    assert(current_fb == 55);
}

static void test_event_query_failure_does_not_guess_scanout(void)
{
    struct fake_physical_crtc_query query = { .succeeds = false };
    uint32_t current_fb = 55;

    assert(ms_pageflip_physical_complete(7, 81, true, 7, 81, 8,
                                         fake_get_physical_crtc_fb, &query,
                                         &current_fb) ==
           MS_PAGEFLIP_PHYSICAL_QUERY_FAILED);
    assert(current_fb == 55);
    assert(query.calls == 1);
}

static void test_stream_id_advance_skips_zero(void)
{
    assert(ms_pageflip_next_stream_id(0) == 1);
    assert(ms_pageflip_next_stream_id(1) == 2);
    assert(ms_pageflip_next_stream_id(UINT64_MAX) == 1);
}

static void test_pending_event_requires_matching_stream_and_sequence(void)
{
    assert(ms_pageflip_event_matches(4, 42, 4, 42));
    assert(!ms_pageflip_event_matches(4, 42, 5, 42));
    assert(!ms_pageflip_event_matches(4, 42, 4, 43));
}

static void test_passed_fd_reddup_preserves_pending_event_identity(void)
{
    const uint64_t stream_id = 9;
    uint64_t reattached_stream_id;

    reattached_stream_id =
        ms_pageflip_stream_id_after_fd_close(stream_id, true);
    assert(reattached_stream_id == stream_id);
    assert(ms_pageflip_event_matches(stream_id, 42,
                                     reattached_stream_id, 42));
}

static void test_real_stream_close_rejects_old_pending_event(void)
{
    const uint64_t stream_id = 9;
    uint64_t reopened_stream_id;

    reopened_stream_id =
        ms_pageflip_stream_id_after_fd_close(stream_id, false);
    assert(reopened_stream_id == 10);
    assert(!ms_pageflip_event_matches(stream_id, 42,
                                      reopened_stream_id, 42));
}

static void test_passed_fd_reddup_keeps_stream_id_on_reopen(void)
{
    struct ms_pageflip_stream_open_result stream;

    stream = ms_pageflip_stream_after_fd_open(9, -1, 12);
    assert(stream.stream_id == 9);
    assert(!stream.changed);
}

static void test_replacing_live_fd_advances_stream_id(void)
{
    struct ms_pageflip_stream_open_result stream;

    stream = ms_pageflip_stream_after_fd_open(9, 12, 13);
    assert(stream.stream_id == 10);
    assert(stream.changed);
}

static void test_first_fd_open_initializes_stream_id(void)
{
    struct ms_pageflip_stream_open_result stream;

    stream = ms_pageflip_stream_after_fd_open(0, -1, 12);
    assert(stream.stream_id == 1);
    assert(!stream.changed);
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
        test_late_physical_event_completes_after_logical_abort,
        test_old_stream_event_cannot_complete_new_submission,
        test_wrong_sequence_event_cannot_complete_submission,
        test_unaccepted_event_cannot_advance_scanout,
        test_late_event_uses_observed_scanout_after_newer_modeset,
        test_event_query_failure_does_not_guess_scanout,
        test_stream_id_advance_skips_zero,
        test_pending_event_requires_matching_stream_and_sequence,
        test_passed_fd_reddup_preserves_pending_event_identity,
        test_real_stream_close_rejects_old_pending_event,
        test_passed_fd_reddup_keeps_stream_id_on_reopen,
        test_replacing_live_fd_advances_stream_id,
        test_first_fd_open_initializes_stream_id,
        NULL,
    };

    return testfuncs;
}
