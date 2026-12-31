/* SPDX-License-Identifier: MIT */
/* Copyright 2026 Antoni Sawicki <as@tenoware.com> */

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
 * Set up an indirect context that is current for the client. A NULL draw or
 * read drawable models the state after DrawableGone() cleared that pointer.
 */
static void glx_setup(ClientRec *client, __GLXcontext *context,
                      __GLXdrawable *draw, __GLXdrawable *read)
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
        .drawPriv = draw,
        .readPriv = read,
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

static void glx_release_after_both_drawables_destroyed(void)
{
    ClientRec client;
    __GLXcontext context;

    glx_setup(&client, &context, NULL, NULL);

    assert(xorgGlxMakeCurrent(&client, TEST_TAG, None, None, None, 0)
           == Success);
    assert(flush_calls == 0);
    assert(make_current_calls == 0);
    assert(lose_current_calls == 1);
    assert(context.currentClient == NULL);
    assert(lastGLContext == NULL);
}

static void glx_release_after_draw_drawable_destroyed(void)
{
    ClientRec client;
    __GLXcontext context;
    __GLXdrawable read = { 0 };

    glx_setup(&client, &context, NULL, &read);

    assert(xorgGlxMakeCurrent(&client, TEST_TAG, None, None, None, 0)
           == Success);
    assert(flush_calls == 0);
    assert(make_current_calls == 0);
    assert(lose_current_calls == 1);
    assert(context.currentClient == NULL);
    assert(lastGLContext == NULL);
}

static void glx_release_after_read_drawable_destroyed(void)
{
    ClientRec client;
    __GLXcontext context;
    __GLXdrawable draw = { 0 };

    glx_setup(&client, &context, &draw, NULL);

    assert(xorgGlxMakeCurrent(&client, TEST_TAG, None, None, None, 0)
           == Success);
    assert(flush_calls == 0);
    assert(make_current_calls == 0);
    assert(lose_current_calls == 1);
    assert(context.currentClient == NULL);
    assert(lastGLContext == NULL);
}

static void glx_release_with_both_drawables_flushes(void)
{
    ClientRec client;
    __GLXcontext context;
    __GLXdrawable draw = { 0 };
    __GLXdrawable read = { 0 };

    glx_setup(&client, &context, &draw, &read);

    assert(xorgGlxMakeCurrent(&client, TEST_TAG, None, None, None, 0)
           == Success);
    assert(flush_calls == 1);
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
        glx_release_after_both_drawables_destroyed,
        glx_release_after_draw_drawable_destroyed,
        glx_release_after_read_drawable_destroyed,
        glx_release_with_both_drawables_flushes,
        NULL,
    };
    return testfuncs;
}
