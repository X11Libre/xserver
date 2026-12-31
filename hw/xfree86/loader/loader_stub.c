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

#include <stdbool.h>
#include <string.h>

#include "os.h"
#include "loader.h"
#include "loaderProcs.h"

void UnloadModule(ModuleDescPtr mod);
void UnloadSubModule(ModuleDescPtr mod);

const ModuleVersions LoaderVersionInfo = {
    XORG_VERSION_CURRENT,
    ABI_ANSIC_VERSION,
    ABI_VIDEODRV_VERSION,
    ABI_XINPUT_VERSION,
    ABI_EXTENSION_VERSION,
};

struct xorg_list moduleLoadedList;
static bool module_list_initialized;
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

/* Clear wrapper ownership links before destroying the no-dlopen owner record. */
static void
clear_wrapper_tree(ModuleDescPtr desc)
{
    while (desc) {
        desc->owner = NULL;
        if (desc->child) {
            clear_wrapper_tree(desc->child);
        }
        desc = desc->sib;
    }
}

/* Destroy an owner after all role and wrapper references have drained. */
static void
owner_destroy(ModuleOwnerPtr owner)
{
    if (owner == NULL) {
        return;
    }

    if (owner->primary_desc) {
        clear_wrapper_tree(owner->primary_desc);
    }
    free(owner);
}

/* Complete a deferred unload, retaining the owner when unloading fails. */
static ModuleUnpinResult
owner_finish_unload(ModuleOwnerPtr owner)
{
    LoaderUnloadResult unload_res;
    const char *name = owner->VersionInfo ? owner->VersionInfo->modname : "?";

    if (!owner->teardown_called) {
        owner->teardown_called = TRUE;
        if (owner->TearDownProc) {
            owner->TearDownProc(owner->TearDownData);
        }
    }

    if (owner->is_test_dummy) {
        LoaderTestIncrementUnloadCount();
        owner->unload_completed = TRUE;
    } else if (!owner->unload_completed) {
        unload_res = LoaderUnload(name, owner->handle, owner->VersionInfo);
        if (unload_res != LOADER_UNLOAD_SUCCESS) {
            owner->unload_failed = TRUE;
            return MODULE_UNPIN_FINAL_UNLOAD_FAILED;
        }
        owner->unload_failed = FALSE;
        owner->unload_completed = TRUE;
    }

    if (!owner->unload_completed) {
        return MODULE_UNPIN_FINAL_UNLOAD_FAILED;
    }

    if (!xorg_list_is_empty(&owner->loaded_list)) {
        xorg_list_del(&owner->loaded_list);
    }
    owner_destroy(owner);
    return MODULE_UNPIN_OK;
}

void
LoaderInitLoadedModules(void)
{
    xorg_list_init(&moduleLoadedList);
    module_list_initialized = true;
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
    if (errmaj) {
        *errmaj = LDR_NOLOAD;
    }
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
            if (strcmp(module, *name) == 0) {
                return (ModuleDescPtr)1;
            }
        }
    }

    if (errmaj) {
        *errmaj = module ? LDR_NOLOAD : LDR_BADUSAGE;
    }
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
        if (errmaj) {
            *errmaj = LDR_BADUSAGE;
        }
        if (errmin) {
            *errmin = 0;
        }
        return NULL;
    }

    if (errmin) {
        *errmin = 0;
    }
    return LoadModule(module, options, modreq, errmaj);
}

ModuleDescPtr
DuplicateModule(ModuleDescPtr mod, ModuleDescPtr parent)
{
    ModuleDescPtr ret;

    if (mod == NULL) {
        return NULL;
    }
    if (mod == (ModuleDescPtr)1) {
        return mod;
    }

    ret = calloc(1, sizeof(*ret));
    if (ret == NULL) {
        return NULL;
    }

    ret->owner = mod->owner;
    if (ret->owner) {
        ret->owner->refcount++;
    }
    ret->is_wrapper = TRUE;
    ret->child = DuplicateModule(mod->child, ret);
    ret->sib = DuplicateModule(mod->sib, parent);
    ret->parent = parent;
    ret->VersionInfo = mod->VersionInfo;
    return ret;
}

/* Detach one wrapper from its parent before releasing the wrapper record. */
static void
remove_wrapper_from_parent(ModuleDescPtr mod)
{
    ModuleDescPtr prev;

    if (mod->parent == NULL) {
        return;
    }

    if (mod->parent->child == mod) {
        mod->parent->child = mod->sib;
    } else {
        for (prev = mod->parent->child; prev && prev->sib != mod; prev = prev->sib) {
            /* Find the preceding wrapper in the parent chain. */
        }
        if (prev) {
            prev->sib = mod->sib;
        }
    }

    mod->parent = NULL;
    mod->sib = NULL;
}

void
UnloadModule(ModuleDescPtr mod)
{
    ModuleOwnerPtr owner;

    if (mod == NULL || mod == (ModuleDescPtr)1) {
        return;
    }

    owner = mod->owner;
    if (owner == NULL) {
        return;
    }

    if (mod->is_wrapper) {
        if (owner->refcount > 0) {
            owner->refcount--;
        }
        if (owner->refcount > 0) {
            remove_wrapper_from_parent(mod);
            free(mod);
            if (owner->refcount == 1 && owner->unload_pending && owner->pin_count == 0) {
                UnloadModule(owner->primary_desc);
            }
            return;
        }

        remove_wrapper_from_parent(mod);
        free(mod);
        mod = owner->primary_desc;
    } else if (owner->pin_count > 0 || owner->refcount > 1) {
        owner->unload_pending = TRUE;
        return;
    }

    if (owner->init_state != OWNER_INITIALIZED) {
        if (!xorg_list_is_empty(&owner->loaded_list)) {
            xorg_list_del(&owner->loaded_list);
        }
        owner_destroy(owner);
        free(mod);
        return;
    }

    if (owner->unload_pending && owner->pin_count > 0) {
        return;
    }

    if (owner_finish_unload(owner) == MODULE_UNPIN_OK && mod != NULL) {
        mod->owner = NULL;
    }
}

void
UnloadSubModule(ModuleDescPtr mod)
{
    if (mod == NULL || mod == (ModuleDescPtr)1) {
        return;
    }
    remove_wrapper_from_parent(mod);
    UnloadModule(mod);
}

void
UnloadDriver(ModuleDescPtr mod)
{
    UnloadModule(mod);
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

    if (name) {
        LogMessage(X_ERROR, "%s: Failed to load module \"%s\" (%s, %d)\n",
                   name, modname ? modname : "(null)", message, errmin);
    } else {
        LogMessage(X_ERROR, "Failed to load module \"%s\" (%s, %d)\n",
                   modname ? modname : "(null)", message, errmin);
    }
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
    if (mod == NULL || mod == (ModuleDescPtr)1 || mod->VersionInfo == NULL) {
        return 0;
    }

    return MODULE_VERSION_NUMERIC(mod->VersionInfo->majorversion,
                                  mod->VersionInfo->minorversion,
                                  mod->VersionInfo->patchlevel);
}

ModuleDescPtr
ModuleFindByName(const char *name)
{
    ModuleOwnerPtr owner;

    if (name == NULL || !module_list_initialized) {
        return NULL;
    }

    xorg_list_for_each_entry(owner, &moduleLoadedList, loaded_list) {
        if (owner->primary_desc && owner->primary_desc->VersionInfo &&
            strcmp(owner->primary_desc->VersionInfo->modname, name) == 0)
            return owner->primary_desc;
    }

    return NULL;
}

ModuleOwnerPtr
ModuleDescGetOwner(ModuleDescPtr mod)
{
    if (mod == NULL || mod == (ModuleDescPtr)1) {
        return NULL;
    }
    return mod->owner;
}

Bool
LoaderIterateModuleOwners(ModuleOwnerIterator iter, void *data)
{
    ModuleOwnerPtr owner, next_owner;

    if (iter == NULL) {
        return FALSE;
    }
    if (!module_list_initialized) {
        return TRUE;
    }

    xorg_list_for_each_entry_safe(owner, next_owner, &moduleLoadedList, loaded_list) {
        if (!iter(owner, data)) {
            return FALSE;
        }
    }
    return TRUE;
}

ModuleUnpinResult
ModulePin(ModuleDescPtr mod)
{
    return mod == NULL || mod == (ModuleDescPtr)1 ? MODULE_UNPIN_OK :
           ModuleOwnerPin(mod->owner);
}

ModuleUnpinResult
ModuleUnpin(ModuleDescPtr mod)
{
    return mod == NULL || mod == (ModuleDescPtr)1 ? MODULE_UNPIN_OK :
           ModuleOwnerUnpin(mod->owner);
}

ModuleUnpinResult
ModuleOwnerPin(ModuleOwnerPtr owner)
{
    if (owner == NULL) {
        return MODULE_UNPIN_OK;
    }
    if (owner->unload_pending || owner->pin_count == UINT32_MAX) {
        return MODULE_UNPIN_FINAL_UNLOAD_FAILED;
    }

    owner->pin_count++;
    return MODULE_UNPIN_OK;
}

ModuleUnpinResult
ModuleOwnerUnpin(ModuleOwnerPtr owner)
{
    if (owner == NULL) {
        return MODULE_UNPIN_OK;
    }

    if (owner->pin_count > 0) {
        owner->pin_count--;
    }

    if (owner->pin_count == 0 && owner->unload_pending &&
        !owner->unload_completed && owner->init_state == OWNER_INITIALIZED &&
        owner->refcount == 1)
        return owner_finish_unload(owner);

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
        if (!strcmp(classes[i].name, abiclass)) {
            return classes[i].version;
        }
    }

    return 0;
}
