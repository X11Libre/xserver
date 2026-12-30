/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#ifndef _XLIBRE_XSERVER_IRIS_LEASE_STATE_H
#define _XLIBRE_XSERVER_IRIS_LEASE_STATE_H

#include <stdbool.h>

typedef enum {
    IRIS_LEASE_PROTOCOL_PREPARED,
    IRIS_LEASE_PROTOCOL_COMMITTED,
    IRIS_LEASE_PROTOCOL_QUARANTINED,
    IRIS_LEASE_PROTOCOL_ABORTED,
    IRIS_LEASE_PROTOCOL_RELEASED,
} IrisLeaseProtocolState;

typedef struct {
    IrisLeaseProtocolState state;
    bool publication_attempted;
    bool fds_sent;
} IrisLeaseProtocolStateRec;

typedef enum {
    IRIS_LEASE_ABORT_INVALID,
    IRIS_LEASE_ABORT_RETRYABLE,
    IRIS_LEASE_ABORT_QUARANTINE,
} IrisLeaseAbortDisposition;

typedef enum {
    IRIS_LEASE_CONTEXT_DROP_UNPUBLISHED,
    IRIS_LEASE_CONTEXT_QUARANTINE,
    IRIS_LEASE_CONTEXT_KEEP_COMMITTED,
    IRIS_LEASE_CONTEXT_KEEP_QUARANTINED,
} IrisLeaseContextDisposition;

typedef bool (*IrisLeasePublishFDProc)(void *closure, int fd);
typedef bool (*IrisLeaseDestroyBufferProc)(void *closure, void *buffer);

/**
 * Destroy a producer buffer without losing its handle on failure.
 * The callback must leave the buffer fully intact when it returns false.
 */
bool IrisLeaseDestroyBuffer(void **buffer, IrisLeaseDestroyBufferProc destroy,
                            void *closure);

/** Initialize a newly prepared lease before descriptor publication. */
void IrisLeaseProtocolInit(IrisLeaseProtocolStateRec *lease);

/** Check whether descriptor publication can begin exactly once. */
bool IrisLeaseProtocolCanPublishFDs(const IrisLeaseProtocolStateRec *lease);

/** Record the first descriptor-publication attempt. */
bool IrisLeaseProtocolBeginPublication(IrisLeaseProtocolStateRec *lease);

/** Publish object FDs followed by the producer fence.
 * Quarantine any prefix failure.
 */
bool IrisLeaseProtocolPublishFDs(IrisLeaseProtocolStateRec *lease,
                                 const int *object_fds,
                                 unsigned int object_count,
                                 int producer_fence_fd,
                                 IrisLeasePublishFDProc publish_fd,
                                 void *closure);

/** Record successful publication of every object and producer-fence FD. */
bool IrisLeaseProtocolMarkFDsSent(IrisLeaseProtocolStateRec *lease);

/** Check whether a fully published lease may be committed. */
bool IrisLeaseProtocolCanCommit(const IrisLeaseProtocolStateRec *lease);

/** Commit only after publication has been attempted and all FDs were sent. */
bool IrisLeaseProtocolCommit(IrisLeaseProtocolStateRec *lease);

/** Abort safely before publication, or quarantine after any uncertain publication. */
IrisLeaseAbortDisposition IrisLeaseProtocolAbort(
    IrisLeaseProtocolStateRec *lease, bool partially_published);

/** Quarantine a lease after any FD publication attempt fails. */
bool IrisLeaseProtocolPublicationFailed(IrisLeaseProtocolStateRec *lease);

/** Apply Context teardown semantics without dropping committed leases. */
IrisLeaseContextDisposition IrisLeaseProtocolContextDestroyed(
    IrisLeaseProtocolStateRec *lease);

/** Quarantine every outstanding lease when its owning client disconnects. */
void IrisLeaseProtocolClientGone(IrisLeaseProtocolStateRec *lease);

/** Check whether a committed lease can accept a Release. */
bool IrisLeaseProtocolCanRelease(const IrisLeaseProtocolStateRec *lease);

/** Complete Release or quarantine after failed synchronization. */
bool IrisLeaseProtocolRelease(IrisLeaseProtocolStateRec *lease,
                              bool synchronization_succeeded);

/** Move a retained lease to quarantine, including inconsistent terminal records. */
void IrisLeaseProtocolQuarantine(IrisLeaseProtocolStateRec *lease);

#endif /* _XLIBRE_XSERVER_IRIS_LEASE_STATE_H */
