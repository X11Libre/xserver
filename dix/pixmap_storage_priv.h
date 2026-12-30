/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#ifndef _XLIBRE_XSERVER_PIXMAP_STORAGE_PRIV_H
#define _XLIBRE_XSERVER_PIXMAP_STORAGE_PRIV_H

#include <stdbool.h>
#include <stdint.h>
#include <X11/Xfuncproto.h>

#include "include/pixmapstr.h"

/*
 * Private backing-storage identity shared by DIX, IRIS, GLAMOR and the
 * in-tree modesetting DDX. These entry points are exported only so the
 * in-tree driver module can resolve them; this header is not installed.
 */
typedef struct _PixmapStorageRec PixmapStorageRec;
typedef void (*PixmapStoragePrivateDestroyProc)(void *private_data);

/** Register the Pixmap storage private key before creating Pixmaps. */
_X_EXPORT bool PixmapStorageInit(void);
/** Return a borrowed storage identity for a Pixmap, or NULL. */
_X_EXPORT PixmapStorageRec *PixmapStorageGet(PixmapPtr pixmap);
/** Return the Pixmap's borrowed storage identity, creating it if needed. */
_X_EXPORT PixmapStorageRec *PixmapStorageCreate(PixmapPtr pixmap);
/** Retain a storage identity; return NULL if it cannot be retained. */
_X_EXPORT PixmapStorageRec *PixmapStorageRef(PixmapStorageRec *storage);
/** Release an owned storage identity reference. */
_X_EXPORT void PixmapStorageUnref(PixmapStorageRec *storage);
/** Replace a Pixmap's storage identity with a new generation. */
_X_EXPORT bool PixmapStorageReplace(PixmapPtr pixmap);
/** Make target share source's storage identity, retaining it. */
_X_EXPORT bool PixmapStorageShare(PixmapPtr source, PixmapPtr target);
/** Exchange two Pixmaps' storage identities without changing references. */
_X_EXPORT void PixmapStorageExchange(PixmapPtr a, PixmapPtr b);
/** Return the borrowed private data attached to a storage identity. */
_X_EXPORT void *PixmapStorageGetPrivate(PixmapStorageRec *storage);
/**
 * Attach private data once; an existing association cannot be replaced.
 * The destructor runs when the final storage reference is released.
 */
_X_EXPORT bool PixmapStorageSetPrivate(PixmapStorageRec *storage,
                                       void *private_data,
                                       PixmapStoragePrivateDestroyProc destroy);
/** Return a storage identity's generation, or zero for NULL. */
_X_EXPORT uint64_t PixmapStorageGeneration(PixmapStorageRec *storage);

#endif /* _XLIBRE_XSERVER_PIXMAP_STORAGE_PRIV_H */
