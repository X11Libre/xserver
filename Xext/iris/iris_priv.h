/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#ifndef _XLIBRE_XSERVER_IRIS_PRIV_H
#define _XLIBRE_XSERVER_IRIS_PRIV_H

#include <stdbool.h>
#include <stdint.h>

#include <X11/X.h>

#include "include/xlibre_ptrtypes.h"
#include "include/pixmap.h"
#include "Xext/iris/iris_color.h"

typedef struct _IrisContextRec *IrisContextPtr;
typedef struct _IrisSurfaceRec *IrisSurfacePtr;
typedef struct _IrisSurfaceEpochRec *IrisSurfaceEpochPtr;
typedef struct _IrisImageDescriptionRec *IrisImageDescriptionPtr;
typedef struct _IrisPixelFormatRec *IrisPixelFormatPtr;
typedef struct _IrisSourceSnapshotRec *IrisSourceSnapshotPtr;
typedef struct _IrisFrameGenerationRec *IrisFrameGenerationPtr;

typedef struct {
    unsigned int width;
    unsigned int height;
    int16_t x;
    int16_t y;
    uint16_t border_width;
} IrisWindowGeometryRec;

typedef struct {
    uint64_t context_incarnation;
    uint64_t surface_incarnation;
    uint64_t generation_number;
    XID window;
} IrisFrameGenerationIdentityRec;

#define IRIS_BUFFER_MAX_PLANES 4
#define IRIS_BUFFER_MAX_OBJECTS 4

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t fourcc;
    uint64_t modifier;
    uint32_t plane_count;
    uint32_t object_count;
    int object_fds[IRIS_BUFFER_MAX_OBJECTS];
    uint32_t strides[IRIS_BUFFER_MAX_PLANES];
    uint32_t offsets[IRIS_BUFFER_MAX_PLANES];
    uint32_t object_index[IRIS_BUFFER_MAX_PLANES];
    int producer_fence_fd;
} IrisBufferExportRec;

/**
 * Validate an exported buffer description before any FD is published.
 * Every object must be referenced by at least one plane; unused object FDs
 * are not part of the export contract.
 */
void IrisBufferExportClose(IrisBufferExportRec *export);
bool IrisBufferExportValidate(const IrisBufferExportRec *export);

/** Destroy opaque data owned by an IRIS object. */
typedef void (*IrisObjectDestroyProc)(void *data);

/**
 * Validate that a Pixmap's actual storage layout matches a PixelFormat.
 *
 * The callback must validate the complete format contract; depth and bpp
 * alone are not sufficient to establish color-component semantics.
 */
typedef bool (*IrisPixelFormatMatchesPixmapProc)(PixmapPtr pixmap, void *data);

/**
 * Capabilities required before a backend may admit an IRIS Surface.
 *
 * IRIS_SURFACE_CAP_REQUIRED is conjunctive: a backend must not set the full
 * mask until all listed properties are implemented and end-to-end tested.
 */
enum IrisSurfaceCapability {
    IRIS_SURFACE_CAP_QUEUE_DRAIN = 1u << 0,
    IRIS_SURFACE_CAP_SOURCE_WRITE_COVERAGE = 1u << 1,
    IRIS_SURFACE_CAP_SOURCE_REVISION_ORDERING = 1u << 2,
    IRIS_SURFACE_CAP_DIRECT_WRITER_EXCLUSION = 1u << 3,
    IRIS_SURFACE_CAP_FP16_TRANSFORM = 1u << 4,
    IRIS_SURFACE_CAP_PRODUCER_COMPLETION = 1u << 5,
    IRIS_SURFACE_CAP_CONSUMER_RELEASE = 1u << 6,
    IRIS_SURFACE_CAP_PHYSICAL_LIFETIME = 1u << 7,
};

#define IRIS_SURFACE_CAP_REQUIRED \
    (IRIS_SURFACE_CAP_QUEUE_DRAIN | IRIS_SURFACE_CAP_SOURCE_WRITE_COVERAGE | \
     IRIS_SURFACE_CAP_SOURCE_REVISION_ORDERING | \
     IRIS_SURFACE_CAP_DIRECT_WRITER_EXCLUSION | \
     IRIS_SURFACE_CAP_FP16_TRANSFORM | \
     IRIS_SURFACE_CAP_PRODUCER_COMPLETION | \
     IRIS_SURFACE_CAP_CONSUMER_RELEASE | IRIS_SURFACE_CAP_PHYSICAL_LIFETIME)

/**
 * Register IRIS DIX private keys before DDX screen initialization.
 *
 * @return true on success.
 */
bool IrisPrivateInit(void);

/**
 * Initialize IRIS resources and register Window lifecycle hooks.
 *
 * @return true on success.
 */
bool IrisInit(void);

/**
 * Return the current session/server-wide relative-light rendering policy.
 * The v1 default is 203 cd/m2; no runtime setter is exposed yet.
 */
_X_EXPORT bool IrisRenderingPolicyGet(IrisRenderingPolicyRec *policy);

/**
 * Register the backend's synchronous queue-drain callback for a Screen.
 *
 * @param screen Screen whose GLAMOR queue is drained.
 * @param finish Callback returning true only when the queue was drained.
 * @return true if the callback was registered.
 */
_X_EXPORT bool IrisScreenRegisterQueueDrain(ScreenPtr screen,
                                            bool (*finish)(ScreenPtr));

/**
 * Register the backend processor for immutable source snapshots.
 *
 * The callback takes ownership of its snapshot on true. It must call
 * IrisSourceSnapshotProducerComplete() after GPU production. On success, it
 * must publish with IrisSourceSnapshotPublish() or abandon with
 * IrisSourceSnapshotAbort(); on producer failure, the completion call retires
 * the job directly. All calls run on the X server thread. Quiesce must
 * complete/cancel all jobs, release consumer generations and prevent new jobs
 * before returning true. On false, the processor must neither retain nor
 * complete the snapshot. On true, it owns one snapshot reference and must
 * release it with IrisSourceSnapshotUnref() after completion.
 */
_X_EXPORT bool IrisScreenRegisterSnapshotProcessor(
    ScreenPtr screen, bool (*process)(IrisSourceSnapshotPtr),
    bool (*quiesce)(ScreenPtr));

/**
 * Register backend buffer export, ordered consumer-fence, and safe-destroy callbacks.
 * Export returns owned FDs; release-fence callback takes ownership on every path.
 * destroy_buffer drops the producer object without reusing its storage; exported
 * DMA-BUF references must remain independently valid until their owners close them.
 * On false it must leave the producer object fully intact, perform no partial
 * destruction or ownership transfer, and retain ownership; retrying the callback
 * with the same object must be safe. On true it must have completed destruction
 * and relinquished ownership.
 */
_X_EXPORT bool IrisScreenRegisterBufferHandoff(
    ScreenPtr screen,
    bool (*export_buffer)(ScreenPtr, void *, IrisBufferExportRec *),
    bool (*queue_release_fence)(ScreenPtr, int),
    bool (*destroy_buffer)(ScreenPtr, void *));

/**
 * Prepare acquisition of an exact pending Generation. Pending generations are
 * retained in a bounded per-Surface window until acquired, superseded, or revoked.
 * After Prepare, call SendAcquireFDs, queue the ordinary descriptor reply, and
 * call Commit only after the reply succeeds. Any failure after an FD-send
 * attempt must abort/quarantine; a definite failure before SendAcquireFDs may
 * abort without quarantine. Export FDs are borrowed
 * from the pending reservation. Commit closes server copies after complete FD
 * publication; abort closes them, and partial publication quarantines the
 * Generation.
 */
/**
 * Look up and retain one still-pending generation announced by a Context.
 * The caller owns the returned reference and must unref it.
 */
_X_EXPORT IrisFrameGenerationPtr IrisFrameGenerationLookup(
    IrisContextPtr context, uint64_t surface_incarnation,
    uint64_t generation_number);

_X_EXPORT bool IrisFrameGenerationPrepareAcquire(
    ClientPtr owner, IrisContextPtr context,
    IrisFrameGenerationPtr generation, uint64_t *token,
    IrisBufferExportRec *export);
/**
 * Queue a CLOEXEC duplicate of an exported FD. On success Xtrans owns the
 * duplicate; the caller retains ownership of the original descriptor.
 */
bool IrisQueueFDToClient(ClientPtr owner, int fd);

/**
 * Send all exported object FDs followed by the producer-fence FD using the
 * existing Xtrans FIFO. The Lease retains local copies; a failed send
 * quarantines the generation because publication may be partial.
 */
_X_EXPORT bool IrisFrameGenerationSendAcquireFDs(ClientPtr owner, uint64_t token);
_X_EXPORT bool IrisFrameGenerationCommitAcquire(ClientPtr owner, uint64_t token);
_X_EXPORT bool IrisFrameGenerationAbortAcquire(ClientPtr owner, uint64_t token,
                                                bool partially_published);

/**
 * Release a committed Lease. For NO_USE pass release_fence_fd=-1; otherwise
 * ownership of the release fence FD transfers to the backend on every path.
 * Failed fence import quarantines the Generation.
 */
_X_EXPORT bool IrisFrameGenerationRelease(ClientPtr owner, uint64_t token,
                                           bool no_use, int release_fence_fd);

/**
 * Quiesce pending snapshot jobs and unregister the Screen backend.
 *
 * A false result means the caller must abort backend teardown.
 *
 * @param screen Screen being closed.
 * @return true when no callback or job can outlive the backend registration.
 */
_X_EXPORT bool IrisScreenUnregisterQueueDrain(ScreenPtr screen);

/**
 * Drain a registered Screen queue if its GLAMOR state is initialized.
 *
 * @param screen Screen to drain.
 * @return true if a registered callback successfully drained it.
 */
_X_EXPORT bool IrisScreenFinishIfInitialized(ScreenPtr screen);

/**
 * Set the backend's audited Surface capabilities.
 *
 * The full required mask must only be set after source-write coverage,
 * ordering, writer exclusion, FP16 transforms, producer completion, consumer
 * release, and physical-storage lifetime are all implemented and tested.
 *
 * @param screen Screen whose capabilities are updated.
 * @param capabilities Capability bitmask.
 * @return true if the Screen is registered and the mask is valid.
 */
_X_EXPORT bool IrisScreenSetSurfaceCapabilities(ScreenPtr screen,
                                                 uint32_t capabilities);

/**
 * Return the currently registered capability mask for a Screen.
 *
 * @param screen Screen to query.
 * @return Capability bitmask, or zero when no backend is registered.
 */
_X_EXPORT uint32_t IrisScreenSurfaceCapabilities(ScreenPtr screen);

/**
 * Check whether every required Surface capability is present.
 *
 * @param screen Screen to query.
 * @return true only when the complete required mask is set.
 */
_X_EXPORT bool IrisScreenHasSurfaceCapability(ScreenPtr screen);

/**
 * Create an immutable ImageDescription object.
 *
 * Ownership of @p data transfers to the returned object. The data must remain
 * immutable until @p destroy is called when the final reference is released.
 *
 * @param data Opaque immutable description data.
 * @param destroy Optional destructor for @p data.
 * @return New object with one owned reference, or NULL on allocation failure.
 */
IrisImageDescriptionPtr IrisImageDescriptionCreate(void *data,
                                                    IrisObjectDestroyProc destroy);

/**
 * Create an immutable, validated parametric Color Description.
 *
 * @param description Complete source color semantics.
 * @return New object with one owned reference, or NULL if invalid/allocation fails.
 */
_X_EXPORT IrisImageDescriptionPtr IrisImageDescriptionCreateParametric(
    const IrisColorDescriptionRec *description);

/** @brief Return the borrowed parametric description, or NULL for opaque data. */
_X_EXPORT const IrisColorDescriptionRec *IrisImageDescriptionGetParametric(
    IrisImageDescriptionPtr desc);

/** @brief Retain an ImageDescription; returns NULL on refcount overflow. */
_X_EXPORT IrisImageDescriptionPtr IrisImageDescriptionRef(IrisImageDescriptionPtr desc);

/** @brief Release an owned ImageDescription reference. */
_X_EXPORT void IrisImageDescriptionUnref(IrisImageDescriptionPtr desc);

/**
 * Create an immutable PixelFormat with an explicit Pixmap-layout validator.
 *
 * Ownership of @p data transfers to the returned object. The matcher must
 * validate the complete physical/logical format contract and must not infer
 * channel layout from depth or bpp alone.
 *
 * @param matches Required callback validating a Pixmap against @p data.
 * @param data Opaque immutable PixelFormat data.
 * @param destroy Optional destructor for @p data.
 * @return New object with one owned reference, or NULL on failure.
 */
IrisPixelFormatPtr IrisPixelFormatCreate(IrisPixelFormatMatchesPixmapProc matches,
                                         void *data,
                                         IrisObjectDestroyProc destroy);

/**
 * Create an immutable packed UNORM PixelFormat with explicit channel layout.
 *
 * @param matches Callback validating the format against the actual Pixmap.
 * @param format Explicit packed channel layout; alpha presence is encoded
 *        by alpha_width, while alpha interpretation belongs to the Pixmap
 *        association.
 * @return New object with one owned reference, or NULL if invalid/allocation fails.
 */
_X_EXPORT IrisPixelFormatPtr IrisPixelFormatCreatePacked(
    IrisPixelFormatMatchesPixmapProc matches,
    const IrisPackedPixelFormatRec *format);

/** @brief Return the borrowed packed format, or NULL for opaque data. */
_X_EXPORT const IrisPackedPixelFormatRec *IrisPixelFormatGetPacked(
    IrisPixelFormatPtr format);

/** @brief Retain a PixelFormat; returns NULL on refcount overflow. */
_X_EXPORT IrisPixelFormatPtr IrisPixelFormatRef(IrisPixelFormatPtr format);

/** @brief Release an owned PixelFormat reference. */
_X_EXPORT void IrisPixelFormatUnref(IrisPixelFormatPtr format);

/**
 * Create the per-client context resource and claim its logical Screen.
 *
 * The returned pointer is resource-owned and borrowed by the caller.
 *
 * @param owner Client that owns the context.
 * @param id XID for the context resource.
 * @param screen Physical or logical Screen associated with the context.
 * @return Borrowed context pointer, or NULL if the claim/allocation fails.
 */
IrisContextPtr IrisContextCreate(ClientPtr owner, XID id, ScreenPtr screen);

/**
 * Look up a context owned by @p owner.
 *
 * @param owner Requesting client.
 * @param id Context resource XID.
 * @return Borrowed context pointer, or NULL if not found/accessible.
 */
IrisContextPtr IrisContextLookup(ClientPtr owner, XID id);

/**
 * Destroy a context resource and revoke all its Surface subscriptions.
 *
 * @param context Context to destroy.
 */
void IrisContextDestroy(IrisContextPtr context);

/**
 * Subscribe a manually redirected Window to an IRIS Surface.
 *
 * Admission requires the complete backend capability mask. The returned
 * pointer is borrowed; the Window private owns the subscription reference.
 *
 * @param context Owning IRIS context.
 * @param owner Client that owns the manual Composite redirection.
 * @param window Manually redirected Window.
 * @param desc Immutable ImageDescription.
 * @param format Immutable, explicitly validated PixelFormat.
 * @param alpha_mode Alpha interpretation for this Pixmap association.
 * @return Borrowed Surface pointer, or NULL if admission fails.
 */
IrisSurfacePtr IrisSurfaceSubscribe(IrisContextPtr context, ClientPtr owner,
                                    WindowPtr window,
                                    IrisImageDescriptionPtr desc,
                                    IrisPixelFormatPtr format,
                                    enum IrisAlphaMode alpha_mode);

/**
 * Revoke a Surface subscription and drop the Window-private reference.
 *
 * @param surface Surface to unsubscribe.
 */
void IrisSurfaceUnsubscribe(IrisSurfacePtr surface);

/**
 * Suspend a subscription, invalidate DRI2 buffers, and retire its current epoch.
 *
 * The subscription remains attached and may be rebound after realization or
 * backing replacement.
 *
 * @param surface Surface to suspend.
 */
_X_EXPORT void IrisSurfaceSuspend(IrisSurfacePtr surface);

/** @brief Retain a Surface; returns NULL on refcount overflow. */
_X_EXPORT IrisSurfacePtr IrisSurfaceRef(IrisSurfacePtr surface);

/** @brief Release an owned Surface reference. */
_X_EXPORT void IrisSurfaceUnref(IrisSurfacePtr surface);

/**
 * Return the Surface subscribed to a Window.
 *
 * @param drawable Drawable to inspect.
 * @return Borrowed Surface pointer, or NULL for non-Window/unsubscribed.
 */
_X_EXPORT IrisSurfacePtr IrisSurfaceForDrawable(DrawablePtr drawable);

/** @brief Retain an epoch; returns NULL on refcount overflow. */
_X_EXPORT IrisSurfaceEpochPtr IrisSurfaceEpochRef(IrisSurfaceEpochPtr epoch);

/** @brief Release an owned epoch reference. */
_X_EXPORT void IrisSurfaceEpochUnref(IrisSurfaceEpochPtr epoch);

/**
 * Begin an asynchronous read of the current epoch.
 *
 * This increments both the outstanding-read count and the epoch reference.
 * Every successful call must be paired with IrisSurfaceEpochEndRead().
 *
 * @param epoch Epoch to read.
 * @return true if the read was admitted.
 */
_X_EXPORT bool IrisSurfaceEpochBeginRead(IrisSurfaceEpochPtr epoch);

/**
 * Complete a read previously admitted by IrisSurfaceEpochBeginRead().
 *
 * @param epoch Epoch whose read has completed.
 */
_X_EXPORT void IrisSurfaceEpochEndRead(IrisSurfaceEpochPtr epoch);

/**
 * Check that an epoch is still current and attached to its original backing.
 *
 * @param surface Surface incarnation.
 * @param epoch Captured epoch.
 * @return true only if both Surface and storage identity still match.
 */
_X_EXPORT bool IrisSurfaceEpochIsCurrent(IrisSurfacePtr surface,
                                         IrisSurfaceEpochPtr epoch);

/** @brief Return the monotonically increasing epoch number, or zero for NULL. */
uint64_t IrisSurfaceEpochNumber(IrisSurfaceEpochPtr epoch);

/**
 * Return the epoch's borrowed ImageDescription reference.
 *
 * @param epoch Epoch to inspect.
 * @return Borrowed ImageDescription, or NULL.
 */
IrisImageDescriptionPtr IrisSurfaceEpochImageDescription(IrisSurfaceEpochPtr epoch);

/**
 * Return the epoch's borrowed PixelFormat reference.
 *
 * @param epoch Epoch to inspect.
 * @return Borrowed PixelFormat, or NULL.
 */
IrisPixelFormatPtr IrisSurfaceEpochPixelFormat(IrisSurfaceEpochPtr epoch);

/** @brief Return the alpha interpretation of an epoch's storage association. */
enum IrisAlphaMode IrisSurfaceEpochAlphaMode(IrisSurfaceEpochPtr epoch);

/**
 * Capture Surface and epoch references in a DRI2 buffer private.
 *
 * On success, non-NULL output pointers contain owned references that the
 * caller must release with IrisSurfaceUnref() and IrisSurfaceEpochUnref().
 *
 * @param drawable DRI2 drawable.
 * @param pixmap physical Pixmap backing the DRI2 buffer.
 * @param surface_out receives an owned Surface reference or NULL.
 * @param epoch_out receives an owned epoch reference or NULL.
 * @return true on success; false if format association/admission fails.
 */
_X_EXPORT bool IrisSurfaceCaptureDri2Buffer(DrawablePtr drawable, PixmapPtr pixmap,
                                            IrisSurfacePtr *surface_out,
                                            IrisSurfaceEpochPtr *epoch_out);

/**
 * Create a complete private source snapshot for the Surface's current dirty
 * revision. The source read is synchronously completed before this returns;
 * the returned snapshot is independent of subsequent Window writes.
 *
 * @param surface Active Surface with dirty source content.
 * @return Owned immutable snapshot, or NULL when clean, inactive, or failed.
 */
_X_EXPORT IrisSourceSnapshotPtr IrisSurfaceSnapshotCreate(IrisSurfacePtr surface);

/** @brief Retain an immutable source snapshot; returns NULL on overflow. */
_X_EXPORT IrisSourceSnapshotPtr IrisSourceSnapshotRef(IrisSourceSnapshotPtr snapshot);

/** @brief Release an owned source snapshot reference. */
_X_EXPORT void IrisSourceSnapshotUnref(IrisSourceSnapshotPtr snapshot);

/** @brief Return the borrowed private Pixmap containing the snapshot. */
_X_EXPORT PixmapPtr IrisSourceSnapshotPixmap(IrisSourceSnapshotPtr snapshot);

/** @brief Return the snapshot's borrowed ImageDescription. */
_X_EXPORT IrisImageDescriptionPtr IrisSourceSnapshotImageDescription(IrisSourceSnapshotPtr snapshot);

/** @brief Return the snapshot's borrowed PixelFormat. */
_X_EXPORT IrisPixelFormatPtr IrisSourceSnapshotPixelFormat(IrisSourceSnapshotPtr snapshot);

/** @brief Return the alpha interpretation captured by a source snapshot. */
_X_EXPORT enum IrisAlphaMode IrisSourceSnapshotAlphaMode(IrisSourceSnapshotPtr snapshot);

/** @brief Return the source dirty serial captured by this snapshot. */
uint64_t IrisSourceSnapshotRevision(IrisSourceSnapshotPtr snapshot);

/** @brief Return the Surface epoch captured by this snapshot. */
uint64_t IrisSourceSnapshotEpoch(IrisSourceSnapshotPtr snapshot);

/**
 * Check whether this snapshot still represents the Surface's latest revision.
 * Call before publishing a transformed result; stale snapshots remain valid
 * immutable data but must not overtake a newer source revision.
 *
 * @param snapshot Snapshot to check.
 * @return true if it still matches the current epoch and source revision.
 */
_X_EXPORT bool IrisSourceSnapshotIsCurrent(IrisSourceSnapshotPtr snapshot);

/**
 * Mark producer work complete after its output buffer is ready for publication.
 * This does not publish the output or clear the Surface dirty revision.
 *
 * @param snapshot Backend-owned snapshot.
 * @param success Whether producer processing completed successfully. False
 *        retires the job and leaves the current dirty revision pending; a newer
 *        revision captured during this job is scheduled for processing.
 * @return true when producer completion was recorded.
 */
_X_EXPORT bool IrisSourceSnapshotProducerComplete(
    IrisSourceSnapshotPtr snapshot, bool success);

/**
 * Publish a completed output buffer as a new immutable Surface generation.
 * Ownership of buffer transfers only when a non-NULL generation is returned.
 * On a stale snapshot, the job is retired and the newest revision is scheduled.
 * On allocation failure, the snapshot remains active and must be aborted.
 *
 * @param snapshot Producer-complete snapshot.
 * @param buffer Opaque backend-owned output buffer.
 * @param destroy Callback releasing buffer on the X server thread.
 * @return An owned generation reference, or NULL.
 */
_X_EXPORT IrisFrameGenerationPtr IrisSourceSnapshotPublish(
    IrisSourceSnapshotPtr snapshot, void *buffer,
    IrisObjectDestroyProc destroy);

/**
 * Abandon a backend-owned snapshot without publishing an output.
 * The caller still owns its snapshot reference and must unref it.
 */
_X_EXPORT void IrisSourceSnapshotAbort(IrisSourceSnapshotPtr snapshot);

/** @brief Retain an immutable output generation. */
_X_EXPORT IrisFrameGenerationPtr IrisFrameGenerationRef(
    IrisFrameGenerationPtr generation);

/** @brief Release an output generation on the X server thread. */
_X_EXPORT void IrisFrameGenerationUnref(IrisFrameGenerationPtr generation);

/** @brief Return the borrowed opaque backend buffer for a generation. */
_X_EXPORT void *IrisFrameGenerationBuffer(IrisFrameGenerationPtr generation);

/** @brief Return the generation's source revision. */
_X_EXPORT uint64_t IrisFrameGenerationRevision(
    IrisFrameGenerationPtr generation);

/**
 * Return the stable internal identity assigned when this generation was published.
 * The identity does not depend on a reusable Window or Context XID.
 */
_X_EXPORT bool IrisFrameGenerationGetIdentity(
    IrisFrameGenerationPtr generation,
    IrisFrameGenerationIdentityRec *identity);

/** @brief Return the generation's Surface epoch. */
_X_EXPORT uint64_t IrisFrameGenerationEpoch(
    IrisFrameGenerationPtr generation);

/** @brief Return the generation's borrowed ImageDescription. */
_X_EXPORT IrisImageDescriptionPtr IrisFrameGenerationImageDescription(
    IrisFrameGenerationPtr generation);

/** @brief Return the generation's borrowed PixelFormat. */
_X_EXPORT IrisPixelFormatPtr IrisFrameGenerationPixelFormat(
    IrisFrameGenerationPtr generation);

/** @brief Return the alpha interpretation retained by a frame generation. */
_X_EXPORT enum IrisAlphaMode IrisFrameGenerationAlphaMode(
    IrisFrameGenerationPtr generation);

/** @brief Return the geometry captured for this generation. */
_X_EXPORT void IrisFrameGenerationWindowGeometry(
    IrisFrameGenerationPtr generation, IrisWindowGeometryRec *geometry);

/** @brief Return an owned reference to the Surface's latest generation. */
_X_EXPORT IrisFrameGenerationPtr IrisSurfaceCurrentGeneration(
    IrisSurfacePtr surface);

/** @brief Return the Window geometry captured with the source snapshot. */
void IrisSourceSnapshotWindowGeometry(IrisSourceSnapshotPtr snapshot,
                                      IrisWindowGeometryRec *geometry);

/**
 * Check whether a Pixmap may be handed to an independent writable client.
 *
 * @param pixmap Pixmap to check.
 * @return Success, BadAccess, or BadAlloc.
 */
_X_EXPORT int IrisPixmapCanExposeWritable(PixmapPtr pixmap);

/**
 * Record that a writable client path has been admitted/handed off.
 *
 * Exposure is sticky for the physical storage identity. GLX calls this before
 * driver MakeCurrent; FD export paths call it after successful handoff.
 *
 * @param pixmap Pixmap whose storage is exposed.
 * @return Success, BadAccess, or BadAlloc.
 */
_X_EXPORT int IrisPixmapMarkExposed(PixmapPtr pixmap);

/**
 * Drain protected backing reads before GLAMOR replaces its physical storage.
 *
 * @param pixmap Pixmap whose backing is about to be exchanged.
 * @return true if exchange is safe to proceed.
 */
_X_EXPORT bool IrisPixmapBackingWillExchange(PixmapPtr pixmap);

/**
 * Notify IRIS after GLAMOR exchanged the Pixmap's physical backing.
 *
 * @param pixmap Pixmap now holding the replacement backing.
 * @param old_backing temporary Pixmap now holding the previous backing.
 */
_X_EXPORT void IrisPixmapBackingExchanged(PixmapPtr pixmap,
                                          PixmapPtr old_backing);

/**
 * Notify IRIS after GLAMOR exchanged the physical backings of two Pixmaps.
 * Both storage records are captured before either Surface is rebound.
 *
 * @param first First Pixmap, whose logical Surface remains attached to it.
 * @param second Second Pixmap, whose logical Surface remains attached to it.
 */
_X_EXPORT void IrisPixmapBackingsExchanged(PixmapPtr first, PixmapPtr second);

/**
 * Associate immutable ImageDescription and PixelFormat metadata with storage.
 *
 * The association is validated against the actual Pixmap layout and cannot
 * be replaced while an epoch is active.
 *
 * @param pixmap Pixmap whose backing is associated.
 * @param desc ImageDescription to retain.
 * @param format PixelFormat to retain.
 * @param alpha_mode Alpha interpretation, independent of PixelFormat layout.
 * @return true if the association was installed or already matched.
 */
bool IrisPixmapAssociate(PixmapPtr pixmap, IrisImageDescriptionPtr desc,
                         IrisPixelFormatPtr format,
                         enum IrisAlphaMode alpha_mode);

/**
 * Composite hook after a Window's backing Pixmap changes.
 *
 * @param window Window whose backing changed.
 * @param old_pixmap previous backing Pixmap.
 * @param new_pixmap replacement backing Pixmap.
 */
void IrisWindowBackingChanged(WindowPtr window, PixmapPtr old_pixmap,
                              PixmapPtr new_pixmap);

/** @brief Re-evaluate the Surface epoch after Window geometry changes. */
void IrisWindowGeometryChanged(WindowPtr window);

/** @brief Suspend the Surface before a Window becomes unrealized. */
void IrisWindowUnrealizing(WindowPtr window);

/** @brief Rebind a suspended Surface after a Window becomes realized. */
void IrisWindowRealized(WindowPtr window);

/** @brief Revoke a Surface when its manual Composite redirect is lost. */
void IrisWindowManualRedirectLost(WindowPtr window);

/**
 * Release the logical-screen Context when manual root-subwindow redirection
 * is lost on any participating physical root.
 *
 * @param root Physical root Window whose subwindow redirect was removed.
 */
void IrisRootSubwindowsManualRedirectLost(WindowPtr root);

#endif /* _XLIBRE_XSERVER_IRIS_PRIV_H */
