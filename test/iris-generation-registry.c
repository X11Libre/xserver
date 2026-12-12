/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */

#undef NDEBUG

#include <dix-config.h>

#include <stddef.h>
#include <assert.h>
#include <limits.h>

#include "Xext/iris/iris_generation_registry.h"
#include "tests-common.h"

typedef struct {
    unsigned int refcnt;
    unsigned int unrefs;
} TestGenerationRec;

/* Test callback mirrors the production owned-reference contract. */
static void *test_generation_ref(void *value)
{
    TestGenerationRec *generation = value;

    if (!generation || generation->refcnt == UINT_MAX) {
        return NULL;
    }

    generation->refcnt++;
    return generation;
}

/* Test callback records every release for exact lifetime assertions. */
static void test_generation_unref(void *value)
{
    TestGenerationRec *generation = value;

    assert(generation && generation->refcnt > 0);
    generation->refcnt--;
    generation->unrefs++;
}

/* Exercise the corresponding production registry invariant. */
static void test_registry_keeps_two_newest_generations(void)
{
    IrisGenerationRegistryRec registry;
    TestGenerationRec generations[4] = {
        { .refcnt = 1 }, { .refcnt = 1 },
        { .refcnt = 1 }, { .refcnt = 1 },
    };

    IrisGenerationRegistryInit(&registry, test_generation_ref,
                               test_generation_unref);
    assert(IrisGenerationRegistryInsert(&registry, 7, 11, 1,
                                        &generations[0], 2));
    assert(IrisGenerationRegistryInsert(&registry, 7, 12, 1,
                                        &generations[3], 2));
    assert(IrisGenerationRegistryInsert(&registry, 7, 11, 2,
                                        &generations[1], 2));
    assert(IrisGenerationRegistryInsert(&registry, 7, 11, 3,
                                        &generations[2], 2));

    assert(IrisGenerationRegistryCountSurface(&registry, 11) == 2);
    assert(IrisGenerationRegistryCountSurface(&registry, 12) == 1);
    assert(generations[0].refcnt == 1 && generations[0].unrefs == 1);
    assert(generations[1].refcnt == 2 && generations[2].refcnt == 2);
    assert(generations[3].refcnt == 2);
    assert(!IrisGenerationRegistryLookup(&registry, 7, 11, 1));
    {
        TestGenerationRec *lookup;

        lookup = IrisGenerationRegistryLookup(&registry, 7, 11, 2);
        assert(lookup == &generations[1]);
        test_generation_unref(lookup);
    }
    IrisGenerationRegistryClear(&registry);
    assert(generations[1].refcnt == 1);
    assert(generations[2].refcnt == 1);
    assert(generations[3].refcnt == 1);
}

/* Exercise the corresponding production registry invariant. */
static void test_registry_lookup_uses_exact_identity_and_owned_ref(void)
{
    IrisGenerationRegistryRec registry;
    TestGenerationRec generation = { .refcnt = 1 };
    TestGenerationRec *lookup;

    IrisGenerationRegistryInit(&registry, test_generation_ref,
                               test_generation_unref);
    assert(IrisGenerationRegistryInsert(&registry, 7, 11, 19, &generation, 2));
    assert(!IrisGenerationRegistryLookup(&registry, 8, 11, 19));
    assert(!IrisGenerationRegistryLookup(&registry, 7, 12, 19));
    assert(!IrisGenerationRegistryLookup(&registry, 7, 11, 20));
    lookup = IrisGenerationRegistryLookup(&registry, 7, 11, 19);
    assert(lookup == &generation);
    assert(generation.refcnt == 3);
    test_generation_unref(lookup);
    assert(generation.refcnt == 2);
    IrisGenerationRegistryClear(&registry);
    assert(generation.refcnt == 1);
}

/* Exercise the corresponding production registry invariant. */
static void test_registry_remove_and_surface_drop(void)
{
    IrisGenerationRegistryRec registry;
    TestGenerationRec first = { .refcnt = 1 };
    TestGenerationRec second = { .refcnt = 1 };
    TestGenerationRec other = { .refcnt = 1 };

    IrisGenerationRegistryInit(&registry, test_generation_ref,
                               test_generation_unref);
    assert(IrisGenerationRegistryInsert(&registry, 7, 11, 1, &first, 2));
    assert(IrisGenerationRegistryInsert(&registry, 7, 11, 2, &second, 2));
    assert(IrisGenerationRegistryInsert(&registry, 7, 12, 3, &other, 2));
    assert(IrisGenerationRegistryContains(&registry, &first));
    assert(IrisGenerationRegistryRemove(&registry, &first));
    assert(!IrisGenerationRegistryContains(&registry, &first));
    assert(first.refcnt == 1);
    IrisGenerationRegistryDropSurface(&registry, 11);
    assert(IrisGenerationRegistryCountSurface(&registry, 11) == 0);
    assert(second.refcnt == 1 && other.refcnt == 2);
    IrisGenerationRegistryClear(&registry);
    assert(other.refcnt == 1);
}

/* Exercise the corresponding production registry invariant. */
static void test_registry_rejects_duplicate_identity(void)
{
    IrisGenerationRegistryRec registry;
    TestGenerationRec first = { .refcnt = 1 };
    TestGenerationRec second = { .refcnt = 1 };

    IrisGenerationRegistryInit(&registry, test_generation_ref,
                               test_generation_unref);
    assert(IrisGenerationRegistryInsert(&registry, 7, 11, 1, &first, 2));
    assert(!IrisGenerationRegistryInsert(&registry, 7, 11, 1, &second, 2));
    assert(first.refcnt == 2 && second.refcnt == 1);
    IrisGenerationRegistryClear(&registry);
    assert(first.refcnt == 1);
}

const testfunc_t *
iris_generation_registry_test(void)
{
    static const testfunc_t testfuncs[] = {
        test_registry_keeps_two_newest_generations,
        test_registry_lookup_uses_exact_identity_and_owned_ref,
        test_registry_remove_and_surface_drop,
        test_registry_rejects_duplicate_identity,
        NULL,
    };

    return testfuncs;
}
