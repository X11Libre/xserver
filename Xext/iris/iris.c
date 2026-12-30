/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */

#include <dix-config.h>

#include <X11/X.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>

#include "dix/dix_priv.h"
#include "dix/pixmap_storage_priv.h"
#include "dixstruct.h"
#include "dix/screen_hooks_priv.h"
#include "dix/screenint_priv.h"
#include "dix/resource_priv.h"
#include "os.h"
#include "os/client_priv.h"
#include "include/privates.h"
#include "include/damage.h"
#include "include/gc.h"
#include "include/gcstruct.h"
#include "include/pixmap.h"
#include "include/pixmapstr.h"
#include "include/resource.h"
#include "include/windowstr.h"
#include "Xext/iris/iris_priv.h"
#include "Xext/iris/iris_generation_registry.h"
#include "Xext/iris/iris_lease_state.h"
#include "Xext/composite/compositeext_priv.h"

/* Session/server-wide relative-light policy; runtime control remains separate. */
static const IrisRenderingPolicyRec iris_rendering_policy = {
    .relative_white_nits = 203.0,
};

#ifdef XINERAMA
#include "Xext/panoramiX/panoramiXsrv.h"
#include "Xext/panoramiX/panoramiX_priv.h"
#endif

#ifdef DRI2
#include "Xext/dri2/dri2_priv.h"
#endif

struct _IrisImageDescriptionRec {
    unsigned int refcnt;
    bool parametric;
    void *data;
    IrisObjectDestroyProc destroy;
};

struct _IrisPixelFormatRec {
    unsigned int refcnt;
    IrisPixelFormatMatchesPixmapProc matches;
    bool packed;
    void *data;
    IrisObjectDestroyProc destroy;
};

typedef struct {
    unsigned int refcnt;
    IrisImageDescriptionPtr description;
    IrisPixelFormatPtr format;
    enum IrisAlphaMode alpha_mode;
} IrisPixmapAssociationRec, *IrisPixmapAssociationPtr;

struct _IrisSurfaceEpochRec {
    unsigned int refcnt;
    IrisSurfacePtr surface;
    uint64_t number;
    PixmapPtr pixmap;
    unsigned int width;
    unsigned int height;
    unsigned int window_width;
    unsigned int window_height;
    int16_t window_x;
    int16_t window_y;
    uint16_t border_width;
    unsigned int read_refs;
    PixmapStorageRec *storage;
    IrisPixmapAssociationPtr association;
    bool retired;
};

typedef struct {
    bool exposed;
    unsigned int read_refs;
    IrisSurfaceEpochPtr active_epoch;
    IrisPixmapAssociationPtr association;
} IrisPixmapStorageStateRec, *IrisPixmapStorageStatePtr;

struct _IrisSurfaceRec {
    unsigned int refcnt;
    WindowPtr window;
    IrisContextPtr context;
    IrisSurfaceEpochPtr current_epoch;
    DamagePtr damage;
    uint64_t dirty_serial;
    bool dirty;
    bool snapshot_inflight;
    bool work_queued;
    IrisFrameGenerationPtr generation;
    IrisImageDescriptionPtr description;
    IrisPixelFormatPtr format;
    enum IrisAlphaMode alpha_mode;
    uint64_t next_epoch;
    uint64_t incarnation;
    bool suspended;
    bool revoked;
    bool resume_pending;
    IrisSurfacePtr context_next;
};

struct _IrisContextRec {
    XID id;
    ClientPtr owner;
    ScreenPtr screen;
    uint64_t incarnation;
    uint64_t next_generation;
    IrisSurfacePtr surfaces;
    IrisGenerationRegistryRec generations;
    IrisContextPtr next;
};

typedef struct _IrisScreenOpsRec *IrisScreenOpsPtr;

typedef struct _IrisBufferLeaseRec {
    ClientPtr owner;
    uint64_t token;
    IrisContextPtr context;
    IrisFrameGenerationPtr generation;
    IrisScreenOpsPtr ops;
    IrisBufferExportRec export;
    IrisLeaseProtocolStateRec protocol;
    struct _IrisBufferLeaseRec *next;
} IrisBufferLeaseRec, *IrisBufferLeasePtr;

struct _IrisSourceSnapshotRec {
    unsigned int refcnt;
    IrisScreenOpsPtr ops;
    IrisSurfacePtr surface;
    PixmapPtr pixmap;
    PixmapStorageRec *storage;
    IrisImageDescriptionPtr description;
    IrisPixelFormatPtr format;
    enum IrisAlphaMode alpha_mode;
    uint64_t source_revision;
    uint64_t epoch_number;
    unsigned int window_width;
    unsigned int window_height;
    int16_t window_x;
    int16_t window_y;
    uint16_t border_width;
    bool producer_complete;
    bool finished;
};

static DevPrivateKeyRec iris_window_private_key;
static DevPrivateKeyRec iris_screen_ops_private_key;
static RESTYPE iris_context_resource_type;
static IrisContextPtr iris_contexts;
static uint64_t iris_next_context_incarnation = 1;
static uint64_t iris_next_surface_incarnation = 1;
static uint64_t iris_next_buffer_lease_token = 1;
static IrisBufferLeasePtr iris_buffer_leases;

#define IRIS_MAX_PENDING_GENERATIONS_PER_SURFACE 2

typedef struct _IrisScreenOpsRec {
    bool (*finish_if_initialized)(ScreenPtr);
    bool (*process_snapshot)(IrisSourceSnapshotPtr);
    bool (*quiesce)(ScreenPtr);
    bool (*export_buffer)(ScreenPtr, void *, IrisBufferExportRec *);
    bool (*queue_release_fence)(ScreenPtr, int);
    bool (*destroy_buffer)(ScreenPtr, void *);
    ScreenPtr screen;
    unsigned int pending_jobs;
    unsigned int live_generations;
    unsigned int callbacks_active;
    unsigned int live_leases;
    bool unregistering;
    uint32_t capabilities;
} IrisScreenOpsRec;

struct _IrisFrameGenerationRec {
    unsigned int refcnt;
    IrisScreenOpsPtr ops;
    void *buffer;
    IrisObjectDestroyProc destroy;
    IrisImageDescriptionPtr description;
    IrisPixelFormatPtr format;
    enum IrisAlphaMode alpha_mode;
    uint64_t source_revision;
    uint64_t epoch_number;
    IrisWindowGeometryRec geometry;
    IrisFrameGenerationIdentityRec identity;
    bool pending;
    bool buffer_destroyed;
};

/* Close every unique descriptor still owned by the server-side reservation. */
void IrisBufferExportClose(IrisBufferExportRec *export)
{
    if (!export) {
        return;
    }

    for (unsigned int i = 0; i < IRIS_BUFFER_MAX_OBJECTS; i++) {
        int fd = export->object_fds[i];

        if (fd < 0) {
            continue;
        }

        for (unsigned int j = i + 1; j < IRIS_BUFFER_MAX_OBJECTS; j++) {
            if (export->object_fds[j] == fd) {
                export->object_fds[j] = -1;
            }
        }
        if (export->producer_fence_fd == fd) {
            export->producer_fence_fd = -1;
        }

        close(fd);
        export->object_fds[i] = -1;
    }
    if (export->producer_fence_fd >= 0) {
        close(export->producer_fence_fd);
        export->producer_fence_fd = -1;
    }
}

/* Reject malformed layouts and aliased FD numbers before publication. */
bool IrisBufferExportValidate(const IrisBufferExportRec *export)
{
    unsigned int i;

    if (!export || !export->width || !export->height || !export->fourcc ||
        !export->plane_count || export->plane_count > IRIS_BUFFER_MAX_PLANES ||
        !export->object_count || export->object_count > IRIS_BUFFER_MAX_OBJECTS ||
        export->producer_fence_fd < 0) {
        return false;
    }

    for (i = 0; i < export->object_count; i++) {
        unsigned int j;

        if (export->object_fds[i] < 0 ||
            export->object_fds[i] == export->producer_fence_fd) {
            return false;
        }
        for (j = 0; j < i; j++) {
            if (export->object_fds[i] == export->object_fds[j]) {
                return false;
            }
        }
    }
    for (i = 0; i < export->plane_count; i++) {
        if (export->object_index[i] >= export->object_count ||
            !export->strides[i]) {
            return false;
        }
    }

    for (i = 0; i < export->object_count; i++) {
        unsigned int j;

        for (j = 0; j < export->plane_count; j++) {
            if (export->object_index[j] == i) {
                break;
            }
        }
        if (j == export->plane_count) {
            return false;
        }
    }

    return true;
}

/* Resolve a lease only within the exact owning client connection. */
static IrisBufferLeasePtr iris_buffer_lease_find(ClientPtr owner, uint64_t token)
{
    IrisBufferLeasePtr lease;

    if (!owner || !token) {
        return NULL;
    }

    for (lease = iris_buffer_leases; lease; lease = lease->next) {
        if (lease->owner == owner && lease->token == token) {
            return lease;
        }
    }

    return NULL;
}

/* Remove a completed/definitely unpublished lease and release its refs. */
static void iris_buffer_lease_remove(IrisBufferLeasePtr lease)
{
    IrisBufferLeasePtr *link;

    for (link = &iris_buffer_leases; *link; link = &(*link)->next) {
        if (*link == lease) {
            *link = lease->next;
            break;
        }
    }

    IrisBufferExportClose(&lease->export);
    if (lease->ops && lease->ops->live_leases > 0) {
        lease->ops->live_leases--;
    } else {
        ErrorF("IRIS: inconsistent live buffer lease count\n");
    }
    IrisFrameGenerationUnref(lease->generation);
    free(lease);
}

/* Retain the Generation but close server FD copies after uncertain publish. */
static void iris_buffer_lease_quarantine(IrisBufferLeasePtr lease)
{
    IrisBufferExportClose(&lease->export);
    IrisLeaseProtocolQuarantine(&lease->protocol);
}

/* A failed FD write may have published a prefix; preserve quarantine. */
static void iris_buffer_lease_publication_failed(IrisBufferLeasePtr lease)
{
    IrisBufferExportClose(&lease->export);
    if (!IrisLeaseProtocolPublicationFailed(&lease->protocol)) {
        IrisLeaseProtocolQuarantine(&lease->protocol);
    }
}

/* Adapt the backend callback to the failure-atomic lease helper. */
static bool iris_buffer_lease_destroy_backend(void *closure, void *buffer)
{
    IrisBufferLeasePtr lease = closure;

    return lease->ops->destroy_buffer &&
        lease->ops->destroy_buffer(lease->ops->screen, buffer);
}

/* Drop only the producer object; never claim consumer completion or reuse. */
static bool iris_buffer_lease_destroy_buffer(IrisBufferLeasePtr lease)
{
    IrisFrameGenerationPtr generation = lease->generation;

    if (generation->buffer_destroyed) {
        return true;
    }
    if (!IrisLeaseDestroyBuffer(&generation->buffer,
                                iris_buffer_lease_destroy_backend, lease)) {
        return false;
    }

    generation->buffer_destroyed = true;
    return true;
}

/* Adapt Generation references to the registry's generic ownership callbacks. */
static void *iris_generation_registry_ref(void *value)
{
    return IrisFrameGenerationRef(value);
}

/* Clear pending state before releasing the registry-owned reference. */
static void iris_generation_registry_unref(void *value)
{
    IrisFrameGenerationPtr generation = value;

    generation->pending = false;
    IrisFrameGenerationUnref(generation);
}

/* Drop the Context's pending-generation reference after acquisition/revoke. */
static bool iris_context_generation_remove(IrisContextPtr context,
                                           IrisFrameGenerationPtr generation)
{
    return context && generation &&
        IrisGenerationRegistryRemove(&context->generations, generation);
}

/* Revoke all unacquired generations when a Surface is suspended or removed. */
static void iris_context_generation_drop_surface(IrisContextPtr context,
                                                 uint64_t surface_incarnation)
{
    if (context) {
        IrisGenerationRegistryDropSurface(&context->generations,
                                          surface_incarnation);
    }
}

static IrisScreenOpsPtr iris_screen_ops_for_screen(ScreenPtr screen)
{
    if (!screen || !dixPrivateKeyRegistered(&iris_screen_ops_private_key)) {
        return NULL;
    }

    return dixLookupPrivate(&screen->devPrivates, &iris_screen_ops_private_key);
}

static IrisSurfacePtr iris_surface_for_window(WindowPtr window)
{
    if (!window || !dixPrivateKeyRegistered(&iris_window_private_key)) {
        return NULL;
    }

    return dixLookupPrivate(&window->devPrivates, &iris_window_private_key);
}

static void iris_surface_schedule(IrisSurfacePtr surface);
static void iris_surface_drop_generation(IrisSurfacePtr surface);
static Bool iris_surface_work_proc(ClientPtr client, void *closure);
static void iris_client_state(CallbackListPtr *pcbl, void *closure, void *data);

static void iris_suspend_screen_surfaces(ScreenPtr screen)
{
    IrisContextPtr context;

    for (context = iris_contexts; context; context = context->next) {
        IrisSurfacePtr surface;

        for (surface = context->surfaces; surface;
             surface = surface->context_next) {
            if (surface->window &&
                surface->window->drawable.pScreen == screen) {
                IrisSurfaceSuspend(surface);
            }
        }
    }
}

static void iris_rebind_screen_surfaces(ScreenPtr screen)
{
    IrisContextPtr context;

    for (context = iris_contexts; context; context = context->next) {
        IrisSurfacePtr surface;

        for (surface = context->surfaces; surface;
             surface = surface->context_next) {
            if (surface->window &&
                surface->window->drawable.pScreen == screen) {
                IrisWindowGeometryChanged(surface->window);
            }
        }
    }
}

static ScreenPtr iris_logical_screen(ScreenPtr screen) {
#ifdef XINERAMA
    if (PanoramiXIsEnabled() && screenInfo.numScreens > 0) {
        return screenInfo.screens[0];
    }
#endif
    return screen;
}

static IrisPixmapAssociationPtr iris_association_ref(IrisPixmapAssociationPtr association) {
    if (!association) {
        return NULL;
    }

    if (!association->refcnt) {
        return NULL;
    }
    if (association->refcnt == UINT_MAX) {
        return NULL;
    }

    association->refcnt++;
    return association;
}

static void iris_association_unref(IrisPixmapAssociationPtr association) {
    if (!association) {
        return;
    }

    if (!association->refcnt) {
        return;
    }
    if (--association->refcnt != 0) {
        return;
    }

    IrisImageDescriptionUnref(association->description);
    IrisPixelFormatUnref(association->format);
    free(association);
}

static IrisPixmapAssociationPtr iris_association_create(
    IrisImageDescriptionPtr desc, IrisPixelFormatPtr format,
    enum IrisAlphaMode alpha_mode) {
    IrisPixmapAssociationPtr association;

    association = calloc(1, sizeof(*association));
    if (!association) {
        return NULL;
    }

    association->description = IrisImageDescriptionRef(desc);
    association->format = IrisPixelFormatRef(format);
    association->alpha_mode = alpha_mode;
    if (!association->description || !association->format) {
        IrisImageDescriptionUnref(association->description);
        IrisPixelFormatUnref(association->format);
        free(association);
        return NULL;
    }

    association->refcnt = 1;
    return association;
}

static void iris_storage_state_destroy(void *data) {
    IrisPixmapStorageStatePtr state = data;

    iris_association_unref(state->association);
    free(state);
}

static IrisPixmapStorageStatePtr iris_storage_state(PixmapPtr pixmap, bool create) {
    PixmapStorageRec *storage;
    IrisPixmapStorageStatePtr state;

    if (!pixmap) {
        return NULL;
    }

    storage = create ? PixmapStorageCreate(pixmap) : PixmapStorageGet(pixmap);
    if (!storage) {
        return NULL;
    }

    state = PixmapStorageGetPrivate(storage);
    if (state || !create) {
        return state;
    }

    state = calloc(1, sizeof(*state));
    if (!state) {
        return NULL;
    }

    if (!PixmapStorageSetPrivate(storage, state, iris_storage_state_destroy)) {
        free(state);
        return NULL;
    }

    return state;
}

static bool iris_storage_can_protect(IrisPixmapStorageStatePtr state,
                         IrisSurfacePtr surface) {
    if (!state || state->exposed) {
        return false;
    }

    /*
     * A retired epoch may still have consumers reading the same physical
     * storage. Do not admit a replacement epoch until every such read ends.
     */
    if (state->read_refs != 0) {
        return false;
    }

    if (state->active_epoch && state->active_epoch->surface != surface) {
        return false;
    }

    return true;
}

static void iris_storage_retire_epoch(IrisSurfaceEpochPtr epoch) {
    IrisPixmapStorageStatePtr state;

    if (!epoch || epoch->retired) {
        return;
    }

    state = PixmapStorageGetPrivate(epoch->storage);
    if (state && state->active_epoch == epoch) {
        state->active_epoch = NULL;
    }

    epoch->retired = true;
}

static void iris_surface_unlink_context(IrisSurfacePtr surface) {
    IrisSurfacePtr *link;

    if (!surface->context) {
        return;
    }

    for (link = &surface->context->surfaces; *link; link = &(*link)->context_next) {
        if (*link == surface) {
            *link = surface->context_next;
            break;
        }
    }

    surface->context = NULL;
    surface->context_next = NULL;
}

static void iris_surface_invalidate_dri2(WindowPtr window) {
#ifdef DRI2
    if (window) {
        DRI2InvalidateDrawableBuffersAll(&window->drawable);
    }
#else
    (void) window;
#endif
}

static void iris_surface_damage_report(DamagePtr damage, RegionPtr region,
                                       void *closure)
{
    IrisSurfacePtr surface = closure;

    (void) region;

    /* Rearm DamageReportNonEmpty before processing any further state. */
    DamageEmpty(damage);
    if (!surface || surface->revoked) {
        return;
    }

    if (surface->dirty_serial == UINT64_MAX) {
        IrisSurfaceSuspend(surface);
        return;
    }

    surface->dirty_serial++;
    surface->dirty = true;
    iris_surface_schedule(surface);
}

static void iris_surface_damage_destroy(DamagePtr damage, void *closure)
{
    IrisSurfacePtr surface = closure;

    if (surface && surface->damage == damage) {
        surface->damage = NULL;
    }
}

static IrisSurfaceEpochPtr iris_surface_epoch_create(IrisSurfacePtr surface, PixmapPtr pixmap) {
    IrisSurfaceEpochPtr epoch;
    IrisPixmapStorageStatePtr state;
    PixmapStorageRec *storage;

    if (!surface || !pixmap || surface->next_epoch == UINT64_MAX) {
        return NULL;
    }

    state = iris_storage_state(pixmap, true);
    if (!iris_storage_can_protect(state, surface)) {
        return NULL;
    }

    storage = PixmapStorageRef(PixmapStorageCreate(pixmap));
    if (!storage) {
        return NULL;
    }

    epoch = calloc(1, sizeof(*epoch));
    if (!epoch) {
        PixmapStorageUnref(storage);
        return NULL;
    }

    if (!IrisPixmapAssociate(pixmap, surface->description, surface->format,
                             surface->alpha_mode)) {
        free(epoch);
        PixmapStorageUnref(storage);
        return NULL;
    }

    epoch->association = iris_association_ref(state->association);
    if (!epoch->association) {
        free(epoch);
        PixmapStorageUnref(storage);
        return NULL;
    }

    epoch->surface = IrisSurfaceRef(surface);
    if (!epoch->surface) {
        iris_association_unref(epoch->association);
        free(epoch);
        PixmapStorageUnref(storage);
        return NULL;
    }

    epoch->refcnt = 1;
    epoch->number = ++surface->next_epoch;
    epoch->pixmap = pixmap;
    epoch->width = pixmap->drawable.width;
    epoch->height = pixmap->drawable.height;
    epoch->window_width = surface->window->drawable.width;
    epoch->window_height = surface->window->drawable.height;
    epoch->window_x = surface->window->drawable.x;
    epoch->window_y = surface->window->drawable.y;
    epoch->border_width = surface->window->borderWidth;
    pixmap->refcnt++;
    epoch->storage = storage;
    return epoch;
}

static bool iris_surface_rebind(IrisSurfacePtr surface, PixmapPtr pixmap) {
    IrisSurfaceEpochPtr epoch;
    IrisSurfaceEpochPtr old_epoch;
    IrisPixmapStorageStatePtr state;

    if (!surface || surface->revoked || !surface->window || !pixmap ||
        surface->dirty_serial == UINT64_MAX) {
        return false;
    }

    if (!IrisScreenHasSurfaceCapability(surface->window->drawable.pScreen)) {
        IrisSurfaceSuspend(surface);
        return false;
    }

    old_epoch = surface->current_epoch;
    if (old_epoch && old_epoch->pixmap == pixmap &&
        old_epoch->storage == PixmapStorageGet(pixmap) &&
        old_epoch->width == pixmap->drawable.width &&
        old_epoch->height == pixmap->drawable.height &&
        old_epoch->window_width == surface->window->drawable.width &&
        old_epoch->window_height == surface->window->drawable.height &&
        old_epoch->window_x == surface->window->drawable.x &&
        old_epoch->window_y == surface->window->drawable.y &&
        old_epoch->border_width == surface->window->borderWidth) {
        return true;
    }

    epoch = iris_surface_epoch_create(surface, pixmap);
    if (!epoch) {
        IrisSurfaceSuspend(surface);
        return false;
    }

    /* Old DRI2 attachments must be gone before the new epoch is admitted. */
    iris_surface_invalidate_dri2(surface->window);
    iris_surface_drop_generation(surface);

    state = PixmapStorageGetPrivate(epoch->storage);
    if (!iris_storage_can_protect(state, surface)) {
        IrisSurfaceEpochUnref(epoch);
        IrisSurfaceSuspend(surface);
        return false;
    }

    state->active_epoch = epoch;
    surface->current_epoch = epoch;
    surface->suspended = false;
    surface->resume_pending = false;
    surface->dirty = true;

    if (old_epoch) {
        iris_storage_retire_epoch(old_epoch);
        IrisSurfaceEpochUnref(old_epoch);
    }

    iris_surface_schedule(surface);
    return true;
}

static void iris_surface_revoke(IrisSurfacePtr surface, bool invalidate) {
    IrisSurfaceEpochPtr epoch;

    if (!surface || surface->revoked) {
        return;
    }

    if (invalidate) {
        iris_surface_invalidate_dri2(surface->window);
    }
    iris_surface_drop_generation(surface);

    if (surface->damage) {
        DamagePtr damage = surface->damage;

        surface->damage = NULL;
        DamageDestroy(damage);
    }

    epoch = surface->current_epoch;
    surface->current_epoch = NULL;
    if (epoch) {
        iris_storage_retire_epoch(epoch);
        IrisSurfaceEpochUnref(epoch);
    }

    if (surface->window &&
        dixPrivateKeyRegistered(&iris_window_private_key)) {
        dixSetPrivate(&surface->window->devPrivates,
                      &iris_window_private_key, NULL);
    }

    iris_surface_unlink_context(surface);
    surface->window = NULL;
    surface->revoked = true;
    surface->suspended = true;
    surface->resume_pending = false;
    IrisSurfaceUnref(surface);
}

static int iris_context_resource_destroy(void *value, XID id) {
    IrisContextPtr context = value;

    (void) id;

    while (context->surfaces) {
        iris_surface_revoke(context->surfaces, true);
    }

    IrisGenerationRegistryClear(&context->generations);

    {
        IrisBufferLeasePtr lease = iris_buffer_leases;

        while (lease) {
            IrisBufferLeasePtr next = lease->next;

            if (lease->context == context) {
                lease->context = NULL;
                switch (IrisLeaseProtocolContextDestroyed(&lease->protocol)) {
                case IRIS_LEASE_CONTEXT_DROP_UNPUBLISHED:
                    iris_buffer_lease_remove(lease);
                    break;
                case IRIS_LEASE_CONTEXT_QUARANTINE:
                    /*
                     * An FD may have escaped before failure. Never retry or
                     * reuse this Generation; drop it only after the backend
                     * confirms producer-object destruction.
                     */
                    iris_buffer_lease_quarantine(lease);
                    if (iris_buffer_lease_destroy_buffer(lease)) {
                        iris_buffer_lease_remove(lease);
                    }
                    break;
                case IRIS_LEASE_CONTEXT_KEEP_COMMITTED:
                case IRIS_LEASE_CONTEXT_KEEP_QUARANTINED:
                    break;
                }
            }
            lease = next;
        }
    }

    IrisContextPtr *link;
    for (link = &iris_contexts; *link; link = &(*link)->next) {
        if (*link == context) {
            *link = context->next;
            break;
        }
    }

    free(context);
    return Success;
}

static void iris_window_destroy(CallbackListPtr *pcbl, ScreenPtr screen, WindowPtr window) {
    IrisSurfacePtr surface;

    (void) pcbl;
    (void) screen;

    surface = iris_surface_for_window(window);
    if (surface) {
        iris_surface_revoke(surface, false);
    }
}

bool IrisRenderingPolicyGet(IrisRenderingPolicyRec *policy)
{
    if (!policy) {
        return false;
    }

    *policy = iris_rendering_policy;
    return IrisRenderingPolicyValidate(policy);
}

bool IrisScreenRegisterQueueDrain(ScreenPtr screen, bool (*finish)(ScreenPtr))
{
    IrisScreenOpsPtr ops;

    if (!screen || !finish ||
        !dixPrivateKeyRegistered(&iris_screen_ops_private_key)) {
        return false;
    }

    ops = iris_screen_ops_for_screen(screen);
    if (ops) {
        if (ops->unregistering || ops->process_snapshot ||
            ops->pending_jobs != 0 || ops->live_generations != 0 ||
            ops->live_leases != 0 || ops->callbacks_active != 0) {
            return false;
        }

        iris_suspend_screen_surfaces(screen);
        ops->screen = screen;
        ops->finish_if_initialized = finish;
        ops->capabilities = IRIS_SURFACE_CAP_QUEUE_DRAIN;
        return true;
    }

    ops = calloc(1, sizeof(*ops));
    if (!ops) {
        return false;
    }

    ops->screen = screen;
    ops->finish_if_initialized = finish;
    ops->capabilities = IRIS_SURFACE_CAP_QUEUE_DRAIN;
    dixSetPrivate(&screen->devPrivates, &iris_screen_ops_private_key, ops);
    return true;
}

/**
 * Register the backend snapshot processor for a Screen.
 *
 * The callback receives ownership of a snapshot when it returns true. It must
 * call IrisSourceSnapshotProducerComplete() after GPU production has completed,
 * then publish the result with IrisSourceSnapshotPublish() or abandon it with
 * IrisSourceSnapshotAbort(). All calls must run on the X server thread. The
 * quiesce callback must synchronously complete or cancel every outstanding job,
 * release consumer generations, and prevent new jobs. During screen unregister,
 * it runs before lease buffers are destroyed when snapshot jobs remain. On false
 * the processor must neither retain nor complete the snapshot.
 */
bool IrisScreenRegisterSnapshotProcessor(ScreenPtr screen,
                                         bool (*process)(IrisSourceSnapshotPtr),
                                         bool (*quiesce)(ScreenPtr))
{
    IrisScreenOpsPtr ops;

    if (!screen || !process || !quiesce) {
        return false;
    }

    ops = iris_screen_ops_for_screen(screen);
    if (!ops || ops->unregistering || !ops->finish_if_initialized ||
        ops->process_snapshot || ops->pending_jobs != 0 ||
        ops->live_generations != 0 || ops->live_leases != 0 ||
        ops->callbacks_active != 0) {
        return false;
    }

    iris_suspend_screen_surfaces(screen);
    ops->process_snapshot = process;
    ops->quiesce = quiesce;
    return true;
}

bool IrisScreenUnregisterQueueDrain(ScreenPtr screen)
{
    IrisScreenOpsPtr ops;
    bool quiesced = false;

    ops = iris_screen_ops_for_screen(screen);
    if (!ops) {
        return true;
    }

    if (ops->callbacks_active != 0) {
        return false;
    }

    ops->unregistering = true;
    ops->capabilities = 0;
    iris_suspend_screen_surfaces(screen);
    /*
     * An asynchronous snapshot processor may still have work queued against
     * producer buffers owned by outstanding leases. Stop those jobs before
     * destroying any lease buffer.
     */
    if (ops->pending_jobs != 0) {
        if (!ops->quiesce || !ops->quiesce(screen) ||
            ops->pending_jobs != 0) {
            return false;
        }
        quiesced = true;
    }
    {
        IrisBufferLeasePtr lease = iris_buffer_leases;

        while (lease) {
            IrisBufferLeasePtr next = lease->next;

            if (lease->ops == ops) {
                iris_buffer_lease_quarantine(lease);
                if (!iris_buffer_lease_destroy_buffer(lease)) {
                    return false;
                }
                iris_buffer_lease_remove(lease);
            }
            lease = next;
        }
    }
    if (ops->pending_jobs != 0 || ops->live_generations != 0 ||
        ops->live_leases != 0) {
        if (!quiesced && (!ops->quiesce || !ops->quiesce(screen))) {
            return false;
        }
        if (ops->pending_jobs != 0 || ops->live_generations != 0 ||
            ops->live_leases != 0) {
            return false;
        }
    }
    dixSetPrivate(&screen->devPrivates, &iris_screen_ops_private_key, NULL);
    free(ops);
    return true;
}

bool IrisScreenRegisterBufferHandoff(
    ScreenPtr screen,
    bool (*export_buffer)(ScreenPtr, void *, IrisBufferExportRec *),
    bool (*queue_release_fence)(ScreenPtr, int),
    bool (*destroy_buffer)(ScreenPtr, void *))
{
    IrisScreenOpsPtr ops = iris_screen_ops_for_screen(screen);

    if (!ops || !export_buffer || !queue_release_fence || !destroy_buffer ||
        ops->unregistering ||
        ops->export_buffer || ops->queue_release_fence ||
        !ops->finish_if_initialized || !ops->process_snapshot ||
        ops->pending_jobs != 0 || ops->live_generations != 0 ||
        ops->live_leases != 0 || ops->callbacks_active != 0) {
        return false;
    }

    ops->export_buffer = export_buffer;
    ops->queue_release_fence = queue_release_fence;
    ops->destroy_buffer = destroy_buffer;
    return true;
}

IrisFrameGenerationPtr IrisFrameGenerationLookup(
    IrisContextPtr context, uint64_t surface_incarnation,
    uint64_t generation_number)
{
    if (!context || !surface_incarnation || !generation_number) {
        return NULL;
    }

    return IrisGenerationRegistryLookup(&context->generations,
                                        context->incarnation,
                                        surface_incarnation,
                                        generation_number);
}

bool IrisFrameGenerationPrepareAcquire(
    ClientPtr owner, IrisContextPtr context,
    IrisFrameGenerationPtr generation, uint64_t *token,
    IrisBufferExportRec *export)
{
    IrisBufferLeasePtr lease;
    IrisScreenOpsPtr ops;
    IrisSurfacePtr surface;
    unsigned int i;

    if (!owner || !context || context->owner != owner || !generation ||
        generation->buffer_destroyed ||
        !token || !export ||
        generation->identity.context_incarnation != context->incarnation ||
        iris_next_buffer_lease_token == UINT64_MAX ||
        !CompositeRootSubwindowsManualRedirectOwner(owner, context->screen)) {
        return false;
    }

    for (surface = context->surfaces; surface; surface = surface->context_next) {
        if (surface->incarnation == generation->identity.surface_incarnation) {
            break;
        }
    }
    if (!surface || !surface->window || surface->revoked ||
        !CompositeWindowManualRedirectOwner(owner, surface->window)) {
        return false;
    }

    ops = generation->ops;
    if (!ops || ops->unregistering || !ops->export_buffer ||
        !ops->queue_release_fence || !ops->destroy_buffer ||
        !ops->screen || ops->live_leases == UINT_MAX) {
        return false;
    }

    if (!generation->pending) {
        return false;
    }
    if (!IrisGenerationRegistryContains(&context->generations, generation)) {
        return false;
    }

    for (lease = iris_buffer_leases; lease; lease = lease->next) {
        if (lease->generation == generation) {
            return false;
        }
    }

    lease = calloc(1, sizeof(*lease));
    if (!lease) {
        return false;
    }

    lease->owner = owner;
    lease->token = iris_next_buffer_lease_token++;
    lease->context = context;
    lease->generation = IrisFrameGenerationRef(generation);
    lease->ops = ops;
    IrisLeaseProtocolInit(&lease->protocol);
    for (i = 0; i < IRIS_BUFFER_MAX_OBJECTS; i++) {
        lease->export.object_fds[i] = -1;
    }
    lease->export.producer_fence_fd = -1;
    if (!lease->generation ||
        !ops->export_buffer(ops->screen, generation->buffer, &lease->export) ||
        !IrisBufferExportValidate(&lease->export)) {
        IrisBufferExportClose(&lease->export);
        IrisFrameGenerationUnref(lease->generation);
        free(lease);
        return false;
    }

    lease->next = iris_buffer_leases;
    iris_buffer_leases = lease;
    ops->live_leases++;
    *token = lease->token;
    *export = lease->export;
    return true;
}

/*
 * Duplicate lease-owned FDs for Xtrans: it queues descriptor numbers and
 * sends them later, so the lease's originals must outlive the queue entry.
 */
static int iris_dup_cloexec(int fd)
{
#if XTRANS_SEND_FDS
    int duplicate;

#ifdef F_DUPFD_CLOEXEC
    duplicate = fcntl(fd, F_DUPFD_CLOEXEC, 0);
    if (duplicate >= 0 || errno != EINVAL) {
        return duplicate;
    }
#endif

    duplicate = dup(fd);
    if (duplicate < 0) {
        return -1;
    }
    if (fcntl(duplicate, F_SETFD, FD_CLOEXEC) < 0) {
        int saved_errno = errno;

        close(duplicate);
        errno = saved_errno;
        return -1;
    }
    return duplicate;
#else
    (void) fd;
    errno = EINVAL;
    return -1;
#endif
}

bool IrisQueueFDToClient(ClientPtr owner, int fd)
{
    int transport_fd;

    if (!owner || fd < 0) {
        return false;
    }

    transport_fd = iris_dup_cloexec(fd);
    if (transport_fd < 0) {
        int saved_errno = errno;

        /* A previous FD in this batch may already be queued. */
        dixMarkClientException(owner);
        errno = saved_errno;
        return false;
    }

    if (WriteFdToClient(owner, transport_fd, TRUE) < 0) {
        int saved_errno = errno;

        /* Failed appends do not transfer ownership to Xtrans. */
        close(transport_fd);
        errno = saved_errno;
        return false;
    }
    return true;
}

static bool iris_write_fd_to_client(void *closure, int fd)
{
    return IrisQueueFDToClient(closure, fd);
}

bool IrisFrameGenerationSendAcquireFDs(ClientPtr owner, uint64_t token)
{
    IrisBufferLeasePtr lease = iris_buffer_lease_find(owner, token);

    if (!lease || !IrisLeaseProtocolCanPublishFDs(&lease->protocol) ||
        !lease->context || !lease->generation->pending ||
        !lease->export.object_count ||
        lease->export.object_count > IRIS_BUFFER_MAX_OBJECTS ||
        lease->export.producer_fence_fd < 0) {
        return false;
    }

    if (!IrisLeaseProtocolPublishFDs(&lease->protocol,
                                      lease->export.object_fds,
                                      lease->export.object_count,
                                      lease->export.producer_fence_fd,
                                      iris_write_fd_to_client, owner)) {
        if (lease->context) {
            iris_context_generation_remove(lease->context, lease->generation);
            lease->context = NULL;
        }
        iris_buffer_lease_publication_failed(lease);
        return false;
    }

    return true;
}

bool IrisFrameGenerationCommitAcquire(ClientPtr owner, uint64_t token)
{
    IrisBufferLeasePtr lease = iris_buffer_lease_find(owner, token);

    if (!lease || !IrisLeaseProtocolCanCommit(&lease->protocol)) {
        return false;
    }

    if (!lease->context ||
        !iris_context_generation_remove(lease->context, lease->generation)) {
        lease->context = NULL;
        iris_buffer_lease_quarantine(lease);
        return false;
    }
    lease->context = NULL;
    IrisBufferExportClose(&lease->export);
    if (!IrisLeaseProtocolCommit(&lease->protocol)) {
        iris_buffer_lease_quarantine(lease);
        return false;
    }

    return true;
}

bool IrisFrameGenerationAbortAcquire(ClientPtr owner, uint64_t token,
                                     bool partially_published)
{
    IrisBufferLeasePtr lease = iris_buffer_lease_find(owner, token);
    IrisLeaseAbortDisposition disposition;

    if (!lease) {
        return false;
    }

    disposition = IrisLeaseProtocolAbort(&lease->protocol, partially_published);
    if (disposition == IRIS_LEASE_ABORT_INVALID) {
        return false;
    }

    if (disposition == IRIS_LEASE_ABORT_QUARANTINE) {
        if (lease->context) {
            iris_context_generation_remove(lease->context, lease->generation);
            lease->context = NULL;
        }
        iris_buffer_lease_quarantine(lease);
    }
    else {
        iris_buffer_lease_remove(lease);
    }
    return true;
}

bool IrisFrameGenerationRelease(ClientPtr owner, uint64_t token,
                                bool no_use, int release_fence_fd)
{
    IrisBufferLeasePtr lease = iris_buffer_lease_find(owner, token);

    if (!lease || !IrisLeaseProtocolCanRelease(&lease->protocol) ||
        (no_use && release_fence_fd >= 0) ||
        (!no_use && release_fence_fd < 0)) {
        if (release_fence_fd >= 0) {
            close(release_fence_fd);
        }
        return false;
    }

    if (!no_use && !lease->ops->queue_release_fence(
            lease->ops->screen, release_fence_fd)) {
        IrisLeaseProtocolRelease(&lease->protocol, false);
        iris_buffer_lease_quarantine(lease);
        return false;
    }

    if (!IrisLeaseProtocolRelease(&lease->protocol, true)) {
        iris_buffer_lease_quarantine(lease);
        return false;
    }
    iris_buffer_lease_remove(lease);
    return true;
}

static void iris_client_state(CallbackListPtr *pcbl, void *closure, void *data)
{
    NewClientInfoRec *clientinfo = data;
    IrisContextPtr context;
    IrisBufferLeasePtr lease;

    (void) pcbl;
    (void) closure;

    if (clientinfo->client->clientState != ClientStateRetained &&
        clientinfo->client->clientState != ClientStateGone) {
        return;
    }

    context = iris_contexts;
    while (context) {
        IrisContextPtr next = context->next;

        if (context->owner == clientinfo->client) {
            IrisContextDestroy(context);
        }
        context = next;
    }

    lease = iris_buffer_leases;
    while (lease) {
        IrisBufferLeasePtr next = lease->next;

        if (lease->owner == clientinfo->client) {
            IrisLeaseProtocolClientGone(&lease->protocol);
            IrisBufferExportClose(&lease->export);
            if (iris_buffer_lease_destroy_buffer(lease)) {
                iris_buffer_lease_remove(lease);
            }
            else {
                /* Do not retain a potentially recycled ClientPtr address. */
                lease->owner = NULL;
            }
        }
        lease = next;
    }
}

bool IrisScreenFinishIfInitialized(ScreenPtr screen)
{
    IrisScreenOpsPtr ops = iris_screen_ops_for_screen(screen);

    return ops && !ops->unregistering &&
        ops->finish_if_initialized(screen);
}

bool IrisScreenSetSurfaceCapabilities(ScreenPtr screen, uint32_t capabilities)
{
    IrisScreenOpsPtr ops = iris_screen_ops_for_screen(screen);

    if (!ops || (capabilities & ~IRIS_SURFACE_CAP_REQUIRED) ||
        ops->unregistering || ops->callbacks_active != 0 ||
        ((capabilities & IRIS_SURFACE_CAP_QUEUE_DRAIN) &&
         !ops->finish_if_initialized) ||
        ((capabilities & IRIS_SURFACE_CAP_REQUIRED) ==
         IRIS_SURFACE_CAP_REQUIRED &&
         (!ops->process_snapshot || !ops->quiesce))) {
        return false;
    }

    if ((capabilities & IRIS_SURFACE_CAP_REQUIRED) !=
        IRIS_SURFACE_CAP_REQUIRED) {
        ops->capabilities = 0;
        iris_suspend_screen_surfaces(screen);
        if ((ops->pending_jobs != 0 || ops->live_generations != 0) &&
            (!ops->quiesce || !ops->quiesce(screen) ||
             ops->pending_jobs != 0 || ops->live_generations != 0)) {
            return false;
        }
    }

    ops->capabilities = capabilities;
    if ((capabilities & IRIS_SURFACE_CAP_REQUIRED) ==
        IRIS_SURFACE_CAP_REQUIRED &&
        IrisScreenFinishIfInitialized(screen)) {
        iris_rebind_screen_surfaces(screen);
    }
    return true;
}

uint32_t IrisScreenSurfaceCapabilities(ScreenPtr screen)
{
    IrisScreenOpsPtr ops = iris_screen_ops_for_screen(screen);

    return ops && !ops->unregistering ? ops->capabilities : 0;
}

bool IrisScreenHasSurfaceCapability(ScreenPtr screen) {
    return (IrisScreenSurfaceCapabilities(screen) & IRIS_SURFACE_CAP_REQUIRED) ==
        IRIS_SURFACE_CAP_REQUIRED;
}

bool IrisPrivateInit(void)
{
    return dixRegisterPrivateKey(&iris_screen_ops_private_key, PRIVATE_SCREEN, 0) &&
        dixRegisterPrivateKey(&iris_window_private_key, PRIVATE_WINDOW, 0);
}

bool IrisInit(void) {
    iris_context_resource_type =
        CreateNewResourceType(iris_context_resource_destroy, "IRISContext");
    if (!iris_context_resource_type ||
        !AddCallback(&ClientStateCallback, iris_client_state, NULL)) {
        return false;
    }

    DIX_FOR_EACH_GPU_SCREEN({
        dixScreenHookWindowDestroy(walkScreen, iris_window_destroy);
    });

    DIX_FOR_EACH_SCREEN({
        dixScreenHookWindowDestroy(walkScreen, iris_window_destroy);
    });

    return true;
}

IrisImageDescriptionPtr IrisImageDescriptionCreate(void *data, IrisObjectDestroyProc destroy) {
    IrisImageDescriptionPtr desc = calloc(1, sizeof(*desc));

    if (!desc) {
        return NULL;
    }

    desc->refcnt = 1;
    desc->data = data;
    desc->destroy = destroy;
    return desc;
}

IrisImageDescriptionPtr IrisImageDescriptionCreateParametric(
    const IrisColorDescriptionRec *description)
{
    IrisColorDescriptionRec *copy;
    IrisImageDescriptionPtr desc;

    if (!IrisColorDescriptionValidate(description)) {
        return NULL;
    }

    copy = malloc(sizeof(*copy));
    if (!copy) {
        return NULL;
    }
    *copy = *description;

    desc = IrisImageDescriptionCreate(copy, free);
    if (!desc) {
        free(copy);
        return NULL;
    }

    desc->parametric = true;
    return desc;
}

const IrisColorDescriptionRec *IrisImageDescriptionGetParametric(
    IrisImageDescriptionPtr desc)
{
    return desc && desc->parametric ? desc->data : NULL;
}

IrisImageDescriptionPtr IrisImageDescriptionRef(IrisImageDescriptionPtr desc) {
    if (!desc) {
        return NULL;
    }

    if (!desc->refcnt) {
        return NULL;
    }
    if (desc->refcnt == UINT_MAX) {
        return NULL;
    }

    desc->refcnt++;
    return desc;
}

void IrisImageDescriptionUnref(IrisImageDescriptionPtr desc) {
    if (!desc) {
        return;
    }

    if (!desc->refcnt) {
        return;
    }
    if (--desc->refcnt != 0) {
        return;
    }

    if (desc->destroy) {
        desc->destroy(desc->data);
    }
    free(desc);
}

IrisPixelFormatPtr IrisPixelFormatCreate(IrisPixelFormatMatchesPixmapProc matches,
                      void *data, IrisObjectDestroyProc destroy) {
    IrisPixelFormatPtr format = calloc(1, sizeof(*format));

    if (!format || !matches) {
        free(format);
        return NULL;
    }

    format->refcnt = 1;
    format->matches = matches;
    format->data = data;
    format->destroy = destroy;
    return format;
}

IrisPixelFormatPtr IrisPixelFormatCreatePacked(
    IrisPixelFormatMatchesPixmapProc matches,
    const IrisPackedPixelFormatRec *format)
{
    IrisPackedPixelFormatRec *copy;
    IrisPixelFormatPtr object;

    if (!matches || !IrisPackedPixelFormatValidate(format)) {
        return NULL;
    }

    copy = malloc(sizeof(*copy));
    if (!copy) {
        return NULL;
    }
    *copy = *format;

    object = IrisPixelFormatCreate(matches, copy, free);
    if (!object) {
        free(copy);
        return NULL;
    }

    object->packed = true;
    return object;
}

const IrisPackedPixelFormatRec *IrisPixelFormatGetPacked(
    IrisPixelFormatPtr format)
{
    return format && format->packed ? format->data : NULL;
}

IrisPixelFormatPtr IrisPixelFormatRef(IrisPixelFormatPtr format) {
    if (!format) {
        return NULL;
    }

    if (!format->refcnt) {
        return NULL;
    }
    if (format->refcnt == UINT_MAX) {
        return NULL;
    }

    format->refcnt++;
    return format;
}

void IrisPixelFormatUnref(IrisPixelFormatPtr format) {
    if (!format) {
        return;
    }

    if (!format->refcnt) {
        return;
    }
    if (--format->refcnt != 0) {
        return;
    }

    if (format->destroy) {
        format->destroy(format->data);
    }
    free(format);
}

bool IrisPixmapAssociate(PixmapPtr pixmap, IrisImageDescriptionPtr desc,
                         IrisPixelFormatPtr format,
                         enum IrisAlphaMode alpha_mode) {
    IrisPixmapStorageStatePtr state;
    IrisPixmapAssociationPtr association;

    if (!pixmap || !desc || !format || !format->matches ||
        alpha_mode < IRIS_ALPHA_NONE ||
        alpha_mode > IRIS_ALPHA_PREMULTIPLIED_LINEAR ||
        !format->matches(pixmap, format->data)) {
        return false;
    }

    if (desc->parametric && !IrisColorDescriptionValidate(desc->data)) {
        return false;
    }

    if (format->packed &&
        !IrisPackedPixelFormatValidateAlphaMode(format->data, alpha_mode)) {
        return false;
    }

    if (desc->parametric && format->packed &&
        !IrisPackedPixelFormatValidateColorDescription(format->data, desc->data)) {
        return false;
    }

    state = iris_storage_state(pixmap, true);
    if (!state) {
        return false;
    }

    if (state->association &&
        state->association->description == desc &&
        state->association->format == format &&
        state->association->alpha_mode == alpha_mode) {
        return true;
    }

    if (state->active_epoch) {
        return false;
    }

    association = iris_association_create(desc, format, alpha_mode);
    if (!association) {
        return false;
    }

    iris_association_unref(state->association);
    state->association = association;
    return true;
}

int IrisPixmapCanExposeWritable(PixmapPtr pixmap) {
    IrisPixmapStorageStatePtr state;

    if (!pixmap) {
        return BadPixmap;
    }

    state = iris_storage_state(pixmap, true);
    if (!state) {
        return BadAlloc;
    }
    if (state->active_epoch || state->read_refs != 0) {
        return BadAccess;
    }

    return Success;
}

bool IrisPixmapBackingWillExchange(PixmapPtr pixmap) {
    IrisPixmapStorageStatePtr state = iris_storage_state(pixmap, false);

    if (!state) {
        return true;
    }

    if (!state->active_epoch && state->read_refs == 0) {
        return true;
    }

    /*
     * Queue drain completes server-side work, not an external consumer's
     * release. The backing cannot be exchanged while a read lease is held.
     */
    if (state->read_refs != 0) {
        return false;
    }

    if (!IrisScreenFinishIfInitialized(pixmap->drawable.pScreen)) {
        return false;
    }

    if (state->active_epoch) {
        IrisSurfaceEpochPtr epoch = state->active_epoch;
        IrisSurfacePtr surface = epoch->surface;

        if (!surface || surface->current_epoch != epoch || surface->revoked) {
            return false;
        }

        iris_surface_invalidate_dri2(surface->window);
    }

    return true;
}

void IrisPixmapBackingExchanged(PixmapPtr pixmap, PixmapPtr old_backing) {
    IrisPixmapStorageStatePtr old_state = iris_storage_state(old_backing, false);
    IrisSurfaceEpochPtr old_epoch;
    IrisSurfacePtr surface;

    if (!old_state) {
        return;
    }

    old_epoch = old_state->active_epoch;
    if (old_epoch && old_epoch->surface &&
        old_epoch->surface->current_epoch == old_epoch) {
        surface = old_epoch->surface;
        iris_surface_rebind(surface, pixmap);
        return;
    }

    if (old_state->association) {
        IrisPixmapAssociate(pixmap,
                            old_state->association->description,
                            old_state->association->format,
                            old_state->association->alpha_mode);
    }
}

/*
 * Handle a pairwise backing exchange as one operation. Both storage records
 * have already moved with their physical GLAMOR backings; capture both sides
 * before rebinding either Surface, otherwise the first rebind can be mistaken
 * for the second side's old active epoch.
 */
void IrisPixmapBackingsExchanged(PixmapPtr first, PixmapPtr second) {
    IrisPixmapStorageStatePtr first_state;
    IrisPixmapStorageStatePtr second_state;
    IrisSurfaceEpochPtr first_old_epoch;
    IrisSurfaceEpochPtr second_old_epoch;
    IrisSurfacePtr first_surface = NULL;
    IrisSurfacePtr second_surface = NULL;
    IrisPixmapAssociationPtr first_association = NULL;
    IrisPixmapAssociationPtr second_association = NULL;

    if (!first || !second || first == second) {
        return;
    }

    first_state = iris_storage_state(first, false);
    second_state = iris_storage_state(second, false);
    if (first_state == second_state) {
        return;
    }

    /* After the exchange, second_state belongs to first's former backing. */
    first_old_epoch = second_state ? second_state->active_epoch : NULL;
    second_old_epoch = first_state ? first_state->active_epoch : NULL;
    if (first_old_epoch && first_old_epoch->surface &&
        first_old_epoch->surface->current_epoch == first_old_epoch &&
        !first_old_epoch->surface->revoked) {
        first_surface = IrisSurfaceRef(first_old_epoch->surface);
        if (!first_surface) {
            IrisSurfaceSuspend(first_old_epoch->surface);
            first_old_epoch = NULL;
        }
    }
    if (second_old_epoch && second_old_epoch->surface &&
        second_old_epoch->surface->current_epoch == second_old_epoch &&
        !second_old_epoch->surface->revoked) {
        second_surface = IrisSurfaceRef(second_old_epoch->surface);
        if (!second_surface) {
            IrisSurfaceSuspend(second_old_epoch->surface);
            second_old_epoch = NULL;
        }
    }

    if (second_state && second_state->association) {
        first_association = iris_association_ref(second_state->association);
    }
    if (first_state && first_state->association) {
        second_association = iris_association_ref(first_state->association);
    }

    /*
     * A failed preflight must not leave either Surface claiming that its
     * previous storage is still attached to its Pixmap.
     */
    if ((first_state && first_state->read_refs != 0) ||
        (second_state && second_state->read_refs != 0)) {
        if (first_surface) {
            IrisSurfaceSuspend(first_surface);
        }
        if (second_surface && second_surface != first_surface) {
            IrisSurfaceSuspend(second_surface);
        }
        goto out;
    }

    if (first_old_epoch) {
        iris_storage_retire_epoch(first_old_epoch);
    }
    if (second_old_epoch && second_old_epoch != first_old_epoch) {
        iris_storage_retire_epoch(second_old_epoch);
    }

    if (first_surface) {
        iris_surface_rebind(first_surface, first);
    } else if (first_association) {
        IrisPixmapAssociate(first, first_association->description,
                            first_association->format,
                            first_association->alpha_mode);
    }

    if (second_surface && second_surface != first_surface) {
        iris_surface_rebind(second_surface, second);
    } else if (!second_surface && second_association) {
        IrisPixmapAssociate(second, second_association->description,
                            second_association->format,
                            second_association->alpha_mode);
    }

out:
    iris_association_unref(first_association);
    iris_association_unref(second_association);
    IrisSurfaceUnref(first_surface);
    IrisSurfaceUnref(second_surface);
}

int IrisPixmapMarkExposed(PixmapPtr pixmap) {
    IrisPixmapStorageStatePtr state;
    IrisSurfacePtr surface = NULL;

    if (!pixmap) {
        return BadPixmap;
    }

    state = iris_storage_state(pixmap, true);
    if (!state) {
        return BadAlloc;
    }

    if (state->active_epoch) {
        surface = state->active_epoch->surface;
    }

    state->exposed = true;
    if (surface || state->read_refs != 0) {
        if (surface) {
            iris_surface_revoke(surface, true);
        }
        return BadAccess;
    }

    return Success;
}

IrisContextPtr IrisContextCreate(ClientPtr owner, XID id, ScreenPtr screen) {
    IrisContextPtr context;

    if (!owner || !id || !screen || !iris_context_resource_type ||
        iris_next_context_incarnation == UINT64_MAX) {
        return NULL;
    }

#ifdef XINERAMA
    /*
     * Surface, Generation and Lease state is currently scoped to one physical
     * ScreenRec. Do not admit a logical PanoramiX Context until an atomic
     * all-screen implementation exists.
     */
    if (PanoramiXIsEnabled()) {
        return NULL;
    }
#endif

    screen = iris_logical_screen(screen);
    if (!CompositeRootSubwindowsManualRedirectOwner(owner, screen)) {
        return NULL;
    }

    for (context = iris_contexts; context; context = context->next) {
        if (context->screen == screen) {
            return NULL;
        }
    }

    context = calloc(1, sizeof(*context));
    if (!context) {
        return NULL;
    }

    context->id = id;
    context->owner = owner;
    context->screen = screen;
    context->incarnation = iris_next_context_incarnation++;
    IrisGenerationRegistryInit(&context->generations,
                               iris_generation_registry_ref,
                               iris_generation_registry_unref);

    if (!AddResource(id, iris_context_resource_type, context)) {
        free(context);
        return NULL;
    }

    context->next = iris_contexts;
    iris_contexts = context;
    return context;
}

IrisContextPtr IrisContextLookup(ClientPtr owner, XID id) {
    IrisContextPtr context = NULL;

    if (dixLookupResourceByType((void **) &context, id,
                                iris_context_resource_type, owner,
                                DixReadAccess) != Success) {
        return NULL;
    }

    return context;
}

void IrisContextDestroy(IrisContextPtr context) {
    if (context && context->id) {
        FreeResource(context->id, X11_RESTYPE_NONE);
    }
}

void IrisRootSubwindowsManualRedirectLost(WindowPtr root) {
    IrisContextPtr context;

    if (!root || !root->drawable.pScreen ||
        root != root->drawable.pScreen->root) {
        return;
    }

    context = iris_contexts;
    while (context) {
        IrisContextPtr next = context->next;

        if (context->screen == iris_logical_screen(root->drawable.pScreen)) {
            IrisContextDestroy(context);
        }
        context = next;
    }
}

IrisSurfacePtr IrisSurfaceSubscribe(IrisContextPtr context, ClientPtr owner,
                     WindowPtr window, IrisImageDescriptionPtr desc,
                     IrisPixelFormatPtr format, enum IrisAlphaMode alpha_mode) {
    IrisSurfacePtr surface;
    PixmapPtr pixmap;

    if (!context || !owner || context->owner != owner || !window ||
        !desc || !format || alpha_mode < IRIS_ALPHA_NONE ||
        alpha_mode > IRIS_ALPHA_PREMULTIPLIED_LINEAR ||
        context->screen != iris_logical_screen(window->drawable.pScreen) ||
        !window->viewable || window->redirectDraw == RedirectDrawNone ||
        !CompositeWindowManualRedirectOwner(owner, window) ||
        !dixPrivateKeyRegistered(&iris_window_private_key) ||
        iris_surface_for_window(window) ||
        iris_next_surface_incarnation == UINT64_MAX ||
        !IrisScreenHasSurfaceCapability(window->drawable.pScreen) ||
        !IrisScreenFinishIfInitialized(window->drawable.pScreen)) {
        return NULL;
    }

    pixmap = window->drawable.pScreen->GetWindowPixmap(window);
    if (!pixmap) {
        return NULL;
    }

    surface = calloc(1, sizeof(*surface));
    if (!surface) {
        return NULL;
    }

    surface->description = IrisImageDescriptionRef(desc);
    surface->format = IrisPixelFormatRef(format);
    surface->alpha_mode = alpha_mode;
    if (!surface->description || !surface->format) {
        IrisImageDescriptionUnref(surface->description);
        IrisPixelFormatUnref(surface->format);
        free(surface);
        return NULL;
    }

    surface->refcnt = 1;
    surface->incarnation = iris_next_surface_incarnation++;
    surface->window = window;
    surface->context = context;
    surface->dirty_serial = 1;
    surface->dirty = true;
    surface->damage = DamageCreate(iris_surface_damage_report,
                                   iris_surface_damage_destroy,
                                   DamageReportNonEmpty, FALSE,
                                   window->drawable.pScreen, surface);
    if (!surface->damage) {
        surface->window = NULL;
        surface->context = NULL;
        surface->revoked = true;
        IrisSurfaceUnref(surface);
        return NULL;
    }
    DamageSetReportAfterOp(surface->damage, TRUE);

    if (!iris_surface_rebind(surface, pixmap)) {
        DamageDestroy(surface->damage);
        surface->damage = NULL;
        surface->window = NULL;
        surface->context = NULL;
        surface->revoked = true;
        IrisSurfaceUnref(surface);
        return NULL;
    }

    DamageRegister(&window->drawable, surface->damage);
    dixSetPrivate(&window->devPrivates, &iris_window_private_key, surface);
    surface->context_next = context->surfaces;
    context->surfaces = surface;
    iris_surface_schedule(surface);
    return surface;
}

IrisSurfacePtr IrisSurfaceRef(IrisSurfacePtr surface) {
    if (!surface) {
        return NULL;
    }

    if (!surface->refcnt) {
        return NULL;
    }
    if (surface->refcnt == UINT_MAX) {
        return NULL;
    }

    surface->refcnt++;
    return surface;
}

void IrisSurfaceUnref(IrisSurfacePtr surface) {
    if (!surface) {
        return;
    }

    if (!surface->refcnt) {
        return;
    }
    if (--surface->refcnt != 0) {
        return;
    }

    if (surface->current_epoch || surface->generation) {
        surface->refcnt = 1;
        ErrorF("IRIS: refusing to free surface with live epoch or generation\n");
        return;
    }
    IrisImageDescriptionUnref(surface->description);
    IrisPixelFormatUnref(surface->format);
    free(surface);
}

void IrisSurfaceUnsubscribe(IrisSurfacePtr surface) {
    iris_surface_revoke(surface, true);
}

IrisSurfacePtr IrisSurfaceForDrawable(DrawablePtr drawable) {
    WindowPtr window;
    IrisSurfacePtr surface;

    if (!drawable || drawable->type != DRAWABLE_WINDOW) {
        return NULL;
    }

    window = (WindowPtr) drawable;
    surface = iris_surface_for_window(window);
    if (surface && surface->resume_pending && !surface->revoked &&
        IrisScreenHasSurfaceCapability(window->drawable.pScreen) &&
        IrisScreenFinishIfInitialized(window->drawable.pScreen)) {
        surface->resume_pending = false;
        IrisWindowGeometryChanged(window);
    }

    return surface;
}

IrisSurfaceEpochPtr IrisSurfaceEpochRef(IrisSurfaceEpochPtr epoch) {
    if (!epoch) {
        return NULL;
    }

    if (!epoch->refcnt) {
        return NULL;
    }
    if (epoch->refcnt == UINT_MAX) {
        return NULL;
    }

    epoch->refcnt++;
    return epoch;
}

void IrisSurfaceEpochUnref(IrisSurfaceEpochPtr epoch) {
    if (!epoch) {
        return;
    }

    if (!epoch->refcnt) {
        return;
    }
    if (--epoch->refcnt != 0) {
        return;
    }

    if (epoch->read_refs) {
        epoch->refcnt = epoch->read_refs;
        ErrorF("IRIS: retaining surface epoch with outstanding reads\n");
        return;
    }
    IrisSurfacePtr surface = epoch->surface;

    iris_storage_retire_epoch(epoch);
    iris_association_unref(epoch->association);
    dixDestroyPixmap(epoch->pixmap, 0);
    PixmapStorageUnref(epoch->storage);
    free(epoch);
    IrisSurfaceUnref(surface);
}

bool IrisSurfaceEpochBeginRead(IrisSurfaceEpochPtr epoch) {
    IrisPixmapStorageStatePtr state;

    if (!epoch || epoch->retired) {
        return false;
    }

    state = PixmapStorageGetPrivate(epoch->storage);
    if (!state || state->active_epoch != epoch ||
        !IrisSurfaceEpochIsCurrent(epoch->surface, epoch) ||
        state->read_refs == UINT_MAX || epoch->read_refs == UINT_MAX ||
        !IrisSurfaceEpochRef(epoch)) {
        return false;
    }

    state->read_refs++;
    epoch->read_refs++;
    return true;
}

void IrisSurfaceEpochEndRead(IrisSurfaceEpochPtr epoch) {
    IrisPixmapStorageStatePtr state;
    IrisSurfacePtr surface;

    if (!epoch) {
        return;
    }

    if (!epoch->read_refs) {
        ErrorF("IRIS: ignoring unmatched surface epoch read release\n");
        return;
    }

    state = PixmapStorageGetPrivate(epoch->storage);
    if (!state || !state->read_refs) {
        ErrorF("IRIS: refusing surface epoch release with inconsistent storage state\n");
        return;
    }
    state->read_refs--;
    epoch->read_refs--;

    surface = epoch->surface;
    if (state && state->read_refs == 0 && surface && surface->suspended &&
        !surface->revoked && surface->window) {
        surface->resume_pending = true;
    }

    IrisSurfaceEpochUnref(epoch);
}

bool IrisSurfaceEpochIsCurrent(IrisSurfacePtr surface, IrisSurfaceEpochPtr epoch) {
    return surface && epoch && epoch->surface == surface &&
        !surface->revoked && !surface->suspended && surface->window &&
        surface->current_epoch == epoch && !epoch->retired &&
        epoch->pixmap &&
        epoch->pixmap->drawable.width == epoch->width &&
        epoch->pixmap->drawable.height == epoch->height &&
        surface->window->drawable.width == epoch->window_width &&
        surface->window->drawable.height == epoch->window_height &&
        surface->window->drawable.x == epoch->window_x &&
        surface->window->drawable.y == epoch->window_y &&
        surface->window->borderWidth == epoch->border_width &&
        surface->window->drawable.pScreen->GetWindowPixmap(surface->window) ==
            epoch->pixmap &&
        PixmapStorageGet(epoch->pixmap) == epoch->storage;
}

IrisSourceSnapshotPtr IrisSurfaceSnapshotCreate(IrisSurfacePtr surface)
{
    IrisSourceSnapshotPtr snapshot = NULL;
    IrisSurfaceEpochPtr epoch = NULL;
    IrisImageDescriptionPtr description = NULL;
    IrisPixelFormatPtr format = NULL;
    PixmapStorageRec *storage = NULL;
    PixmapPtr source;
    PixmapPtr pixmap = NULL;
    ScreenPtr screen;
    GCPtr gc = NULL;
    RegionPtr clip = NULL;
    BoxRec box;
    ChangeGCVal values[2];
    uint64_t source_revision;
    bool read_started = false;

    if (!surface || surface->revoked || surface->suspended ||
        !surface->dirty || surface->snapshot_inflight ||
        !surface->current_epoch) {
        return NULL;
    }

    epoch = IrisSurfaceEpochRef(surface->current_epoch);
    if (!epoch || !IrisSurfaceEpochIsCurrent(surface, epoch)) {
        goto failure;
    }

    source = epoch->pixmap;
    screen = source->drawable.pScreen;
    if (!epoch->association || !source->drawable.width ||
        !source->drawable.height || source->drawable.bitsPerPixel > 32 ||
        !IrisScreenHasSurfaceCapability(screen) ||
        !IrisScreenFinishIfInitialized(screen)) {
        goto failure;
    }

    source_revision = surface->dirty_serial;
    description = IrisImageDescriptionRef(epoch->association->description);
    format = IrisPixelFormatRef(epoch->association->format);
    if (!description || !format) {
        goto failure;
    }

    pixmap = screen->CreatePixmap(screen, epoch->width, epoch->height,
                                  source->drawable.depth, 0);
    if (!pixmap) {
        goto failure;
    }

    if (pixmap->drawable.width != epoch->width ||
        pixmap->drawable.height != epoch->height ||
        pixmap->drawable.bitsPerPixel != source->drawable.bitsPerPixel ||
        !IrisPixmapAssociate(pixmap, description, format,
                             epoch->association->alpha_mode)) {
        goto failure;
    }

    storage = PixmapStorageRef(PixmapStorageGet(pixmap));
    if (!storage) {
        goto failure;
    }

    snapshot = calloc(1, sizeof(*snapshot));
    if (!snapshot) {
        goto failure;
    }

    snapshot->refcnt = 1;
    snapshot->surface = IrisSurfaceRef(surface);
    if (!snapshot->surface) {
        free(snapshot);
        snapshot = NULL;
        goto failure;
    }
    snapshot->pixmap = pixmap;
    snapshot->storage = storage;
    snapshot->description = description;
    snapshot->format = format;
    snapshot->alpha_mode = epoch->association->alpha_mode;
    snapshot->source_revision = source_revision;
    snapshot->epoch_number = epoch->number;
    snapshot->window_width = epoch->window_width;
    snapshot->window_height = epoch->window_height;
    snapshot->window_x = epoch->window_x;
    snapshot->window_y = epoch->window_y;
    snapshot->border_width = epoch->border_width;
    pixmap = NULL;
    storage = NULL;
    description = NULL;
    format = NULL;

    gc = GetScratchGC(source->drawable.depth, screen);
    if (!gc) {
        goto failure;
    }

    values[0].val = GXcopy;
    values[1].val = UINT32_MAX;
    if (ChangeGC(NULL, gc, GCFunction | GCPlaneMask, values) != Success) {
        goto failure;
    }

    box.x1 = 0;
    box.y1 = 0;
    box.x2 = epoch->width;
    box.y2 = epoch->height;
    clip = REGION_CREATE(screen, &box, 1);
    if (!clip) {
        goto failure;
    }

    (*gc->funcs->ChangeClip)(gc, CT_REGION, clip, 0);
    clip = NULL;
    ValidateGC(&snapshot->pixmap->drawable, gc);

    if (!IrisSurfaceEpochBeginRead(epoch)) {
        goto failure;
    }
    read_started = true;

    (void) gc->ops->CopyArea(&source->drawable, &snapshot->pixmap->drawable,
                             gc, 0, 0, epoch->width, epoch->height, 0, 0);
    FreeScratchGC(gc);
    gc = NULL;

    /*
     * The private snapshot is not immutable until its source copy completes.
     * Failure here is fatal: releasing the read lease or pixmap could race
     * commands that may still reference either backing.
     */
    if (!IrisScreenFinishIfInitialized(screen)) {
        FatalError("IRIS source snapshot lost its GLAMOR queue drain");
    }

    IrisSurfaceEpochEndRead(epoch);
    read_started = false;

    /*
     * Keep the dirty revision pending until the downstream transform and
     * publication complete. The snapshot owns the in-flight slot meanwhile.
     */
    surface->snapshot_inflight = true;

    IrisSurfaceEpochUnref(epoch);
    return snapshot;

failure:
    if (gc) {
        FreeScratchGC(gc);
    }
    if (clip) {
        REGION_DESTROY(screen, clip);
    }
    if (read_started) {
        IrisSurfaceEpochEndRead(epoch);
    }
    IrisSurfaceEpochUnref(epoch);
    if (snapshot) {
        IrisSourceSnapshotUnref(snapshot);
    } else {
        if (pixmap) {
            dixDestroyPixmap(pixmap, 0);
        }
        PixmapStorageUnref(storage);
        IrisImageDescriptionUnref(description);
        IrisPixelFormatUnref(format);
    }
    return NULL;
}

IrisSourceSnapshotPtr IrisSourceSnapshotRef(IrisSourceSnapshotPtr snapshot)
{
    if (!snapshot) {
        return NULL;
    }

    if (!snapshot->refcnt) {
        return NULL;
    }
    if (snapshot->refcnt == UINT_MAX) {
        return NULL;
    }

    snapshot->refcnt++;
    return snapshot;
}

static void iris_surface_drop_generation(IrisSurfacePtr surface)
{
    IrisFrameGenerationPtr generation;

    if (!surface) {
        return;
    }

    generation = surface->generation;
    surface->generation = NULL;
    if (surface->context) {
        iris_context_generation_drop_surface(surface->context,
                                             surface->incarnation);
    }
    IrisFrameGenerationUnref(generation);
}

void IrisSourceSnapshotUnref(IrisSourceSnapshotPtr snapshot)
{
    if (!snapshot) {
        return;
    }

    if (!snapshot->refcnt) {
        return;
    }
    if (--snapshot->refcnt != 0) {
        return;
    }

    if (snapshot->ops) {
        snapshot->refcnt = 1;
        ErrorF("IRIS: retaining source snapshot with active backend job\n");
        return;
    }
    if (!snapshot->finished && snapshot->surface) {
        snapshot->surface->snapshot_inflight = false;
    }

    dixDestroyPixmap(snapshot->pixmap, 0);
    PixmapStorageUnref(snapshot->storage);
    IrisImageDescriptionUnref(snapshot->description);
    IrisPixelFormatUnref(snapshot->format);
    IrisSurfaceUnref(snapshot->surface);
    free(snapshot);
}

PixmapPtr IrisSourceSnapshotPixmap(IrisSourceSnapshotPtr snapshot)
{
    return snapshot ? snapshot->pixmap : NULL;
}

IrisImageDescriptionPtr IrisSourceSnapshotImageDescription(IrisSourceSnapshotPtr snapshot)
{
    return snapshot ? snapshot->description : NULL;
}

IrisPixelFormatPtr IrisSourceSnapshotPixelFormat(IrisSourceSnapshotPtr snapshot)
{
    return snapshot ? snapshot->format : NULL;
}

enum IrisAlphaMode IrisSourceSnapshotAlphaMode(IrisSourceSnapshotPtr snapshot)
{
    return snapshot ? snapshot->alpha_mode : IRIS_ALPHA_NONE;
}

uint64_t IrisSourceSnapshotRevision(IrisSourceSnapshotPtr snapshot)
{
    return snapshot ? snapshot->source_revision : 0;
}

uint64_t IrisSourceSnapshotEpoch(IrisSourceSnapshotPtr snapshot)
{
    return snapshot ? snapshot->epoch_number : 0;
}

bool IrisSourceSnapshotIsCurrent(IrisSourceSnapshotPtr snapshot)
{
    IrisSurfacePtr surface;

    if (!snapshot || snapshot->finished) {
        return false;
    }

    surface = snapshot->surface;
    return surface && surface->snapshot_inflight &&
        IrisSurfaceEpochIsCurrent(surface, surface->current_epoch) &&
        surface->current_epoch->number == snapshot->epoch_number &&
        surface->dirty_serial == snapshot->source_revision;
}

static void iris_source_snapshot_finish(IrisSourceSnapshotPtr snapshot,
                                        bool retry)
{
    IrisSurfacePtr surface = snapshot->surface;
    IrisScreenOpsPtr ops = snapshot->ops;

    snapshot->finished = true;
    snapshot->ops = NULL;
    if (ops) {
        if (ops->pending_jobs) {
            ops->pending_jobs--;
        } else {
            ErrorF("IRIS: inconsistent pending snapshot job count\n");
        }
    }
    if (surface) {
        surface->snapshot_inflight = false;
        if (retry && surface->dirty) {
            iris_surface_schedule(surface);
        }
    }
}

bool IrisSourceSnapshotProducerComplete(IrisSourceSnapshotPtr snapshot,
                                         bool success)
{
    if (!snapshot || snapshot->finished || snapshot->producer_complete ||
        !snapshot->ops) {
        return false;
    }

    if (!success) {
        iris_source_snapshot_finish(snapshot,
                                    !IrisSourceSnapshotIsCurrent(snapshot));
        return false;
    }

    snapshot->producer_complete = true;
    return true;
}

IrisFrameGenerationPtr IrisSourceSnapshotPublish(
    IrisSourceSnapshotPtr snapshot, void *buffer,
    IrisObjectDestroyProc destroy)
{
    IrisFrameGenerationPtr generation;
    IrisFrameGenerationPtr old_generation;
    IrisSurfacePtr surface;

    if (!snapshot || snapshot->finished || !snapshot->producer_complete ||
        !snapshot->ops || !buffer || !destroy) {
        return NULL;
    }

    surface = snapshot->surface;
    if (!IrisSourceSnapshotIsCurrent(snapshot)) {
        iris_source_snapshot_finish(snapshot, true);
        return NULL;
    }

    if (!surface->context ||
        surface->context->next_generation == UINT64_MAX ||
        snapshot->ops->live_generations == UINT_MAX) {
        return NULL;
    }

    generation = calloc(1, sizeof(*generation));
    if (!generation) {
        return NULL;
    }

    generation->description = IrisImageDescriptionRef(snapshot->description);
    generation->format = IrisPixelFormatRef(snapshot->format);
    generation->alpha_mode = snapshot->alpha_mode;
    if (!generation->description || !generation->format) {
        IrisImageDescriptionUnref(generation->description);
        IrisPixelFormatUnref(generation->format);
        free(generation);
        return NULL;
    }

    generation->refcnt = 1;
    generation->ops = snapshot->ops;
    generation->buffer = buffer;
    generation->destroy = destroy;
    generation->source_revision = snapshot->source_revision;
    generation->epoch_number = snapshot->epoch_number;
    generation->identity.context_incarnation = surface->context->incarnation;
    generation->identity.surface_incarnation = surface->incarnation;
    generation->identity.generation_number = ++surface->context->next_generation;
    generation->identity.window = surface->window->drawable.id;
    generation->geometry.width = snapshot->window_width;
    generation->geometry.height = snapshot->window_height;
    generation->geometry.x = snapshot->window_x;
    generation->geometry.y = snapshot->window_y;
    generation->geometry.border_width = snapshot->border_width;
    generation->ops->live_generations++;

    generation->pending = true;
    if (!IrisGenerationRegistryInsert(&surface->context->generations,
                                      generation->identity.context_incarnation,
                                      generation->identity.surface_incarnation,
                                      generation->identity.generation_number,
                                      generation,
                                      IRIS_MAX_PENDING_GENERATIONS_PER_SURFACE)) {
        generation->pending = false;
        generation->buffer = NULL;
        generation->buffer_destroyed = true;
        IrisFrameGenerationUnref(generation);
        return NULL;
    }

    old_generation = surface->generation;
    surface->generation = generation;
    surface->dirty = false;
    iris_source_snapshot_finish(snapshot, false);
    IrisFrameGenerationUnref(old_generation);

    return IrisFrameGenerationRef(generation);
}

void IrisSourceSnapshotAbort(IrisSourceSnapshotPtr snapshot)
{
    if (!snapshot || snapshot->finished) {
        return;
    }

    iris_source_snapshot_finish(snapshot,
                                !IrisSourceSnapshotIsCurrent(snapshot));
}

IrisFrameGenerationPtr IrisFrameGenerationRef(
    IrisFrameGenerationPtr generation)
{
    if (!generation) {
        return NULL;
    }

    if (!generation->refcnt) {
        return NULL;
    }
    if (generation->refcnt == UINT_MAX) {
        return NULL;
    }

    generation->refcnt++;
    return generation;
}

void IrisFrameGenerationUnref(IrisFrameGenerationPtr generation)
{
    IrisScreenOpsPtr ops;

    if (!generation) {
        return;
    }

    if (!generation->refcnt) {
        return;
    }
    if (--generation->refcnt != 0) {
        return;
    }

    ops = generation->ops;
    if (!generation->buffer_destroyed) {
        generation->destroy(generation->buffer);
    }
    IrisImageDescriptionUnref(generation->description);
    IrisPixelFormatUnref(generation->format);
    if (ops && ops->live_generations) {
        ops->live_generations--;
    } else {
        ErrorF("IRIS: inconsistent live frame generation count\n");
    }
    free(generation);
}

void *IrisFrameGenerationBuffer(IrisFrameGenerationPtr generation)
{
    return generation && !generation->buffer_destroyed ?
        generation->buffer : NULL;
}

uint64_t IrisFrameGenerationRevision(IrisFrameGenerationPtr generation)
{
    return generation ? generation->source_revision : 0;
}

bool IrisFrameGenerationGetIdentity(
    IrisFrameGenerationPtr generation,
    IrisFrameGenerationIdentityRec *identity)
{
    if (!generation || !identity) {
        return false;
    }

    *identity = generation->identity;
    return true;
}

uint64_t IrisFrameGenerationEpoch(IrisFrameGenerationPtr generation)
{
    return generation ? generation->epoch_number : 0;
}

IrisImageDescriptionPtr IrisFrameGenerationImageDescription(
    IrisFrameGenerationPtr generation)
{
    return generation ? generation->description : NULL;
}

IrisPixelFormatPtr IrisFrameGenerationPixelFormat(
    IrisFrameGenerationPtr generation)
{
    return generation ? generation->format : NULL;
}

enum IrisAlphaMode IrisFrameGenerationAlphaMode(
    IrisFrameGenerationPtr generation)
{
    return generation ? generation->alpha_mode : IRIS_ALPHA_NONE;
}

void IrisFrameGenerationWindowGeometry(IrisFrameGenerationPtr generation,
                                        IrisWindowGeometryRec *geometry)
{
    if (!generation || !geometry) {
        return;
    }

    *geometry = generation->geometry;
}

IrisFrameGenerationPtr IrisSurfaceCurrentGeneration(IrisSurfacePtr surface)
{
    return surface ? IrisFrameGenerationRef(surface->generation) : NULL;
}

/*
 * Queue one coalesced snapshot-processing pass. The work item owns a Surface
 * reference, so revocation can detach the Window without freeing its state.
 */
static void iris_surface_schedule(IrisSurfacePtr surface)
{
    IrisSurfacePtr ref;

    if (!surface || surface->revoked || surface->suspended ||
        !surface->dirty || surface->snapshot_inflight ||
        surface->work_queued || !surface->current_epoch ||
        !surface->window) {
        return;
    }

    ref = IrisSurfaceRef(surface);
    if (!ref) {
        return;
    }

    surface->work_queued = true;
    if (!QueueWorkProc(iris_surface_work_proc, NULL, ref)) {
        surface->work_queued = false;
        IrisSurfaceUnref(ref);
    }
}

static Bool iris_surface_work_proc(ClientPtr client, void *closure)
{
    IrisSurfacePtr surface = closure;
    IrisSourceSnapshotPtr snapshot;
    IrisScreenOpsPtr ops;
    ScreenPtr screen;

    (void) client;

    surface->work_queued = false;
    if (surface->revoked || surface->suspended || !surface->dirty ||
        surface->snapshot_inflight || !surface->current_epoch ||
        !surface->window) {
        goto done;
    }

    screen = surface->window->drawable.pScreen;
    ops = iris_screen_ops_for_screen(screen);

    if (!ops || ops->unregistering || !ops->process_snapshot ||
        !IrisScreenHasSurfaceCapability(screen) ||
        ops->pending_jobs == UINT_MAX) {
        goto done;
    }

    snapshot = IrisSurfaceSnapshotCreate(surface);
    if (snapshot) {
        IrisSourceSnapshotPtr backend_snapshot =
            IrisSourceSnapshotRef(snapshot);

        if (!backend_snapshot) {
            IrisSourceSnapshotUnref(snapshot);
            goto done;
        }

        ops->pending_jobs++;
        ops->callbacks_active++;
        snapshot->ops = ops;
        if (!ops->process_snapshot(backend_snapshot)) {
            if (snapshot->ops == ops) {
                (void) IrisSourceSnapshotProducerComplete(backend_snapshot, false);
                IrisSourceSnapshotUnref(backend_snapshot);
            } else {
                ErrorF("IRIS: snapshot processor returned false after consuming snapshot\n");
            }
        }
        if (ops->callbacks_active) {
            ops->callbacks_active--;
        } else {
            ErrorF("IRIS: inconsistent active snapshot callback count\n");
        }
        IrisSourceSnapshotUnref(snapshot);
    }

done:
    IrisSurfaceUnref(surface);
    return TRUE;
}

/* Snapshot completion and generation publication are separate operations. */

void IrisSourceSnapshotWindowGeometry(IrisSourceSnapshotPtr snapshot,
                                      IrisWindowGeometryRec *geometry)
{
    if (!snapshot || !geometry) {
        return;
    }

    geometry->width = snapshot->window_width;
    geometry->height = snapshot->window_height;
    geometry->x = snapshot->window_x;
    geometry->y = snapshot->window_y;
    geometry->border_width = snapshot->border_width;
}

uint64_t IrisSurfaceEpochNumber(IrisSurfaceEpochPtr epoch) {
    return epoch ? epoch->number : 0;
}

IrisImageDescriptionPtr IrisSurfaceEpochImageDescription(IrisSurfaceEpochPtr epoch) {
    return epoch && epoch->association ? epoch->association->description : NULL;
}

IrisPixelFormatPtr IrisSurfaceEpochPixelFormat(IrisSurfaceEpochPtr epoch) {
    return epoch && epoch->association ? epoch->association->format : NULL;
}

enum IrisAlphaMode IrisSurfaceEpochAlphaMode(IrisSurfaceEpochPtr epoch) {
    return epoch && epoch->association ? epoch->association->alpha_mode : IRIS_ALPHA_NONE;
}

bool IrisSurfaceCaptureDri2Buffer(DrawablePtr drawable, PixmapPtr pixmap,
                             IrisSurfacePtr *surface_out,
                             IrisSurfaceEpochPtr *epoch_out) {
    IrisSurfacePtr surface;
    IrisSurfaceEpochPtr epoch;

    if (!surface_out || !epoch_out) {
        return false;
    }

    *surface_out = NULL;
    *epoch_out = NULL;

    if (!drawable || !pixmap) {
        return false;
    }

    surface = IrisSurfaceForDrawable(drawable);
    if (!surface) {
        return true;
    }

    if (surface->revoked || surface->suspended || !surface->current_epoch) {
        return false;
    }

    epoch = surface->current_epoch;
    /*
     * The current synchronous DRI2 CopyArea fallback has a 32-bit GC
     * plane-mask limit. Do not bind a wider format until a format-aware
     * GLAMOR blit path replaces it.
     */
    if (pixmap->drawable.bitsPerPixel > 32 ||
        epoch->pixmap->drawable.bitsPerPixel > 32) {
        return false;
    }

    if (!IrisPixmapAssociate(pixmap, epoch->association->description,
                             epoch->association->format,
                             epoch->association->alpha_mode)) {
        return false;
    }

    *surface_out = IrisSurfaceRef(surface);
    *epoch_out = IrisSurfaceEpochRef(epoch);
    if (!*surface_out || !*epoch_out) {
        IrisSurfaceUnref(*surface_out);
        IrisSurfaceEpochUnref(*epoch_out);
        *surface_out = NULL;
        *epoch_out = NULL;
        return false;
    }

    return true;
}

void IrisWindowBackingChanged(WindowPtr window, PixmapPtr old_pixmap,
                         PixmapPtr new_pixmap) {
    IrisSurfacePtr surface = iris_surface_for_window(window);

    (void) old_pixmap;

    if (!surface || surface->revoked) {
        return;
    }

    if (!window->viewable || window->redirectDraw == RedirectDrawNone) {
        IrisSurfaceSuspend(surface);
        return;
    }

    iris_surface_rebind(surface, new_pixmap);
}

void IrisWindowGeometryChanged(WindowPtr window) {
    IrisSurfacePtr surface = iris_surface_for_window(window);
    PixmapPtr pixmap;

    if (!surface || surface->revoked) {
        return;
    }

    if (!window->viewable || window->redirectDraw == RedirectDrawNone) {
        IrisSurfaceSuspend(surface);
        return;
    }

    pixmap = window->drawable.pScreen->GetWindowPixmap(window);
    if (pixmap) {
        iris_surface_rebind(surface, pixmap);
    }
}

void IrisWindowUnrealizing(WindowPtr window) {
    IrisSurfacePtr surface = iris_surface_for_window(window);

    if (surface) {
        IrisSurfaceSuspend(surface);
    }
}

void IrisWindowRealized(WindowPtr window) {
    IrisWindowGeometryChanged(window);
}

void IrisWindowManualRedirectLost(WindowPtr window) {
    IrisSurfacePtr surface = iris_surface_for_window(window);

    if (surface) {
        IrisSurfaceUnsubscribe(surface);
    }
}

void IrisSurfaceSuspend(IrisSurfacePtr surface) {
    IrisSurfaceEpochPtr epoch;

    if (!surface || surface->revoked || surface->suspended) {
        return;
    }

    iris_surface_invalidate_dri2(surface->window);
    iris_surface_drop_generation(surface);
    epoch = surface->current_epoch;
    surface->current_epoch = NULL;
    if (epoch) {
        iris_storage_retire_epoch(epoch);
        IrisSurfaceEpochUnref(epoch);
    }

    surface->suspended = true;
}
