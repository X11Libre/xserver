/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */

#include <dix-config.h>

#include <stdlib.h>

#include "Xext/iris/iris_generation_registry.h"

struct _IrisGenerationRegistryEntryRec {
    uint64_t context_incarnation;
    uint64_t surface_incarnation;
    uint64_t generation_number;
    void *value;
    IrisGenerationRegistryEntryPtr next;
};

void IrisGenerationRegistryInit(IrisGenerationRegistryRec *registry,
                                IrisGenerationRegistryRefProc ref,
                                IrisGenerationRegistryUnrefProc unref)
{
    if (!registry) {
        return;
    }

    registry->entries = NULL;
    registry->ref = ref;
    registry->unref = unref;
}

unsigned int IrisGenerationRegistryCountSurface(
    const IrisGenerationRegistryRec *registry, uint64_t surface_incarnation)
{
    IrisGenerationRegistryEntryPtr entry;
    unsigned int count = 0;

    if (!registry || !surface_incarnation) {
        return 0;
    }

    for (entry = registry->entries; entry; entry = entry->next) {
        if (entry->surface_incarnation == surface_incarnation) {
            count++;
        }
    }

    return count;
}

bool IrisGenerationRegistryInsert(IrisGenerationRegistryRec *registry,
                                  uint64_t context_incarnation,
                                  uint64_t surface_incarnation,
                                  uint64_t generation_number,
                                  void *value,
                                  unsigned int max_per_surface)
{
    IrisGenerationRegistryEntryPtr entry;
    IrisGenerationRegistryEntryPtr *oldest_link = NULL;
    IrisGenerationRegistryEntryPtr *link;
    unsigned int count = 0;
    void *owned;

    if (!registry || !registry->ref || !registry->unref ||
        !context_incarnation || !surface_incarnation || !generation_number ||
        !value || !max_per_surface) {
        return false;
    }

    for (entry = registry->entries; entry; entry = entry->next) {
        if (entry->context_incarnation == context_incarnation &&
            entry->surface_incarnation == surface_incarnation &&
            entry->generation_number == generation_number) {
            return false;
        }
    }

    entry = calloc(1, sizeof(*entry));
    if (!entry) {
        return false;
    }

    owned = registry->ref(value);
    if (!owned) {
        free(entry);
        return false;
    }

    entry->context_incarnation = context_incarnation;
    entry->surface_incarnation = surface_incarnation;
    entry->generation_number = generation_number;
    entry->value = owned;
    entry->next = registry->entries;
    registry->entries = entry;

    for (link = &registry->entries; *link; link = &(*link)->next) {
        if ((*link)->surface_incarnation == surface_incarnation) {
            count++;
            oldest_link = link;
        }
    }
    if (count > max_per_surface && oldest_link) {
        entry = *oldest_link;
        *oldest_link = entry->next;
        registry->unref(entry->value);
        free(entry);
    }

    return true;
}

void *IrisGenerationRegistryLookup(IrisGenerationRegistryRec *registry,
                                   uint64_t context_incarnation,
                                   uint64_t surface_incarnation,
                                   uint64_t generation_number)
{
    IrisGenerationRegistryEntryPtr entry;

    if (!registry || !registry->ref || !context_incarnation ||
        !surface_incarnation || !generation_number) {
        return NULL;
    }

    for (entry = registry->entries; entry; entry = entry->next) {
        if (entry->context_incarnation == context_incarnation &&
            entry->surface_incarnation == surface_incarnation &&
            entry->generation_number == generation_number) {
            return registry->ref(entry->value);
        }
    }

    return NULL;
}

bool IrisGenerationRegistryContains(IrisGenerationRegistryRec *registry,
                                    void *value)
{
    IrisGenerationRegistryEntryPtr entry;

    if (!registry || !value) {
        return false;
    }

    for (entry = registry->entries; entry; entry = entry->next) {
        if (entry->value == value) {
            return true;
        }
    }

    return false;
}

bool IrisGenerationRegistryRemove(IrisGenerationRegistryRec *registry,
                                  void *value)
{
    IrisGenerationRegistryEntryPtr *link;

    if (!registry || !registry->unref || !value) {
        return false;
    }

    for (link = &registry->entries; *link; link = &(*link)->next) {
        if ((*link)->value == value) {
            IrisGenerationRegistryEntryPtr entry = *link;

            *link = entry->next;
            registry->unref(entry->value);
            free(entry);
            return true;
        }
    }

    return false;
}

void IrisGenerationRegistryDropSurface(IrisGenerationRegistryRec *registry,
                                       uint64_t surface_incarnation)
{
    IrisGenerationRegistryEntryPtr *link;

    if (!registry || !registry->unref || !surface_incarnation) {
        return;
    }

    link = &registry->entries;
    while (*link) {
        IrisGenerationRegistryEntryPtr entry = *link;

        if (entry->surface_incarnation == surface_incarnation) {
            *link = entry->next;
            registry->unref(entry->value);
            free(entry);
        }
        else {
            link = &entry->next;
        }
    }
}

void IrisGenerationRegistryClear(IrisGenerationRegistryRec *registry)
{
    IrisGenerationRegistryEntryPtr entry;

    if (!registry || !registry->unref) {
        return;
    }

    entry = registry->entries;
    registry->entries = NULL;
    while (entry) {
        IrisGenerationRegistryEntryPtr next = entry->next;

        registry->unref(entry->value);
        free(entry);
        entry = next;
    }
}
