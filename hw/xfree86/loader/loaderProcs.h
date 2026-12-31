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
 * Copyright (c) 1997-2002 by The XFree86 Project, Inc.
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
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE COPYRIGHT HOLDER(S) OR AUTHOR(S) BE LIABLE FOR ANY CLAIM, DAMAGES OR
 * OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 * ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 *
 * Except as contained in this notice, the name of the copyright holder(s)
 * and author(s) shall not be used in advertising or otherwise to promote
 * the sale, use or other dealings in this Software without prior written
 * authorization from the copyright holder(s) and author(s).
 */
#ifndef _LOADERPROCS_H
#define _LOADERPROCS_H

#include <xorg-config.h>

#include "include/list.h"
#include "xf86Module.h"

/* Opaque loader instance owner — one per successful LoadModule/LoaderOpen.
 * Identity is the allocated object + generation, never module name,
 * handle equality, or ModuleDesc address. */
typedef struct _XaveriusModuleOwner *ModuleOwnerPtr;

typedef enum {
    OWNER_INITIALIZING,
    OWNER_INITIALIZED,
    OWNER_FAILED
} ModuleOwnerInitState;

/* ModuleOwner record — stable identity for a loaded module instance.
 * Shared by DuplicateModule() wrappers and preserved across submodule trees.
 * The actual module handle, pin count, and teardown metadata live here.
 * ModuleDesc becomes a thin wrapper pointing to this owner. */
struct _XaveriusModuleOwner {
    void *handle;                          // dlopen handle (one per loaded instance)
    uint32_t refcount;                     // 1 (owner) + roles + wrapper descriptors
    uint32_t pin_count;                    // loader-level pin (replaces ModuleDesc pin_count)
    uint64_t generation;                   // unique per LoadModule
    ModuleSetupProc SetupProc;
    ModuleTearDownProc TearDownProc;
    void *TearDownData;
    const XF86ModuleVersionInfo *VersionInfo;
    struct module_desc *primary_desc;      // primary ModuleDesc wrapper (returned by ModuleFindByName)
    struct _XaveriusModuleOwner *child;    // submodule owner tree
    struct _XaveriusModuleOwner *sib;
    struct _XaveriusModuleOwner *parent;
    Bool unload_pending;                   // unload admission closed
    Bool teardown_called;                  // exactly-once guard
    Bool unload_completed;                 // teardown+unload succeeded
    Bool unload_failed;                    // final unload failed, retry possible
    Bool is_test_dummy;                    // test module with dummy handle, skip dlclose
    ModuleOwnerInitState init_state;       // initialization/rollback state
    struct xorg_list loaded_list;          // for moduleLoadedList (owner instance only)
    
    /* XAverius module lease integration: connects loader owner lifecycle
     * to the registry's normative lease contract. The lease is created
     * with refcount=1 (owner's initial reference). Each role retains
     * a reference. When all roles finalize, the owner releases its
     * initial reference, allowing the final unload to proceed. */
    struct _XaveriusModuleLease *module_lease;
};

/* Thin wrapper descriptor — points to shared ModuleOwner.
 * DuplicateModule() creates wrappers pointing to the SAME ModuleOwner. */
typedef struct module_desc {
    struct module_desc *child;
    struct module_desc *sib;
    struct module_desc *parent;
    ModuleOwnerPtr owner;                  // points to shared ModuleOwner
    const XF86ModuleVersionInfo *VersionInfo;
    struct xorg_list list;                 // link into global module list (owner descriptor only)
    Bool is_wrapper;                       // TRUE for DuplicateModule wrappers
    // pin_count REMOVED — resolves through owner
} ModuleDesc, *ModuleDescPtr;

/* Loader unload result for result-bearing finalization (Stage 2) */
typedef enum {
    LOADER_UNLOAD_SUCCESS = 0,
    LOADER_UNLOAD_DLCLOSE_FAILED,
    LOADER_UNLOAD_TEARDOWN_FAILED,
    LOADER_UNLOAD_INVALID_STATE,
} LoaderUnloadResult;

/* ModuleUnpin result for final unload path */
typedef enum {
    MODULE_UNPIN_OK = 0,
    MODULE_UNPIN_FINAL_UNLOAD_FAILED,  // pin reached 0, unload_pending, but final unload failed
} ModuleUnpinResult;

/* External API for the loader */

void LoaderInit(void);
void LoaderInitLoadedModules(void);
void LoaderClose(void);

ModuleDescPtr LoadModule(const char *, void *, const XF86ModReqInfo *, int *);
ModuleDescPtr DuplicateModule(ModuleDescPtr mod, ModuleDescPtr parent);
void UnloadDriver(ModuleDescPtr);

/*
 * Initialize search path for driver module. If path is NULL or empty,
 * set a default module search path instead
 *
 * @param     the driver to set the path for.
 * @param     module search path to set (comma-separted list)
 */
void LoaderSetPath(const char *driver, const char *path);

void LoaderInitPath(void);
void LoaderClosePath(void);

LoaderUnloadResult LoaderUnload(const char *, void *, const XF86ModuleVersionInfo *);
unsigned long LoaderGetModuleVersion(ModuleDescPtr mod);

/* Module pin API - acquire/release independent pin to prevent unload.
 * Operates on ModuleDesc; resolves through ModuleDesc->owner->pin_count.
 * Returns result for final unload path. */
ModuleUnpinResult ModulePin(ModuleDescPtr mod);
ModuleUnpinResult ModuleUnpin(ModuleDescPtr mod);

/* Owner-native pin/unpin APIs. Operate directly on ModuleOwner without
 * requiring a ModuleDesc wrapper. Used by XaveriusModuleRole finalizers
 * to avoid casting unrelated object types. */
ModuleUnpinResult ModuleOwnerPin(ModuleOwnerPtr owner);
ModuleUnpinResult ModuleOwnerUnpin(ModuleOwnerPtr owner);

/* Find a module by name - for use during module setup to pin the module. */
ModuleDescPtr ModuleFindByName(const char *name);

/* Access the ModuleOwner from a ModuleDesc wrapper. */
ModuleOwnerPtr ModuleDescGetOwner(ModuleDescPtr mod);

void LoaderResetOptions(void);

void LoaderSetIgnoreAbi(void);

const char **LoaderListDir(const char *, const char **);

/* Test-only accessors for loader unload counter — not part of public ABI */
int LoaderTestGetUnloadCount(void);
void LoaderTestResetUnloadCount(void);
void LoaderTestIncrementUnloadCount(void);
/** Inject one failure into the next LoaderUnload call (unit tests only). */
void LoaderTestFailNextUnload(void);

/* Iterate all loaded ModuleOwner records for registry lease cleanup.
 * Callback receives each ModuleOwner; return true to continue, false to stop. */
typedef Bool (*ModuleOwnerIterator)(ModuleOwnerPtr owner, void *data);
Bool LoaderIterateModuleOwners(ModuleOwnerIterator iter, void *data);

#endif                          /* _LOADERPROCS_H */