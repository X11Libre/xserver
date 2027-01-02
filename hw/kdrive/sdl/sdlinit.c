/* SPDX-License-Identifier: MIT OR X11
 *
 * Copyright © 2026 Antoni Sawicki
 *
 * Xsdl - start-up: main(), command line, DDX entry points.
 */
#include <kdrive-config.h>

#include <signal.h>
#include <stdarg.h>
#include <time.h>

#include "dix/dix_priv.h"
#include "dix/settings_priv.h"
#include "include/globals.h"
#include "os/cmdline.h"
#include "os/ddx_priv.h"
#include "os/osdep.h"

#include "Xext/xkeyboard/xkbsrv_priv.h"

#include "sdl.h"

#ifdef WIN32
#define SDL_EXE_SUFFIX ".exe"
#define SDL_DIR_SEP "\\"
#else
#include <unistd.h>
#define SDL_EXE_SUFFIX ""
#define SDL_DIR_SEP "/"
#endif

#define SDL_DEFAULT_GEOMETRY "1024x768"

/** Value of -geometry, in the form WxH or WxHxD. */
static const char *sdlGeometry;
/** Value of -depth. */
static int sdlDepth;
/** -query, -indirect, -broadcast or -multicast: a display for XDMCP. */
static Bool sdlXdmcp;
/** -once: stop after the first XDMCP session. */
static Bool sdlOnce;
/** -port: the XDMCP port. */
static int sdlXdmcpPort = 177;
/** The XDMCP mode, computer and port, for the window title. */
static char sdlTarget[192];
/** "broadcast" or "multicast": these use the last -port. */
static const char *sdlBroadcast;
Bool sdlNoBell;
/** A signal stopped the server. */
static volatile sig_atomic_t sdlSignalled;
static time_t sdlStartTime;

Bool sdlWillRestart(void)
{
    return sdlXdmcp && !sdlOnce && !sdlUserQuit && !sdlSignalled;
}

/* The same as the handler of the OS layer, and a note that the stop came
   from outside. */
static void sdlSignal(int sig)
{
    sdlSignalled = 1;
    dispatchException |= DE_TERMINATE;
    isItTimeToYield = TRUE;
}

/**
 * The XDMCP session ended (logout, or the user selected a computer in the
 * chooser): start again and ask the display manager again.
 */
static void sdlRestart(int argc, char **argv)
{
    char **nargv = calloc((size_t) argc + 2, sizeof(char *));
    char displayArg[64], pos[64];
    int i, n = 0, x, y;

    if (!nargv) {
        return;
    }
    /* the same display number, also if the first one came from
       -displayfd: clients and the display manager know this number */
    snprintf(displayArg, sizeof(displayArg), ":%s", display);
    nargv[n++] = argv[0];
    nargv[n++] = displayArg;
    for (i = 1; i < argc; i++) {
        if (argv[i][0] == ':') {
            continue;
        }
        if (!strcmp(argv[i], "-displayfd")) {
            i++;
            continue;
        }
        nargv[n++] = argv[i];
    }
    nargv[n] = NULL;

    if (sdlHostLastWindowPos(&x, &y)) {
        snprintf(pos, sizeof(pos), "%d,%d", x, y);
#ifdef _WIN32
        _putenv_s("XSDL_WINDOW_POS", pos);
#else
        setenv("XSDL_WINDOW_POS", pos, 1);
#endif
    }
    /* the screen keeps the size that the user gave to the window */
    if (sdlHostOptions.resizeable && sdlResizedWidth > 0) {
        snprintf(pos, sizeof(pos), "%dx%d", sdlResizedWidth,
                 sdlResizedHeight);
#ifdef _WIN32
        _putenv_s("XSDL_SCREEN_SIZE", pos);
#else
        setenv("XSDL_SCREEN_SIZE", pos, 1);
#endif
    }

    /* a display manager that refuses at once must not make a busy loop */
    if (time(NULL) - sdlStartTime < 3) {
#ifdef _WIN32
        Sleep(2000);
#else
        sleep(2);
#endif
    }
    sdlReExec(nargv);
    free(nargv);
}

void sdlHostLog(const char *fmt, ...)
{
    va_list args;

    va_start(args, fmt);
    VErrorF(fmt, args);
    va_end(args);
}

static Bool sdlFileExists(const char *fmt, ...) _X_ATTRIBUTE_PRINTF(1, 2);

static Bool sdlFileExists(const char *fmt, ...)
{
    char path[PATH_MAX];
    va_list ap;
    FILE *f;

    va_start(ap, fmt);
    vsnprintf(path, sizeof(path), fmt, ap);
    va_end(ap);
    f = fopen(path, "rb");
    if (f) {
        fclose(f);
    }
    return f != NULL;
}

/**
 * Use the data that comes with the program, if it is there: xkb/ (keyboard
 * data), xkbcomp, fonts/NAME/ (fonts). The Windows package has these in
 * the directory of the program. The macOS application has xkbcomp there
 * and the data in ../Resources. The options -xkbdir and -fp still change
 * the result.
 */
static void sdlRelocatePaths(void)
{
    static const char *const fontDirs[] = {
        "misc", "75dpi", "100dpi", "Type1", "TTF", "cyrillic"
    };
    static char xkbDir[PATH_MAX + 32], binDir[PATH_MAX + 8];
    static char fontPath[PATH_MAX * 4];
    char dir[PATH_MAX], data[PATH_MAX + 16], fwdDir[PATH_MAX + 16];
    size_t i, n = 0;

    if (!sdlExeDir(dir, sizeof(dir))) {
        return;
    }

    /* a macOS application has its data in a different directory */
    snprintf(data, sizeof(data), "%s" SDL_DIR_SEP ".." SDL_DIR_SEP "Resources",
             dir);
    if (!sdlFileExists("%s" SDL_DIR_SEP "xkb" SDL_DIR_SEP "rules" SDL_DIR_SEP
                       "base", data)) {
        snprintf(data, sizeof(data), "%s", dir);
    }

    if (sdlFileExists("%s" SDL_DIR_SEP "xkb" SDL_DIR_SEP "rules" SDL_DIR_SEP
                      "base", data)) {
        snprintf(xkbDir, sizeof(xkbDir), "%s" SDL_DIR_SEP "xkb", data);
        XkbBaseDirectory = xkbDir;
    }
    if (sdlFileExists("%s" SDL_DIR_SEP "xkbcomp" SDL_EXE_SUFFIX, dir)) {
        snprintf(binDir, sizeof(binDir), "%s", dir);
        XkbBinDirectory = binDir;
    }

    /* the font library wants '/' in a path, also on Windows */
    snprintf(fwdDir, sizeof(fwdDir), "%s", data);
    for (i = 0; fwdDir[i]; i++) {
        if (fwdDir[i] == '\\') {
            fwdDir[i] = '/';
        }
    }
    /* a comma is the separator of the font path */
    if (strchr(fwdDir, ',')) {
        return;
    }
    for (i = 0; i < sizeof(fontDirs) / sizeof(fontDirs[0]); i++) {
        if (!sdlFileExists("%s/fonts/%s/fonts.dir", fwdDir, fontDirs[i])) {
            continue;
        }
        if (n + strlen(fwdDir) + strlen(fontDirs[i]) + 16 >= sizeof(fontPath)) {
            break;
        }
        n += (size_t) snprintf(fontPath + n, sizeof(fontPath) - n,
                               "%s%s/fonts/%s", n ? "," : "", fwdDir,
                               fontDirs[i]);
    }
    if (n == 0) {
        return;
    }
#ifndef _WIN32
    /* then the fonts of the system: the X server ignores a directory that
       is not there. Windows has no X fonts. */
    if (n + strlen(defaultFontPath) + 2 < sizeof(fontPath)) {
        snprintf(fontPath + n, sizeof(fontPath) - n, ",%s", defaultFontPath);
    }
#endif
    defaultFontPath = fontPath;
}

int main(int argc, char *argv[], char *envp[])
{
    char **nargv;
    int i, n = 0;

    sdlConsoleInit();
    sdlRelocatePaths();
    /* Xsdl uses the font server of the remote computer: see sdlfonts.c.
       The option -fontserverconnections sets this to off. */
    enableFontServerConnections = true;
    /* The programs of the remote computer can have the other byte order:
       many old UNIX computers are big-endian. The option
       -byteswappedclients sets this to off. */
    dixSettingAllowByteSwappedClients = true;
#ifdef XSDL_GLX
    /* GLX of Xsdl is indirect rendering: the remote program sends its
       OpenGL commands and this computer draws. The option -iglx sets this
       to off. */
    enableIndirectGLX = TRUE;
#endif

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-version")) {
            printf("Xsdl (XLibre X server %s)\n", XSDL_XSERVER_VERSION);
            return 0;
        }
    }

    /*
     * Xsdl is a display for remote clients, so it listens on TCP. These
     * arguments come first: "-nolisten tcp" from the user is stronger.
     */
    nargv = calloc((size_t) argc + 4, sizeof(char *));
    if (!nargv) {
        return 1;
    }
    nargv[n++] = argv[0];
    nargv[n++] = (char *) "-listen";
    nargv[n++] = (char *) "tcp";
    for (i = 1; i < argc; i++) {
        nargv[n++] = argv[i];
    }
    nargv[n] = NULL;

    sdlStartTime = time(NULL);
    i = dix_main(n, nargv, envp);
    /* start again with the same arguments. "-listen tcp" is put in front
       again by the new process. */
    if (i == 0 && sdlWillRestart()) {
        nargv[2] = nargv[0];
        sdlRestart(n - 2, nargv + 2);
    }
    return i;
}

void InitCard(char *name)
{
    KdCardInfoAdd(&sdlFuncs, 0);
}

void InitOutput(int argc, char **argv)
{
    /* after the OS layer set its handlers (they do the same, but do not
       tell Xsdl that the stop came from outside) */
    OsSignal(SIGINT, sdlSignal);
    OsSignal(SIGTERM, sdlSignal);
#ifdef SIGHUP
    OsSignal(SIGHUP, sdlSignal);
#endif

    sdlFontsInit();
#ifdef XSDL_GLX
    sdlGlxInit();
#endif

    KdInitOutput(argc, argv);
}

void InitInput(int argc, char **argv)
{
    KdAddKeyboardDriver(&sdlKeyboardDriver);
    KdAddPointerDriver(&sdlPointerDriver);

    KdAddDefaultKeyboard("sdl");
    KdAddDefaultPointer("sdl");

    KdInitInput();
}

void CloseInput(void)
{
    KdCloseInput();
}

#if INPUTTHREAD
/** This function is called in os/inputthread.c when starting
    the input thread. */
void ddxInputThreadInit(void)
{
}
#endif

void ddxUseMsg(void)
{
    KdUseMsg();

    ErrorF("\nXsdl Option Usage:\n");
    ErrorF("-geometry WxH[xD]    Screen size and depth (same as -screen)\n");
    ErrorF("-depth D             Screen depth: 1, 8, 15, 16 or 24\n");
    ErrorF("-fullscreen          Start in a fullscreen window\n");
    ErrorF("-zoom N              Make the window N times the screen size\n");
    ErrorF("-title TITLE         Set the window title\n");
    ErrorF("-sw-cursor           The X server draws the cursor\n");
    ErrorF("-fps N               Update the window at most N times a second\n");
    ErrorF("-fontserverconnections  Do not use the font server (port 7100) of\n");
    ErrorF("                     the computers that connect\n");
#ifdef XSDL_GLX
    ErrorF("-iglx                No OpenGL (GLX) for the programs. Default:\n");
    ErrorF("                     the graphics card of this computer draws\n");
    ErrorF("                     their OpenGL (24 bit colour screens only)\n");
#endif
    ErrorF("-byteswappedclients  Refuse programs with the other byte order.\n");
    ErrorF("                     Default: permit them\n");
    ErrorF("-once                Stop when the first XDMCP session ends\n");
    ErrorF("                     (default: show the login again)\n");
    ErrorF("-resizeable          The X screen gets the size of the window when\n");
    ErrorF("                     you change the window size (RandR)\n");
    ErrorF("-emulate3            For a mouse with one or two buttons: Alt (Option)\n");
    ErrorF("                     + click is the middle button, Super (Command,\n");
    ErrorF("                     Windows key) + click is the right button\n");
    ErrorF("-nobell              The X bell makes no sound\n");
    ErrorF("-noclipboard         No copy and paste between this computer and\n");
    ErrorF("                     the X programs\n");
    ErrorF("-primary             Also copy the text that you select in an X\n");
    ErrorF("                     program (PRIMARY) to this computer\n");
    ErrorF("-headless            No window (for tests)\n");
    ErrorF("-version             Show the version\n");
    ErrorF("\n");
}

/** @return the value of an option that needs one, or exit with the usage */
static const char *sdlArgValue(int argc, char **argv, int i)
{
    if (i + 1 >= argc) {
        UseMsg();
        exit(1);
    }
    return argv[i + 1];
}

int ddxProcessArgument(int argc, char **argv, int i)
{
    if (!strcmp(argv[i], "-geometry")) {
        sdlGeometry = sdlArgValue(argc, argv, i);
        return 2;
    }
    if (!strcmp(argv[i], "-depth")) {
        sdlDepth = atoi(sdlArgValue(argc, argv, i));
        return 2;
    }
    if (!strcmp(argv[i], "-fullscreen")) {
        sdlHostOptions.fullscreen = true;
        return 1;
    }
    if (!strcmp(argv[i], "-zoom")) {
        sdlHostOptions.zoom = atoi(sdlArgValue(argc, argv, i));
        if (sdlHostOptions.zoom < 1) {
            sdlHostOptions.zoom = 1;
        }
        return 2;
    }
    if (!strcmp(argv[i], "-title")) {
        sdlHostOptions.title = sdlArgValue(argc, argv, i);
        return 2;
    }
    if (!strcmp(argv[i], "-sw-cursor")) {
        sdlHostOptions.swCursor = true;
        return 1;
    }
    if (!strcmp(argv[i], "-fps")) {
        sdlHostOptions.fps = atoi(sdlArgValue(argc, argv, i));
        if (sdlHostOptions.fps < 1) {
            sdlHostOptions.fps = 1;
        }
        return 2;
    }

    if (!strcmp(argv[i], "-headless")) {
        sdlHostOptions.headless = true;
        return 1;
    }

    /* XDMCP options are for the X server itself: only make a note of them
       for the window title and for the start after a session */
    if (!strcmp(argv[i], "-port") && i + 1 < argc) {
        sdlXdmcpPort = atoi(argv[i + 1]);
    }
    if (!strcmp(argv[i], "-query") || !strcmp(argv[i], "-indirect")) {
        sdlXdmcp = TRUE;
        if (i + 1 < argc) {
            /* the X server reads the port when it reads the host: a -port
               after this option has no effect on this host */
            snprintf(sdlTarget, sizeof(sdlTarget), "%s %s port %d",
                     argv[i] + 1, argv[i + 1], sdlXdmcpPort);
            sdlBroadcast = NULL;
        }
    }
    else if (!strcmp(argv[i], "-broadcast") || !strcmp(argv[i], "-multicast")) {
        sdlXdmcp = TRUE;
        sdlBroadcast = argv[i] + 1;
    }
    if (!strcmp(argv[i], "-once")) {
        sdlOnce = TRUE;
        return 1;
    }
    if (!strcmp(argv[i], "-resizeable") || !strcmp(argv[i], "-resizable")) {
        sdlHostOptions.resizeable = true;
        return 1;
    }
    if (!strcmp(argv[i], "-emulate3")) {
        sdlEmulate3 = TRUE;
        return 1;
    }
    if (!strcmp(argv[i], "-nobell")) {
        sdlNoBell = TRUE;
        return 1;
    }
    if (!strcmp(argv[i], "-noclipboard")) {
        sdlClipboardOff = TRUE;
        return 1;
    }
    if (!strcmp(argv[i], "-primary")) {
        sdlClipboardPrimary = TRUE;
        return 1;
    }

    return KdProcessArgument(argc, argv, i);
}

/** Add the screen from -geometry and -depth, if there was no -screen. */
static void sdlAddDefaultScreen(void)
{
    const char *geometry = sdlGeometry ? sdlGeometry : SDL_DEFAULT_GEOMETRY;
    const char *resized = getenv("XSDL_SCREEN_SIZE");
    char spec[128], again[64];
    KdCardInfo *card;
    KdScreenInfo *screen;
    const char *x;
    int w, h;

    /* after a restart (see sdlRestart): the size of the window, with the
       depth from the command line */
    if (resized && sdlHostOptions.resizeable &&
        sscanf(resized, "%dx%d", &w, &h) == 2 && w > 0 && h > 0) {
        const char *depth = strchr(geometry, 'x');

        depth = depth ? strchr(depth + 1, 'x') : NULL;
        snprintf(again, sizeof(again), "%dx%d%s", w, h, depth ? depth : "");
        geometry = again;
    }

    /* WxH has one 'x', WxHxD has two */
    x = strchr(geometry, 'x');
    if (sdlDepth > 0 && x && !strchr(x + 1, 'x')) {
        snprintf(spec, sizeof(spec), "%sx%d", geometry, sdlDepth);
    }
    else {
        snprintf(spec, sizeof(spec), "%s", geometry);
    }

    InitCard(NULL);
    card = KdCardInfoLast();
    if (!card) {
        FatalError("Xsdl: cannot add a card\n");
    }
    screen = KdScreenInfoAdd(card, NULL);
    if (!screen) {
        FatalError("Xsdl: cannot add a screen\n");
    }
    KdParseScreen(screen, spec);
}

static int sdlOsInit(void)
{
    if (!KdCardInfoLast()) {
        sdlAddDefaultScreen();
    }

    sdlHostOptions.display = display;
    if (sdlBroadcast) {
        snprintf(sdlTarget, sizeof(sdlTarget), "%s port %d", sdlBroadcast,
                 sdlXdmcpPort);
    }
    if (sdlTarget[0]) {
        sdlHostOptions.target = sdlTarget;
    }
    if (!sdlHostInit()) {
        FatalError("Xsdl: cannot start SDL\n");
    }

    return 0;
}

static void sdlOsFini(void)
{
    sdlHostFini();
}

static const KdOsFuncs sdlOsFuncs = {
    .Init = sdlOsInit,
    .Fini = sdlOsFini,
};

void ddxInit(void)
{
    if (!sdlHostOptions.swCursor) {
        sdlFuncs.initCursor = sdlCursorInit;
    }

    KdOsInit(&sdlOsFuncs);
}

KdCardFuncs sdlFuncs = {
    .scrinit          = sdlScreenInitialize,
    .initScreen       = sdlInitScreen,
    .finishInitScreen = sdlFinishInitScreen,
    .createRes        = sdlCreateResources,
    .scrfini          = sdlScreenFini,

    /* initCursor is set in ddxInit() */

    .getColors        = sdlGetColors,
    .putColors        = sdlPutColors,

    .closeScreen      = sdlCloseScreen,
};
