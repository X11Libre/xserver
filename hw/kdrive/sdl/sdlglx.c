/* SPDX-License-Identifier: MIT OR X11
 *
 * Copyright © 2026 Antoni Sawicki
 *
 * Xsdl - the GLX extension, with the OpenGL of the local computer.
 *
 * A program on a remote computer sends its OpenGL commands in the GLX
 * protocol (indirect rendering). The GLX code of the X server (Xext/glx)
 * decodes the commands and calls the OpenGL functions. This file gives
 * that code a place to draw:
 *
 *  - one OpenGL context of SDL for each GLX context;
 *  - one framebuffer object for each pair of GLX context and drawable,
 *    because SDL has one window and X has many;
 *  - at glXSwapBuffers (or at glFlush, when the program draws to the
 *    front buffer) the picture goes from the graphics card to the X
 *    drawable with glReadPixels and PutImage.
 *
 * The GLX code calls some OpenGL functions by their name. This file
 * defines five groups of them again (draw and read buffer, flush, finish,
 * viewport, get) and gives its own framebuffer functions to the GLX
 * code. Thus the program sees a window with a front and a back buffer
 * and does not see the framebuffer object.
 *
 * Limits:
 *  - TrueColor screens with 32 bits per pixel only (-geometry WxHx24);
 *  - two contexts that draw to one window do not see the pixels of each
 *    other;
 *  - the drawable to read from must be the drawable to draw to;
 *  - no glXCopyContext, no stereo, no accumulation buffer.
 */
#include <kdrive-config.h>

#include <string.h>

#include <X11/Xproto.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/glxproto.h>
#include <GL/glxtokens.h>

#include "Xext/glx/glxserver.h"
#include "Xext/glx/glxutil.h"
#include "Xext/glx/extension_string.h"

#include "gcstruct.h"
#include "glx_extinit.h"
#include "sdl.h"

typedef struct SdlGlxDrawable SdlGlxDrawable;

/* The buffers of one drawable in one context. */
typedef struct SdlGlxBuffer {
    struct SdlGlxBuffer *next;
    SdlGlxDrawable *draw;       /* NULL: the drawable is gone */
    GLuint fbo, color, depth;
    int width, height;
} SdlGlxBuffer;

typedef struct SdlGlxContext {
    __GLXcontext base;
    struct SdlGlxContext *next;
    void *host;                 /* the OpenGL context of SDL */
    SdlGlxBuffer *buffers;
    SdlGlxBuffer *cur;          /* the buffers of the current drawable */
    GLenum drawBuf, readBuf;    /* the names that the program gave */
    GLuint userDrawFbo, userReadFbo;    /* 0: the window */
    Bool started;               /* it was current one time or more */
} SdlGlxContext;

struct SdlGlxDrawable {
    __GLXdrawable base;
    SdlGlxDrawable *next;
    SdlGlxContext *context;     /* the last context that was current on it */
};

/* The OpenGL functions of the host that this file calls by address. */
static struct {
    void (*DrawBuffer) (GLenum);
    void (*ReadBuffer) (GLenum);
    void (*Flush) (void);
    void (*Finish) (void);
    void (*Viewport) (GLint, GLint, GLsizei, GLsizei);
    void (*GetIntegerv) (GLenum, GLint *);
    void (*GetBooleanv) (GLenum, GLboolean *);
    void (*GetFloatv) (GLenum, GLfloat *);
    void (*GetDoublev) (GLenum, GLdouble *);
    void (*GenFramebuffers) (GLsizei, GLuint *);
    void (*DeleteFramebuffers) (GLsizei, const GLuint *);
    void (*BindFramebuffer) (GLenum, GLuint);
    GLenum (*CheckFramebufferStatus) (GLenum);
    void (*FramebufferRenderbuffer) (GLenum, GLenum, GLenum, GLuint);
    void (*GenRenderbuffers) (GLsizei, GLuint *);
    void (*DeleteRenderbuffers) (GLsizei, const GLuint *);
    void (*BindRenderbuffer) (GLenum, GLuint);
    void (*RenderbufferStorage) (GLenum, GLenum, GLsizei, GLsizei);
    void (*DrawBuffers) (GLsizei, const GLenum *);      /* can be NULL */
    void (*BindBuffer) (GLenum, GLuint);                /* can be NULL */
    Bool readTarget;    /* GL_READ_FRAMEBUFFER is a legal target */
    Bool ready;
} gl;

static SdlGlxContext *contexts;
static SdlGlxDrawable *drawables;
static SdlGlxContext *current;  /* the context that is current in OpenGL */

static uint32_t *pixels;        /* work memory for the read back */
static size_t pixelsSize;       /* in pixels */

/* ---- names of the buffers ---- */

/* The window buffer name of the program -> the name in the framebuffer
   object. The object has one colour buffer: it is front and back. */
static GLenum mapBuffer(GLenum buf)
{
    switch (buf) {
    case GL_FRONT:
    case GL_BACK:
    case GL_LEFT:
    case GL_FRONT_LEFT:
    case GL_BACK_LEFT:
    case GL_FRONT_AND_BACK:
        return GL_COLOR_ATTACHMENT0;
    default:
        /* GL_NONE stays; the right buffers make an OpenGL error, which is
           correct because there is no stereo */
        return buf;
    }
}

/* Is the front buffer one of the buffers that the program draws to? */
static Bool isFront(GLenum buf)
{
    return buf == GL_FRONT || buf == GL_LEFT || buf == GL_FRONT_LEFT ||
        buf == GL_FRONT_AND_BACK;
}

/* Bind the framebuffers that the program thinks are bound. */
static void bindState(SdlGlxContext *ctx)
{
    GLuint own = ctx->cur ? ctx->cur->fbo : 0;
    GLuint d = ctx->userDrawFbo ? ctx->userDrawFbo : own;
    GLuint r = ctx->userReadFbo ? ctx->userReadFbo : own;

    if (d == r || !gl.readTarget) {
        gl.BindFramebuffer(GL_FRAMEBUFFER, d);
    }
    else {
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, d);
        gl.BindFramebuffer(GL_READ_FRAMEBUFFER, r);
    }
    if (!ctx->cur) {
        return;
    }
    if (!ctx->userDrawFbo) {
        gl.DrawBuffer(mapBuffer(ctx->drawBuf));
    }
    if (!ctx->userReadFbo) {
        gl.ReadBuffer(mapBuffer(ctx->readBuf));
    }
}

/* ---- the buffers of a drawable ---- */

static void bufferDelete(SdlGlxBuffer *b)
{
    if (b->fbo) {
        gl.DeleteFramebuffers(1, &b->fbo);
    }
    if (b->color) {
        gl.DeleteRenderbuffers(1, &b->color);
    }
    if (b->depth) {
        gl.DeleteRenderbuffers(1, &b->depth);
    }
    free(b);
}

/* Delete the buffers of the drawables that are gone. ctx is current. */
static void buffersReap(SdlGlxContext *ctx)
{
    SdlGlxBuffer **p = &ctx->buffers;

    while (*p) {
        SdlGlxBuffer *b = *p;

        if (b->draw) {
            p = &b->next;
            continue;
        }
        *p = b->next;
        if (ctx->cur == b) {
            ctx->cur = NULL;
        }
        bufferDelete(b);
    }
}

/*
 * Give the buffers the size of the drawable. The contents are lost when
 * the size changes, as they are for a window. ctx is current.
 * The function changes the framebuffer binding: call bindState() after it.
 */
static Bool bufferSize(SdlGlxContext *ctx, SdlGlxBuffer *b)
{
    DrawablePtr pDraw = b->draw->base.pDraw;
    __GLXconfig *conf = ctx->base.config;
    int w = pDraw->width > 0 ? pDraw->width : 1;
    int h = pDraw->height > 0 ? pDraw->height : 1;
    GLint oldRb = 0;

    if (b->fbo && b->width == w && b->height == h) {
        return TRUE;
    }

    gl.GetIntegerv(GL_RENDERBUFFER_BINDING, &oldRb);
    if (!b->fbo) {
        gl.GenFramebuffers(1, &b->fbo);
        gl.GenRenderbuffers(1, &b->color);
        if (conf->depthBits || conf->stencilBits) {
            gl.GenRenderbuffers(1, &b->depth);
        }
    }
    gl.BindRenderbuffer(GL_RENDERBUFFER, b->color);
    gl.RenderbufferStorage(GL_RENDERBUFFER,
                           conf->alphaBits ? GL_RGBA8 : GL_RGB8, w, h);
    if (b->depth) {
        gl.BindRenderbuffer(GL_RENDERBUFFER, b->depth);
        gl.RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
    }
    gl.BindRenderbuffer(GL_RENDERBUFFER, oldRb);

    gl.BindFramebuffer(GL_FRAMEBUFFER, b->fbo);
    gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_RENDERBUFFER, b->color);
    if (b->depth) {
        gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                                   GL_RENDERBUFFER, b->depth);
        gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT,
                                   GL_RENDERBUFFER, b->depth);
    }
    b->width = w;
    b->height = h;
    if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        LogMessageVerb(X_ERROR, 0,
                       "Xsdl: GLX: no %dx%d buffer on the graphics card\n",
                       w, h);
        return FALSE;
    }

    /* new buffers show black, not old data of the graphics card */
    gl.DrawBuffer(GL_COLOR_ATTACHMENT0);
    glPushAttrib(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT |
                 GL_STENCIL_BUFFER_BIT | GL_SCISSOR_BIT);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glStencilMask(~0u);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glPopAttrib();
    return TRUE;
}

/* Make the buffers of the drawable the window of the context. */
static Bool bufferAttach(SdlGlxContext *ctx, SdlGlxDrawable *draw)
{
    SdlGlxBuffer *b;
    Bool ok;

    for (b = ctx->buffers; b; b = b->next) {
        if (b->draw == draw) {
            break;
        }
    }
    if (!b) {
        b = calloc(1, sizeof(*b));
        if (!b) {
            return FALSE;
        }
        b->draw = draw;
        b->next = ctx->buffers;
        ctx->buffers = b;
    }
    ok = bufferSize(ctx, b);
    ctx->cur = ok ? b : NULL;
    draw->context = ctx;
    bindState(ctx);
    if (ok && !ctx->started) {
        /* OpenGL rule: the first window gives the viewport its size */
        ctx->started = TRUE;
        gl.Viewport(0, 0, b->width, b->height);
        glScissor(0, 0, b->width, b->height);
    }
    return ok;
}

/* The window can have a new size: do the check before the program draws. */
static void bufferCheckSize(SdlGlxContext *ctx)
{
    SdlGlxBuffer *b = ctx->cur;
    DrawablePtr pDraw;

    if (!b || !b->draw) {
        return;
    }
    pDraw = b->draw->base.pDraw;
    if (b->width == (pDraw->width > 0 ? pDraw->width : 1) &&
        b->height == (pDraw->height > 0 ? pDraw->height : 1)) {
        return;
    }
    if (!bufferSize(ctx, b)) {
        ctx->cur = NULL;
    }
    bindState(ctx);
}

/* ---- from the graphics card to the X drawable ---- */

/*
 * Copy a rectangle of the buffers to the X drawable. ctx is current.
 * x and y are OpenGL coordinates: the origin is the bottom left corner.
 */
static void copyOut(SdlGlxContext *ctx, SdlGlxBuffer *b, int x, int y, int w,
                    int h)
{
    DrawablePtr pDraw = b->draw->base.pDraw;
    GLint packBuffer = 0;
    GCPtr gc;
    int row;

    if (pDraw->bitsPerPixel != 32) {
        return;
    }
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (w > b->width - x) {
        w = b->width - x;
    }
    if (h > b->height - y) {
        h = b->height - y;
    }
    if (w <= 0 || h <= 0) {
        return;
    }

    if ((size_t) w * h > pixelsSize) {
        uint32_t *mem = realloc(pixels, (size_t) w * h * sizeof(uint32_t));

        if (!mem) {
            return;
        }
        pixels = mem;
        pixelsSize = (size_t) w * h;
    }

    /* the program must not see a change of its pixel store modes */
    glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
    glPixelStorei(GL_PACK_SWAP_BYTES, GL_FALSE);
    glPixelStorei(GL_PACK_LSB_FIRST, GL_FALSE);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glPixelStorei(GL_PACK_SKIP_ROWS, 0);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    if (gl.BindBuffer) {
        gl.GetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &packBuffer);
        if (packBuffer) {
            gl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        }
    }
    gl.BindFramebuffer(gl.readTarget ? GL_READ_FRAMEBUFFER : GL_FRAMEBUFFER,
                       b->fbo);
    gl.ReadBuffer(GL_COLOR_ATTACHMENT0);
    /* a 32 bit number 0xAARRGGBB for each pixel: the format of the X
       screen, for the two byte orders */
    glReadPixels(x, y, w, h, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, pixels);
    if (packBuffer) {
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER, packBuffer);
    }
    glPopClientAttrib();
    bindState(ctx);

    /* OpenGL has the bottom row first, X has the top row first */
    for (row = 0; row < h / 2; row++) {
        uint32_t *a = pixels + (size_t) row * w;
        uint32_t *z = pixels + (size_t) (h - 1 - row) * w;
        int i;

        for (i = 0; i < w; i++) {
            uint32_t t = a[i];

            a[i] = z[i];
            z[i] = t;
        }
    }

    gc = GetScratchGC(pDraw->depth, pDraw->pScreen);
    if (!gc) {
        return;
    }
    ValidateGC(pDraw, gc);
    gc->ops->PutImage(pDraw, gc, pDraw->depth, x, b->height - (y + h), w, h,
                      0, ZPixmap, (char *) pixels);
    FreeScratchGC(gc);
}

/* The program drew to the front buffer: show it. */
static void frontOut(void)
{
    SdlGlxContext *ctx = current;
    SdlGlxBuffer *b;

    if (!ctx || !ctx->cur || !ctx->cur->draw) {
        return;
    }
    b = ctx->cur;
    switch (b->draw->base.type) {
    case GLX_DRAWABLE_WINDOW:
        if (ctx->userDrawFbo || !isFront(ctx->drawBuf)) {
            return;
        }
        break;
    case GLX_DRAWABLE_PIXMAP:
        break;                  /* a pixmap has no swap */
    default:
        return;                 /* a pbuffer is not an X picture */
    }
    copyOut(ctx, b, 0, 0, b->width, b->height);
}

/* ---- OpenGL functions that this file defines again ---- */

/*
 * The GLX code calls these functions by their name. The definitions here
 * replace the functions of the OpenGL library for the X server only; the
 * functions of the library are in "gl", found by their address.
 */

void glDrawBuffer(GLenum mode)
{
    SdlGlxContext *ctx = current;

    if (!gl.ready) {
        return;
    }
    if (!ctx || !ctx->cur || ctx->userDrawFbo) {
        gl.DrawBuffer(mode);
        return;
    }
    if (mapBuffer(mode) != mode || mode == GL_NONE) {
        if (mode == GL_BACK && !ctx->base.config->doubleBufferMode) {
            gl.DrawBuffer(GL_BACK);     /* makes the correct OpenGL error */
            return;
        }
        ctx->drawBuf = mode;
    }
    gl.DrawBuffer(mapBuffer(mode));
}

void glReadBuffer(GLenum mode)
{
    SdlGlxContext *ctx = current;

    if (!gl.ready) {
        return;
    }
    if (!ctx || !ctx->cur || ctx->userReadFbo) {
        gl.ReadBuffer(mode);
        return;
    }
    if (mapBuffer(mode) != mode || mode == GL_NONE) {
        if (mode == GL_BACK && !ctx->base.config->doubleBufferMode) {
            gl.ReadBuffer(GL_BACK);
            return;
        }
        ctx->readBuf = mode;
    }
    gl.ReadBuffer(mapBuffer(mode));
}

void glFlush(void)
{
    if (!gl.ready) {
        return;
    }
    gl.Flush();
    frontOut();
}

void glFinish(void)
{
    if (!gl.ready) {
        return;
    }
    gl.Finish();
    frontOut();
}

void glViewport(GLint x, GLint y, GLsizei width, GLsizei height)
{
    if (!gl.ready) {
        return;
    }
    /* a program sets the viewport after its window got a new size */
    if (current) {
        bufferCheckSize(current);
    }
    gl.Viewport(x, y, width, height);
}

/* The values that are different because of the framebuffer object. */
static Bool fakeGet(GLenum pname, GLint *value)
{
    SdlGlxContext *ctx = current;

    if (!ctx || !ctx->cur) {
        return FALSE;
    }
    switch (pname) {
    case GL_DRAW_BUFFER:
    case GL_DRAW_BUFFER0:
        if (ctx->userDrawFbo) {
            return FALSE;
        }
        *value = ctx->drawBuf;
        return TRUE;
    case GL_READ_BUFFER:
        if (ctx->userReadFbo) {
            return FALSE;
        }
        *value = ctx->readBuf;
        return TRUE;
    case GL_DOUBLEBUFFER:
        if (ctx->userDrawFbo) {
            return FALSE;
        }
        *value = ctx->base.config->doubleBufferMode ? 1 : 0;
        return TRUE;
    case GL_DRAW_FRAMEBUFFER_BINDING:   /* = GL_FRAMEBUFFER_BINDING */
        *value = ctx->userDrawFbo;
        return TRUE;
    case GL_READ_FRAMEBUFFER_BINDING:
        *value = ctx->userReadFbo;
        return TRUE;
    default:
        return FALSE;
    }
}

void glGetIntegerv(GLenum pname, GLint *params)
{
    GLint v;

    if (!gl.ready) {
        return;
    }
    if (fakeGet(pname, &v)) {
        *params = v;
    }
    else {
        gl.GetIntegerv(pname, params);
    }
}

void glGetBooleanv(GLenum pname, GLboolean *params)
{
    GLint v;

    if (!gl.ready) {
        return;
    }
    if (fakeGet(pname, &v)) {
        *params = v ? GL_TRUE : GL_FALSE;
    }
    else {
        gl.GetBooleanv(pname, params);
    }
}

void glGetFloatv(GLenum pname, GLfloat *params)
{
    GLint v;

    if (!gl.ready) {
        return;
    }
    if (fakeGet(pname, &v)) {
        *params = (GLfloat) v;
    }
    else {
        gl.GetFloatv(pname, params);
    }
}

void glGetDoublev(GLenum pname, GLdouble *params)
{
    GLint v;

    if (!gl.ready) {
        return;
    }
    if (fakeGet(pname, &v)) {
        *params = (GLdouble) v;
    }
    else {
        gl.GetDoublev(pname, params);
    }
}

/* ---- framebuffer functions that the GLX code gets by address ---- */

static void sdlGlxBindFramebuffer(GLenum target, GLuint framebuffer)
{
    SdlGlxContext *ctx = current;

    if (!ctx) {
        gl.BindFramebuffer(target, framebuffer);
        return;
    }
    switch (target) {
    case GL_FRAMEBUFFER:
        ctx->userDrawFbo = ctx->userReadFbo = framebuffer;
        break;
    case GL_DRAW_FRAMEBUFFER:
        ctx->userDrawFbo = framebuffer;
        break;
    case GL_READ_FRAMEBUFFER:
        ctx->userReadFbo = framebuffer;
        break;
    default:
        gl.BindFramebuffer(target, framebuffer);    /* an OpenGL error */
        return;
    }
    /* framebuffer 0 is the window: its buffers are a framebuffer object */
    if (framebuffer) {
        gl.BindFramebuffer(target, framebuffer);
    }
    else {
        bindState(ctx);
    }
}

static void sdlGlxDeleteFramebuffers(GLsizei n, const GLuint *framebuffers)
{
    SdlGlxContext *ctx = current;
    GLsizei i;

    gl.DeleteFramebuffers(n, framebuffers);
    if (!ctx || n <= 0 || !framebuffers) {
        return;
    }
    /* OpenGL binds the window again when a bound object is deleted */
    for (i = 0; i < n; i++) {
        if (!framebuffers[i]) {
            continue;
        }
        if (ctx->userDrawFbo == framebuffers[i]) {
            ctx->userDrawFbo = 0;
        }
        if (ctx->userReadFbo == framebuffers[i]) {
            ctx->userReadFbo = 0;
        }
    }
    bindState(ctx);
}

static void sdlGlxDrawBuffers(GLsizei n, const GLenum *bufs)
{
    SdlGlxContext *ctx = current;
    GLenum mapped[16];
    GLsizei i;

    if (!gl.DrawBuffers) {
        return;
    }
    if (!ctx || !ctx->cur || ctx->userDrawFbo || n < 1 || n > 16 || !bufs) {
        gl.DrawBuffers(n, bufs);
        return;
    }
    for (i = 0; i < n; i++) {
        mapped[i] = mapBuffer(bufs[i]);
    }
    if (mapBuffer(bufs[0]) != bufs[0] || bufs[0] == GL_NONE) {
        ctx->drawBuf = bufs[0];
    }
    gl.DrawBuffers(n, mapped);
}

static glx_func_ptr sdlGlxGetProc(const char *name)
{
    if (!strcmp(name, "glBindFramebuffer") ||
        !strcmp(name, "glBindFramebufferEXT")) {
        return (glx_func_ptr) sdlGlxBindFramebuffer;
    }
    if (!strcmp(name, "glDeleteFramebuffers") ||
        !strcmp(name, "glDeleteFramebuffersEXT")) {
        return (glx_func_ptr) sdlGlxDeleteFramebuffers;
    }
    if (!strcmp(name, "glDrawBuffers") || !strcmp(name, "glDrawBuffersARB")) {
        return (glx_func_ptr) sdlGlxDrawBuffers;
    }
    return (glx_func_ptr) sdlHostGlProc(name);
}

/* ---- contexts ---- */

static void makeHostCurrent(SdlGlxContext *ctx)
{
    sdlHostGlMakeCurrent(ctx ? ctx->host : NULL);
    current = ctx;
}

static int sdlGlxContextMakeCurrent(__GLXcontext *base)
{
    SdlGlxContext *ctx = (SdlGlxContext *) base;

    if (base->drawPriv != base->readPriv) {
        LogMessageVerb(X_WARNING, 0, "Xsdl: GLX: a drawable to read from "
                       "that is not the drawable to draw to is not possible\n");
        return GL_FALSE;
    }
    if (!sdlHostGlMakeCurrent(ctx->host)) {
        current = NULL;
        return GL_FALSE;
    }
    current = ctx;
    buffersReap(ctx);
    if (!base->drawPriv) {
        ctx->cur = NULL;
        bindState(ctx);
        return GL_TRUE;
    }
    return bufferAttach(ctx, (SdlGlxDrawable *) base->drawPriv);
}

static int sdlGlxContextLoseCurrent(__GLXcontext *base)
{
    if (current == (SdlGlxContext *) base) {
        makeHostCurrent(NULL);
    }
    return GL_TRUE;
}

static int sdlGlxContextCopy(__GLXcontext *dst, __GLXcontext *src,
                             unsigned long mask)
{
    return GL_FALSE;            /* SDL has no function for this */
}

static void sdlGlxContextDestroy(__GLXcontext *base)
{
    SdlGlxContext *ctx = (SdlGlxContext *) base;
    SdlGlxContext *prev = current == ctx ? NULL : current;
    SdlGlxContext **p;
    SdlGlxDrawable *d;

    /* renderbuffers can be shared with other contexts: delete them here */
    if (sdlHostGlMakeCurrent(ctx->host)) {
        while (ctx->buffers) {
            SdlGlxBuffer *b = ctx->buffers;

            ctx->buffers = b->next;
            bufferDelete(b);
        }
    }
    while (ctx->buffers) {
        SdlGlxBuffer *b = ctx->buffers;

        ctx->buffers = b->next;
        free(b);
    }
    makeHostCurrent(prev);
    sdlHostGlContextDestroy(ctx->host);

    for (d = drawables; d; d = d->next) {
        if (d->context == ctx) {
            d->context = NULL;
        }
    }
    for (p = &contexts; *p; p = &(*p)->next) {
        if (*p == ctx) {
            *p = ctx->next;
            break;
        }
    }
    free(ctx);
}

static __GLXcontext *sdlGlxCreateContext(__GLXscreen *screen,
                                         __GLXconfig *conf,
                                         __GLXcontext *shareContext,
                                         unsigned num_attribs,
                                         const uint32_t *attribs, int *error)
{
    SdlGlxContext *share = (SdlGlxContext *) shareContext;
    SdlGlxContext *ctx = calloc(1, sizeof(*ctx));

    if (!ctx) {
        return NULL;
    }
    ctx->host = sdlHostGlContextCreate(share ? share->host : NULL);
    if (!ctx->host) {
        free(ctx);
        return NULL;
    }
    ctx->base.pGlxScreen = screen;
    ctx->base.config = conf;
    ctx->base.destroy = sdlGlxContextDestroy;
    ctx->base.makeCurrent = sdlGlxContextMakeCurrent;
    ctx->base.loseCurrent = sdlGlxContextLoseCurrent;
    ctx->base.copy = sdlGlxContextCopy;
    ctx->drawBuf = ctx->readBuf = conf->doubleBufferMode ? GL_BACK : GL_FRONT;
    ctx->next = contexts;
    contexts = ctx;
    return &ctx->base;
}

/* ---- drawables ---- */

/* The context that has the picture of the drawable, made current. */
static SdlGlxBuffer *drawableBuffer(SdlGlxDrawable *draw,
                                    SdlGlxContext **ctxOut)
{
    SdlGlxContext *ctx = draw->context;
    SdlGlxBuffer *b;

    if (current && current->cur && current->cur->draw == draw) {
        ctx = current;
    }
    if (!ctx) {
        return NULL;
    }
    for (b = ctx->buffers; b; b = b->next) {
        if (b->draw == draw && b->fbo) {
            break;
        }
    }
    if (!b) {
        return NULL;
    }
    if (ctx != current && !sdlHostGlMakeCurrent(ctx->host)) {
        sdlHostGlMakeCurrent(current ? current->host : NULL);
        return NULL;
    }
    *ctxOut = ctx;
    return b;
}

static void drawableCopy(SdlGlxDrawable *draw, Bool all, int x, int y, int w,
                         int h)
{
    SdlGlxContext *ctx = NULL;
    SdlGlxBuffer *b = drawableBuffer(draw, &ctx);

    if (!b) {
        return;
    }
    if (all) {
        copyOut(ctx, b, 0, 0, b->width, b->height);
    }
    else {
        copyOut(ctx, b, x, y, w, h);
    }
    if (ctx != current) {
        sdlHostGlMakeCurrent(current ? current->host : NULL);
    }
    else {
        bufferCheckSize(ctx);
    }
}

static GLboolean sdlGlxDrawableSwapBuffers(ClientPtr client,
                                           __GLXdrawable *base)
{
    drawableCopy((SdlGlxDrawable *) base, TRUE, 0, 0, 0, 0);
    return GL_TRUE;
}

static void sdlGlxDrawableCopySubBuffer(__GLXdrawable *base, int x, int y,
                                        int w, int h)
{
    drawableCopy((SdlGlxDrawable *) base, FALSE, x, y, w, h);
}

static void sdlGlxDrawableDestroy(__GLXdrawable *base)
{
    SdlGlxDrawable *draw = (SdlGlxDrawable *) base;
    SdlGlxDrawable **p;
    SdlGlxContext *ctx;
    SdlGlxBuffer *b;

    /* the OpenGL objects go when their context is current the next time */
    for (ctx = contexts; ctx; ctx = ctx->next) {
        for (b = ctx->buffers; b; b = b->next) {
            if (b->draw == draw) {
                b->draw = NULL;
                if (ctx->cur == b) {
                    ctx->cur = NULL;
                }
            }
        }
    }
    for (p = &drawables; *p; p = &(*p)->next) {
        if (*p == draw) {
            *p = draw->next;
            break;
        }
    }
    free(draw);
}

static __GLXdrawable *sdlGlxCreateDrawable(ClientPtr client,
                                           __GLXscreen *screen,
                                           DrawablePtr pDraw, XID drawId,
                                           int type, XID glxDrawId,
                                           __GLXconfig *conf)
{
    SdlGlxDrawable *draw = calloc(1, sizeof(*draw));

    if (!draw) {
        return NULL;
    }
    if (!__glXDrawableInit(&draw->base, screen, pDraw, type, glxDrawId,
                           conf)) {
        free(draw);
        return NULL;
    }
    draw->base.destroy = sdlGlxDrawableDestroy;
    draw->base.swapBuffers = sdlGlxDrawableSwapBuffers;
    draw->base.copySubBuffer = sdlGlxDrawableCopySubBuffer;
    draw->next = drawables;
    drawables = draw;
    return &draw->base;
}

/* ---- the screen ---- */

static void *proc2(const char *name, const char *nameExt)
{
    void *p = sdlHostGlProc(name);

    return p || !nameExt ? p : sdlHostGlProc(nameExt);
}

/* Get the addresses of the OpenGL functions. A context is current. */
static Bool glResolve(void)
{
    memset(&gl, 0, sizeof(gl));
    gl.DrawBuffer = sdlHostGlProc("glDrawBuffer");
    gl.ReadBuffer = sdlHostGlProc("glReadBuffer");
    gl.Flush = sdlHostGlProc("glFlush");
    gl.Finish = sdlHostGlProc("glFinish");
    gl.Viewport = sdlHostGlProc("glViewport");
    gl.GetIntegerv = sdlHostGlProc("glGetIntegerv");
    gl.GetBooleanv = sdlHostGlProc("glGetBooleanv");
    gl.GetFloatv = sdlHostGlProc("glGetFloatv");
    gl.GetDoublev = sdlHostGlProc("glGetDoublev");
    gl.GenFramebuffers = proc2("glGenFramebuffers", "glGenFramebuffersEXT");
    gl.DeleteFramebuffers =
        proc2("glDeleteFramebuffers", "glDeleteFramebuffersEXT");
    gl.BindFramebuffer = proc2("glBindFramebuffer", "glBindFramebufferEXT");
    gl.CheckFramebufferStatus =
        proc2("glCheckFramebufferStatus", "glCheckFramebufferStatusEXT");
    gl.FramebufferRenderbuffer =
        proc2("glFramebufferRenderbuffer", "glFramebufferRenderbufferEXT");
    gl.GenRenderbuffers = proc2("glGenRenderbuffers", "glGenRenderbuffersEXT");
    gl.DeleteRenderbuffers =
        proc2("glDeleteRenderbuffers", "glDeleteRenderbuffersEXT");
    gl.BindRenderbuffer = proc2("glBindRenderbuffer", "glBindRenderbufferEXT");
    gl.RenderbufferStorage =
        proc2("glRenderbufferStorage", "glRenderbufferStorageEXT");
    gl.DrawBuffers = proc2("glDrawBuffers", "glDrawBuffersARB");
    gl.BindBuffer = proc2("glBindBuffer", "glBindBufferARB");
    gl.readTarget = proc2("glBlitFramebuffer", "glBlitFramebufferEXT") != NULL;

    if (!gl.DrawBuffer || !gl.ReadBuffer || !gl.Flush || !gl.Finish ||
        !gl.Viewport || !gl.GetIntegerv || !gl.GetBooleanv || !gl.GetFloatv ||
        !gl.GetDoublev) {
        LogMessageVerb(X_ERROR, 0,
                       "Xsdl: GLX: SDL does not give the OpenGL functions\n");
        return FALSE;
    }
    /* SDL must give the functions of the OpenGL library, not the functions
       with the same names in this file: those would call themselves */
    if (gl.DrawBuffer == glDrawBuffer || gl.ReadBuffer == glReadBuffer ||
        gl.Flush == glFlush || gl.Finish == glFinish ||
        gl.Viewport == glViewport || gl.GetIntegerv == glGetIntegerv ||
        gl.GetBooleanv == glGetBooleanv || gl.GetFloatv == glGetFloatv ||
        gl.GetDoublev == glGetDoublev) {
        LogMessageVerb(X_ERROR, 0, "Xsdl: GLX: cannot find the OpenGL "
                       "functions of the library\n");
        return FALSE;
    }
    if (!gl.GenFramebuffers || !gl.DeleteFramebuffers || !gl.BindFramebuffer ||
        !gl.CheckFramebufferStatus || !gl.FramebufferRenderbuffer ||
        !gl.GenRenderbuffers || !gl.DeleteRenderbuffers ||
        !gl.BindRenderbuffer || !gl.RenderbufferStorage) {
        LogMessageVerb(X_ERROR, 0, "Xsdl: GLX: the graphics card has no "
                       "framebuffer objects\n");
        return FALSE;
    }
    gl.ready = TRUE;
    return TRUE;
}

/* The list of the picture formats that a program can select. */
static __GLXconfig *configsCreate(VisualPtr visual, int *count)
{
    __GLXconfig *first = NULL, **tail = &first;
    int dbl, depth, alpha;

    *count = 0;
    for (dbl = 1; dbl >= 0; dbl--) {
        for (depth = 1; depth >= 0; depth--) {
            for (alpha = 0; alpha <= 1; alpha++) {
                __GLXconfig *c = calloc(1, sizeof(*c));

                if (!c) {
                    return first;
                }
                c->doubleBufferMode = dbl;
                c->redBits = c->greenBits = c->blueBits = 8;
                c->alphaBits = alpha ? 8 : 0;
                c->redMask = visual->redMask;
                c->greenMask = visual->greenMask;
                c->blueMask = visual->blueMask;
                c->alphaMask = alpha ? 0xff000000 : 0;
                c->rgbBits = 24 + c->alphaBits;
                c->depthBits = depth ? 24 : 0;
                c->stencilBits = depth ? 8 : 0;
                c->visualID = -1;
                c->visualType = GLX_TRUE_COLOR;
                c->visualRating = GLX_NONE;
                c->transparentPixel = GLX_NONE;
                c->transparentRed = c->transparentGreen = GLX_NONE;
                c->transparentBlue = c->transparentAlpha = GLX_NONE;
                c->transparentIndex = GLX_NONE;
                c->drawableType =
                    GLX_WINDOW_BIT | GLX_PIXMAP_BIT | GLX_PBUFFER_BIT;
                c->renderType = GLX_RGBA_BIT;
                c->fbconfigID = -1;
                c->maxPbufferWidth = 8192;
                c->maxPbufferHeight = 8192;
                c->swapMethod = GLX_SWAP_UNDEFINED_OML;
                /* The same values as the software OpenGL of Mesa. A Mesa
                   program then finds its formats in this list and can
                   draw by itself (direct rendering in software) when it
                   does not want indirect rendering. The extension
                   GLX_EXT_texture_from_pixmap stays off. */
                c->bindToTextureRgb = GL_TRUE;
                c->bindToTextureRgba = GL_TRUE;
                c->bindToMipmapTexture = GL_FALSE;
                c->bindToTextureTargets = GLX_TEXTURE_1D_BIT_EXT |
                    GLX_TEXTURE_2D_BIT_EXT | GLX_TEXTURE_RECTANGLE_BIT_EXT;
                c->yInverted = GL_TRUE;
                *tail = c;
                tail = &c->next;
                (*count)++;
            }
        }
    }
    return first;
}

static void sdlGlxScreenDestroy(__GLXscreen *screen)
{
    __glXScreenDestroy(screen);
    free(screen);
    free(pixels);
    pixels = NULL;
    pixelsSize = 0;
    current = NULL;
    gl.ready = FALSE;
    sdlHostGlFini();
}

static __GLXscreen *sdlGlxScreenProbe(ScreenPtr pScreen)
{
    VisualPtr visual = NULL;
    __GLXscreen *screen;
    void *test;
    char version[64] = "", renderer[128] = "";
    const char *s;
    Bool ok;
    int i;

    for (i = 0; i < pScreen->numVisuals; i++) {
        if (pScreen->visuals[i].vid == pScreen->rootVisual) {
            visual = &pScreen->visuals[i];
        }
    }
    if (!visual || visual->class != TrueColor || visual->nplanes != 24 ||
        pScreen->rootDepth != 24) {
        LogMessageVerb(X_INFO, 1, "Xsdl: no GLX: it needs a screen with "
                       "24 bit colour (-geometry WxHx24)\n");
        return NULL;
    }
    if (!sdlHostGlInit()) {
        LogMessageVerb(X_INFO, 1, "Xsdl: no GLX: SDL gives no OpenGL here "
                       "(or the server has no window)\n");
        return NULL;
    }
    test = sdlHostGlContextCreate(NULL);
    if (!test || !sdlHostGlMakeCurrent(test)) {
        sdlHostGlContextDestroy(test);
        sdlHostGlFini();
        return NULL;
    }
    ok = glResolve();
    if (ok) {
        if ((s = (const char *) glGetString(GL_VERSION))) {
            snprintf(version, sizeof(version), "%s", s);
        }
        if ((s = (const char *) glGetString(GL_RENDERER))) {
            snprintf(renderer, sizeof(renderer), "%s", s);
        }
    }
    sdlHostGlMakeCurrent(NULL);
    sdlHostGlContextDestroy(test);
    if (!ok) {
        gl.ready = FALSE;
        sdlHostGlFini();
        return NULL;
    }

    screen = calloc(1, sizeof(*screen));
    if (!screen) {
        sdlHostGlFini();
        return NULL;
    }
    screen->destroy = sdlGlxScreenDestroy;
    screen->createContext = sdlGlxCreateContext;
    screen->createDrawable = sdlGlxCreateDrawable;
    screen->swapInterval = NULL;
    screen->pScreen = pScreen;
    screen->fbconfigs = configsCreate(visual, &screen->numFBConfigs);

    __glXInitExtensionEnableBits(screen->glx_enable_bits);
    __glXEnableExtension(screen->glx_enable_bits, "GLX_MESA_copy_sub_buffer");
    __glXsetGetProcAddress(sdlGlxGetProc);
    __glXScreenInit(screen, pScreen);

    LogMessageVerb(X_INFO, 0, "Xsdl: GLX draws with OpenGL %s (%s)\n",
                   version, renderer);
    return screen;
}

static __GLXprovider sdlGlxProvider = {
    sdlGlxScreenProbe,
    "SDL OpenGL",
    NULL
};

void sdlGlxInit(void)
{
    static Bool pushed;

    if (!pushed) {
        GlxPushProvider(&sdlGlxProvider);
        pushed = TRUE;
    }
}
