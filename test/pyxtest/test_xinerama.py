# SPDX-License-Identifier: MIT
#
# Tests for XINERAMA (PanoramiX / pseudoramiX) extension.

import struct

import pytest

from proto import xinerama
from xclient import Extension, RawX11Connection, X11Error, X11Reply
from xserver import XServerProcess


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


@pytest.fixture
def panorami_xvfb():
    server = XServerProcess(
        extra_args=[
            "-screen", "0", "640x480x24",
            "-screen", "1", "640x480x24",
            "+xinerama",
        ]
    )
    server.start()
    yield server
    server.stop()


class TestPanoramiXColormapRequests:
    def test_create_colormap_native_and_swapped(self, panorami_xvfb):
        for swapped in (False, True):
            conn = RawX11Connection(panorami_xvfb.display_num, swapped=swapped)
            native = None
            try:
                if not conn.query_extension(Extension.XINERAMA):
                    pytest.skip("XINERAMA extension not available")

                colormap = conn.alloc_id()
                conn.send_request(
                    struct.pack(
                        f"{conn._byte_order}BBHIII",
                        78, 0, 4, colormap, conn.root_window, conn.root_visual,
                    )
                )
                conn.send_request(struct.pack(f"{conn._byte_order}BBH", 43, 0, 1))
                responses = [conn.recv_response(timeout=5.0)]
                responses.extend(conn.flush_responses(timeout=0.1))
                errors = [
                    response for response in responses
                    if isinstance(response, X11Error)
                ]
                assert not errors, (
                    f"CreateColormap failed for swapped={swapped}: {errors}"
                )
                assert any(isinstance(response, X11Reply) for response in responses)

                if swapped:
                    native = RawX11Connection(panorami_xvfb.display_num)
                    native.send_request(
                        struct.pack(
                            f"{native._byte_order}BBHIHHHH",
                            84, 0, 4, colormap, 0, 0, 0, 0,
                        )
                    )
                    response = native.recv_response(timeout=5.0)
                    assert isinstance(response, X11Reply), (
                        "Native AllocColor could not find the virtual colormap "
                        f"created by the swapped client: {response}"
                    )
            finally:
                if native:
                    native.close()
                conn.close()

        assert panorami_xvfb.is_alive, "Server crashed"

    def test_copy_colormap_and_free_native_and_swapped(self, panorami_xvfb):
        for swapped in (False, True):
            conn = RawX11Connection(panorami_xvfb.display_num, swapped=swapped)
            native = None
            try:
                if not conn.query_extension(Extension.XINERAMA):
                    pytest.skip("XINERAMA extension not available")

                source = conn.alloc_id()
                target = conn.alloc_id()
                conn.send_request(
                    struct.pack(
                        f"{conn._byte_order}BBHIII",
                        78, 0, 4, source, conn.root_window, conn.root_visual,
                    )
                )
                conn.send_request(
                    struct.pack(
                        f"{conn._byte_order}BBHII",
                        80, 0, 3, target, source,
                    )
                )
                conn.send_request(struct.pack(f"{conn._byte_order}BBH", 43, 0, 1))
                responses = [conn.recv_response(timeout=5.0)]
                responses.extend(conn.flush_responses(timeout=0.1))
                errors = [
                    response for response in responses
                    if isinstance(response, X11Error)
                ]
                assert not errors, (
                    f"CopyColormapAndFree failed for swapped={swapped}: {errors}"
                )
                assert any(isinstance(response, X11Reply) for response in responses)

                if swapped:
                    native = RawX11Connection(panorami_xvfb.display_num)
                    native.send_request(
                        struct.pack(
                            f"{native._byte_order}BBHIHHHH",
                            84, 0, 4, target, 0, 0, 0, 0,
                        )
                    )
                    response = native.recv_response(timeout=5.0)
                    assert isinstance(response, X11Reply), (
                        "Native AllocColor could not find the virtual colormap "
                        f"created by swapped CopyColormapAndFree: {response}"
                    )
            finally:
                if native:
                    native.close()
                conn.close()

        assert panorami_xvfb.is_alive, "Server crashed"
