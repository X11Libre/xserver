#include <dix-config.h>

#include <X11/Xfuncproto.h>

#ifndef WIN32
#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

/*
 * xtrans unlinks an existing socket before it binds its own, even if another
 * server is still listening there.  Keep such a socket, so that bind() fails
 * and xtrans reports the address as in use.
 */
static int
unlink_stale_socket(const char *path)
{
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);

    if (fd >= 0) {
        int live;

        strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
        live = connect(fd, (struct sockaddr *) &addr, sizeof(addr)) == 0;
        close(fd);
        if (live) {
            errno = EADDRINUSE;
            return -1;
        }
    }
    return unlink(path);
}

#define unlink(path) unlink_stale_socket(path)
#endif /* WIN32 */

#define TRANS_REOPEN
#define TRANS_SERVER
#define XSERV_t
#include <X11/Xtrans/transport.c>
