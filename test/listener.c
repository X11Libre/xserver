/* SPDX-License-Identifier: MIT OR X11
 *
 * Copyright © 2026 Joseph Crowell <joseph.w.crowell@gmail.com>
 */

/**
 * Test that a new server instance doesn't delete a running one's socket. It
 * uses a private directory, so it can't disturb a real display.
 */

/* Test relies on assert() */
#undef NDEBUG

#include <dix-config.h>

#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include "os/Xtrans.h"

#include "tests-common.h"

/* Accept clients like a running server; on Cygwin connect() waits for that. */
static pid_t
start_accepting(XtransConnInfo conn)
{
    pid_t pid = fork();

    assert(pid >= 0);
    if (pid == 0) {
        int fd;

        alarm(20); /* don't outlive a failed test */
        while ((fd = accept(_XSERVTransGetConnectionNumber(conn), NULL, NULL)) >= 0)
            close(fd);
        _exit(1);
    }
    return pid;
}

static void
listener_keeps_live_socket(void)
{
    char dir[] = "/tmp/xserver-listener-XXXXXX";
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    XtransConnInfo running, new;
    pid_t pid;
    int fd;

    assert(mkdtemp(dir) != NULL);
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/X0", dir);

    /* a full path is used as is, instead of /tmp/.X11-unix/X<port> */
    running = _XSERVTransOpenCOTSServer("unix/:0");
    assert(running != NULL);
    assert(_XSERVTransCreateListener(running, addr.sun_path, 0) == 0);
    pid = start_accepting(running);

    new = _XSERVTransOpenCOTSServer("unix/:0");
    assert(new != NULL);
    assert(_XSERVTransCreateListener(new, addr.sun_path, 0) == TRANS_ADDR_IN_USE);
    _XSERVTransClose(new);

    /* clients must still reach the running server */
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(fd >= 0);
    assert(connect(fd, (struct sockaddr *) &addr, sizeof(addr)) == 0);
    close(fd);

    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    _XSERVTransClose(running);
    assert(rmdir(dir) == 0);
}

const testfunc_t*
listener_test(void)
{
    static const testfunc_t testfuncs[] = {
        listener_keeps_live_socket,
        NULL,
    };

    return testfuncs;
}
