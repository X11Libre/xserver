/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 *
 * Test-only Xvfb extension exercising the real DIX/Composite/Damage/IRIS path.
 */

#include <dix-config.h>

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <X11/X.h>
#include <X11/Xproto.h>
#include <X11/extensions/composite.h>

#include "callback.h"
#include "dix/dix_priv.h"
#include "dix/window_priv.h"
#include "dix/pixmap_storage_priv.h"
#include "gc.h"
#include "gcstruct.h"
#include "include/resource.h"
#include "include/window.h"
#include "windowstr.h"
#include "pixmapstr.h"
#include "scrnintstr.h"
#include "os.h"
#include "os/Xtrans.h"
#include "Xext/composite/compositeext_intern.h"
#include "Xext/composite/compint.h"
#include "Xext/composite/compositeext_priv.h"
#include "Xext/present/present_priv.h"
#include "Xext/iris/iris_priv.h"
#ifdef XINERAMA
#include "Xext/panoramiX/panoramiXsrv.h"
#include "Xext/panoramiX/panoramiX_priv.h"
#endif

void IrisXvfbIntegrationExtensionInit(void);

#define TEST_BUFFER_MAGIC 0x49524953u

typedef struct {
    uint32_t magic;
    uint32_t width;
    uint32_t height;
} TestBufferRec;

static IrisFrameGenerationPtr test_generation;
static TestBufferRec *test_buffer;
static TestBufferRec *test_quarantined_buffer;
static TestBufferRec *test_committed_buffer;
static IrisWindowGeometryRec test_snapshot_geometry;
static uint64_t test_snapshot_revision;
static unsigned int test_snapshot_count;
static unsigned int test_destroy_calls;
static unsigned int test_quarantined_destroy_calls;
static unsigned int test_committed_destroy_calls;
static IrisSourceSnapshotPtr test_deferred_snapshot;
static bool test_defer_snapshot;
static bool test_reject_stale_snapshot;
static bool test_reject_current_snapshot;
static WindowPtr test_window;
static bool test_quiesce_saw_live_buffer;
static bool test_failed;
static ClientPtr test_client;
static bool test_skip_close_connection;
static bool test_writefd_inject_failure;
static bool test_writefd_accept_fds;
static unsigned int test_writefd_calls;
static int test_writefd_accepted_fds[4];
static int test_writefd_queued_fd = -1;
static int test_writefd_failed_fd = -1;

int __real_WriteFdToClient(ClientPtr client, int fd, Bool do_close);
int __wrap_WriteFdToClient(ClientPtr client, int fd, Bool do_close);

int __wrap_WriteFdToClient(ClientPtr client, int fd, Bool do_close)
{
    if (test_writefd_accept_fds) {
        unsigned int index = test_writefd_calls++;

        if (do_close != TRUE || index >= sizeof(test_writefd_accepted_fds) /
                                             sizeof(test_writefd_accepted_fds[0])) {
            errno = EINVAL;
            return -1;
        }
        test_writefd_accepted_fds[index] = fd;
        return 0;
    }
    if (!test_writefd_inject_failure) {
        return __real_WriteFdToClient(client, fd, do_close);
    }

    test_writefd_calls++;
    if (do_close != TRUE) {
        errno = EINVAL;
        return -1;
    }
    if (test_writefd_calls == 1) {
        test_writefd_queued_fd = fd;
        return 0;
    }

    test_writefd_failed_fd = fd;
    errno = EIO;
    dixMarkClientException(client);
    return -1;
}

void __real_CloseDownConnection(ClientPtr client);
void __wrap_CloseDownConnection(ClientPtr client);

void __wrap_CloseDownConnection(ClientPtr client)
{
    if (!test_skip_close_connection) {
        __real_CloseDownConnection(client);
    }
}

/** @brief Abort the integration test with a diagnostic. */
static void test_fail(const char *reason) _X_NORETURN;

static void test_fail(const char *reason)
{
    FatalError("IRIS Xvfb integration test: %s\n", reason);
}

#define TEST_CHECK(condition, reason) \
    do { \
        if (!(condition)) { \
            test_fail(reason); \
        } \
    } while (0)

/** @brief Match Xvfb's XRGB8888 root visual and backing storage. */
static bool test_pixel_format_matches(PixmapPtr pixmap, void *data)
{
    const IrisPackedPixelFormatRec *format = data;
    ScreenPtr screen;
    VisualPtr visual = NULL;
    int i;

    if (!pixmap || !format || pixmap->drawable.depth != 24 ||
        pixmap->drawable.bitsPerPixel != 32 ||
        format->bits_per_pixel != pixmap->drawable.bitsPerPixel) {
        return false;
    }

    screen = pixmap->drawable.pScreen;
    for (i = 0; screen && i < screen->numVisuals; i++) {
        if (screen->visuals[i].vid == screen->rootVisual) {
            visual = &screen->visuals[i];
            break;
        }
    }

    return visual && visual->class == TrueColor &&
        visual->redMask == 0x00ff0000UL &&
        visual->greenMask == 0x0000ff00UL &&
        visual->blueMask == 0x000000ffUL &&
        visual->offsetRed == 16 && format->red_offset == 16 &&
        format->red_width == 8 &&
        visual->offsetGreen == 8 && format->green_offset == 8 &&
        format->green_width == 8 &&
        visual->offsetBlue == 0 && format->blue_offset == 0 &&
        format->blue_width == 8 &&
        format->alpha_offset == 0 && format->alpha_width == 0;
}

/** @brief Drain callback for the synchronous fake test backend. */
static bool test_finish_queue(ScreenPtr screen)
{
    (void) screen;
    return true;
}

/** @brief Quiesce callback for the fake test backend. */
static bool test_quiesce(ScreenPtr screen)
{
    (void) screen;
    if (test_deferred_snapshot) {
        test_quiesce_saw_live_buffer = test_buffer &&
            test_buffer->magic == TEST_BUFFER_MAGIC;
        (void) IrisSourceSnapshotProducerComplete(test_deferred_snapshot,
                                                   false);
        IrisSourceSnapshotUnref(test_deferred_snapshot);
        test_deferred_snapshot = NULL;
    }
    return true;
}

/** @brief Complete a real source snapshot and publish a fake Generation. */
static bool test_process_snapshot(IrisSourceSnapshotPtr snapshot)
{
    IrisFrameGenerationPtr generation;
    IrisWindowGeometryRec geometry;
    TestBufferRec *buffer;
    uint64_t revision = IrisSourceSnapshotRevision(snapshot);

    if (test_defer_snapshot) {
        test_deferred_snapshot = snapshot;
        return true;
    }

    if (test_reject_current_snapshot) {
        test_reject_current_snapshot = false;
        return false;
    }

    if (test_reject_stale_snapshot) {
        test_reject_stale_snapshot = false;
        test_window->drawable.x++;
        IrisWindowGeometryChanged(test_window);
        return false;
    }

    IrisSourceSnapshotWindowGeometry(snapshot, &geometry);
    buffer = calloc(1, sizeof(*buffer));
    if (!buffer) {
        test_failed = true;
        if (!IrisSourceSnapshotProducerComplete(snapshot, false)) {
            IrisSourceSnapshotAbort(snapshot);
        }
        IrisSourceSnapshotUnref(snapshot);
        return true;
    }

    buffer->magic = TEST_BUFFER_MAGIC;
    buffer->width = geometry.width;
    buffer->height = geometry.height;
    if (!IrisSourceSnapshotProducerComplete(snapshot, true)) {
        free(buffer);
        IrisSourceSnapshotAbort(snapshot);
        test_failed = true;
        IrisSourceSnapshotUnref(snapshot);
        return true;
    }

    generation = IrisSourceSnapshotPublish(snapshot, buffer, free);
    if (!generation) {
        free(buffer);
        IrisSourceSnapshotAbort(snapshot);
        test_failed = true;
        IrisSourceSnapshotUnref(snapshot);
        return true;
    }
    IrisFrameGenerationUnref(test_generation);
    test_generation = generation;
    test_buffer = buffer;
    test_snapshot_revision = revision;
    test_snapshot_geometry = geometry;
    test_snapshot_count++;
    IrisSourceSnapshotUnref(snapshot);
    return true;
}

/** @brief Export fake descriptors through the production lease path. */
static bool test_export_buffer(ScreenPtr screen, void *data,
                               IrisBufferExportRec *export)
{
    TestBufferRec *buffer = data;

    (void) screen;
    if (!buffer || buffer != test_buffer ||
        buffer->magic != TEST_BUFFER_MAGIC || !export) {
        return false;
    }

    export->object_fds[0] = open("/dev/null", O_RDONLY);
    if (export->object_fds[0] < 0) {
        return false;
    }
    export->producer_fence_fd = open("/dev/null", O_RDONLY);
    if (export->producer_fence_fd < 0) {
        close(export->object_fds[0]);
        export->object_fds[0] = -1;
        return false;
    }

    export->width = buffer->width;
    export->height = buffer->height;
    export->fourcc = 0x34325258u;
    export->modifier = 0;
    export->plane_count = 1;
    export->object_count = 1;
    export->strides[0] = buffer->width * 4;
    export->offsets[0] = 0;
    export->object_index[0] = 0;
    return true;
}

/** @brief Close a release-fence descriptor returned by the test consumer. */
static bool test_queue_release_fence(ScreenPtr screen, int fd)
{
    (void) screen;
    return fd >= 0 && close(fd) == 0;
}

/** @brief Destroy committed leases; fail twice before retrying quarantine. */
static bool test_destroy_buffer(ScreenPtr screen, void *data)
{
    TestBufferRec *buffer = data;

    (void) screen;
    if (!buffer || buffer->magic != TEST_BUFFER_MAGIC) {
        return false;
    }

    test_destroy_calls++;
    if (buffer == test_committed_buffer) {
        test_committed_destroy_calls++;
        buffer->magic = 0;
        free(buffer);
        test_committed_buffer = NULL;
        return true;
    }
    if (buffer != test_quarantined_buffer) {
        return false;
    }

    test_quarantined_destroy_calls++;
    if (test_quarantined_destroy_calls < 3) {
        return false;
    }

    buffer->magic = 0;
    free(buffer);
    test_quarantined_buffer = NULL;
    return true;
}

/** @brief Draw through a real GC operation on the redirected Window. */
static void test_draw(WindowPtr window, ScreenPtr screen)
{
    ChangeGCVal values[3];
    GCPtr gc;
    xRectangle rect = {
        .x = 1,
        .y = 1,
        .width = 32,
        .height = 32,
    };

    gc = GetScratchGC(window->drawable.depth, screen);
    TEST_CHECK(gc != NULL, "GetScratchGC failed");

    values[0].val = GXcopy;
    values[1].val = 0xff;
    values[2].val = FillSolid;
    TEST_CHECK(ChangeGC(test_client, gc, GCFunction | GCForeground | GCFillStyle,
                        values) == Success, "ChangeGC failed");

    ValidateGC((DrawablePtr) window, gc);
    TEST_CHECK(gc->ops && gc->ops->PolyFillRect,
               "validated GC has no PolyFillRect operation");
    gc->ops->PolyFillRect((DrawablePtr) window, gc, 1, &rect);
    FreeScratchGC(gc);
    ProcessWorkQueue();
}

/*
 * Simulate the PixmapStorage part of a DRI2 front/back backing exchange.
 * The Surface must remain attached to the Window's actual backing Pixmap.
 */
static void test_backing_exchange(WindowPtr window, ScreenPtr screen,
                                  IrisSurfacePtr surface, PixmapPtr backing)
{
    PixmapPtr back;
    IrisSurfacePtr captured_surface = NULL;
    IrisSurfaceEpochPtr captured_epoch = NULL;

    back = screen->CreatePixmap(screen, backing->drawable.width,
                               backing->drawable.height,
                               backing->drawable.depth, 0);
    TEST_CHECK(back != NULL, "backing-exchange test Pixmap creation failed");
    TEST_CHECK(IrisSurfaceCaptureDri2Buffer((DrawablePtr) window, back,
                                            &captured_surface,
                                            &captured_epoch),
               "backing-exchange test Surface capture failed");
    TEST_CHECK(captured_surface == surface && captured_epoch != NULL,
               "backing-exchange test captured the wrong Surface");
    IrisSurfaceEpochUnref(captured_epoch);
    IrisSurfaceUnref(captured_surface);

    TEST_CHECK(IrisPixmapBackingWillExchange(backing),
               "front backing refused a safe exchange");
    TEST_CHECK(IrisPixmapBackingWillExchange(back),
               "back backing refused a safe exchange");
    PixmapStorageExchange(backing, back);
    IrisPixmapBackingsExchanged(backing, back);

    captured_surface = NULL;
    captured_epoch = NULL;
    TEST_CHECK(IrisSurfaceCaptureDri2Buffer((DrawablePtr) window, backing,
                                            &captured_surface,
                                            &captured_epoch),
               "post-exchange Surface capture failed");
    TEST_CHECK(captured_surface == surface && captured_epoch != NULL &&
               IrisSurfaceEpochIsCurrent(captured_surface, captured_epoch),
               "Surface epoch no longer matches the Window backing after exchange");
    IrisSurfaceEpochUnref(captured_epoch);
    IrisSurfaceUnref(captured_surface);
    dixDestroyPixmap(back, 0);
}

/*
 * Exchange two independently active Window backings. Both Surface epochs
 * must be rebound to their own logical Window after the physical storage swap.
 */
static void test_two_active_backing_exchange(ScreenPtr screen,
                                             IrisContextPtr context,
                                             ClientPtr owner,
                                             IrisImageDescriptionPtr description,
                                             IrisPixelFormatPtr format,
                                             WindowPtr first_window,
                                             PixmapPtr first_backing,
                                             IrisSurfacePtr first_surface)
{
    XID second_window_id = FakeClientID(owner->index);
    int error = Success;
    WindowPtr second_window;
    PixmapPtr second_backing;
    IrisSurfacePtr second_surface;
    IrisSurfacePtr captured_surface = NULL;
    IrisSurfaceEpochPtr captured_epoch = NULL;
    uint64_t first_epoch_number;
    uint64_t second_epoch_number;

    second_window = dixCreateWindow(second_window_id, screen->root,
                                    180, 30, 128, 64, 0, InputOutput, 0,
                                    NULL, screen->root->drawable.depth, owner,
                                    CopyFromParent, &error);
    TEST_CHECK(second_window && error == Success,
               "second backing-exchange Window creation failed");
    TEST_CHECK(AddResource(second_window_id, X11_RESTYPE_WINDOW, second_window),
               "second backing-exchange Window resource registration failed");
    TEST_CHECK(MapWindow(second_window, owner) == Success &&
               second_window->viewable,
               "second backing-exchange Window mapping failed");
    TEST_CHECK(CompositeWindowManualRedirectOwner(owner, second_window),
               "root redirect did not establish second Window ownership");

    second_backing = screen->GetWindowPixmap(second_window);
    TEST_CHECK(second_backing &&
               second_backing != first_backing &&
               second_backing->drawable.width == second_window->drawable.width &&
               second_backing->drawable.height == second_window->drawable.height,
               "second Composite backing Pixmap is invalid");

    second_surface = IrisSurfaceSubscribe(context, owner, second_window,
                                          description, format, IRIS_ALPHA_NONE);
    TEST_CHECK(second_surface != NULL &&
               IrisSurfaceForDrawable((DrawablePtr) second_window) ==
                   second_surface,
               "second active IRIS Surface subscription failed");

    TEST_CHECK(IrisSurfaceCaptureDri2Buffer((DrawablePtr) first_window,
                                            first_backing, &captured_surface,
                                            &captured_epoch) &&
               captured_surface == first_surface && captured_epoch != NULL &&
               IrisSurfaceEpochIsCurrent(captured_surface, captured_epoch),
               "first Surface was not current before paired exchange");
    first_epoch_number = IrisSurfaceEpochNumber(captured_epoch);
    IrisSurfaceEpochUnref(captured_epoch);
    IrisSurfaceUnref(captured_surface);

    captured_surface = NULL;
    captured_epoch = NULL;
    TEST_CHECK(IrisSurfaceCaptureDri2Buffer((DrawablePtr) second_window,
                                            second_backing, &captured_surface,
                                            &captured_epoch) &&
               captured_surface == second_surface && captured_epoch != NULL &&
               IrisSurfaceEpochIsCurrent(captured_surface, captured_epoch),
               "second Surface was not current before paired exchange");
    second_epoch_number = IrisSurfaceEpochNumber(captured_epoch);
    IrisSurfaceEpochUnref(captured_epoch);
    IrisSurfaceUnref(captured_surface);

    TEST_CHECK(IrisPixmapBackingWillExchange(first_backing) &&
               IrisPixmapBackingWillExchange(second_backing),
               "two active Surface backings refused a safe exchange");
    PixmapStorageExchange(first_backing, second_backing);
    IrisPixmapBackingsExchanged(first_backing, second_backing);

    /*
     * The paired callback must leave each Surface attached to its own
     * Window's logical Pixmap, despite the physical storage swap.
     */
    TEST_CHECK(screen->GetWindowPixmap(first_window) == first_backing &&
               screen->GetWindowPixmap(second_window) == second_backing,
               "paired exchange changed a Window's logical backing pointer");

    captured_surface = NULL;
    captured_epoch = NULL;
    TEST_CHECK(IrisSurfaceCaptureDri2Buffer((DrawablePtr) first_window,
                                            first_backing, &captured_surface,
                                            &captured_epoch) &&
               captured_surface == first_surface && captured_epoch != NULL &&
               IrisSurfaceEpochIsCurrent(captured_surface, captured_epoch) &&
               IrisSurfaceEpochNumber(captured_epoch) > first_epoch_number,
               "first active Surface was misbound by paired exchange");
    IrisSurfaceEpochUnref(captured_epoch);
    IrisSurfaceUnref(captured_surface);

    captured_surface = NULL;
    captured_epoch = NULL;
    TEST_CHECK(IrisSurfaceCaptureDri2Buffer((DrawablePtr) second_window,
                                            second_backing, &captured_surface,
                                            &captured_epoch) &&
               captured_surface == second_surface && captured_epoch != NULL &&
               IrisSurfaceEpochIsCurrent(captured_surface, captured_epoch) &&
               IrisSurfaceEpochNumber(captured_epoch) > second_epoch_number,
               "second active Surface was misbound by paired exchange");
    IrisSurfaceEpochUnref(captured_epoch);
    IrisSurfaceUnref(captured_surface);

    IrisSurfaceUnsubscribe(second_surface);
}

/** @brief Exercise the complete DIX/Composite/Damage/IRIS lifecycle. */
/*
 * Exercise the Present tree-pixmap replacement path and verify that the
 * IRIS epoch follows the Window backing in both directions.
 */
static void test_present_backing_change(WindowPtr window, ScreenPtr screen,
                                        IrisSurfacePtr surface,
                                        PixmapPtr backing)
{
    PixmapPtr replacement;
    IrisSurfacePtr captured_surface = NULL;
    IrisSurfaceEpochPtr captured_epoch = NULL;

    replacement = screen->CreatePixmap(screen, backing->drawable.width,
                                       backing->drawable.height,
                                       backing->drawable.depth, 0);
    TEST_CHECK(replacement != NULL,
               "Present backing-change test Pixmap creation failed");

    present_set_tree_pixmap(window, backing, replacement);
    TEST_CHECK(screen->GetWindowPixmap(window) == replacement,
               "Present did not install the replacement Window backing");
    TEST_CHECK(IrisSurfaceCaptureDri2Buffer((DrawablePtr) window, replacement,
                                            &captured_surface,
                                            &captured_epoch),
               "Present replacement Surface capture failed");
    TEST_CHECK(captured_surface == surface && captured_epoch != NULL &&
               IrisSurfaceEpochIsCurrent(captured_surface, captured_epoch),
               "IRIS epoch did not follow the Present replacement backing");
    IrisSurfaceEpochUnref(captured_epoch);
    IrisSurfaceUnref(captured_surface);

    present_set_tree_pixmap(window, replacement, backing);
    TEST_CHECK(screen->GetWindowPixmap(window) == backing,
               "Present did not restore the original Window backing");
    captured_surface = NULL;
    captured_epoch = NULL;
    TEST_CHECK(IrisSurfaceCaptureDri2Buffer((DrawablePtr) window, backing,
                                            &captured_surface,
                                            &captured_epoch),
               "Present restored-backing Surface capture failed");
    TEST_CHECK(captured_surface == surface && captured_epoch != NULL &&
               IrisSurfaceEpochIsCurrent(captured_surface, captured_epoch),
               "IRIS epoch did not follow the restored Window backing");
    IrisSurfaceEpochUnref(captured_epoch);
    IrisSurfaceUnref(captured_surface);
    dixDestroyPixmap(replacement, 0);
}

static void test_run(ScreenPtr screen) _X_NORETURN;

static void test_run(ScreenPtr screen)
{
    IrisSurfacePtr invalid_surface = NULL;
    IrisSurfaceEpochPtr invalid_epoch = NULL;

    TEST_CHECK(!IrisSurfaceCaptureDri2Buffer(NULL, NULL, NULL, &invalid_epoch),
               "Surface capture accepted a NULL Surface output");
    TEST_CHECK(!IrisSurfaceCaptureDri2Buffer(NULL, NULL, &invalid_surface, NULL),
               "Surface capture accepted a NULL epoch output");
    TEST_CHECK(screen && screen->root, "PostInitInput supplied no root");
    TEST_CHECK(IrisScreenRegisterQueueDrain(screen, test_finish_queue),
               "queue-drain backend registration failed");
    TEST_CHECK(IrisScreenRegisterSnapshotProcessor(screen, test_process_snapshot,
                                                   test_quiesce),
               "snapshot processor registration failed");
    TEST_CHECK(IrisScreenRegisterBufferHandoff(screen, test_export_buffer,
                                               test_queue_release_fence,
                                               test_destroy_buffer),
               "buffer handoff registration failed");
    TEST_CHECK(IrisScreenSetSurfaceCapabilities(screen,
                                                IRIS_SURFACE_CAP_REQUIRED),
               "full test backend capability registration failed");
    test_client = dixAllocateObjectWithPrivates(ClientRec, PRIVATE_CLIENT);
    TEST_CHECK(test_client != NULL, "test Client allocation failed");
    InitClient(test_client, 1, NULL);
    TEST_CHECK(InitClientResources(test_client),
               "test Client resource initialization failed");
    test_client->closeDownMode = RetainPermanent;
    clients[1] = test_client;
    currentMaxClients = 2;

#ifdef XINERAMA
    if (PanoramiXIsEnabled()) {
        XID context_id = FakeClientID(test_client->index);

        XINERAMA_FOR_EACH_SCREEN_FORWARD({
            TEST_CHECK(compRedirectSubwindows(test_client, walkScreen->root,
                                              CompositeRedirectManual) == Success,
                       "manual root redirection failed on a physical PanoramiX screen");
        });
        TEST_CHECK(CompositeRootSubwindowsManualRedirectOwner(test_client, screen),
                   "PanoramiX root ownership aggregation failed");
        TEST_CHECK(IrisContextCreate(test_client, context_id, screen) == NULL,
                   "IRIS Context was admitted without an all-screen Surface model");
        TEST_CHECK(IrisContextLookup(test_client, context_id) == NULL,
                   "rejected PanoramiX Context left a resource behind");
        XINERAMA_FOR_EACH_SCREEN_FORWARD({
            TEST_CHECK(compUnredirectSubwindows(test_client, walkScreen->root,
                                                CompositeRedirectManual) == Success,
                       "manual root unredirect failed on a physical PanoramiX screen");
        });
        CloseDownClient(test_client);
        exit(0);
    }
#endif

    XID context_id = FakeClientID(test_client->index);
    TEST_CHECK(IrisContextCreate(test_client, context_id, screen) == NULL,
               "IRIS Context was created without root Composite ownership");
    TEST_CHECK(compRedirectSubwindows(test_client, screen->root,
                                      CompositeRedirectAutomatic) == Success,
               "automatic root subwindow Composite redirection failed");
    TEST_CHECK(!CompositeRootSubwindowsManualRedirectOwner(test_client, screen),
               "automatic root redirection was accepted as manual ownership");
    TEST_CHECK(IrisContextCreate(test_client, context_id, screen) == NULL,
               "IRIS Context was created with only automatic root redirection");
    TEST_CHECK(compUnredirectSubwindows(test_client, screen->root,
                                        CompositeRedirectAutomatic) == Success,
               "automatic root subwindow Composite unredirect failed");
    TEST_CHECK(compRedirectSubwindows(test_client, screen->root,
                                      CompositeRedirectManual) == Success,
               "manual root subwindow Composite redirection failed");
    TEST_CHECK(CompositeRootSubwindowsManualRedirectOwner(test_client, screen),
               "server did not record manual root subwindow ownership");

    XID window_id = FakeClientID(test_client->index);
    int error = Success;
    WindowPtr window = dixCreateWindow(window_id, screen->root, 20, 30, 128, 64, 0,
                                       InputOutput, 0, NULL,
                                       screen->root->drawable.depth, test_client,
                                       CopyFromParent, &error);
    TEST_CHECK(window && error == Success, "dixCreateWindow failed");
    test_window = window;
    TEST_CHECK(AddResource(window_id, X11_RESTYPE_WINDOW, window),
               "window resource registration failed");
    TEST_CHECK(MapWindow(window, test_client) == Success && window->viewable,
               "MapWindow failed");
    TEST_CHECK(CompositeWindowManualRedirectOwner(test_client, window),
               "root redirect did not establish manual child redirection");
    PixmapPtr backing = screen->GetWindowPixmap(window);
    TEST_CHECK(backing &&
               backing->drawable.width == window->drawable.width &&
               backing->drawable.height == window->drawable.height &&
               backing->drawable.depth == window->drawable.depth &&
               backing->drawable.bitsPerPixel == 32,
               "Composite backing Pixmap geometry or layout is incorrect");

    IrisImageDescriptionPtr description = IrisImageDescriptionCreate(NULL, NULL);
    TEST_CHECK(description != NULL, "ImageDescription creation failed");
    IrisPackedPixelFormatRec packed = {
        .bits_per_pixel = 32,
        .red_offset = 16,
        .red_width = 8,
        .green_offset = 8,
        .green_width = 8,
        .blue_offset = 0,
        .blue_width = 8,
        .alpha_offset = 0,
        .alpha_width = 0,
    };
    IrisPixelFormatPtr format = IrisPixelFormatCreatePacked(
        test_pixel_format_matches, &packed);
    TEST_CHECK(format != NULL, "PixelFormat creation failed");
    IrisContextPtr context = IrisContextCreate(test_client, context_id, screen);
    TEST_CHECK(context != NULL, "IRIS Context creation failed");
    IrisSurfacePtr surface = IrisSurfaceSubscribe(context, test_client, window,
                                                  description, format,
                                                  IRIS_ALPHA_NONE);
    TEST_CHECK(surface != NULL, "IRIS Surface subscription failed");
    TEST_CHECK(IrisSurfaceForDrawable((DrawablePtr) window) == surface,
               "Surface is not attached to the real DIX Window");
    ProcessWorkQueue();
    TEST_CHECK(!test_failed, "initial Damage/work-queue snapshot failed");
    IrisFrameGenerationPtr baseline = IrisSurfaceCurrentGeneration(surface);
    TEST_CHECK(baseline != NULL, "initial Surface generation was not published");
    uint64_t baseline_revision = IrisFrameGenerationRevision(baseline);
    IrisFrameGenerationUnref(baseline);
    test_backing_exchange(window, screen, surface, backing);
    test_two_active_backing_exchange(screen, context, test_client,
                                      description, format, window, backing,
                                      surface);
    test_present_backing_change(window, screen, surface, backing);
    test_draw(window, screen);
    TEST_CHECK(!test_failed, "drawing-triggered Damage/work-queue snapshot failed");
    TEST_CHECK(test_snapshot_count >= 2,
               "initial and drawing-triggered snapshots were not both processed");
    TEST_CHECK(test_generation != NULL,
               "drawing did not publish an IRIS Generation");
    TEST_CHECK(test_snapshot_revision > baseline_revision &&
               test_snapshot_revision >= 2,
               "drawing did not advance the source revision");
    TEST_CHECK(IrisFrameGenerationRevision(test_generation) ==
               test_snapshot_revision,
               "Generation source revision differs from its snapshot");

    IrisWindowGeometryRec generation_geometry;
    IrisFrameGenerationWindowGeometry(test_generation, &generation_geometry);
    TEST_CHECK(generation_geometry.width == window->drawable.width &&
               generation_geometry.height == window->drawable.height &&
               generation_geometry.x == window->drawable.x &&
               generation_geometry.y == window->drawable.y &&
               generation_geometry.border_width == window->borderWidth,
               "Generation geometry differs from the real DIX Window");
    TEST_CHECK(generation_geometry.width == test_snapshot_geometry.width &&
               generation_geometry.height == test_snapshot_geometry.height &&
               generation_geometry.x == test_snapshot_geometry.x &&
               generation_geometry.y == test_snapshot_geometry.y &&
               generation_geometry.border_width ==
                   test_snapshot_geometry.border_width,
               "published Generation geometry differs from its source snapshot");
    TEST_CHECK(IrisFrameGenerationBuffer(test_generation) == test_buffer &&
               test_buffer && test_buffer->magic == TEST_BUFFER_MAGIC,
               "published Generation does not retain the fake producer buffer");
    TEST_CHECK(screen->GetWindowPixmap(window) == backing &&
               test_buffer->width == backing->drawable.width &&
               test_buffer->height == backing->drawable.height,
               "snapshot Generation geometry differs from the Composite backing Pixmap");
    IrisBufferExportRec export;
    uint64_t token = 0;
    TEST_CHECK(IrisFrameGenerationPrepareAcquire(test_client, context,
                                                  test_generation, &token,
                                                  &export),
               "production-path Generation lease preparation failed");
#if XTRANS_SEND_FDS
    test_writefd_calls = 0;
    for (unsigned int i = 0; i < sizeof(test_writefd_accepted_fds) /
                                      sizeof(test_writefd_accepted_fds[0]); i++) {
        test_writefd_accepted_fds[i] = -1;
    }
    test_writefd_accept_fds = true;
    TEST_CHECK(IrisFrameGenerationSendAcquireFDs(test_client, token),
               "complete acquire FD publication failed");
    test_writefd_accept_fds = false;
    TEST_CHECK(test_writefd_calls == 2 &&
               test_writefd_accepted_fds[0] >= 0 &&
               test_writefd_accepted_fds[1] >= 0,
               "acquire publication did not queue both object and fence FDs");
    for (unsigned int i = 0; i < test_writefd_calls; i++) {
        int flags = fcntl(test_writefd_accepted_fds[i], F_GETFD);
        TEST_CHECK(flags >= 0 && (flags & FD_CLOEXEC) != 0,
                   "successfully queued FD duplicate is not close-on-exec");
    }
    TEST_CHECK(IrisFrameGenerationCommitAcquire(test_client, token),
               "complete acquire publication did not commit");
    errno = 0;
    TEST_CHECK(fcntl(export.object_fds[0], F_GETFD) < 0 && errno == EBADF,
               "committed acquire retained the exported object FD");
    errno = 0;
    TEST_CHECK(fcntl(export.producer_fence_fd, F_GETFD) < 0 && errno == EBADF,
               "committed acquire retained the producer fence FD");
    for (unsigned int i = 0; i < test_writefd_calls; i++) {
        close(test_writefd_accepted_fds[i]);
        test_writefd_accepted_fds[i] = -1;
    }
    int release_fence_fd = open("/dev/null", O_RDONLY);
    TEST_CHECK(release_fence_fd >= 0, "release-fence FD creation failed");
    TEST_CHECK(IrisFrameGenerationRelease(test_client, token, false,
                                          release_fence_fd),
               "committed Generation release with consumer fence failed");
    errno = 0;
    TEST_CHECK(fcntl(release_fence_fd, F_GETFD) < 0 && errno == EBADF,
               "release-fence callback did not consume its FD");

    test_draw(window, screen);
    TEST_CHECK(!test_failed && test_snapshot_count >= 3 &&
               test_generation != NULL,
               "post-release Damage did not publish a replacement Generation");
    TEST_CHECK(IrisFrameGenerationPrepareAcquire(test_client, context,
                                                  test_generation, &token,
                                                  &export),
               "replacement Generation lease preparation failed");

    test_writefd_calls = 0;
    for (unsigned int i = 0; i < sizeof(test_writefd_accepted_fds) /
                                      sizeof(test_writefd_accepted_fds[0]); i++) {
        test_writefd_accepted_fds[i] = -1;
    }
    test_writefd_accept_fds = true;
    TEST_CHECK(IrisFrameGenerationSendAcquireFDs(test_client, token),
               "NO_USE acquire FD publication failed");
    test_writefd_accept_fds = false;
    TEST_CHECK(test_writefd_calls == 2,
               "NO_USE acquire did not queue both descriptors");
    for (unsigned int i = 0; i < test_writefd_calls; i++) {
        close(test_writefd_accepted_fds[i]);
        test_writefd_accepted_fds[i] = -1;
    }
    TEST_CHECK(IrisFrameGenerationCommitAcquire(test_client, token),
               "NO_USE acquire did not commit");
    TEST_CHECK(IrisFrameGenerationRelease(test_client, token, true, -1),
               "committed Generation NO_USE release failed");

    test_draw(window, screen);
    TEST_CHECK(!test_failed && test_snapshot_count >= 4 &&
               test_generation != NULL,
               "post-NO_USE Damage did not publish a replacement Generation");
    test_quarantined_buffer = test_buffer;
    TEST_CHECK(IrisFrameGenerationPrepareAcquire(test_client, context,
                                                  test_generation, &token,
                                                  &export),
               "post-NO_USE Generation lease preparation failed");

    test_writefd_calls = 0;
    test_writefd_queued_fd = -1;
    test_writefd_failed_fd = -1;
    test_writefd_inject_failure = true;
    TEST_CHECK(!IrisFrameGenerationSendAcquireFDs(test_client, token),
               "partial FD publication unexpectedly succeeded");
    test_writefd_inject_failure = false;
    TEST_CHECK(test_writefd_calls == 2 && test_writefd_queued_fd >= 0 &&
               test_writefd_failed_fd >= 0,
               "FD publication did not fail after queuing its first descriptor");
    int queued_flags = fcntl(test_writefd_queued_fd, F_GETFD);
    TEST_CHECK(queued_flags >= 0 && (queued_flags & FD_CLOEXEC) != 0,
               "queued FD duplicate is not close-on-exec");
    errno = 0;
    TEST_CHECK(fcntl(test_writefd_failed_fd, F_GETFD) < 0 && errno == EBADF,
               "failed FD append did not close its unqueued duplicate");
    errno = 0;
    TEST_CHECK(fcntl(export.object_fds[0], F_GETFD) < 0 && errno == EBADF,
               "publication failure retained the exported object FD");
    errno = 0;
    TEST_CHECK(fcntl(export.producer_fence_fd, F_GETFD) < 0 && errno == EBADF,
               "publication failure retained the producer fence FD");
    close(test_writefd_queued_fd);
    test_writefd_queued_fd = -1;
#else
    TEST_CHECK(IrisFrameGenerationAbortAcquire(test_client, token, true),
               "production-path partial-publication quarantine failed");
#endif

    test_defer_snapshot = true;
    test_draw(window, screen);
    test_defer_snapshot = false;
    TEST_CHECK(test_deferred_snapshot != NULL,
               "asynchronous snapshot was not retained");
    uint64_t deferred_revision =
        IrisSourceSnapshotRevision(test_deferred_snapshot);
    unsigned int completed_snapshots = test_snapshot_count;
    test_draw(window, screen);
    TEST_CHECK(test_snapshot_count == completed_snapshots,
               "new Damage bypassed an in-flight snapshot");
    (void) IrisSourceSnapshotProducerComplete(test_deferred_snapshot, false);
    IrisSourceSnapshotUnref(test_deferred_snapshot);
    test_deferred_snapshot = NULL;
    ProcessWorkQueue();
    TEST_CHECK(test_snapshot_count == completed_snapshots + 1 &&
               test_snapshot_revision > deferred_revision,
               "stale snapshot completion did not schedule the newer revision");

    test_reject_stale_snapshot = true;
    completed_snapshots = test_snapshot_count;
    test_draw(window, screen);
    ProcessWorkQueue();
    TEST_CHECK(test_snapshot_count == completed_snapshots + 1 &&
               test_snapshot_geometry.x == window->drawable.x,
               "rejected stale snapshot did not schedule the current revision");

    test_reject_current_snapshot = true;
    completed_snapshots = test_snapshot_count;
    test_draw(window, screen);
    TEST_CHECK(test_snapshot_count == completed_snapshots,
               "current rejected snapshot was unexpectedly published");
    ProcessWorkQueue();
    TEST_CHECK(test_snapshot_count == completed_snapshots,
               "current rejected snapshot was retried without new Damage");
    test_draw(window, screen);
    TEST_CHECK(test_snapshot_count == completed_snapshots + 1,
               "new Damage did not retry the rejected current snapshot");

    test_defer_snapshot = true;
    test_draw(window, screen);
    test_defer_snapshot = false;
    TEST_CHECK(test_deferred_snapshot != NULL,
               "asynchronous snapshot was not retained for geometry change");
    uint64_t deferred_epoch = IrisSourceSnapshotEpoch(test_deferred_snapshot);
    completed_snapshots = test_snapshot_count;
    window->drawable.x += 8;
    window->drawable.y += 6;
    IrisWindowGeometryChanged(window);
    TEST_CHECK(!IrisSourceSnapshotIsCurrent(test_deferred_snapshot),
               "window geometry change left the old snapshot current");
    (void) IrisSourceSnapshotProducerComplete(test_deferred_snapshot, false);
    IrisSourceSnapshotUnref(test_deferred_snapshot);
    test_deferred_snapshot = NULL;
    ProcessWorkQueue();
    TEST_CHECK(test_snapshot_count == completed_snapshots + 1 &&
               IrisFrameGenerationEpoch(test_generation) > deferred_epoch &&
               test_snapshot_geometry.x == window->drawable.x &&
               test_snapshot_geometry.y == window->drawable.y,
               "geometry change did not publish a new-epoch snapshot");

    /*
     * Keep a successfully committed lease outstanding across real DIX
     * ClientStateRetained/Gone processing. The next Damage snapshot gives
     * the test its own independent Generation reference.
     */
    test_committed_buffer = test_buffer;
    TEST_CHECK(test_committed_buffer &&
               test_committed_buffer != test_quarantined_buffer,
               "committed lease does not have an independent producer buffer");
    TEST_CHECK(IrisFrameGenerationPrepareAcquire(test_client, context,
                                                  test_generation, &token,
                                                  &export),
               "outstanding lease preparation failed");
    test_writefd_calls = 0;
    for (unsigned int i = 0; i < sizeof(test_writefd_accepted_fds) /
                                      sizeof(test_writefd_accepted_fds[0]); i++) {
        test_writefd_accepted_fds[i] = -1;
    }
    test_writefd_accept_fds = true;
    TEST_CHECK(IrisFrameGenerationSendAcquireFDs(test_client, token),
               "outstanding lease FD publication failed");
    test_writefd_accept_fds = false;
    TEST_CHECK(test_writefd_calls == 2,
               "outstanding lease did not publish both descriptors");
    for (unsigned int i = 0; i < test_writefd_calls; i++) {
        close(test_writefd_accepted_fds[i]);
        test_writefd_accepted_fds[i] = -1;
    }
    TEST_CHECK(IrisFrameGenerationCommitAcquire(test_client, token),
               "outstanding lease commit failed");

    test_draw(window, screen);
    TEST_CHECK(!test_failed && test_generation &&
               test_buffer != test_committed_buffer,
               "post-commit Damage did not publish an independent Generation");

    test_defer_snapshot = true;
    test_draw(window, screen);
    test_defer_snapshot = false;
    TEST_CHECK(test_deferred_snapshot != NULL,
               "asynchronous snapshot was not retained for quiesce");

    TEST_CHECK(compUnredirectWindow(test_client, window,
                                    CompositeRedirectManual) == Success,
               "voluntary Window unredirect failed");
    TEST_CHECK(!CompositeWindowManualRedirectOwner(test_client, window),
               "Window manual redirect ownership survived unredirect");
    TEST_CHECK(IrisContextLookup(test_client, context_id) != NULL,
               "Window unredirect incorrectly released the root Context claim");
    TEST_CHECK(IrisSurfaceForDrawable((DrawablePtr) window) == NULL,
               "Window unredirect did not revoke its IRIS Surface");
    TEST_CHECK(!IrisFrameGenerationPrepareAcquire(test_client, context,
                                                   test_generation, &token,
                                                   &export),
               "Generation acquisition succeeded after Window unredirect");

    TEST_CHECK(compUnredirectSubwindows(test_client, screen->root,
                                        CompositeRedirectManual) == Success,
               "voluntary root unredirect failed");
    TEST_CHECK(!CompositeRootSubwindowsManualRedirectOwner(test_client, screen),
               "root ownership survived voluntary unredirect");
    TEST_CHECK(IrisContextLookup(test_client, context_id) == NULL,
               "root unredirect did not immediately release the IRIS Context");

    TEST_CHECK(compRedirectSubwindows(test_client, screen->root,
                                      CompositeRedirectManual) == Success,
               "replacement compositor root redirect failed");
    TEST_CHECK(CompositeRootSubwindowsManualRedirectOwner(test_client, screen),
               "replacement root redirect ownership was not recorded");
    XID replacement_context_id = FakeClientID(test_client->index);
    IrisContextPtr replacement_context = IrisContextCreate(
        test_client, replacement_context_id, screen);
    TEST_CHECK(replacement_context != NULL,
               "replacement Context could not claim the released logical screen");
    IrisContextDestroy(replacement_context);

    TestBufferRec *saved_buffer = test_buffer;
    test_skip_close_connection = true;
    CloseDownClient(test_client);
    TEST_CHECK(test_client->clientGone &&
               test_client->clientState == ClientStateRetained,
               "CloseDownClient did not retain the test Client");
    TEST_CHECK(IrisContextLookup(test_client, context_id) == NULL,
               "ClientStateRetained did not destroy the IRIS Context");
    TEST_CHECK(test_destroy_calls == 2 &&
               test_committed_destroy_calls == 1 &&
               test_committed_buffer == NULL &&
               test_quarantined_destroy_calls == 1 &&
               test_buffer == saved_buffer &&
               saved_buffer->magic == TEST_BUFFER_MAGIC &&
               test_quarantined_buffer && test_quarantined_buffer != saved_buffer &&
               test_quarantined_buffer->magic == TEST_BUFFER_MAGIC,
               "ClientStateRetained did not destroy the committed lease and retain the failed lease");

    CloseDownClient(test_client);
    test_skip_close_connection = false;
    TEST_CHECK(test_destroy_calls == 2,
               "ClientStateGone retried a lease with a recycled ClientPtr");

    TEST_CHECK(!IrisScreenUnregisterQueueDrain(screen),
               "unregister accepted a failed producer-buffer destroy");
    TEST_CHECK(test_quiesce_saw_live_buffer && test_deferred_snapshot == NULL,
               "screen unregister destroyed a lease before quiescing snapshot jobs");
    TEST_CHECK(test_destroy_calls == 3 &&
               test_quarantined_destroy_calls == 2 &&
               test_committed_destroy_calls == 1 &&
               test_buffer == saved_buffer &&
               saved_buffer->magic == TEST_BUFFER_MAGIC &&
               test_quarantined_buffer &&
               test_quarantined_buffer->magic == TEST_BUFFER_MAGIC &&
               IrisFrameGenerationBuffer(test_generation) == saved_buffer,
               "failed unregister destroy changed the quarantined producer object");

    TEST_CHECK(!IrisScreenUnregisterQueueDrain(screen),
               "unregister ignored the test-held Generation reference");
    TEST_CHECK(test_destroy_calls == 4 &&
               test_quarantined_destroy_calls == 3 &&
               test_committed_destroy_calls == 1 &&
               test_buffer == saved_buffer &&
               test_quarantined_buffer == NULL &&
               IrisFrameGenerationBuffer(test_generation) == saved_buffer,
               "queue-drain retry did not complete the quarantined destroy");

    IrisFrameGenerationUnref(test_generation);
    test_generation = NULL;
    test_buffer = NULL;
    test_client = NULL;
    TEST_CHECK(clients[1] == NULL && currentMaxClients == 1,
               "CloseDownClient did not release the test Client");

    TEST_CHECK(IrisScreenUnregisterQueueDrain(screen),
               "third unregister did not complete after Context cleanup");
    TEST_CHECK(test_destroy_calls == 4 &&
               test_committed_destroy_calls == 1 &&
               test_quarantined_destroy_calls == 3,
               "producer destroy callback counts are incorrect");
    TEST_CHECK(IrisScreenSurfaceCapabilities(screen) == 0,
               "Screen capabilities survived backend unregister");

    IrisImageDescriptionUnref(description);
    IrisPixelFormatUnref(format);

    TEST_CHECK(test_buffer == NULL && test_generation == NULL,
               "test producer or Generation resources survived cleanup");
    exit(0);
}

/** @brief Run the integration test after core input devices are ready. */
static void test_post_init_input(CallbackListPtr *pcbl,
                                 void *closure, void *call_data)
{
    ScreenPtr screen = call_data;

    if (!screen || screen->myNum != 0) {
        return;
    }

    DeleteCallback(pcbl, test_post_init_input, closure);
    test_run(screen);
}

/** @brief Register the test callback in this test-only static extension. */
void IrisXvfbIntegrationExtensionInit(void)
{
    if (!AddCallback(&PostInitInputCallback,
                     test_post_init_input, NULL)) {
        FatalError("IRIS Xvfb integration test: PostInitInput callback registration failed\n");
    }
}
