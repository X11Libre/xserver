# SPDX-License-Identifier: MIT
#
# Tests for XINERAMA (PanoramiX / pseudoramiX) extension.

import pytest

from proto import xinerama
from proto.x11 import CreateWindowRequest, MapWindowRequest
from xclient import Extension, RawX11Connection, X11Error, X11Reply


class TestPseudoramiXGetState:
    @pytest.mark.swapped_client
    def test_xinerama_get_state_window_swapped(self, xserver, xclient_swapped):
        """
        SProcPseudoramiXGetState was missing swapl(&stuff->window).
        Without it, dixLookupWindow fails → BadWindow error.

        Fixed in commit 6c51a0f9053c ("pseudoramiX: add missing byte
        swapping in various fields").
        """
        conn = xclient_swapped

        ext = conn.query_extension(Extension.XINERAMA)
        if not ext:
            pytest.skip("XINERAMA extension not available")

        req = xinerama.GetStateRequest(
            opcode=ext.opcode,
            window=conn.root_window,
        )
        conn.send_request(req)
        resp = conn.recv_response(timeout=5.0)

        assert xserver.is_alive, "Server crashed"
        assert isinstance(resp, X11Reply), (
            f"Expected reply from GetState, got {resp} - "
            "window field not swapped → BadWindow"
        )


class TestPseudoramiXGetScreenCount:
    @pytest.mark.swapped_client
    def test_xinerama_get_screen_count_window_swapped(self, xserver, xclient_swapped):
        """
        SProcPseudoramiXGetScreenCount was missing swapl(&stuff->window).
        Without it, dixLookupWindow fails → BadWindow error.

        Fixed in commit 6c51a0f9053c ("pseudoramiX: add missing byte
        swapping in various fields").
        """
        conn = xclient_swapped

        ext = conn.query_extension(Extension.XINERAMA)
        if not ext:
            pytest.skip("XINERAMA extension not available")

        req = xinerama.GetScreenCountRequest(
            opcode=ext.opcode,
            window=conn.root_window,
        )
        conn.send_request(req)
        resp = conn.recv_response(timeout=5.0)

        assert xserver.is_alive, "Server crashed"
        assert isinstance(resp, X11Reply), (
            f"Expected reply from GetScreenCount, got {resp} - "
            "window field not swapped → BadWindow"
        )


class TestPseudoramiXGetScreenSize:
    @pytest.mark.swapped_client
    def test_xinerama_get_screen_size_fields_swapped(self, xserver, xclient_swapped):
        """
        SProcPseudoramiXGetScreenSize was missing swapl(&stuff->window)
        and swapl(&stuff->screen).  Without window swap,
        dixLookupWindow fails → BadWindow error.

        Fixed in commit 6c51a0f9053c ("pseudoramiX: add missing byte
        swapping in various fields").
        """
        conn = xclient_swapped

        ext = conn.query_extension(Extension.XINERAMA)
        if not ext:
            pytest.skip("XINERAMA extension not available")

        req = xinerama.GetScreenSizeRequest(
            opcode=ext.opcode,
            window=conn.root_window,
            screen=0,
        )
        conn.send_request(req)
        resp = conn.recv_response(timeout=5.0)

        assert xserver.is_alive, "Server crashed"
        assert isinstance(resp, X11Reply), (
            f"Expected reply from GetScreenSize, got {resp} - "
            "window/screen fields not swapped"
        )


class TestPanoramiXCreateWindow:
    @pytest.fixture
    def xserver_args(self):
        return [
            "-screen",
            "0",
            "640x480x24",
            "-screen",
            "1",
            "640x480x24",
            "+xinerama",
            "+byteswappedclients",
        ]

    @pytest.mark.swapped_client
    def test_create_window_swapped_uses_panoramix_resource(self, xvfb):
        conn = RawX11Connection(xvfb.display_num, swapped=True)
        try:
            ext = conn.query_extension(Extension.XINERAMA)
            if not ext:
                pytest.skip("XINERAMA extension not available")

            wid = conn.alloc_id()
            conn.send_request(
                CreateWindowRequest(
                    wid=wid,
                    parent=conn.root_window,
                    x=10,
                    y=10,
                    width=100,
                    height=100,
                    depth=conn.root_depth,
                    value_mask=0x0200,  # CWOverrideRedirect
                )
            )
            conn.send_request(bytes((43, 0, 0, 1)))  # GetInputFocus syncs CreateWindow
            sync_reply = conn.recv_response(timeout=5.0)
            assert isinstance(sync_reply, X11Reply), (
                f"CreateWindow synchronization failed: {sync_reply}"
            )

            native = RawX11Connection(xvfb.display_num)
            try:
                native.send_request(MapWindowRequest(window=wid))
                native.send_request(bytes((43, 0, 1, 0)))  # GetInputFocus syncs MapWindow
                responses = [native.recv_response(timeout=5.0)]
                responses.extend(native.flush_responses(timeout=0.1))
            finally:
                native.close()

            errors = [
                response for response in responses if isinstance(response, X11Error)
            ]
            assert not errors, (
                "MapWindow could not find the resource created by swapped "
                f"CreateWindow: {errors}"
            )
            assert xvfb.is_alive, "Server crashed"
        finally:
            conn.close()

