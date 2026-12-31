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

/* Loader implementation for builds that do not include the Xorg module loader.
 * Built-in modules remain addressable through the traditional sentinel. */

#include <xorg-config.h>

#include <string.h>

#include "os.h"
#include "loader.h"
#include "loaderProcs.h"

const ModuleVersions LoaderVersionInfo = {
    XORG_VERSION_CURRENT,
    ABI_ANSIC_VERSION,
    ABI_VIDEODRV_VERSION,
    ABI_XINPUT_VERSION,
    ABI_EXTENSION_VERSION,
};

struct xorg_list moduleLoadedList;
static int loader_unload_call_count;
static int loader_test_fail_unload_count;

static const char *compiled_in_modules[] = {
    "ddc",
    "fb",
    "i2c",
    "ramdac",
    "dbe",
    "record",
    "extmod",
    "dri",
    "dri2",
#ifdef DRI3
    "dri3",
#endif
#ifdef PRESENT
    "present",
#endif
    NULL
};

void
LoaderInitLoadedModules(void)
{
    xorg_list_init(&moduleLoadedList);
}

void
LoaderInitPath(void)
{
    LoaderInitLoadedModules();
}

void
LoaderClosePath(void)
{
}

void
LoaderInit(void)
{
    LogMessageVerb(X_INFO, 2, "Loader: module loading is unavailable in this build\n");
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
    LogMessage(X_WARNING, "LoaderOpen: dynamic loading of %s is not supported\n",
               module ? module : "(null)");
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
    loader_unload_call_count++;
    if (loader_test_fail_unload_count > 0) {
        loader_test_fail_unload_count--;
        return LOADER_UNLOAD_DLCLOSE_FAILED;
    }
    return LOADER_UNLOAD_SUCCESS;
}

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

ModuleDescPtr
LoadModule(const char *module, void *options, const XF86ModReqInfo *modreq, int *errmaj)
{
    const char **name;

    (void)options;
    (void)modreq;

    if (module != NULL) {
        for (name = compiled_in_modules; *name != NULL; name++) {
            if (strcmp(module, *name) == 0)
                return (ModuleDescPtr)1;
        }
    }

    if (errmaj)
        *errmaj = module ? LDR_NOLOAD : LDR_BADUSAGE;
    LogMessage(X_WARNING, "LoadModule: dynamic loading is not supported for %s\n",
               module ? module : "(null)");
    return NULL;
}

void *
LoadSubModule(void *parent, const char *module, const char **subdirlist,
              const char **patternlist, void *options,
              const XF86ModReqInfo *modreq, int *errmaj, int *errmin)
{
    (void)parent;
    (void)subdirlist;
    (void)patternlist;

    if (module != NULL && module[0] == '/') {
        if (errmaj)
            *errmaj = LDR_BADUSAGE;
        if (errmin)
            *errmin = 0;
        return NULL;
    }

    if (errmin)
        *errmin = 0;
    return LoadModule(module, options, modreq, errmaj);
}

ModuleDescPtr
DuplicateModule(ModuleDescPtr mod, ModuleDescPtr parent)
{
    (void)parent;
    if (mod == (ModuleDescPtr)1)
        return mod;
    return NULL;
}

void
UnloadModule(ModuleDescPtr mod)
{
    (void)mod;
}

void
UnloadSubModule(ModuleDescPtr mod)
{
    (void)mod;
}

void
UnloadDriver(ModuleDescPtr mod)
{
    (void)mod;
}

void
LoaderErrorMsg(const char *name, const char *modname, int errmaj, int errmin)
{
    const char *message;

    switch (errmaj) {
    case LDR_NOERROR:
        message = "no error";
        break;
    case LDR_NOMEM:
        message = "out of memory";
        break;
    case LDR_NOENT:
        message = "module does not exist";
        break;
    case LDR_NOLOAD:
        message = "dynamic loading is not supported";
        break;
    case LDR_ONCEONLY:
        message = "already loaded";
        break;
    case LDR_MISMATCH:
        message = "module requirement mismatch";
        break;
    case LDR_BADUSAGE:
        message = "invalid argument(s) to LoadModule()";
        break;
    case LDR_INVALID:
        message = "invalid module";
        break;
    case LDR_BADOS:
        message = "module does not support this OS";
        break;
    case LDR_MODSPECIFIC:
        message = "module-specific error";
        break;
    default:
        message = "unknown loader error";
        break;
    }

    if (name)
        LogMessage(X_ERROR, "%s: Failed to load module \"%s\" (%s, %d)\n",
                   name, modname ? modname : "(null)", message, errmin);
    else
        LogMessage(X_ERROR, "Failed to load module \"%s\" (%s, %d)\n",
                   modname ? modname : "(null)", message, errmin);
}

void
LoaderSetPath(const char *driver, const char *path)
{
    (void)driver;
    (void)path;
}

const char **
LoaderListDir(const char *subdir, const char **patternlist)
{
    (void)subdir;
    (void)patternlist;
    return NULL;
}

unsigned long
LoaderGetModuleVersion(ModuleDescPtr mod)
{
    (void)mod;
    return 0;
}

ModuleDescPtr
ModuleFindByName(const char *name)
{
    (void)name;
    return NULL;
}

ModuleOwnerPtr
ModuleDescGetOwner(ModuleDescPtr mod)
{
    if (mod == NULL || mod == (ModuleDescPtr)1)
        return NULL;
    return mod->owner;
}

Bool
LoaderIterateModuleOwners(ModuleOwnerIterator iter, void *data)
{
    (void)data;
    if (iter == NULL)
        return FALSE;
    /* No ModuleOwner records can exist when dynamic loading is unavailable. */
    return TRUE;
}

ModuleUnpinResult
ModulePin(ModuleDescPtr mod)
{
    (void)mod;
    return MODULE_UNPIN_OK;
}

ModuleUnpinResult
ModuleUnpin(ModuleDescPtr mod)
{
    (void)mod;
    return MODULE_UNPIN_OK;
}

ModuleUnpinResult
ModuleOwnerPin(ModuleOwnerPtr owner)
{
    (void)owner;
    return MODULE_UNPIN_OK;
}

ModuleUnpinResult
ModuleOwnerUnpin(ModuleOwnerPtr owner)
{
    (void)owner;
    return MODULE_UNPIN_OK;
}

void
LoaderResetOptions(void)
{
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
        if (!strcmp(classes[i].name, abiclass))
            return classes[i].version;
    }

    return 0;
}
