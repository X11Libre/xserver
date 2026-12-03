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

enum IrisSurfaceCapability {
    IRIS_SURFACE_CAP_QUEUE_DRAIN = 1u << 0,
    IRIS_SURFACE_CAP_SOURCE_WRITE_COVERAGE = 1u << 1,
    IRIS_SURFACE_CAP_SOURCE_REVISION_ORDERING = 1u << 2,
    IRIS_SURFACE_CAP_DIRECT_WRITER_EXCLUSION = 1u << 3,
    IRIS_SURFACE_CAP_FP16_TRANSFORM = 1u << 4,
    IRIS_SURFACE_CAP_PRODUCER_COMPLETION = 1u << 5,
    IRIS_SURFACE_CAP_CONSUMER_RELEASE = 1u << 6,
    IRIS_SURFACE_CAP_PHYSICAL_LIFETIME = 1u << 7,
};

#define IRIS_SURFACE_CAP_REQUIRED \
    (IRIS_SURFACE_CAP_QUEUE_DRAIN | IRIS_SURFACE_CAP_SOURCE_WRITE_COVERAGE | \
     IRIS_SURFACE_CAP_SOURCE_REVISION_ORDERING | \
     IRIS_SURFACE_CAP_DIRECT_WRITER_EXCLUSION | \
     IRIS_SURFACE_CAP_FP16_TRANSFORM | \
     IRIS_SURFACE_CAP_PRODUCER_COMPLETION | \
     IRIS_SURFACE_CAP_CONSUMER_RELEASE | IRIS_SURFACE_CAP_PHYSICAL_LIFETIME)

bool IrisInit(void);

_X_EXPORT bool IrisScreenRegisterQueueDrain(ScreenPtr screen,
                                  bool (*finish)(ScreenPtr));
_X_EXPORT void IrisScreenUnregisterQueueDrain(ScreenPtr screen);
_X_EXPORT bool IrisScreenFinishIfInitialized(ScreenPtr screen);
_X_EXPORT bool IrisScreenSetSurfaceCapabilities(ScreenPtr screen,
                                                uint32_t capabilities);
_X_EXPORT uint32_t IrisScreenSurfaceCapabilities(ScreenPtr screen);
_X_EXPORT bool IrisScreenHasSurfaceCapability(ScreenPtr screen);

IrisImageDescriptionPtr IrisImageDescriptionCreate(void *data,
                                                    IrisObjectDestroyProc destroy);
_X_EXPORT IrisImageDescriptionPtr IrisImageDescriptionRef(IrisImageDescriptionPtr desc);
_X_EXPORT void IrisImageDescriptionUnref(IrisImageDescriptionPtr desc);

IrisPixelFormatPtr IrisPixelFormatCreate(IrisPixelFormatMatchesPixmapProc matches,
                                         void *data,
                                         IrisObjectDestroyProc destroy);
_X_EXPORT IrisPixelFormatPtr IrisPixelFormatRef(IrisPixelFormatPtr format);
_X_EXPORT void IrisPixelFormatUnref(IrisPixelFormatPtr format);

IrisContextPtr IrisContextCreate(ClientPtr owner, XID id, ScreenPtr screen);
IrisContextPtr IrisContextLookup(ClientPtr owner, XID id);
void IrisContextDestroy(IrisContextPtr context);

IrisSurfacePtr IrisSurfaceSubscribe(IrisContextPtr context, ClientPtr owner,
                                    WindowPtr window,
                                    IrisImageDescriptionPtr desc,
                                    IrisPixelFormatPtr format);
void IrisSurfaceUnsubscribe(IrisSurfacePtr surface);
_X_EXPORT void IrisSurfaceSuspend(IrisSurfacePtr surface);
_X_EXPORT IrisSurfacePtr IrisSurfaceRef(IrisSurfacePtr surface);
_X_EXPORT void IrisSurfaceUnref(IrisSurfacePtr surface);
_X_EXPORT IrisSurfacePtr IrisSurfaceForDrawable(DrawablePtr drawable);

_X_EXPORT IrisSurfaceEpochPtr IrisSurfaceEpochRef(IrisSurfaceEpochPtr epoch);
_X_EXPORT void IrisSurfaceEpochUnref(IrisSurfaceEpochPtr epoch);
_X_EXPORT bool IrisSurfaceEpochBeginRead(IrisSurfaceEpochPtr epoch);
_X_EXPORT void IrisSurfaceEpochEndRead(IrisSurfaceEpochPtr epoch);
_X_EXPORT bool IrisSurfaceEpochIsCurrent(IrisSurfacePtr surface,
                               IrisSurfaceEpochPtr epoch);
uint64_t IrisSurfaceEpochNumber(IrisSurfaceEpochPtr epoch);
IrisImageDescriptionPtr IrisSurfaceEpochImageDescription(IrisSurfaceEpochPtr epoch);
IrisPixelFormatPtr IrisSurfaceEpochPixelFormat(IrisSurfaceEpochPtr epoch);

/* DRI2 buffers retain both the Surface incarnation and its captured epoch. */
_X_EXPORT bool IrisSurfaceCaptureDri2Buffer(DrawablePtr drawable, PixmapPtr pixmap,
                                  IrisSurfacePtr *surface_out,
                                  IrisSurfaceEpochPtr *epoch_out);

/* Direct-writer admission: check before export, mark only after handoff. */
/* Return Success, BadAccess, or BadAlloc. */
int IrisPixmapCanExposeWritable(PixmapPtr pixmap);
int IrisPixmapMarkExposed(PixmapPtr pixmap);
_X_EXPORT bool IrisPixmapBackingWillExchange(PixmapPtr pixmap);
_X_EXPORT void IrisPixmapBackingExchanged(PixmapPtr pixmap,
                                          PixmapPtr old_backing);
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
