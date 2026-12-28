/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 * Test-only Xephyr integration for the production GLAMOR HDR DMA-BUF path.
 */
#include <dix-config.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <X11/X.h>
#include <X11/Xatom.h>
#include "callback.h"
#include "dix/dix_priv.h"
#include "gc.h"
#include "gcstruct.h"
#include "glamor/glamor_hdr.h"
#include "glamor/glamor_priv.h"
#include "include/privates.h"
#include "include/property.h"
#include "pixmapstr.h"
#include "scrnintstr.h"
#include "os.h"

#define TEST_SOCKET_FD 200
#define REQ_MAGIC 0x58484452u
#define RES_MAGIC 0x58484453u
#define TEST_WIDTH 16
#define TEST_HEIGHT 16
#define DEVICE_PATH_SIZE 128

#ifndef EGL_DEVICE_EXT
#define EGL_DEVICE_EXT 0x322C
#endif
#ifndef EGL_DRM_DEVICE_FILE_EXT
#define EGL_DRM_DEVICE_FILE_EXT 0x3233
#endif
#ifndef EGL_DRM_RENDER_NODE_FILE_EXT
#define EGL_DRM_RENDER_NODE_FILE_EXT 0x3377
#endif
enum { RESULT_PASS, RESULT_SKIP, RESULT_FAIL };

typedef struct {
    uint32_t magic, width, height, fourcc, stride, offset;
    uint64_t modifier;
} Request;
typedef struct {
    uint32_t magic, status;
    float pixel[4];
    char reason[128];
} Response;

static Atom status_atom;

static void test_fail(const char *reason) _X_NORETURN;
static void test_fail(const char *reason)
{
    FatalError("Xephyr HDR DMA-BUF integration: %s\n", reason);
}

static void test_status(ScreenPtr screen, const char *status)
{
    if (status_atom == None)
        status_atom = MakeAtom("IRIS_XEPHYR_HDR_TEST_STATUS",
                               sizeof("IRIS_XEPHYR_HDR_TEST_STATUS") - 1, TRUE);
    if (status_atom == None ||
        dixChangeWindowProperty(serverClient, screen->root, status_atom,
                                XA_STRING, 8, PropModeReplace,
                                strlen(status), status, FALSE) != Success)
        test_fail("could not publish integration status");
}

static bool require_dma_integration(void)
{
    const char *value = getenv("IRIS_XEPHYR_HDR_REQUIRE_DMA");

    return value && value[0] && strcmp(value, "0") != 0;
}

static void test_skip(ScreenPtr screen, const char *reason)
{
    if (require_dma_integration()) {
        test_fail(reason);
    }
    test_status(screen, reason);
}

static bool get_egl_device_path(EGLDisplay egl_display, char *path,
                                size_t path_size, char *path_kind)
{
    EGLAttrib device_value = 0;
    EGLDeviceEXT device;
    const char *device_path;

    if ((!epoxy_has_egl_extension(egl_display, "EGL_EXT_device_base") &&
         !epoxy_has_egl_extension(egl_display, "EGL_EXT_device_query")) ||
        !eglQueryDisplayAttribEXT(egl_display, EGL_DEVICE_EXT, &device_value)) {
        return false;
    }

    device = (EGLDeviceEXT) (uintptr_t) device_value;
    device_path = eglQueryDeviceStringEXT(device, EGL_DRM_RENDER_NODE_FILE_EXT);
    *path_kind = 'r';
    if (!device_path || !device_path[0]) {
        device_path = eglQueryDeviceStringEXT(device, EGL_DRM_DEVICE_FILE_EXT);
        *path_kind = 'c';
    }
    if (!device_path || !device_path[0] || strlen(device_path) >= path_size) {
        return false;
    }

    memcpy(path, device_path, strlen(device_path) + 1);
    return true;
}

static bool fd_has_cloexec(int fd)
{
    int flags = fcntl(fd, F_GETFD);
    return flags >= 0 && (flags & FD_CLOEXEC) != 0;
}

static bool fd_set_cloexec(int fd)
{
    int flags = fcntl(fd, F_GETFD);
    return flags >= 0 && fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == 0;
}

static bool send_request(int sock, const Request *request, int dma_fd, int fence_fd)
{
    int fds[2] = { dma_fd, fence_fd };
    char control[CMSG_SPACE(sizeof(fds))];
    struct iovec iov = { .iov_base = (void *) request, .iov_len = sizeof(*request) };
    struct msghdr msg = {
        .msg_iov = &iov, .msg_iovlen = 1,
        .msg_control = control, .msg_controllen = sizeof(control),
    };
    struct cmsghdr *cmsg;

    memset(control, 0, sizeof(control));
    cmsg = CMSG_FIRSTHDR(&msg);
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    cmsg->cmsg_len = CMSG_LEN(sizeof(fds));
    memcpy(CMSG_DATA(cmsg), fds, sizeof(fds));
    return sendmsg(sock, &msg, 0) == (ssize_t) sizeof(*request);
}

static bool receive_response(int sock, Response *response, int *release_fd)
{
    char control[CMSG_SPACE(sizeof(int))];
    struct iovec iov = { .iov_base = response, .iov_len = sizeof(*response) };
    struct msghdr msg = {
        .msg_iov = &iov, .msg_iovlen = 1,
        .msg_control = control, .msg_controllen = sizeof(control),
    };
    struct cmsghdr *cmsg;

    *release_fd = -1;
    memset(control, 0, sizeof(control));
    if (recvmsg(sock, &msg, MSG_CMSG_CLOEXEC) != (ssize_t) sizeof(*response) ||
        (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC)))
        return false;
    for (cmsg = CMSG_FIRSTHDR(&msg); cmsg; cmsg = CMSG_NXTHDR(&msg, cmsg)) {
        if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS &&
            cmsg->cmsg_len == CMSG_LEN(sizeof(int))) {
            memcpy(release_fd, CMSG_DATA(cmsg), sizeof(int));
            break;
        }
    }
    return response->magic == RES_MAGIC;
}

static bool run_consumer(const char *helper, const GlamorHDRBufferExportRec *exp,
                         const char *device_path, char path_kind,
                         Response *response, int *release_fd)
{
    int sockets[2] = { -1, -1 }, error, wait_status;
    pid_t child;
    posix_spawn_file_actions_t actions;
    bool actions_initialized = false;
    bool descriptors_sent = false;
    char fd_arg[] = "200";
    char path_kind_arg[] = { path_kind, '\0' };
    char *const argv[] = { (char *) helper, fd_arg, (char *) device_path,
                           path_kind_arg, NULL };
    Request request = {
        .magic = REQ_MAGIC, .width = TEST_WIDTH, .height = TEST_HEIGHT,
        .fourcc = exp->fourcc, .stride = exp->stride, .offset = exp->offset,
        .modifier = exp->modifier,
    };

    *release_fd = -1;
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sockets) != 0 ||
        !fd_set_cloexec(sockets[0]) || !fd_set_cloexec(sockets[1]))
        goto fail;
    error = posix_spawn_file_actions_init(&actions);
    if (error)
        goto fail;
    actions_initialized = true;
    error = posix_spawn_file_actions_adddup2(&actions, sockets[1], TEST_SOCKET_FD);
    if (!error)
        error = posix_spawn_file_actions_addclose(&actions, sockets[0]);
    if (!error)
        error = posix_spawn_file_actions_addclose(&actions, sockets[1]);
    if (!error)
        error = posix_spawn(&child, helper, &actions, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    actions_initialized = false;
    close(sockets[1]);
    sockets[1] = -1;
    if (error)
        goto fail;

    if (!send_request(sockets[0], &request, exp->dma_buf_fd,
                      exp->producer_fence_fd)) {
        kill(child, SIGKILL);
        waitpid(child, NULL, 0);
        goto fail;
    }
    close(exp->dma_buf_fd);
    close(exp->producer_fence_fd);
    descriptors_sent = true;

    if (!receive_response(sockets[0], response, release_fd)) {
        close(sockets[0]);
        kill(child, SIGKILL);
        waitpid(child, NULL, 0);
        if (*release_fd >= 0) {
            close(*release_fd);
            *release_fd = -1;
        }
        return false;
    }
    close(sockets[0]);
    sockets[0] = -1;
    if (waitpid(child, &wait_status, 0) != child || !WIFEXITED(wait_status))
        goto fail;
    if ((response->status == RESULT_PASS && WEXITSTATUS(wait_status) != 0) ||
        (response->status == RESULT_SKIP && WEXITSTATUS(wait_status) != 77) ||
        (response->status == RESULT_FAIL && WEXITSTATUS(wait_status) == 0))
        goto fail;
    return true;

fail:
    if (actions_initialized)
        posix_spawn_file_actions_destroy(&actions);
    if (sockets[0] >= 0)
        close(sockets[0]);
    if (sockets[1] >= 0)
        close(sockets[1]);
    if (!descriptors_sent) {
        close(exp->dma_buf_fd);
        close(exp->producer_fence_fd);
    }
    if (*release_fd >= 0) {
        close(*release_fd);
        *release_fd = -1;
    }
    return false;
}

static PixmapPtr create_source(ScreenPtr screen)
{
    PixmapPtr pixmap;
    GCPtr gc;
    ChangeGCVal values[3];
    VisualPtr visual = NULL;
    int i;
    xRectangle rect = {
        .x = 0, .y = 0,
        .width = TEST_WIDTH / 2, .height = TEST_HEIGHT / 2,
    };
    static const CARD32 colors[4] = {
        0x00ff0000, 0x0000ff00, 0x000000ff, 0x00ffffff
    };

    if (!screen || !screen->root || screen->root->drawable.depth != 24)
        return NULL;
    for (i = 0; i < screen->numVisuals; i++) {
        if (screen->visuals[i].vid == screen->rootVisual) {
            visual = &screen->visuals[i];
            break;
        }
    }
    if (!visual || visual->class != TrueColor ||
        visual->redMask != 0x00ff0000UL ||
        visual->greenMask != 0x0000ff00UL ||
        visual->blueMask != 0x000000ffUL)
        return NULL;
    pixmap = screen->CreatePixmap(screen, TEST_WIDTH, TEST_HEIGHT, 24, 0);
    if (!pixmap)
        return NULL;
    if (pixmap->drawable.bitsPerPixel != 32)
        goto fail;
    gc = GetScratchGC(pixmap->drawable.depth, screen);
    if (!gc)
        goto fail;
    values[0].val = GXcopy;
    values[1].val = colors[0];
    values[2].val = FillSolid;
    if (ChangeGC(serverClient, gc, GCFunction | GCForeground | GCFillStyle,
                 values) != Success) {
        FreeScratchGC(gc);
        goto fail;
    }
    ValidateGC((DrawablePtr) pixmap, gc);
    if (!gc->ops || !gc->ops->PolyFillRect) {
        FreeScratchGC(gc);
        goto fail;
    }
    for (i = 0; i < 4; i++) {
        rect.x = (i & 1) ? TEST_WIDTH / 2 : 0;
        rect.y = (i & 2) ? TEST_HEIGHT / 2 : 0;
        values[0].val = colors[i];
        if (ChangeGC(serverClient, gc, GCForeground, values) != Success) {
            FreeScratchGC(gc);
            goto fail;
        }
        ValidateGC((DrawablePtr) pixmap, gc);
        gc->ops->PolyFillRect((DrawablePtr) pixmap, gc, 1, &rect);
    }
    FreeScratchGC(gc);
    ProcessWorkQueue();
    return pixmap;
fail:
    screen->DestroyPixmap(pixmap);
    return NULL;
}

/** Read back the production transform target before testing DMA-BUF export. */
static bool verify_transform_pixels(GlamorHDRBufferPtr buffer)
{
    static const GLint sample_x[4] = {
        TEST_WIDTH / 4, TEST_WIDTH * 3 / 4,
        TEST_WIDTH / 4, TEST_WIDTH * 3 / 4,
    };
    static const GLint sample_y[4] = {
        TEST_HEIGHT / 4, TEST_HEIGHT / 4,
        TEST_HEIGHT * 3 / 4, TEST_HEIGHT * 3 / 4,
    };
    static const GLfloat expected[4][4] = {
        { 1.0f, 0.0f, 0.0f, 1.0f },
        { 0.0f, 1.0f, 0.0f, 1.0f },
        { 0.0f, 0.0f, 1.0f, 1.0f },
        { 1.0f, 1.0f, 1.0f, 1.0f },
    };
    GLint old_read_framebuffer;
    GLint old_pixel_pack_buffer;
    GLfloat actual[4];
    GLenum error;
    bool success = true;

    if (!buffer) {
        return false;
    }

    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &old_read_framebuffer);
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &old_pixel_pack_buffer);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glBindFramebuffer(GL_READ_FRAMEBUFFER,
                      glamor_hdr_buffer_framebuffer(buffer));
    for (unsigned int i = 0; i < 4; i++) {
        glReadPixels(sample_x[i], sample_y[i], 1, 1,
                     GL_RGBA, GL_FLOAT, actual);
        if (glGetError() != GL_NO_ERROR) {
            success = false;
            break;
        }
        for (unsigned int channel = 0; channel < 4; channel++) {
            if (fabsf(actual[channel] - expected[i][channel]) > 0.02f) {
                success = false;
                break;
            }
        }
        if (!success) {
            break;
        }
    }

    error = glGetError();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, old_read_framebuffer);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, old_pixel_pack_buffer);
    return success && error == GL_NO_ERROR;
}

static void run_test(ScreenPtr screen)
{
    static const float identity[9] = {
        1, 0, 0, 0, 1, 0, 0, 0, 1
    };
    static const uint8_t offsets[4] = { 16, 8, 0, 0 };
    static const uint8_t widths[4] = { 8, 8, 8, 0 };
    glamor_screen_private *priv;
    GlamorHDRBufferPtr buffer;
    GlamorHDRBufferExportRec exp = { .dma_buf_fd = -1, .producer_fence_fd = -1 };
    PixmapPtr source;
    Response response = { 0 };
    int release_fd = -1;
    const char *helper = getenv("IRIS_XEPHYR_HDR_CONSUMER");
    char device_path[DEVICE_PATH_SIZE];
    char device_path_kind = 'r';
    char status[128];

    if (!dixPrivateKeyRegistered(&glamor_screen_private_key)) {
        test_fail("GLAMOR screen private key is not registered; Xephyr acceleration initialization did not complete");
    }

    priv = glamor_get_screen_private(screen);
    if (!priv || priv->ctx.display == EGL_NO_DISPLAY)
        test_fail("GLAMOR EGL context is unavailable");

    source = create_source(screen);
    if (!source) {
        test_skip(screen, "SKIP:Xephyr source Pixmap is not XRGB8888");
        return;
    }
    if (!glamor_hdr_pixmap_rgb_layout_supported(source, 32, offsets, widths)) {
        screen->DestroyPixmap(source);
        test_skip(screen, "SKIP:GLAMOR source layout is not XRGB8888");
        return;
    }

    buffer = glamor_hdr_buffer_create(screen, TEST_WIDTH, TEST_HEIGHT);
    if (!buffer)
        test_fail("GLAMOR RGBA16F target allocation failed");
    if (!glamor_hdr_buffer_transform_rgb(
            screen, buffer, source, identity, 1.0f,
            GLAMOR_HDR_TRANSFER_LINEAR, GLAMOR_HDR_COMPONENT_RANGE_FULL,
            8, GLAMOR_HDR_ALPHA_NONE)) {
        screen->DestroyPixmap(source);
        glamor_hdr_buffer_destroy(buffer);
        test_fail("production GLAMOR HDR transform failed");
    }
    screen->DestroyPixmap(source);

    if (!verify_transform_pixels(buffer)) {
        glamor_hdr_buffer_destroy(buffer);
        test_fail("production GLAMOR HDR transform readback differs from known pattern");
    }

    if (!epoxy_has_egl_extension(priv->ctx.display, "EGL_MESA_image_dma_buf_export") ||
        !epoxy_has_egl_extension(priv->ctx.display, "EGL_ANDROID_native_fence_sync") ||
        !epoxy_has_egl_extension(priv->ctx.display, "EGL_KHR_wait_sync")) {
        glamor_hdr_buffer_destroy(buffer);
        test_skip(screen,
                  "TRANSFORM_PASS;DMA_SKIP:host EGL lacks DMA-BUF export/native-fence support");
        return;
    }
    if (!helper || !helper[0]) {
        glamor_hdr_buffer_destroy(buffer);
        test_skip(screen, "TRANSFORM_PASS;DMA_SKIP:consumer helper is unavailable");
        return;
    }
    if (!get_egl_device_path(priv->ctx.display, device_path,
                             sizeof(device_path), &device_path_kind)) {
        glamor_hdr_buffer_destroy(buffer);
        test_skip(screen, "TRANSFORM_PASS;DMA_SKIP:producer EGL device has no DRM node identity");
        return;
    }
    fprintf(stderr, "Xephyr HDR producer: DISPLAY=%s EGL_PLATFORM=%s EGL %s (%s) "
            "GL_VENDOR=%s GL_RENDERER=%s DRM %s node %s\n",
            getenv("DISPLAY") ? getenv("DISPLAY") : "<unset>",
            getenv("EGL_PLATFORM") ? getenv("EGL_PLATFORM") : "<unset>",
            eglQueryString(priv->ctx.display, EGL_VERSION),
            eglQueryString(priv->ctx.display, EGL_VENDOR),
            (const char *) glGetString(GL_VENDOR),
            (const char *) glGetString(GL_RENDERER),
            device_path_kind == 'r' ? "render" : "card", device_path);

    if (!glamor_hdr_buffer_export(screen, buffer, &exp)) {
        glamor_hdr_buffer_destroy(buffer);
        test_fail("production GLAMOR DMA-BUF/native-fence export failed");
    }
    if (exp.dma_buf_fd < 0 || exp.producer_fence_fd < 0 ||
        exp.stride < TEST_WIDTH * 8 ||
        !fd_has_cloexec(exp.dma_buf_fd) || !fd_has_cloexec(exp.producer_fence_fd)) {
        close(exp.dma_buf_fd);
        close(exp.producer_fence_fd);
        glamor_hdr_buffer_destroy(buffer);
        test_fail("exported layout or close-on-exec flags are invalid");
    }

    if (!run_consumer(helper, &exp, device_path, device_path_kind,
                      &response, &release_fd))
        test_fail("independent EGL consumer process failed");
    if (response.status == RESULT_SKIP) {
        glamor_hdr_buffer_destroy(buffer);
        snprintf(status, sizeof(status), "TRANSFORM_PASS;DMA_SKIP:%.103s",
                 strncmp(response.reason, "SKIP:", 5) == 0 ?
                 response.reason + 5 : response.reason);
        test_skip(screen, status);
        return;
    }
    if (response.status != RESULT_PASS || release_fd < 0)
        test_fail(response.reason[0] ? response.reason : "consumer returned no release fence");
    if (!glamor_hdr_buffer_queue_release_fence(screen, release_fd))
        test_fail("producer GLAMOR context could not queue consumer release fence");
    if (fabsf(response.pixel[0] - 1.0f) > 0.02f ||
        fabsf(response.pixel[1]) > 0.02f ||
        fabsf(response.pixel[2]) > 0.02f ||
        fabsf(response.pixel[3] - 1.0f) > 0.02f) {
        glamor_hdr_buffer_destroy(buffer);
        test_fail("consumer readback differs from known linear RGBA16F pattern");
    }
    glamor_hdr_buffer_destroy(buffer);
    test_status(screen, "PASS");
}

static void post_init_input(CallbackListPtr *pcbl, void *closure, void *call_data)
{
    ScreenPtr screen = call_data;
    if (!screen || screen->myNum != 0)
        return;
    DeleteCallback(pcbl, post_init_input, closure);
    run_test(screen);
}

void IrisXephyrHDRIntegrationExtensionInit(void);

void IrisXephyrHDRIntegrationExtensionInit(void)
{
    if (!AddCallback(&PostInitInputCallback, post_init_input, NULL))
        FatalError("Xephyr HDR DMA-BUF integration: callback registration failed\n");
}
