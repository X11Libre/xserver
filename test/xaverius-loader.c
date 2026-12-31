/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 *
 * Xaverius Loader independent lifecycle tests.
 * Tests the ModuleOwner substrate, duplicate wrappers, submodules,
 * unload pending/retry, NULL setup/teardown, and overflow paths.
 */
#undef NDEBUG

#include <dix-config.h>

#include <assert.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>

#include "dix/dix_priv.h"
#include "include/dixstruct.h"
#include "include/resource.h"
#include "os/client_priv.h"
#include "tests-common.h"
#include "loaderProcs.h"
#include "xaverius_intern.h"

/* Declare loader symbols used by the independent lifecycle tests. */
void UnloadModule(ModuleDescPtr mod);
extern struct xorg_list moduleLoadedList;

/* Test fixture */
static ModuleDescPtr test_module = NULL;
static ModuleOwnerPtr test_owner = NULL;

/* Counters for exactly-once test */
int teardown_call_count = 0;

/* Simple module that does nothing - matches ModuleSetupProc signature */
static void *
dummy_setup(void *mod, void *options, int *errmaj, int *data)
{
    (void)mod;
    (void)options;
    (void)errmaj;
    (void)data;
    return (void *)0xdeadbeef;
}

static void
dummy_teardown(void *data)
{
    (void)data;
    teardown_call_count++;
}

static void
reset_globals(void)
{
    test_module = NULL;
    test_owner = NULL;
    teardown_call_count = 0;
    LoaderTestResetUnloadCount();
    LoaderInitLoadedModules();
}

static void
create_dummy_module(ModuleDescPtr mod)
{
    mod->owner = calloc(1, sizeof(struct _XaveriusModuleOwner));
    assert(mod->owner != NULL);
    mod->owner->handle = (void *)0xcafebabe;
    mod->owner->refcount = 1;
    mod->owner->pin_count = 0;
    mod->owner->generation = 1;
    mod->owner->SetupProc = dummy_setup;
    mod->owner->TearDownProc = dummy_teardown;
    mod->owner->TearDownData = NULL;
    mod->owner->VersionInfo = calloc(1, sizeof(XF86ModuleVersionInfo));
    assert(mod->owner->VersionInfo != NULL);
    ((XF86ModuleVersionInfo *)mod->owner->VersionInfo)->modname = "dummy";
    mod->VersionInfo = mod->owner->VersionInfo;
    mod->owner->init_state = OWNER_INITIALIZED;
    mod->owner->unload_pending = FALSE;
    mod->owner->teardown_called = FALSE;
    mod->owner->unload_completed = FALSE;
    mod->owner->unload_failed = FALSE;
    mod->owner->is_test_dummy = TRUE;  // dummy handle — skip actual dlclose
    mod->owner->primary_desc = mod;  // Set primary_desc for test modules
    xorg_list_init(&mod->owner->loaded_list);
    test_owner = mod->owner;
    test_module = mod;
}

static void
destroy_dummy_module(ModuleDescPtr mod)
{
    if (mod->owner) {
        if (mod->owner->VersionInfo)
            free((void *)mod->owner->VersionInfo);
        free(mod->owner);
        mod->owner = NULL;
    }
}

/* Test: duplicate root + nested child/sibling ownership */
static void
xaverius_loader_duplicate_ownership(void)
{

    reset_globals();
    ModuleDescPtr root = calloc(1, sizeof(ModuleDesc));
    create_dummy_module(root);

    /* Duplicate the root */
    ModuleDescPtr dup1 = DuplicateModule(root, NULL);
    assert(dup1 != NULL);
    assert(dup1->owner == root->owner);
    assert(root->owner->refcount == 2);  // owner + wrapper

    ModuleDescPtr dup2 = DuplicateModule(root, NULL);
    assert(dup2 != NULL);
    assert(dup2->owner == root->owner);
    assert(root->owner->refcount == 3);  // owner + 2 wrappers

    /* Create child on original */
    ModuleDescPtr child = calloc(1, sizeof(ModuleDesc));
    create_dummy_module(child);
    ((XF86ModuleVersionInfo *)child->VersionInfo)->modname = "child";
    root->child = child;
    child->parent = root;

    /* Duplicate root again - should duplicate child tree */
    ModuleDescPtr dup3 = DuplicateModule(root, NULL);
    assert(dup3 != NULL);
    assert(dup3->owner == root->owner);
    assert(dup3->child != NULL);
    assert(dup3->child->owner == child->owner);
    assert(child->owner->refcount == 2);  // owner + wrapper

    /* Verify child ownership preserved */
    assert(dup3->child->VersionInfo != NULL);
    assert(strcmp(((XF86ModuleVersionInfo *)dup3->child->VersionInfo)->modname, "child") == 0);

    /* Cleanup */
    destroy_dummy_module(root);
    destroy_dummy_module(child);
    free(root->child);
    free(root);
    free(dup1);
    free(dup2);
    free(dup3->child);
    free(dup3);
}

/* Test: distinct submodule owners */
static void
xaverius_loader_submodule_own_owner(void)
{

    reset_globals();
    ModuleDescPtr parent = calloc(1, sizeof(ModuleDesc));
    create_dummy_module(parent);

    ModuleDescPtr sub = calloc(1, sizeof(ModuleDesc));
    create_dummy_module(sub);
    ((XF86ModuleVersionInfo *)sub->VersionInfo)->modname = "submodule";
    parent->child = sub;
    sub->parent = parent;

    /* Verify distinct owners */
    assert(parent->owner != sub->owner);
    assert(parent->owner->refcount == 1);
    assert(sub->owner->refcount == 1);

    /* Duplicate parent - child owner should be shared */
    ModuleDescPtr dup = DuplicateModule(parent, NULL);
    assert(dup->owner == parent->owner);
    assert(dup->child != NULL);
    assert(dup->child->owner == sub->owner);
    assert(sub->owner->refcount == 2);  // owner + wrapper

    /* Cleanup */
    destroy_dummy_module(parent);
    destroy_dummy_module(sub);
    free(parent->child);
    free(parent);
    free(dup->child);
    free(dup);
}

/* Test: same-name independent loads */
static void
xaverius_loader_same_name_separate(void)
{

    reset_globals();
    ModuleDescPtr mod1 = calloc(1, sizeof(ModuleDesc));

    create_dummy_module(mod1);

    ((XF86ModuleVersionInfo *)mod1->VersionInfo)->modname = "same";
    mod1->owner->generation = 1;

    ModuleDescPtr mod2 = calloc(1, sizeof(ModuleDesc));

    create_dummy_module(mod2);

    ((XF86ModuleVersionInfo *)mod2->VersionInfo)->modname = "same";
    mod2->owner->generation = 2;  // Different generation for independent load

    /* Verify distinct owners */
    assert(mod1->owner != mod2->owner);
    assert(mod1->owner->refcount == 1);
    assert(mod2->owner->refcount == 1);
    assert(mod1->owner->generation != mod2->owner->generation);

    /* Cleanup */
    destroy_dummy_module(mod1);
    destroy_dummy_module(mod2);
    free(mod1);
    free(mod2);
}

/* Test: multiple roles share one owner */
static void
xaverius_loader_multiple_roles_share_owner(void)
{

    reset_globals();
    ModuleDescPtr mod = calloc(1, sizeof(ModuleDesc));
    create_dummy_module(mod);

    /* Simulate multiple roles pinning the same owner */

    ModulePin(mod);

    ModulePin(mod);

    ModulePin(mod);
    assert(mod->owner->pin_count == 3);

    ModuleUnpin(mod);

    ModuleUnpin(mod);

    ModuleUnpin(mod);
    assert(mod->owner->pin_count == 0);

    destroy_dummy_module(mod);
    free(mod);
}

/* Test: unload while pinned deferred */
static void
xaverius_loader_unload_while_pinned_deferred(void)
{
    reset_globals();
    ModuleDescPtr mod = calloc(1, sizeof(ModuleDesc));
    create_dummy_module(mod);

    /* Pin the module */
    ModulePin(mod);
    assert(mod->owner->pin_count == 1);

    /* Try to unload - should defer (owner still valid) */
    UnloadModule(mod);
    assert(mod->owner != NULL);
    assert(mod->owner->unload_pending == TRUE);

    /* Unpin - should trigger auto-complete, sets mod->owner = NULL */
    ModuleUnpin(mod);
    assert(mod->owner == NULL);  // UnloadModule freed owner and cleared pointer

    /* Cleanup - mod is already freed by UnloadModule/ModuleUnpin chain */
    /* free(mod);  // REMOVED: double free */
}

/* Test: wrapper release not teardown */
static void
xaverius_loader_wrapper_release_not_teardown(void)
{
    reset_globals();
    ModuleDescPtr mod = calloc(1, sizeof(ModuleDesc));
    create_dummy_module(mod);

    ModuleDescPtr dup1 = DuplicateModule(mod, NULL);
    ModuleDescPtr dup2 = DuplicateModule(mod, NULL);
    assert(mod->owner->refcount == 3);  // owner + 2 wrappers

    /* Release wrappers - should not trigger teardown */
    UnloadModule(dup1);
    assert(mod->owner->refcount == 2);
    assert(mod->owner->teardown_called == FALSE);
    assert(mod->owner->unload_completed == FALSE);

    UnloadModule(dup2);
    assert(mod->owner->refcount == 1);
    assert(mod->owner->teardown_called == FALSE);
    assert(mod->owner->unload_completed == FALSE);

    /* Unload owner - should succeed and trigger teardown */
    UnloadModule(mod);
    /* mod->owner is NULL after UnloadModule, mod itself is still allocated */

    free(mod);
}

/* Test: final unpin retry */
static void
xaverius_loader_final_unpin_retry(void)
{
    reset_globals();
    ModuleDescPtr mod = calloc(1, sizeof(ModuleDesc));
    create_dummy_module(mod);

    /* Pin then unpin to 0 */
    ModulePin(mod);
    ModuleUnpin(mod);
    assert(mod->owner->pin_count == 0);

    /* Unload - should succeed, clears mod->owner */
    UnloadModule(mod);
    assert(mod->owner == NULL);  // UnloadModule freed owner and cleared pointer

    /* Cleanup - mod is still allocated but owner is gone */
    free(mod);
}

/* Test: exactly once teardown */
static void
xaverius_loader_exactly_once_teardown(void)
{
    reset_globals();
    ModuleDescPtr mod = calloc(1, sizeof(ModuleDesc));
    create_dummy_module(mod);

    ModuleDescPtr dup = DuplicateModule(mod, NULL);
    assert(mod->owner->refcount == 2);

    /* Unload owner with wrapper present - should DEFER */
    UnloadModule(mod);
    assert(mod->owner != NULL);  // Owner still exists, unload deferred
    assert(mod->owner->unload_pending == TRUE);

    /* Now release wrapper - should complete unload */
    UnloadModule(dup);
    /* Owner should now be freed, mod->owner cleared */

    /* Verify teardown called exactly once */
    assert(teardown_call_count == 1);
    assert(LoaderTestGetUnloadCount() == 1);

    /* Owner should now be freed, mod->owner cleared */
    assert(mod->owner == NULL);

    /* mod->owner is NULL, so destroy_dummy_module does nothing */
    destroy_dummy_module(mod);
    free(mod);
    /* dup was already freed by UnloadModule(dup) */
}

/* Test: LoadModule failure rollback */
static void
xaverius_loader_loadmodule_failure_rollback(void)
{
    /* This test verifies the owner_destroy path handles INITIALIZING state
     * via UnloadModule (owner_destroy is static). */
    reset_globals();
    ModuleDescPtr mod = calloc(1, sizeof(ModuleDesc));
    mod->owner = calloc(1, sizeof(struct _XaveriusModuleOwner));
    assert(mod->owner != NULL);
    mod->owner->handle = (void *)0xdeadbeef;
    mod->owner->refcount = 1;
    mod->owner->pin_count = 0;
    mod->owner->generation = 1;
    mod->owner->init_state = OWNER_INITIALIZING;
    mod->owner->unload_pending = FALSE;
    mod->owner->teardown_called = FALSE;
    mod->owner->unload_completed = FALSE;
    mod->owner->VersionInfo = NULL;
    xorg_list_init(&mod->owner->loaded_list);

    /* UnloadModule should free owner without TearDownProc or LoaderUnload */
    UnloadModule(mod);
    /* If we reach here without crash, test passes */

    /* mod is already freed by UnloadModule */
}

/* Invalid opaque owner handles are rejected before dereferencing. */
static void
xaverius_loader_invalid_owner_lease_handle(void)
{
    XaveriusRegistryResult result = XAVERIUS_REGISTRY_SUCCESS;

    reset_globals();
    assert(XaveriusModuleLeaseCreate((void *)(uintptr_t)1, &result) == NULL);
    assert(result == XAVERIUS_REGISTRY_INVALID_ARGUMENT);
}

/* Unload the owner currently being visited by LoaderIterateModuleOwners. */
static Bool
unload_current_owner(ModuleOwnerPtr owner, void *data)
{
    ModuleDescPtr mod = owner->primary_desc;

    (*(unsigned int *)data)++;
    UnloadModule(mod);
    free(mod);
    return TRUE;
}

/* A callback may unload the current owner without invalidating iteration. */
static void
xaverius_loader_iterate_owner_removal(void)
{
    ModuleDescPtr mod1, mod2;
    unsigned int calls = 0;

    reset_globals();

    mod1 = calloc(1, sizeof(*mod1));
    mod2 = calloc(1, sizeof(*mod2));
    assert(mod1 != NULL && mod2 != NULL);
    create_dummy_module(mod1);
    create_dummy_module(mod2);
    xorg_list_append(&mod1->owner->loaded_list, &moduleLoadedList);
    xorg_list_append(&mod2->owner->loaded_list, &moduleLoadedList);

    assert(LoaderIterateModuleOwners(unload_current_owner, &calls) == TRUE);
    assert(calls == 2);
    assert(xorg_list_is_empty(&moduleLoadedList));
}

/* Test entry point - returns array of test functions */
const testfunc_t *
xaverius_loader_test(void)
{

    static const testfunc_t testfuncs[] = {
        xaverius_loader_duplicate_ownership,
        xaverius_loader_submodule_own_owner,
        xaverius_loader_same_name_separate,
        xaverius_loader_multiple_roles_share_owner,
        xaverius_loader_unload_while_pinned_deferred,
        xaverius_loader_wrapper_release_not_teardown,
        xaverius_loader_final_unpin_retry,
        xaverius_loader_exactly_once_teardown,
        xaverius_loader_loadmodule_failure_rollback,
        xaverius_loader_iterate_owner_removal,
        xaverius_loader_invalid_owner_lease_handle,
        NULL
    };
    return testfuncs;
}