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

#include <assert.h>
#include <dirent.h>
#include <limits.h>
#include <regex.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "dix.h"
#include "os.h"
#include "loaderProcs.h"
#include "xf86Module.h"
#include "loader.h"


#include "xf86Module_priv.h"


typedef struct _pattern {
    const char *pattern;
    regex_t rex;
} PatternRec, *PatternPtr;

/* Prototypes for static functions */
static char *FindModule(const char *, const char *, PatternPtr);
static Bool CheckVersion(const char *, XF86ModuleVersionInfo *,
                         const char *, const XF86ModReqInfo *);
static char *LoaderGetCanonicalName(const char *, PatternPtr);
static void RemoveChild(ModuleDescPtr);
static ModuleOwnerPtr owner_create(void *handle, ModuleSetupProc setup,
                                   ModuleTearDownProc teardown, void *teardown_data,
                                   const XF86ModuleVersionInfo *version_info);
static void owner_destroy(ModuleOwnerPtr owner);

/* Recursively clear all wrappers in the tree (siblings + children) */
static void clear_wrapper_tree(ModuleDescPtr desc);

/* Compiled-in version information */
const ModuleVersions LoaderVersionInfo = {
    XORG_VERSION_CURRENT,
    ABI_ANSIC_VERSION,
    ABI_VIDEODRV_VERSION,
    ABI_XINPUT_VERSION,
    ABI_EXTENSION_VERSION,
};

/* Global generation counter for ModuleOwner */
static uint64_t module_owner_generation = 1;

/* Global list of loaded modules for ModuleFindByName lookup.
 * Only actual ModuleOwner instances are added to this list.
 * Duplicate wrappers are NOT added. */
struct xorg_list moduleLoadedList;

/* Create a new ModuleOwner for a successfully loaded module instance. */
static ModuleOwnerPtr
owner_create(void *handle, ModuleSetupProc setup,
             ModuleTearDownProc teardown, void *teardown_data,
             const XF86ModuleVersionInfo *version_info)
{
    ModuleOwnerPtr owner = calloc(1, sizeof(struct _ModuleOwner));
    if (!owner)
        return NULL;

    if (module_owner_generation == 0) {
        free(owner);
        return NULL;
    }

    owner->handle = handle;
    owner->refcount = 1;  // owner's initial reference
    owner->pin_count = 0;
    owner->generation = module_owner_generation;
    if (module_owner_generation == UINT64_MAX)
        module_owner_generation = 0;
    else
        module_owner_generation++;
    owner->SetupProc = setup;
    owner->TearDownProc = teardown;
    owner->TearDownData = teardown_data;
    owner->VersionInfo = version_info;
    owner->init_state = OWNER_INITIALIZED;
    owner->unload_pending = FALSE;
    owner->teardown_called = FALSE;
    owner->unload_completed = FALSE;
    owner->unload_failed = FALSE;
    owner->is_test_dummy = FALSE;
    xorg_list_init(&owner->loaded_list);
    return owner;
}

/* Recursively clear all wrappers in the tree (siblings + children) */
static void
clear_wrapper_tree(ModuleDescPtr desc)
{
    while (desc) {
        desc->owner = NULL;
        if (desc->child)
            clear_wrapper_tree(desc->child);
        desc = desc->sib;
    }
}

/* Destroy a ModuleOwner and free all associated resources. */
static void
owner_destroy(ModuleOwnerPtr owner)
{
    if (!owner)
        return;

    /* Invalidate ALL ModuleDesc wrappers pointing to this owner.
     * Multiple wrappers can share the same owner (via DuplicateModule),
     * so we must walk the complete wrapper tree recursively and clear each one. */
    if (owner->primary_desc) {
        clear_wrapper_tree(owner->primary_desc);
    }

    /* NOTE: Do NOT recursively destroy child/sibling owners here.
     * Each ModuleOwner has independent lifetime managed by its own refcount.
     * Child/sibling owners may have their own wrappers, pins, or unload state.
     * They will be destroyed when their own refcounts reach zero. */

    free(owner);
}

/* Initialize the loaded module list. Called once at startup. */
void
LoaderInitLoadedModules(void)
{
    xorg_list_init(&moduleLoadedList);
}

/* Access the ModuleOwner from a ModuleDesc wrapper. */
ModuleOwnerPtr
ModuleDescGetOwner(ModuleDescPtr mod)
{
    if (!mod)
        return NULL;
    return mod->owner;
}

/* Pin a module to prevent unload. Operates on ModuleDesc; resolves through
 * ModuleDesc->owner->pin_count. Returns MODULE_UNPIN_OK on success,
 * MODULE_UNPIN_FINAL_UNLOAD_FAILED on pin overflow (counter unchanged). */
ModuleUnpinResult
ModulePin(ModuleDescPtr mod)
{
    ModuleOwnerPtr owner;

    if (!mod || !mod->owner)
        return MODULE_UNPIN_OK;  // treat NULL as no-op

    owner = mod->owner;

    if (owner->unload_pending)
        return MODULE_UNPIN_FINAL_UNLOAD_FAILED;  // reject pins after unload admission closed

    if (owner->pin_count == UINT32_MAX)
        return MODULE_UNPIN_FINAL_UNLOAD_FAILED;  // overflow: counter unchanged

    owner->pin_count++;
    LogMessageVerb(X_INFO, 4, "ModulePin: %s count=%u\n",
                   owner->VersionInfo ? owner->VersionInfo->modname : "?",
                   owner->pin_count);
    return MODULE_UNPIN_OK;
}

/* Pin an owner directly without a ModuleDesc wrapper.
 * Owner-native API for ModuleRole finalizers. */
ModuleUnpinResult
ModuleOwnerPin(ModuleOwnerPtr owner)
{
    if (!owner)
        return MODULE_UNPIN_OK;

    if (owner->unload_pending)
        return MODULE_UNPIN_FINAL_UNLOAD_FAILED;  // reject pins after unload admission closed

    if (owner->pin_count == UINT32_MAX)
        return MODULE_UNPIN_FINAL_UNLOAD_FAILED;

    owner->pin_count++;
    LogMessageVerb(X_INFO, 4, "ModuleOwnerPin: %s count=%u\n",
                   owner->VersionInfo ? owner->VersionInfo->modname : "?",
                   owner->pin_count);
    return MODULE_UNPIN_OK;
}

/* Release a module pin. Operates on ModuleOwner via ModuleDesc->owner.
 * When pin_count reaches zero and unload is pending, triggers teardown.
 * Returns result for final unload path. */
ModuleUnpinResult
ModuleUnpin(ModuleDescPtr mod)
{
    ModuleOwnerPtr owner;

    if (!mod || !mod->owner)
        return MODULE_UNPIN_OK;

    owner = mod->owner;

    if (owner->pin_count > 0) {
        owner->pin_count--;
        LogMessageVerb(X_INFO, 4, "ModuleUnpin: %s count=%u\n",
                       owner->VersionInfo ? owner->VersionInfo->modname : "?",
                       owner->pin_count);

        /* AUTO-COMPLETE: if pin reaches 0 and unload was pending,
         * and unload has not yet been completed or failed-and-retryable */
        if (owner->pin_count == 0 && owner->unload_pending &&
            !owner->unload_completed && !owner->unload_failed &&
            owner->init_state == OWNER_INITIALIZED &&
            owner->refcount == 1) {
            LoaderUnloadResult unload_res;
            const char *name = owner->VersionInfo ? owner->VersionInfo->modname : "?";

            LogMessageVerb(X_INFO, 3, "Auto-completing deferred unload for \"%s\"\n", name);

            if (!owner->teardown_called) {
                owner->teardown_called = TRUE;
                if (owner->TearDownProc)
                    owner->TearDownProc(owner->TearDownData);
            }

            if (owner->is_test_dummy) {
                /* Test module with dummy handle — skip actual dlclose */
                owner->unload_completed = TRUE;
                xorg_list_del(&owner->loaded_list);
                owner_destroy(owner);
                mod->owner = NULL;
                return MODULE_UNPIN_OK;
            }

            unload_res = LoaderUnload(name, owner->handle, owner->VersionInfo);
            if (unload_res == LOADER_UNLOAD_SUCCESS) {
                owner->unload_completed = TRUE;
                xorg_list_del(&owner->loaded_list);
                owner_destroy(owner);
                mod->owner = NULL;
                return MODULE_UNPIN_OK;
            } else {
                // Owner retained for retry — unload_failed stays TRUE
                owner->unload_failed = TRUE;
                return MODULE_UNPIN_FINAL_UNLOAD_FAILED;
            }
        }
    }

    /* RETRY: pin already at 0, previous unload failed — retry now */
    if (owner->pin_count == 0 && owner->unload_pending &&
        owner->unload_failed &&
        !owner->unload_completed &&
        owner->init_state == OWNER_INITIALIZED &&
        owner->refcount == 1) {
        LoaderUnloadResult unload_res;
        const char *name = owner->VersionInfo ? owner->VersionInfo->modname : "?";

        LogMessageVerb(X_INFO, 3, "Retrying deferred unload for \"%s\"\n", name);

        unload_res = LoaderUnload(name, owner->handle, owner->VersionInfo);
        if (unload_res == LOADER_UNLOAD_SUCCESS) {
            owner->unload_completed = TRUE;
            owner->unload_failed = FALSE;
            xorg_list_del(&owner->loaded_list);
            owner_destroy(owner);
            
            return MODULE_UNPIN_OK;
        } else {
            // Still failed, keep unload_failed = TRUE
            return MODULE_UNPIN_FINAL_UNLOAD_FAILED;
        }
    }

    return MODULE_UNPIN_OK;
}

/* Release an owner pin directly without a ModuleDesc wrapper.
 * Owner-native API for ModuleRole finalizers. Does NOT clear the wrapper's
 * owner pointer (caller is responsible for descriptor lifetime). */
ModuleUnpinResult
ModuleOwnerUnpin(ModuleOwnerPtr owner)
{
    if (!owner)
        return MODULE_UNPIN_OK;

    if (owner->pin_count > 0) {
        owner->pin_count--;
        LogMessageVerb(X_INFO, 4, "ModuleOwnerUnpin: %s count=%u\n",
                       owner->VersionInfo ? owner->VersionInfo->modname : "?",
                       owner->pin_count);

        if (owner->pin_count == 0 && owner->unload_pending &&
            !owner->unload_completed && !owner->unload_failed &&
            owner->init_state == OWNER_INITIALIZED &&
            owner->refcount == 1) {
            LoaderUnloadResult unload_res;
            const char *name = owner->VersionInfo ? owner->VersionInfo->modname : "?";

            LogMessageVerb(X_INFO, 3, "Auto-completing deferred unload for \"%s\"\n", name);

            if (!owner->teardown_called) {
                owner->teardown_called = TRUE;
                if (owner->TearDownProc)
                    owner->TearDownProc(owner->TearDownData);
            }

            if (owner->is_test_dummy) {
                /* Test module with dummy handle — skip actual dlclose */
                owner->unload_completed = TRUE;
                xorg_list_del(&owner->loaded_list);
                owner_destroy(owner);
                return MODULE_UNPIN_OK;
            }

            unload_res = LoaderUnload(name, owner->handle, owner->VersionInfo);
            if (unload_res == LOADER_UNLOAD_SUCCESS) {
                owner->unload_completed = TRUE;
                xorg_list_del(&owner->loaded_list);
                owner_destroy(owner);
                return MODULE_UNPIN_OK;
            } else {
                // Owner retained for retry — unload_failed stays TRUE
                owner->unload_failed = TRUE;
                return MODULE_UNPIN_FINAL_UNLOAD_FAILED;
            }
        }

        /* RETRY: pin already at 0, previous unload failed — retry now */
        if (owner->pin_count == 0 && owner->unload_pending &&
            owner->unload_failed &&
            !owner->unload_completed &&
            owner->init_state == OWNER_INITIALIZED &&
            owner->refcount == 1) {
            LoaderUnloadResult unload_res;
            const char *name = owner->VersionInfo ? owner->VersionInfo->modname : "?";

            LogMessageVerb(X_INFO, 3, "Retrying deferred unload for \"%s\"\n", name);

            if (owner->is_test_dummy) {
                /* Test module with dummy handle — skip actual dlclose */
                owner->unload_completed = TRUE;
                owner->unload_failed = FALSE;
                xorg_list_del(&owner->loaded_list);
                owner_destroy(owner);
                return MODULE_UNPIN_OK;
            }

            unload_res = LoaderUnload(name, owner->handle, owner->VersionInfo);
            if (unload_res == LOADER_UNLOAD_SUCCESS) {
                owner->unload_completed = TRUE;
                owner->unload_failed = FALSE;
                xorg_list_del(&owner->loaded_list);
                owner_destroy(owner);
                
                return MODULE_UNPIN_OK;
            } else {
                return MODULE_UNPIN_FINAL_UNLOAD_FAILED;
            }
        }
    }

    /* RETRY when pin was already 0 before this call */
    if (owner->pin_count == 0 && owner->unload_pending &&
        owner->unload_failed &&
        !owner->unload_completed &&
        owner->init_state == OWNER_INITIALIZED &&
        owner->refcount == 1) {
        LoaderUnloadResult unload_res;
        const char *name = owner->VersionInfo ? owner->VersionInfo->modname : "?";

        LogMessageVerb(X_INFO, 3, "Retrying deferred unload for \"%s\"\n", name);

        if (owner->is_test_dummy) {
            /* Test module with dummy handle — skip actual dlclose */
            owner->unload_completed = TRUE;
            owner->unload_failed = FALSE;
            xorg_list_del(&owner->loaded_list);
            owner_destroy(owner);
            return MODULE_UNPIN_OK;
        }

        unload_res = LoaderUnload(name, owner->handle, owner->VersionInfo);
        if (unload_res == LOADER_UNLOAD_SUCCESS) {
            owner->unload_completed = TRUE;
            owner->unload_failed = FALSE;
            xorg_list_del(&owner->loaded_list);
            owner_destroy(owner);
            return MODULE_UNPIN_OK;
        } else {
            return MODULE_UNPIN_FINAL_UNLOAD_FAILED;
        }
    }

    return MODULE_UNPIN_OK;
}

/* Find a loaded module by name. Used by DDX modules during setup
 * to obtain their ModuleDescPtr for pinning. Returns the first
 * matching ModuleDesc wrapper (owner descriptor). */
ModuleDescPtr
ModuleFindByName(const char *name)
{
    ModuleOwnerPtr owner;

    if (!name)
        return NULL;

    xorg_list_for_each_entry(owner, &moduleLoadedList, loaded_list) {
        if (owner->primary_desc && owner->primary_desc->VersionInfo &&
            strcmp(owner->primary_desc->VersionInfo->modname, name) == 0)
            return owner->primary_desc;
    }

    return NULL;
}

static void
FreeStringList(char **paths)
{
    char **p;

    if (!paths)
        return;

    for (p = paths; *p; p++)
        free(*p);

    free(paths);
}

static char **defaultPathList = NULL;

typedef struct {
    struct xorg_list entry;
    char *name;
    char **paths;
} LoaderModulePathListItem;

struct xorg_list modulePathLists;

void LoaderInitPath(void) {
    /* defaultPathList is already set in xf86Init */
    xorg_list_init(&modulePathLists);
    xorg_list_init(&moduleLoadedList);
}

void LoaderClosePath(void) {
    LoaderModulePathListItem *item, *next;
    xorg_list_for_each_entry_safe(item, next, &modulePathLists, entry) {
        xorg_list_del(&item->entry);
        free(item->name);
        if (item->paths)
            FreeStringList(item->paths);
        free(item);
    }
    xorg_list_del(&modulePathLists);
    FreeStringList(defaultPathList);
}

static Bool
PathIsAbsolute(const char *path)
{
    return *path == '/';
}

/*
 * Convert a comma-separated path into a NULL-terminated array of path
 * elements, rejecting any that are not full absolute paths, and appending
 * a '/' when it isn't already present.
 */
static char **
InitPathList(const char *path)
{
    char *fullpath = NULL;
    char *elem = NULL;
    char **list = NULL, **save = NULL;
    int len;
    int addslash;
    int n = 0;

    fullpath = strdup(path);
    if (!fullpath)
        return NULL;
    elem = strtok(fullpath, ",");
    while (elem) {
        if (PathIsAbsolute(elem)) {
            len = strlen(elem);
            addslash = (elem[len - 1] != '/');
            if (addslash)
                len++;
            save = list;
            list = reallocarray(list, n + 2, sizeof(char *));
            if (!list) {
                if (save) {
                    save[n] = NULL;
                    FreeStringList(save);
                }
                free(fullpath);
                return NULL;
            }
            list[n] = calloc(1, len + 1);
            if (!list[n]) {
                FreeStringList(list);
                free(fullpath);
                return NULL;
            }
            strcpy(list[n], elem);
            if (addslash) {
                list[n][len - 1] = '/';
                list[n][len] = '\0';
            }
            n++;
        }
        elem = strtok(NULL, ",");
    }
    if (list)
        list[n] = NULL;
    free(fullpath);
    return list;
}

void
LoaderSetPath(const char *driver, const char *path)
{
    /* treat empty string like NULL -> not present */
    if (path && path[0] == 0) {
        path = NULL;
    }

    LoaderModulePathListItem *item;

    if (!driver) {
        if (path) {
            FreeStringList(defaultPathList);
            defaultPathList = InitPathList(path);
        }
        return;
    }

    xorg_list_for_each_entry(item, &modulePathLists, entry) {
        if (!strcmp(item->name, driver)) {
            FreeStringList(item->paths);
            if (path)
                item->paths = InitPathList(path);
            else
                item->paths = NULL;
            return;
        }
    }

    item = malloc(sizeof(LoaderModulePathListItem));
    if (item) {
        item->name = strdup(driver);
        if (path)
            item->paths = InitPathList(path);
        else
            item->paths = NULL;
    }
    if (item && item->name && (!path || item->paths))
        xorg_list_add(&item->entry, &modulePathLists);
    else {
        LogMessage(X_ERROR, "Failed to store module search path \"%s\" for module %s\n",
            path ? path : "<NULL>", driver);
        if (item) {
            if (item->name) free(item->name);
            if (item->paths) FreeStringList(item->paths);
            free(item);
        }
    }
}

/*
 * Get a default search path or a search path for a specific driver
 * and make it effective
 */
static char **
LoaderGetPath(const char *module)
{
    LoaderModulePathListItem *item;

    xorg_list_for_each_entry(item, &modulePathLists, entry) {
        if (!strcmp(item->name, module)) {
            if (item->paths)
                return item->paths;
            else
                return defaultPathList;
        }
    }

    return defaultPathList;
}

/* Standard set of module subdirectories to search, in order of preference */
static const char *stdSubdirs[] = {
    // first try loading from per-ABI subdir
    XORG_MODULE_ABI_TAG "/",
    // next try loading from legacy xlibre-25.0 ABI subdir
    // TODO remove this in version 26
    "xlibre-25.0/",
    // now try loading from legacy / unversioned directories
    "",
    NULL
};

/*
 * Standard set of module name patterns to check, in order of preference
 * These are regular expressions (suitable for use with POSIX regex(3)).
 *
 * This list assumes that you're an ELFish platform and therefore your
 * shared libraries are named something.so.  If we're ever nuts enough
 * to port this DDX to, say, Darwin, we'll need to fix this.
 */
static PatternRec stdPatterns[] = {
#ifdef __CYGWIN__
    {"^cyg(.*)\\.dll$",},
    {"(.*)_drv\\.dll$",},
    {"(.*)\\.dll$",},
#else
    {"^lib(.*)\\.so$",},
    {"(.*)_drv\\.so$",},
    {"(.*)\\.so$",},
#endif
    {NULL,}
};

static PatternPtr
InitPatterns(const char **patternlist)
{
    char errmsg[80];
    int i, e;
    PatternPtr patterns = NULL;
    PatternPtr p = NULL;
    static int firstTime = 1;
    const char **s;

    if (firstTime) {
        /* precompile stdPatterns */
        firstTime = 0;
        for (p = stdPatterns; p->pattern; p++)
            if ((e = regcomp(&p->rex, p->pattern, REG_EXTENDED)) != 0) {
                regerror(e, &p->rex, errmsg, sizeof(errmsg));
                FatalError("InitPatterns: regcomp error for `%s': %s\n",
                           p->pattern, errmsg);
            }
    }

    if (patternlist) {
        for (i = 0, s = patternlist; *s; i++, s++)
            if (*s == DEFAULT_LIST)
                i += ARRAY_SIZE(stdPatterns) - 1 - 1;
        patterns = calloc(i + 1, sizeof(PatternRec));
        if (!patterns) {
            return NULL;
        }
        for (i = 0, s = patternlist; *s; i++, s++)
            if (*s != DEFAULT_LIST) {
                p = patterns + i;
                p->pattern = *s;
                if ((e = regcomp(&p->rex, p->pattern, REG_EXTENDED)) != 0) {
                    regerror(e, &p->rex, errmsg, sizeof(errmsg));
                    ErrorF("InitPatterns: regcomp error for `%s': %s\n",
                           p->pattern, errmsg);
                    i--;
                }
            }
            else {
                for (p = stdPatterns; p->pattern; p++, i++)
                    patterns[i] = *p;
                if (p != stdPatterns)
                    i--;
            }
        patterns[i].pattern = NULL;
    }
    else
        patterns = stdPatterns;
    return patterns;
}

static void
FreePatterns(PatternPtr patterns)
{
    if (patterns && patterns != stdPatterns)
        free(patterns);
}

static char *
FindModuleInSubdir(const char *dirpath, const char *module)
{
    struct dirent *direntry = NULL;
    DIR *dir = NULL;
    char *ret = NULL, tmpBuf[PATH_MAX];
    struct stat stat_buf;

    dir = opendir(dirpath);
    if (!dir)
        return NULL;

    while ((direntry = readdir(dir))) {
        if (direntry->d_name[0] == '.')
            continue;
        snprintf(tmpBuf, PATH_MAX, "%s%s/", dirpath, direntry->d_name);
        /* the stat with the appended / fails for normal files,
           and works for sub dirs fine, looks a bit strange in strace
           but does seem to work */
        if ((stat(tmpBuf, &stat_buf) == 0) && S_ISDIR(stat_buf.st_mode)) {
            if ((ret = FindModuleInSubdir(tmpBuf, module)))
                break;
            continue;
        }

#ifdef __CYGWIN__
        snprintf(tmpBuf, PATH_MAX, "cyg%s.dll", module);
#else
        snprintf(tmpBuf, PATH_MAX, "lib%s.so", module);
#endif
        if (strcmp(direntry->d_name, tmpBuf) == 0) {
            if (asprintf(&ret, "%s%s", dirpath, tmpBuf) == -1)
                ret = NULL;
            break;
        }

#ifdef __CYGWIN__
        snprintf(tmpBuf, PATH_MAX, "%s_drv.dll", module);
#else
        snprintf(tmpBuf, PATH_MAX, "%s_drv.so", module);
#endif
        if (strcmp(direntry->d_name, tmpBuf) == 0) {
            if (asprintf(&ret, "%s%s", dirpath, tmpBuf) == -1)
                ret = NULL;
            break;
        }

#ifdef __CYGWIN__
        snprintf(tmpBuf, PATH_MAX, "%s.dll", module);
#else
        snprintf(tmpBuf, PATH_MAX, "%s.so", module);
#endif
        if (strcmp(direntry->d_name, tmpBuf) == 0) {
            if (asprintf(&ret, "%s%s", dirpath, tmpBuf) == -1)
                ret = NULL;
            break;
        }
    }

    closedir(dir);
    return ret;
}

static char *
FindModule(const char *module, const char *dirname, PatternPtr patterns)
{
    char buf[PATH_MAX + 1];
    char *name = NULL;
    const char **s;

    if (strlen(dirname) > PATH_MAX)
        return NULL;

    for (s = stdSubdirs; *s; s++) {
        snprintf(buf, PATH_MAX, "%s%s", dirname, *s);
        if ((name = FindModuleInSubdir(buf, module)))
            break;
    }

    return name;
}

static const char **
_LoaderListDir(const char *subdir, const char **patternlist, int *saved_len)
{
    char buf[PATH_MAX + 1];
    char **pathlist;
    char **elem;
    PatternPtr patterns = NULL;
    PatternPtr p;
    DIR *d;
    struct dirent *dp;
    regmatch_t match[2];
    struct stat stat_buf;
    int len, dirlen;
    char *fp;
    char **listing = NULL;
    char **save;
    char **ret = NULL;
    int n = 0;

    if (!(pathlist = defaultPathList))
        return NULL;
    if (!(patterns = InitPatterns(patternlist)))
        goto bail;

    for (elem = pathlist; *elem; elem++) {
        dirlen = snprintf(buf, PATH_MAX, "%s/%s", *elem, subdir);
        fp = buf + dirlen;
        if (stat(buf, &stat_buf) == 0 && S_ISDIR(stat_buf.st_mode) &&
            (d = opendir(buf))) {
            if (buf[dirlen - 1] != '/') {
                buf[dirlen++] = '/';
                fp++;
            }
            while ((dp = readdir(d))) {
                if (dirlen + strlen(dp->d_name) > PATH_MAX)
                    continue;
                strcpy(fp, dp->d_name);
                if (!(stat(buf, &stat_buf) == 0 && S_ISREG(stat_buf.st_mode)))
                    continue;
                for (p = patterns; p->pattern; p++) {
                    if (regexec(&p->rex, dp->d_name, 2, match, 0) == 0 &&
                        match[1].rm_so != -1) {
                        len = match[1].rm_eo - match[1].rm_so;
                        save = listing;
                        listing = reallocarray(listing, n + 2, sizeof(char *));
                        if (!listing) {
                            if (save) {
                                save[n] = NULL;
                                FreeStringList(save);
                            }
                            closedir(d);
                            goto bail;
                        }
                        listing[n] = calloc(1, len + 1);
                        if (!listing[n]) {
                            FreeStringList(listing);
                            closedir(d);
                            goto bail;
                        }
                        strncpy(listing[n], dp->d_name + match[1].rm_so, len);
                        listing[n][len] = '\0';
                        n++;
                        break;
                    }
                }
            }
            closedir(d);
        }
    }
    if (listing)
        listing[n] = NULL;
    ret = listing;

 bail:
    FreePatterns(patterns);
    *saved_len = ret ? n : 0;
    return (const char **) ret;
}

const char **
LoaderListDir(const char *subdir, const char **patternlist)
{
    size_t len = 0;
    const char **ret = NULL;
    size_t subdirlen = strlen(subdir);

    for (const char **s = stdSubdirs; *s; s++) {
        size_t prefixsize = strlen(*s);
        char* dir = malloc(prefixsize + subdirlen + 1);
        if (!dir) {
            free(ret);
            return NULL;
        }

        memcpy(dir, *s, prefixsize);
        memcpy(dir + prefixsize, subdir, subdirlen + 1);

        int sublen = 0;
        const char **subret = _LoaderListDir(dir, patternlist, &sublen);
        free(dir);
        if (!subret) {
            continue;
        }

        size_t oldlen = len;
        len += sublen;
        void *tmp = reallocarray(ret, len + 1, sizeof(*ret));
        if (!tmp) {
            free(ret);
            return NULL;
        }

        ret = tmp;
        for (size_t i = 0; i < sublen; i++) {
            ret[oldlen + i] = subret[i];
	}
    }
    if (ret) {
        ret[len] = NULL;
    }
    return ret;
}

static Bool
CheckVersion(const char *module, XF86ModuleVersionInfo * data,
             const char *suffix, const XF86ModReqInfo * req)
{
    int vercode[4];
    long ver = data->xf86version;

    LogMessage(X_INFO, "Module %s: vendor=\"%s\"\n",
               data->modname ? data->modname : "UNKNOWN!",
               data->vendor ? data->vendor : "UNKNOWN!");

    vercode[0] = ver / 10000000;
    vercode[1] = (ver / 100000) % 100;
    vercode[2] = (ver / 1000) % 100;
    vercode[3] = ver % 1000;
    LogMessageVerb(X_NONE, 1, "\tcompiled for %d.%d.%d", vercode[0], vercode[1], vercode[2]);
    if (vercode[3] != 0)
        LogMessageVerb(X_NONE, 1, ".%d", vercode[3]);
    LogMessageVerb(X_NONE, 1, ", module version = %d.%d.%d%s\n", data->majorversion,
                   data->minorversion, data->patchlevel, suffix ? suffix : "");

    if (data->moduleclass)
        LogMessageVerb(X_NONE, 2, "\tModule class: %s\n", data->moduleclass);

    ver = -1;
    if (data->abiclass) {
        int abimaj, abimin;
        int vermaj, vermin;

        if (!strcmp(data->abiclass, ABI_CLASS_ANSIC))
            ver = LoaderVersionInfo.ansicVersion;
        else if (!strcmp(data->abiclass, ABI_CLASS_VIDEODRV))
            ver = LoaderVersionInfo.videodrvVersion;
        else if (!strcmp(data->abiclass, ABI_CLASS_XINPUT))
            ver = LoaderVersionInfo.xinputVersion;
        else if (!strcmp(data->abiclass, ABI_CLASS_EXTENSION))
            ver = LoaderVersionInfo.extensionVersion;

        abimaj = GET_ABI_MAJOR(data->abiversion);
        abimin = GET_ABI_MINOR(data->abiversion);
        LogMessageVerb(X_NONE, 2, "\tABI class: %s, version %d.%d\n",
                       data->abiclass, abimaj, abimin);
        if (ver != -1) {
            vermaj = GET_ABI_MAJOR(ver);
            vermin = GET_ABI_MINOR(ver);
            if (abimaj != vermaj) {
                LogMessageVerb(LoaderIgnoreAbi ? X_WARNING : X_ERROR, 0,
                               "%s: module ABI major version (%d) "
                               "doesn't match the server's version (%d)\n",
                               module, abimaj, vermaj);
                if (!LoaderIgnoreAbi)
                    return FALSE;
            }
            else if (abimin > vermin) {
                LogMessageVerb(LoaderIgnoreAbi ? X_WARNING : X_ERROR, 0,
                               "%s: module ABI minor version (%d) "
                               "is newer than the server's version (%d)\n",
                               module, abimin, vermin);
                if (!LoaderIgnoreAbi)
                    return FALSE;
            }
        }
    }

    /* Check against requirements that the caller has specified */
    if (req) {
        if (data->majorversion != req->majorversion) {
            LogMessageVerb(X_WARNING, 2, "%s: module major version (%d) "
                           "doesn't match required major version (%d)\n",
                           module, data->majorversion, req->majorversion);
            return FALSE;
        }
        else if (data->minorversion < req->minorversion) {
            LogMessageVerb(X_WARNING, 2, "%s: module minor version (%d) is "
                          "less than the required minor version (%d)\n",
                           module, data->minorversion, req->minorversion);
            return FALSE;
        }
        else if (data->minorversion == req->minorversion &&
                 data->patchlevel < req->patchlevel) {
            LogMessageVerb(X_WARNING, 2, "%s: module patch level (%d) "
                           "is less than the required patch level "
                           "(%d)\n", module, data->patchlevel, req->patchlevel);
            return FALSE;
        }
        if (req->moduleclass) {
            if (!data->moduleclass ||
                strcmp(req->moduleclass, data->moduleclass)) {
                LogMessageVerb(X_WARNING, 2, "%s: Module class (%s) doesn't "
                               "match the required class (%s)\n", module,
                               data->moduleclass ? data->moduleclass : "<NONE>",
                               req->moduleclass);
                return FALSE;
            }
        }
        else if (req->abiclass != ABI_CLASS_NONE) {
            if (!data->abiclass || strcmp(req->abiclass, data->abiclass)) {
                LogMessageVerb(X_WARNING, 2, "%s: ABI class (%s) doesn't match"
                               " the required ABI class (%s)\n", module,
                               data->abiclass ? data->abiclass : "<NONE>",
                               req->abiclass);
                return FALSE;
            }
        }
        if (req->abiclass != ABI_CLASS_NONE) {
            int reqmaj, reqmin, maj, min;

            reqmaj = GET_ABI_MAJOR(req->abiversion);
            reqmin = GET_ABI_MINOR(req->abiversion);
            maj = GET_ABI_MAJOR(data->abiversion);
            min = GET_ABI_MINOR(data->abiversion);
            if (maj != reqmaj) {
                LogMessageVerb(X_WARNING, 2, "%s: ABI major version (%d) "
                               "doesn't match the required ABI major version "
                               "(%d)\n", module, maj, reqmaj);
                return FALSE;
            }
            /* XXX Maybe this should be the other way around? */
            if (min > reqmin) {
                LogMessageVerb(X_WARNING, 2, "%s: module ABI minor version "
                               "(%d) is newer than that available (%d)\n",
                               module, min, reqmin);
                return FALSE;
            }
        }
    }
    return TRUE;
}

static ModuleDescPtr
AddSibling(ModuleDescPtr head, ModuleDescPtr new)
{
    new->sib = head;
    return new;
}

void *
LoadSubModule(void *_parent, const char *module,
              const char **subdirlist, const char **patternlist,
              void *options, const XF86ModReqInfo * modreq,
              int *errmaj, int *errmin)
{
    ModuleDescPtr submod;
    ModuleDescPtr parent = (ModuleDescPtr) _parent;

    LogMessageVerb(X_INFO, 3, "Loading sub module \"%s\"\n", module);

    if (PathIsAbsolute(module)) {
        LogMessage(X_ERROR, "LoadSubModule: "
                   "Absolute module path not permitted: \"%s\"\n", module);
        if (errmaj)
            *errmaj = LDR_BADUSAGE;
        if (errmin)
            *errmin = 0;
        return NULL;
    }

    submod = LoadModule(module, options, modreq, errmaj);
    if (submod && submod != (ModuleDescPtr) 1) {
        parent->child = AddSibling(parent->child, submod);
        submod->parent = parent;
        /* Link the ModuleOwner trees: submod->owner is a sibling of
         * parent->owner->child, not an overwrite. */
        if (parent->owner && submod->owner) {
            submod->owner->parent = parent->owner;
            submod->owner->sib = parent->owner->child;
            parent->owner->child = submod->owner;
        }
    }
    return submod;
}

ModuleDescPtr
DuplicateModule(ModuleDescPtr mod, ModuleDescPtr parent)
{
    ModuleDescPtr ret;

    if (!mod)
        return NULL;

    ret = calloc(1, sizeof(ModuleDesc));
    if (ret == NULL)
        return NULL;

    /* Point to the SAME ModuleOwner — shared identity */
    ret->owner = mod->owner;
    if (ret->owner)
        ret->owner->refcount++;  // wrapper reference
    ret->is_wrapper = TRUE;

    ret->child = DuplicateModule(mod->child, ret);
    ret->sib = DuplicateModule(mod->sib, parent);
    ret->parent = parent;
    ret->VersionInfo = mod->VersionInfo;

    return ret;
}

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

/*
 * LoadModule: load a module
 *
 * module       The module name.  Normally this is not a filename but the
 *              module's "canonical name.  A full pathname is, however,
 *              also accepted.
 * options      A NULL terminated list of Options that are passed to the
 *              module's SetupProc function.
 * modreq       An optional XF86ModReqInfo* containing
 *              version/ABI/vendor-ABI requirements to check for when
 *              loading the module.  The following fields of the
 *              XF86ModReqInfo struct are checked:
 *                majorversion - must match the module's majorversion exactly
 *                minorversion - the module's minorversion must be >= this
 *                patchlevel   - the module's minorversion.patchlevel must be
 *                               >= this.  Patchlevel is ignored when
 *                               minorversion is not set.
 *                abiclass     - (string) must match the module's abiclass
 *                abiversion   - must be consistent with the module's
 *                               abiversion (major equal, minor no older)
 *                moduleclass  - string must match the module's moduleclass
 *                               string
 *              "don't care" values are ~0 for numbers, and NULL for strings
 * errmaj       Major error return.
 *
 */
ModuleDescPtr
LoadModule(const char *module, void *options, const XF86ModReqInfo *modreq,
           int *errmaj)
{
    XF86ModuleData *initdata = NULL;
    char **pathlist = NULL;
    char *found = NULL;
    char *name = NULL;
    char **path_elem = NULL;
    char *p = NULL;
    ModuleDescPtr ret = NULL;
    ModuleOwnerPtr owner = NULL;
    PatternPtr patterns = NULL;
    int noncanonical = 0;
    char *m = NULL;
    const char **cim;

    LogMessageVerb(X_INFO, 3, "LoadModule: \"%s\"", module);

    /* Ignore abi check for the nvidia proprietary DDX driver */
    is_nvidia_proprietary = !strcmp(module, "nvidia");

    patterns = InitPatterns(NULL);
    name = LoaderGetCanonicalName(module, patterns);
    noncanonical = (name && strcmp(module, name) != 0);
    if (noncanonical) {
        LogMessageVerb(X_NONE, 3, " (%s)\n", name);
        LogMessageVerb(X_WARNING, 1,
                       "LoadModule: given non-canonical module name \"%s\"\n",
                       module);
        m = name;
    }
    else {
        LogMessageVerb(X_NONE, 3, "\n");
        m = (char *) module;
    }

    if (is_nvidia_proprietary) {
        LogMessage(X_WARNING, "LoadModule: If you are using one of the legacy "
                              "branches of the nvidia proprierary DDX driver "
                              "(e.g. 470, 390, 340, etc.)\n");
        LogMessage(X_WARNING, "LoadModule: you need to build Xlibre "
                              "with -Dlegacy_nvidia_padding=true\n");
        LogMessage(X_WARNING, "LoadModule: Otherwise, you will get a "
                              "segmentation fault due to the abi mismatch "
                              "between the new X server abi and the one these "
                              "old drivers are compiled against.\n");
        LogMessage(X_WARNING, "LoadModule: If you are using one of the maintained "
                              "branches of the nvidia nvidia kernel drivers,\n");
        LogMessage(X_WARNING, "LoadModule: you can try using the in-tree, open-source modesetting "
                              "DDX driver instead of the proprietary nvidia DDX driver.\n");
        if (!LoaderIgnoreAbi) {
            /* warn every time this is hit */
            LogMessage(X_WARNING, "LoadModule: Implicitly ignoring abi mismatch "
                       "for the nvidia proprierary DDX driver\n");
        }
    }

    /* Backward compatibility, vbe and int10 are merged into int10 now */
    if (!strcmp(m, "vbe"))
        m = name = strdup("int10");

    assert(m);

    for (cim = compiled_in_modules; *cim; cim++)
        if (!strcmp(m, *cim)) {
            LogMessageVerb(X_INFO, 3, "Module \"%s\" already built-in\n", m);
            ret = (ModuleDescPtr) 1;
            goto LoadModule_exit;
        }

    if (!name) {
        if (errmaj)
            *errmaj = LDR_BADUSAGE;
        goto LoadModule_fail;
    }
    ret = calloc(1, sizeof(ModuleDesc));
    if (!ret) {
        if (errmaj)
            *errmaj = LDR_NOMEM;
        goto LoadModule_fail;
    }

    pathlist = LoaderGetPath(name);
    if (!pathlist) {
        /* This could be a calloc failure too */
        if (errmaj)
            *errmaj = LDR_BADUSAGE;
        goto LoadModule_fail;
    }

    /*
     * if the module name is not a full pathname, we need to
     * check the elements in the path
     */
    if (PathIsAbsolute(module))
        found = Xstrdup(module);
    path_elem = pathlist;
    while (!found && *path_elem != NULL) {
        found = FindModule(m, *path_elem, patterns);
        path_elem++;
        /*
         * When the module name isn't the canonical name, search for the
         * former if no match was found for the latter.
         */
        if (!*path_elem && m == name) {
            path_elem = pathlist;
            m = (char *) module;
        }
    }

    /*
     * did we find the module?
     */
    if (!found) {
        LogMessage(X_WARNING, "Warning, couldn't open module %s\n", module);
        if (errmaj)
            *errmaj = LDR_NOENT;
        goto LoadModule_fail;
    }
    void *handle = LoaderOpen(found, errmaj);
    if (handle == NULL)
        goto LoadModule_fail;

    /* Module loaded successfully - create ModuleOwner and add to
     * global list for ModuleFindByName lookups. */
    owner = owner_create(handle, NULL, NULL, NULL, NULL);
    if (!owner) {
        if (errmaj)
            *errmaj = LDR_NOMEM;
        goto LoadModule_fail;
    }
    owner->init_state = OWNER_INITIALIZING;
    ret->owner = owner;
    owner->primary_desc = ret;
    ret->is_wrapper = FALSE;
    xorg_list_append(&owner->loaded_list, &moduleLoadedList);

    /* drop any explicit suffix from the module name */
    p = strchr(name, '.');
    if (p)
        *p = '\0';

    /*
     * now check if the special data object <modulename>ModuleData is
     * present.
     */
    if (asprintf(&p, "%sModuleData", name) == -1) {
        p = NULL;
        if (errmaj)
            *errmaj = LDR_NOMEM;
        goto LoadModule_fail;
    }
    initdata = LoaderSymbolFromModule(ret, p);
    if (initdata) {
        ModuleSetupProc setup;
        ModuleTearDownProc teardown;
        XF86ModuleVersionInfo *vers;
        const char *suffix = NULL;
        char *s;

        vers = initdata->vers;
        setup = initdata->setup;
        teardown = initdata->teardown;

        /* optional, see XF86_MODULE_VERSION_SUFFIX */
        if (asprintf(&s, "%sModuleVersionSuffix", name) != -1) {
            suffix = LoaderSymbolFromModule(ret, s);
            free(s);
        }

        if (vers) {
            if (!CheckVersion(module, vers, suffix, modreq)) {
                if (errmaj)
                    *errmaj = LDR_MISMATCH;
                goto LoadModule_fail;
            }
        }
        else {
            LogMessage(X_ERROR, "LoadModule: Module %s does not supply"
                       " version information\n", module);
            if (errmaj)
                *errmaj = LDR_INVALID;
            goto LoadModule_fail;
        }
        if (setup)
            owner->SetupProc = setup;
        if (teardown)
            owner->TearDownProc = teardown;
        owner->VersionInfo = vers;
        ret->VersionInfo = vers;  // mirror to descriptor-facing API
    }
    else {
        /* no initdata, fail the load */
        LogMessage(X_ERROR, "LoadModule: Module %s does not have a %s "
                   "data object.\n", module, p);
        if (errmaj)
            *errmaj = LDR_INVALID;
        goto LoadModule_fail;
    }

    if (owner->SetupProc) {
        owner->TearDownData = owner->SetupProc(ret, options, errmaj, NULL);
        if (!owner->TearDownData) {
            goto LoadModule_fail;
        }
    }
    else if (options) {
        LogMessage(X_WARNING, "Module Options present, but no SetupProc "
                   "available for %s\n", module);
    }

    owner->init_state = OWNER_INITIALIZED;

    goto LoadModule_exit;

 LoadModule_fail:
    UnloadModule(ret);
    ret = NULL;

 LoadModule_exit:
    FreePatterns(patterns);
    free(found);
    free(name);
    free(p);

    return ret;
}

void
UnloadModule(ModuleDescPtr mod)
{
    ModuleOwnerPtr owner;

    if (mod == (ModuleDescPtr) 1)
        return;

    if (mod == NULL)
        return;

    owner = mod->owner;
    if (!owner)
        return;

    if (owner->VersionInfo) {
        const char *name = owner->VersionInfo->modname;

        if (mod->parent)
            LogMessageVerb(X_INFO, 3, "UnloadSubModule: \"%s\"\n", name);
        else
            LogMessageVerb(X_INFO, 3, "UnloadModule: \"%s\"\n", name);

        /* Wrapper descriptors are explicitly marked; they never tear down */
        if (mod->is_wrapper) {
            /* Wrapper: decrement refcount, free wrapper if owner still alive */
            owner->refcount--;
            if (owner->refcount > 0) {
                /* Check if this was the last wrapper and owner wants to unload */
                if (owner->refcount == 1 && owner->unload_pending && owner->pin_count == 0) {
                    /* Last wrapper released, completing deferred unload for "%s"\n", name); */
                    LogMessageVerb(X_INFO, 3, "Last wrapper released, completing deferred unload for \"%s\"\n", name);
                    /* Unlink wrapper from sibling tree before teardown */
                    if (mod->parent) {
                        ModuleDescPtr prevsib = mod->parent->child;
                        if (prevsib == mod) {
                            mod->parent->child = mod->sib;
                        } else {
                            ModuleDescPtr prev = mod->parent->child;
                            while (prev && prev->sib != mod)
                                prev = prev->sib;
                            if (prev)
                                prev->sib = mod->sib;
                        }
                    }
                    free(mod);
                    mod = NULL;
                    /* Trigger teardown via owner descriptor */
                    UnloadModule(owner->primary_desc);
                    return;
                }
                /* Remove from sibling tree */
                if (mod->parent) {
                    ModuleDescPtr prevsib = mod->parent->child;
                    if (prevsib == mod) {
                        mod->parent->child = mod->sib;
                    } else {
                        ModuleDescPtr prev = mod->parent->child;
                        while (prev && prev->sib != mod)
                            prev = prev->sib;
                        if (prev)
                            prev->sib = mod->sib;
                    }
                }
                free(mod);
                return;
            }
            // refcount == 0: all wrappers released, proceed to teardown
        } else {
            /* Owner descriptor (in moduleLoadedList) */
            if (owner->pin_count > 0) {
                LogMessageVerb(X_INFO, 3, "UnloadModule: \"%s\" is pinned "
                               "(pin_count=%u), marking unload pending\n",
                               name, owner->pin_count);
                owner->unload_pending = TRUE;  // close admission
                return;  // deferred, auto-complete on final unpin
            }
            /* Any remaining wrapper descriptors mean live references —
             * defer unload until all wrappers are released */
            if (owner->refcount > 1) {
                LogMessageVerb(X_INFO, 3, "UnloadModule: \"%s\" has %u live "
                               "wrapper references, marking unload pending\n",
                               name, owner->refcount);
                owner->unload_pending = TRUE;  // close admission
                return;  // deferred, auto-complete on final unpin
            }
        }
    }

/* Teardown path: pin_count==0, refcount==1 (owner) or 0 (wrappers released) */
    if (owner->init_state != OWNER_INITIALIZED) {
        /* Failed initialization: no TearDownProc, no LoaderUnload */
        xorg_list_del(&owner->loaded_list);
        owner_destroy(owner);
        if (mod && mod != (ModuleDescPtr)1) {
            // Free the wrapper chain
            ModuleDescPtr cur = mod;
            while (cur) {
                ModuleDescPtr next = cur->sib;
                free(cur);
                cur = next;
            }
        }
        return;
    }

    if (!owner->teardown_called) {
        owner->teardown_called = TRUE;
        if (owner->TearDownProc)
            owner->TearDownProc(owner->TearDownData);
    }

    if (!owner->unload_completed && !owner->unload_failed) {
        LoaderUnloadResult unload_res;
        const char *name = owner->VersionInfo ? owner->VersionInfo->modname : "?";

        if (owner->is_test_dummy) {
            /* Test module with dummy handle — skip actual dlclose,
             * but still count the unload for test verification */
            LoaderTestIncrementUnloadCount();
            owner->unload_completed = TRUE;
            xorg_list_del(&owner->loaded_list);
            owner_destroy(owner);
            mod->owner = NULL;
            return;
        }

        unload_res = LoaderUnload(name, owner->handle, owner->VersionInfo);

        if (unload_res == LOADER_UNLOAD_SUCCESS) {
            owner->unload_completed = TRUE;
        } else {
            /* Failed final unload — owner retained for retry.
             * unload_completed stays FALSE, unload_failed stays TRUE
             * so retry can attempt LoaderUnload again without
             * repeating TearDownProc. */
            owner->unload_failed = TRUE;
            return;
        }
    }

    if (!owner->unload_completed) {
        /* unload_failed is TRUE — wait for retry via ModuleOwnerUnpin */
        return;
    }

    xorg_list_del(&owner->loaded_list);
    owner_destroy(owner);
    mod->owner = NULL;
}

void
UnloadSubModule(ModuleDescPtr mod)
{
    /* Some drivers are calling us on built-in submodules, ignore them */
    if (mod == (ModuleDescPtr) 1)
        return;
    RemoveChild(mod);
    UnloadModule(mod);
}

/* Remove owner from parent's owner child/sibling chain */
static void
RemoveOwnerChild(ModuleOwnerPtr child)
{
    ModuleOwnerPtr mdp;
    ModuleOwnerPtr prevsib;
    ModuleOwnerPtr parent;

    if (!child->parent)
        return;

    parent = child->parent;
    if (parent->child == child) {
        parent->child = child->sib;
        child->sib = NULL;
        return;
    }

    prevsib = parent->child;
    mdp = prevsib->sib;
    while (mdp && mdp != child) {
        prevsib = mdp;
        mdp = mdp->sib;
    }
    if (mdp == child)
        prevsib->sib = child->sib;
    child->sib = NULL;
    return;
}

static void
RemoveChild(ModuleDescPtr child)
{
    ModuleDescPtr mdp;
    ModuleDescPtr prevsib;
    ModuleDescPtr parent;

    if (!child->parent)
        return;

    parent = child->parent;
    if (parent->child == child) {
        parent->child = child->sib;
        child->sib = NULL;
        /* Also remove from owner tree */
        if (child->owner)
            RemoveOwnerChild(child->owner);
        return;
    }

    prevsib = parent->child;
    mdp = prevsib->sib;
    while (mdp && mdp != child) {
        prevsib = mdp;
        mdp = mdp->sib;
    }
    if (mdp == child)
        prevsib->sib = child->sib;
    child->sib = NULL;
    /* Also remove from owner tree */
    if (child->owner)
        RemoveOwnerChild(child->owner);
    return;
}

void
LoaderErrorMsg(const char *name, const char *modname, int errmaj, int errmin)
{
    const char *msg;
    MessageType type = X_ERROR;

    switch (errmaj) {
    case LDR_NOERROR:
        msg = "no error";
        break;
    case LDR_NOMEM:
        msg = "out of memory";
        break;
    case LDR_NOENT:
        msg = "module does not exist";
        break;
    case LDR_NOLOAD:
        msg = "loader failed";
        break;
    case LDR_ONCEONLY:
        msg = "already loaded";
        type = X_INFO;
        break;
    case LDR_MISMATCH:
        msg = "module requirement mismatch";
        break;
    case LDR_BADUSAGE:
        msg = "invalid argument(s) to LoadModule()";
        break;
    case LDR_INVALID:
        msg = "invalid module";
        break;
    case LDR_BADOS:
        msg = "module doesn't support this OS";
        break;
    case LDR_MODSPECIFIC:
        msg = "module-specific error";
        break;
    default:
        msg = "unknown error";
    }
    if (name)
        LogMessage(type, "%s: Failed to load module \"%s\" (%s, %d)\n",
                   name, modname, msg, errmin);
    else
        LogMessage(type, "Failed to load module \"%s\" (%s, %d)\n",
                   modname, msg, errmin);
}

/* Given a module path or file name, return the module's canonical name */
static char *
LoaderGetCanonicalName(const char *modname, PatternPtr patterns)
{
    const char *s;
    int len;
    PatternPtr p;
    regmatch_t match[2];

    /* Strip off any leading path */
    s = strrchr(modname, '/');
    if (s == NULL)
        s = modname;
    else
        s++;

    /* Find the first regex that is matched */
    for (p = patterns; p->pattern; p++)
        if (regexec(&p->rex, s, 2, match, 0) == 0 && match[1].rm_so != -1) {
            len = match[1].rm_eo - match[1].rm_so;
            char *str = calloc(1, len + 1);
            if (!str)
                return NULL;
            strncpy(str, s + match[1].rm_so, len);
            str[len] = '\0';
            return str;
        }

    /* If there is no match, return the whole name minus the leading path */
    return strdup(s);
}

/*
 * Return the module version information.
 */
unsigned long
LoaderGetModuleVersion(ModuleDescPtr mod)
{
    if (!mod || mod == (ModuleDescPtr) 1 || !mod->VersionInfo)
        return 0;

    return MODULE_VERSION_NUMERIC(mod->VersionInfo->majorversion,
                                  mod->VersionInfo->minorversion,
                                  mod->VersionInfo->patchlevel);
}

/* ModuleUnloadResult LoaderUnload(const char *, void *, const XF86ModuleVersionInfo *);
 * This is implemented in loader.c */

/* Iterate all loaded ModuleOwner records.
 * Calls iter(owner, data) for each owner in moduleLoadedList.
 * Returns FALSE if iter returns FALSE to stop early, TRUE if completed. */
Bool
LoaderIterateModuleOwners(ModuleOwnerIterator iter, void *data)
{
    ModuleOwnerPtr owner;
    Bool result = TRUE;

    if (iter == NULL)
        return FALSE;

    /* The callback may unload and destroy the current owner. Cache the
     * next list entry before invoking it; callbacks must not remove any
     * other owner from the list. */
    ModuleOwnerPtr next_owner;
    xorg_list_for_each_entry_safe(owner, next_owner, &moduleLoadedList, loaded_list) {
        if (!iter(owner, data)) {
            result = FALSE;
            break;
        }
    }
    return result;
}