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
#include "../hw/xfree86/drivers/video/modesetting/pageflip_retirement.h"
#include "tests-common.h"

static void test_waits_for_submission_and_all_crtcs(void)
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

static void test_reference_event_can_arrive_last(void)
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

static void test_partial_success_then_queue_allocation_failure_aborts(void)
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

static void test_partial_submission_requests_scanout_rollback(void)
{
    struct ms_pageflip_state state = {
        .any_submitted = true,
        .submission_failed = true,
        .aborted = true,
    };

    assert(ms_pageflip_state_needs_rollback(&state, true));
    assert(!ms_pageflip_state_needs_rollback(&state, false));

    state.submission_failed = false;
    assert(!ms_pageflip_state_needs_rollback(&state, true));

    state.submission_failed = true;
    state.any_submitted = false;
    assert(!ms_pageflip_state_needs_rollback(&state, true));
}

static void test_partial_submission_defers_fallback_until_abort(void)
{
    struct ms_pageflip_state state = {
        .pending_flips = 1,
        .any_submitted = true,
        .aborted = true,
    };

    assert(ms_pageflip_state_defer_abort(&state));
    state.pending_flips = 0;
    assert(ms_pageflip_state_defer_abort(&state));
    state.any_submitted = false;
    assert(!ms_pageflip_state_defer_abort(&state));
}

static void test_partial_success_waits_for_remaining_crtc(void)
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

static void test_unflip_without_reference_crtc_completes(void)
{
    struct ms_pageflip_state state = {
        .pending_flips = 2,
        .submission_done = true,
        .any_submitted = true,
        /* A NULL reference CRTC means no timing event is required. */
        .reference_event_received = true,
    };

    state.pending_flips--;
    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_WAIT);

    state.pending_flips--;
    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_COMPLETE);
}

static void test_missing_reference_event_aborts(void)
{
    struct ms_pageflip_state state = {
        .submission_done = true,
        .any_submitted = true,
    };

    assert(ms_pageflip_state_finish(&state) == MS_PAGEFLIP_STATE_ABORT);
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


static void test_pending_old_and_target_are_protected_until_physical_event(void)
{
    const uint64_t stream = 9;
    const uint32_t old_fb = 66;
    const uint32_t target_fb = 77;

    /* Either side remains pinned until the physical completion event. */
    assert(ms_pageflip_pending_uses_fb(stream, old_fb, target_fb,
                                       stream, old_fb));
    assert(ms_pageflip_pending_uses_fb(stream, old_fb, target_fb,
                                       stream, target_fb));
    assert(!ms_pageflip_pending_uses_fb(stream, old_fb, target_fb,
                                        stream, 88));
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

static void test_current_scanout_blocks_fb_retirement(void)
{
    assert(ms_pageflip_scanout_uses_fb(true, 99, 99));
    assert(!ms_pageflip_scanout_uses_fb(true, 99, 100));
    assert(!ms_pageflip_scanout_uses_fb(false, 99, 99));
}

struct fake_drm_queries {
    uint32_t fb_id;
    uint32_t active_crtc;
    uint32_t active_plane;
    uint32_t failed_crtc;
    uint32_t failed_plane;
    unsigned int crtc_queries;
    unsigned int plane_queries;
};

/* Supply controllable CRTC FB results for retirement tests. */
static bool fake_get_crtc_fb(void *data, uint32_t crtc_id, uint32_t *fb_id)
{
    struct fake_drm_queries *queries = data;

    queries->crtc_queries++;
    if (crtc_id == queries->failed_crtc) {
        return false;
    }

    *fb_id = crtc_id == queries->active_crtc ? queries->fb_id : 0;
    return true;
}

/* Supply controllable plane FB results for retirement tests. */
static bool fake_get_plane_fb(void *data, uint32_t plane_id, uint32_t *fb_id)
{
    struct fake_drm_queries *queries = data;

    queries->plane_queries++;
    if (plane_id == queries->failed_plane) {
        return false;
    }

    *fb_id = plane_id == queries->active_plane ? queries->fb_id : 0;
    return true;
}

static const struct ms_pageflip_retirement_ops fake_retirement_ops = {
    .get_crtc_fb = fake_get_crtc_fb,
    .get_plane_fb = fake_get_plane_fb,
};

/* Return fake DRM query state with no active FBs or query failures. */
static struct fake_drm_queries fake_queries_init(void)
{
    return (struct fake_drm_queries) {
        .fb_id = 77,
        .active_crtc = UINT32_MAX,
        .active_plane = UINT32_MAX,
        .failed_crtc = UINT32_MAX,
        .failed_plane = UINT32_MAX,
    };
}

static void test_retirement_rejects_stale_stream_without_querying(void)
{
    const uint32_t crtcs[] = { 10, 11 };
    const uint32_t planes[] = { 20, 21 };
    struct fake_drm_queries queries = fake_queries_init();

    assert(ms_pageflip_fb_retirement_check(
               false, false, false, 77, crtcs, 2, planes, 2,
               &fake_retirement_ops, &queries) ==
           MS_PAGEFLIP_RETIREMENT_STREAM_MISMATCH);
    assert(queries.crtc_queries == 0);
    assert(queries.plane_queries == 0);
}

static void test_retirement_waits_for_current_scanout(void)
{
    struct fake_drm_queries queries = fake_queries_init();

    assert(ms_pageflip_fb_retirement_check(
               true, true, false, 77, NULL, 0, NULL, 0,
               &fake_retirement_ops, &queries) ==
           MS_PAGEFLIP_RETIREMENT_IN_USE);
    assert(queries.crtc_queries == 0);
}

static void test_retirement_waits_for_pending_pageflip_target(void)
{
    struct fake_drm_queries queries = fake_queries_init();

    assert(ms_pageflip_fb_retirement_check(
               true, false, true, 77, NULL, 0, NULL, 0,
               &fake_retirement_ops, &queries) ==
           MS_PAGEFLIP_RETIREMENT_IN_USE);
    assert(queries.crtc_queries == 0);
}

static void test_retirement_waits_for_crtc_query_failure(void)
{
    const uint32_t crtcs[] = { 10, 11 };
    struct fake_drm_queries queries = fake_queries_init();

    queries.failed_crtc = 11;
    assert(ms_pageflip_fb_retirement_check(
               true, false, false, 77, crtcs, 2, NULL, 0,
               &fake_retirement_ops, &queries) ==
           MS_PAGEFLIP_RETIREMENT_QUERY_FAILED);
    assert(queries.crtc_queries == 2);
    assert(queries.plane_queries == 0);
}

static void test_retirement_live_query_covers_missing_scanout_cache(void)
{
    const uint32_t crtcs[] = { 10, 11 };
    struct fake_drm_queries queries = fake_queries_init();

    queries.active_crtc = 11;
    assert(ms_pageflip_fb_retirement_check(
               true, false, false, 77, crtcs, 2, NULL, 0,
               &fake_retirement_ops, &queries) ==
           MS_PAGEFLIP_RETIREMENT_IN_USE);
    assert(queries.crtc_queries == 2);
}

static void test_retirement_waits_for_plane_query_failure(void)
{
    const uint32_t crtcs[] = { 10 };
    const uint32_t planes[] = { 20, 21 };
    struct fake_drm_queries queries = fake_queries_init();

    queries.failed_plane = 21;
    assert(ms_pageflip_fb_retirement_check(
               true, false, false, 77, crtcs, 1, planes, 2,
               &fake_retirement_ops, &queries) ==
           MS_PAGEFLIP_RETIREMENT_QUERY_FAILED);
    assert(queries.crtc_queries == 1);
    assert(queries.plane_queries == 2);
}

static void test_retirement_waits_for_active_plane(void)
{
    const uint32_t crtcs[] = { 10 };
    const uint32_t planes[] = { 20, 21 };
    struct fake_drm_queries queries = fake_queries_init();

    queries.active_plane = 21;
    assert(ms_pageflip_fb_retirement_check(
               true, false, false, 77, crtcs, 1, planes, 2,
               &fake_retirement_ops, &queries) ==
           MS_PAGEFLIP_RETIREMENT_IN_USE);
    assert(queries.crtc_queries == 1);
    assert(queries.plane_queries == 2);
}

static void test_retirement_allows_unreferenced_fb_after_all_queries(void)
{
    const uint32_t crtcs[] = { 10, 11 };
    const uint32_t planes[] = { 20, 21 };
    struct fake_drm_queries queries = fake_queries_init();

    assert(ms_pageflip_fb_retirement_check(
               true, false, false, 77, crtcs, 2, planes, 2,
               &fake_retirement_ops, &queries) ==
           MS_PAGEFLIP_RETIREMENT_READY);
    assert(queries.crtc_queries == 2);
    assert(queries.plane_queries == 2);
}

static void test_retirement_rejects_zero_fb(void)
{
    struct fake_drm_queries queries = fake_queries_init();

    assert(ms_pageflip_fb_retirement_check(
               true, false, false, 0, NULL, 0, NULL, 0,
               &fake_retirement_ops, &queries) ==
           MS_PAGEFLIP_RETIREMENT_NO_FB);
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

static void test_old_stream_pending_fb_does_not_pin_reopened_stream(void)
{
    assert(ms_pageflip_pending_uses_fb(4, 66, 77, 4, 66));
    assert(ms_pageflip_pending_uses_fb(4, 66, 77, 4, 77));
    assert(!ms_pageflip_pending_uses_fb(4, 66, 77, 5, 66));
    assert(!ms_pageflip_pending_uses_fb(4, 66, 77, 5, 77));
    assert(!ms_pageflip_pending_uses_fb(4, 66, 77, 4, 0));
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

static void test_dpms_need_modeset_only_cleared_after_commit(void)
{
    assert(ms_pageflip_dpms_should_clear_need_modeset(true, true));
    assert(!ms_pageflip_dpms_should_clear_need_modeset(false, true));
    assert(!ms_pageflip_dpms_should_clear_need_modeset(true, false));
}

static void test_modeset_batch_suppresses_reentrant_drain(void)
{
    assert(ms_pageflip_modeset_needs_drain(false, false, false, true, false));
    assert(!ms_pageflip_modeset_needs_drain(true, false, false, true, false));
    assert(!ms_pageflip_modeset_needs_drain(true, true, true, true, true));
    assert(ms_pageflip_modeset_needs_drain(false, true, false, false, false));
    assert(ms_pageflip_modeset_needs_drain(false, false, false, false, true));
    assert(!ms_pageflip_modeset_needs_drain(true, false, false, false, true));
}

static void test_modeset_drain_ignores_other_screens(void)
{
    /* Activity on another Screen sharing the DRM entity is not a dependency. */
    assert(!ms_pageflip_screen_drain_needs_wait(false, false));
    assert(ms_pageflip_screen_drain_needs_wait(true, false));
    assert(ms_pageflip_screen_drain_needs_wait(false, true));
    assert(ms_pageflip_screen_drain_needs_wait(true, true));
    assert(ms_pageflip_drain_matches_crtc(12, 12));
    assert(!ms_pageflip_drain_matches_crtc(13, 12));
    assert(ms_pageflip_drain_event_is_relevant(true, false, false, false));
    assert(ms_pageflip_drain_event_is_relevant(false, false, true, false));
    assert(ms_pageflip_drain_event_is_relevant(true, false, true, true));
    assert(!ms_pageflip_drain_event_is_relevant(true, false, true, false));
    assert(!ms_pageflip_drain_event_is_relevant(false, true, false, false));
    assert(!ms_pageflip_drain_event_is_relevant(true, true, true, true));
}

static void test_shared_pixmap_flip_resume_after_failed_transition(void)
{
    assert(ms_pageflip_shared_pixmap_should_resume(true, false));
    assert(!ms_pageflip_shared_pixmap_should_resume(true, true));
    assert(!ms_pageflip_shared_pixmap_should_resume(false, false));
}

static void test_shared_pixmap_flip_reset_only_for_active_hw_modeset(void)
{
    assert(ms_pageflip_shared_pixmap_should_reset(true, true, true));
    assert(!ms_pageflip_shared_pixmap_should_reset(false, true, true));
    assert(!ms_pageflip_shared_pixmap_should_reset(true, false, true));
    assert(!ms_pageflip_shared_pixmap_should_reset(true, true, false));
}

const testfunc_t * modesetting_pageflip_state_test(void)
{
    static const testfunc_t testfuncs[] = {
        test_waits_for_submission_and_all_crtcs,
        test_reference_event_can_arrive_last,
        test_partial_success_then_queue_allocation_failure_aborts,
        test_partial_success_waits_for_remaining_crtc,
        test_partial_submission_defers_fallback_until_abort,
        test_partial_submission_requests_scanout_rollback,
        test_missing_reference_event_aborts,
        test_unflip_without_reference_crtc_completes,
        test_no_accepted_submission_leaves_event_to_rollback_path,
        test_pending_old_and_target_are_protected_until_physical_event,
        test_late_physical_event_completes_after_logical_abort,
        test_old_stream_event_cannot_complete_new_submission,
        test_wrong_sequence_event_cannot_complete_submission,
        test_unaccepted_event_cannot_advance_scanout,
        test_late_event_uses_observed_scanout_after_newer_modeset,
        test_event_query_failure_does_not_guess_scanout,
        test_current_scanout_blocks_fb_retirement,
        test_retirement_rejects_stale_stream_without_querying,
        test_retirement_waits_for_current_scanout,
        test_retirement_waits_for_pending_pageflip_target,
        test_retirement_waits_for_crtc_query_failure,
        test_retirement_live_query_covers_missing_scanout_cache,
        test_retirement_waits_for_plane_query_failure,
        test_retirement_waits_for_active_plane,
        test_retirement_allows_unreferenced_fb_after_all_queries,
        test_retirement_rejects_zero_fb,
        test_stream_id_advance_skips_zero,
        test_pending_event_requires_matching_stream_and_sequence,
        test_old_stream_pending_fb_does_not_pin_reopened_stream,
        test_passed_fd_reddup_preserves_pending_event_identity,
        test_real_stream_close_rejects_old_pending_event,
        test_passed_fd_reddup_keeps_stream_id_on_reopen,
        test_replacing_live_fd_advances_stream_id,
        test_first_fd_open_initializes_stream_id,
        test_dpms_need_modeset_only_cleared_after_commit,
        test_modeset_batch_suppresses_reentrant_drain,
        test_modeset_drain_ignores_other_screens,
        test_shared_pixmap_flip_resume_after_failed_transition,
        test_shared_pixmap_flip_reset_only_for_active_hw_modeset,
        NULL,
    };

    return testfuncs;
}
