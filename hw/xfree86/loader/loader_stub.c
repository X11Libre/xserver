/*
 * Copyright 2026 XLibre Project
 *
 * Permission to use, copy, modify, distribute, and sell this software and its
 * documentation for any purpose is hereby granted without fee, provided that
 * the above copyright notice appear in all copies and that both that
 * copyright notice and this permission notice appear in supporting
 * documentation, and that the name of the copyright holder(s) not be used in
 * advertising or publicity pertaining to distribution of the software without
 * specific, written prior authorization.  Metro Link, Inc. makes no
 * representations about the suitability of this software for any purpose.
 *  It is provided "as is" without express or implied warranty.
 *
 * METRO LINK, INC. DISCLAIMS ALL WARRANTIES WITH REGARD TO THIS SOFTWARE,
 * INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS, IN NO
 * EVENT SHALL METRO LINK, INC. BE LIABLE FOR ANY SPECIAL, INDIRECT OR
 * CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM THE USE OR
 * PERFORMANCE OF THIS SOFTWARE.
 */

#include <xorg-config.h>

#include "os.h"
#include "loader.h"
#include "loaderProcs.h"

void
LoaderInit(void)
{
    LogMessageVerb(X_INFO, 2, "Loader: stub implementation (no dynamic loading)\n");
    LoaderInitPath();
}

void
LoaderClose(void)
{
    LoaderClosePath();
}

void *
LoaderOpen(const char *module, int *errmaj)
{
    (void)module;
    LogMessage(X_WARNING, "LoaderOpen: dynamic loading not supported on this platform\n");
    if (errmaj)
        *errmaj = LDR_NOLOAD;
    return NULL;
}

void *
LoaderSymbol(const char *name)
{
    (void)name;
    return NULL;
}

void *
LoaderSymbolFromModule(void *handle, const char *name)
{
    (void)handle;
    (void)name;
    return NULL;
}

LoaderUnloadResult
LoaderUnload(const char *name, void *handle, const XF86ModuleVersionInfo *version_info)
{
    (void)name;
    (void)handle;
    (void)version_info;
    return LOADER_UNLOAD_SUCCESS;  // no actual dlclose on stub platforms
}

Bool LoaderIgnoreAbi = FALSE;
Bool is_nvidia_proprietary = FALSE;

void
LoaderSetIgnoreAbi(void)
{
    LoaderIgnoreAbi = TRUE;
}

Bool
LoaderShouldIgnoreABI(void)
{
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

void
LoaderInitPath(void)
{
    /* Stub: no path initialization on stub platforms */
}

void
LoaderClosePath(void)
{
    /* Stub: no path cleanup on stub platforms */
}
