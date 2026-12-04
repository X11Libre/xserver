/* SPDX-License-Identifier: MIT */
/* Copyright 2026 Enrico Weigelt <info@metux.net> */

#undef NDEBUG
#include <dix-config.h>
#include <stddef.h>
#include "tests-common.h"

#if defined(__linux__) && defined(XTRANS_SEND_FDS)

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include "../os/Xtrans.h"

static void open_xtrans_local_connection(XtransConnInfo *server, int *client_fd)
{
    char path[sizeof(((struct sockaddr_un *) 0)->sun_path)];

    snprintf(path, sizeof(path), "/tmp/xtrans-fd-alloc-%ld.sock",
             (long) getpid());
    XtransConnInfo listener = _XSERVTransOpenCOTSServer(path);
    assert(listener != NULL);
    assert(_XSERVTransCreateListener(listener, path, 0) == 0);
    *client_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(*client_fd >= 0);
    struct sockaddr_un addr;

    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    assert(strlen(path) < sizeof(addr.sun_path));
    strcpy(addr.sun_path, path);
    assert(connect(*client_fd, (struct sockaddr *) &addr, sizeof(addr)) == 0);
    *server = _XSERVTransAccept(listener);
    assert(*server != NULL);
    assert(_XSERVTransClose(listener) == 0);
    unlink(path);
}

static int first_free_fd(void)
{
    for (int fd = 3; fd < 1024; fd++) {
        errno = 0;
        if (fcntl(fd, F_GETFD) < 0 && errno == EBADF) {
            return fd;
        }
    }
    assert(!"no free descriptor slot found");
    return -1;
}

static void send_bytes_with_fds(int sock, const char *data, size_t size,
                    const int *fds, size_t nfds)
{
    char control[CMSG_SPACE(2 * sizeof(int))] = { 0 };
    struct iovec iov = { .iov_base = (void *) data, .iov_len = size };
    struct msghdr msg = {
        .msg_iov = &iov,
        .msg_iovlen = 1,
        .msg_control = control,
        .msg_controllen = CMSG_SPACE(nfds * sizeof(int)),
    };
    struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);

    assert(size > 0);
    assert(nfds > 0 && nfds <= 2);
    assert(cmsg != NULL);
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    cmsg->cmsg_len = CMSG_LEN(nfds * sizeof(int));
    memcpy(CMSG_DATA(cmsg), fds, nfds * sizeof(int));
    assert(sendmsg(sock, &msg, 0) == (ssize_t) size);
}

static void send_fds(int sock, const int *fds, size_t nfds)
{
    send_bytes_with_fds(sock, "F", 1, fds, nfds);
}

/*
 * Grow through several capacities, then force growth with a wrapped, full
 * ring.  Every descriptor must remain in FIFO order across the realloc().
 */
static void xtrans_recv_fd_queue_growth_test(void)
{
    enum { INITIAL_BATCH = 256, EXTRA_BATCH = 120,
           TOTAL = INITIAL_BATCH + EXTRA_BATCH, CONSUME_FIRST = 100 };
    XtransConnInfo server;
    int client, pipe_fds[2], write_fds[TOTAL];

    open_xtrans_local_connection(&server, &client);

    /* 16 -> 32 -> 64 -> 128 -> 256, with the queue initially unwrapped. */
    for (int i = 0; i < INITIAL_BATCH; i++) {
        int sent_fd;
        char byte;

        assert(pipe(pipe_fds) == 0);
        write_fds[i] = pipe_fds[1];
        sent_fd = pipe_fds[0];
        send_fds(client, &sent_fd, 1);
        close(pipe_fds[0]); /* The received copy now owns the read endpoint. */
        assert(_XSERVTransRead(server, &byte, 1) == 1);
        assert(byte == 'F');
    }

    /* Leave a wrapped queue with head=100 and 156 descriptors pending. */
    for (int i = 0; i < CONSUME_FIRST; i++) {
        int received_fd = _XSERVTransRecvFd(server);
        int flags;
        unsigned int marker, read_marker;
        assert(received_fd >= 0);
        flags = fcntl(received_fd, F_GETFL);
        assert(flags >= 0);
        assert(fcntl(received_fd, F_SETFL, flags | O_NONBLOCK) == 0);
        marker = (unsigned int) i + 1;
        assert(write(write_fds[i], &marker, sizeof(marker)) ==
               (ssize_t) sizeof(marker));
        assert(read(received_fd, &read_marker, sizeof(read_marker)) ==
               (ssize_t) sizeof(read_marker));
        assert(read_marker == marker);
        close(received_fd);
        close(write_fds[i]);
    }

    /*
     * Fill the old ring, wrapping its tail, then send one more batch.  The
     * realloc happens while all 256 slots are occupied and the ring wraps.
     */
    for (int i = INITIAL_BATCH; i < TOTAL; i++) {
        int sent_fd;
        char byte;

        assert(pipe(pipe_fds) == 0);
        write_fds[i] = pipe_fds[1];
        sent_fd = pipe_fds[0];
        send_fds(client, &sent_fd, 1);
        close(pipe_fds[0]);
        assert(_XSERVTransRead(server, &byte, 1) == 1);
        assert(byte == 'F');
    }

    /* The 156 old entries must precede all 120 newly received descriptors. */
    for (int i = CONSUME_FIRST; i < TOTAL; i++) {
        int received_fd = _XSERVTransRecvFd(server);
        int flags;
        unsigned int marker, read_marker;
        assert(received_fd >= 0);
        flags = fcntl(received_fd, F_GETFL);
        assert(flags >= 0);
        assert(fcntl(received_fd, F_SETFL, flags | O_NONBLOCK) == 0);
        marker = (unsigned int) i + 1;
        assert(write(write_fds[i], &marker, sizeof(marker)) ==
               (ssize_t) sizeof(marker));
        assert(read(received_fd, &read_marker, sizeof(read_marker)) ==
               (ssize_t) sizeof(read_marker));
        assert(read_marker == marker);
        close(received_fd);
        close(write_fds[i]);
    }
    assert(_XSERVTransRecvFd(server) == -1);

    close(client);
    assert(_XSERVTransClose(server) == 0);
}

/* Closing a local Xtrans connection closes descriptors still in its queue. */
static void xtrans_recv_fd_close_cleanup_test(void)
{
    XtransConnInfo server;
    int client, pipe_fds[2];

    open_xtrans_local_connection(&server, &client);
    assert(pipe(pipe_fds) == 0);
    int received_fd = first_free_fd();
    int sent_fd = pipe_fds[0];

    send_fds(client, &sent_fd, 1);
    char byte;

    assert(_XSERVTransRead(server, &byte, 1) == 1);
    assert(byte == 'F');

    close(client);
    assert(_XSERVTransClose(server) == 0);
    errno = 0;
    assert(fcntl(received_fd, F_GETFD) == -1 && errno == EBADF);

    close(pipe_fds[0]);
    close(pipe_fds[1]);
}

#endif /* __linux__ && XTRANS_SEND_FDS */

const testfunc_t *xtrans_fd_alloc_test(void)
{
    static const testfunc_t testfuncs[] = {
#if defined(__linux__) && defined(XTRANS_SEND_FDS)
        xtrans_recv_fd_queue_growth_test,
        xtrans_recv_fd_close_cleanup_test,
#endif
        NULL,
    };
    return testfuncs;
}
