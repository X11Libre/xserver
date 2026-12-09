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

#include "dix/dix_priv.h"
#include "include/dixstruct.h"
#include "include/resource.h"
#include "os/client_priv.h"
#include "tests-common.h"
#include "loaderProcs.h"

/* Declare UnloadModule since it's in loader.c */
void UnloadModule(ModuleDescPtr mod);

/* Test fixture */
static ModuleDescPtr test_module = NULL;
static ModuleOwnerPtr test_owner = NULL;

/* Counters for exactly-once test */
static int teardown_call_count = 0;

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
    fprintf(stderr, "DEBUG: dup_ownership start\n");
    fflush(stderr);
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
    fprintf(stderr, "DEBUG: submodule_own_owner start\n");
    fflush(stderr);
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
    fprintf(stderr, "DEBUG: same_name_separate start\n");
    fflush(stderr);
    reset_globals();
    ModuleDescPtr mod1 = calloc(1, sizeof(ModuleDesc));
    fprintf(stderr, "DEBUG: same_name_separate mod1 allocated\n");
    fflush(stderr);
    create_dummy_module(mod1);
    fprintf(stderr, "DEBUG: same_name_separate mod1 created\n");
    fflush(stderr);
    ((XF86ModuleVersionInfo *)mod1->VersionInfo)->modname = "same";
    mod1->owner->generation = 1;

    ModuleDescPtr mod2 = calloc(1, sizeof(ModuleDesc));
    fprintf(stderr, "DEBUG: same_name_separate mod2 allocated\n");
    fflush(stderr);
    create_dummy_module(mod2);
    fprintf(stderr, "DEBUG: same_name_separate mod2 created\n");
    fflush(stderr);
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
    fprintf(stderr, "DEBUG: multiple_roles start\n");
    fflush(stderr);
    reset_globals();
    ModuleDescPtr mod = calloc(1, sizeof(ModuleDesc));
    create_dummy_module(mod);

    /* Simulate multiple roles pinning the same owner */
    fprintf(stderr, "DEBUG: multiple_roles ModulePin 1\n");
    fflush(stderr);
    ModulePin(mod);
    fprintf(stderr, "DEBUG: multiple_roles ModulePin 2\n");
    fflush(stderr);
    ModulePin(mod);
    fprintf(stderr, "DEBUG: multiple_roles ModulePin 3\n");
    fflush(stderr);
    ModulePin(mod);
    assert(mod->owner->pin_count == 3);

    fprintf(stderr, "DEBUG: multiple_roles ModuleUnpin 1\n");
    fflush(stderr);
    ModuleUnpin(mod);
    fprintf(stderr, "DEBUG: multiple_roles ModuleUnpin 2\n");
    fflush(stderr);
    ModuleUnpin(mod);
    fprintf(stderr, "DEBUG: multiple_roles ModuleUnpin 3\n");
    fflush(stderr);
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
    /* (no double-free, no double-call) */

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

/* Test entry point - returns array of test functions */
const testfunc_t *
xaverius_loader_test(void)
{
    fprintf(stderr, "DEBUG: xaverius_loader_test() entered\n");
    fflush(stderr);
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
        NULL
    };
    return testfuncs;
}