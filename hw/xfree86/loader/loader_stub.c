/*
 * Copyright 2026 XLibre Project
 *
 * Permission to use, copy, modify, distribute, and sell this software and its
 * documentation for any purpose is hereby granted without fee, provided that
 * the above copyright notice appear in all copies and that both that
 * copyright notice and this permission notice appear in supporting
 * documentation, and that the name of the copyright holder(s) not be used in
 * advertising or publicity pertaining to distribution of the software without
 * specific, written prior permission.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE COPYRIGHT HOLDER(S) OR AUTHOR(S) BE LIABLE FOR ANY CLAIM, DAMAGES OR
 * OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 * ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

/* Loader stub for platforms without dlopen support (MinGW, Cygwin, etc.)
 * Provides no-op implementations of loader functions. */

#include <xorg-config.h>

#include "os.h"
#include "loader.h"
#include "loaderProcs.h"

/* Compiled-in version information */
const ModuleVersions LoaderVersionInfo = {
    XORG_VERSION_CURRENT,
    ABI_ANSIC_VERSION,
    ABI_VIDEODRV_VERSION,
    ABI_XINPUT_VERSION,
    ABI_EXTENSION_VERSION,
};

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

ModuleUnpinResult
ModulePin(ModuleDescPtr mod)
{
    (void)mod;
    return MODULE_UNPIN_OK;  // stub: no actual pinning on stub platforms
}

ModuleUnpinResult
ModuleUnpin(ModuleDescPtr mod)
{
    (void)mod;
    return MODULE_UNPIN_OK;  // stub: no actual unpinning on stub platforms
}

ModuleUnpinResult
ModuleOwnerPin(ModuleOwnerPtr owner)
{
    (void)owner;
    return MODULE_UNPIN_OK;  // stub: no actual pinning on stub platforms
}

ModuleUnpinResult
ModuleOwnerUnpin(ModuleOwnerPtr owner)
{
    (void)owner;
    return MODULE_UNPIN_OK;  // stub: no actual unpinning on stub platforms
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
