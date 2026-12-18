/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */

#undef NDEBUG

#include <dix-config.h>

#include <stddef.h>
#include <assert.h>

#include "Xext/iris/iris_lease_state.h"
#include "tests-common.h"

typedef struct {
    void *buffer;
    unsigned int calls;
} IrisLeaseDestroyTestRec;

static bool
iris_lease_test_destroy_buffer(void *closure, void *buffer)
{
    IrisLeaseDestroyTestRec *test = closure;

    assert(buffer == test->buffer);
    return ++test->calls > 1;
}

static void
test_lease_buffer_destroy_failure_is_retryable(void)
{
    int token;
    IrisLeaseDestroyTestRec test = { .buffer = &token };
    void *buffer = &token;

    assert(!IrisLeaseDestroyBuffer(&buffer, iris_lease_test_destroy_buffer,
                                   &test));
    assert(buffer == &token);
    assert(test.calls == 1);
    assert(IrisLeaseDestroyBuffer(&buffer, iris_lease_test_destroy_buffer,
                                  &test));
    assert(buffer == NULL);
    assert(test.calls == 2);
}

static void
test_lease_abort_before_publication_is_retryable(void)
{
    IrisLeaseProtocolStateRec lease;

    IrisLeaseProtocolInit(&lease);
    assert(IrisLeaseProtocolCanPublishFDs(&lease));
    assert(IrisLeaseProtocolAbort(&lease, false) == IRIS_LEASE_ABORT_RETRYABLE);
    assert(lease.state == IRIS_LEASE_PROTOCOL_ABORTED);
    assert(!IrisLeaseProtocolCanPublishFDs(&lease));
    assert(!IrisLeaseProtocolCommit(&lease));
}

static void
test_lease_partial_publication_quarantines(void)
{
    IrisLeaseProtocolStateRec lease;

    IrisLeaseProtocolInit(&lease);
    assert(IrisLeaseProtocolAbort(&lease, true) == IRIS_LEASE_ABORT_QUARANTINE);
    assert(lease.state == IRIS_LEASE_PROTOCOL_QUARANTINED);
    assert(!IrisLeaseProtocolCanPublishFDs(&lease));
    assert(!IrisLeaseProtocolCanCommit(&lease));
}

typedef struct {
    unsigned int calls;
    unsigned int fail_at;
    int attempted[4];
} IrisLeasePublishTestRec;

static bool
iris_lease_test_publish_fd(void *closure, int fd)
{
    IrisLeasePublishTestRec *test = closure;
    unsigned int call = test->calls++;

    test->attempted[call] = fd;
    return call != test->fail_at;
}

static void
test_lease_fd_publication_sends_objects_then_fence(void)
{
    IrisLeaseProtocolStateRec lease;
    IrisLeasePublishTestRec publish = { .fail_at = 3 };
    const int object_fds[] = { 17, 18 };

    IrisLeaseProtocolInit(&lease);
    assert(IrisLeaseProtocolPublishFDs(&lease, object_fds, 2, 19,
                                       iris_lease_test_publish_fd, &publish));
    assert(publish.calls == 3);
    assert(publish.attempted[0] == 17);
    assert(publish.attempted[1] == 18);
    assert(publish.attempted[2] == 19);
    assert(lease.state == IRIS_LEASE_PROTOCOL_PREPARED);
    assert(IrisLeaseProtocolCanCommit(&lease));
}

static void
test_lease_fd_publication_failure_quarantines_each_prefix(void)
{
    unsigned int fail_at;

    for (fail_at = 0; fail_at < 3; fail_at++) {
        IrisLeaseProtocolStateRec lease;
        IrisLeasePublishTestRec publish = { .fail_at = fail_at };
        const int object_fds[] = { 17, 18 };

        IrisLeaseProtocolInit(&lease);
        assert(!IrisLeaseProtocolPublishFDs(&lease, object_fds, 2, 19,
                                            iris_lease_test_publish_fd,
                                            &publish));
        assert(publish.calls == fail_at + 1);
        assert(lease.state == IRIS_LEASE_PROTOCOL_QUARANTINED);
        assert(!IrisLeaseProtocolCanPublishFDs(&lease));
        assert(!IrisLeaseProtocolCanCommit(&lease));
    }
}

static void
test_lease_fd_publication_rejects_invalid_inputs(void)
{
    IrisLeaseProtocolStateRec lease;
    IrisLeasePublishTestRec publish = { .fail_at = 3 };
    const int object_fds[] = { 17, 18 };

    IrisLeaseProtocolInit(&lease);
    assert(!IrisLeaseProtocolPublishFDs(&lease, object_fds, 0, 19,
                                        iris_lease_test_publish_fd, &publish));
    assert(!lease.publication_attempted);
    assert(!IrisLeaseProtocolPublishFDs(&lease, object_fds, 2, -1,
                                        iris_lease_test_publish_fd, &publish));
    assert(!lease.publication_attempted);
    {
        const int invalid_object_fds[] = { 17, -1 };

        assert(!IrisLeaseProtocolPublishFDs(&lease, invalid_object_fds, 2, 19,
                                            iris_lease_test_publish_fd,
                                            &publish));
        assert(!lease.publication_attempted);
        assert(publish.calls == 0);
    }
    assert(!IrisLeaseProtocolPublishFDs(&lease, object_fds, 2, 19, NULL,
                                        &publish));
    assert(!lease.publication_attempted);
}

static void
test_lease_fd_publication_failure_quarantines(void)
{
    IrisLeaseProtocolStateRec lease;

    IrisLeaseProtocolInit(&lease);
    assert(!IrisLeaseProtocolPublicationFailed(&lease));
    assert(IrisLeaseProtocolBeginPublication(&lease));
    assert(IrisLeaseProtocolPublicationFailed(&lease));
    assert(lease.state == IRIS_LEASE_PROTOCOL_QUARANTINED);
    assert(!IrisLeaseProtocolPublicationFailed(&lease));
    assert(!IrisLeaseProtocolCanPublishFDs(&lease));
    assert(!IrisLeaseProtocolCanCommit(&lease));
}

static void
test_lease_definite_abort_allows_new_reservation(void)
{
    IrisLeaseProtocolStateRec aborted, retry;

    IrisLeaseProtocolInit(&aborted);
    assert(IrisLeaseProtocolAbort(&aborted, false) == IRIS_LEASE_ABORT_RETRYABLE);
    assert(aborted.state == IRIS_LEASE_PROTOCOL_ABORTED);

    IrisLeaseProtocolInit(&retry);
    assert(IrisLeaseProtocolBeginPublication(&retry));
    assert(IrisLeaseProtocolMarkFDsSent(&retry));
    assert(IrisLeaseProtocolCommit(&retry));
    assert(retry.state == IRIS_LEASE_PROTOCOL_COMMITTED);
}

static void
test_lease_attempted_publication_cannot_be_retried(void)
{
    IrisLeaseProtocolStateRec lease;

    IrisLeaseProtocolInit(&lease);
    assert(IrisLeaseProtocolBeginPublication(&lease));
    assert(lease.publication_attempted);
    assert(!IrisLeaseProtocolCanPublishFDs(&lease));
    assert(!IrisLeaseProtocolBeginPublication(&lease));
    assert(IrisLeaseProtocolAbort(&lease, false) == IRIS_LEASE_ABORT_QUARANTINE);
    assert(lease.state == IRIS_LEASE_PROTOCOL_QUARANTINED);
}

static void
test_lease_commit_requires_complete_fd_publication(void)
{
    IrisLeaseProtocolStateRec lease;

    IrisLeaseProtocolInit(&lease);
    assert(!IrisLeaseProtocolCanCommit(&lease));
    assert(!IrisLeaseProtocolCommit(&lease));
    assert(IrisLeaseProtocolBeginPublication(&lease));
    assert(!IrisLeaseProtocolCanCommit(&lease));
    assert(!IrisLeaseProtocolCommit(&lease));
    assert(IrisLeaseProtocolMarkFDsSent(&lease));
    assert(IrisLeaseProtocolCanCommit(&lease));
    assert(IrisLeaseProtocolCommit(&lease));
    assert(lease.state == IRIS_LEASE_PROTOCOL_COMMITTED);
    assert(!IrisLeaseProtocolCommit(&lease));
}

static void
test_lease_context_destruction_respects_publication_state(void)
{
    IrisLeaseProtocolStateRec unpublished, published, committed, quarantined;

    IrisLeaseProtocolInit(&unpublished);
    assert(IrisLeaseProtocolContextDestroyed(&unpublished) ==
           IRIS_LEASE_CONTEXT_DROP_UNPUBLISHED);
    assert(unpublished.state == IRIS_LEASE_PROTOCOL_ABORTED);

    IrisLeaseProtocolInit(&published);
    assert(IrisLeaseProtocolBeginPublication(&published));
    assert(IrisLeaseProtocolContextDestroyed(&published) ==
           IRIS_LEASE_CONTEXT_QUARANTINE);
    assert(published.state == IRIS_LEASE_PROTOCOL_QUARANTINED);

    IrisLeaseProtocolInit(&published);
    assert(IrisLeaseProtocolBeginPublication(&published));
    assert(IrisLeaseProtocolMarkFDsSent(&published));
    assert(IrisLeaseProtocolContextDestroyed(&published) ==
           IRIS_LEASE_CONTEXT_QUARANTINE);
    assert(published.state == IRIS_LEASE_PROTOCOL_QUARANTINED);

    IrisLeaseProtocolInit(&committed);
    assert(IrisLeaseProtocolBeginPublication(&committed));
    assert(IrisLeaseProtocolMarkFDsSent(&committed));
    assert(IrisLeaseProtocolCommit(&committed));
    assert(IrisLeaseProtocolContextDestroyed(&committed) ==
           IRIS_LEASE_CONTEXT_KEEP_COMMITTED);
    assert(committed.state == IRIS_LEASE_PROTOCOL_COMMITTED);

    IrisLeaseProtocolInit(&quarantined);
    IrisLeaseProtocolQuarantine(&quarantined);
    assert(IrisLeaseProtocolContextDestroyed(&quarantined) ==
           IRIS_LEASE_CONTEXT_KEEP_QUARANTINED);
}

static void
test_lease_context_destruction_quarantines_retained_terminal_records(void)
{
    IrisLeaseProtocolStateRec aborted, released;

    IrisLeaseProtocolInit(&aborted);
    assert(IrisLeaseProtocolAbort(&aborted, false) == IRIS_LEASE_ABORT_RETRYABLE);
    assert(IrisLeaseProtocolContextDestroyed(&aborted) ==
           IRIS_LEASE_CONTEXT_KEEP_QUARANTINED);
    assert(aborted.state == IRIS_LEASE_PROTOCOL_QUARANTINED);

    IrisLeaseProtocolInit(&released);
    assert(IrisLeaseProtocolBeginPublication(&released));
    assert(IrisLeaseProtocolMarkFDsSent(&released));
    assert(IrisLeaseProtocolCommit(&released));
    assert(IrisLeaseProtocolRelease(&released, true));
    assert(IrisLeaseProtocolContextDestroyed(&released) ==
           IRIS_LEASE_CONTEXT_KEEP_QUARANTINED);
    assert(released.state == IRIS_LEASE_PROTOCOL_QUARANTINED);
}

static void
test_lease_client_disconnect_quarantines_committed_lease(void)
{
    IrisLeaseProtocolStateRec committed, prepared;

    IrisLeaseProtocolInit(&committed);
    assert(IrisLeaseProtocolBeginPublication(&committed));
    assert(IrisLeaseProtocolMarkFDsSent(&committed));
    assert(IrisLeaseProtocolCommit(&committed));
    IrisLeaseProtocolClientGone(&committed);
    assert(committed.state == IRIS_LEASE_PROTOCOL_QUARANTINED);

    IrisLeaseProtocolInit(&prepared);
    IrisLeaseProtocolClientGone(&prepared);
    assert(prepared.state == IRIS_LEASE_PROTOCOL_QUARANTINED);
}

static void
test_lease_release_requires_commit_and_quarantines_failures(void)
{
    IrisLeaseProtocolStateRec lease;

    IrisLeaseProtocolInit(&lease);
    assert(!IrisLeaseProtocolCanRelease(&lease));
    assert(!IrisLeaseProtocolRelease(&lease, true));
    assert(IrisLeaseProtocolBeginPublication(&lease));
    assert(IrisLeaseProtocolMarkFDsSent(&lease));
    assert(IrisLeaseProtocolCommit(&lease));
    assert(IrisLeaseProtocolCanRelease(&lease));
    assert(IrisLeaseProtocolRelease(&lease, false));
    assert(lease.state == IRIS_LEASE_PROTOCOL_QUARANTINED);
    assert(!IrisLeaseProtocolCanRelease(&lease));
}

static void
test_lease_successful_release_is_terminal(void)
{
    IrisLeaseProtocolStateRec lease;

    IrisLeaseProtocolInit(&lease);
    assert(IrisLeaseProtocolBeginPublication(&lease));
    assert(IrisLeaseProtocolMarkFDsSent(&lease));
    assert(IrisLeaseProtocolCommit(&lease));
    assert(IrisLeaseProtocolRelease(&lease, true));
    assert(lease.state == IRIS_LEASE_PROTOCOL_RELEASED);
    assert(!IrisLeaseProtocolRelease(&lease, true));
    IrisLeaseProtocolQuarantine(&lease);
    assert(lease.state == IRIS_LEASE_PROTOCOL_QUARANTINED);
    assert(!IrisLeaseProtocolCanRelease(&lease));
}

const testfunc_t *
iris_lease_state_test(void)
{
    static const testfunc_t testfuncs[] = {
        test_lease_buffer_destroy_failure_is_retryable,
        test_lease_abort_before_publication_is_retryable,
        test_lease_partial_publication_quarantines,
        test_lease_fd_publication_failure_quarantines,
        test_lease_fd_publication_sends_objects_then_fence,
        test_lease_fd_publication_failure_quarantines_each_prefix,
        test_lease_fd_publication_rejects_invalid_inputs,
        test_lease_definite_abort_allows_new_reservation,
        test_lease_attempted_publication_cannot_be_retried,
        test_lease_commit_requires_complete_fd_publication,
        test_lease_context_destruction_respects_publication_state,
        test_lease_context_destruction_quarantines_retained_terminal_records,
        test_lease_client_disconnect_quarantines_committed_lease,
        test_lease_release_requires_commit_and_quarantines_failures,
        test_lease_successful_release_is_terminal,
        NULL,
    };

    return testfuncs;
}
