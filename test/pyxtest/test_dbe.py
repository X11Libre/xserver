# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
#
# Tests for DBE client-visible screen enumeration.

import pytest

from proto import dbe, xinerama
from xclient import Extension, X11Reply


class TestDbeGetVisualInfo:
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
        ]

    def test_empty_screen_list_uses_client_screen_view(self, xserver, xclient):
        dbe_ext = xclient.query_extension(Extension.DBE)
        if not dbe_ext:
            pytest.skip("DBE extension not available")

        xinerama_ext = xclient.query_extension(Extension.XINERAMA)
        if not xinerama_ext:
            pytest.skip("XINERAMA extension not available")

        xclient.send_request(
            xinerama.IsActiveRequest(opcode=xinerama_ext.opcode)
        )
        active = xclient.recv_response(timeout=5.0)
        assert isinstance(active, X11Reply)
        if active.data[8] != 1:
            pytest.skip("XINERAMA is not active")

        xclient.send_request(dbe.QueryVersionRequest(opcode=dbe_ext.opcode))
        version = xclient.recv_response(timeout=5.0)
        assert isinstance(version, X11Reply)

        xclient.send_request(dbe.GetVisualInfoRequest(opcode=dbe_ext.opcode))
        reply = xclient.recv_response(timeout=5.0)
        assert isinstance(reply, X11Reply)

        visual_info = dbe.GetVisualInfoReply.from_reply(reply.data)
        assert len(visual_info.visual_counts) == 1
        assert xserver.is_alive, "Server crashed"
