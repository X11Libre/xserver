/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */

#undef NDEBUG

#include <dix-config.h>

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <unistd.h>

#include "dix/dix_priv.h"
#include "include/dixstruct.h"
#include "os/Xtrans.h"
#include "os/client_priv.h"
#include "os/io_priv.h"
#include "Xext/iris/iris_priv.h"
#include "tests-common.h"

#if XTRANS_SEND_FDS
static int writefd_test_errno;
static bool writefd_test_inject_failure;
static bool writefd_test_capture;
static int writefd_test_captured_fd = -1;
static int writefd_test_captured_do_close;

int __real__XSERVTransSendFd(XtransConnInfo ciptr, int fd, int do_close);
int __wrap__XSERVTransSendFd(XtransConnInfo ciptr, int fd, int do_close);

int
__wrap__XSERVTransSendFd(XtransConnInfo ciptr, int fd, int do_close)
{
    if (writefd_test_capture) {
        writefd_test_captured_fd = fd;
        writefd_test_captured_do_close = do_close;
        if (!writefd_test_inject_failure) {
            return 0;
        }
    }
    if (!writefd_test_inject_failure) {
        return __real__XSERVTransSendFd(ciptr, fd, do_close);
    }

    errno = writefd_test_errno;
    return -1;
}

static void
test_iris_queue_fd_uses_owned_cloexec_duplicate(void)
{
    ClientRec client = { 0 };
    OsCommRec oc = { 0 };
    int pipe_fds[2];
    int queued_fd;
    int flags;

    client.osPrivate = &oc;
    assert(pipe(pipe_fds) == 0);

    writefd_test_capture = true;
    writefd_test_inject_failure = false;
    writefd_test_captured_fd = -1;
    assert(IrisQueueFDToClient(&client, pipe_fds[0]));
    queued_fd = writefd_test_captured_fd;
    assert(queued_fd >= 0 && queued_fd != pipe_fds[0]);
    assert(writefd_test_captured_do_close == TRUE);
    flags = fcntl(queued_fd, F_GETFD);
    assert(flags >= 0 && (flags & FD_CLOEXEC));
    assert(fcntl(pipe_fds[0], F_GETFD) >= 0);
    close(queued_fd);

    client.noClientException = Success;
    writefd_test_inject_failure = true;
    writefd_test_errno = ENOMEM;
    writefd_test_captured_fd = -1;
    assert(!IrisQueueFDToClient(&client, pipe_fds[0]));
    queued_fd = writefd_test_captured_fd;
    writefd_test_inject_failure = false;
    writefd_test_capture = false;
    assert(queued_fd >= 0 && queued_fd != pipe_fds[0]);
    assert(client.noClientException != Success);
    errno = 0;
    assert(fcntl(queued_fd, F_GETFD) == -1 && errno == EBADF);
    assert(fcntl(pipe_fds[0], F_GETFD) >= 0);

    close(pipe_fds[0]);
    close(pipe_fds[1]);
}

static void
test_writefd_queue_failure_marks_client_exception(void)
{
    ClientRec client = { 0 };
    OsCommRec oc = { 0 };

    client.osPrivate = &oc;

    writefd_test_inject_failure = true;
    writefd_test_errno = ENOMEM;
    assert(WriteFdToClient(&client, 10, FALSE) < 0);
    assert(client.noClientException != Success);

    client.noClientException = Success;
    writefd_test_errno = EINVAL;
    assert(WriteFdToClient(&client, 10, FALSE) < 0);
    assert(client.noClientException == Success);
    writefd_test_inject_failure = false;
}
#endif

const testfunc_t *
writefd_error_test(void)
{
    static const testfunc_t testfuncs[] = {
#if XTRANS_SEND_FDS
        test_iris_queue_fd_uses_owned_cloexec_duplicate,
        test_writefd_queue_failure_marks_client_exception,
#endif
        NULL,
    };

    return testfuncs;
}
