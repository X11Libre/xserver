/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#ifndef _XLIBRE_XSERVER_IRIS_PRIV_H
#define _XLIBRE_XSERVER_IRIS_PRIV_H

#include <stdbool.h>
#include <stdint.h>

#include "include/xlibre_ptrtypes.h"
#include "include/pixmap.h"

typedef struct _IrisContextRec *IrisContextPtr;
typedef struct _IrisSurfaceRec *IrisSurfacePtr;
typedef struct _IrisSurfaceEpochRec *IrisSurfaceEpochPtr;
typedef struct _IrisImageDescriptionRec *IrisImageDescriptionPtr;
typedef struct _IrisPixelFormatRec *IrisPixelFormatPtr;

typedef void (*IrisObjectDestroyProc)(void *data);
typedef bool (*IrisPixelFormatMatchesPixmapProc)(PixmapPtr pixmap, void *data);

bool IrisInit(void);

IrisImageDescriptionPtr IrisImageDescriptionCreate(void *data,
                                                    IrisObjectDestroyProc destroy);
IrisImageDescriptionPtr IrisImageDescriptionRef(IrisImageDescriptionPtr desc);
void IrisImageDescriptionUnref(IrisImageDescriptionPtr desc);

IrisPixelFormatPtr IrisPixelFormatCreate(IrisPixelFormatMatchesPixmapProc matches,
                                         void *data,
                                         IrisObjectDestroyProc destroy);
IrisPixelFormatPtr IrisPixelFormatRef(IrisPixelFormatPtr format);
void IrisPixelFormatUnref(IrisPixelFormatPtr format);

IrisContextPtr IrisContextCreate(ClientPtr owner, XID id, ScreenPtr screen);
IrisContextPtr IrisContextLookup(ClientPtr owner, XID id);
void IrisContextDestroy(IrisContextPtr context);

IrisSurfacePtr IrisSurfaceSubscribe(IrisContextPtr context, ClientPtr owner,
                                    WindowPtr window,
                                    IrisImageDescriptionPtr desc,
                                    IrisPixelFormatPtr format);
void IrisSurfaceUnsubscribe(IrisSurfacePtr surface);
void IrisSurfaceSuspend(IrisSurfacePtr surface);
IrisSurfacePtr IrisSurfaceRef(IrisSurfacePtr surface);
void IrisSurfaceUnref(IrisSurfacePtr surface);
IrisSurfacePtr IrisSurfaceForDrawable(DrawablePtr drawable);

IrisSurfaceEpochPtr IrisSurfaceEpochRef(IrisSurfaceEpochPtr epoch);
void IrisSurfaceEpochUnref(IrisSurfaceEpochPtr epoch);
bool IrisSurfaceEpochBeginRead(IrisSurfaceEpochPtr epoch);
void IrisSurfaceEpochEndRead(IrisSurfaceEpochPtr epoch);
bool IrisSurfaceEpochIsCurrent(IrisSurfacePtr surface,
                               IrisSurfaceEpochPtr epoch);
uint64_t IrisSurfaceEpochNumber(IrisSurfaceEpochPtr epoch);
IrisImageDescriptionPtr IrisSurfaceEpochImageDescription(IrisSurfaceEpochPtr epoch);
IrisPixelFormatPtr IrisSurfaceEpochPixelFormat(IrisSurfaceEpochPtr epoch);

/* DRI2 buffers retain both the Surface incarnation and its captured epoch. */
bool IrisSurfaceCaptureDri2Buffer(DrawablePtr drawable, PixmapPtr pixmap,
                                  IrisSurfacePtr *surface_out,
                                  IrisSurfaceEpochPtr *epoch_out);

/* Direct-writer admission: check before export, mark only after handoff. */
/* Return Success, BadAccess, or BadAlloc. */
int IrisPixmapCanExposeWritable(PixmapPtr pixmap);
int IrisPixmapMarkExposed(PixmapPtr pixmap);
bool IrisPixmapAssociate(PixmapPtr pixmap, IrisImageDescriptionPtr desc,
                         IrisPixelFormatPtr format);

/* Composite lifecycle hooks; called from Composite's internal wrappers. */
void IrisWindowBackingChanged(WindowPtr window, PixmapPtr old_pixmap,
                              PixmapPtr new_pixmap);
void IrisWindowGeometryChanged(WindowPtr window);
void IrisWindowUnrealizing(WindowPtr window);
void IrisWindowRealized(WindowPtr window);
void IrisWindowManualRedirectLost(WindowPtr window);

#endif /* _XLIBRE_XSERVER_IRIS_PRIV_H */
