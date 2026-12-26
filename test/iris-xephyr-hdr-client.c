/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 * TAP client for the test-only Xephyr HDR integration server.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xcb/xcb.h>

#define STATUS_ATOM "IRIS_XEPHYR_HDR_TEST_STATUS"

int main(void)
{
    xcb_connection_t *conn;
    const xcb_setup_t *setup;
    xcb_screen_iterator_t screens;
    xcb_intern_atom_reply_t *atom;
    xcb_get_property_reply_t *property;
    int screen_num = 0, length;
    char *status;

    conn = xcb_connect(NULL, &screen_num);
    if (!conn || xcb_connection_has_error(conn)) {
        puts("1..1\nnot ok 1 - connect to Xephyr");
        if (conn) xcb_disconnect(conn);
        return 1;
    }
    setup = xcb_get_setup(conn);
    screens = xcb_setup_roots_iterator(setup);
    while (screen_num-- > 0)
        xcb_screen_next(&screens);
    if (!screens.data) {
        puts("1..1\nnot ok 1 - find Xephyr root screen");
        xcb_disconnect(conn);
        return 1;
    }

    atom = xcb_intern_atom_reply(conn,
        xcb_intern_atom(conn, 0, sizeof(STATUS_ATOM) - 1, STATUS_ATOM), NULL);
    if (!atom) {
        puts("1..1\nnot ok 1 - intern integration status atom");
        xcb_disconnect(conn);
        return 1;
    }
    property = xcb_get_property_reply(conn,
        xcb_get_property(conn, 0, screens.data->root, atom->atom,
                         XCB_ATOM_STRING, 0, 128), NULL);
    free(atom);
    if (!property || property->type != XCB_ATOM_STRING ||
        property->format != 8 || property->value_len == 0) {
        puts("1..1\nnot ok 1 - Xephyr did not publish integration status");
        free(property);
        xcb_disconnect(conn);
        return 1;
    }

    length = xcb_get_property_value_length(property);
    status = calloc(1, (size_t) length + 1);
    if (!status) {
        puts("1..1\nnot ok 1 - allocate status buffer");
        free(property);
        xcb_disconnect(conn);
        return 1;
    }
    memcpy(status, xcb_get_property_value(property), length);
    free(property);
    xcb_disconnect(conn);

    if (strcmp(status, "PASS") == 0) {
        puts("1..2\nok 1 - production GLAMOR HDR transform and RGBA16F readback\nok 2 - independent EGL DMA-BUF import and bidirectional native-fence handoff");
        free(status);
        return 0;
    }
    if (strncmp(status, "TRANSFORM_PASS;DMA_SKIP:", 24) == 0) {
        puts("1..2\nok 1 - production GLAMOR HDR transform and RGBA16F readback");
        printf("ok 2 - independent EGL DMA-BUF import and bidirectional native-fence handoff # SKIP %s\n",
               status + 24);
        free(status);
        return 0;
    }
    if (strncmp(status, "SKIP:", 5) == 0) {
        puts("1..2");
        printf("ok 1 - production GLAMOR HDR transform and RGBA16F readback # SKIP %s\n",
               status + 5);
        puts("ok 2 - independent EGL DMA-BUF import and bidirectional native-fence handoff # SKIP transform prerequisite unavailable");
        free(status);
        return 0;
    }
    puts("1..2\nnot ok 1 - production GLAMOR HDR transform and RGBA16F readback\nnot ok 2 - independent EGL DMA-BUF import and bidirectional native-fence handoff");
    fprintf(stderr, "Xephyr HDR integration failed: %s\n", status);
    free(status);
    return 1;
}
