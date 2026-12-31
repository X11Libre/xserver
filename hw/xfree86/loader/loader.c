/*
 * Copyright 1995-1998 by Metro Link, Inc.
 *
 * Permission to use, copy, modify, distribute, and sell this software and its
 * documentation for any purpose is hereby granted without fee, provided that
 * the above copyright notice appear in all copies and that both that
 * copyright notice and this permission notice appear in supporting
 * documentation, and that the name of Metro Link, Inc. not be used in
 * advertising or publicity pertaining to distribution of the software without
 * specific, written prior permission.  Metro Link, Inc. makes no
 * representations about the suitability of this software for any purpose.
 *  It is provided "as is" without express or implied warranty.
 *
 * METRO LINK, INC. DISCLAIMS ALL WARRANTIES WITH REGARD TO THIS SOFTWARE,
 * INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS, IN NO
 * EVENT SHALL METRO LINK, INC. BE LIABLE FOR ANY SPECIAL, INDIRECT OR
 * CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE,
 * DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER
 * TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR
 * PERFORMANCE OF THIS SOFTWARE.
 */
/*
 * Copyright (c) 1997-2003 by The XFree86 Project, Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS,
 * FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE COPYRIGHT HOLDER(S) OR AUTHOR(S) BE LIABLE FOR ANY CLAIM, DAMAGES OR
 * OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 * ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 *
 * Except as contained in this notice, the name of the copyright holder(s)
 * and author(s) shall not be used in advertising or otherwise to promote
 * the sale, use or other dealings in this Software without prior written
 * authorization from the copyright holder(s) and author(s).
 */
#include <xorg-config.h>

#include <string.h>
#include "os.h"
#include "loader.h"
#include "loaderProcs.h"

static int loader_unload_call_count = 0;
static int loader_test_fail_unload_count = 0;

int
LoaderTestGetUnloadCount(void)
{
    return loader_unload_call_count;
}

void
LoaderTestResetUnloadCount(void)
{
    loader_unload_call_count = 0;
    loader_test_fail_unload_count = 0;
}

void
LoaderTestIncrementUnloadCount(void)
{
    loader_unload_call_count++;
}

void
LoaderTestFailNextUnload(void)
{
    loader_test_fail_unload_count++;
}

#ifdef HAVE_DLFCN_H

#include <dlfcn.h>
#include <X11/Xos.h>

#else
/* Platforms without dlopen: provide stubs instead of #error */
#define RTLD_LAZY 0
#define RTLD_GLOBAL 0
#define RTLD_DEFAULT ((void *)0)
#endif

#ifndef XORG_NO_SDKSYMS
extern void *xorg_symbols[];
#endif

void
LoaderInit(void)
{
#ifndef XORG_NO_SDKSYMS
    LogMessageVerb(X_INFO, 2, "Loader magic: %p\n", (void *) xorg_symbols);
#endif
    LogMessageVerb(X_INFO, 2, "Module ABI versions:\n");
    LogMessageVerb(X_NONE, 2, "\t%s: %d.%d\n", ABI_CLASS_ANSIC,
                   GET_ABI_MAJOR(LoaderVersionInfo.ansicVersion),
                   GET_ABI_MINOR(LoaderVersionInfo.ansicVersion));
    LogMessageVerb(X_NONE, 2, "\t%s: %d.%d\n", ABI_CLASS_VIDEODRV,
                   GET_ABI_MAJOR(LoaderVersionInfo.videodrvVersion),
                   GET_ABI_MINOR(LoaderVersionInfo.videodrvVersion));
    LogMessageVerb(X_NONE, 2, "\t%s : %d.%d\n", ABI_CLASS_XINPUT,
                   GET_ABI_MAJOR(LoaderVersionInfo.xinputVersion),
                   GET_ABI_MINOR(LoaderVersionInfo.xinputVersion));
    LogMessageVerb(X_NONE, 2, "\t%s : %d.%d\n", ABI_CLASS_EXTENSION,
                   GET_ABI_MAJOR(LoaderVersionInfo.extensionVersion),
                   GET_ABI_MINOR(LoaderVersionInfo.extensionVersion));

    LoaderInitPath();
}

void
LoaderClose(void)
{
    LoaderClosePath();
}

/* Public Interface to the loader. */

void *
LoaderOpen(const char *module, int *errmaj)
{
    void *ret;

#if defined(DEBUG)
    ErrorF("LoaderOpen(%s)\n", module);
#endif

    LogMessage(X_INFO, "Loading %s\n", module);

#ifdef HAVE_DLFCN_H
    if (!(ret = dlopen(module, RTLD_LAZY | RTLD_GLOBAL))) {
        LogMessage(X_ERROR, "Failed to load %s: %s\n", module, dlerror());
        if (errmaj)
            *errmaj = LDR_NOLOAD;
        return NULL;
    }
#else
    LogMessage(X_ERROR, "Failed to load %s: dynamic loading not supported\n", module);
    if (errmaj)
        *errmaj = LDR_NOLOAD;
    return NULL;
#endif

    return ret;
}

void *
LoaderSymbol(const char *name)
{
    static void *global_scope = NULL;
    void *p;

#ifdef HAVE_DLFCN_H
    p = dlsym(RTLD_DEFAULT, name);
    if (p != NULL)
        return p;

    if (!global_scope)
        global_scope = dlopen(NULL, RTLD_LAZY | RTLD_GLOBAL);

    if (global_scope)
        return dlsym(global_scope, name);
#else
    (void)name;
    (void)global_scope;
#endif

    return NULL;
}

void *
LoaderSymbolFromModule(void *handle, const char *name)
{
    ModuleDescPtr mod = handle;
#ifdef HAVE_DLFCN_H
    return dlsym(mod->owner->handle, name);
#else
    (void)mod;
    (void)name;
    return NULL;
#endif
}

/* Result-bearing LoaderUnload for Stage 2 normative addendum compliance.
 * Returns LOADER_UNLOAD_SUCCESS on successful dlclose, or an error code
 * on failure. On failure, the caller must retain the owner record and
 * retry using the same owner reference. */
LoaderUnloadResult
LoaderUnload(const char *name, void *handle, const XF86ModuleVersionInfo *version_info)
{
    int dlclose_result;

    (void)version_info;

    LogMessageVerb(X_INFO, 1, "Unloading %s\n", name);

    loader_unload_call_count++;
    if (loader_test_fail_unload_count > 0) {
        loader_test_fail_unload_count--;
        return LOADER_UNLOAD_DLCLOSE_FAILED;
    }

#ifdef HAVE_DLFCN_H
    if (handle) {
        dlclose_result = dlclose(handle);
        if (dlclose_result != 0) {
            LogMessage(X_WARNING, "dlclose failed for %s: %s\n", name, dlerror());
            return LOADER_UNLOAD_DLCLOSE_FAILED;
        }
    }
    return LOADER_UNLOAD_SUCCESS;
#else
    (void)name;
    (void)handle;
    return LOADER_UNLOAD_SUCCESS;  // stub: no actual dlclose
#endif
}

Bool LoaderIgnoreAbi = FALSE;
Bool is_nvidia_proprietary = FALSE;

void
LoaderSetIgnoreAbi(void)
{
    /* Only used to keep consistency with the loader api */
    /* This really doesn't have to be a proc */
    LoaderIgnoreAbi = TRUE;
}

Bool
LoaderShouldIgnoreABI(void)
{
    /* The nvidia proprietary DDX driver calls this deprecated function */
    return is_nvidia_proprietary || LoaderIgnoreAbi;
}

int
LoaderGetABIVersion(const char *abiclass)
{
    struct {
        const char *name;
        int version;
    } classes[] = {
        {ABI_CLASS_ANSIC, LoaderVersionInfo.ansicVersion},
        /*
         * XXX This is a hack. XXX
         *
         * The 470 nvidia driver only knows about an older abi
         * where struct _Screen has an extra field.
         *
         * The modern nvidia drivers (e.g. 570) know about both
         * abi's, and have different code paths for supporting
         * both abi's.
         *
         * The modern nvidia drivers use this function to determine
         * what video abi the X server uses, so it knows whether or
         * not to use the newer abi, or the older abi, where
         * struct _Screen has an extra field.
         *
         * The X server implements the older abi for struct _Screen,
         * that the 470 driver knows, and we lie to the nvidia drivers
         * that we use that older abi for the entire X server, so that
         * modern nvidia drivers know to use the code path for supporting
         * this older abi.
         *
         * We lie to the nvidia driver and claim to have an older abi
         * so that both modern and old nvidia drivers work.
         *
         * In the future, nvidia might remove the code path for supporting
         * the old abi from it's DDX driver.
         *
         * When that happens, unless we want to add major hacks and
         * complexity to the codebase, we will no longer be able to
         * support both abi's at once.
         *
         * Therefore we have added a compile-time flag that switches
         * between abi's.
         */
        {ABI_CLASS_VIDEODRV,
#ifdef CONFIG_LEGACY_NVIDIA_PADDING
                             is_nvidia_proprietary ? ABI_NVIDIA_VERSION :
#endif
                             LoaderVersionInfo.videodrvVersion},
        {ABI_CLASS_XINPUT, LoaderVersionInfo.xinputVersion},
        {ABI_CLASS_EXTENSION, LoaderVersionInfo.extensionVersion},
        {NULL, 0}
    };
    int i;

    for (i = 0; classes[i].name; i++) {
        if (!strcmp(classes[i].name, abiclass)) {
            return classes[i].version;
        }
    }

    return 0;
}