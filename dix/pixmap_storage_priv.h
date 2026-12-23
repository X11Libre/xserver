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

#include "include/pixmap.h"

typedef struct _PixmapStorageRec PixmapStorageRec;
typedef void (*PixmapStoragePrivateDestroyProc)(void *private_data);

/** Initialize the private Pixmap storage key; called by server startup only. */
bool PixmapStorageInit(void);

/** Get the Pixmap's storage identity, or NULL if none is attached. */
PixmapStorageRec *PixmapStorageGet(PixmapPtr pixmap);

/** Create a storage identity if the Pixmap does not already have one. */
PixmapStorageRec *PixmapStorageCreate(PixmapPtr pixmap);

/** Take an additional reference, or return NULL if the reference count cannot grow. */
PixmapStorageRec *PixmapStorageRef(PixmapStorageRec *storage);

/** Release a reference and destroy the record when its count reaches zero. */
void PixmapStorageUnref(PixmapStorageRec *storage);

/** Replace the Pixmap's identity while retained references keep the old one. */
bool PixmapStorageReplace(PixmapPtr pixmap);

/** Share the source Pixmap's storage identity with the target Pixmap. */
bool PixmapStorageShare(PixmapPtr source, PixmapPtr target);

/** Exchange the storage identities attached to two Pixmaps. */
void PixmapStorageExchange(PixmapPtr a, PixmapPtr b);

/** Return the private metadata associated with a storage identity. */
void *PixmapStorageGetPrivate(PixmapStorageRec *storage);

/** Set owned metadata once; the destroy callback runs when the record dies. */
bool PixmapStorageSetPrivate(PixmapStorageRec *storage, void *private_data,
                             PixmapStoragePrivateDestroyProc destroy);

/** Return the immutable generation assigned when the identity was created. */
uint64_t PixmapStorageGeneration(PixmapStorageRec *storage);

#endif /* _XLIBRE_XSERVER_DIX_PIXMAP_STORAGE_PRIV_H */
