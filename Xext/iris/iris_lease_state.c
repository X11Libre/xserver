/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */

#include <dix-config.h>

#include <stddef.h>

#include "Xext/iris/iris_lease_state.h"

bool
IrisLeaseDestroyBuffer(void **buffer, IrisLeaseDestroyBufferProc destroy,
                       void *closure)
{
    if (!buffer || !*buffer || !destroy || !destroy(closure, *buffer)) {
        return false;
    }

    *buffer = NULL;
    return true;
}

void
IrisLeaseProtocolInit(IrisLeaseProtocolStateRec *lease)
{
    if (!lease) {
        return;
    }

    lease->state = IRIS_LEASE_PROTOCOL_PREPARED;
    lease->publication_attempted = false;
    lease->fds_sent = false;
}

bool
IrisLeaseProtocolCanPublishFDs(const IrisLeaseProtocolStateRec *lease)
{
    return lease && lease->state == IRIS_LEASE_PROTOCOL_PREPARED &&
        !lease->publication_attempted && !lease->fds_sent;
}

bool
IrisLeaseProtocolBeginPublication(IrisLeaseProtocolStateRec *lease)
{
    if (!IrisLeaseProtocolCanPublishFDs(lease)) {
        return false;
    }

    lease->publication_attempted = true;
    return true;
}

bool
IrisLeaseProtocolPublishFDs(IrisLeaseProtocolStateRec *lease,
                            const int *object_fds,
                            unsigned int object_count,
                            int producer_fence_fd,
                            IrisLeasePublishFDProc publish_fd,
                            void *closure)
{
    unsigned int i;

    if (!lease || !object_fds || !object_count || producer_fence_fd < 0 ||
        !publish_fd) {
        return false;
    }

    for (i = 0; i < object_count; i++) {
        if (object_fds[i] < 0) {
            return false;
        }
    }

    if (!IrisLeaseProtocolBeginPublication(lease)) {
        return false;
    }

    for (i = 0; i < object_count; i++) {
        if (!publish_fd(closure, object_fds[i])) {
            IrisLeaseProtocolPublicationFailed(lease);
            return false;
        }
    }

    if (!publish_fd(closure, producer_fence_fd)) {
        IrisLeaseProtocolPublicationFailed(lease);
        return false;
    }

    if (!IrisLeaseProtocolMarkFDsSent(lease)) {
        IrisLeaseProtocolQuarantine(lease);
        return false;
    }

    return true;
}

bool
IrisLeaseProtocolMarkFDsSent(IrisLeaseProtocolStateRec *lease)
{
    if (!lease || lease->state != IRIS_LEASE_PROTOCOL_PREPARED ||
        !lease->publication_attempted || lease->fds_sent) {
        return false;
    }

    lease->fds_sent = true;
    return true;
}

bool
IrisLeaseProtocolCanCommit(const IrisLeaseProtocolStateRec *lease)
{
    return lease && lease->state == IRIS_LEASE_PROTOCOL_PREPARED &&
        lease->publication_attempted && lease->fds_sent;
}

bool
IrisLeaseProtocolCommit(IrisLeaseProtocolStateRec *lease)
{
    if (!IrisLeaseProtocolCanCommit(lease)) {
        return false;
    }

    lease->state = IRIS_LEASE_PROTOCOL_COMMITTED;
    return true;
}

IrisLeaseAbortDisposition
IrisLeaseProtocolAbort(IrisLeaseProtocolStateRec *lease, bool partially_published)
{
    if (!lease || lease->state != IRIS_LEASE_PROTOCOL_PREPARED) {
        return IRIS_LEASE_ABORT_INVALID;
    }

    if (partially_published || lease->publication_attempted) {
        lease->state = IRIS_LEASE_PROTOCOL_QUARANTINED;
        return IRIS_LEASE_ABORT_QUARANTINE;
    }

    lease->state = IRIS_LEASE_PROTOCOL_ABORTED;
    return IRIS_LEASE_ABORT_RETRYABLE;
}

bool
IrisLeaseProtocolPublicationFailed(IrisLeaseProtocolStateRec *lease)
{
    if (!lease || lease->state != IRIS_LEASE_PROTOCOL_PREPARED ||
        !lease->publication_attempted) {
        return false;
    }

    lease->state = IRIS_LEASE_PROTOCOL_QUARANTINED;
    return true;
}

IrisLeaseContextDisposition
IrisLeaseProtocolContextDestroyed(IrisLeaseProtocolStateRec *lease)
{
    if (!lease) {
        return IRIS_LEASE_CONTEXT_KEEP_QUARANTINED;
    }

    switch (lease->state) {
    case IRIS_LEASE_PROTOCOL_PREPARED:
        if (lease->publication_attempted) {
            lease->state = IRIS_LEASE_PROTOCOL_QUARANTINED;
            return IRIS_LEASE_CONTEXT_QUARANTINE;
        }
        lease->state = IRIS_LEASE_PROTOCOL_ABORTED;
        return IRIS_LEASE_CONTEXT_DROP_UNPUBLISHED;
    case IRIS_LEASE_PROTOCOL_COMMITTED:
        return IRIS_LEASE_CONTEXT_KEEP_COMMITTED;
    case IRIS_LEASE_PROTOCOL_QUARANTINED:
        return IRIS_LEASE_CONTEXT_KEEP_QUARANTINED;
    case IRIS_LEASE_PROTOCOL_ABORTED:
    case IRIS_LEASE_PROTOCOL_RELEASED:
        IrisLeaseProtocolQuarantine(lease);
        return IRIS_LEASE_CONTEXT_KEEP_QUARANTINED;
    }

    return IRIS_LEASE_CONTEXT_KEEP_QUARANTINED;
}

void
IrisLeaseProtocolClientGone(IrisLeaseProtocolStateRec *lease)
{
    IrisLeaseProtocolQuarantine(lease);
}

bool
IrisLeaseProtocolCanRelease(const IrisLeaseProtocolStateRec *lease)
{
    return lease && lease->state == IRIS_LEASE_PROTOCOL_COMMITTED;
}

bool
IrisLeaseProtocolRelease(IrisLeaseProtocolStateRec *lease,
                         bool synchronization_succeeded)
{
    if (!IrisLeaseProtocolCanRelease(lease)) {
        return false;
    }

    lease->state = synchronization_succeeded ?
        IRIS_LEASE_PROTOCOL_RELEASED : IRIS_LEASE_PROTOCOL_QUARANTINED;
    return true;
}

void
IrisLeaseProtocolQuarantine(IrisLeaseProtocolStateRec *lease)
{
    if (!lease) {
        return;
    }

    lease->state = IRIS_LEASE_PROTOCOL_QUARANTINED;
}
