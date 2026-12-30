/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 * Independent EGL process for the Xephyr GLAMOR HDR integration test.
 */
#include <dix-config.h>
#include <math.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <drm_fourcc.h>
#define MESA_EGL_NO_X11_HEADERS
#define EGL_NO_X11
#include <epoxy/gl.h>
#include <epoxy/egl.h>

#define REQ_MAGIC 0x58484452u
#define RES_MAGIC 0x58484453u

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

static void result(Response *r, uint32_t status, const char *reason)
{
    r->magic = RES_MAGIC;
    r->status = status;
    snprintf(r->reason, sizeof(r->reason), "%s", reason);
}

static bool send_result(int sock, Response *r, int fd)
{
    char control[CMSG_SPACE(sizeof(int))];
    struct iovec iov = { .iov_base = r, .iov_len = sizeof(*r) };
    struct msghdr msg = { .msg_iov = &iov, .msg_iovlen = 1 };
    if (fd >= 0) {
        struct cmsghdr *cmsg;
        memset(control, 0, sizeof(control));
        msg.msg_control = control;
        msg.msg_controllen = sizeof(control);
        cmsg = CMSG_FIRSTHDR(&msg);
        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type = SCM_RIGHTS;
        cmsg->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(cmsg), &fd, sizeof(fd));
    }
    return sendmsg(sock, &msg, 0) == (ssize_t) sizeof(*r);
}

int main(int argc, char **argv)
{
    Request req;
    Response res = { 0 };
    int fds[2] = { -1, -1 }, release_fd = -1, sock;
    char control[CMSG_SPACE(sizeof(fds))];
    struct iovec iov = { .iov_base = &req, .iov_len = sizeof(req) };
    struct msghdr msg = {
        .msg_iov = &iov, .msg_iovlen = 1,
        .msg_control = control, .msg_controllen = sizeof(control),
    };
    struct cmsghdr *cmsg;
    EGLDisplay dpy = EGL_NO_DISPLAY;
    EGLDeviceEXT *devices = NULL;
    EGLDeviceEXT selected_device = NULL;
    EGLConfig config;
    EGLint count = 0, device_count = 0;
    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;
    EGLImageKHR image = EGL_NO_IMAGE_KHR;
    EGLSyncKHR sync = EGL_NO_SYNC_KHR;
    GLuint texture = 0, fbo = 0, copy_texture = 0;
    EGLint config_attrs[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE
    };
    EGLint surface_attrs[5];
    EGLint image_attrs[20], n = 0;
    EGLint wait_attrs[3];
    EGLint release_attrs[] = {
        EGL_SYNC_NATIVE_FENCE_FD_ANDROID, EGL_NO_NATIVE_FENCE_FD_ANDROID,
        EGL_NONE
    };
    float pixels[4][4] = { { 0 } };
    uint32_t status = RESULT_FAIL;
    const char *reason = "consumer failed";
    long fdnum;
    char *end;
    EGLint device_path_attr;

    if (argc != 4 || !argv[2][0] ||
        (strcmp(argv[3], "r") != 0 && strcmp(argv[3], "c") != 0))
        return 2;
    device_path_attr = strcmp(argv[3], "r") == 0 ?
        EGL_DRM_RENDER_NODE_FILE_EXT : EGL_DRM_DEVICE_FILE_EXT;
    fdnum = strtol(argv[1], &end, 10);
    if (*end || fdnum < 0 || fdnum > 65535)
        return 2;
    sock = (int) fdnum;

    if (recvmsg(sock, &msg, MSG_CMSG_CLOEXEC) != (ssize_t) sizeof(req) ||
        (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC))) {
        result(&res, RESULT_FAIL, "consumer request was truncated");
        send_result(sock, &res, -1);
        close(sock);
        return 1;
    }
    for (cmsg = CMSG_FIRSTHDR(&msg); cmsg; cmsg = CMSG_NXTHDR(&msg, cmsg)) {
        if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS &&
            cmsg->cmsg_len == CMSG_LEN(sizeof(fds))) {
            memcpy(fds, CMSG_DATA(cmsg), sizeof(fds));
            break;
        }
    }
    if (req.magic != REQ_MAGIC || fds[0] < 0 || fds[1] < 0) {
        reason = "invalid request or missing DMA-BUF/fence descriptors";
        goto done;
    }

    if ((!epoxy_has_egl_extension(EGL_NO_DISPLAY, "EGL_EXT_device_base") &&
         (!epoxy_has_egl_extension(EGL_NO_DISPLAY, "EGL_EXT_device_query") ||
          !epoxy_has_egl_extension(EGL_NO_DISPLAY, "EGL_EXT_device_enumeration"))) ||
        !epoxy_has_egl_extension(EGL_NO_DISPLAY, "EGL_EXT_platform_device")) {
        status = RESULT_SKIP;
        reason = "SKIP:consumer EGL cannot enumerate and select a DRM device";
        goto done;
    }
    if (!eglQueryDevicesEXT(0, NULL, &device_count) || device_count < 1) {
        status = RESULT_SKIP;
        reason = "SKIP:consumer EGL exposes no devices";
        goto done;
    }
    devices = calloc(device_count, sizeof(*devices));
    if (!devices || !eglQueryDevicesEXT(device_count, devices, &device_count)) {
        status = RESULT_SKIP;
        reason = "SKIP:consumer EGL device enumeration failed";
        goto done;
    }
    for (EGLint i = 0; i < device_count; i++) {
        const char *path = eglQueryDeviceStringEXT(devices[i], device_path_attr);
        if (path && strcmp(path, argv[2]) == 0) {
            selected_device = devices[i];
            break;
        }
    }
    free(devices);
    devices = NULL;
    if (!selected_device) {
        status = RESULT_SKIP;
        reason = "SKIP:consumer EGL has no device matching producer DRM node";
        goto done;
    }
    dpy = eglGetPlatformDisplayEXT(EGL_PLATFORM_DEVICE_EXT, selected_device, NULL);
    if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, NULL, NULL)) {
        status = RESULT_SKIP;
        reason = "SKIP:consumer cannot initialize EGL on producer DRM device";
        goto done;
    }
    fprintf(stderr, "HDR consumer: DISPLAY=%s EGL_PLATFORM=%s DRM node %s\n",
            getenv("DISPLAY") ? getenv("DISPLAY") : "<unset>",
            getenv("EGL_PLATFORM") ? getenv("EGL_PLATFORM") : "<unset>",
            argv[2]);
    fprintf(stderr, "HDR consumer: EGL %s (%s)\n",
            eglQueryString(dpy, EGL_VERSION), eglQueryString(dpy, EGL_VENDOR));
    if (!eglBindAPI(EGL_OPENGL_API) ||
        !eglChooseConfig(dpy, config_attrs, &config, 1, &count) || count != 1) {
        status = RESULT_SKIP;
        reason = "SKIP:consumer EGL has no desktop-GL pbuffer config";
        goto done;
    }
    surface_attrs[0] = EGL_WIDTH;
    surface_attrs[1] = req.width;
    surface_attrs[2] = EGL_HEIGHT;
    surface_attrs[3] = req.height;
    surface_attrs[4] = EGL_NONE;
    surface = eglCreatePbufferSurface(dpy, config, surface_attrs);
    context = eglCreateContext(dpy, config, EGL_NO_CONTEXT, NULL);
    if (surface == EGL_NO_SURFACE || context == EGL_NO_CONTEXT ||
        !eglMakeCurrent(dpy, surface, surface, context)) {
        status = RESULT_SKIP;
        reason = "SKIP:consumer EGL cannot create independent GL context";
        goto done;
    }

    fprintf(stderr, "HDR consumer: GL_VENDOR=%s GL_RENDERER=%s\n",
            (const char *) glGetString(GL_VENDOR),
            (const char *) glGetString(GL_RENDERER));

    if (!epoxy_has_egl_extension(dpy, "EGL_EXT_image_dma_buf_import") ||
        !epoxy_has_egl_extension(dpy, "EGL_ANDROID_native_fence_sync") ||
        !epoxy_has_egl_extension(dpy, "EGL_KHR_wait_sync")) {
        status = RESULT_SKIP;
        reason = "SKIP:consumer EGL lacks DMA-BUF import/native-fence support";
        goto done;
    }
    if (req.modifier != DRM_FORMAT_MOD_INVALID &&
        !epoxy_has_egl_extension(dpy, "EGL_EXT_image_dma_buf_import_modifiers")) {
        status = RESULT_SKIP;
        reason = "SKIP:consumer EGL lacks explicit DMA-BUF modifier import";
        goto done;
    }
    image_attrs[n++] = EGL_WIDTH; image_attrs[n++] = req.width;
    image_attrs[n++] = EGL_HEIGHT; image_attrs[n++] = req.height;
    image_attrs[n++] = EGL_LINUX_DRM_FOURCC_EXT; image_attrs[n++] = req.fourcc;
    image_attrs[n++] = EGL_DMA_BUF_PLANE0_FD_EXT; image_attrs[n++] = fds[0];
    image_attrs[n++] = EGL_DMA_BUF_PLANE0_OFFSET_EXT; image_attrs[n++] = req.offset;
    image_attrs[n++] = EGL_DMA_BUF_PLANE0_PITCH_EXT; image_attrs[n++] = req.stride;
    if (req.modifier != DRM_FORMAT_MOD_INVALID) {
        image_attrs[n++] = EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT;
        image_attrs[n++] = (EGLint) req.modifier;
        image_attrs[n++] = EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT;
        image_attrs[n++] = (EGLint) (req.modifier >> 32);
    }
    image_attrs[n++] = EGL_NONE;
    image = eglCreateImageKHR(dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT,
                              NULL, image_attrs);
    close(fds[0]); fds[0] = -1;
    if (image == EGL_NO_IMAGE_KHR) {
        reason = "consumer eglCreateImageKHR failed to import DMA-BUF";
        goto done;
    }

    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, image);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, texture, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE ||
        glGetError() != GL_NO_ERROR) {
        reason = "consumer could not attach imported EGLImage to FBO";
        goto done;
    }

    wait_attrs[0] = EGL_SYNC_NATIVE_FENCE_FD_ANDROID;
    wait_attrs[1] = fds[1];
    wait_attrs[2] = EGL_NONE;
    sync = eglCreateSyncKHR(dpy, EGL_SYNC_NATIVE_FENCE_ANDROID, wait_attrs);
    if (sync == EGL_NO_SYNC_KHR) {
        reason = "consumer could not import producer native fence";
        goto done;
    }
    fds[1] = -1;
    if (!eglWaitSyncKHR(dpy, sync, 0)) {
        reason = "consumer could not queue producer fence wait";
        goto done;
    }
    eglDestroySyncKHR(dpy, sync);
    sync = EGL_NO_SYNC_KHR;

    {
        const GLint sample_x[4] = {
            req.width / 4, req.width * 3 / 4,
            req.width / 4, req.width * 3 / 4,
        };
        const GLint sample_y[4] = {
            req.height / 4, req.height / 4,
            req.height * 3 / 4, req.height * 3 / 4,
        };
        static const float expected[4][4] = {
            { 1.0f, 0.0f, 0.0f, 1.0f },
            { 0.0f, 1.0f, 0.0f, 1.0f },
            { 0.0f, 0.0f, 1.0f, 1.0f },
            { 1.0f, 1.0f, 1.0f, 1.0f },
        };

        for (int i = 0; i < 4; i++)
            glReadPixels(sample_x[i], sample_y[i], 1, 1,
                         GL_RGBA, GL_FLOAT, pixels[i]);
        if (glGetError() != GL_NO_ERROR) {
            reason = "consumer could not read back the imported RGBA16F image";
            goto done;
        }
        for (int i = 0; i < 4; i++) {
            for (int channel = 0; channel < 4; channel++) {
                if (fabsf(pixels[i][channel] - expected[i][channel]) > 0.02f) {
                    reason = "consumer readback differs from the RGBA16F quadrant pattern";
                    goto done;
                }
            }
        }
    }

    /* Keep a real GPU read of the imported DMA-BUF outstanding when the
     * release fence is inserted. glReadPixels above is intentionally
     * synchronous and alone would not exercise this lifetime dependency.
     */
    glGenTextures(1, &copy_texture);
    glBindTexture(GL_TEXTURE_2D, copy_texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, req.width, req.height, 0,
                 GL_RGBA, GL_HALF_FLOAT, NULL);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0,
                        req.width, req.height);
    if (glGetError() != GL_NO_ERROR) {
        reason = "consumer could not queue a GPU copy from the imported DMA-BUF";
        goto done;
    }

    sync = eglCreateSyncKHR(dpy, EGL_SYNC_NATIVE_FENCE_ANDROID, release_attrs);
    if (sync == EGL_NO_SYNC_KHR) {
        reason = "consumer could not create release native fence";
        goto done;
    }
    glFlush();
    release_fd = eglDupNativeFenceFDANDROID(dpy, sync);
    eglDestroySyncKHR(dpy, sync);
    sync = EGL_NO_SYNC_KHR;
    if (release_fd < 0) {
        reason = "consumer could not export release native fence";
        goto done;
    }
    memcpy(res.pixel, pixels[0], sizeof(pixels[0]));
    status = RESULT_PASS;
    reason = "PASS";

done:
    free(devices);
    if (fds[0] >= 0) close(fds[0]);
    if (fds[1] >= 0) close(fds[1]);
    if (sync != EGL_NO_SYNC_KHR) eglDestroySyncKHR(dpy, sync);
    if (fbo) glDeleteFramebuffers(1, &fbo);
    if (copy_texture) glDeleteTextures(1, &copy_texture);
    if (texture) glDeleteTextures(1, &texture);
    if (image != EGL_NO_IMAGE_KHR) eglDestroyImageKHR(dpy, image);
    if (dpy != EGL_NO_DISPLAY) {
        eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (surface != EGL_NO_SURFACE) eglDestroySurface(dpy, surface);
        if (context != EGL_NO_CONTEXT) eglDestroyContext(dpy, context);
        eglTerminate(dpy);
    }
    if (status != RESULT_PASS && release_fd >= 0) {
        close(release_fd);
        release_fd = -1;
    }
    result(&res, status, reason);
    bool sent = send_result(sock, &res, release_fd);
    if (release_fd >= 0) close(release_fd);
    close(sock);
    if (!sent) return 1;
    return status == RESULT_PASS ? 0 : status == RESULT_SKIP ? 77 : 1;
}
