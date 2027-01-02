/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 *
 * Xaverius PhysicalDevice Registry unit tests (integrated into test/tests).
 */
#undef NDEBUG

#include <dix-config.h>

#include <assert.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <pthread.h>

#include "dix/dix_priv.h"
#include "dix/resource_priv.h"
#include "include/dixstruct.h"
#include "include/resource.h"
#include "os/client_priv.h"
#include "tests-common.h"
#include "xaverius_priv.h"
#include "xaverius_intern.h"

extern struct xorg_list moduleLoadedList;

static int test_retain_calls;
static int test_release_calls;
static int test_quiesce_calls;
static int test_lease_acquire_calls;
static int test_lease_release_calls;
static int snapshot_calls;
static int snapshot_result_mode;

/* Test fixture module with owner for lease creation */
static ModuleDescPtr test_fixture_module = NULL;
static ModuleOwnerPtr test_fixture_owner = NULL;

/* Test fixture lease: allocated via real API, managed by server refcount. */
static XaveriusModuleLease *test_lease = NULL;
static XaveriusRegistryResult test_lease_create_result;

static XaveriusModuleRole *
test_find_module_role_by_generation(uint64_t generation)
{
    XaveriusModuleRole *role;

    xorg_list_for_each_entry(role, &xaverius_module_roles, list) {
        if (role->role_generation == generation) {
            return role;
        }
    }
    return NULL;
}

static XaveriusModuleLease *
test_find_module_lease_for_owner(ModuleOwnerPtr owner)
{
    struct _XaveriusModuleLease *lease;

    if (owner == NULL || xaverius_module_lease_count == 0) {
        return NULL;
    }

    xorg_list_for_each_entry(lease, &xaverius_module_leases, list) {
        if (lease->module_owner == owner) {
            return (XaveriusModuleLease *)lease;
        }
    }
    return NULL;
}

/* Create a dummy module with owner for testing (similar to xaverius-loader.c). */
static void
create_test_dummy_module(ModuleDescPtr mod)
{
    mod->owner = calloc(1, sizeof(struct _ModuleOwner));
    assert(mod->owner != NULL);
    mod->owner->handle = (void *)0xcafebabe;
    mod->owner->refcount = 1;
    mod->owner->pin_count = 0;
    mod->owner->generation = 1;
    mod->owner->SetupProc = NULL;
    mod->owner->TearDownProc = NULL;
    mod->owner->TearDownData = NULL;
    mod->owner->VersionInfo = calloc(1, sizeof(XF86ModuleVersionInfo));
    assert(mod->owner->VersionInfo != NULL);
    ((XF86ModuleVersionInfo *)mod->owner->VersionInfo)->modname = "test_fixture";
    mod->VersionInfo = mod->owner->VersionInfo;
    mod->owner->init_state = OWNER_INITIALIZED;
    mod->owner->unload_pending = FALSE;
    mod->owner->teardown_called = FALSE;
    mod->owner->unload_completed = FALSE;
    mod->owner->unload_failed = FALSE;
    mod->owner->is_test_dummy = TRUE;
    mod->owner->primary_desc = mod;
    xorg_list_init(&mod->owner->loaded_list);
    test_fixture_owner = mod->owner;
    test_fixture_module = mod;
}

static void
destroy_test_dummy_module(ModuleDescPtr mod)
{
    if (mod->owner != NULL) {
        if (!xorg_list_is_empty(&mod->owner->loaded_list)) {
            xorg_list_del(&mod->owner->loaded_list);
        }
        free(mod->owner);
        mod->owner = NULL;
    }
    free((void *)mod->VersionInfo);
    free(mod);
}

/* Ordered event log for tracking release sequence */
#define MAX_EVENTS 32
static struct {
    const char *event;
    int count;
} test_events[MAX_EVENTS];
static int test_event_count;

static void test_event_log(const char *event)
{
    if (test_event_count < MAX_EVENTS) {
        test_events[test_event_count].event = event;
        test_events[test_event_count].count = 1;
        test_event_count++;
    }
}

static XaveriusBackendResult
test_query_snapshot_ok(struct _XaveriusDeviceBackendBinding *binding,
                       XaveriusPhysicalDeviceSnapshot *out)
{
    (void)binding;
    snapshot_calls++;
    if (snapshot_result_mode != XAVERIUS_BACKEND_SUCCESS)
        return snapshot_result_mode;
    out->size = 16;
    out->data = calloc(1, out->size);
    assert(out->data != NULL);
    return XAVERIUS_BACKEND_SUCCESS;
}

static XaveriusBackendResult
test_query_snapshot_bad(struct _XaveriusDeviceBackendBinding *binding,
                        XaveriusPhysicalDeviceSnapshot *out)
{
    (void)binding;
    snapshot_calls++;
    out->data = NULL;
    out->size = 0;
    return XAVERIUS_BACKEND_SUCCESS;
}

static XaveriusBackendResult
test_query_snapshot_fail(struct _XaveriusDeviceBackendBinding *binding,
                         XaveriusPhysicalDeviceSnapshot *out)
{
    (void)binding;
    (void)out;
    snapshot_calls++;
    return XAVERIUS_BACKEND_EXECUTION_FAILURE;
}

static void
counting_retain(XaveriusModuleRole *role)
{
    (void)role;
    test_retain_calls++;
}

static void
counting_release(XaveriusModuleRole *role)
{
    (void)role;
    test_release_calls++;
    test_event_log("role_resource_release");
}

static XaveriusModuleQuiescenceResult
counting_quiesce(XaveriusModuleRole *role)
{
    (void)role;
    test_quiesce_calls++;
    return XAVERIUS_MODULE_QUIESCE_SUCCESS;
}

static XaveriusModuleQuiescenceResult
quiesce_failure(XaveriusModuleRole *role)
{
    (void)role;
    test_quiesce_calls++;
    return XAVERIUS_MODULE_QUIESCE_FAILURE;
}

static XaveriusModuleQuiescenceResult
quiesce_pending(XaveriusModuleRole *role)
{
    (void)role;
    test_quiesce_calls++;
    return XAVERIUS_MODULE_QUIESCE_PENDING;
}

static void
reset_hook_counts(void)
{
    test_retain_calls = 0;
    test_release_calls = 0;
    test_quiesce_calls = 0;
    test_lease_acquire_calls = 0;
    test_lease_release_calls = 0;

    /* Do not destroy the fixture here: role and owner references must be
     * retired in order. Each test's RegistryFini and the next fixture setup
     * perform that cleanup after verifying no role still references it. */
}

/* Create a test lease using the real API with a proper test module fixture.
 * Cleans up any previous fixture/lease first for clean state. */
static void
create_test_lease(void)
{
    /* RegistryFini may already have freed the previous lease. Check
     * membership before dereferencing the saved test pointer. */
    if (test_lease != NULL) {
        bool found = false;
        if (xaverius_module_lease_count != 0) {
            XaveriusModuleLease *lease;
            xorg_list_for_each_entry(lease, &xaverius_module_leases, list) {
                if (lease == test_lease) {
                    found = true;
                    break;
                }
            }
        }
        if (found) {
            if (xaverius_module_role_count != 0) {
                XaveriusModuleRole *role;
                xorg_list_for_each_entry(role, &xaverius_module_roles, list) {
                    assert(role->module_lease != test_lease);
                    assert(role->module_owner != test_fixture_owner);
                }
            }
            assert(test_lease->refcount <= 1);
            if (test_lease->owner_ref_released) {
                assert(test_lease->refcount == 0);
            } else if (test_lease->refcount == 1) {
                XaveriusRegistryResult res = XaveriusModuleLeaseRelease(test_lease);
                assert(res == XAVERIUS_REGISTRY_SUCCESS);
            }
        }
        test_lease = NULL;
    }
    if (test_fixture_module != NULL && xaverius_module_role_count != 0) {
        XaveriusModuleRole *role;
        xorg_list_for_each_entry(role, &xaverius_module_roles, list) {
            assert(role->module_owner != test_fixture_owner);
        }
    }
    if (test_fixture_module != NULL && test_fixture_module->owner != NULL) {
        assert(test_find_module_lease_for_owner(test_fixture_module->owner) == NULL);
    }
    if (test_fixture_module) {
        destroy_test_dummy_module(test_fixture_module);
        test_fixture_module = NULL;
        test_fixture_owner = NULL;
    }

    test_fixture_module = calloc(1, sizeof(ModuleDesc));
    assert(test_fixture_module != NULL);
    create_test_dummy_module(test_fixture_module);
    LoaderInitLoadedModules();  /* Ensure module list is initialized */
    xorg_list_append(&test_fixture_owner->loaded_list, &moduleLoadedList);

    test_lease_create_result = XAVERIUS_REGISTRY_SUCCESS;
    test_lease = XaveriusModuleLeaseCreate(test_fixture_owner, &test_lease_create_result);
    assert(test_lease != NULL);
    assert(test_lease_create_result == XAVERIUS_REGISTRY_SUCCESS);
    assert(test_lease->refcount == 1);  /* owner only */
    assert(test_lease->module_owner == test_fixture_owner);  /* lease owns the owner pin */
    /* The lease allocation remains tracked until RegistryFini. */
}

static void
make_valid_desc(XaveriusModuleRoleDescriptor *desc, const char *owner_key)
{
    bool lease_found = false;

    if (test_lease != NULL && xaverius_module_lease_count != 0) {
        XaveriusModuleLease *lease;
        xorg_list_for_each_entry(lease, &xaverius_module_leases, list) {
            if (lease == test_lease) {
                lease_found = true;
                break;
            }
        }
    }
    if (!lease_found) {
        test_lease = NULL;
    }

    memset(desc, 0, sizeof(*desc));
    desc->struct_size = sizeof(*desc);
    desc->abi_version = XAVERIUS_MODULE_ROLE_DESCRIPTOR_ABI_VERSION;
    desc->owner_key = owner_key;
    desc->module_lease = test_lease;
    desc->retain_module_role = counting_retain;
    desc->release_module_role = counting_release;
    desc->quiesce_module_role = counting_quiesce;
}

static void
xaverius_module_role_descriptor_validation(void)
{
    XaveriusModuleRoleDescriptor valid_desc;
    make_valid_desc(&valid_desc, "test-role");

    assert(xaverius_module_role_descriptor_validate(&valid_desc) == XAVERIUS_REGISTRY_SUCCESS);
    assert(xaverius_module_role_descriptor_validate(NULL) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);

    {
        XaveriusModuleRoleDescriptor d = valid_desc;
        d.struct_size = sizeof(XaveriusModuleRoleDescriptor) - 1;
        assert(xaverius_module_role_descriptor_validate(&d) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);
    }
    {
        XaveriusModuleRoleDescriptor d = valid_desc;
        d.struct_size = sizeof(XaveriusModuleRoleDescriptor) + 1;
        assert(xaverius_module_role_descriptor_validate(&d) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);
    }
    {
        XaveriusModuleRoleDescriptor d = valid_desc;
        d.abi_version = XAVERIUS_MODULE_ROLE_DESCRIPTOR_ABI_VERSION + 1;
        assert(xaverius_module_role_descriptor_validate(&d) == XAVERIUS_REGISTRY_UNSUPPORTED);
    }
    {
        XaveriusModuleRoleDescriptor d = valid_desc;
        d.owner_key = NULL;
        assert(xaverius_module_role_descriptor_validate(&d) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);
        d = valid_desc;
        d.owner_key = "";
        assert(xaverius_module_role_descriptor_validate(&d) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);
    }
    {
        XaveriusModuleRoleDescriptor d = valid_desc;
        d.retain_module_role = NULL;
        assert(xaverius_module_role_descriptor_validate(&d) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);
        d = valid_desc;
        d.release_module_role = NULL;
        assert(xaverius_module_role_descriptor_validate(&d) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);
        d = valid_desc;
        d.quiesce_module_role = NULL;
        assert(xaverius_module_role_descriptor_validate(&d) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);
    }
}

static void
xaverius_module_lease_invalid_handle(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = (XaveriusModuleRole *)(uintptr_t)1;
    XaveriusModuleLease *invalid_lease = (XaveriusModuleLease *)(uintptr_t)1;
    int retain_calls = test_retain_calls;

    assert(XaveriusModuleLeaseRetain(invalid_lease) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);
    assert(XaveriusModuleLeaseRelease(invalid_lease) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){
        .struct_size = sizeof(XaveriusRegistryCreateInfo),
        .abi_version = 1,
        .ddx_binding_preference_owner_keys = NULL,
        .ddx_binding_preference_count = 0
    }) == true);

    make_valid_desc(&desc, "invalid-lease");
    desc.module_lease = invalid_lease;
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);
    assert(role == NULL);
    assert(test_retain_calls == retain_calls);

    assert(XaveriusModuleRoleCreate(&desc, NULL) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);
    XaveriusRegistryFini();
}

struct module_role_exec_ref_test_state {
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    XaveriusModuleRole *role;
    bool acquired;
    bool failed;
    bool release;
};

static void *
module_role_exec_ref_test_worker(void *arg)
{
    struct module_role_exec_ref_test_state *state = arg;

    if (!XaveriusModuleRoleAcquireExecRef(state->role)) {
        pthread_mutex_lock(&state->mutex);
        state->failed = true;
        pthread_cond_signal(&state->cond);
        pthread_mutex_unlock(&state->mutex);
        return NULL;
    }

    pthread_mutex_lock(&state->mutex);
    state->acquired = true;
    pthread_cond_signal(&state->cond);
    while (!state->release) {
        pthread_cond_wait(&state->cond, &state->mutex);
    }
    pthread_mutex_unlock(&state->mutex);

    XaveriusModuleRoleReleaseExecRef(state->role);
    return NULL;
}

static void
xaverius_module_role_exec_ref_close_race(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    struct module_role_exec_ref_test_state state = { 0 };
    pthread_t worker;
    XaveriusModuleQuiescenceResult qr;
    int quiesce_calls = test_quiesce_calls;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){
        .struct_size = sizeof(XaveriusRegistryCreateInfo),
        .abi_version = 1,
        .ddx_binding_preference_owner_keys = NULL,
        .ddx_binding_preference_count = 0
    }) == true);

    make_valid_desc(&desc, "permanent-exec-ref");
    desc.module_lease = NULL;
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role != NULL);

    assert(pthread_mutex_init(&state.mutex, NULL) == 0);
    assert(pthread_cond_init(&state.cond, NULL) == 0);
    state.role = role;
    assert(pthread_create(&worker, NULL, module_role_exec_ref_test_worker, &state) == 0);

    pthread_mutex_lock(&state.mutex);
    while (!state.acquired && !state.failed) {
        pthread_cond_wait(&state.cond, &state.mutex);
    }
    pthread_mutex_unlock(&state.mutex);
    assert(state.acquired);
    assert(!state.failed);

    XaveriusRegistryBeginShutdown();
    XaveriusModuleRoleAdmissionClose(role);
    assert(!XaveriusModuleRoleAcquireExecRef(role));

    /* The quiesce hook must run even while an accepted callback is active.
     * Its SUCCESS is held as PENDING until the execution reference drains. */
    qr = XaveriusModuleRoleQuiesce(role);
    assert(qr == XAVERIUS_MODULE_QUIESCE_PENDING);
    assert(test_quiesce_calls == quiesce_calls + 1);

    pthread_mutex_lock(&state.mutex);
    state.release = true;
    pthread_cond_signal(&state.cond);
    pthread_mutex_unlock(&state.mutex);
    assert(pthread_join(worker, NULL) == 0);
    assert(role->exec_ref == 0);

    /* A successful quiesce is terminal; do not call the DDX hook a second time. */
    qr = XaveriusModuleRoleQuiesce(role);
    assert(qr == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(test_quiesce_calls == quiesce_calls + 1);

    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusRegistryFinalizeModuleRoleShutdown(role) == XAVERIUS_REGISTRY_SUCCESS);
    XaveriusRegistryFini();

    pthread_cond_destroy(&state.cond);
    pthread_mutex_destroy(&state.mutex);
}

struct module_role_fini_race_state {
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    XaveriusModuleRole *role;
    bool hook_entered;
    bool caller_released;
    XaveriusRegistryResult release_result;
};

static struct module_role_fini_race_state *module_role_fini_race_state;

static XaveriusModuleQuiescenceResult
module_role_fini_race_quiesce(XaveriusModuleRole *role)
{
    struct module_role_fini_race_state *state = module_role_fini_race_state;

    assert(state != NULL);
    assert(role == state->role);
    pthread_mutex_lock(&state->mutex);
    state->hook_entered = true;
    pthread_cond_signal(&state->cond);
    while (!state->caller_released) {
        pthread_cond_wait(&state->cond, &state->mutex);
    }
    pthread_mutex_unlock(&state->mutex);
    return XAVERIUS_MODULE_QUIESCE_SUCCESS;
}

static void *
module_role_fini_race_worker(void *arg)
{
    struct module_role_fini_race_state *state = arg;

    pthread_mutex_lock(&state->mutex);
    while (!state->hook_entered) {
        pthread_cond_wait(&state->cond, &state->mutex);
    }
    pthread_mutex_unlock(&state->mutex);

    state->release_result =
        XaveriusModuleRoleRelease(state->role, state->role->role_generation);

    pthread_mutex_lock(&state->mutex);
    state->caller_released = true;
    pthread_cond_signal(&state->cond);
    pthread_mutex_unlock(&state->mutex);
    return NULL;
}

static void
xaverius_registry_fini_retains_role_during_quiesce(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    struct module_role_fini_race_state state = { 0 };
    pthread_t worker;
    int release_calls = test_release_calls;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){
        .struct_size = sizeof(XaveriusRegistryCreateInfo),
        .abi_version = 1
    }));
    make_valid_desc(&desc, "fini-race-role");
    desc.module_lease = NULL;
    desc.quiesce_module_role = module_role_fini_race_quiesce;
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    assert(pthread_mutex_init(&state.mutex, NULL) == 0);
    assert(pthread_cond_init(&state.cond, NULL) == 0);
    state.role = role;
    module_role_fini_race_state = &state;
    assert(pthread_create(&worker, NULL, module_role_fini_race_worker, &state) == 0);

    XaveriusRegistryFini();

    assert(pthread_join(worker, NULL) == 0);
    assert(state.release_result == XAVERIUS_REGISTRY_SUCCESS);
    assert(test_release_calls == release_calls + 1);
    assert(xaverius_module_role_count == 0);
    assert(xorg_list_is_empty(&xaverius_module_roles));
    module_role_fini_race_state = NULL;

    /* Fini must leave the registry restartable, not merely idempotently
     * initialized while shutdown remains set. */
    assert(XaveriusRegistryBeginShutdown());
    XaveriusRegistryFini();
    assert(XaveriusRegistryInit(NULL));

    pthread_cond_destroy(&state.cond);
    pthread_mutex_destroy(&state.mutex);
}

static void
xaverius_identity_comparison(void)
{
    {
        XaveriusDeviceIdentity a = { 0 };
        XaveriusDeviceIdentity b = { 0 };
        a.domain = 0; a.bus = 1; a.device = 0; a.function = 0;
        b = a;
        assert(xaverius_identity_equal(&a, &b));
        b.function = 1;
        assert(!xaverius_identity_equal(&a, &b));
    }

    {
        XaveriusDeviceIdentity a = { 0 };
        XaveriusDeviceIdentity b = { 0 };
        a.drm_major = 226; a.drm_minor = 0;
        b = a;
        assert(xaverius_identity_equal(&a, &b));
        b.drm_minor = 1;
        assert(!xaverius_identity_equal(&a, &b));
    }

    {
        XaveriusDeviceIdentity a = { 0 };
        XaveriusDeviceIdentity b = { 0 };
        a.drm_major = 226; a.drm_minor = 0;
        b = a;
        b.has_device_uuid = true;
        memset(b.device_uuid, 0xAB, sizeof(b.device_uuid));
        assert(!xaverius_identity_equal(&a, &b));
        assert(!xaverius_identity_equal(&b, &a));
    }

    {
        XaveriusDeviceIdentity a = { 0 };
        XaveriusDeviceIdentity b = { 0 };
        a.has_device_uuid = true;
        b.has_device_uuid = true;
        memset(a.device_uuid, 0x11, sizeof(a.device_uuid));
        memset(b.device_uuid, 0x11, sizeof(b.device_uuid));
        assert(xaverius_identity_equal(&a, &b));
        b.device_uuid[0] = 0x22;
        assert(!xaverius_identity_equal(&a, &b));
    }

    {
        XaveriusDeviceIdentity pci = { 0 };
        XaveriusDeviceIdentity drm = { 0 };
        pci.bus = 1;
        drm.drm_major = 226;
        assert(!xaverius_identity_equal(&pci, &drm));
    }

    {
        XaveriusDeviceIdentity a = { 0 };
        XaveriusDeviceIdentity b = { 0 };
        a.has_device_uuid = true;
        b.has_device_uuid = true;
        memset(a.device_uuid, 0x33, sizeof(a.device_uuid));
        memset(b.device_uuid, 0x33, sizeof(b.device_uuid));
        assert(xaverius_identity_equal(&a, &b));
        b.has_device_uuid = false;
        memset(b.device_uuid, 0, sizeof(b.device_uuid));
        assert(!xaverius_identity_equal(&a, &b));
    }
}

static void
xaverius_ordering_key(void)
{
    XaveriusDeviceIdentity pci = { 0 };
    pci.bus = 1;
    memset(pci.driver_uuid, 0xAA, sizeof(pci.driver_uuid));

    char buf[128];
    assert(xaverius_create_ordering_key(buf, sizeof(buf), &pci, "test-role") == XAVERIUS_REGISTRY_SUCCESS);
    assert(strncmp(buf, "pci:0000:01:00.0::", 18) == 0);
    assert(strstr(buf, "test-role") != NULL);

    {
        XaveriusDeviceIdentity drm = { 0 };
        drm.drm_major = 226;
        drm.drm_minor = 0;
        memset(drm.driver_uuid, 0xBB, sizeof(drm.driver_uuid));
        char dbuf[128];
        assert(xaverius_create_ordering_key(dbuf, sizeof(dbuf), &drm, "test-role") == XAVERIUS_REGISTRY_SUCCESS);
        assert(strncmp(dbuf, "drm:226.0:", 10) == 0);
        assert(strcmp(buf, dbuf) != 0);
    }

    {
        char tiny[8];
        assert(xaverius_create_ordering_key(tiny, sizeof(tiny), &pci, "long-owner-key") == XAVERIUS_REGISTRY_INVALID_ARGUMENT);
    }

    {
        char a[128], b[128];
        assert(xaverius_create_ordering_key(a, sizeof(a), &pci, "aaa") == XAVERIUS_REGISTRY_SUCCESS);
        assert(xaverius_create_ordering_key(b, sizeof(b), &pci, "bbb") == XAVERIUS_REGISTRY_SUCCESS);
        assert(xaverius_compare_ordering_key(a, b) < 0);
        assert(xaverius_compare_ordering_key(b, a) > 0);
        assert(xaverius_compare_ordering_key(a, a) == 0);
    }
}

static void
xaverius_module_role_ownership(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusModuleLease *lease = NULL;
    XaveriusRegistryResult res;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){
        .struct_size = sizeof(XaveriusRegistryCreateInfo),
        .abi_version = 1
    }));

    /* Successful creation acquires exactly one role-owned shared-resource retain
     * AND one role-owned lease retain after all fallible validation/allocation.
     * Create also returns one caller-owned reference (caller_refcount == 1). */
    create_test_lease();
    make_valid_desc(&desc, "owner-a");
    reset_hook_counts();
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role != NULL);
    assert(test_retain_calls == 1);     /* role-owned shared-resource retain */
    lease = (XaveriusModuleLease *)XaveriusModuleRoleLease(role);
    assert(lease != NULL);
    assert(lease->refcount == 2);       /* owner (1) + role (1) */
    assert(test_lease_release_calls == 0);
    assert(test_release_calls == 0);

    /* Create returns one caller-owned reference */
    assert(role->caller_refcount == 1);

    /* Retain adds a caller reference */
    assert(XaveriusModuleRoleRetain(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(test_retain_calls == 1);  /* caller refcount only, no DDX hook */
    assert(role->caller_refcount == 2);

    /* Release one caller reference */
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(test_release_calls == 0);  /* caller refcount only, no DDX hook */
    assert(role->caller_refcount == 1);

    /* Release the Create reference */
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role->caller_refcount == 0);

    /* Finalize calls release_module_role exactly once (the role-owned
     * shared-resource retain acquired at creation).
     * Admission must be closed and quiescence must succeed before finalization. */
    XaveriusModuleRoleAdmissionClose(role);
    assert(XaveriusModuleRoleQuiesce(role) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    res = XaveriusRegistryFinalizeModuleRoleShutdown(role);
    assert(res == XAVERIUS_REGISTRY_SUCCESS);
    assert(test_release_calls == 1);  /* role-owned shared-resource release */
    assert(test_lease_release_calls == 0);  /* lease counter not used anymore */

    /* Failed validation: no role hook invoked, no retain. */
    make_valid_desc(&desc, "owner-b");
    desc.abi_version = XAVERIUS_MODULE_ROLE_DESCRIPTOR_ABI_VERSION + 1;
    reset_hook_counts();
    role = NULL;
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_UNSUPPORTED);
    assert(role == NULL);
    assert(test_retain_calls == 0);
    assert(test_release_calls == 0);

    /* Missing retain hook: creation fails, no retain. */
    make_valid_desc(&desc, "owner-c");
    desc.retain_module_role = NULL;
    reset_hook_counts();
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);
    assert(test_retain_calls == 0);
    assert(test_release_calls == 0);
}

static void
setup_min_ops(struct XaveriusDeviceBackendOps *ops, bool snapshot_ok)
{
    memset(ops, 0, sizeof(*ops));
    ops->struct_size = sizeof(*ops);
    ops->abi_version = XAVERIUS_DEVICE_BACKEND_OPS_ABI_VERSION;
    ops->query_physical_snapshot = snapshot_ok ? test_query_snapshot_ok : test_query_snapshot_bad;
}

static void
setup_min_reg(XaveriusDeviceBackendRegistration *reg,
              const XaveriusDeviceIdentity *id,
              struct XaveriusDeviceBackendOps *ops,
              XaveriusModuleRole *role)
{
    memset(reg, 0, sizeof(*reg));
    reg->struct_size = sizeof(*reg);
    reg->abi_version = XAVERIUS_DEVICE_BACKEND_REGISTRATION_ABI_VERSION;
    reg->identity = id;
    reg->ops = ops;
    reg->owner_role = role;
    reg->owner_role_generation = role->role_generation;
}

static void
xaverius_registry_registration_paths(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);

    make_valid_desc(&desc, "reg-owner");
    reset_hook_counts();
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 1;
    memset(id.driver_uuid, 0x44, sizeof(id.driver_uuid));

    setup_min_ops(&ops, true);
    ops.query_physical_snapshot = NULL;
    setup_min_reg(&reg, &id, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen, &bind_gen) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);
    assert(test_retain_calls == 1 && test_release_calls == 0); /* role-owned lease retained by create */

    setup_min_ops(&ops, true);
    setup_min_reg(&reg, &id, &ops, role);
    reg.owner_role_generation = role->role_generation + 9999;
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen, &bind_gen) == XAVERIUS_REGISTRY_NOT_REGISTERED);
    assert(test_retain_calls == 1 && test_release_calls == 0);

    setup_min_reg(&reg, &id, &ops, role);
    reg.abi_version = XAVERIUS_DEVICE_BACKEND_REGISTRATION_ABI_VERSION + 1;
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_UNSUPPORTED);
    assert(test_retain_calls == 1 && test_release_calls == 0);

    reg.abi_version = XAVERIUS_DEVICE_BACKEND_REGISTRATION_ABI_VERSION;
    setup_min_ops(&ops, true);
    setup_min_reg(&reg, &id, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen, &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);
    assert(dev->xid == 0);

    XaveriusPhysicalDeviceRelease(dev);

    XaveriusRegistryFini();
}

static void
xaverius_registry_tombstone_lifecycle(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    XaveriusPhysicalDevice *obs_dev = NULL;
    uint64_t obs_gen = 0;
    uint64_t obs_id = 0;
    const char source[] = "src-tomb";

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    make_valid_desc(&desc, "tomb-owner");
    reset_hook_counts();
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 7;
    id.function = 1;
    memset(id.driver_uuid, 0x55, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);

    reset_hook_counts();
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen, &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);
    /* Caller-reference accounting does not invoke DDX hooks; role-owned
     * retain happened exactly once at Create (before reset_hook_counts). */
    assert(test_retain_calls == 0 && test_release_calls == 0);
    assert(xaverius_physical_device_count == 1);
    assert(xaverius_tombstone_count == 0);

    obs_id = 1001;
    assert(XaveriusRegistryObserveDevice(NULL, source, 1, 1, &id,
                                         &obs_dev, &obs_gen, &obs_id) == XAVERIUS_REGISTRY_SUCCESS);
    assert(obs_dev == dev);

    assert(XaveriusRegistryConfirmDeviceRemoved(NULL, dev, dev_gen,
         &(XaveriusDeviceRemovalEvidence){
             .source_key = source,
             .source_generation = 1,
             .observation_id = obs_id,
             .source_event_sequence = 1,
             .physical_device_generation = dev_gen
         }) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev->status == XAVERIUS_REGISTRY_REMOVED);
    assert(xaverius_physical_device_count == 0);
    assert(xaverius_tombstone_count == 1);
    assert(dev->xid == 0);

    assert(XaveriusRegistryConfirmDeviceRemoved(NULL, dev, dev_gen,
         &(XaveriusDeviceRemovalEvidence){
             .source_key = source,
             .source_generation = 1,
             .observation_id = obs_id,
             .source_event_sequence = 1,
             .physical_device_generation = dev_gen
         }) == XAVERIUS_REGISTRY_STALE_EVENT);
    assert(xaverius_physical_device_count == 0);
    assert(xaverius_tombstone_count == 1);

    reset_hook_counts();
    XaveriusRegistryFini();
    /* Role is ACTIVE (not SUCCESS-quiesced), so no release_module_role is called.
     * Just verify Fini completes without crashing. */
}

static void
xaverius_registry_publish_dix(void)
{
    static ClientRec test_client;
    static int dix_inited;
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    void *res = NULL;
    int rc;
    const char source[] = "src-pub";
    uint64_t obs_id = 0;

    if (!dix_inited) {
        dixResetPrivates();
        memset(&test_client, 0, sizeof(test_client));
        test_client.index = 1;
        test_client.clientAsMask = ((XID)1 << CLIENTOFFSET);
        serverClient = &test_client;
        InitClient(serverClient, 0, (void *)NULL);
        assert(InitClientResources(serverClient));
        dix_inited = 1;
    }

    XaveriusPhysicalDeviceType = 0;
    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    make_valid_desc(&desc, "pub-owner");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 3;
    id.device = 2;
    memset(id.driver_uuid, 0x66, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);

    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen, &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);
    assert(dev->xid == 0);

    obs_id = 1;
    assert(XaveriusRegistryObserveDevice(NULL, source, 1, 1, &id,
                                         &dev, &dev_gen, &obs_id) == XAVERIUS_REGISTRY_SUCCESS);

    {
        XID pub_xid = 0;
        assert(XaveriusPhysicalDevicePublish(dev, dev_gen, &pub_xid) == XAVERIUS_REGISTRY_SUCCESS);
        assert(dev->xid != 0);
        assert(pub_xid == dev->xid);
        res = NULL;
        rc = dixLookupResourceByType(&res, dev->xid, XaveriusPhysicalDeviceType,
                                     serverClient, DixReadAccess);
        assert(rc == Success);
        assert(((XaveriusPhysicalDeviceDIXWrapper *)res)->dev == dev);
    }

    {
        XID old = dev->xid;
        assert(XaveriusPhysicalDevicePublish(dev, dev_gen, &old) == XAVERIUS_REGISTRY_ALREADY_EXISTS);
        assert(dev->xid == old);
        res = NULL;
        rc = dixLookupResourceByType(&res, dev->xid, XaveriusPhysicalDeviceType,
                                     serverClient, DixReadAccess);
        assert(rc == Success);
        assert(((XaveriusPhysicalDeviceDIXWrapper *)res)->dev == dev);
    }

    reset_hook_counts();
    XaveriusRegistryFini();
    /* Role is ACTIVE (not SUCCESS-quiesced), so no release_module_role is
     * called during Fini. Just verify Fini completes without crashing. */
}

static void
xaverius_registry_registration_contract(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    XaveriusPhysicalDevice *dev2 = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    uint64_t dev_gen2 = 0, bind_gen2 = 0;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    make_valid_desc(&desc, "contract-owner");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 11;
    id.device = 5;
    memset(id.driver_uuid, 0x99, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);

    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen, &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);
    assert(xaverius_physical_device_count == 1);
    assert(xaverius_tombstone_count == 0);
    assert(dev->xid == 0);

    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev2, &dev_gen2, &bind_gen2) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev2 == dev);
    assert(dev_gen2 == dev_gen);
    assert(bind_gen2 == bind_gen);
    assert(xaverius_physical_device_count == 1);
    XaveriusPhysicalDeviceRelease(dev2);
    assert(xaverius_physical_device_count == 1);

    {
        XaveriusModuleRoleDescriptor desc2;
        XaveriusModuleRole *role2 = NULL;
        struct XaveriusDeviceBackendOps ops2;
        XaveriusDeviceBackendRegistration reg2;
        XaveriusPhysicalDevice *devc = NULL;
        uint64_t dgc = 0, bgc = 0;
        make_valid_desc(&desc2, "contract-owner-2");
        assert(XaveriusModuleRoleCreate(&desc2, &role2) == XAVERIUS_REGISTRY_SUCCESS);
        setup_min_ops(&ops2, true);
        setup_min_reg(&reg2, &id, &ops2, role2);
        assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg2, &devc, &dgc, &bgc) == XAVERIUS_REGISTRY_AMBIGUOUS);
        assert(devc == NULL);
        assert(xaverius_physical_device_count == 1);
        assert(xaverius_tombstone_count == 0);
        XaveriusModuleRoleFinalize(role2);
    }

    {
        XaveriusDeviceBackendRegistration bad = reg;
        bad.ops = NULL;
        XaveriusPhysicalDevice *devd = NULL;
        uint64_t dgd = 0, bgd = 0;
        uint32_t count_before = xaverius_physical_device_count;
        assert(XaveriusRegistryRegisterDdxDevice(NULL, &bad, &devd, &dgd, &bgd) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);
        assert(devd == NULL);
        assert(xaverius_physical_device_count == count_before);
    }

    {
        XaveriusDeviceBackendRegistration bad = reg;
        bad.abi_version = XAVERIUS_DEVICE_BACKEND_REGISTRATION_ABI_VERSION + 1;
        XaveriusPhysicalDevice *deve = NULL;
        uint64_t dge = 0, bge = 0;
        uint32_t count_before = xaverius_physical_device_count;
        assert(XaveriusRegistryRegisterDdxDevice(NULL, &bad, &deve, &dge, &bge) == XAVERIUS_REGISTRY_UNSUPPORTED);
        assert(deve == NULL);
        assert(xaverius_physical_device_count == count_before);
    }

    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev, dev_gen, role->role_generation, bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev->binding == NULL);

    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev2, &dev_gen2, &bind_gen2) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev2 != NULL);
    assert(xaverius_physical_device_count == 1);
    assert(dev2->xid == 0);
    assert(bind_gen2 != bind_gen);
    XaveriusPhysicalDeviceRelease(dev2);

    XaveriusRegistryFini();
}

static void
xaverius_registry_observation_edge_cases(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id_a = { 0 };
    XaveriusDeviceIdentity id_b = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev_a = NULL;
    XaveriusPhysicalDevice *dev_b = NULL;
    XaveriusPhysicalDevice *obs_dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    uint64_t obs_gen = 0;
    uint64_t obs_id = 0;
    const char source[] = "src-edge";

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    make_valid_desc(&desc, "edge-owner");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    id_a.bus = 13;
    id_a.device = 7;
    memset(id_a.driver_uuid, 0xaa, sizeof(id_a.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id_a, &ops, role);

    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev_a, &dev_gen, &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev_a != NULL);

obs_id = 0;
    assert(XaveriusRegistryObserveDevice(NULL, source, 1, 1, &id_b,
                                         &obs_dev, &obs_gen, &obs_id) == XAVERIUS_REGISTRY_PENDING);
    assert(obs_dev == NULL);
    assert(obs_gen == 0);
    assert(obs_id != 0);

    id_b.bus = 13;
    id_b.device = 7;
    memset(id_b.driver_uuid, 0xaa, sizeof(id_b.driver_uuid));
    assert(XaveriusRegistryObserveDevice(NULL, source, 1, 2, &id_a,
                                         &obs_dev, &obs_gen, &obs_id) == XAVERIUS_REGISTRY_SUCCESS);
    assert(obs_dev == dev_a);
    assert(obs_gen == dev_gen);
    assert(obs_id != 0);

    {
        uint64_t prev_obs_id = obs_id;
        assert(XaveriusRegistryObserveDevice(NULL, source, 1, 2, &id_a,
                                             &obs_dev, &obs_gen, &obs_id) == XAVERIUS_REGISTRY_SUCCESS);
        assert(obs_dev == dev_a);
        assert(obs_gen == dev_gen);
        assert(obs_id == prev_obs_id);
        assert(dev_a->caller_refcount == 3);
    }

    /* Save the observation ID and device generation for dev_a before registering device B. */
    uint64_t dev_a_obs_id = obs_id;
    uint64_t dev_a_gen = dev_gen;

    id_b.bus = 19;
    id_b.device = 23;
    memset(id_b.driver_uuid, 0xcc, sizeof(id_b.driver_uuid));
    setup_min_reg(&reg, &id_b, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev_b, &dev_gen, &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev_b != NULL);
    assert(dev_b != dev_a);

    assert(XaveriusRegistryObserveDevice(NULL, source, 1, 3, &id_b,
                                         &obs_dev, &obs_gen, &obs_id) == XAVERIUS_REGISTRY_SUCCESS);
    assert(obs_dev == dev_b);
    assert(obs_gen == dev_gen);
    assert(obs_id != 0);
    assert(dev_a != dev_b);

    /* Confirm device A removed before removing observations. */
    assert(XaveriusRegistryConfirmDeviceRemoved(NULL, dev_a, dev_a_gen,
         &(XaveriusDeviceRemovalEvidence){
              .source_key = source,
              .source_generation = 1,
              .observation_id = dev_a_obs_id,
              .source_event_sequence = 2,
              .physical_device_generation = dev_a_gen
          }) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev_a->status == XAVERIUS_REGISTRY_REMOVED);
    assert(xaverius_physical_device_count == 1); /* dev_b still active */
    assert(xaverius_tombstone_count == 1);

    /* Now remove all observations. */
    assert(XaveriusRegistryRemoveObservation(NULL, source, 1, obs_id) == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusRegistryRemoveObservation(NULL, source, 1, dev_a_obs_id) == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusRegistryRemoveObservation(NULL, source, 1, dev_a_obs_id - 1) == XAVERIUS_REGISTRY_SUCCESS);

    assert(XaveriusRegistryRemoveObservation(NULL, source, 1, dev_a_obs_id) == XAVERIUS_REGISTRY_NOT_FOUND);

    /* Second confirm should return STALE_EVENT. */
    assert(XaveriusRegistryConfirmDeviceRemoved(NULL, dev_a, dev_a_gen,
         &(XaveriusDeviceRemovalEvidence){
              .source_key = source,
              .source_generation = 1,
              .observation_id = dev_a_obs_id,
              .source_event_sequence = 2,
              .physical_device_generation = dev_a_gen
          }) == XAVERIUS_REGISTRY_STALE_EVENT);

    assert(XaveriusRegistryConfirmDeviceRemoved(NULL, dev_a, dev_a_gen,
         &(XaveriusDeviceRemovalEvidence){
              .source_key = source,
              .source_generation = 1,
              .observation_id = obs_id - 1,
              .source_event_sequence = 2,
              .physical_device_generation = dev_a_gen
          }) == XAVERIUS_REGISTRY_STALE_EVENT);
    assert(xaverius_tombstone_count == 1);

    XaveriusPhysicalDeviceRelease(dev_a);
    XaveriusPhysicalDeviceRelease(dev_b);
    XaveriusRegistryFini();
}

static void
xaverius_registry_role_validation_errors(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);

    /* Test STALE_GENERATION: role quiesced SUCCESS (stale generation) */
    make_valid_desc(&desc, "stale-owner");
    desc.quiesce_module_role = counting_quiesce; /* returns SUCCESS */
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role != NULL);

    /* Manually quiesce to SUCCESS (simulates stale generation) */
    role->quiesce_state = XAVERIUS_MODULE_QUIESCE_SUCCESS;

    id.bus = 100;
    id.device = 1;
    memset(id.driver_uuid, 0x11, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);
    reset_hook_counts();
    snapshot_calls = 0;
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_STALE_GENERATION);
    assert(dev == NULL);
    assert(test_retain_calls == 0);
    assert(test_release_calls == 0);
    assert(snapshot_calls == 0);

    XaveriusModuleRoleFinalize(role);
    role = NULL;

    /* Test QUARANTINED: role quiesced FAILURE */
    make_valid_desc(&desc, "quarantine-owner");
    desc.quiesce_module_role = quiesce_failure; /* returns FAILURE */
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role != NULL);

    /* Manually set quiesce state to FAILURE */
    role->quiesce_state = XAVERIUS_MODULE_QUIESCE_FAILURE;

    id.bus = 101;
    id.device = 2;
    memset(id.driver_uuid, 0x22, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);
    reset_hook_counts();
    snapshot_calls = 0;
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_QUARANTINED);
    assert(dev == NULL);
    assert(test_retain_calls == 0);
    assert(test_release_calls == 0);
    assert(snapshot_calls == 0);

    XaveriusModuleRoleFinalize(role);
    role = NULL;

    /* Test UNAVAILABLE: role quiesced PENDING (temporarily unavailable) */
    make_valid_desc(&desc, "pending-owner");
    desc.quiesce_module_role = quiesce_pending; /* returns PENDING */
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role != NULL);

    /* Manually set quiesce state to PENDING */
    role->quiesce_state = XAVERIUS_MODULE_QUIESCE_PENDING;

    id.bus = 102;
    id.device = 3;
    memset(id.driver_uuid, 0x33, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);
    reset_hook_counts();
    snapshot_calls = 0;
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_UNAVAILABLE);
    assert(dev == NULL);
    assert(test_retain_calls == 0);
    assert(test_release_calls == 0);
    assert(snapshot_calls == 0);

    XaveriusModuleRoleFinalize(role);
    role = NULL;

    /* Test SHUTTING_DOWN: admission CLOSED */
    make_valid_desc(&desc, "shutdown-owner");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role != NULL);

    /* Close admission */
    role->admission = XAVERIUS_MODULE_ROLE_ADMISSION_CLOSED;

    id.bus = 103;
    id.device = 4;
    memset(id.driver_uuid, 0x44, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);
    reset_hook_counts();
    snapshot_calls = 0;
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SHUTTING_DOWN);
    assert(dev == NULL);
    assert(test_retain_calls == 0);
    assert(test_release_calls == 0);
    assert(snapshot_calls == 0);

    XaveriusModuleRoleFinalize(role);
    XaveriusRegistryFini();
}

static void
xaverius_registry_sequence_exhaustion(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    XaveriusPhysicalDevice *obs_dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    uint64_t obs_gen = 0;
    uint64_t obs_id = 0;
    const char source[] = "src-exhaust";

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    make_valid_desc(&desc, "exhaust-owner");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 200;
    id.device = 1;
    memset(id.driver_uuid, 0xee, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);

    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen, &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);

    /* Exhaust the sequence: observe with UINT64_MAX - 1, then UINT64_MAX,
     * then any further observe should fail with STALE_EVENT. */

    /* First observe with sequence = UINT64_MAX - 1 */
    obs_id = 0;
    assert(XaveriusRegistryObserveDevice(NULL, source, 1, UINT64_MAX - 1, &id,
                                         &obs_dev, &obs_gen, &obs_id) == XAVERIUS_REGISTRY_SUCCESS);
    assert(obs_dev == dev);

    /* Next observe with sequence = UINT64_MAX (should succeed) */
    obs_id = 0;
    assert(XaveriusRegistryObserveDevice(NULL, source, 1, UINT64_MAX, &id,
                                         &obs_dev, &obs_gen, &obs_id) == XAVERIUS_REGISTRY_SUCCESS);
    assert(obs_dev == dev);

    /* Next observe with any sequence (should fail - exhausted) */
    obs_id = 0;
    obs_dev = NULL;
    assert(XaveriusRegistryObserveDevice(NULL, source, 1, UINT64_MAX, &id,
                                         &obs_dev, &obs_gen, &obs_id) == XAVERIUS_REGISTRY_STALE_EVENT);
    assert(obs_dev == NULL);

    obs_id = 0;
    assert(XaveriusRegistryObserveDevice(NULL, source, 1, 1, &id,
                                         &obs_dev, &obs_gen, &obs_id) == XAVERIUS_REGISTRY_STALE_EVENT);
    assert(obs_dev == NULL);

    XaveriusRegistryFini();
}

static void
xaverius_registry_multi_source_removal(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    XaveriusPhysicalDevice *obs_dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    uint64_t obs_gen = 0;
    uint64_t obs_id_a = 0, obs_id_b = 0;
    const char source_a[] = "src-a";
    const char source_b[] = "src-b";

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    make_valid_desc(&desc, "multi-owner");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 200;
    id.device = 1;
    memset(id.driver_uuid, 0xee, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);

    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen, &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);
    assert(dev->active_observation_count == 0);

    /* Source A observes the device. */
    obs_id_a = 0;
    assert(XaveriusRegistryObserveDevice(NULL, source_a, 1, 1, &id,
                                         &obs_dev, &obs_gen, &obs_id_a) == XAVERIUS_REGISTRY_SUCCESS);
    assert(obs_dev == dev);
    assert(dev->active_observation_count == 1);

    /* Source B observes the same device. */
    obs_id_b = 0;
    assert(XaveriusRegistryObserveDevice(NULL, source_b, 1, 1, &id,
                                         &obs_dev, &obs_gen, &obs_id_b) == XAVERIUS_REGISTRY_SUCCESS);
    assert(obs_dev == dev);
    assert(dev->active_observation_count == 2);

    /* Try to confirm removal with only source A's evidence - should fail BUSY
     * because source B still has active evidence. */
    assert(XaveriusRegistryConfirmDeviceRemoved(NULL, dev, dev_gen,
         &(XaveriusDeviceRemovalEvidence){
              .source_key = source_a,
              .source_generation = 1,
              .observation_id = obs_id_a,
              .source_event_sequence = 1,
              .physical_device_generation = dev_gen
          }) == XAVERIUS_REGISTRY_BUSY);
    assert(dev->status != XAVERIUS_REGISTRY_REMOVED);
    assert(xaverius_physical_device_count == 1);
    assert(xaverius_tombstone_count == 0);
    assert(dev->active_observation_count == 2); /* unchanged */

    /* Remove source A's observation. */
    assert(XaveriusRegistryRemoveObservation(NULL, source_a, 1, obs_id_a) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev->active_observation_count == 1);

    /* Confirm removal with source B's evidence - should succeed as B's
     * evidence is the only remaining observation for this device. */
    assert(XaveriusRegistryConfirmDeviceRemoved(NULL, dev, dev_gen,
         &(XaveriusDeviceRemovalEvidence){
              .source_key = source_b,
              .source_generation = 1,
              .observation_id = obs_id_b,
              .source_event_sequence = 1,
              .physical_device_generation = dev_gen
          }) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev->status == XAVERIUS_REGISTRY_REMOVED);
    assert(xaverius_physical_device_count == 0);
    assert(xaverius_tombstone_count == 1);

    /* Clean up source B's observation (now on removed device). */
    assert(XaveriusRegistryRemoveObservation(NULL, source_b, 1, obs_id_b) == XAVERIUS_REGISTRY_SUCCESS);

    XaveriusPhysicalDeviceRelease(dev);
    XaveriusRegistryFini();
}

static void
xaverius_module_role_admission_gate(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);

    /* NULL role => AdmissionOpen false. */
    assert(XaveriusModuleRoleAdmissionOpen(NULL) == false);

    /* Newly created role => AdmissionOpen true. */
    make_valid_desc(&desc, "adm-owner");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role != NULL);
    assert(XaveriusModuleRoleAdmissionOpen(role) == true);
    assert(role->admission == XAVERIUS_MODULE_ROLE_ADMISSION_OPEN);

    /* Close admission internally (no public mutator exists per spec). */
    role->admission = XAVERIUS_MODULE_ROLE_ADMISSION_CLOSED;
    assert(XaveriusModuleRoleAdmissionOpen(role) == false);
    assert(role->admission == XAVERIUS_MODULE_ROLE_ADMISSION_CLOSED);

    /* Registration using a closed-admission role returns SHUTTING_DOWN,
     * performs no retain/release/snapshot callback side effects, and
     * does not create a device. */
    id.bus = 21;
    id.device = 31;
    memset(id.driver_uuid, 0xdd, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);
    reset_hook_counts();
    snapshot_calls = 0;
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SHUTTING_DOWN);
    assert(dev == NULL);
    assert(test_retain_calls == 0);
    assert(test_release_calls == 0);
    assert(snapshot_calls == 0);

    XaveriusModuleRoleFinalize(role);
    XaveriusRegistryFini();
}

static void
xaverius_registry_registration_null_identity(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    make_valid_desc(&desc, "null-id-owner");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    setup_min_ops(&ops, true);
    setup_min_reg(&reg, NULL, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);
    assert(dev == NULL);
    assert(xaverius_physical_device_count == 0);

    XaveriusModuleRoleFinalize(role);
    XaveriusRegistryFini();
}

static void
xaverius_registry_registration_snapshot_failure(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusDeviceIdentity id = { 0 };
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    make_valid_desc(&desc, "snap-fail-owner");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 50;
    id.device = 1;
    memset(id.driver_uuid, 0x77, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    ops.query_physical_snapshot = test_query_snapshot_fail;
    snapshot_calls = 0;
    setup_min_reg(&reg, &id, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_UNAVAILABLE);
    assert(dev == NULL);
    assert(snapshot_calls == 1);
    assert(xaverius_physical_device_count == 0);
    /* binding_alloc/release used server-owned caller_refcount; DDX hooks are
     * exact-once at Create/Finalize, not per binding. Only role-create retain
     * invoked test_retain_calls once; binding_free did not call release hook. */
    assert(test_retain_calls == 1);
    assert(test_release_calls == 0);

    XaveriusModuleRoleFinalize(role);
    XaveriusRegistryFini();
}

static void
xaverius_registry_registration_snapshot_bad_data(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusDeviceIdentity id = { 0 };
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    make_valid_desc(&desc, "snap-bad-owner");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 51;
    id.device = 2;
    memset(id.driver_uuid, 0x88, sizeof(id.driver_uuid));
    setup_min_ops(&ops, false);
    snapshot_calls = 0;
    setup_min_reg(&reg, &id, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_INVALID_EVIDENCE);
    assert(dev == NULL);
    assert(snapshot_calls == 1);
    assert(xaverius_physical_device_count == 0);

    XaveriusModuleRoleFinalize(role);
    XaveriusRegistryFini();
}

static void
xaverius_registry_binding_remove_wrong_generation(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    make_valid_desc(&desc, "bind-remove-owner");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 60;
    id.device = 1;
    memset(id.driver_uuid, 0x99, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);

    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);

    /* Wrong device generation -> STALE_GENERATION. */
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev, dev_gen + 1,
                                                      role->role_generation,
                                                      bind_gen) == XAVERIUS_REGISTRY_STALE_GENERATION);
    assert(dev->binding != NULL);

    /* Wrong module role generation -> INVALID_ARGUMENT. */
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev, dev_gen,
                                                      role->role_generation + 1,
                                                      bind_gen) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);
    assert(dev->binding != NULL);

    /* Wrong binding generation -> INVALID_ARGUMENT. */
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev, dev_gen,
                                                      role->role_generation,
                                                      bind_gen + 1) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);
    assert(dev->binding != NULL);

    /* Correct generations -> SUCCESS. */
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev, dev_gen,
                                                      role->role_generation,
                                                      bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev->binding == NULL);

    XaveriusPhysicalDeviceRelease(dev);
    XaveriusModuleRoleFinalize(role);
    XaveriusRegistryFini();
}

static void
xaverius_registry_observe_null_identity(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    XaveriusPhysicalDevice *obs_dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    uint64_t obs_gen = 0;
    uint64_t obs_id = 0;
    const char source[] = "src-null-id";

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    make_valid_desc(&desc, "null-id-obs-owner");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 70;
    id.device = 1;
    memset(id.driver_uuid, 0xaa, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);

    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);

    /* ObserveDevice with NULL identity_evidence -> PENDING (no match possible). */
    assert(XaveriusRegistryObserveDevice(NULL, source, 1, 1, NULL,
                                         &obs_dev, &obs_gen, &obs_id) == XAVERIUS_REGISTRY_PENDING);
    assert(obs_dev == NULL);
    assert(obs_gen == 0);
    assert(obs_id != 0);

    XaveriusPhysicalDeviceRelease(dev);
    XaveriusModuleRoleFinalize(role);
    XaveriusRegistryFini();
}

static void
xaverius_registry_confirm_removed_wrong_generation(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    XaveriusPhysicalDevice *obs_dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    uint64_t obs_gen = 0;
    uint64_t obs_id = 0;
    const char source[] = "src-wrong-gen";

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    make_valid_desc(&desc, "wrong-gen-owner");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 80;
    id.device = 1;
    memset(id.driver_uuid, 0xbb, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);

    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);

    obs_id = 1001;
    assert(XaveriusRegistryObserveDevice(NULL, source, 1, 1, &id,
                                         &obs_dev, &obs_gen, &obs_id) == XAVERIUS_REGISTRY_SUCCESS);
    assert(obs_dev == dev);

    /* Wrong device generation -> STALE_GENERATION. */
    assert(XaveriusRegistryConfirmDeviceRemoved(NULL, dev, dev_gen + 1,
         &(XaveriusDeviceRemovalEvidence){
              .source_key = source,
              .source_generation = 1,
              .observation_id = obs_id,
              .source_event_sequence = 1,
              .physical_device_generation = dev_gen
          }) == XAVERIUS_REGISTRY_STALE_GENERATION);
    assert(dev->status != XAVERIUS_REGISTRY_REMOVED);
    assert(xaverius_physical_device_count == 1);

    /* Correct generation, valid evidence -> SUCCESS. */
    assert(XaveriusRegistryConfirmDeviceRemoved(NULL, dev, dev_gen,
         &(XaveriusDeviceRemovalEvidence){
              .source_key = source,
              .source_generation = 1,
              .observation_id = obs_id,
              .source_event_sequence = 1,
              .physical_device_generation = dev_gen
          }) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev->status == XAVERIUS_REGISTRY_REMOVED);
    assert(xaverius_physical_device_count == 0);
    assert(xaverius_tombstone_count == 1);

    XaveriusPhysicalDeviceRelease(dev);
    XaveriusModuleRoleFinalize(role);
    XaveriusRegistryFini();
}

static void
xaverius_registry_re_register_snapshot_failure(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    XaveriusPhysicalDevice *dev2 = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    uint64_t dev_gen2 = 0, bind_gen2 = 0;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    make_valid_desc(&desc, "re-reg-fail-owner");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 90;
    id.device = 1;
    memset(id.driver_uuid, 0xdd, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);

    /* Initial registration succeeds with a working snapshot callback. */
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);
    assert(xaverius_physical_device_count == 1);
    assert(dev->binding != NULL);
    assert(dev->caller_refcount == 1);

    /* Save pre-re-registration state. */
    uint64_t saved_gen = dev->device_generation;
    uint64_t saved_refcount = dev->caller_refcount;

    /* Remove the binding to enable re-registration. */
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev, dev_gen,
                                                      role->role_generation,
                                                      bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev->binding == NULL);

    /* Re-register with a snapshot callback that fails. Must leave the
     * existing device record unchanged (failure-atomic). */
    ops.query_physical_snapshot = test_query_snapshot_fail;
    snapshot_calls = 0;
    setup_min_reg(&reg, &id, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev2, &dev_gen2,
                                             &bind_gen2) == XAVERIUS_REGISTRY_UNAVAILABLE);
    assert(dev2 == NULL);
    assert(snapshot_calls == 1);

    /* The existing device must be unchanged. */
    assert(dev->binding == NULL); /* binding was removed, not replaced */
    assert(dev->caller_refcount == saved_refcount);
    assert(dev->device_generation == saved_gen);
    assert(xaverius_physical_device_count == 1);

    XaveriusPhysicalDeviceRelease(dev);
    XaveriusModuleRoleFinalize(role);
    XaveriusRegistryFini();
}

static void
xaverius_registry_re_register_snapshot_bad_data(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    XaveriusPhysicalDevice *dev2 = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    uint64_t dev_gen2 = 0, bind_gen2 = 0;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    make_valid_desc(&desc, "re-reg-bad-owner");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 91;
    id.device = 1;
    memset(id.driver_uuid, 0xee, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);

    /* Initial registration succeeds with a working snapshot callback. */
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);
    assert(xaverius_physical_device_count == 1);

    /* Remove the binding to enable re-registration. */
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev, dev_gen,
                                                      role->role_generation,
                                                      bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev->binding == NULL);

    /* Re-register with a snapshot callback that returns bad data.
     * Must leave the existing device record unchanged. */
    setup_min_ops(&ops, false);
    snapshot_calls = 0;
    setup_min_reg(&reg, &id, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev2, &dev_gen2,
                                             &bind_gen2) == XAVERIUS_REGISTRY_INVALID_EVIDENCE);
    assert(dev2 == NULL);
    assert(snapshot_calls == 1);

    /* The existing device must be unchanged. */
    assert(dev->binding == NULL);
    assert(dev->caller_refcount == 1);
    assert(dev->device_generation == dev_gen);
    assert(xaverius_physical_device_count == 1);

    XaveriusPhysicalDeviceRelease(dev);
    XaveriusModuleRoleFinalize(role);
    XaveriusRegistryFini();
}

static void
xaverius_registry_preference_new_wins(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role1 = NULL;
    XaveriusModuleRole *role2 = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    XaveriusPhysicalDevice *dev2 = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    uint64_t dev_gen2 = 0, bind_gen2 = 0;
    static const char *prefs[] = { "preferred-role", NULL };
    XaveriusRegistryCreateInfo create_info = {
        .struct_size = sizeof(XaveriusRegistryCreateInfo),
        .abi_version = 1,
        .ddx_binding_preference_owner_keys = prefs,
        .ddx_binding_preference_count = 1,
    };

    assert(XaveriusRegistryInit(&create_info) == true);

    /* Role 1: non-preferred owner_key */
    make_valid_desc(&desc, "other-role");
    assert(XaveriusModuleRoleCreate(&desc, &role1) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 95;
    id.device = 1;
    memset(id.driver_uuid, 0x11, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role1);

    /* First registration with non-preferred role succeeds. */
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);
    assert(xaverius_physical_device_count == 1);

    /* Role 2: preferred owner_key */
    make_valid_desc(&desc, "preferred-role");
    assert(XaveriusModuleRoleCreate(&desc, &role2) == XAVERIUS_REGISTRY_SUCCESS);
    setup_min_reg(&reg, &id, &ops, role2);

    /* Second registration with preferred role replaces the binding. */
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev2, &dev_gen2,
                                             &bind_gen2) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev2 == dev); /* same device */
    assert(dev_gen2 != dev_gen); /* new device generation */
    assert(bind_gen2 != bind_gen); /* new binding generation */
    assert(dev->binding != NULL);
    assert(xaverius_physical_device_count == 1);

    XaveriusPhysicalDeviceRelease(dev2);
    XaveriusModuleRoleFinalize(role1);
    XaveriusModuleRoleFinalize(role2);
    XaveriusRegistryFini();
}

static void
xaverius_registry_preference_existing_wins(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role1 = NULL;
    XaveriusModuleRole *role2 = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    XaveriusPhysicalDevice *dev2 = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    uint64_t dev_gen2 = 0, bind_gen2 = 0;
    static const char *prefs[] = { "preferred-role", NULL };
    XaveriusRegistryCreateInfo create_info = {
        .struct_size = sizeof(XaveriusRegistryCreateInfo),
        .abi_version = 1,
        .ddx_binding_preference_owner_keys = prefs,
        .ddx_binding_preference_count = 1,
    };

    assert(XaveriusRegistryInit(&create_info) == true);

    /* Role 1: preferred owner_key, registers first */
    make_valid_desc(&desc, "preferred-role");
    assert(XaveriusModuleRoleCreate(&desc, &role1) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 96;
    id.device = 1;
    memset(id.driver_uuid, 0x22, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role1);

    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);
    assert(xaverius_physical_device_count == 1);

    /* Role 2: non-preferred owner_key, tries to register same identity */
    make_valid_desc(&desc, "other-role");
    assert(XaveriusModuleRoleCreate(&desc, &role2) == XAVERIUS_REGISTRY_SUCCESS);
    setup_min_reg(&reg, &id, &ops, role2);

    /* Non-preferred binding cannot replace preferred: AMBIGUOUS. */
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev2, &dev_gen2,
                                             &bind_gen2) == XAVERIUS_REGISTRY_AMBIGUOUS);
    assert(dev2 == NULL);
    assert(dev->binding != NULL); /* existing binding unchanged */
    assert(dev->device_generation == dev_gen); /* generation unchanged */
    assert(xaverius_physical_device_count == 1);

    XaveriusPhysicalDeviceRelease(dev);
    XaveriusModuleRoleFinalize(role1);
    XaveriusModuleRoleFinalize(role2);
    XaveriusRegistryFini();
}

static void
xaverius_registry_preference_ambiguous_no_pref(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role1 = NULL;
    XaveriusModuleRole *role2 = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    XaveriusPhysicalDevice *dev2 = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    uint64_t dev_gen2 = 0, bind_gen2 = 0;
    XaveriusRegistryCreateInfo create_info = {
        .struct_size = sizeof(XaveriusRegistryCreateInfo),
        .abi_version = 1,
        .ddx_binding_preference_owner_keys = NULL,
        .ddx_binding_preference_count = 0,
    };

    assert(XaveriusRegistryInit(&create_info) == true);
    /* No preference list configured. */

    make_valid_desc(&desc, "role-a");
    assert(XaveriusModuleRoleCreate(&desc, &role1) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 97;
    id.device = 1;
    memset(id.driver_uuid, 0x33, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role1);

    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);
    assert(xaverius_physical_device_count == 1);

    make_valid_desc(&desc, "role-b");
    assert(XaveriusModuleRoleCreate(&desc, &role2) == XAVERIUS_REGISTRY_SUCCESS);
    setup_min_reg(&reg, &id, &ops, role2);

    /* No preference → multiple eligible bindings → AMBIGUOUS. */
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev2, &dev_gen2,
                                             &bind_gen2) == XAVERIUS_REGISTRY_AMBIGUOUS);
    assert(dev2 == NULL);
    assert(dev->binding != NULL); /* existing binding unchanged */
    assert(xaverius_physical_device_count == 1);

    XaveriusPhysicalDeviceRelease(dev);
    XaveriusModuleRoleFinalize(role1);
    XaveriusModuleRoleFinalize(role2);
    XaveriusRegistryFini();
}


static void
xaverius_registry_admission_closed_prevents_callback(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    XaveriusRegistryCreateInfo create_info = {
        .struct_size = sizeof(XaveriusRegistryCreateInfo),
        .abi_version = 1,
        .ddx_binding_preference_owner_keys = NULL,
    };

    assert(XaveriusRegistryInit(&create_info) == true);

    make_valid_desc(&desc, "adm-open");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role != NULL);
    assert(XaveriusModuleRoleAdmissionOpen(role) == true);

    XaveriusModuleRoleAdmissionClose(role);
    assert(role->callback_admission_open == 0);

    assert(XaveriusModuleRoleAcquireExecRef(role) == false);
    assert(role->exec_ref == 0);

    id.bus = 22;
    id.device = 32;
    memset(id.driver_uuid, 0xee, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);
    reset_hook_counts();
    snapshot_calls = 0;
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SHUTTING_DOWN);
    assert(dev == NULL);
    assert(test_retain_calls == 0);
    assert(test_release_calls == 0);
    assert(snapshot_calls == 0);
    assert(role->exec_ref == 0);

    /* Release Create reference before finalization */
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role->caller_refcount == 0);

    XaveriusModuleRoleFinalize(role);
    XaveriusRegistryFini();
}

static void
xaverius_registry_dix_lifecycle(void)
{
    static ClientRec test_client;
    static int dix_inited;
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    XID pub_xid = 0;
    void *res = NULL;
    int rc;

    if (!dix_inited) {
        dixResetPrivates();
        memset(&test_client, 0, sizeof(test_client));
        test_client.index = 1;
        test_client.clientAsMask = ((XID)1 << CLIENTOFFSET);
        serverClient = &test_client;
        InitClient(serverClient, 0, (void *)NULL);
        assert(InitClientResources(serverClient));
        dix_inited = 1;
    }

    XaveriusPhysicalDeviceType = 0;
    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    make_valid_desc(&desc, "dix-life");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 4;
    id.device = 5;
    memset(id.driver_uuid, 0xaa, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);

    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);
    assert(dev->xid == 0);

    assert(XaveriusPhysicalDevicePublish(dev, dev_gen, &pub_xid) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev->xid != 0);
    assert(pub_xid == dev->xid);
    assert(dev->dix_wrapper != NULL);
    assert(dev->dix_wrapper->refcount == 1);
    assert(dev->dix_resource_refcount == 1);

    res = NULL;
    rc = dixLookupResourceByType(&res, dev->xid, XaveriusPhysicalDeviceType,
                                 serverClient, DixReadAccess);
    assert(rc == Success);
    assert(((XaveriusPhysicalDeviceDIXWrapper *)res)->dev == dev);

    FreeResource(dev->xid, RT_NONE);
    dev->xid = 0;
    assert(dev->dix_wrapper == NULL);
    assert(dev->dix_resource_refcount == 0);

    assert(xaverius_physical_device_count == 1);

    assert(XaveriusPhysicalDevicePublish(dev, dev_gen, &pub_xid)
           == XAVERIUS_REGISTRY_ALREADY_EXISTS);
    assert(dev->dix_wrapper == NULL);
    assert(dev->dix_resource_refcount == 0);

    reset_hook_counts();
    XaveriusRegistryFini();
    /* Role has lease, quiesces SUCCESS in Fini, so device is freed.
     * physical_device_count == 0 after Fini. */
    assert(xaverius_physical_device_count == 0);
}

static void
xaverius_registry_fini_quiesce_pending_failure(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role_ok = NULL;
    XaveriusModuleRole *role_pend = NULL;
    XaveriusModuleRole *role_fail = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev_ok = NULL;
    XaveriusPhysicalDevice *dev_pend = NULL;
    XaveriusPhysicalDevice *dev_fail = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    static const char *prefs[] = { NULL };

    create_test_lease();

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=prefs,.ddx_binding_preference_count=0}) == true);

    make_valid_desc(&desc, "role-ok");
    assert(XaveriusModuleRoleCreate(&desc, &role_ok) == XAVERIUS_REGISTRY_SUCCESS);

    make_valid_desc(&desc, "role-pend");
    desc.quiesce_module_role = quiesce_pending;
    assert(XaveriusModuleRoleCreate(&desc, &role_pend) == XAVERIUS_REGISTRY_SUCCESS);

    make_valid_desc(&desc, "role-fail");
    desc.quiesce_module_role = quiesce_failure;
    assert(XaveriusModuleRoleCreate(&desc, &role_fail) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 50;
    id.device = 1;
    memset(id.driver_uuid, 0x11, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;

    setup_min_reg(&reg, &id, &ops, role_ok);
    id.device = 1;
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev_ok, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev_ok != NULL);

    id.device = 2;
    setup_min_reg(&reg, &id, &ops, role_pend);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev_pend, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev_pend != NULL);

    id.device = 3;
    setup_min_reg(&reg, &id, &ops, role_fail);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev_fail, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev_fail != NULL);

    assert(XaveriusModuleRoleQuiesce(role_pend) == XAVERIUS_MODULE_QUIESCE_UNAVAILABLE);
    /* Close admission first, then quiesce returns the hook result */
    XaveriusModuleRoleAdmissionClose(role_ok);
    XaveriusModuleRoleAdmissionClose(role_pend);
    XaveriusModuleRoleAdmissionClose(role_fail);
    assert(XaveriusModuleRoleQuiesce(role_pend) == XAVERIUS_MODULE_QUIESCE_PENDING);
    assert(role_pend->quiesce_state != XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(XaveriusModuleRoleQuiesce(role_fail) == XAVERIUS_MODULE_QUIESCE_FAILURE);
    assert(role_fail->quiesce_state == XAVERIUS_MODULE_QUIESCE_FAILURE);

    reset_hook_counts();
    XaveriusModuleRoleRelease(role_ok, role_ok->role_generation);
    XaveriusModuleRoleRelease(role_pend, role_pend->role_generation);
    XaveriusModuleRoleRelease(role_fail, role_fail->role_generation);
    XaveriusRegistryFini();

    /* SUCCESS device freed (count decremented). PENDING/FAILURE devices
     * retained — their roles stay alive because retained bindings still
     * hold references via binding->module_role. */
    assert(xaverius_physical_device_count == 2);
    assert(xaverius_tombstone_count == 0);

    /* PENDING/FAILURE roles remain alive and MUST be quarantined so that
     * XaveriusModuleRoleFinalize() will refuse to free them while retained
     * bindings/devices still reference them via binding->module_role. */
    assert(role_pend->quarantined == 1);
    assert(role_fail->quarantined == 1);
    assert(role_pend->quiesce_state != XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(role_fail->quiesce_state == XAVERIUS_MODULE_QUIESCE_FAILURE);

    /* A subsequent Init must not overwrite list heads or reset counts
     * while retained objects exist — it must return without mutating. */
    assert(XaveriusRegistryInit(NULL) == true);
    assert(xaverius_physical_device_count == 2);
    assert(xaverius_tombstone_count == 0);
    assert(role_pend->quiesce_state != XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(role_fail->quiesce_state == XAVERIUS_MODULE_QUIESCE_FAILURE);

    /* Save role generations before attempting Finalize — used to prove
     * exact pointer identity after Finalize (no dereferencing freed roles). */
    uint64_t role_pend_gen = role_pend->role_generation;
    uint64_t role_fail_gen = role_fail->role_generation;

    /* Retained devices/roles remain valid — verify they are still
     * accessible through their bindings and roles. */
    assert(dev_pend->binding != NULL);
    assert(dev_pend->binding->module_role == role_pend);
    assert(dev_fail->binding != NULL);
    assert(dev_fail->binding->module_role == role_fail);

    /* Attempted Finalize on a quarantined role must NOT unlink/free it
     * while retained bindings still point to it. Verify list membership
     * count, exact pointer identity via role_generation lookup, and
     * quarantined flag remain intact. Owner release count unchanged. */
    reset_hook_counts();
    XaveriusModuleRoleFinalize(role_pend);
    XaveriusModuleRoleFinalize(role_fail);
    assert(xaverius_module_role_count == 2);
    /* Look up by generation to prove exact pointer identity without
     * dereferencing potentially freed roles. */
    struct _XaveriusModuleRole *found_pend = test_find_module_role_by_generation(role_pend_gen);
    struct _XaveriusModuleRole *found_fail = test_find_module_role_by_generation(role_fail_gen);
    assert(found_pend == role_pend);
    assert(found_fail == role_fail);
    assert(role_pend->quarantined == 1);
    assert(role_fail->quarantined == 1);
    /* Owner release count unchanged (Finalize on quarantined is no-op). */
    assert(test_retain_calls == 0);
    assert(test_release_calls == 0);

    
}

static void
xaverius_registry_quiesce_retry_retirement(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role_pend = NULL;
    XaveriusModuleRole *role_fail = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev_pend = NULL;
    XaveriusPhysicalDevice *dev_fail = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    uint64_t role_pend_gen = 0, role_fail_gen = 0;
    static const char *prefs[] = { NULL };

    create_test_lease();

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=prefs,.ddx_binding_preference_count=1}) == true);

    /* Role that first quiesces PENDING, later retries SUCCESS. */
    make_valid_desc(&desc, "role-pend-retry");
    desc.quiesce_module_role = quiesce_pending;
    assert(XaveriusModuleRoleCreate(&desc, &role_pend) == XAVERIUS_REGISTRY_SUCCESS);
    role_pend_gen = role_pend->role_generation;

    /* Role that permanently quiesces FAILURE (quarantine never cleared). */
    make_valid_desc(&desc, "role-fail-retry");
    desc.quiesce_module_role = quiesce_failure;
    assert(XaveriusModuleRoleCreate(&desc, &role_fail) == XAVERIUS_REGISTRY_SUCCESS);
    role_fail_gen = role_fail->role_generation;

    id.bus = 80;
    id.device = 1;
    memset(id.driver_uuid, 0xaa, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;

    /* Register device bound to PENDING role. */
    setup_min_reg(&reg, &id, &ops, role_pend);
    id.device = 1;
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev_pend, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev_pend != NULL);

    /* Register device bound to FAILURE role. */
    id.device = 2;
    setup_min_reg(&reg, &id, &ops, role_fail);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev_fail, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev_fail != NULL);

    /* First quiesce: PENDING → PENDING state (not yet quarantined). FAILURE → FAILURE. */
    XaveriusModuleRoleAdmissionClose(role_pend);
    XaveriusModuleRoleAdmissionClose(role_fail);
    assert(XaveriusModuleRoleQuiesce(role_pend) == XAVERIUS_MODULE_QUIESCE_PENDING);
    assert(role_pend->quiesce_state != XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(role_pend->quarantined == 0); /* not quarantined until Fini */

    assert(XaveriusModuleRoleQuiesce(role_fail) == XAVERIUS_MODULE_QUIESCE_FAILURE);
    assert(role_fail->quiesce_state == XAVERIUS_MODULE_QUIESCE_FAILURE);
    assert(role_fail->quarantined == 0); /* not quarantined until Fini */

    /* RegistryFini: SUCCESS devices freed, PENDING/FAILURE retained + quarantined. */
    reset_hook_counts();
    XaveriusModuleRoleRelease(role_pend, role_pend->role_generation);
    XaveriusModuleRoleRelease(role_fail, role_fail->role_generation);
    XaveriusRegistryFini();
    assert(xaverius_physical_device_count == 2); /* both PENDING/FAILURE devices retained */
    assert(xaverius_module_role_count == 2);     /* both roles retained */

    /* After Fini: both roles quarantined (set during Fini, not during Quiesce). */
    assert(role_pend->quarantined == 1);
    assert(role_fail->quarantined == 1);

    /* Before retry: both roles still findable by generation. */
    assert(test_find_module_role_by_generation(role_pend_gen) == role_pend);
    assert(test_find_module_role_by_generation(role_fail_gen) == role_fail);

    /* Simulate retry: change hook to one that returns SUCCESS, then quiesce.
     * Quarantine is NOT cleared by Quiesce() alone — only cleared during
     * RegistryFini() when the role is actually finalized. */
    role_pend->quiesce_module_role = counting_quiesce;
    test_event_log("quiesce_retry_attempt");
    assert(XaveriusModuleRoleQuiesce(role_pend) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    test_event_log("quiesce_retry_success");
    assert(role_pend->quiesce_state == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(role_pend->quarantined == 1); /* quarantine NOT cleared by Quiesce() alone */

    /* Direct Finalize on quarantined SUCCESS role must be a NO-OP:
     * role stays findable by generation, binding still points to it,
     * role count unchanged, quarantine remains set. */
    reset_hook_counts();
    test_event_log("direct_finalize_start");
    XaveriusModuleRoleFinalize(role_pend);
    test_event_log("direct_finalize_complete");
    assert(test_find_module_role_by_generation(role_pend_gen) == role_pend);
    assert(role_pend->quarantined == 1);
    assert(dev_pend->binding != NULL);
    assert(dev_pend->binding->module_role == role_pend);
    assert(test_retain_calls == 0);
    assert(test_release_calls == 0);
    assert(xaverius_module_role_count == 2);

    /* Now Fini again: SUCCESS role finalized (freed), FAILURE role retained.
     * Quarantine is cleared during Fini() when SUCCESS role is finalized. */
    reset_hook_counts();
    test_event_log("registry_fini_start");
    XaveriusRegistryFini();
    test_event_log("registry_fini_complete");
    /* Role-owned release_module_role called exactly once during finalization.
     * Binding release via ModuleRoleRelease no longer calls DDX hook. */
    assert(test_release_calls == 1);  /* role-owned shared-resource release */
    assert(test_retain_calls == 0);
    assert(xaverius_physical_device_count == 1); /* only FAILURE device retained */
    assert(xaverius_module_role_count == 1);     /* only FAILURE role retained */

    /* Only FAILURE role still findable; PENDING role was finalized. */
    assert(test_find_module_role_by_generation(role_pend_gen) == NULL);
    assert(test_find_module_role_by_generation(role_fail_gen) == role_fail);
    assert(role_fail->quarantined == 1);

    /* Retained role remains valid — verify binding still references it. */
    assert(dev_fail->binding != NULL);
    assert(dev_fail->binding->module_role == role_fail);

    /* Release remaining references. Role stays quarantined (FAILURE roles
     * are never retired). Device and role remain in lists — this is
     * expected for permanently failed roles. */
    XaveriusPhysicalDeviceRelease(dev_fail);
    /* XaveriusModuleRoleFinalize(role_fail) would be a no-op — role is
     * quarantined and stays retained until server shutdown. */
    
}

static void
xaverius_registry_preference_cannot_replace_published(void)
{
    static ClientRec test_client;
    static int dix_inited;
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role1 = NULL;
    XaveriusModuleRole *role2 = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    XaveriusPhysicalDevice *dev2 = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    uint64_t dev_gen2 = 0, bind_gen2 = 0;
    static const char *prefs[] = { "preferred-role", NULL };
    XID pub_xid = 0;
    void *res = NULL;
    int rc;

    if (!dix_inited) {
        dixResetPrivates();
        memset(&test_client, 0, sizeof(test_client));
        test_client.index = 1;
        test_client.clientAsMask = ((XID)1 << CLIENTOFFSET);
        serverClient = &test_client;
        InitClient(serverClient, 0, (void *)NULL);
        assert(InitClientResources(serverClient));
        dix_inited = 1;
    }

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=prefs,.ddx_binding_preference_count=1}) == true);

    make_valid_desc(&desc, "other-role");
    assert(XaveriusModuleRoleCreate(&desc, &role1) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 60;
    id.device = 1;
    memset(id.driver_uuid, 0x11, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role1);

    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);
    assert(xaverius_physical_device_count == 1);

    assert(XaveriusPhysicalDevicePublish(dev, dev_gen, &pub_xid) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev->xid != 0);

    res = NULL;
    rc = dixLookupResourceByType(&res, dev->xid, XaveriusPhysicalDeviceType,
                                 serverClient, DixReadAccess);
    assert(rc == Success);

    make_valid_desc(&desc, "preferred-role");
    assert(XaveriusModuleRoleCreate(&desc, &role2) == XAVERIUS_REGISTRY_SUCCESS);
    setup_min_reg(&reg, &id, &ops, role2);

    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev2, &dev_gen2,
                                             &bind_gen2) == XAVERIUS_REGISTRY_AMBIGUOUS);
    assert(dev2 == NULL);
    assert(dev->binding != NULL);
    assert(dev->device_generation == dev_gen);
    assert(dev->xid == pub_xid);
    assert(xaverius_physical_device_count == 1);

    XaveriusPhysicalDeviceRelease(dev);
    XaveriusModuleRoleFinalize(role1);
    XaveriusModuleRoleFinalize(role2);
    XaveriusRegistryFini();
    
}

static void
xaverius_registry_init_reentry(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;

    create_test_lease();

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    assert(xaverius_physical_device_count == 0);
    assert(xaverius_module_role_count == 0);

    make_valid_desc(&desc, "reentry-owner");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    assert(xaverius_module_role_count == 1);

    id.bus = 70;
    id.device = 1;
    memset(id.driver_uuid, 0x22, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);
    assert(xaverius_physical_device_count == 1);

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    assert(xaverius_module_role_count == 1);
    assert(xaverius_physical_device_count == 1);

    assert(role->owner_key != NULL);
    assert(dev->device_generation != 0);

    XaveriusModuleRoleAdmissionClose(role);
    XaveriusModuleRoleQuiesce(role);
    assert(role->quiesce_state == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    XaveriusPhysicalDeviceRelease(dev);
    XaveriusModuleRoleFinalize(role);
    XaveriusModuleRoleRelease(role, role->role_generation);
    XaveriusRegistryFini();
    assert(xaverius_module_role_count == 0);
    assert(xaverius_physical_device_count == 0);
}


static void
xaverius_registry_shared_owner_lease(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role1 = NULL;
    XaveriusModuleRole *role2 = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev1 = NULL;
    XaveriusPhysicalDevice *dev2 = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    uint64_t dev_gen2 = 0, bind_gen2 = 0;
    XaveriusModuleLease *lease1 = NULL;
    XaveriusModuleLease *lease2 = NULL;
    XaveriusRegistryResult res;
    static const char *prefs[] = { NULL };

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=prefs,.ddx_binding_preference_count=1}) == true);

    /* Create test lease using real API. The owner-to-lease mapping is
     * registry-owned and prevents a second lease for the same live owner. */
    create_test_lease();
    assert(test_find_module_lease_for_owner(test_fixture_owner) == test_lease);
    assert(XaveriusModuleLeaseCreate(test_fixture_owner, &res) == NULL);
    assert(res == XAVERIUS_REGISTRY_INTERNAL_ERROR);
    assert(test_lease->refcount == 1);

    /* Create first role with lease */
    make_valid_desc(&desc, "shared-lease-role-1");
    assert(XaveriusModuleRoleCreate(&desc, &role1) == XAVERIUS_REGISTRY_SUCCESS);
    lease1 = (XaveriusModuleLease *)XaveriusModuleRoleLease(role1);
    assert(lease1 != NULL);
    assert(lease1->refcount == 2);  /* owner (1) + role1 (1) */
    assert(lease1->module_owner_generation == test_fixture_owner->generation);

    /* Create second role sharing the same lease */
    make_valid_desc(&desc, "shared-lease-role-2");
    desc.module_lease = lease1;  /* same lease pointer */
    assert(XaveriusModuleRoleCreate(&desc, &role2) == XAVERIUS_REGISTRY_SUCCESS);
    lease2 = (XaveriusModuleLease *)XaveriusModuleRoleLease(role2);
    assert(lease2 == lease1);  /* same lease object */
    assert(lease1->refcount == 3);  /* owner (1) + role1 (1) + role2 (1) */

    /* Register devices for both roles */
    id.bus = 90;
    id.device = 1;
    memset(id.driver_uuid, 0x33, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;

    setup_min_reg(&reg, &id, &ops, role1);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev1, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev1 != NULL);

    id.device = 2;
    setup_min_reg(&reg, &id, &ops, role2);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev2, &dev_gen2,
                                             &bind_gen2) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev2 != NULL);

    /* Verify both roles retained the lease (owner refcount already 3) */
    assert(lease1->refcount == 3);

    /* Caller retains role references for binding lifetime.
     * Binding already holds one reference; caller acquires another.
     * Capture binding generations while caller references are held.
     * Remove bindings first, THEN release caller references, THEN finalize roles. */
    uint64_t bg1 = dev1->binding->binding_generation;
    uint64_t bg2 = dev2->binding->binding_generation;

    /* Acquire caller references for binding lifetime (binding already holds 1)
     * Caller's Retain adds one more (Create reference is already held). */
    assert(XaveriusModuleRoleRetain(role1, role1->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusModuleRoleRetain(role2, role2->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role1->caller_refcount == 3);  /* 1 Create + 1 binding + 1 caller Retain */
    assert(role2->caller_refcount == 3);

    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev1, dev_gen,
         role1->role_generation, bg1)
         == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev2, dev_gen2,
         role2->role_generation, bg2)
         == XAVERIUS_REGISTRY_SUCCESS);

    /* Release caller references after bindings removed */
    assert(XaveriusModuleRoleRelease(role1, role1->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusModuleRoleRelease(role2, role2->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role1->caller_refcount == 1);  /* Create reference still held */
    assert(role2->caller_refcount == 1);

    XaveriusPhysicalDeviceRelease(dev1);
    XaveriusPhysicalDeviceRelease(dev2);

    /* Release Create references before finalization */
    assert(XaveriusModuleRoleRelease(role1, role1->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusModuleRoleRelease(role2, role2->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role1->caller_refcount == 0);  /* all references released */
    assert(role2->caller_refcount == 0);

    /* Close admission and quiesce before finalization */
    XaveriusModuleRoleAdmissionClose(role1);
    XaveriusModuleRoleAdmissionClose(role2);
    assert(XaveriusModuleRoleQuiesce(role1) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(XaveriusModuleRoleQuiesce(role2) == XAVERIUS_MODULE_QUIESCE_SUCCESS);

    /* Finalize role1 - lease refcount should drop to 2 (owner + role2) */
    reset_hook_counts();
    res = XaveriusRegistryFinalizeModuleRoleShutdown(role1);
    assert(res == XAVERIUS_REGISTRY_SUCCESS);
    assert(lease1->refcount == 2);

    /* Finalize role2 - lease refcount should drop to 1 (owner only) */
    reset_hook_counts();
    res = XaveriusRegistryFinalizeModuleRoleShutdown(role2);
    assert(res == XAVERIUS_REGISTRY_SUCCESS);
    assert(lease1->refcount == 1);

    /* Owner still holds the lease; it is NOT freed yet */
    assert(lease1 != NULL);

    XaveriusRegistryFini();
    
}


/* Verify a failed final owner unpin preserves the role and retries once. */
/* Verify the owner's initial reference is dropped once when other lease refs remain. */
static void
xaverius_registry_owner_ref_released_once(void)
{
    XaveriusModuleLease *lease;
    ModuleOwnerPtr owner;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){
        .struct_size = sizeof(XaveriusRegistryCreateInfo),
        .abi_version = 1,
        .ddx_binding_preference_owner_keys = NULL,
        .ddx_binding_preference_count = 0
    }));

    create_test_lease();
    lease = test_lease;
    owner = test_fixture_owner;
    assert(XaveriusModuleLeaseRetain(lease) == XAVERIUS_REGISTRY_SUCCESS);
    assert(lease->refcount == 2);

    XaveriusRegistryFini();
    assert(lease->refcount == 1);
    assert(lease->owner_ref_released);
    assert(test_find_module_lease_for_owner(owner) == lease);
    assert(owner->pin_count == 1);

    /* A repeated cleanup pass must not consume the remaining reference. */
    XaveriusRegistryFini();
    assert(lease->refcount == 1);
    assert(owner->pin_count == 1);
    assert(XaveriusModuleLeaseRetain(lease) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);

    /* Release the remaining holder's reference; this performs the final unpin. */
    assert(XaveriusModuleLeaseRelease(lease) == XAVERIUS_REGISTRY_SUCCESS);
    assert(lease->released);
    assert(lease->module_owner == NULL);
    assert(owner->pin_count == 0);

    XaveriusRegistryFini();
    assert(xaverius_module_lease_count == 0);
    test_lease = NULL;
}

static void
xaverius_registry_owner_lease_retry_after_failed_unpin(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusModuleLease *lease;
    ModuleOwnerPtr owner;
    uint64_t role_generation;
    XaveriusRegistryResult res;
    static const char *prefs[] = { NULL };

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=prefs,.ddx_binding_preference_count=1}) == true);

    create_test_lease();
    owner = test_fixture_owner;
    owner->handle = NULL;
    owner->is_test_dummy = FALSE;
    owner->unload_pending = TRUE;

    make_valid_desc(&desc, "owner-lease-retry");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    lease = (XaveriusModuleLease *)XaveriusModuleRoleLease(role);
    assert(lease != NULL);
    role_generation = role->role_generation;

    XaveriusModuleRoleAdmissionClose(role);
    assert(XaveriusModuleRoleQuiesce(role) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(XaveriusModuleRoleRelease(role, role_generation) == XAVERIUS_REGISTRY_SUCCESS);

    LoaderTestFailNextUnload();
    res = XaveriusRegistryFinalizeModuleRoleShutdown(role);
    assert(res == XAVERIUS_REGISTRY_INTERNAL_ERROR);
    assert(test_find_module_role_by_generation(role_generation) == role);
    assert(role->lease_released);
    assert(lease->refcount == 1);
    assert(!lease->released);
    assert(test_find_module_lease_for_owner(owner) == lease);
    assert(owner->pin_count == 0);
    assert(owner->unload_failed);

    /* RegistryFini retries the same owner reference after the injected failure. */
    XaveriusRegistryFini();
    assert(test_fixture_module->owner == NULL);
    test_lease = NULL;
    free((void *)test_fixture_module->VersionInfo);
    free(test_fixture_module);
    test_fixture_module = NULL;
    test_fixture_owner = NULL;
}

/* Owner generation mismatch must fail closed without losing the retry handle. */
static void
xaverius_registry_owner_generation_mismatch_fails_closed(void)
{
    uint64_t owner_generation;
    XaveriusModuleLease *lease;
    XaveriusRegistryResult res;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){
        .struct_size = sizeof(XaveriusRegistryCreateInfo),
        .abi_version = 1
    }) == true);
    create_test_lease();
    lease = test_lease;
    assert(lease != NULL);
    assert(test_fixture_owner != NULL);
    assert(lease->module_owner_generation == test_fixture_owner->generation);

    owner_generation = test_fixture_owner->generation;
    test_fixture_owner->generation++;
    assert(XaveriusModuleLeaseCreate(test_fixture_owner, &res) == NULL);
    assert(res == XAVERIUS_REGISTRY_INTERNAL_ERROR);
    assert(XaveriusModuleLeaseRelease(lease) == XAVERIUS_REGISTRY_INTERNAL_ERROR);
    assert(lease->refcount == 1);
    assert(!lease->released);
    assert(lease->module_owner == test_fixture_owner);
    assert(test_fixture_owner->pin_count == 1);

    test_fixture_owner->generation = owner_generation;
    XaveriusRegistryFini();
    assert(test_fixture_owner->pin_count == 0);
    test_lease = NULL;
}

static void
xaverius_registry_owner_release_after_all_roles(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role1 = NULL;
    XaveriusModuleRole *role2 = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev1 = NULL;
    XaveriusPhysicalDevice *dev2 = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    uint64_t dev_gen2 = 0, bind_gen2 = 0;
    XaveriusModuleLease *lease = NULL;
    XaveriusRegistryResult res;
    static const char *prefs[] = { NULL };

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=prefs,.ddx_binding_preference_count=1}) == true);

    /* Create test lease using real API */
    create_test_lease();

    /* Create two roles sharing one lease */
    make_valid_desc(&desc, "owner-release-role-1");
    assert(XaveriusModuleRoleCreate(&desc, &role1) == XAVERIUS_REGISTRY_SUCCESS);
    lease = (XaveriusModuleLease *)XaveriusModuleRoleLease(role1);
    assert(lease != NULL);
    assert(lease->refcount == 2);  /* owner + role1 */

    make_valid_desc(&desc, "owner-release-role-2");
    desc.module_lease = lease;
    assert(XaveriusModuleRoleCreate(&desc, &role2) == XAVERIUS_REGISTRY_SUCCESS);
    assert(lease->refcount == 3);  /* owner + role1 + role2 */

    /* Register devices */
    id.bus = 91;
    id.device = 1;
    memset(id.driver_uuid, 0x44, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;

    setup_min_reg(&reg, &id, &ops, role1);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev1, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);

    id.device = 2;
    setup_min_reg(&reg, &id, &ops, role2);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev2, &dev_gen2,
                                             &bind_gen2) == XAVERIUS_REGISTRY_SUCCESS);

    /* Capture binding generations while caller references are still held.
     * Remove bindings first (while caller refs are held), THEN release
     * caller references, THEN finalize roles. */
    uint64_t bg1 = dev1->binding->binding_generation;
    uint64_t bg2 = dev2->binding->binding_generation;

    /* Acquire caller references for binding lifetime (binding already holds 1)
     * Caller's Retain adds one more (Create reference is already held). */
    assert(XaveriusModuleRoleRetain(role1, role1->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusModuleRoleRetain(role2, role2->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role1->caller_refcount == 3);  /* 1 Create + 1 binding + 1 caller Retain */
    assert(role2->caller_refcount == 3);

    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev1, dev_gen,
         role1->role_generation, bg1)
         == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev2, dev_gen2,
         role2->role_generation, bg2)
         == XAVERIUS_REGISTRY_SUCCESS);

    /* Release caller references after bindings removed */
    assert(XaveriusModuleRoleRelease(role1, role1->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusModuleRoleRelease(role2, role2->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role1->caller_refcount == 1);  /* 1 Create still held after binding+caller released */
    assert(role2->caller_refcount == 1);

    XaveriusPhysicalDeviceRelease(dev1);
    XaveriusPhysicalDeviceRelease(dev2);

    /* Release Create references before finalization */
    assert(XaveriusModuleRoleRelease(role1, role1->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusModuleRoleRelease(role2, role2->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role1->caller_refcount == 0);  /* all references released */
    assert(role2->caller_refcount == 0);

    /* Finalize both roles first (normative: owner releases only after all roles finalize) */
    XaveriusModuleRoleAdmissionClose(role1);
    XaveriusModuleRoleAdmissionClose(role2);
    assert(XaveriusModuleRoleQuiesce(role1) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(XaveriusModuleRoleQuiesce(role2) == XAVERIUS_MODULE_QUIESCE_SUCCESS);

    reset_hook_counts();
    res = XaveriusRegistryFinalizeModuleRoleShutdown(role1);
    assert(res == XAVERIUS_REGISTRY_SUCCESS);
    assert(lease->refcount == 2);  /* owner + role2 */

    reset_hook_counts();
    res = XaveriusRegistryFinalizeModuleRoleShutdown(role2);
    assert(res == XAVERIUS_REGISTRY_SUCCESS);
    assert(lease->refcount == 0);
    assert(lease->released);
    assert(lease->module_owner == NULL);
    assert(test_fixture_owner->pin_count == 0);

    /* The final role automatically released the owner's original reference. */
    XaveriusRegistryFini();
    test_lease = NULL;
    
}


static void
xaverius_registry_failed_role_creation_no_lease(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusModuleLease *lease = NULL;
    static const char *prefs[] = { NULL };

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=prefs,.ddx_binding_preference_count=1}) == true);

    /* Create a lease using real API */
    create_test_lease();

    /* Create a role with the lease */
    make_valid_desc(&desc, "lease-for-failed-create");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    lease = (XaveriusModuleLease *)XaveriusModuleRoleLease(role);
    assert(lease != NULL);
    assert(lease->refcount == 2);  /* owner + role */

    /* Now try to create another role with INVALID descriptor (missing hooks) */
    XaveriusModuleRole *bad_role = NULL;
    memset(&desc, 0, sizeof(desc));
    desc.struct_size = sizeof(desc);
    desc.abi_version = XAVERIUS_MODULE_ROLE_DESCRIPTOR_ABI_VERSION;
    desc.owner_key = "bad-role";
    desc.module_lease = lease;
    desc.retain_module_role = NULL;  /* INVALID: missing hook */
    desc.release_module_role = counting_release;
    desc.quiesce_module_role = counting_quiesce;

    assert(XaveriusModuleRoleCreate(&desc, &bad_role) == XAVERIUS_REGISTRY_INVALID_ARGUMENT);
    assert(bad_role == NULL);

    /* Lease refcount should be unchanged (still owner + role) */
    reset_hook_counts();
    assert(lease->refcount == 2);

    /* Clean up */
    XaveriusRegistryFinalizeModuleRoleShutdown(role);
    XaveriusRegistryFini();
    
}


static void
xaverius_registry_permanent_role_no_loader_lease(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    XaveriusRegistryResult res;
    static const char *prefs[] = { NULL };

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=prefs,.ddx_binding_preference_count=1}) == true);

    /* Create role WITHOUT a module lease (permanent role) */
    memset(&desc, 0, sizeof(desc));
    desc.struct_size = sizeof(desc);
    desc.abi_version = XAVERIUS_MODULE_ROLE_DESCRIPTOR_ABI_VERSION;
    desc.owner_key = "permanent-role";
    desc.module_lease = NULL;  /* no loader lease */
    desc.retain_module_role = counting_retain;
    desc.release_module_role = counting_release;
    desc.quiesce_module_role = counting_quiesce;

    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusModuleRoleLease(role) == NULL);

    /* Register a device */
    id.bus = 92;
    id.device = 1;
    memset(id.driver_uuid, 0x55, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);

    /* Quiesce and finalize - should call role hooks exactly once each.
     * Permanent roles can only quiesce after shutdown begins.
     */
    assert(XaveriusRegistryBeginShutdown() == true);
    reset_hook_counts();
    XaveriusModuleRoleAdmissionClose(role);
    assert(XaveriusModuleRoleQuiesce(role) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(test_quiesce_calls == 1);

    /* Release device binding via RemoveDeviceBackendBinding (frees binding,
     * calls ModuleRoleRelease which decrements caller_refcount only).
     * DDX retain/release hooks are exact-once at Create/Finalize, not per binding. */
    reset_hook_counts();
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev, dev_gen, role->role_generation, dev->binding->binding_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(test_release_calls == 0);  /* no DDX hook on binding release */

    /* Release caller reference */
    XaveriusPhysicalDeviceRelease(dev);

    /* Release Create reference before finalization */
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role->caller_refcount == 0);

    reset_hook_counts();
    res = XaveriusRegistryFinalizeModuleRoleShutdown(role);
    assert(res == XAVERIUS_REGISTRY_SUCCESS);
    assert(test_release_calls == 1);  /* role-resource release hook called once */

    XaveriusRegistryFini();
    
}

/* Regression: permanent role void finalizer must refuse while admission is OPEN. */
static void
xaverius_registry_permanent_void_finalize_refuses_open_admission(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    XaveriusRegistryResult res;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);

    memset(&desc, 0, sizeof(desc));
    desc.struct_size = sizeof(desc);
    desc.abi_version = XAVERIUS_MODULE_ROLE_DESCRIPTOR_ABI_VERSION;
    desc.owner_key = "permanent-open-adm";
    desc.module_lease = NULL;
    desc.retain_module_role = counting_retain;
    desc.release_module_role = counting_release;
    desc.quiesce_module_role = counting_quiesce;

    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusModuleRoleLease(role) == NULL);

    id.bus = 203;
    id.device = 1;
    memset(id.driver_uuid, 0xaa, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);

    /* Do NOT close admission, do NOT quiesce */
    /* Void finalizer must refuse - admission is OPEN */
    XaveriusModuleRoleFinalize(role);
    assert(role->quiesce_state == XAVERIUS_MODULE_QUIESCE_ACTIVE);
    assert(role->caller_refcount == 2);  /* Create reference + binding reference */

    /* Clean up: release Create reference, then finalize properly */
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusRegistryBeginShutdown() == true);
    XaveriusModuleRoleAdmissionClose(role);
    assert(XaveriusModuleRoleQuiesce(role) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev, dev_gen,
         role->role_generation, dev->binding->binding_generation) == XAVERIUS_REGISTRY_SUCCESS);
    XaveriusPhysicalDeviceRelease(dev);
    res = XaveriusRegistryFinalizeModuleRoleShutdown(role);
    assert(res == XAVERIUS_REGISTRY_SUCCESS);

    XaveriusRegistryFini();
}

/* Regression: permanent role void finalizer must refuse before successful quiescence. */
static void
xaverius_registry_permanent_void_finalize_refuses_unquiesced(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);

    memset(&desc, 0, sizeof(desc));
    desc.struct_size = sizeof(desc);
    desc.abi_version = XAVERIUS_MODULE_ROLE_DESCRIPTOR_ABI_VERSION;
    desc.owner_key = "permanent-unquiesced";
    desc.module_lease = NULL;
    desc.retain_module_role = counting_retain;
    desc.release_module_role = counting_release;
    desc.quiesce_module_role = counting_quiesce;

    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusModuleRoleLease(role) == NULL);

    id.bus = 204;
    id.device = 1;
    memset(id.driver_uuid, 0xbb, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);

    /* Close admission but do NOT quiesce */
    XaveriusModuleRoleAdmissionClose(role);

    /* Void finalizer must refuse - quiesce_state != SUCCESS */
    XaveriusModuleRoleFinalize(role);
    assert(role->quiesce_state == XAVERIUS_MODULE_QUIESCE_ACTIVE);

    /* Clean up */
    XaveriusRegistryBeginShutdown();
    XaveriusModuleRoleAdmissionClose(role);
    assert(XaveriusModuleRoleQuiesce(role) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev, dev_gen,
         role->role_generation, dev->binding->binding_generation) == XAVERIUS_REGISTRY_SUCCESS);
    XaveriusPhysicalDeviceRelease(dev);
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    XaveriusRegistryFinalizeModuleRoleShutdown(role);

    XaveriusRegistryFini();
}

/* Regression: permanent role void finalizer must refuse when caller_refcount > 0. */
static void
xaverius_registry_permanent_void_finalize_refuses_caller_refs(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);

    memset(&desc, 0, sizeof(desc));
    desc.struct_size = sizeof(desc);
    desc.abi_version = XAVERIUS_MODULE_ROLE_DESCRIPTOR_ABI_VERSION;
    desc.owner_key = "permanent-caller-refs";
    desc.module_lease = NULL;
    desc.retain_module_role = counting_retain;
    desc.release_module_role = counting_release;
    desc.quiesce_module_role = counting_quiesce;

    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusModuleRoleLease(role) == NULL);

    id.bus = 205;
    id.device = 1;
    memset(id.driver_uuid, 0xcc, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);

    /* Hold caller reference (binding exists) */
    /* Do NOT close admission, do NOT remove binding */

    /* Void finalizer must refuse - caller_refcount > 0 (binding holds ref) */
    XaveriusModuleRoleFinalize(role);
    assert(role->quiesce_state == XAVERIUS_MODULE_QUIESCE_ACTIVE);

    /* Clean up */
    XaveriusRegistryBeginShutdown();
    XaveriusModuleRoleAdmissionClose(role);
    assert(XaveriusModuleRoleQuiesce(role) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev, dev_gen,
         role->role_generation, dev->binding->binding_generation) == XAVERIUS_REGISTRY_SUCCESS);
    XaveriusPhysicalDeviceRelease(dev);
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    XaveriusRegistryFinalizeModuleRoleShutdown(role);

    XaveriusRegistryFini();
}

/* Regression: permanent role void finalizer must refuse when exec_ref > 0. */
static void
xaverius_registry_permanent_void_finalize_refuses_exec_ref(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);

    memset(&desc, 0, sizeof(desc));
    desc.struct_size = sizeof(desc);
    desc.abi_version = XAVERIUS_MODULE_ROLE_DESCRIPTOR_ABI_VERSION;
    desc.owner_key = "permanent-exec-ref";
    desc.module_lease = NULL;
    desc.retain_module_role = counting_retain;
    desc.release_module_role = counting_release;
    desc.quiesce_module_role = counting_quiesce;

    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusModuleRoleLease(role) == NULL);

    id.bus = 206;
    id.device = 1;
    memset(id.driver_uuid, 0xdd, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);

    /* Acquire exec ref */
    assert(XaveriusModuleRoleAcquireExecRef(role) == true);
    assert(role->exec_ref == 1);

    /* Void finalizer must refuse - exec_ref > 0 */
    XaveriusModuleRoleFinalize(role);
    assert(role->quiesce_state == XAVERIUS_MODULE_QUIESCE_ACTIVE);
    assert(role->exec_ref == 1);

    /* Clean up */
    XaveriusModuleRoleReleaseExecRef(role);
    XaveriusRegistryBeginShutdown();
    XaveriusModuleRoleAdmissionClose(role);
    assert(XaveriusModuleRoleQuiesce(role) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev, dev_gen,
         role->role_generation, dev->binding->binding_generation) == XAVERIUS_REGISTRY_SUCCESS);
    XaveriusPhysicalDeviceRelease(dev);
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    XaveriusRegistryFinalizeModuleRoleShutdown(role);

    XaveriusRegistryFini();
}

/* Regression: permanent role void finalizer must succeed after proper shutdown sequence. */
static void
xaverius_registry_permanent_void_finalize_succeeds_after_proper_shutdown(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);

    memset(&desc, 0, sizeof(desc));
    desc.struct_size = sizeof(desc);
    desc.abi_version = XAVERIUS_MODULE_ROLE_DESCRIPTOR_ABI_VERSION;
    desc.owner_key = "permanent-shutdown-ok";
    desc.module_lease = NULL;
    desc.retain_module_role = counting_retain;
    desc.release_module_role = counting_release;
    desc.quiesce_module_role = counting_quiesce;

    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusModuleRoleLease(role) == NULL);

    id.bus = 207;
    id.device = 1;
    memset(id.driver_uuid, 0xee, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);

    /* Proper shutdown sequence */
    assert(XaveriusRegistryBeginShutdown() == true);
    XaveriusModuleRoleAdmissionClose(role);
    assert(XaveriusModuleRoleQuiesce(role) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev, dev_gen,
         role->role_generation, dev->binding->binding_generation) == XAVERIUS_REGISTRY_SUCCESS);
    XaveriusPhysicalDeviceRelease(dev);
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);

    /* Now void finalizer should succeed */
    XaveriusModuleRoleFinalize(role);
    /* role is now freed - do not dereference */

    XaveriusRegistryFini();
}


static void
xaverius_registry_ordered_exact_once_release(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    XaveriusModuleLease *lease = NULL;
    XaveriusRegistryResult res;
    static const char *prefs[] = { NULL };

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);
    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=prefs,.ddx_binding_preference_count=1}) == true);

    /* Create test lease using real API */
    create_test_lease();

    /* Create role with lease */
    make_valid_desc(&desc, "ordered-release-role");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    lease = (XaveriusModuleLease *)XaveriusModuleRoleLease(role);
    assert(lease != NULL);
    assert(lease->refcount == 2);  /* owner + role */

    /* Register device */
    id.bus = 93;
    id.device = 1;
    memset(id.driver_uuid, 0x66, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);

    /* Quiesce SUCCESS */
    reset_hook_counts();
    XaveriusModuleRoleAdmissionClose(role);
    assert(XaveriusModuleRoleQuiesce(role) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(test_quiesce_calls == 1);

    /* Release device binding via RemoveDeviceBackendBinding (frees binding,
     * calls ModuleRoleRelease which decrements caller_refcount only).
     * DDX retain/release hooks are exact-once at Create/Finalize, not per binding. */
    reset_hook_counts();
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev, dev_gen, role->role_generation, dev->binding->binding_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(test_release_calls == 0);  /* no DDX hook on binding release */

    /* Release caller reference */
    XaveriusPhysicalDeviceRelease(dev);

    /* Release Create reference before finalization */
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role->caller_refcount == 0);

    /* Finalize role - should release role-resource THEN lease, exactly once each */
    reset_hook_counts();
    test_event_count = 0;  /* clear event log for this sequence */
    res = XaveriusRegistryFinalizeModuleRoleShutdown(role);
    assert(res == XAVERIUS_REGISTRY_SUCCESS);

    /* Verify ordered release: role-resource release FIRST, then lease release */
    assert(test_release_calls == 1);  /* role-resource release */

    /* Verify event log order for role-resource release */
    assert(test_event_count >= 1);
    assert(strcmp(test_events[test_event_count - 1].event, "role_resource_release") == 0);

    /* Verify lease refcount: owner only (1) */
    assert(lease->refcount == 1);

    XaveriusRegistryFini();
    
}


/* New tests for normative ModuleLease API requirements */


/* New tests for normative ModuleLease API requirements */

static void
ensure_test_fixture(void)
{
    if (test_fixture_module != NULL) {
        if (test_lease != NULL) {
            bool found = false;
            if (xaverius_module_lease_count != 0) {
                XaveriusModuleLease *tracked;
                xorg_list_for_each_entry(tracked, &xaverius_module_leases, list) {
                    if (tracked == test_lease) {
                        found = true;
                        break;
                    }
                }
            }
            if (found) {
                if (xaverius_module_role_count != 0) {
                    XaveriusModuleRole *role;
                    xorg_list_for_each_entry(role, &xaverius_module_roles, list) {
                        assert(role->module_lease != test_lease);
                        assert(role->module_owner != test_fixture_owner);
                    }
                }
                assert(test_lease->refcount <= 1);
                if (test_lease->owner_ref_released) {
                    assert(test_lease->refcount == 0);
                } else if (test_lease->refcount == 1) {
                    assert(XaveriusModuleLeaseRelease(test_lease) == XAVERIUS_REGISTRY_SUCCESS);
                }
            }
            test_lease = NULL;
        }
        if (xaverius_module_role_count != 0) {
            XaveriusModuleRole *role;
            xorg_list_for_each_entry(role, &xaverius_module_roles, list) {
                assert(role->module_owner != test_fixture_owner);
            }
        }
        if (test_fixture_module->owner != NULL) {
            assert(test_find_module_lease_for_owner(test_fixture_module->owner) == NULL);
        }
        destroy_test_dummy_module(test_fixture_module);
        test_fixture_module = NULL;
        test_fixture_owner = NULL;
    }

    test_fixture_module = calloc(1, sizeof(ModuleDesc));
    assert(test_fixture_module != NULL);
    create_test_dummy_module(test_fixture_module);
    LoaderInitLoadedModules();
    xorg_list_append(&test_fixture_owner->loaded_list, &moduleLoadedList);
}

static void
xaverius_registry_lease_refcount_overflow(void)
{
    XaveriusModuleLease *lease = NULL;
    XaveriusRegistryResult res;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);

    /* Create a lease using real API */
    ensure_test_fixture();
    test_lease_create_result = XAVERIUS_REGISTRY_SUCCESS;
    lease = XaveriusModuleLeaseCreate(test_fixture_owner, &test_lease_create_result);
    assert(lease != NULL);
    assert(test_lease_create_result == XAVERIUS_REGISTRY_SUCCESS);
    assert(lease->refcount == 1);

    /* Set the synthetic count directly; iterating billions of retains would
     * test loop throughput rather than the overflow guard. */
    lease->refcount = UINT32_MAX - 1;
    assert(lease->refcount == UINT32_MAX - 1);

    /* One more retain should succeed (reaches UINT32_MAX) */
    res = XaveriusModuleLeaseRetain(lease);
    assert(res == XAVERIUS_REGISTRY_SUCCESS);
    assert(lease->refcount == UINT32_MAX);

    /* Next retain should fail with INTERNAL_ERROR */
    res = XaveriusModuleLeaseRetain(lease);
    assert(res == XAVERIUS_REGISTRY_INTERNAL_ERROR);
    assert(lease->refcount == UINT32_MAX);  /* unchanged */

    /* Drop the synthetic test-only retains, leaving the owner's one reference. */
    lease->refcount = 1;
    test_lease = lease;

    XaveriusRegistryFini();
}


static void
xaverius_registry_lease_duplicate_release(void)
{
    XaveriusModuleLease *lease = NULL;
    XaveriusRegistryResult res;

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);

    /* Create a lease using real API */
    ensure_test_fixture();
    test_lease_create_result = XAVERIUS_REGISTRY_SUCCESS;
    lease = XaveriusModuleLeaseCreate(test_fixture_owner, &test_lease_create_result);
    assert(lease != NULL);
    assert(test_lease_create_result == XAVERIUS_REGISTRY_SUCCESS);
    assert(lease->refcount == 1);
    test_lease = lease;

    /* Release NULL lease - should fail with INVALID_ARGUMENT */
    res = XaveriusModuleLeaseRelease(NULL);
    assert(res == XAVERIUS_REGISTRY_INVALID_ARGUMENT);

    /* Release once - the owner reference reaches zero; storage remains
     * registry-owned until RegistryFini. */
    res = XaveriusModuleLeaseRelease(lease);
    assert(res == XAVERIUS_REGISTRY_SUCCESS);
    assert(lease->released);

    /* Duplicate release is invalid and must not mutate the lease. */
    res = XaveriusModuleLeaseRelease(lease);
    assert(res == XAVERIUS_REGISTRY_INVALID_ARGUMENT);

XaveriusRegistryFini();
}


static void
xaverius_registry_lease_retain_refuses_shutdown(void)
{
    XaveriusRegistryResult result;

    create_test_lease();
    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){
        .struct_size = sizeof(XaveriusRegistryCreateInfo),
        .abi_version = 1
    }));
    assert(XaveriusModuleLeaseRetain(test_lease) == XAVERIUS_REGISTRY_SUCCESS);
    assert(test_lease->refcount == 2);
    assert(XaveriusModuleLeaseRelease(test_lease) == XAVERIUS_REGISTRY_SUCCESS);
    assert(test_lease->refcount == 1);

    assert(XaveriusRegistryBeginShutdown());
    result = XaveriusModuleLeaseRetain(test_lease);
    assert(result == XAVERIUS_REGISTRY_UNAVAILABLE);
    assert(test_lease->refcount == 1);

    XaveriusRegistryFini();
    test_lease = NULL;
}

static void
xaverius_registry_init_idempotent_after_shutdown(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;

    /* Initial init */
    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);

    /* Create a permanent role (no lease) */
    make_valid_desc(&desc, "permanent-init-role");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusModuleRoleLease(role) == NULL);

    /* Register a device */
    id.bus = 98;
    id.device = 1;
    memset(id.driver_uuid, 0x77, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);

    /* Shutdown sequence begins */
    assert(XaveriusRegistryBeginShutdown() == true);

    /* Permanent role can now quiesce */
    reset_hook_counts();
    XaveriusModuleRoleAdmissionClose(role);
    assert(XaveriusModuleRoleQuiesce(role) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(test_quiesce_calls == 1);

    /* Release device binding (frees binding, decrements caller_refcount;
     * DDX retain/release hooks exact-once at Create/Finalize) */
    reset_hook_counts();
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev, dev_gen, role->role_generation, dev->binding->binding_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(test_release_calls == 0);  /* no DDX hook on binding release */

    /* Release caller reference */
    XaveriusPhysicalDeviceRelease(dev);

    /* Release Create reference before finalization */
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role->caller_refcount == 0);

    /* Finalize role */
    reset_hook_counts();
    XaveriusRegistryResult res = XaveriusRegistryFinalizeModuleRoleShutdown(role);
    assert(res == XAVERIUS_REGISTRY_SUCCESS);
    assert(test_release_calls == 1);

    XaveriusRegistryFini();

    /* Now re-init - should work without resetting shutdown state prematurely */
    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);

    /* Verify idempotent init works - shutdown state was reset by Fini */
    XaveriusRegistryFini();
}

/* Regression: finalization must refuse while admission is still open. */
static void
xaverius_registry_finalize_refuses_open_admission(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    XaveriusRegistryResult res;

    create_test_lease();

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);

    make_valid_desc(&desc, "open-admission-role");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 200;
    id.device = 1;
    memset(id.driver_uuid, 0xdd, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);

    /* Do NOT close admission - admission remains OPEN */
    /* Do NOT quiesce */

    /* Finalize must REFUSE while admission is OPEN */
    res = XaveriusRegistryFinalizeModuleRoleShutdown(role);
    assert(res == XAVERIUS_REGISTRY_UNAVAILABLE);
    assert(role->quarantined == 1);

    /* Role is still alive (quarantined) */

    /* Now close admission and quiesce */
    XaveriusModuleRoleAdmissionClose(role);
    assert(XaveriusModuleRoleQuiesce(role) == XAVERIUS_MODULE_QUIESCE_SUCCESS);

    /* Remove device binding first (releases binding's role reference) */
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev, dev_gen,
         role->role_generation, dev->binding->binding_generation)
         == XAVERIUS_REGISTRY_SUCCESS);

    /* Release Create reference */
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role->caller_refcount == 0);

    /* Finalize must succeed now that admission is closed and quiesced */
    reset_hook_counts();
    res = XaveriusRegistryFinalizeModuleRoleShutdown(role);
    assert(res == XAVERIUS_REGISTRY_SUCCESS);

    /* Role is freed here - do NOT dereference role after this point.
     * Capture needed state BEFORE finalization if needed. */

    XaveriusRegistryFini();
}

/* Regression: finalization must refuse when quiesce_state != SUCCESS. */
static void
xaverius_registry_finalize_refuses_unquiesced(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    XaveriusRegistryResult res;

    create_test_lease();

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);

    make_valid_desc(&desc, "unquiesced-role");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    id.bus = 201;
    id.device = 1;
    memset(id.driver_uuid, 0xee, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);

    /* Close admission but do NOT quiesce */
    XaveriusModuleRoleAdmissionClose(role);

    /* Remove device binding first (releases binding's role reference) */
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev, dev_gen,
         role->role_generation, dev->binding->binding_generation)
         == XAVERIUS_REGISTRY_SUCCESS);

    /* Release Create reference */
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role->caller_refcount == 0);

    /* Finalize must refuse - quiesce_state != SUCCESS */
    res = XaveriusRegistryFinalizeModuleRoleShutdown(role);
    assert(res == XAVERIUS_REGISTRY_UNAVAILABLE);
    assert(role->quarantined == 1);

    /* Role is still alive (quarantined) - now quiesce and finalize */
    assert(XaveriusModuleRoleQuiesce(role) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    res = XaveriusRegistryFinalizeModuleRoleShutdown(role);
    assert(res == XAVERIUS_REGISTRY_SUCCESS);

    XaveriusRegistryFini();
}

/* Regression: void finalizer must refuse a leased role. */
static void
xaverius_registry_void_finalize_refuses_lease(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusModuleLease *lease = NULL;
    XaveriusRegistryResult res;

    create_test_lease();

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);

    make_valid_desc(&desc, "leased-role");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    lease = (XaveriusModuleLease *)XaveriusModuleRoleLease(role);
    assert(lease != NULL);
    assert(lease->refcount == 2);  /* owner + role */

    /* Void finalizer must refuse a leased role - must NOT free it */
    XaveriusModuleRoleFinalize(role);
    assert(role->quiesce_state == XAVERIUS_MODULE_QUIESCE_ACTIVE);
    assert(lease != NULL);

    /* Release Create reference */
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role->caller_refcount == 0);

    /* Now use the proper shutdown finalizer */
    XaveriusRegistryBeginShutdown();
    XaveriusModuleRoleAdmissionClose(role);
    assert(XaveriusModuleRoleQuiesce(role) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    res = XaveriusRegistryFinalizeModuleRoleShutdown(role);
    assert(res == XAVERIUS_REGISTRY_SUCCESS);

    XaveriusRegistryFini();
}

typedef struct {
    XaveriusModuleLease *lease;
    unsigned int iterations;
} XaveriusLeaseRaceArgs;

static void *
xaverius_module_lease_retain_release_worker(void *data)
{
    XaveriusLeaseRaceArgs *args = data;

    for (unsigned int i = 0; i < args->iterations; i++) {
        assert(XaveriusModuleLeaseRetain(args->lease) == XAVERIUS_REGISTRY_SUCCESS);
        assert(XaveriusModuleLeaseRelease(args->lease) == XAVERIUS_REGISTRY_SUCCESS);
    }
    return NULL;
}

static void
xaverius_registry_module_lease_concurrent_retain_release(void)
{
    enum { THREAD_COUNT = 8, ITERATIONS = 20000 };
    pthread_t threads[THREAD_COUNT];
    XaveriusLeaseRaceArgs args;

    create_test_lease();
    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){
        .struct_size = sizeof(XaveriusRegistryCreateInfo),
        .abi_version = 1
    }));
    args.lease = test_lease;
    args.iterations = ITERATIONS;
    for (unsigned int i = 0; i < THREAD_COUNT; i++) {
        assert(pthread_create(&threads[i], NULL,
                              xaverius_module_lease_retain_release_worker,
                              &args) == 0);
    }
    for (unsigned int i = 0; i < THREAD_COUNT; i++) {
        assert(pthread_join(threads[i], NULL) == 0);
    }
    assert(test_lease->refcount == 1);
    assert(!test_lease->release_in_progress);
    XaveriusRegistryFini();
    test_lease = NULL;
}

static void xaverius_role_race_retain(XaveriusModuleRole *role);
static void xaverius_role_race_release(XaveriusModuleRole *role);
static XaveriusModuleQuiescenceResult
xaverius_role_race_quiesce(XaveriusModuleRole *role);

typedef struct {
    XaveriusModuleLease *lease;
    uint64_t *values;
    unsigned int count;
    unsigned int thread_id;
} XaveriusGenerationRaceArgs;

static void *
xaverius_generation_race_worker(void *data)
{
    XaveriusGenerationRaceArgs *args = data;

    for (unsigned int i = 0; i < args->count; i++) {
        char owner_key[64];
        XaveriusModuleRoleDescriptor desc = {
            .struct_size = sizeof(XaveriusModuleRoleDescriptor),
            .abi_version = 1,
            .owner_key = owner_key,
            .module_lease = args->lease,
            .retain_module_role = xaverius_role_race_retain,
            .release_module_role = xaverius_role_race_release,
            .quiesce_module_role = xaverius_role_race_quiesce,
        };
        XaveriusModuleRole *role = NULL;

        snprintf(owner_key, sizeof(owner_key), "generation-race-%u-%u",
                 args->thread_id, i);
        assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
        assert(role != NULL);
        args->values[i] = role->role_generation;
        XaveriusModuleRoleAdmissionClose(role);
        assert(XaveriusModuleRoleQuiesce(role) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
        assert(XaveriusModuleRoleRelease(role, role->role_generation) ==
               XAVERIUS_REGISTRY_SUCCESS);
        assert(XaveriusRegistryFinalizeModuleRoleShutdown(role) ==
               XAVERIUS_REGISTRY_SUCCESS);
    }
    return NULL;
}

static int
xaverius_compare_generation_ids(const void *a, const void *b)
{
    uint64_t left = *(const uint64_t *)a;
    uint64_t right = *(const uint64_t *)b;

    return (left > right) - (left < right);
}

static void
xaverius_registry_generation_ids_are_unique_concurrently(void)
{
    enum { THREAD_COUNT = 8, IDS_PER_THREAD = 2048 };
    pthread_t threads[THREAD_COUNT];
    uint64_t ids[THREAD_COUNT * IDS_PER_THREAD];
    XaveriusGenerationRaceArgs args[THREAD_COUNT];
    XaveriusModuleRoleDescriptor keeper_desc;
    XaveriusModuleRole *keeper = NULL;

    create_test_lease();
    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){
        .struct_size = sizeof(XaveriusRegistryCreateInfo),
        .abi_version = 1
    }));
    make_valid_desc(&keeper_desc, "generation-race-keeper");
    assert(XaveriusModuleRoleCreate(&keeper_desc, &keeper) == XAVERIUS_REGISTRY_SUCCESS);

    for (unsigned int i = 0; i < THREAD_COUNT; i++) {
        args[i].lease = test_lease;
        args[i].values = &ids[i * IDS_PER_THREAD];
        args[i].count = IDS_PER_THREAD;
        args[i].thread_id = i;
        assert(pthread_create(&threads[i], NULL,
                              xaverius_generation_race_worker, &args[i]) == 0);
    }
    for (unsigned int i = 0; i < THREAD_COUNT; i++) {
        assert(pthread_join(threads[i], NULL) == 0);
    }
    qsort(ids, THREAD_COUNT * IDS_PER_THREAD, sizeof(ids[0]),
          xaverius_compare_generation_ids);
    for (unsigned int i = 0; i < THREAD_COUNT * IDS_PER_THREAD; i++) {
        assert(ids[i] != 0);
        if (i != 0) {
            assert(ids[i] != ids[i - 1]);
        }
    }
    assert(xaverius_module_role_count == 1);
    assert(test_lease->refcount == 2);
    assert(test_lease->pending_role_creates == 0);

    XaveriusModuleRoleAdmissionClose(keeper);
    assert(XaveriusModuleRoleQuiesce(keeper) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(XaveriusModuleRoleRelease(keeper, keeper->role_generation) ==
           XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusRegistryFinalizeModuleRoleShutdown(keeper) ==
           XAVERIUS_REGISTRY_SUCCESS);
    assert(test_lease->released);
    XaveriusRegistryFini();
    test_lease = NULL;
}

typedef struct {
    XaveriusModuleLease *lease;
    unsigned int thread_id;
    unsigned int iterations;
} XaveriusRoleRaceArgs;

static void
xaverius_role_race_retain(XaveriusModuleRole *role)
{
    (void)role;
}

static void
xaverius_role_race_release(XaveriusModuleRole *role)
{
    (void)role;
}

static XaveriusModuleQuiescenceResult
xaverius_role_race_quiesce(XaveriusModuleRole *role)
{
    (void)role;
    return XAVERIUS_MODULE_QUIESCE_SUCCESS;
}

static void *
xaverius_role_create_finalize_worker(void *data)
{
    XaveriusRoleRaceArgs *args = data;

    for (unsigned int i = 0; i < args->iterations; i++) {
        char owner_key[64];
        XaveriusModuleRoleDescriptor desc = {
            .struct_size = sizeof(XaveriusModuleRoleDescriptor),
            .abi_version = 1,
            .owner_key = owner_key,
            .module_lease = args->lease,
            .retain_module_role = xaverius_role_race_retain,
            .release_module_role = xaverius_role_race_release,
            .quiesce_module_role = xaverius_role_race_quiesce,
        };
        XaveriusModuleRole *role = NULL;

        snprintf(owner_key, sizeof(owner_key), "role-race-%u-%u",
                 args->thread_id, i);
        assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
        assert(role != NULL);
        XaveriusModuleRoleAdmissionClose(role);
        assert(XaveriusModuleRoleQuiesce(role) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
        assert(XaveriusModuleRoleRelease(role, role->role_generation) ==
               XAVERIUS_REGISTRY_SUCCESS);
        assert(XaveriusRegistryFinalizeModuleRoleShutdown(role) ==
               XAVERIUS_REGISTRY_SUCCESS);
    }
    return NULL;
}

static void
xaverius_registry_concurrent_role_create_finalize(void)
{
    enum { THREAD_COUNT = 4, ITERATIONS = 128 };
    pthread_t threads[THREAD_COUNT];
    XaveriusRoleRaceArgs args[THREAD_COUNT];
    XaveriusModuleRoleDescriptor keeper_desc;
    XaveriusModuleRole *keeper = NULL;

    create_test_lease();
    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){
        .struct_size = sizeof(XaveriusRegistryCreateInfo),
        .abi_version = 1
    }));
    make_valid_desc(&keeper_desc, "role-race-keeper");
    assert(XaveriusModuleRoleCreate(&keeper_desc, &keeper) == XAVERIUS_REGISTRY_SUCCESS);

    for (unsigned int i = 0; i < THREAD_COUNT; i++) {
        args[i].lease = test_lease;
        args[i].thread_id = i;
        args[i].iterations = ITERATIONS;
        assert(pthread_create(&threads[i], NULL,
                              xaverius_role_create_finalize_worker, &args[i]) == 0);
    }
    for (unsigned int i = 0; i < THREAD_COUNT; i++) {
        assert(pthread_join(threads[i], NULL) == 0);
    }

    assert(xaverius_module_role_count == 1);
    assert(test_lease->refcount == 2);
    assert(test_lease->pending_role_creates == 0);

    XaveriusModuleRoleAdmissionClose(keeper);
    assert(XaveriusModuleRoleQuiesce(keeper) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(XaveriusModuleRoleRelease(keeper, keeper->role_generation) ==
           XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusRegistryFinalizeModuleRoleShutdown(keeper) ==
           XAVERIUS_REGISTRY_SUCCESS);
    assert(test_lease->released);
    XaveriusRegistryFini();
    test_lease = NULL;
}

/* Regression: Retain overflow classification (caller_refcount = UINT32_MAX). */
static void
xaverius_registry_retain_overflow(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusRegistryResult res;

    create_test_lease();

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);

    make_valid_desc(&desc, "overflow-role");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    /* caller_refcount starts at 1 (Create reference) */
    assert(role->caller_refcount == 1);

    /* Overflow: set caller_refcount to UINT32_MAX directly to simulate */
    role->caller_refcount = UINT32_MAX;

    /* Retain must fail with INTERNAL_ERROR */
    res = XaveriusModuleRoleRetain(role, role->role_generation);
    assert(res == XAVERIUS_REGISTRY_INTERNAL_ERROR);
    assert(role->caller_refcount == UINT32_MAX);  /* unchanged */

    /* Restore counter and perform proper shutdown */
    role->caller_refcount = 1;
    /* Release the Create reference before finalization */
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role->caller_refcount == 0);
    assert(XaveriusRegistryBeginShutdown() == true);
    XaveriusModuleRoleAdmissionClose(role);
    assert(XaveriusModuleRoleQuiesce(role) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    res = XaveriusRegistryFinalizeModuleRoleShutdown(role);
    assert(res == XAVERIUS_REGISTRY_SUCCESS);

    XaveriusRegistryFini();
}

/* Regression: Retain overflow during device registration. */
static void
xaverius_registry_retain_overflow_registration(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    XaveriusRegistryResult res;

    create_test_lease();

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);

    make_valid_desc(&desc, "overflow-reg-role");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    /* Set caller_refcount to UINT32_MAX to simulate overflow */
    role->caller_refcount = UINT32_MAX;

    id.bus = 202;
    id.device = 1;
    memset(id.driver_uuid, 0xff, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);

    /* Registration must fail with INTERNAL_ERROR due to overflow */
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_INTERNAL_ERROR);
    assert(dev == NULL);
    assert(role->caller_refcount == UINT32_MAX);  /* unchanged, no leak */

    /* Restore counter and clean up */
    role->caller_refcount = 1;
    assert(XaveriusRegistryBeginShutdown() == true);
    XaveriusModuleRoleAdmissionClose(role);
    assert(XaveriusModuleRoleQuiesce(role) == XAVERIUS_MODULE_QUIESCE_SUCCESS);

    /* Release Create reference before finalization */
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role->caller_refcount == 0);

    res = XaveriusRegistryFinalizeModuleRoleShutdown(role);
    assert(res == XAVERIUS_REGISTRY_SUCCESS);

    XaveriusRegistryFini();
}

/* Regression: ModulePin must fail when pin_count overflows (UINT32_MAX). */
static void
xaverius_module_pin_overflow(void)
{
    ModuleDescPtr mod = calloc(1, sizeof(struct module_desc));
    assert(mod != NULL);
    mod->owner = calloc(1, sizeof(struct _ModuleOwner));
    assert(mod->owner != NULL);
    mod->owner->pin_count = UINT32_MAX;

    /* Retain must fail with INTERNAL_ERROR (distinct failure code) */
    ModuleUnpinResult res = ModulePin(mod);
    assert(res == MODULE_UNPIN_FINAL_UNLOAD_FAILED);  // distinct failure code on overflow
    assert(mod->owner->pin_count == UINT32_MAX);  /* unchanged */

    /* Do NOT call ModuleUnpin after ModulePin failed - pin was never acquired */
    free(mod->owner);
    free(mod);
}

/* Regression: Retain must fail when admission is closed. */

/* Regression: Retain must fail when admission is closed. */
static void
xaverius_registry_retain_refuses_closed_admission(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusRegistryResult res;

    create_test_lease();

    assert(XaveriusRegistryInit(&(XaveriusRegistryCreateInfo){.struct_size=sizeof(XaveriusRegistryCreateInfo),.abi_version=1,.ddx_binding_preference_owner_keys=NULL,.ddx_binding_preference_count=0}) == true);

    make_valid_desc(&desc, "closed-adm-role");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);

    /* Close admission */
    XaveriusModuleRoleAdmissionClose(role);
    assert(role->admission == XAVERIUS_MODULE_ROLE_ADMISSION_CLOSED);

    /* Retain must fail with UNAVAILABLE */
    res = XaveriusModuleRoleRetain(role, role->role_generation);
    assert(res == XAVERIUS_REGISTRY_UNAVAILABLE);
    assert(role->caller_refcount == 1);  /* unchanged */

    XaveriusRegistryFini();
}

 
static void
xaverius_registry_begin_module_role_shutdown_guard(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    XaveriusRegistryCreateInfo create_info = {
        .struct_size = sizeof(XaveriusRegistryCreateInfo),
        .abi_version = 1,
        .ddx_binding_preference_owner_keys = NULL,
        .ddx_binding_preference_count = 0,
    };

    create_test_lease();

    assert(XaveriusRegistryInit(&create_info) == true);

    /* Create a role WITH lease (not permanent) so it can quiesce normally */
    make_valid_desc(&desc, "shutdown-guard-role");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    assert(XaveriusModuleRoleLease(role) != NULL);

    /* Acquire caller reference for binding lifetime BEFORE shutdown */
    assert(XaveriusModuleRoleRetain(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role->caller_refcount == 2);  /* 1 Create + 1 caller Retain */

    /* Register a device */
    id.bus = 99;
    id.device = 1;
    memset(id.driver_uuid, 0x88, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);

    /* Calling BeginModuleRoleShutdown before BeginShutdown should fail */
    assert(XaveriusRegistryBeginModuleRoleShutdown() == false);

    /* Now call BeginShutdown */
    assert(XaveriusRegistryBeginShutdown() == true);

    /* Quiesce the role (should succeed now that shutdown has begun) */
    reset_hook_counts();
    XaveriusModuleRoleAdmissionClose(role);
    assert(XaveriusModuleRoleQuiesce(role) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(test_quiesce_calls == 1);

    /* Remove device binding before finalizing role */
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev, dev_gen,
         role->role_generation, dev->binding->binding_generation)
         == XAVERIUS_REGISTRY_SUCCESS);

    /* Release caller reference after binding removed */
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role->caller_refcount == 1);  /* Create reference still held */

    /* Release Create reference before finalization */
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role->caller_refcount == 0);

    XaveriusPhysicalDeviceRelease(dev);

    /* Now BeginModuleRoleShutdown should succeed (finalize the quiesced role) */
    assert(XaveriusRegistryBeginModuleRoleShutdown() == true);

    /* Clean up */
    XaveriusRegistryFini();
}

static void
xaverius_registry_quarantine_preserved_on_dependent_ref(void)
{
    XaveriusModuleRoleDescriptor desc;
    XaveriusModuleRole *role = NULL;
    XaveriusModuleLease *lease;
    XaveriusDeviceIdentity id = { 0 };
    struct XaveriusDeviceBackendOps ops;
    XaveriusDeviceBackendRegistration reg;
    XaveriusPhysicalDevice *dev = NULL;
    uint64_t dev_gen = 0, bind_gen = 0;
    XaveriusRegistryResult res;
    XaveriusRegistryCreateInfo create_info = {
        .struct_size = sizeof(XaveriusRegistryCreateInfo),
        .abi_version = 1,
        .ddx_binding_preference_owner_keys = NULL,
        .ddx_binding_preference_count = 0,
    };

    create_test_lease();

    assert(XaveriusRegistryInit(&create_info) == true);

    /* Create a role WITH lease (not permanent) so it can quiesce normally */
    make_valid_desc(&desc, "quarantine-preserved-role");
    assert(XaveriusModuleRoleCreate(&desc, &role) == XAVERIUS_REGISTRY_SUCCESS);
    lease = (XaveriusModuleLease *)XaveriusModuleRoleLease(role);
    assert(lease != NULL);
    assert(lease->refcount == 2);  /* owner + role */

    /* Register a device */
    id.bus = 100;
    id.device = 1;
    memset(id.driver_uuid, 0x99, sizeof(id.driver_uuid));
    setup_min_ops(&ops, true);
    snapshot_result_mode = XAVERIUS_BACKEND_SUCCESS;
    setup_min_reg(&reg, &id, &ops, role);
    assert(XaveriusRegistryRegisterDdxDevice(NULL, &reg, &dev, &dev_gen,
                                             &bind_gen) == XAVERIUS_REGISTRY_SUCCESS);
    assert(dev != NULL);

    /* Begin shutdown sequence */
    assert(XaveriusRegistryBeginShutdown() == true);

    /* Quiesce the role (should succeed) */
    reset_hook_counts();
    /* Retain before closing admission (Retain rejects after close) */
    assert(XaveriusModuleRoleRetain(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role->caller_refcount == 3);  /* 1 Create + 1 binding + 1 caller Retain */
    XaveriusModuleRoleAdmissionClose(role);
    assert(XaveriusModuleRoleQuiesce(role) == XAVERIUS_MODULE_QUIESCE_SUCCESS);
    assert(test_quiesce_calls == 1);

    /* Do NOT remove the device binding - keep it as a dependent reference */

    /* Direct finalizer must return UNAVAILABLE while binding remains live */
    res = XaveriusRegistryFinalizeModuleRoleShutdown(role);
    assert(res == XAVERIUS_REGISTRY_UNAVAILABLE);
    /* Quarantine retains the role's lease and the owner's original pin. */
    assert(role->quarantined == 1);
    assert(lease->refcount == 2);
    assert(lease->module_owner == test_fixture_owner);
    assert(test_find_module_lease_for_owner(test_fixture_owner) == lease);
    assert(test_fixture_owner->pin_count == 1);
    assert(role->quiesce_state == XAVERIUS_MODULE_QUIESCE_SUCCESS);

    /* BeginModuleRoleShutdown should FAIL because binding still references role
     * AND caller reference is held */
    assert(XaveriusRegistryBeginModuleRoleShutdown() == false);

    /* Role should remain quarantined */
    assert(role->quarantined == 1);
    assert(role->quiesce_state == XAVERIUS_MODULE_QUIESCE_SUCCESS);

    /* Now remove binding */
    uint64_t saved_bind_gen = dev->binding->binding_generation;
    assert(XaveriusRegistryRemoveDeviceBackendBinding(NULL, dev, dev_gen,
         role->role_generation, saved_bind_gen)
         == XAVERIUS_REGISTRY_SUCCESS);

    /* Release caller reference after binding removed */
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role->caller_refcount == 1);  /* Create reference still held */

    /* Release Create reference before finalization */
    assert(XaveriusModuleRoleRelease(role, role->role_generation) == XAVERIUS_REGISTRY_SUCCESS);
    assert(role->caller_refcount == 0);

    XaveriusPhysicalDeviceRelease(dev);

    /* Now BeginModuleRoleShutdown should succeed */
    assert(XaveriusRegistryBeginModuleRoleShutdown() == true);
    assert(lease->released);
    assert(lease->module_owner == NULL);

    /* Role should be finalized and removed from list.
     * role is freed here — use saved generation only. */
    assert(xaverius_module_role_count == 0);
    assert(xorg_list_is_empty(&xaverius_module_roles));

    XaveriusRegistryFini();
}
 
 
const testfunc_t*
xaverius_registry_test(void)
{
    static const testfunc_t testfuncs[] = {
        xaverius_module_role_descriptor_validation,
        xaverius_module_lease_invalid_handle,
        xaverius_module_role_exec_ref_close_race,
        xaverius_registry_fini_retains_role_during_quiesce,
        xaverius_identity_comparison,
        xaverius_ordering_key,
        xaverius_module_role_ownership,
        xaverius_registry_registration_paths,
        xaverius_registry_tombstone_lifecycle,
        xaverius_registry_publish_dix,
        xaverius_registry_registration_contract,
        xaverius_registry_observation_edge_cases,
        xaverius_registry_role_validation_errors,
        xaverius_registry_sequence_exhaustion,
        xaverius_registry_multi_source_removal,
        xaverius_module_role_admission_gate,
        /* New focused regression tests for genuine coverage gaps */
        xaverius_registry_registration_null_identity,
        xaverius_registry_registration_snapshot_failure,
        xaverius_registry_registration_snapshot_bad_data,
        xaverius_registry_binding_remove_wrong_generation,
        xaverius_registry_observe_null_identity,
        xaverius_registry_confirm_removed_wrong_generation,
        /* Re-registration failure-atomicity tests */
        xaverius_registry_re_register_snapshot_failure,
        xaverius_registry_re_register_snapshot_bad_data,
        /* Owner-key preference selection tests (W0-153 item 4-5) */
        xaverius_registry_preference_new_wins,
        xaverius_registry_preference_existing_wins,
        xaverius_registry_preference_ambiguous_no_pref,
        /* Blocker 4 regression tests (W0-153 review) */
        xaverius_registry_admission_closed_prevents_callback,
        xaverius_registry_dix_lifecycle,
        xaverius_registry_fini_quiesce_pending_failure,
        xaverius_registry_preference_cannot_replace_published,
        xaverius_registry_init_reentry,
        xaverius_registry_quiesce_retry_retirement,
        /* W0-153 Stage 1-4 focused regression: module-lease ownership */
        xaverius_registry_shared_owner_lease,
        xaverius_registry_owner_release_after_all_roles,
        xaverius_registry_owner_generation_mismatch_fails_closed,
        xaverius_registry_owner_lease_retry_after_failed_unpin,
        xaverius_registry_owner_ref_released_once,
        xaverius_registry_failed_role_creation_no_lease,
        xaverius_registry_permanent_role_no_loader_lease,
        /* Permanent role void-finalizer negative regression tests */
        xaverius_registry_permanent_void_finalize_refuses_open_admission,
        xaverius_registry_permanent_void_finalize_refuses_unquiesced,
        xaverius_registry_permanent_void_finalize_refuses_caller_refs,
        xaverius_registry_permanent_void_finalize_refuses_exec_ref,
        xaverius_registry_permanent_void_finalize_succeeds_after_proper_shutdown,
        xaverius_registry_ordered_exact_once_release,
        /* Normative ModuleLease API contract tests */
        xaverius_registry_lease_refcount_overflow,
        xaverius_registry_lease_duplicate_release,
        xaverius_registry_lease_retain_refuses_shutdown,
        xaverius_registry_module_lease_concurrent_retain_release,
        xaverius_registry_generation_ids_are_unique_concurrently,
        xaverius_registry_concurrent_role_create_finalize,
        xaverius_registry_begin_module_role_shutdown_guard,
        xaverius_registry_quarantine_preserved_on_dependent_ref,
        xaverius_registry_init_idempotent_after_shutdown,
        /* Regression tests for finalization/lifecycle guards */
        xaverius_registry_finalize_refuses_open_admission,
        xaverius_registry_finalize_refuses_unquiesced,
        xaverius_registry_void_finalize_refuses_lease,
        xaverius_registry_retain_overflow,
        xaverius_registry_retain_overflow_registration,
        xaverius_module_pin_overflow,
        xaverius_registry_retain_refuses_closed_admission,
        NULL,
    };

    return testfuncs;
}