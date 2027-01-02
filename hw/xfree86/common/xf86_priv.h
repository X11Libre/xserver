/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2024 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#ifndef _XSERVER_XF86_PRIV_H
#define _XSERVER_XF86_PRIV_H

#include <stdbool.h>

#include "os/osdep.h"
#include "xf86.h"

extern Bool xf86DoConfigure;
extern Bool xf86DoConfigurePass1;
extern Bool xf86ProbeIgnorePrimary;

/*
 * Parameters set ONLY from the command line options
 * The global state of these things is held in xf86InfoRec (when appropriate).
 */
/* globals.c */
extern Bool xf86AllowMouseOpenFail;
extern Bool xf86AutoBindGPUDisabled;
extern Bool xf86VidModeDisabled;
extern Bool xf86VidModeAllowNonLocal;
extern Bool xf86fpFlag;
extern Bool xf86bsEnableFlag;
extern Bool xf86bsDisableFlag;
extern Bool xf86silkenMouseDisableFlag;
extern Bool xf86xkbdirFlag;
extern Bool xf86acpiDisableFlag;

extern char *xf86LayoutName;
extern char *xf86ScreenName;
extern char *xf86PointerName;
extern char *xf86KeyboardName;

extern rgb xf86Weight;

_X_EXPORT /* only for in-tree vgahw module, not supposed to be used by OOT modules */
extern Bool xf86FlipPixels;

extern Gamma xf86Gamma;

extern const char *xf86ModulePath;
extern MessageType xf86ModPathFrom;

extern const char *xf86LogFile;
extern MessageType xf86LogFileFrom;
extern Bool xf86LogFileWasOpened;
extern int xf86Verbose;       /* verbosity level */
extern int xf86LogVerbose;    /* log file verbosity level */

extern int xf86NumDrivers;
extern Bool xf86Resetting;
extern Bool xf86Initialising;
extern const char *xf86VisualNames[];

/* xf86Cursor.c */
void xf86LockZoom(ScreenPtr pScreen, int lock);
void xf86InitViewport(ScrnInfoPtr pScr);
void xf86ZoomViewport(ScreenPtr pScreen, int zoom);
void xf86InitOrigins(void);

/* xf86Events.c */
InputHandlerProc xf86SetConsoleHandler(InputHandlerProc handler, void *data);
Bool xf86VTOwner(void);
void xf86VTEnter(void);
void xf86VTLeave(void);
void xf86EnableInputDeviceForVTSwitch(InputInfoPtr pInfo);
void xf86Wakeup(void *blockData, int err);
void xf86HandlePMEvents(int fd, void *data);

extern int (*xf86PMGetEventFromOs) (int fd, pmEvent * events, int num);
extern pmWait (*xf86PMConfirmEventToOs) (int fd, pmEvent event);

/* xf86Helper.c */
/**
 * @brief Find the configured DPI option for a screen.
 * @param pScrn Screen whose configuration is queried.
 * @return The configured DPI string, or NULL if no option is set.
 */
const char *xf86FindDpiOption(ScrnInfoPtr pScrn);
/**
 * @brief Parse a DPI value as one integer or an X/Y pair.
 * @param str String containing the DPI value.
 * @param x Receives the horizontal DPI.
 * @param y Receives the vertical DPI.
 * @return true if the complete value is valid, otherwise false.
 */
bool xf86ParseDpi(const char *str, int *x, int *y);
void xf86DeleteDriver(int drvIndex);
void xf86DeleteScreen(ScrnInfoPtr pScrn);
void xf86LogInit(void);
void xf86CloseLog(enum ExitCode error);

/* xf86Init.c */
Bool xf86LoadModules(const char **list, void **optlist);
Bool xf86HasTTYs(void);

extern MessageType xf86FontserverFrom;

/* xf86Mode.c */
_X_EXPORT /* only for int10 module, not supposed to be used by OOT modules */
const char * xf86ModeStatusToString(ModeStatus status);

ModeStatus xf86CheckModeForDriver(ScrnInfoPtr scrp, DisplayModePtr mode, int flags);

/* xf86DefaultModes (auto-generated) */
extern const DisplayModeRec xf86DefaultModes[];
extern const int xf86NumDefaultModes;

/* xf86RandR.c */
Bool xf86RandRInit(ScreenPtr pScreen);

/* xf86Extensions.c */
void xf86ExtensionInit(void);

/* xf86Configure.c */
void DoConfigure(void) _X_NORETURN;
void DoShowOptions(void) _X_NORETURN;

#endif /* _XSERVER_XF86_PRIV_H */
