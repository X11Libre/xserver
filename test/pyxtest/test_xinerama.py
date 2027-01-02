# SPDX-License-Identifier: MIT
#
# Tests for XINERAMA (PanoramiX / pseudoramiX) extension.

import struct

import pytest
from proto import xinerama
from proto.x11 import (
    CopyAreaRequest,
    CopyPlaneRequest,
    ClearAreaRequest,
    ChangeGCRequest,
    CopyGCRequest,
    CreateGCRequest,
    FreeGCRequest,
    CirculateWindowRequest,
    CreatePixmapRequest,
    FreePixmapRequest,
    PolyFillRectangleRequest,
    PolyText8Request,
    PolyText16Request,
    PutImageRequest,
    SetClipRectanglesRequest,
    SetDashesRequest,
    ChangeSaveSetRequest,
    ChangeWindowAttributesRequest,
    ConfigureWindowRequest,
    GetGeometryRequest,
    GetImageRequest,
    ImageText8Request,
    ImageText16Request,
    OpenFontRequest,
    CreateWindowRequest,
    DestroySubwindowsRequest,
    DestroyWindowRequest,
    MapWindowRequest,
    TranslateCoordsRequest,
    UnmapWindowRequest,
)
from xclient import (
    BadColor, BadDrawable, BadGC, BadValue, Extension, RawX11Connection,
    X11Error, X11Reply,
)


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


class TestPanoramiXCreateColormap:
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

    def test_create_colormap_native_and_swapped(self, xvfb):
        for swapped in (False, True):
            conn = RawX11Connection(xvfb.display_num, swapped=swapped)
            native = None
            try:
                if not conn.query_extension(Extension.XINERAMA):
                    pytest.skip("XINERAMA extension not available")

                colormap = conn.alloc_id()
                conn.send_request(
                    struct.pack(
                        f"{conn._byte_order}BBHIII",
                        78,
                        0,
                        4,
                        colormap,
                        conn.root_window,
                        conn.root_visual,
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
                    native = RawX11Connection(xvfb.display_num)
                    native.send_request(
                        struct.pack(f"{native._byte_order}BBHI", 79, 0, 2, colormap)
                    )
                    native.send_request(
                        struct.pack(f"{native._byte_order}BBH", 43, 0, 1)
                    )
                    responses = [native.recv_response(timeout=5.0)]
                    responses.extend(native.flush_responses(timeout=0.1))
                    errors = [
                        response for response in responses
                        if isinstance(response, X11Error)
                    ]
                    assert not errors, (
                        "Native FreeColormap could not find the PanoramiX "
                        f"resource created by the swapped client: {errors}"
                    )
                    assert any(isinstance(response, X11Reply) for response in responses)
            finally:
                if native:
                    native.close()
                conn.close()

        assert xvfb.is_alive, "Server crashed"

    def test_copy_colormap_and_free_native_and_swapped(self, xvfb):
        for swapped in (False, True):
            conn = RawX11Connection(xvfb.display_num, swapped=swapped)
            native = None
            try:
                if not conn.query_extension(Extension.XINERAMA):
                    pytest.skip("XINERAMA extension not available")

                source = conn.alloc_id()
                target = conn.alloc_id()
                conn.send_request(
                    struct.pack(
                        f"{conn._byte_order}BBHIII",
                        78,
                        0,
                        4,
                        source,
                        conn.root_window,
                        conn.root_visual,
                    )
                )
                conn.send_request(
                    struct.pack(
                        f"{conn._byte_order}BBHII",
                        80,
                        0,
                        3,
                        target,
                        source,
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
                    native = RawX11Connection(xvfb.display_num)
                    native.send_request(
                        struct.pack(f"{native._byte_order}BBHI", 79, 0, 2, target)
                    )
                    native.send_request(
                        struct.pack(f"{native._byte_order}BBH", 43, 0, 1)
                    )
                    responses = [native.recv_response(timeout=5.0)]
                    responses.extend(native.flush_responses(timeout=0.1))
                    errors = [
                        response for response in responses
                        if isinstance(response, X11Error)
                    ]
                    assert not errors, (
                        "Native FreeColormap could not find the virtual colormap "
                        f"created by swapped CopyColormapAndFree: {errors}"
                    )
                    assert any(isinstance(response, X11Reply) for response in responses)
            finally:
                if native:
                    native.close()
                conn.close()

        assert xvfb.is_alive, "Server crashed"

    def test_free_colormap_native_and_swapped(self, xvfb):
        def sync(client):
            client.send_request(
                struct.pack(f"{client._byte_order}BBH", 43, 0, 1)
            )
            responses = [client.recv_response(timeout=5.0)]
            responses.extend(client.flush_responses(timeout=0.1))
            assert any(isinstance(response, X11Reply) for response in responses)
            return [
                response for response in responses
                if isinstance(response, X11Error)
            ]

        for swapped in (False, True):
            conn = RawX11Connection(xvfb.display_num, swapped=swapped)
            native = None
            try:
                if not conn.query_extension(Extension.XINERAMA):
                    pytest.skip("XINERAMA extension not available")

                colormap = conn.alloc_id()
                conn.send_request(
                    struct.pack(
                        f"{conn._byte_order}BBHIII",
                        78,
                        0,
                        4,
                        colormap,
                        conn.root_window,
                        conn.root_visual,
                    )
                )
                assert not sync(conn), (
                    f"CreateColormap failed for swapped={swapped}"
                )

                conn.send_request(
                    struct.pack(f"{conn._byte_order}BBHI", 79, 0, 2, colormap)
                )
                assert not sync(conn), (
                    f"FreeColormap failed for swapped={swapped}"
                )

                native = conn if not swapped else RawX11Connection(xvfb.display_num)
                native.send_request(
                    struct.pack(f"{native._byte_order}BBHI", 79, 0, 2, colormap)
                )
                errors = sync(native)
                assert errors and all(
                    error.error_code == BadColor for error in errors
                ), (
                    "FreeColormap did not remove the PanoramiX resource; "
                    f"expected BadColor after swapped={swapped}, got {errors}"
                )
            finally:
                if native and native is not conn:
                    native.close()
                conn.close()

        assert xvfb.is_alive, "Server crashed"

    def test_install_uninstall_colormap_native_and_swapped(self, xvfb):
        def sync(client):
            client.send_request(
                struct.pack(f"{client._byte_order}BBH", 43, 0, 1)
            )
            responses = [client.recv_response(timeout=5.0)]
            responses.extend(client.flush_responses(timeout=0.1))
            assert any(isinstance(response, X11Reply) for response in responses)
            return [
                response for response in responses
                if isinstance(response, X11Error)
            ]

        for swapped in (False, True):
            conn = RawX11Connection(xvfb.display_num, swapped=swapped)
            native = None
            try:
                if not conn.query_extension(Extension.XINERAMA):
                    pytest.skip("XINERAMA extension not available")

                colormap = conn.alloc_id()
                conn.send_request(
                    struct.pack(
                        f"{conn._byte_order}BBHIII",
                        78,
                        0,
                        4,
                        colormap,
                        conn.root_window,
                        conn.root_visual,
                    )
                )
                assert not sync(conn), (
                    f"CreateColormap failed for swapped={swapped}"
                )

                conn.send_request(
                    struct.pack(f"{conn._byte_order}BBHI", 81, 0, 2, colormap)
                )
                assert not sync(conn), (
                    f"InstallColormap failed for swapped={swapped}"
                )

                conn.send_request(
                    struct.pack(f"{conn._byte_order}BBHI", 82, 0, 2, colormap)
                )
                assert not sync(conn), (
                    f"UninstallColormap failed for swapped={swapped}"
                )

                native = conn if not swapped else RawX11Connection(xvfb.display_num)
                native.send_request(
                    struct.pack(f"{native._byte_order}BBHI", 79, 0, 2, colormap)
                )
                assert not sync(native), (
                    "Native FreeColormap could not find the virtual colormap "
                    f"after swapped install/uninstall: {colormap:#x}"
                )
            finally:
                if native and native is not conn:
                    native.close()
                conn.close()

        assert xvfb.is_alive, "Server crashed"

class TestPanoramiXChangeWindowAttributes:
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
    def test_change_window_attributes_swapped(self, xvfb):
        native = RawX11Connection(xvfb.display_num)
        swapped = None
        try:
            ext = native.query_extension(Extension.XINERAMA)
            if not ext:
                pytest.skip("XINERAMA extension not available")

            wid = native.alloc_id()
            native.send_request(
                CreateWindowRequest(
                    wid=wid,
                    parent=native.root_window,
                    x=10,
                    y=10,
                    width=100,
                    height=100,
                    depth=native.root_depth,
                    value_mask=0x0200,
                )
            )
            native.send_request(bytes((43, 0, 1, 0)))
            assert isinstance(native.recv_response(timeout=5.0), X11Reply)

            swapped = RawX11Connection(xvfb.display_num, swapped=True)
            swapped.send_request(
                ChangeWindowAttributesRequest(window=wid, values={0x0200: 1})
            )
            swapped.send_request(bytes((43, 0, 0, 1)))
            response = swapped.recv_response(timeout=5.0)

            assert isinstance(response, X11Reply), (
                f"ChangeWindowAttributes failed for swapped client: {response}"
            )
            assert xvfb.is_alive, "Server crashed"
        finally:
            if swapped:
                swapped.close()
            native.close()


class TestPanoramiXReparentWindow:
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
    def test_reparent_window_swapped(self, xvfb):
        native = RawX11Connection(xvfb.display_num)
        swapped = None
        try:
            if not native.query_extension(Extension.XINERAMA):
                pytest.skip("XINERAMA extension not available")

            parent = native.alloc_id()
            new_parent = native.alloc_id()
            child = native.alloc_id()
            native.send_request(
                CreateWindowRequest(
                    wid=parent,
                    parent=native.root_window,
                    x=10,
                    y=10,
                    width=200,
                    height=200,
                    depth=native.root_depth,
                    value_mask=0x0200,
                )
            )
            native.send_request(
                CreateWindowRequest(
                    wid=new_parent,
                    parent=native.root_window,
                    x=100,
                    y=100,
                    width=200,
                    height=200,
                    depth=native.root_depth,
                    value_mask=0x0200,
                )
            )
            native.send_request(
                CreateWindowRequest(
                    wid=child,
                    parent=parent,
                    x=5,
                    y=6,
                    width=50,
                    height=50,
                    depth=native.root_depth,
                    value_mask=0x0200,
                )
            )
            native.send_request(bytes((43, 0, 1, 0)))
            assert isinstance(native.recv_response(timeout=5.0), X11Reply)

            native.send_request(
                struct.pack(
                    f"{native._byte_order}BBHIIhh",
                    7,
                    0,
                    4,
                    child,
                    new_parent,
                    20,
                    30,
                )
            )
            native.send_request(bytes((43, 0, 1, 0)))
            response = native.recv_response(timeout=5.0)
            assert isinstance(response, X11Reply), (
                f"Native ReparentWindow failed: {response}"
            )

            swapped = RawX11Connection(xvfb.display_num, swapped=True)

            def reparent(window, new_parent, x, y):
                swapped.send_request(
                    struct.pack(
                        f"{swapped._byte_order}BBHIIhh",
                        7,
                        0,
                        4,
                        window,
                        new_parent,
                        x,
                        y,
                    )
                )
                swapped.send_request(bytes((43, 0, 0, 1)))
                response = swapped.recv_response(timeout=5.0)
                assert isinstance(response, X11Reply), (
                    f"ReparentWindow failed: {response}"
                )

            native.send_request(GetGeometryRequest(drawable=child))
            geometry = native.recv_response(timeout=5.0)
            assert isinstance(geometry, X11Reply)
            x, y, width, height = struct.unpack_from(
                f"{native._byte_order}hhHH", geometry.data, 12
            )
            assert (x, y, width, height) == (20, 30, 50, 50)

            reparent(child, native.root_window, 120, 130)
            native.send_request(GetGeometryRequest(drawable=child))
            geometry = native.recv_response(timeout=5.0)
            assert isinstance(geometry, X11Reply)
            x, y, width, height = struct.unpack_from(
                f"{native._byte_order}hhHH", geometry.data, 12
            )
            assert (x, y, width, height) == (120, 130, 50, 50)
            assert xvfb.is_alive, "Server crashed"
        finally:
            if swapped:
                swapped.close()
            native.close()


class TestPanoramiXMapUnmapWindow:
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
    def test_map_unmap_window_swapped(self, xvfb):
        native = RawX11Connection(xvfb.display_num)
        swapped = None
        try:
            ext = native.query_extension(Extension.XINERAMA)
            if not ext:
                pytest.skip("XINERAMA extension not available")

            wid = native.alloc_id()
            native.send_request(
                CreateWindowRequest(
                    wid=wid,
                    parent=native.root_window,
                    x=10,
                    y=10,
                    width=100,
                    height=100,
                    depth=native.root_depth,
                    value_mask=0x0200,
                )
            )
            native.send_request(bytes((43, 0, 1, 0)))
            assert isinstance(native.recv_response(timeout=5.0), X11Reply)

            swapped = RawX11Connection(xvfb.display_num, swapped=True)
            swapped.send_request(MapWindowRequest(window=wid))
            swapped.send_request(bytes((43, 0, 0, 1)))
            response = swapped.recv_response(timeout=5.0)
            assert isinstance(response, X11Reply), (
                f"MapWindow failed for swapped client: {response}"
            )

            swapped.send_request(UnmapWindowRequest(window=wid))
            swapped.send_request(bytes((43, 0, 0, 1)))
            response = swapped.recv_response(timeout=5.0)
            assert isinstance(response, X11Reply), (
                f"UnmapWindow failed for swapped client: {response}"
            )
            assert xvfb.is_alive, "Server crashed"
        finally:
            if swapped:
                swapped.close()
            native.close()


class TestPanoramiXDestroyWindow:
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
    def test_destroy_window_and_subwindows_swapped(self, xvfb):
        native = RawX11Connection(xvfb.display_num)
        swapped = None
        try:
            ext = native.query_extension(Extension.XINERAMA)
            if not ext:
                pytest.skip("XINERAMA extension not available")

            parent = native.alloc_id()
            child = native.alloc_id()
            native.send_request(
                CreateWindowRequest(
                    wid=parent,
                    parent=native.root_window,
                    x=10,
                    y=10,
                    width=200,
                    height=200,
                    depth=native.root_depth,
                    value_mask=0x0200,
                )
            )
            native.send_request(
                CreateWindowRequest(
                    wid=child,
                    parent=parent,
                    x=10,
                    y=10,
                    width=100,
                    height=100,
                    depth=native.root_depth,
                    value_mask=0x0200,
                )
            )
            native.send_request(bytes((43, 0, 1, 0)))
            assert isinstance(native.recv_response(timeout=5.0), X11Reply)

            swapped = RawX11Connection(xvfb.display_num, swapped=True)
            swapped.send_request(DestroySubwindowsRequest(window=parent))
            swapped.send_request(bytes((43, 0, 0, 1)))
            assert isinstance(swapped.recv_response(timeout=5.0), X11Reply)

            native.send_request(MapWindowRequest(window=child))
            native.send_request(bytes((43, 0, 1, 0)))
            response = native.recv_response(timeout=5.0)
            assert isinstance(response, X11Error) and response.error_code == 3, (
                "DestroySubwindows did not remove the child on all screens: "
                f"{response}"
            )
            barrier = native.recv_response(timeout=5.0)
            assert isinstance(barrier, X11Reply), (
                "GetInputFocus barrier after MapWindow(child) failed: "
                f"{barrier}"
            )

            swapped.send_request(DestroyWindowRequest(window=parent))
            swapped.send_request(bytes((43, 0, 0, 1)))
            assert isinstance(swapped.recv_response(timeout=5.0), X11Reply)

            native.send_request(MapWindowRequest(window=parent))
            native.send_request(bytes((43, 0, 1, 0)))
            response = native.recv_response(timeout=5.0)
            assert isinstance(response, X11Error) and response.error_code == 3, (
                "DestroyWindow did not remove the window on all screens: "
                f"{response}"
            )
            barrier = native.recv_response(timeout=5.0)
            assert isinstance(barrier, X11Reply), (
                "GetInputFocus barrier after MapWindow(parent) failed: "
                f"{barrier}"
            )
            assert xvfb.is_alive, "Server crashed"
        finally:
            if swapped:
                swapped.close()
            native.close()


class TestPanoramiXChangeSaveSet:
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
    def test_change_save_set_swapped(self, xvfb):
        native = RawX11Connection(xvfb.display_num)
        swapped = None
        try:
            ext = native.query_extension(Extension.XINERAMA)
            if not ext:
                pytest.skip("XINERAMA extension not available")

            wid = native.alloc_id()
            native.send_request(
                CreateWindowRequest(
                    wid=wid,
                    parent=native.root_window,
                    x=10,
                    y=10,
                    width=100,
                    height=100,
                    depth=native.root_depth,
                    value_mask=0x0200,
                )
            )
            native.send_request(bytes((43, 0, 1, 0)))
            assert isinstance(native.recv_response(timeout=5.0), X11Reply)

            swapped = RawX11Connection(xvfb.display_num, swapped=True)
            swapped.send_request(ChangeSaveSetRequest(window=wid, mode=0))
            swapped.send_request(bytes((43, 0, 0, 1)))
            assert isinstance(swapped.recv_response(timeout=5.0), X11Reply)

            swapped.send_request(ChangeSaveSetRequest(window=wid, mode=1))
            swapped.send_request(bytes((43, 0, 0, 1)))
            assert isinstance(swapped.recv_response(timeout=5.0), X11Reply)
            assert xvfb.is_alive, "Server crashed"
        finally:
            if swapped:
                swapped.close()
            native.close()


class TestPanoramiXConfigureWindow:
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
    def test_configure_window_swapped(self, xvfb):
        native = RawX11Connection(xvfb.display_num)
        swapped = None
        try:
            ext = native.query_extension(Extension.XINERAMA)
            if not ext:
                pytest.skip("XINERAMA extension not available")

            wid = native.alloc_id()
            native.send_request(
                CreateWindowRequest(
                    wid=wid,
                    parent=native.root_window,
                    x=10,
                    y=10,
                    width=100,
                    height=100,
                    depth=native.root_depth,
                    value_mask=0x0200,
                )
            )
            native.send_request(bytes((43, 0, 1, 0)))
            assert isinstance(native.recv_response(timeout=5.0), X11Reply)

            swapped = RawX11Connection(xvfb.display_num, swapped=True)
            swapped.send_request(
                ConfigureWindowRequest(
                    window=wid,
                    values={0x0001: 50, 0x0002: 60, 0x0004: 120, 0x0008: 130},
                )
            )
            swapped.send_request(bytes((43, 0, 0, 1)))
            assert isinstance(swapped.recv_response(timeout=5.0), X11Reply)

            native.send_request(GetGeometryRequest(drawable=wid))
            geometry = native.recv_response(timeout=5.0)
            assert isinstance(geometry, X11Reply)
            x, y, width, height = struct.unpack_from(
                f"{native._byte_order}hhHH", geometry.data, 12
            )
            assert (x, y, width, height) == (50, 60, 120, 130)
            assert xvfb.is_alive, "Server crashed"
        finally:
            if swapped:
                swapped.close()
            native.close()



class TestPanoramiXPixmapRequests:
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
    def test_create_and_free_pixmap_swapped(self, xvfb):
        native = RawX11Connection(xvfb.display_num)
        swapped = None
        try:
            ext = native.query_extension(Extension.XINERAMA)
            if not ext:
                pytest.skip("XINERAMA extension not available")

            swapped = RawX11Connection(xvfb.display_num, swapped=True)
            pixmap = swapped.alloc_id()
            swapped.send_request(
                CreatePixmapRequest(
                    pid=pixmap,
                    drawable=native.root_window,
                    depth=native.root_depth,
                    width=32,
                    height=32,
                )
            )
            swapped.send_request(bytes((43, 0, 0, 1)))
            assert isinstance(swapped.recv_response(timeout=5.0), X11Reply)

            native.send_request(GetGeometryRequest(drawable=pixmap))
            geometry = native.recv_response(timeout=5.0)
            assert isinstance(geometry, X11Reply)
            width, height = struct.unpack_from(
                f"{native._byte_order}HH", geometry.data, 16
            )
            assert (width, height) == (32, 32)

            swapped.send_request(FreePixmapRequest(pixmap=pixmap))
            swapped.send_request(bytes((43, 0, 0, 1)))
            assert isinstance(swapped.recv_response(timeout=5.0), X11Reply)

            native.send_request(GetGeometryRequest(drawable=pixmap))
            response = native.recv_response(timeout=5.0)
            assert isinstance(response, X11Error) and response.error_code == 9, (
                f"FreePixmap did not remove the pixmap: {response}"
            )
            assert xvfb.is_alive, "Server crashed"
        finally:
            if swapped:
                swapped.close()
            native.close()


class TestPanoramiXClearArea:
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
    def test_clear_area_swapped(self, xvfb):
        native = RawX11Connection(xvfb.display_num)
        swapped = None
        try:
            if not native.query_extension(Extension.XINERAMA):
                pytest.skip("XINERAMA extension not available")

            gc = native.alloc_id()
            native.send_request(
                CreateGCRequest(
                    cid=gc,
                    drawable=native.root_window,
                    values={1 << 2: 0x00FF0000},
                )
            )
            native.send_request(bytes((43, 0, 1, 0)))
            assert isinstance(native.recv_response(timeout=5.0), X11Reply)

            native.send_request(
                struct.pack(
                    f"{native._byte_order}BBHIIhhHH",
                    70,
                    0,
                    5,
                    native.root_window,
                    gc,
                    40,
                    20,
                    30,
                    10,
                )
            )
            native.send_request(bytes((43, 0, 1, 0)))
            assert isinstance(native.recv_response(timeout=5.0), X11Reply)

            swapped = RawX11Connection(xvfb.display_num, swapped=True)
            swapped.send_request(
                ClearAreaRequest(
                    window=native.root_window,
                    x=40,
                    y=20,
                    width=10,
                    height=10,
                    exposures=False,
                )
            )
            swapped.send_request(bytes((43, 0, 0, 1)))
            assert isinstance(swapped.recv_response(timeout=5.0), X11Reply)

            def pixel_at(x, y):
                native.send_request(
                    struct.pack(
                        f"{native._byte_order}BBHIhhHHI",
                        73,
                        2,
                        5,
                        native.root_window,
                        x,
                        y,
                        1,
                        1,
                        0xFFFFFFFF,
                    )
                )
                reply = native.recv_response(timeout=5.0)
                assert isinstance(reply, X11Reply), f"GetImage failed: {reply}"
                return int.from_bytes(
                    reply.data[32:36],
                    byteorder="little" if native._byte_order == "<" else "big",
                )

            assert pixel_at(40, 20) == 0
            assert pixel_at(60, 20) == 0x00FF0000
            assert xvfb.is_alive, "Server crashed"
        finally:
            if swapped:
                swapped.close()
            native.close()

class TestPanoramiXCopyAreaCopyPlane:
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
    def test_copy_area_and_copy_plane_on_second_screen(self, xvfb):
        native = RawX11Connection(xvfb.display_num)
        swapped = None
        try:
            if not native.query_extension(Extension.XINERAMA):
                pytest.skip("XINERAMA extension not available")

            fill_gc = native.alloc_id()
            copy_gc = native.alloc_id()
            native.send_request(
                CreateGCRequest(
                    cid=fill_gc,
                    drawable=native.root_window,
                    values={1 << 2: 1, 1 << 16: 0},
                )
            )
            native.send_request(
                CreateGCRequest(
                    cid=copy_gc,
                    drawable=native.root_window,
                    values={1 << 2: 0x00FF0000, 1 << 3: 0, 1 << 16: 0},
                )
            )
            native.send_request(
                PolyFillRectangleRequest(
                    drawable=native.root_window,
                    gc=fill_gc,
                    rectangles=[(10, 20, 20, 20), (10, 60, 20, 20)],
                )
            )
            native.send_request(bytes((43, 0, 1, 0)))
            assert isinstance(native.recv_response(timeout=5.0), X11Reply)

            swapped = RawX11Connection(xvfb.display_num, swapped=True)
            swapped.send_request(
                CopyAreaRequest(
                    src_drawable=native.root_window,
                    dst_drawable=native.root_window,
                    gc=copy_gc,
                    src_x=10,
                    src_y=20,
                    dst_x=40,
                    dst_y=20,
                    width=20,
                    height=20,
                )
            )
            swapped.send_request(
                CopyPlaneRequest(
                    src_drawable=native.root_window,
                    dst_drawable=native.root_window,
                    gc=copy_gc,
                    src_x=10,
                    src_y=60,
                    dst_x=40,
                    dst_y=60,
                    width=20,
                    height=20,
                    bit_plane=1,
                )
            )
            swapped.send_request(bytes((43, 0, 0, 1)))
            assert isinstance(swapped.recv_response(timeout=5.0), X11Reply)

            # The screens overlap at (0, 0); reverse traversal reads screen 1 here.
            def pixel_at(x, y):
                native.send_request(
                    GetImageRequest(
                        drawable=native.root_window,
                        x=x,
                        y=y,
                    )
                )
                reply = native.recv_response(timeout=5.0)
                assert isinstance(reply, X11Reply), f"GetImage failed: {reply}"
                return int.from_bytes(
                    reply.data[32:36],
                    byteorder="little" if native._byte_order == "<" else "big",
                )

            assert pixel_at(40, 20) == 1
            assert pixel_at(40, 60) == 0x00FF0000
            assert pixel_at(70, 20) == 0
            assert pixel_at(70, 60) == 0
            assert xvfb.is_alive, "Server crashed"
        finally:
            if swapped:
                swapped.close()
            native.close()


class TestPanoramiXPolyFillRectangle:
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
    def test_poly_fill_rectangle_swapped(self, xvfb):
        native = RawX11Connection(xvfb.display_num)
        swapped = None
        try:
            if not native.query_extension(Extension.XINERAMA):
                pytest.skip("XINERAMA extension not available")

            swapped = RawX11Connection(xvfb.display_num, swapped=True)
            window = swapped.alloc_id()
            swapped.send_request(
                CreateWindowRequest(
                    wid=window,
                    parent=swapped.root_window,
                    x=10,
                    y=10,
                    width=100,
                    height=100,
                    depth=swapped.root_depth,
                )
            )
            swapped.send_request(bytes((43, 0, 0, 1)))
            response = swapped.recv_response(timeout=5.0)
            assert isinstance(response, X11Reply), (
                f"CreateWindow failed for swapped client: {response}"
            )

            swapped.send_request(MapWindowRequest(window=window))
            gc = swapped.alloc_id()
            swapped.send_request(
                CreateGCRequest(
                    cid=gc,
                    drawable=window,
                    values={1 << 2: 0x00FF0000},
                )
            )
            swapped.send_request(bytes((43, 0, 0, 1)))
            response = swapped.recv_response(timeout=5.0)
            assert isinstance(response, X11Reply), (
                f"CreateGC failed for swapped client: {response}"
            )

            swapped.send_request(
                PolyFillRectangleRequest(
                    drawable=window,
                    gc=gc,
                    rectangles=[(10, 10, 20, 20)],
                )
            )
            swapped.send_request(bytes((43, 0, 0, 1)))
            response = swapped.recv_response(timeout=5.0)
            assert isinstance(response, X11Reply), (
                f"PolyFillRectangle failed: {response}; "
                f"window=0x{window:08x}, gc=0x{gc:08x}"
            )

            def pixel_at(x, y):
                native.send_request(
                    GetImageRequest(
                        drawable=window,
                        x=x,
                        y=y,
                    )
                )
                reply = native.recv_response(timeout=5.0)
                assert isinstance(reply, X11Reply), f"GetImage failed: {reply}"
                return int.from_bytes(
                    reply.data[32:36],
                    byteorder="little" if native._byte_order == "<" else "big",
                )

            # Xvfb's physical screens overlap; PanoramiXGetImage reads the
            # last physical screen first, so this checks screen 2's window.
            assert pixel_at(20, 20) == 0x00FF0000
            assert pixel_at(40, 20) == 0
            assert xvfb.is_alive, "Server crashed"
        finally:
            if swapped:
                swapped.close()
            native.close()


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


class TestPanoramiXGCRequests:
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
    def test_create_and_free_gc_swapped(self, xvfb):
        native = RawX11Connection(xvfb.display_num)
        swapped = None
        try:
            ext = native.query_extension(Extension.XINERAMA)
            if not ext:
                pytest.skip("XINERAMA extension not available")

            swapped = RawX11Connection(xvfb.display_num, swapped=True)
            gc = swapped.alloc_id()
            swapped.send_request(
                CreateGCRequest(cid=gc, drawable=native.root_window)
            )
            swapped.send_request(bytes((43, 0, 0, 1)))
            assert isinstance(swapped.recv_response(timeout=5.0), X11Reply)

            native.send_request(ChangeGCRequest(gc=gc, values={0x0004: 0x123456}))
            native.send_request(bytes((43, 0, 1, 0)))
            assert isinstance(native.recv_response(timeout=5.0), X11Reply)

            swapped.send_request(FreeGCRequest(gc=gc))
            swapped.send_request(bytes((43, 0, 0, 1)))
            assert isinstance(swapped.recv_response(timeout=5.0), X11Reply)

            native.send_request(ChangeGCRequest(gc=gc, values={0x0004: 0x654321}))
            native.send_request(bytes((43, 0, 1, 0)))
            response = native.recv_response(timeout=5.0)
            assert isinstance(response, X11Error) and response.error_code == 13, (
                f"FreeGC did not remove the GC: {response}"
            )
            assert xvfb.is_alive, "Server crashed"
        finally:
            if swapped:
                swapped.close()
            native.close()


class TestPanoramiXChangeCopyGC:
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
    def test_change_copy_gc_swapped(self, xvfb):
        native = RawX11Connection(xvfb.display_num)
        swapped = None
        try:
            if not native.query_extension(Extension.XINERAMA):
                pytest.skip("XINERAMA extension not available")

            window = native.alloc_id()
            native.send_request(
                CreateWindowRequest(
                    wid=window,
                    parent=native.root_window,
                    x=10,
                    y=10,
                    width=100,
                    height=100,
                    depth=native.root_depth,
                )
            )
            native.send_request(MapWindowRequest(window=window))

            pixmap = native.alloc_id()
            native.send_request(
                CreatePixmapRequest(
                    pid=pixmap,
                    drawable=native.root_window,
                    depth=1,
                    width=16,
                    height=16,
                )
            )
            mask_gc = native.alloc_id()
            native.send_request(
                CreateGCRequest(
                    cid=mask_gc,
                    drawable=pixmap,
                    values={0x0004: 1},
                )
            )

            def fill_rectangle(drawable, gc, x, y, width, height):
                request = struct.pack(
                    f"{native._byte_order}BBHIIhhHH",
                    70,
                    0,
                    5,
                    drawable,
                    gc,
                    x,
                    y,
                    width,
                    height,
                )
                native.send_request(request)

            fill_rectangle(pixmap, mask_gc, 0, 0, 16, 16)

            src_gc = native.alloc_id()
            dst_gc = native.alloc_id()
            native.send_request(CreateGCRequest(cid=src_gc, drawable=window))
            native.send_request(CreateGCRequest(cid=dst_gc, drawable=window))
            native.send_request(bytes((43, 0, 1, 0)))
            assert isinstance(native.recv_response(timeout=5.0), X11Reply)

            swapped = RawX11Connection(xvfb.display_num, swapped=True)
            swapped.send_request(
                ChangeGCRequest(
                    gc=src_gc,
                    values={0x0004: 0x00FF0000, 0x00080000: pixmap},
                )
            )
            swapped.send_request(bytes((43, 0, 0, 1)))
            assert isinstance(swapped.recv_response(timeout=5.0), X11Reply)

            swapped.send_request(
                CopyGCRequest(src_gc=src_gc, dst_gc=dst_gc, mask=0x00080004)
            )
            swapped.send_request(bytes((43, 0, 0, 1)))
            assert isinstance(swapped.recv_response(timeout=5.0), X11Reply)

            fill_rectangle(window, dst_gc, 0, 0, 10, 10)
            fill_rectangle(window, dst_gc, 20, 0, 10, 10)
            native.send_request(bytes((43, 0, 1, 0)))
            assert isinstance(native.recv_response(timeout=5.0), X11Reply)

            def pixel_at(x, y):
                native.send_request(
                    struct.pack(
                        f"{native._byte_order}BBHIhhHHI",
                        73,
                        2,
                        5,
                        window,
                        x,
                        y,
                        1,
                        1,
                        0xFFFFFFFF,
                    )
                )
                reply = native.recv_response(timeout=5.0)
                assert isinstance(reply, X11Reply), f"GetImage failed: {reply}"
                return int.from_bytes(
                    reply.data[32:36],
                    byteorder="little" if native._byte_order == "<" else "big",
                )

            assert pixel_at(0, 0) == 0x00FF0000
            assert pixel_at(20, 0) == 0
            assert xvfb.is_alive, "Server crashed"
        finally:
            if swapped:
                swapped.close()
            native.close()


class TestPanoramiXSetDashesAndClipRectangles:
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
    def test_set_dashes_and_clip_rectangles_swapped(self, xvfb):
        native = RawX11Connection(xvfb.display_num)
        swapped = None
        try:
            ext = native.query_extension(Extension.XINERAMA)
            if not ext:
                pytest.skip("XINERAMA extension not available")

            gc = native.alloc_id()
            native.send_request(
                CreateGCRequest(cid=gc, drawable=native.root_window)
            )
            native.send_request(bytes((43, 0, 1, 0)))
            assert isinstance(native.recv_response(timeout=5.0), X11Reply)

            swapped = RawX11Connection(xvfb.display_num, swapped=True)
            swapped.send_request(
                SetDashesRequest(gc=gc, dash_offset=1, dashes=bytes((4, 3, 2, 1)))
            )
            swapped.send_request(bytes((43, 0, 0, 1)))
            assert isinstance(swapped.recv_response(timeout=5.0), X11Reply)

            swapped.send_request(
                SetClipRectanglesRequest(
                    gc=gc,
                    x_origin=2,
                    y_origin=3,
                    ordering=0,
                    rectangles=[(0, 0, 20, 20), (10, 10, 5, 5)],
                )
            )
            swapped.send_request(bytes((43, 0, 0, 1)))
            assert isinstance(swapped.recv_response(timeout=5.0), X11Reply)
            assert xvfb.is_alive, "Server crashed"
        finally:
            if swapped:
                swapped.close()
            native.close()

class TestPanoramiXGeometryAndCirculate:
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
    def test_geometry_translate_and_circulate_swapped(self, xvfb):
        native = RawX11Connection(xvfb.display_num)
        swapped = None
        try:
            ext = native.query_extension(Extension.XINERAMA)
            if not ext:
                pytest.skip("XINERAMA extension not available")

            parent = native.alloc_id()
            child = native.alloc_id()
            native.send_request(
                CreateWindowRequest(
                    wid=parent,
                    parent=native.root_window,
                    x=10,
                    y=20,
                    width=200,
                    height=200,
                    depth=native.root_depth,
                    value_mask=0x0200,
                )
            )
            native.send_request(
                CreateWindowRequest(
                    wid=child,
                    parent=parent,
                    x=5,
                    y=5,
                    width=50,
                    height=50,
                    depth=native.root_depth,
                    value_mask=0x0200,
                )
            )
            native.send_request(MapWindowRequest(window=parent))
            native.send_request(MapWindowRequest(window=child))
            native.send_request(bytes((43, 0, 1, 0)))
            assert isinstance(native.recv_response(timeout=5.0), X11Reply)

            swapped = RawX11Connection(xvfb.display_num, swapped=True)
            swapped.send_request(GetGeometryRequest(drawable=parent))
            geometry = swapped.recv_response(timeout=5.0)
            assert isinstance(geometry, X11Reply)
            _, x, y, width, height, _ = struct.unpack_from(
                ">IhhHHH", geometry.data, 8
            )
            assert (x, y, width, height) == (10, 20, 200, 200)

            swapped.send_request(
                TranslateCoordsRequest(
                    src_window=native.root_window,
                    dst_window=parent,
                    src_x=20,
                    src_y=30,
                )
            )
            translated = swapped.recv_response(timeout=5.0)
            assert isinstance(translated, X11Reply)
            translated_child, dst_x, dst_y = struct.unpack_from(
                ">Ihh", translated.data, 8
            )
            assert (translated_child, dst_x, dst_y) == (child, 10, 10)

            swapped.send_request(CirculateWindowRequest(window=parent, direction=0))
            swapped.send_request(bytes((43, 0, 0, 1)))
            assert isinstance(swapped.recv_response(timeout=5.0), X11Reply)
            assert xvfb.is_alive, "Server crashed"
        finally:
            if swapped:
                swapped.close()
            native.close()


class TestPanoramiXColorRequests:
    @pytest.fixture
    def xserver_args(self):
        return [
            "-screen", "0", "640x480x8",
            "-screen", "1", "640x480x8",
            "-cc", "3",
            "+xinerama",
            "+byteswappedclients",
        ]

    def test_colormap_color_requests_native_and_swapped(self, xvfb):
        def sync(client):
            client.send_request(struct.pack(
                f"{client._byte_order}BBH", 43, 0, 1
            ))
            responses = [client.recv_response(timeout=5.0)]
            responses.extend(client.flush_responses(timeout=0.1))
            assert any(isinstance(response, X11Reply) for response in responses)
            return [
                response for response in responses
                if isinstance(response, X11Error)
            ]

        def reply(client, request, name):
            client.send_request(request)
            response = client.recv_response(timeout=5.0)
            assert isinstance(response, X11Reply), (
                f"{name} failed: {response}"
            )
            return response.data

        def sync_after(client, request):
            client.send_request(request)
            return sync(client)

        for swapped in (False, True):
            conn = RawX11Connection(xvfb.display_num, swapped=swapped)
            native = None
            try:
                if not conn.query_extension(Extension.XINERAMA):
                    pytest.skip("XINERAMA extension not available")

                order = conn._byte_order
                cmap = conn.alloc_id()
                conn.send_request(struct.pack(
                    f"{order}BBHIII", 78, 0, 4, cmap,
                    conn.root_window, conn.root_visual
                ))
                assert not sync(conn), "CreateColormap failed"

                color_reply = reply(conn, struct.pack(
                    f"{order}BBHIHHH2x", 84, 0, 4, cmap,
                    0x1234, 0x5678, 0x9abc
                ), "AllocColor")
                color_pixel = struct.unpack_from(f"{order}I", color_reply, 16)[0]

                name = b"red"
                padded_name = name + bytes((-len(name)) % 4)
                named_reply = reply(conn, struct.pack(
                    f"{order}BBHIHH", 85, 0, 3 + len(padded_name) // 4,
                    cmap, len(name), 0
                ) + padded_name, "AllocNamedColor")
                named_pixel = struct.unpack_from(f"{order}I", named_reply, 8)[0]

                cells_reply = reply(conn, struct.pack(
                    f"{order}BBHIHH", 86, 0, 3, cmap, 1, 0
                ), "AllocColorCells")
                assert struct.unpack_from(f"{order}H", cells_reply, 8)[0] == 1
                cell_pixel = struct.unpack_from(f"{order}I", cells_reply, 32)[0]

                planes_reply = reply(conn, struct.pack(
                    f"{order}BBHIHHHH", 87, 0, 4, cmap, 1, 1, 1, 1
                ), "AllocColorPlanes")
                assert struct.unpack_from(f"{order}H", planes_reply, 8)[0] == 1
                plane_pixel = struct.unpack_from(f"{order}I", planes_reply, 32)[0]
                plane_mask = (
                    struct.unpack_from(f"{order}I", planes_reply, 12)[0]
                    | struct.unpack_from(f"{order}I", planes_reply, 16)[0]
                    | struct.unpack_from(f"{order}I", planes_reply, 20)[0]
                )

                item = struct.pack(
                    f"{order}IHHHBB", cell_pixel, 0xffff, 0x8000, 0x4000, 7, 0
                )
                assert not sync_after(conn, struct.pack(
                    f"{order}BBHI", 89, 0, 5, cmap
                ) + item), "StoreColors failed"

                assert not sync_after(conn, struct.pack(
                    f"{order}BBHIIH2x", 90, 7, 5, cmap, cell_pixel, len(name)
                ) + padded_name), "StoreNamedColor failed"

                assert not sync_after(conn, struct.pack(
                    f"{order}BBHII", 88, 0, 4, cmap, plane_mask
                ) + struct.pack(f"{order}I", plane_pixel)), "FreeColors (planes) failed"

                pixels = [color_pixel, named_pixel, cell_pixel]
                assert not sync_after(conn, struct.pack(
                    f"{order}BBHII", 88, 0, 3 + len(pixels), cmap, 0
                ) + struct.pack(f"{order}{len(pixels)}I", *pixels)), "FreeColors failed"

                target = conn
                if swapped:
                    native = RawX11Connection(xvfb.display_num)
                    target = native
                target.send_request(struct.pack(
                    f"{target._byte_order}BBHI", 79, 0, 2, cmap
                ))
                assert not sync(target), "FreeColormap failed"
            finally:
                if native:
                    native.close()
                conn.close()

        assert xvfb.is_alive, "Server crashed"



class TestPanoramiXSwappedPrimitiveRequests:
    @pytest.fixture
    def xserver_args(self):
        return [
            "-screen", "0", "640x480x24",
            "-screen", "1", "640x480x24",
            "+xinerama",
            "+byteswappedclients",
        ]

    @pytest.mark.swapped_client
    def test_swapped_primitive_requests(self, xvfb):
        native = RawX11Connection(xvfb.display_num)
        swapped = None
        try:
            if not native.query_extension(Extension.XINERAMA):
                pytest.skip("XINERAMA extension not available")

            swapped = RawX11Connection(xvfb.display_num, swapped=True)
            order = swapped._byte_order

            def sync(client, name):
                client.send_request(
                    struct.pack(f"{client._byte_order}BBH", 43, 0, 1)
                )
                response = client.recv_response(timeout=5.0)
                assert isinstance(response, X11Reply), (
                    f"{name} failed: {response}"
                )

            window = swapped.alloc_id()
            swapped.send_request(CreateWindowRequest(
                wid=window,
                parent=swapped.root_window,
                x=10,
                y=10,
                width=200,
                height=60,
                depth=swapped.root_depth,
            ))
            sync(swapped, "CreateWindow")
            swapped.send_request(MapWindowRequest(window=window))

            gc = swapped.alloc_id()
            swapped.send_request(CreateGCRequest(
                cid=gc,
                drawable=window,
                values={1 << 2: 0x00FF0000},
            ))
            sync(swapped, "MapWindow/CreateGC")

            requests = [
                (66, 0, "IIhhhh", (window, gc, 5, 5, 25, 5), "PolySegment"),
                (67, 0, "IIhhhh", (window, gc, 35, 5, 20, 20), "PolyRectangle"),
                (68, 0, "IIhhhhhh",
                 (window, gc, 65, 5, 20, 20, 0, 23040), "PolyArc"),
                (69, 0, "II BBH hhhhhh",
                 (window, gc, 0, 0, 0, 100, 5, 120, 5, 110, 25), "FillPoly"),
                (71, 0, "IIhhhhhh",
                 (window, gc, 135, 5, 20, 20, 0, 23040), "PolyFillArc"),
            ]
            for opcode, second, fmt, values, name in requests:
                body = struct.pack(f"{order}{fmt}", *values)
                request = struct.pack(
                    f"{order}BBH", opcode, second, (4 + len(body)) // 4
                ) + body
                swapped.send_request(request)
                sync(swapped, name)

            def pixel_at(x, y):
                native.send_request(GetImageRequest(drawable=window, x=x, y=y))
                response = native.recv_response(timeout=5.0)
                assert isinstance(response, X11Reply), (
                    f"GetImage({x}, {y}) failed: {response}"
                )
                return int.from_bytes(
                    response.data[32:36],
                    byteorder="little" if native._byte_order == "<" else "big",
                )

            assert pixel_at(15, 5) == 0x00FF0000
            assert pixel_at(35, 5) == 0x00FF0000
            def has_drawn_pixel(x, y, width, height):
                native.send_request(GetImageRequest(
                    drawable=window, x=x, y=y, width=width, height=height
                ))
                response = native.recv_response(timeout=5.0)
                assert isinstance(response, X11Reply), (
                    f"GetImage({x}, {y}, {width}, {height}) failed: {response}"
                )
                return any(response.data[32:])

            assert has_drawn_pixel(65, 5, 20, 20), "PolyArc drew no pixels"
            assert pixel_at(110, 10) == 0x00FF0000
            assert pixel_at(145, 15) == 0x00FF0000
            assert xvfb.is_alive, "Server crashed"
        finally:
            if swapped:
                swapped.close()
            native.close()


    @pytest.mark.swapped_client
    def test_poly_point_and_poly_line_on_second_screen(self, xvfb):
        native = RawX11Connection(xvfb.display_num)
        swapped = None
        try:
            if not native.query_extension(Extension.XINERAMA):
                pytest.skip("XINERAMA extension not available")

            gc = native.alloc_id()
            native.send_request(CreateGCRequest(
                cid=gc,
                drawable=native.root_window,
                values={1 << 2: 0x00FF0000, 1 << 16: 0},
            ))
            native.send_request(
                struct.pack(f"{native._byte_order}BBH", 43, 0, 1)
            )
            response = native.recv_response(timeout=5.0)
            assert isinstance(response, X11Reply), (
                f"CreateGC failed: {response}"
            )

            swapped = RawX11Connection(xvfb.display_num, swapped=True)
            order = swapped._byte_order
            requests = [
                (
                    struct.pack(
                        f"{order}BBHIIhh",
                        64, 0, 4, swapped.root_window, gc, 40, 20,
                    ),
                    "PolyPoint",
                ),
                (
                    struct.pack(
                        f"{order}BBHIIhhhh",
                        65, 0, 5, swapped.root_window, gc, 40, 60, 60, 60,
                    ),
                    "PolyLine",
                ),
            ]
            for request, name in requests:
                swapped.send_request(request)
                swapped.send_request(
                    struct.pack(f"{order}BBH", 43, 0, 1)
                )
                response = swapped.recv_response(timeout=5.0)
                assert isinstance(response, X11Reply), (
                    f"{name} failed for swapped client: {response}"
                )

            # The screens overlap at (0, 0); GetImage reads screen 1 here.
            def pixel_at(x, y):
                native.send_request(GetImageRequest(
                    drawable=native.root_window,
                    x=x,
                    y=y,
                ))
                response = native.recv_response(timeout=5.0)
                assert isinstance(response, X11Reply), (
                    f"GetImage({x}, {y}) failed: {response}"
                )
                return int.from_bytes(
                    response.data[32:36],
                    byteorder="little" if native._byte_order == "<" else "big",
                )

            assert pixel_at(40, 20) == 0x00FF0000
            assert pixel_at(40, 60) == 0x00FF0000
            assert pixel_at(50, 60) == 0x00FF0000
            assert pixel_at(70, 60) == 0
            assert xvfb.is_alive, "Server crashed"
        finally:
            if swapped:
                swapped.close()
            native.close()

    def test_poly_point_line_resource_errors_precede_bad_coord_mode(
        self, xvfb
    ):
        for swapped in (False, True):
            conn = RawX11Connection(xvfb.display_num, swapped=swapped)
            try:
                if not conn.query_extension(Extension.XINERAMA):
                    pytest.skip("XINERAMA extension not available")

                order = conn._byte_order

                def errors_after(request):
                    conn.send_request(request)
                    conn.send_request(
                        struct.pack(f"{order}BBH", 43, 0, 1)
                    )
                    errors = []
                    while True:
                        response = conn.recv_response(timeout=5.0)
                        if isinstance(response, X11Error):
                            errors.append(response)
                        elif isinstance(response, X11Reply):
                            return errors
                        else:
                            raise AssertionError(
                                f"Unexpected response: {response}"
                            )

                gc = conn.alloc_id()
                assert not errors_after(CreateGCRequest(
                    cid=gc,
                    drawable=conn.root_window,
                    values={1 << 2: 0x00FF0000, 1 << 16: 0},
                ))

                for opcode, name in ((64, "PolyPoint"), (65, "PolyLine")):
                    invalid_drawable = conn.alloc_id()
                    invalid_gc = conn.alloc_id()
                    cases = (
                        (invalid_drawable, invalid_gc, BadDrawable),
                        (conn.root_window, invalid_gc, BadGC),
                        (conn.root_window, gc, BadValue),
                    )
                    for drawable, request_gc, expected in cases:
                        request = struct.pack(
                            f"{order}BBHII",
                            opcode, 0xFF, 3, drawable, request_gc,
                        )
                        errors = errors_after(request)
                        assert errors and errors[0].error_code == expected, (
                            f"{name} returned {errors} for swapped={swapped}; "
                            f"expected error {expected}"
                        )
            finally:
                conn.close()

        assert xvfb.is_alive, "Server crashed"


class TestPanoramiXSwappedImageRequests:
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
    def test_put_and_get_image_swapped(self, xvfb):
        native = RawX11Connection(xvfb.display_num)
        swapped = None
        try:
            if not native.query_extension(Extension.XINERAMA):
                pytest.skip("XINERAMA extension not available")

            swapped = RawX11Connection(xvfb.display_num, swapped=True)
            gc = swapped.alloc_id()
            swapped.send_request(CreateGCRequest(
                cid=gc,
                drawable=swapped.root_window,
                values={},
            ))
            swapped.send_request(struct.pack(f"{swapped._byte_order}BBH", 43, 0, 1))
            response = swapped.recv_response(timeout=5.0)
            assert isinstance(response, X11Reply), (
                f"CreateGC failed for swapped client: {response}"
            )

            swapped.send_request(PutImageRequest(
                drawable=swapped.root_window,
                gc=gc,
                width=1,
                height=1,
                dst_x=20,
                dst_y=20,
                data=b"\xff\x00\x00\x00",
            ))
            swapped.send_request(struct.pack(f"{swapped._byte_order}BBH", 43, 0, 1))
            response = swapped.recv_response(timeout=5.0)
            assert isinstance(response, X11Reply), (
                f"PutImage failed for swapped client: {response}"
            )

            for conn in (native, swapped):
                conn.send_request(GetImageRequest(
                    drawable=conn.root_window,
                    x=20,
                    y=20,
                ))
                response = conn.recv_response(timeout=5.0)
                client_type = "swapped" if conn is swapped else "native"
                assert isinstance(response, X11Reply), (
                    f"GetImage failed for {client_type} client: {response}"
                )
                assert any(response.data[32:36]), (
                    "PutImage pixel not visible on the overlapping second screen"
                )

            pixmap = swapped.alloc_id()
            swapped.send_request(CreatePixmapRequest(
                pid=pixmap,
                drawable=swapped.root_window,
                depth=swapped.root_depth,
                width=8,
                height=8,
            ))
            swapped.send_request(struct.pack(f"{swapped._byte_order}BBH", 43, 0, 1))
            response = swapped.recv_response(timeout=5.0)
            assert isinstance(response, X11Reply), (
                f"CreatePixmap failed for swapped client: {response}"
            )
            swapped.send_request(GetImageRequest(
                drawable=pixmap,
                x=0,
                y=0,
            ))
            response = swapped.recv_response(timeout=5.0)
            assert isinstance(response, X11Reply), (
                f"GetImage on pixmap failed for swapped client: {response}"
            )
            assert xvfb.is_alive, "Server crashed"
        finally:
            if swapped:
                swapped.close()
            native.close()

class TestPanoramiXSwappedTextRequests:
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
    def test_poly_and_image_text_swapped(self, xvfb):
        native = RawX11Connection(xvfb.display_num)
        swapped = None
        try:
            if not native.query_extension(Extension.XINERAMA):
                pytest.skip("XINERAMA extension not available")

            swapped = RawX11Connection(xvfb.display_num, swapped=True)
            font = swapped.alloc_id()
            swapped.send_request(OpenFontRequest(fid=font, name="fixed"))
            swapped.send_request(struct.pack(f"{swapped._byte_order}BBH", 43, 0, 1))
            response = swapped.recv_response(timeout=5.0)
            assert isinstance(response, X11Reply), (
                f"OpenFont failed for swapped client: {response}"
            )

            gc = swapped.alloc_id()
            swapped.send_request(CreateGCRequest(
                cid=gc,
                drawable=swapped.root_window,
                values={
                    CreateGCRequest.GCForeground: 0xFFFFFF,
                    CreateGCRequest.GCBackground: 0,
                    CreateGCRequest.GCFont: font,
                },
            ))
            swapped.send_request(struct.pack(f"{swapped._byte_order}BBH", 43, 0, 1))
            response = swapped.recv_response(timeout=5.0)
            assert isinstance(response, X11Reply), (
                f"CreateGC failed for swapped client: {response}"
            )

            requests = [
                (PolyText8Request(swapped.root_window, gc, 10, 30, "A"), 10),
                (
                    PolyText16Request(
                        swapped.root_window, gc, 10, 60, b"\x00B"
                    ),
                    40,
                ),
                (ImageText8Request(swapped.root_window, gc, 10, 90, "C"), 70),
                (
                    ImageText16Request(
                        swapped.root_window, gc, 10, 120, b"\x00D"
                    ),
                    100,
                ),
            ]
            for request, image_y in requests:
                swapped.send_request(request)
                swapped.send_request(struct.pack(f"{swapped._byte_order}BBH", 43, 0, 1))
                response = swapped.recv_response(timeout=5.0)
                assert isinstance(response, X11Reply), (
                    f"{type(request).__name__} failed for swapped client: "
                    f"{response}"
                )

                native.send_request(GetImageRequest(
                    drawable=native.root_window,
                    x=0,
                    y=image_y,
                    width=100,
                    height=25,
                ))
                response = native.recv_response(timeout=5.0)
                assert isinstance(response, X11Reply), (
                    f"GetImage after {type(request).__name__} failed: "
                    f"{response}"
                )
                assert any(response.data[32:]), (
                    f"{type(request).__name__} did not draw visible pixels"
                )

            assert xvfb.is_alive, "Server crashed"
        finally:
            if swapped:
                swapped.close()
            native.close()

    @pytest.mark.parametrize("opcode,name", [
        (66, "PolySegment"),
        (67, "PolyRectangle"),
        (68, "PolyArc"),
        (71, "PolyFillArc"),
    ])
    def test_malformed_primitive_preserves_bad_gc_precedence(
        self, xvfb, opcode, name
    ):
        for swapped in (False, True):
            conn = RawX11Connection(xvfb.display_num, swapped=swapped)
            try:
                window = conn.alloc_id()
                conn.send_request(CreateWindowRequest(
                    wid=window,
                    parent=conn.root_window,
                    x=10,
                    y=10,
                    width=100,
                    height=60,
                    depth=conn.root_depth,
                ))
                conn.send_request(struct.pack(f"{conn._byte_order}BBH", 43, 0, 1))
                response = conn.recv_response(timeout=5.0)
                assert isinstance(response, X11Reply), (
                    f"CreateWindow failed for swapped={swapped}: {response}"
                )

                invalid_gc = conn.alloc_id()
                body = struct.pack(
                    f"{conn._byte_order}II", window, invalid_gc
                ) + b"\0" * 4
                request = struct.pack(
                    f"{conn._byte_order}BBH", opcode, 0, 4
                ) + body
                conn.send_request(request)
                conn.send_request(struct.pack(f"{conn._byte_order}BBH", 43, 0, 1))

                errors = []
                while True:
                    response = conn.recv_response(timeout=5.0)
                    if isinstance(response, X11Error):
                        errors.append(response)
                    elif isinstance(response, X11Reply):
                        break
                    else:
                        raise AssertionError(
                            f"Unexpected response for {name}: {response}"
                        )

                assert errors and errors[0].error_code == BadGC, (
                    f"{name} returned {errors} for swapped={swapped}; "
                    f"expected BadGC before BadLength"
                )
            finally:
                conn.close()

        assert xvfb.is_alive, "Server crashed"

    def test_store_colors_bad_colormap_precedes_bad_length(self, xvfb):
        for swapped in (False, True):
            conn = RawX11Connection(xvfb.display_num, swapped=swapped)
            try:
                invalid_cmap = conn.alloc_id()
                conn.send_request(
                    struct.pack(
                        f"{conn._byte_order}BBHI",
                        89, 0, 3, invalid_cmap,
                    ) + b"\0" * 4
                )
                conn.send_request(
                    struct.pack(f"{conn._byte_order}BBH", 43, 0, 1)
                )

                errors = []
                while True:
                    response = conn.recv_response(timeout=5.0)
                    if isinstance(response, X11Error):
                        errors.append(response)
                    elif isinstance(response, X11Reply):
                        break
                    else:
                        raise AssertionError(f"Unexpected response: {response}")

                assert errors and errors[0].error_code == BadColor, (
                    f"swapped={swapped}: got {errors}, expected BadColor "
                    "before malformed StoreColors payload is checked"
                )
            finally:
                conn.close()

        assert xvfb.is_alive, "Server crashed"
