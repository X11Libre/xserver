/* SPDX-License-Identifier: MIT */

/* Test relies on assert() */
#undef NDEBUG

#include <dix-config.h>

#include <assert.h>
#include <stddef.h>

#include "include/dix.h"
#include "include/dixstruct.h"
#include "Xext/glx/glxserver.h"
#include "Xext/glx/glxext.h"
#include "Xext/glx/vndserver_priv.h"

#include "tests-common.h"

/*
 * These tests call xorgGlxMakeCurrent() with a context that has test
 * functions in place of a GL driver. No GLX extension and no GL library
 * is in use: the client data of GLX, the context tag and glFlush() come
 * from the functions below.
 */

#define TEST_TAG 1

static __GLXclientState glx_client;
static GlxContextTagInfo tag_info;
static int make_current_calls;
static int lose_current_calls;
static int flush_calls;

WRAP_FUNCTION(glxGetClient, __GLXclientState *, ClientPtr client)
{
    IMPLEMENT_WRAP_FUNCTION_WITH_RETURN(glxGetClient, client);
}

WRAP_FUNCTION(GlxLookupContextTag, GlxContextTagInfo *,
              ClientPtr client, GLXContextTag tag)
{
    IMPLEMENT_WRAP_FUNCTION_WITH_RETURN(GlxLookupContextTag, client, tag);
}

/* There is no GL context in the tests: only count the calls */
void __wrap_glFlush(void);

void __wrap_glFlush(void)
{
    flush_calls++;
}

static __GLXclientState *test_glxGetClient(ClientPtr client)
{
    return &glx_client;
}

static GlxContextTagInfo *test_GlxLookupContextTag(ClientPtr client,
                                                   GLXContextTag tag)
{
    if (tag == TEST_TAG) {
        return &tag_info;
    }
    return NULL;
}

static int test_make_current(__GLXcontext *context)
{
    make_current_calls++;
    return TRUE;
}

static int test_lose_current(__GLXcontext *context)
{
    lose_current_calls++;
    return TRUE;
}

/*
 * Set up an indirect context that is current for the client, as it is after
 * a MakeCurrent request with the given drawable.
 */
static void glx_setup(ClientRec *client, __GLXcontext *context,
                      __GLXdrawable *drawable)
{
    static xGLXSingleReq request;

    *client = (ClientRec) { .requestBuffer = &request };
    *context = (__GLXcontext) {
        .makeCurrent = test_make_current,
        .loseCurrent = test_lose_current,
        .currentClient = client,
        .id = 0x200001,
        .idExists = GL_TRUE,
        .isDirect = GL_FALSE,
        .renderMode = GL_RENDER,
#ifdef GLX_CONTEXT_RELEASE_BEHAVIOR_ARB
        .releaseBehavior = GLX_CONTEXT_RELEASE_BEHAVIOR_FLUSH_ARB,
#endif
        .drawPriv = drawable,
        .readPriv = drawable,
    };
    glx_client = (__GLXclientState) { .client = client };
    tag_info = (GlxContextTagInfo) {
        .tag = TEST_TAG,
        .client = client,
        .data = context,
    };

    make_current_calls = 0;
    lose_current_calls = 0;
    flush_calls = 0;
    lastGLContext = NULL;

    wrapped_glxGetClient = test_glxGetClient;
    wrapped_GlxLookupContextTag = test_GlxLookupContextTag;
}

/*
 * A client makes an indirect context current on a window, destroys the
 * window and then releases the context. When the window goes away,
 * DrawableGone() sets the drawables of the context to NULL. The release
 * must not fail with GLXBadCurrentWindow, and there is nothing to flush.
 */
static void glx_release_after_drawable_destroy(void)
{
    ClientRec client;
    __GLXcontext context;

    glx_setup(&client, &context, NULL);

    assert(xorgGlxMakeCurrent(&client, TEST_TAG, None, None, None, 0)
           == Success);
    assert(flush_calls == 0);
    assert(make_current_calls == 0);
    assert(lose_current_calls == 1);
    assert(context.currentClient == NULL);
    assert(lastGLContext == NULL);
}

/*
 * The drawable is still there: the release makes the context current and
 * flushes it, as before.
 */
static void glx_release_with_drawable_flushes(void)
{
    ClientRec client;
    __GLXcontext context;
    __GLXdrawable drawable = { 0 };

    glx_setup(&client, &context, &drawable);

    assert(xorgGlxMakeCurrent(&client, TEST_TAG, None, None, None, 0)
           == Success);
    assert(flush_calls == 1);
    /* __glXForceCurrent() binds the context again for the flush */
    assert(make_current_calls == 1);
    assert(lose_current_calls == 2);
    assert(context.drawPriv == NULL);
    assert(context.readPriv == NULL);
    assert(context.currentClient == NULL);
    assert(lastGLContext == NULL);
}

const testfunc_t *glx_test(void)
{
    static const testfunc_t testfuncs[] = {
        glx_release_after_drawable_destroy,
        glx_release_with_drawable_flushes,
        NULL,
    };
    return testfuncs;
}
