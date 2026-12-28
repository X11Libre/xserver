/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#ifndef _XLIBRE_XSERVER_IRIS_GENERATION_REGISTRY_H
#define _XLIBRE_XSERVER_IRIS_GENERATION_REGISTRY_H

#include <stdbool.h>
#include <stdint.h>

typedef void *(*IrisGenerationRegistryRefProc)(void *value);
typedef void (*IrisGenerationRegistryUnrefProc)(void *value);
typedef struct _IrisGenerationRegistryEntryRec *IrisGenerationRegistryEntryPtr;

typedef struct {
    IrisGenerationRegistryEntryPtr entries;
    IrisGenerationRegistryRefProc ref;
    IrisGenerationRegistryUnrefProc unref;
} IrisGenerationRegistryRec;

/** Initialize an empty registry with the Generation ownership callbacks. */
void IrisGenerationRegistryInit(IrisGenerationRegistryRec *registry,
                                IrisGenerationRegistryRefProc ref,
                                IrisGenerationRegistryUnrefProc unref);
/** Insert a unique identity and retain it, pruning the oldest per-Surface entry. */
bool IrisGenerationRegistryInsert(IrisGenerationRegistryRec *registry,
                                  uint64_t context_incarnation,
                                  uint64_t surface_incarnation,
                                  uint64_t generation_number,
                                  void *value,
                                  unsigned int max_per_surface);
/** Find an exact identity and return an owned reference, or NULL. */
void *IrisGenerationRegistryLookup(IrisGenerationRegistryRec *registry,
                                   uint64_t context_incarnation,
                                   uint64_t surface_incarnation,
                                   uint64_t generation_number);
/** Check whether the exact object is still registered. */
bool IrisGenerationRegistryContains(IrisGenerationRegistryRec *registry,
                                    void *value);
/** Remove an object and release the registry-owned reference. */
bool IrisGenerationRegistryRemove(IrisGenerationRegistryRec *registry,
                                  void *value);
/** Remove and release every pending entry for one Surface incarnation. */
void IrisGenerationRegistryDropSurface(IrisGenerationRegistryRec *registry,
                                       uint64_t surface_incarnation);
/** Remove and release all entries while retaining the callback configuration. */
void IrisGenerationRegistryClear(IrisGenerationRegistryRec *registry);
/** Return the number of pending entries for one Surface incarnation. */
unsigned int IrisGenerationRegistryCountSurface(
    const IrisGenerationRegistryRec *registry, uint64_t surface_incarnation);

#endif /* _XLIBRE_XSERVER_IRIS_GENERATION_REGISTRY_H */
