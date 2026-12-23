/* SPDX-License-Identifier: MIT OR X11
 *
 * Copyright © 2026 Antoni Sawicki
 *
 * Xsdl - automatic use of the font server of the remote computer.
 *
 * The programs of a remote computer ask for the fonts of that computer.
 * Such a computer usually has a font server (xfs) on TCP port 7100. When a
 * client connects from a new computer, Xsdl looks for a font server there
 * and, if there is one, adds it to the end of the font path.
 *
 * The look-up does not stop the X server: the connection is started, and
 * the result comes through the file descriptor notification. The font
 * library connects only after the look-up found a server that listens.
 *
 * The option -fontserverconnections of the X server sets this to off.
 */
#include <kdrive-config.h>

#include <errno.h>
#include <string.h>

#ifdef WIN32
#include <X11/Xwinsock.h>
#include <ws2tcpip.h>
#else
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "dix/dix_priv.h"
#include "dix/rpcbuf_priv.h"
#include "os/fmt.h"

#include "dixfont.h"
#include "dixstruct.h"
#include "sdl.h"

#define FS_PORT          7100
#define FS_PROBE_MS      3000
#define FS_MAX_HOSTS     8

typedef struct {
    char host[NI_MAXHOST];      /* the address as text */
    int family;
    int fd;                     /* the look-up in progress, or -1 */
    OsTimerPtr timer;
} FontHost;

static FontHost hosts[FS_MAX_HOSTS];
static int numHosts;

static void closeSocket(int fd)
{
#ifdef WIN32
    closesocket(fd);
#else
    close(fd);
#endif
}

/** Add the font server of a host to the end of the font path. */
static void addFontServer(const FontHost *h)
{
    x_rpcbuf_t path = { .err_clear = TRUE };
    char name[NI_MAXHOST + 32];
    int count, rc;

    /* the address form of xtrans: an IPv6 address is in brackets */
    if (h->family == AF_INET) {
        snprintf(name, sizeof(name), "tcp/%s:%d", h->host, FS_PORT);
    }
    else {
        snprintf(name, sizeof(name), "tcp/[%s]:%d", h->host, FS_PORT);
    }

    /* the path as it is now, and the new element */
    count = FillFontPath(&path);
    x_rpcbuf_write_pascal_string8(&path, name, strlen(name));
    if (path.error) {
        x_rpcbuf_clear(&path);
        return;
    }

    /* an element that does not start makes the call fail, and the font
       path stays as it was */
    rc = SetFontPath(serverClient, count + 1, (unsigned char *) path.buffer);
    x_rpcbuf_clear(&path);

    if (rc == Success) {
        LogMessageVerb(X_INFO, 0,
                       "Xsdl: the font server %s is in the font path\n", name);
    }
    else {
        LogMessageVerb(X_WARNING, 0,
                       "Xsdl: cannot use the font server %s: it refused, or "
                       "the font library (libXfont2) of this build has no "
                       "font server support\n", name);
    }
}

static void probeEnd(FontHost *h, Bool found)
{
    if (h->fd < 0) {
        return;
    }
    RemoveNotifyFd(h->fd);
    closeSocket(h->fd);
    h->fd = -1;
    TimerCancel(h->timer);
    if (found) {
        addFontServer(h);
    }
}

/** The connection to port 7100 has a result. */
static void probeNotify(int fd, int ready, void *data)
{
    FontHost *h = data;
    int err = 0;
    socklen_t len = sizeof(err);

    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, (void *) &err, &len) < 0) {
        err = -1;
    }
    probeEnd(h, err == 0 && !(ready & X_NOTIFY_ERROR));
}

/** No answer: a firewall, or the computer is off. */
static CARD32 probeTimeout(OsTimerPtr timer, CARD32 now, void *data)
{
    probeEnd(data, FALSE);
    return 0;
}

static void probeStart(FontHost *h, struct sockaddr *addr, socklen_t addrLen)
{
    int fd, rc;
    Bool failed;

    if (addr->sa_family == AF_INET) {
        ((struct sockaddr_in *) addr)->sin_port = htons(FS_PORT);
    }
#ifdef AF_INET6
    else if (addr->sa_family == AF_INET6) {
        ((struct sockaddr_in6 *) addr)->sin6_port = htons(FS_PORT);
    }
#endif

    fd = (int) socket(addr->sa_family, SOCK_STREAM, 0);
    if (fd < 0) {
        return;
    }
#ifdef WIN32
    {
        u_long on = 1;

        ioctlsocket(fd, FIONBIO, &on);
    }
#else
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif

    rc = connect(fd, addr, addrLen);
#ifdef WIN32
    failed = rc != 0 && WSAGetLastError() != WSAEWOULDBLOCK;
#else
    failed = rc != 0 && errno != EINPROGRESS;
#endif
    if (failed) {
        closeSocket(fd);
        return;
    }

    h->fd = fd;
    if (!SetNotifyFd(fd, probeNotify, X_NOTIFY_WRITE, h)) {
        closeSocket(fd);
        h->fd = -1;
        return;
    }
    h->timer = TimerSet(h->timer, 0, FS_PROBE_MS, probeTimeout, h);
}

/** A client connected: look at the computer that it comes from. */
static void sdlFontsClientState(CallbackListPtr *list, void *closure,
                                void *data)
{
    NewClientInfoRec *info = data;
    ClientPtr client = info->client;
    struct sockaddr_storage addr;
    socklen_t addrLen = sizeof(addr);
    char text[NI_MAXHOST];
    FontHost *h;
    int i;

    if (client->clientState != ClientStateRunning ||
        !enableFontServerConnections || numHosts >= FS_MAX_HOSTS) {
        return;
    }

    memset(&addr, 0, sizeof(addr));
    if (getpeername(GetClientFd(client), (struct sockaddr *) &addr,
                    &addrLen) != 0) {
        return;
    }
    /* not a local socket */
    if (addr.ss_family != AF_INET
#ifdef AF_INET6
        && addr.ss_family != AF_INET6
#endif
        ) {
        return;
    }
    if (getnameinfo((struct sockaddr *) &addr, addrLen, text, sizeof(text),
                    NULL, 0, NI_NUMERICHOST) != 0) {
        return;
    }
    /* an address with a zone (fe80::1%en0) cannot be in a font path */
    if (strchr(text, '%')) {
        return;
    }

    for (i = 0; i < numHosts; i++) {
        if (!strcmp(hosts[i].host, text)) {
            return;
        }
    }

    h = &hosts[numHosts++];
    snprintf(h->host, sizeof(h->host), "%s", text);
    h->family = addr.ss_family;
    h->fd = -1;
    probeStart(h, (struct sockaddr *) &addr, addrLen);
}

void sdlFontsInit(void)
{
    static Bool done;

    if (done) {
        return;
    }
    done = TRUE;
    AddCallback(&ClientStateCallback, sdlFontsClientState, NULL);
}
