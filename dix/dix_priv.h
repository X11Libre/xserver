/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2024 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#ifndef _XSERVER_DIX_PRIV_H
#define _XSERVER_DIX_PRIV_H

/* This file holds global DIX settings to be used inside the Xserver,
 *  but NOT supposed to be accessed directly by external server modules like
 *  drivers or extension modules. Thus the definitions here are not part of the
 *  Xserver's module API/ABI.
 */
#include <stdbool.h>
#include <stddef.h>

#include <X11/Xdefs.h>
#include <X11/Xfuncproto.h>
#include <X11/Xproto.h>
#include <X11/extensions/XI.h>

#include "dix/input_priv.h"
#include "dix/resource_priv.h"
#include "dix/rpcbuf_priv.h"

#include "include/callback.h"
#include "include/cursor.h"
#include "include/dix.h"
#include "include/events.h"
#include "include/gc.h"
#include "include/input.h"
#include "include/os.h"
#include "include/resource.h"
#include "include/window.h"
#include "os/io_priv.h"       /* dixWriteToClient */

/* pad scanline to a longword */
#define BITMAP_SCANLINE_UNIT    32

#define LEGAL_NEW_RESOURCE(id,client)           \
    do {                                        \
        if (!LegalNewID((id), (client))) {      \
            (client)->errorValue = (id);        \
            return BadIDChoice;                 \
        }                                       \
    } while (0)

/* static assert for protocol structure sizes */
#define XTYPE_SIZE_ASSERT(typename) __SIZE_ASSERT(typename,SIZEOF(typename))

/* server setting: maximum size for big requests */
#define MAX_BIG_REQUEST_SIZE 4194303
extern long maxBigRequestSize;

extern char dispatchExceptionAtReset;
extern int terminateDelay;
extern Bool touchEmulatePointer;

typedef int HWEventQueueType;
typedef HWEventQueueType *HWEventQueuePtr;

extern HWEventQueuePtr checkForInput[2];

 /* -retro mode */
extern Bool party_like_its_1989;

/* needed by libglx and libglamor (server modules) */
extern _X_EXPORT Bool enableIndirectGLX;

/* whether font server connections are allowed in the font path */
extern bool enableFontServerConnections;

/* length of ConnectionInfo block, MUST be multiple of 4 */
extern size_t ConnectionInfoSize;
extern size_t dixConnBlockScreenStart(const char *connInfo);

/* only exported for in-tree drivers, not part of public SDK */
extern _X_EXPORT bool autosetDPI;

/*
 * @brief callback right after one screen's root window has been initialized
 *
 * For extensions that need additional setup after root window is completely
 * initialized (eg. possible to create new windows), but before any client
 * can connect. Called once per screen (supplied as arg) - the screen's
 * CreateWindow proc already had been called on the root window.
 *
 * Not for DDXs / drivers: those already informed by screen's CreateWindow
 * proc being called on the root window.
 */
extern CallbackListPtr PostInitRootWindowCallback;

static inline _X_NOTSAN Bool
InputCheckPending(void)
{
    return (*checkForInput[0] != *checkForInput[1]);
}

static inline void SetInputCheck(
    HWEventQueuePtr c0, HWEventQueuePtr c1)
{
    checkForInput[0] = c0;
    checkForInput[1] = c1;
}

void ClearWorkQueue(void);
void ProcessWorkQueue(void);
void ProcessWorkQueueZombies(void);

void CloseDownClient(ClientPtr client);
ClientPtr GetCurrentClient(void);
void InitClient(ClientPtr client, int i, void *ospriv);

int FillFontPath(x_rpcbuf_t *rpcbuf);

/* lookup builtin color by name */
Bool dixLookupBuiltinColor(char *name,
                           unsigned len,
                           unsigned short *pred,
                           unsigned short *pgreen,
                           unsigned short *pblue);

void DeleteWindowFromAnySaveSet(WindowPtr pWin);

/**
 * @brief Apply a decoded PutImage request to one physical drawable.
 *
 * Shared by ProcPutImage() and PanoramiXPutImage().
 */
int DoPutImageReq(ClientPtr client, XID drawable, XID gc, CARD8 depth,
                  int dstX, int dstY, int width, int height,
                  CARD8 leftPad, CARD8 format, char *image);
/**
 * @brief Send an image reply for already-decoded request fields.
 *
 * Shared by ProcGetImage() and PanoramiXGetImage().
 */
int DoGetImage(ClientPtr client, int format, Drawable drawable,
               int x, int y, int width, int height, Mask planemask);
/**
 * @brief Apply decoded CopyArea fields to one physical drawable pair.
 */
int DoCopyAreaReq(ClientPtr client, XID srcDrawable, XID dstDrawable, XID gc,
                  int srcX, int srcY, int width, int height, int dstX, int dstY);
/**
 * @brief Apply decoded CopyPlane fields to one physical drawable pair.
 */
int DoCopyPlaneReq(ClientPtr client, XID srcDrawable, XID dstDrawable, XID gc,
                   int srcX, int srcY, int width, int height, int dstX,
                   int dstY, CARD32 bitPlane);
/**
 * @brief Apply decoded PolyText fields to one physical drawable.
 */
int DoPolyTextReq(ClientPtr client, XID drawable, XID gc, int x, int y,
                  CARD8 reqType, unsigned char *text, unsigned char *endReq);
/**
 * @brief Apply decoded ImageText fields to one physical drawable.
 */
int DoImageTextReq(ClientPtr client, XID drawable, XID gc, int nChars,
                   unsigned char *text, int x, int y, CARD8 reqType);

int DoPolyFillRectangleReq(ClientPtr client, XID drawable, XID gc,
                            int nrects, xRectangle *rects);

/**
 * @brief Draw points using decoded request fields.
 *
 * Shared by ProcPolyPoint() and PanoramiXPolyPoint().
 */
int DoPolyPointReq(ClientPtr client, XID drawable, XID gc,
                   CARD8 coordMode, int npoint, xPoint *points);

/**
 * @brief Draw connected line segments using decoded request fields.
 *
 * Shared by ProcPolyLine() and PanoramiXPolyLine().
 */
int DoPolyLineReq(ClientPtr client, XID drawable, XID gc,
                  CARD8 coordMode, int npoint, xPoint *points);

/**
 * @brief Draw line segments using decoded request fields.
 *
 * Shared by ProcPolySegment() and PanoramiXPolySegment().
 */
int DoPolySegmentReq(ClientPtr client, XID drawable, XID gc,
                     int nsegs, xSegment *segs);

/**
 * @brief Draw rectangle outlines using decoded request fields.
 *
 * Shared by ProcPolyRectangle() and PanoramiXPolyRectangle().
 */
int DoPolyRectangleReq(ClientPtr client, XID drawable, XID gc,
                       int nrects, xRectangle *rects);

/**
 * @brief Draw arc outlines using decoded request fields.
 *
 * Shared by ProcPolyArc() and PanoramiXPolyArc().
 */
int DoPolyArcReq(ClientPtr client, XID drawable, XID gc,
                 int narcs, xArc *arcs);

/**
 * @brief Fill a polygon using decoded request fields.
 *
 * Shared by ProcFillPoly() and PanoramiXFillPoly().
 */
int DoFillPolyReq(ClientPtr client, XID drawable, XID gc, CARD8 shape,
                  CARD8 coordMode, int count, xPoint *points);

/**
 * @brief Fill arcs using decoded request fields.
 *
 * Shared by ProcPolyFillArc() and PanoramiXPolyFillArc().
 */
int DoPolyFillArcReq(ClientPtr client, XID drawable, XID gc,
                     int narcs, xArc *arcs);

#define VALIDATE_DRAWABLE_AND_GC(drawID, pDraw, mode)                   \
    do {                                                                \
        int tmprc = dixLookupDrawable(&(pDraw), (drawID), client, M_ANY, (mode)); \
        if (tmprc != Success)                                           \
            return tmprc;                                               \
        tmprc = dixLookupGC(&(pGC), stuff->gc, client, DixUseAccess);   \
        if (tmprc != Success)                                           \
            return tmprc;                                               \
        if ((pGC->depth != (pDraw)->depth) || (pGC->pScreen != (pDraw)->pScreen)) \
            return BadMatch;                                            \
        if (pGC->serialNumber != (pDraw)->serialNumber)                   \
            ValidateGC((pDraw), pGC);                                     \
    } while (0)

int dixLookupGC(GCPtr *result,
                XID id,
                ClientPtr client,
                Mask access_mode);

int dixLookupResourceOwner(ClientPtr *result,
                    XID id,
                    ClientPtr client,
                    Mask access_mode);

void EnableLimitedSchedulingLatency(void);

void DisableLimitedSchedulingLatency(void);

int dix_main(int argc, char *argv[], char *envp[]);

void SetMaskForEvent(int deviceid, Mask mask, int event);

void EnqueueEvent(InternalEvent *ev, DeviceIntPtr device);

void PlayReleasedEvents(void);

void ActivatePointerGrab(DeviceIntPtr mouse,
                         GrabPtr grab,
                         TimeStamp time,
                         Bool autoGrab);

void DeactivatePointerGrab(DeviceIntPtr mouse);

void ActivateKeyboardGrab(DeviceIntPtr keybd,
                          GrabPtr grab,
                          TimeStamp time,
                          Bool passive);

void DeactivateKeyboardGrab(DeviceIntPtr keybd);

BOOL ActivateFocusInGrab(DeviceIntPtr dev, WindowPtr old, WindowPtr win);

void AllowSome(ClientPtr client,
               TimeStamp time,
               DeviceIntPtr thisDev,
               int newState);

void ReleaseActiveGrabs(ClientPtr client);

GrabPtr CheckPassiveGrabsOnWindow(WindowPtr pWin,
                                  DeviceIntPtr device,
                                  InternalEvent *event,
                                  BOOL checkCore,
                                  BOOL activate);

int DeliverDeviceEvents(WindowPtr pWin,
                        InternalEvent *event,
                        GrabPtr grab,
                        WindowPtr stopAt,
                        DeviceIntPtr dev);

int DeliverOneGrabbedEvent(InternalEvent *event,
                           DeviceIntPtr dev,
                           enum InputLevel level);

void DeliverTouchEvents(DeviceIntPtr dev,
                        TouchPointInfoPtr ti,
                        InternalEvent *ev,
                        XID resource);

Bool DeliverGestureEventToOwner(DeviceIntPtr dev,
                                GestureInfoPtr gi,
                                InternalEvent *ev);

void InitializeSprite(DeviceIntPtr pDev, WindowPtr pWin);
void FreeSprite(DeviceIntPtr pDev);
void UpdateSpriteForScreen(DeviceIntPtr pDev, ScreenPtr pScreen);

Bool CheckDeviceGrabs(DeviceIntPtr device,
                      InternalEvent *event,
                      WindowPtr ancestor);

void DeliverFocusedEvent(DeviceIntPtr keybd,
                         InternalEvent *event,
                         WindowPtr window);

int DeliverGrabbedEvent(InternalEvent *event,
                        DeviceIntPtr thisDev,
                        Bool deactivateGrab);

void FreezeThisEventIfNeededForSyncGrab(DeviceIntPtr thisDev,
                                        InternalEvent *event);

void FixKeyState(DeviceEvent *event, DeviceIntPtr keybd);

void RecalculateDeliverableEvents(WindowPtr pWin);

void DoFocusEvents(DeviceIntPtr dev,
                   WindowPtr fromWin,
                   WindowPtr toWin,
                   int mode);

int SetInputFocus(ClientPtr client,
                  DeviceIntPtr dev,
                  Window focusID,
                  CARD8 revertTo,
                  Time ctime,
                  Bool followOK);

int GrabDevice(ClientPtr client,
               DeviceIntPtr dev,
               unsigned this_mode,
               unsigned other_mode,
               Window grabWindow,
               unsigned ownerEvents,
               Time ctime,
               GrabMask *mask,
               int grabtype,
               Cursor curs,
               Window confineToWin,
               CARD8 *status);

void InitEvents(void);

void CloseDownEvents(void);

void DeleteWindowFromAnyEvents(WindowPtr pWin, Bool freeResources);

Mask EventMaskForClient(WindowPtr pWin, ClientPtr client);

Bool CheckMotion(DeviceEvent *ev, DeviceIntPtr pDev);

int SetClientPointer(ClientPtr client, DeviceIntPtr device);

Bool IsInterferingGrab(ClientPtr client, DeviceIntPtr dev, xEvent *events);

int XItoCoreType(int xi_type);

Bool DevHasCursor(DeviceIntPtr pDev);

Bool IsPointerEvent(InternalEvent *event);

Bool IsTouchEvent(InternalEvent *event);

Bool IsGestureEvent(InternalEvent *event);

Bool IsGestureBeginEvent(InternalEvent *event);

Bool IsGestureEndEvent(InternalEvent *event);

void CopyKeyClass(DeviceIntPtr device, DeviceIntPtr master);

int CorePointerProc(DeviceIntPtr dev, int what);

int CoreKeyboardProc(DeviceIntPtr dev, int what);

typedef struct _xQueryFontReply *xQueryFontReplyPtr;
void QueryFont(FontPtr pFont, xQueryFontReplyPtr pReply, int nProtoCCIStructs);

extern Bool whiteRoot;

extern volatile char isItTimeToYield;

/* bit values for dispatchException */
#define DE_TERMINATE      2
#define DE_PRIORITYCHANGE 4     /* set when a client's priority changes */
#define DE_DROP_EVENTS    8     /* drop all events */

extern volatile char dispatchException;

extern int ScreenSaverBlanking;
extern int ScreenSaverAllowExposures;
extern int defaultScreenSaverBlanking;
extern int defaultScreenSaverAllowExposures;
extern const char *display;
extern int displayfd;
extern Bool explicit_display;

extern Bool disableBackingStore;
extern Bool enableBackingStore;

/* in generated BuiltInAtoms.c */
void MakePredeclaredAtoms(void);

void dixFreeScreen(ScreenPtr pScreen);

/*
 * @brief call the screen's UnrealizeWindow proc
 *
 * Calls the Screen's UnrealizeWindow proc and sets pWin->realized
 * to FALSE.
 *
 * @param pWin the window that's being unrealized
 */
void dixScreenRaiseUnrealizeWindow(WindowPtr pWin);

/*
 * @brief call screen's window destructors
 * @see dixScreenHookWindowDestroy
 * @param pWin the window thats being destroyed
 * @result the ScreenRec's DestroyWindow() return value
 *
 * Call the pluggable window destructors that extensions might have registered on
 * the screen, and finally call ScreenRec's DestroyWindow proc.
 *
 * Should only be called by DIX itself.
 */
int dixScreenRaiseWindowDestroy(WindowPtr pWin);

/*
 * @brief call screen's window position notification hooks
 * @see dixScreenHookWindowPosition
 * @param pWin the window to notify on
 *
 * Call the pluggable window position hooks that extensions might have registered on
 * the screen, and finally call ScreenRec's PositionWindow proc.
 *
 * Should only be called by DIX itself.
 */
void dixScreenRaiseWindowPosition(WindowPtr pWin, uint32_t x, uint32_t y);

/*
 * @brief call screen's close hooks
 * @see dixScreenHookClose
 * @param pScreen the screen being closed
 *
 * Call the pluggable screen close hooks that extensions might have registered on
 * the screen, and finally call ScreenRec's CloseScreen proc.
 *
 * Should only be called by DIX itself.
 */
void dixScreenRaiseClose(ScreenPtr pScreen);

/*
 * @brief call screen's PixmapDestroy hook
 * @see dixScreenHookPixmapDestroy
 * @param pPixmap the pixmap being destroyed
 *
 * Call the pluggable pixmap destroy pixmap hooks that extensions might have
 * registered on the screen.
 * Note that it's *only* called, when the pixmap is really being destroyed
 * (instead of just unref'ed)
 *
 * Should only be called by DIX itself, by dixDestroyPixmap()
 * It must be called *before* the ScreenRec->DestroyPixmap() is called, any
 * only if the reference counter reaches 1.
 */
void dixScreenRaisePixmapDestroy(PixmapPtr pPixmap);

/*
 * @brief call screen's CreateScreenResources chain
 * @see dixScreenHookPostCreateResources
 * @param pScreen the screen to run on
 *
 * Call the screen's CreateScreenResources() proc, and if it returns TRUE,
 * run the installed hooks afterwards.
 *
 * Should only be called by DIX itself.
 */
Bool dixScreenRaiseCreateResources(ScreenPtr pScreen);

/*
 * @brief call screen's DisplayCursor chain
 * @param pScreen the screen to operate on
 * @param pDev    device whose cursor to show/hide
 * @param pCursor cursor object (NullCursor = hide the cursor)
 * @return TRUE if the cursor was displayed, FALSE otherwise
 */
Bool dixScreenRaiseDisplayCursor(ScreenPtr pScreen, DeviceIntPtr pDev, CursorPtr pCursor);

/*
 * @brief mark event ID as critical
 * @param event the event to add to the critical events bitmap
 */
void SetCriticalEvent(int event);

/**
 * @brief try to deliver (single) event to interested parties.
 *
 * @param pWindow       target window
 * @param pEvent        event to be delivered
 * @param filter        filter mask based on event type
 * @param skipClient    don't deliver to this client (if not NULL)
 * @return TRUE when event was delivered
 */
Bool MaybeDeliverEventToClient(WindowPtr pWindow,
                               xEvent *pEvent,
                               Mask filter,
                               ClientPtr skipClient)
    _X_ATTRIBUTE_NONNULL_ARG(1,2);

/*
 * @brief select window events to listen on
 *
 * @param pWindow   window to listen on
 * @param pClient   the client that's listening on the events
 * @param mask      mask of events to listen on
 * @return X error code
 */
XRetCode EventSelectForWindow(WindowPtr pWindow, ClientPtr pClient, Mask mask)
    _X_ATTRIBUTE_NONNULL_ARG(1,2);

/*
 * @brief set block propagation of specific events on window
 *
 * @param pWindow       window to act on
 * @param pClient       client to act on
 * @param mask          mask of events to not propagate
 * @param checkOptional set to w/ TRUE when window's optional structure changed
 * @return X error code
 */
int EventSuppressForWindow(WindowPtr pWindow,
                           ClientPtr pClient,
                           Mask mask,
                           Bool *checkOptional)
    _X_ATTRIBUTE_NONNULL_ARG(1,2,4);

/*
 * @brief allocate new ClientRec and initialize it
 *
 * Returns NULL on allocation failure or when client limit reached.
 *
 * @param ospriv pointer to OS layer's internal data
 * @return pointer to new ClientRec or NULL on failure
 */
ClientPtr NextAvailableClient(void *ospriv);

/*
 * @brief mark exception on client - will be closed down later
 *
 * @param pClient pointer to client that has exception
 */
void dixMarkClientException(ClientPtr pClient)
    _X_ATTRIBUTE_NONNULL_ARG(1);

typedef Bool (*ClientSleepProcPtr) (ClientPtr client, void *closure);

/*
 * @brief put a client to sleep
 *
 * @param pClient   the client to put into sleep
 * @param func  called when client wakes up
 * @param closure   data passed to the callback function
 */
Bool ClientSleep(ClientPtr pClient, ClientSleepProcPtr func, void *closure)
    _X_ATTRIBUTE_NONNULL_ARG(1,2);

/*
 * @brief signal to sleeping client there's work to do
 *
 * @param pClient   the client to signal to
 * @return TRUE on success
 */
Bool dixClientSignal(ClientPtr pClient)
    _X_ATTRIBUTE_NONNULL_ARG(1);

#define CLIENT_SIGNAL_ANY ((void *)-1)
/*
 * @brief signal to all sleeping clients matching client, func, closure
 *
 * If any of the client, func and closure parameters may be CLIENT_SIGNAL_ANY,
 * so those will be matching any value
 *
 * @param pClient   match for client
 * @param func      match for callback function
 * @param closure   match for callback closure
 * @return number of matched / queued clients
 */
int ClientSignalAll(ClientPtr pClient, ClientSleepProcPtr func, void *closure)
    _X_ATTRIBUTE_NONNULL_ARG(1,2);

/*
 * @brief wake up a client and restart request processing of this client
 *
 * @param pClient pointer to client structure
 */
void ClientWakeup(ClientPtr pclient)
    _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * @brief check whether client is asleep
 *
 * @param pClient pointer to client structure
 * @return TRUE if client is sleeping and has no work to do
 */
Bool ClientIsAsleep(ClientPtr pClient)
    _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * @brief send error packet (xError) to client
 *
 * @param pClient     pointer to client structure
 * @param majorCode   major opcode of failed request
 * @param minorCode   minor opcode of failed request
 * @param resId       ID of resource the failure occured on
 * @param errorCode   error code value
 */
void SendErrorToClient(ClientPtr pClient,
                       CARD8 majorCode,
                       CARD16 minorCode,
                       XID resId,
                       BYTE errorCode)
    _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * @brief send GraphicsExposure events for given region to client

 * Sends a series of GraphicsExposure events spanning the given region to the
 * client. If region is empty or NULL, sending NoExpose event instead.
 *
 + @param pClient     the client to send events to
 * @param pRegion     the region the events are based on
 * @param drawable    ID of the drawable the events are related to
 * @param majorOpcode major opcode of request which caused the expose event
 * @param minorOpcode minor opcode of request which caused the expose event
 */
void SendGraphicsExpose(ClientPtr pClient, RegionPtr pRegion, XID drawable,
                        BYTE majorOpcode, CARD16 minorOpcode)
    _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * @brief alter the SaveSet of a window (see automatic reparenting when client gone)
 *
 * @param pClient pointer to client structure
 * @param pWindow pointer to window structure whose SaveSet is changed
 * @param mode    what to do when client goes away
 * @param toRoot  TRUE to reparent to root when parent's client gone
 * @param map     TRUE if window shall remain mapped
 * @return X return code
 */
XRetCode AlterSaveSetForClient(ClientPtr pClient,
                               WindowPtr pWin,
                               unsigned mode,
                               Bool toRoot,
                               Bool map);

/**
 * @brief deliver the given events to the given client.
 *
 * More than one event may be delivered at a time. This is the case with
 * DeviceMotionNotifies which may be followed by DeviceValuator events.
 *
 * TryClientEvents() is the last station before actually writing the events to
 * the socket. Anything that is not filtered here, will get delivered to the
 * client.
 * An event is only delivered if
 *   - mask and filter match up.
 *   - no other client has a grab on the device that caused the event.
 *
 *
 * @param client The target client to deliver to.
 * @param dev The device the event came from. May be NULL.
 * @param pEvents The events to be delivered.
 * @param count Number of elements in pEvents.
 * @param mask Event mask as set by the window.
 * @param filter Mask based on event type.
 * @param grab Possible grab on the device that caused the event.
 *
 * @return 1 if event was delivered, 0 if not or -1 if grab was not set by the
 * client.
 */
_X_EXPORT // exported for nvidia
int TryClientEvents(ClientPtr pClient,
                    DeviceIntPtr device,
                    xEventPtr pEvents,
                    size_t count,
                    Mask mask,
                    Mask filter,
                    GrabPtr grab)
    _X_ATTRIBUTE_NONNULL_ARG(3);

/**
 * @brief deliver event to a window and its immediate parent.
 *
 * Used for most window events (CreateNotify, ConfigureNotify, etc.).
 * Not useful for events that propagate up the tree or extension events
 *
 * In case of a ReparentNotify event, the event will be delivered to the
 * otherParent as well.
 *
 * @param pWindow       Window to deliver events to.
 * @param events        Events to deliver.
 * @param count         number of events in xE.
 * @param otherParent   Used for ReparentNotify events.
 */
_X_EXPORT // exported for nvidia
enum EventDeliveryState DeliverEvents(WindowPtr pWindow,
                                      xEventPtr events,
                                      size_t nEvents,
                                      WindowPtr otherParent)
    _X_ATTRIBUTE_NONNULL_ARG(1,2);

/**
 * @brief deliver events to a window.
 *
 * At this point, we do not yet know if the event actually needs to be delivered.
 * May activate a grab if the event is a button press.
 *
 * Core events are always delivered to the window owner. If the filter is
 * something other than CantBeFiltered, the event is also delivered to other
 * clients with the matching mask on the window.
 *
 * More than one event may be delivered at a time. This is the case with
 * DeviceMotionNotifies which may be followed by DeviceValuator events.
 *
 * @param pWindow   The window that would get the event.
 * @param pEvents   The events to be delivered.
 * @param count     Number of elements in pEvents.
 * @param filter    Mask based on event type.
 * @param grab      Possible grab on the device that caused the event.
 *
 * @return a positive number if at least one successful delivery has been
 * made, 0 if no events were delivered, or a negative number if the event
 * has not been delivered _and_ rejected by at least one client.
 */
int DeliverEventsToWindow(DeviceIntPtr pDev, WindowPtr pWindow, xEventPtr pEvents,
                          size_t count, Mask filter, GrabPtr grab)
    _X_ATTRIBUTE_NONNULL_ARG(1,2,3);

/*
 * @brief callback when root window has is finalized
 */
/* only exported temporariy for Nvidia legacy */
extern _X_EXPORT CallbackListPtr RootWindowFinalizeCallback;

/*
 * @brief do post actions necessary when window got a new cursor
 *
 * currently just for updating cursors on input devices
 *
 * @param pWindow   window that just got a new cursor
 */
void WindowHasNewCursor(WindowPtr pWin)
    _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * @brief do post actions necessary when windows have been restructured
 *
 * currently updates the sprite position and the sprite's cursor.
 */
void WindowsRestructured(void);

/*
 * @brief do post actions necessary whn screens have been restructured
 *
 * currently eg. fixing up cursors and their confinements (randr)
 */
void ScreenRestructured(ScreenPtr pScreen)
    _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * @brief destructor for X11_RESTYPE_OTHERCLIENT resources
 *
 * @param value     pointer to resource data
 * @param id        ID of the resource
 * @return (undefined/ignored)
 */
int OtherClientGone(void *value, XID id);

/*
 * @brief check whether one window is parent of another
 *
 * @param parent    the alleged parent
 * @param child     the alleged child
 * @return TRUE if `child` is a child window of `parent`
 */
Bool WindowIsParent(WindowPtr parent, WindowPtr child)
    _X_ATTRIBUTE_NONNULL_ARG(1,2);

/*
 * @brief call the block handlers
 *
 * @param timeout   os-specific timeout value
 */
void BlockHandler(void *timeout);

/*
 * @brief call the wakeup handlers
 *
 * @param result    32 bit opaque value from the wait
 */
void WakeupHandler(int result);

/*
 * @brief initialize the block and wakeup handlers
 */
void InitBlockAndWakeupHandlers(void);

/*
 * @brief retrieve owning client for given XID
 *
 * just lookup by ID space, the resource doens't need to actually exist
 */
static inline ClientPtr dixLookupXIDOwner(XID xid)
{
    int clientId = dixClientIdForXID(xid);
    if (clientId < currentMaxClients)
        return clients[clientId];
    return NULL;
}

/*
 * @brief make atom from null-terminated string
 *
 * if atom already existing, return the existing Atom ID
 *
 * @param name  the atom name
 * @return atom ID
 */
static inline Atom dixAddAtom(const char *name) {
    return MakeAtom(name, (unsigned int)strlen(name), TRUE);
}

/*
 * @brief retrieve atom ID by name
 *
 * if the atom doesn't exist yet, 0 / NONE is returned
 *
 * @param name  the atom name
 * @return atom ID
 */
static inline Atom dixGetAtomID(const char *name) {
    return MakeAtom(name, (unsigned int)strlen(name), FALSE);
}

/*
 * transmit raw event into client's buffer
 * the struct already needs to be filled with all on-wire data, and
 * byte-swapping must have been done (if client is swapped)
 *
 * the sequenceNumber field is automatically filled and byte-swapped
 *
 * @param client      pointer to the client (ClientPtr)
 * @param event       pointer to the event
 * @return            return value of dixWriteToClient
 */
static inline int xmitClientEvent(ClientPtr pClient, xEvent ev)
{
    ev.u.u.sequenceNumber = (CARD16)pClient->sequence; /* shouldn't go above 64k */

    if (pClient->swapped)
        swaps(&ev.u.u.sequenceNumber);

    return dixWriteToClient(pClient, sizeof(xEvent), &ev);
}

/*
 * allocate color for given client
 * the colors channel values need to be filled into the fields pointed
 * to by the parameters, and the actually allocated ones are returned there
 *
 * @param client  pointer to client
 * @param cmap    XID of the cmap to use
 * @param red     pointer to red channel value
 * @param green   pointer to green channel value
 * @param blue    pointer to blue channel value
 * @param pixel   pointer to return buffer for pixel value
 * @return        X11 error code
 */
int dixAllocColor(ClientPtr client, Colormap cmap, CARD16 *red,
                  CARD16 *green, CARD16 *blue, CARD32 *pixel);

void ReplyNotSwappd(ClientPtr pClient, int size, void *pbuf)  _X_NORETURN;

/*
 * Byte swap a list of CARD32s
 *
 * @param list    pointer to list of clients
 * @param count   amount of CARD32s to swap
 */
static inline void SwapLongs(CARD32 *list, unsigned long count) {
    while (count >= 8) {
        swapl(list + 0);
        swapl(list + 1);
        swapl(list + 2);
        swapl(list + 3);
        swapl(list + 4);
        swapl(list + 5);
        swapl(list + 6);
        swapl(list + 7);
        list += 8;
        count -= 8;
    }
    if (count != 0) {
        do {
            swapl(list);
            list++;
        } while (--count != 0);
    }
}

#define SwapRestL(stuff) \
    SwapLongs((CARD32 *)((stuff) + 1), (client->req_len - (sizeof(*(stuff)) >> 2)))

/*
 * retrieve current grab client or NULL (if no grab)
 *
 */
ClientPtr dixGetGrabClient(void);

/*
 * Check whether any client has grabbed the server and it's not
 * the given client.
 *
 * @param client    the client to check against
 * @return          TRUE if any client, except the given one, has grabbed
 */
bool dixAnyOtherGrabbed(ClientPtr client);

/*
 * send an aborting connection setup packet to given client
 *
 * @param client    the client to send to
 * @param reason    the abort reason
 */
void dixSendConnAbort(ClientPtr pClient, const char *reason);

/*
 * create ConnectionInfo block. aborts the server on failure
 */
void dixInitConnectionBlock(void);

/*
 * write xWindowRoot protocol structure into rpcbuf
 */
void x_rpcbuf_write_xWindowRoot(x_rpcbuf_t *rpcbuf, ScreenPtr pScreen);

/*
 * write xDepth protocol structure into rpcbuf
 */
void x_rpcbuf_write_xDepth(x_rpcbuf_t *rpcbuf, DepthPtr pDepth);

/*
 * write xVisualInfo protocol structure into rpcbuf
 */
void x_rpcbuf_write_xVisualInfo(x_rpcbuf_t *rpcbuf, VisualPtr pVisual);

/*
 * write xPixmapFormat protocol structure into rpcbuf
 */
void x_rpcbuf_write_xPixmapFormat(x_rpcbuf_t *rpcbuf, PixmapFormatPtr pPixmapFormat);

/*
 * build a connection info block for an explicit ordered screen list
 *
 * @param   screens         ordered screens to expose as roots
 * @param   numScreens      number of screens in the list
 * @return  x_rpcbuf_t holding the connection info data (caller has ownership)
 */
x_rpcbuf_t dixBuildConnectionBlockForScreens(ScreenPtr const *screens, int numScreens);

/*
 * build the connection info block for the first maxscreens physical screens
 * (maxscreens=0 -> all screens)
 */
x_rpcbuf_t dixBuildConnectionBlock(int maxscreens);

/*
 * generate a ConnectionInfo block and return it as a separate malloc'ed buffer
 */
char *dixNewConnectionInfoBlock(ClientPtr pClient, size_t *sz, size_t *scrOffset);

#endif /* _XSERVER_DIX_PRIV_H */
