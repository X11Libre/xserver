/* SPDX-License-Identifier: MIT OR X11
 *
 * Copyright © 2026 Antoni Sawicki
 *
 * Xsdl - the path of the program, and how to start it again.
 *
 * XLibre has no server reset: when an XDMCP session ends, the server
 * stops. A display for XDMCP must then show the login box again, so Xsdl
 * starts itself again with the same arguments.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <process.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/time.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

#include "sdlhost.h"

const char *sdlExePath(const char *argv0)
{
    static char path[2048];

    if (path[0]) {
        return path;
    }
#if defined(_WIN32)
    {
        DWORD n = GetModuleFileNameA(NULL, path, sizeof(path) - 1);

        if (n > 0 && n < sizeof(path) - 1) {
            return path;
        }
        path[0] = 0;
    }
#elif defined(__APPLE__)
    {
        uint32_t size = sizeof(path);

        if (_NSGetExecutablePath(path, &size) == 0) {
            return path;
        }
        path[0] = 0;
    }
#elif defined(__linux__)
    {
        ssize_t n = readlink("/proc/self/exe", path, sizeof(path) - 1);

        if (n > 0) {
            path[n] = 0;
            return path;
        }
        path[0] = 0;
    }
#endif
    snprintf(path, sizeof(path), "%s", argv0 ? argv0 : "Xsdl");
    return path;
}

bool sdlExeDir(char *dir, size_t size)
{
    const char *path = sdlExePath(NULL);
    const char *end = strrchr(path, '/');

#ifdef _WIN32
    {
        const char *back = strrchr(path, '\\');

        if (back && (!end || back > end)) {
            end = back;
        }
    }
#endif
    if (!end || (size_t) (end - path) >= size) {
        return false;
    }
    memcpy(dir, path, (size_t) (end - path));
    dir[end - path] = 0;
    return true;
}

void sdlConsoleInit(void)
{
#ifdef _WIN32
    /*
     * Xsdl is a program with no console, so that a double click opens no
     * black window. When a console started it, send the messages there.
     * Do not change an output that the caller sent to a file or a pipe.
     */
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);

    if ((err == NULL || err == INVALID_HANDLE_VALUE) &&
        AttachConsole(ATTACH_PARENT_PROCESS)) {
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
        setvbuf(stderr, NULL, _IONBF, 0);
    }
#endif
}

#ifdef _WIN32
/** Add one argument to a command line, with the quotes of Windows. */
static void appendArg(char *cmd, size_t size, const char *arg)
{
    size_t n = strlen(cmd);
    const char *p;
    int slashes = 0;

    if (n + strlen(arg) * 2 + 4 >= size) {
        return;
    }
    if (n > 0) {
        cmd[n++] = ' ';
    }
    cmd[n++] = '"';
    for (p = arg; *p; p++) {
        if (*p == '\\') {
            slashes++;
        }
        else if (*p == '"') {
            /* the backslashes before a quote count double */
            while (slashes-- > 0) {
                cmd[n++] = '\\';
            }
            cmd[n++] = '\\';
            slashes = 0;
        }
        else {
            slashes = 0;
        }
        cmd[n++] = *p;
    }
    while (slashes-- > 0) {
        cmd[n++] = '\\';
    }
    cmd[n++] = '"';
    cmd[n] = 0;
}
#endif

void sdlReExec(char **argv)
{
    const char *path = sdlExePath(argv[0]);

#ifdef _WIN32
    /* Windows cannot replace a process: start a new one, then stop */
    static char cmd[32768];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    int i;

    cmd[0] = 0;
    appendArg(cmd, sizeof(cmd), path);
    for (i = 1; argv[i]; i++) {
        appendArg(cmd, sizeof(cmd), argv[i]);
    }
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    if (CreateProcessA(path, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si,
                       &pi)) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        ExitProcess(0);
    }
    fprintf(stderr, "Xsdl: cannot start again: error %lu\n",
            (unsigned long) GetLastError());
    return;
#else
    long fd, maxFd = sysconf(_SC_OPEN_MAX);
    struct itimerval off;
    sigset_t none;

    /* a timer and the blocked signals stay over an exec, but the handlers
       do not: the timer of the scheduler would stop the new server */
    memset(&off, 0, sizeof(off));
    setitimer(ITIMER_REAL, &off, NULL);
    setitimer(ITIMER_VIRTUAL, &off, NULL);
    setitimer(ITIMER_PROF, &off, NULL);
    signal(SIGALRM, SIG_IGN);
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);

    /* the new server opens its own sockets: an open one from this server
       would keep the display number in use. The exec closes them. Do not
       close them here: the system libraries of macOS have descriptors
       with a guard, and macOS stops a program that closes one of those */
    if (maxFd < 0 || maxFd > 65536) {
        maxFd = 65536;
    }
    for (fd = 3; fd < maxFd; fd++) {
        int flags = fcntl((int) fd, F_GETFD);

        if (flags >= 0 && !(flags & FD_CLOEXEC)) {
            fcntl((int) fd, F_SETFD, flags | FD_CLOEXEC);
        }
    }
    execv(path, argv);
#endif
    perror("Xsdl: cannot start again");
}
