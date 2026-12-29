/*
 * SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */

/*
 * Private Pixmap storage identity API for the Xserver and in-tree drivers.
 *
 * This header is intentionally not installed as part of the Xorg SDK.
 */
#ifndef _XLIBRE_XSERVER_DIX_PIXMAP_STORAGE_PRIV_H
#define _XLIBRE_XSERVER_DIX_PIXMAP_STORAGE_PRIV_H

#include <stdbool.h>
#include <stdint.h>

#include <X11/Xfuncproto.h>

#include "include/pixmap.h"

typedef struct _PixmapStorageRec PixmapStorageRec;
typedef void (*PixmapStoragePrivateDestroyProc)(void *private_data);

/** Initialize the private Pixmap storage key; called by server startup only. */
bool PixmapStorageInit(void);

/**
 * Get the Pixmap's storage identity, or NULL if none is attached.
 * The returned pointer is borrowed; use PixmapStorageRef() to retain it
 * independently of the Pixmap.
 */
PixmapStorageRec *PixmapStorageGet(PixmapPtr pixmap);

/**
 * Ensure that the Pixmap has a storage identity and return it.
 * The returned pointer is borrowed, including when this call creates the
 * identity: its initial reference belongs to the Pixmap. Use
 * PixmapStorageRef() when the caller needs an independent reference.
 */
_X_EXPORT
PixmapStorageRec *PixmapStorageCreate(PixmapPtr pixmap);

/** Take an additional reference, or return NULL if the reference count cannot grow. */
_X_EXPORT
PixmapStorageRec *PixmapStorageRef(PixmapStorageRec *storage);

/** Release a reference previously acquired with PixmapStorageRef(). */
_X_EXPORT
void PixmapStorageUnref(PixmapStorageRec *storage);

/**
 * Give the Pixmap a fresh identity. References to its previous identity remain
 * valid; the new identity's initial reference belongs to the Pixmap.
 */
bool PixmapStorageReplace(PixmapPtr pixmap);

/**
 * Share the source Pixmap's storage identity with the target Pixmap.
 * Each Pixmap owns one reference to the shared identity.
 */
bool PixmapStorageShare(PixmapPtr source, PixmapPtr target);

/**
 * Exchange the storage identities owned by two Pixmaps. Outstanding external
 * references remain attached to their respective storage identities.
 */
_X_EXPORT
void PixmapStorageExchange(PixmapPtr a, PixmapPtr b);

/** Return borrowed private metadata, or NULL if none is attached. */
void *PixmapStorageGetPrivate(PixmapStorageRec *storage);

/**
 * Attach owned metadata once. On success, the storage identity owns
 * private_data and calls destroy(private_data) when its final reference is
 * released. On failure, ownership remains with the caller. Repeating the
 * call with the same pointer and destroy callback succeeds without changing
 * ownership.
 */
bool PixmapStorageSetPrivate(PixmapStorageRec *storage, void *private_data,
                             PixmapStoragePrivateDestroyProc destroy);

/** Return the immutable generation assigned when the identity was created. */
uint64_t PixmapStorageGeneration(PixmapStorageRec *storage);

#endif /* _XLIBRE_XSERVER_DIX_PIXMAP_STORAGE_PRIV_H */
