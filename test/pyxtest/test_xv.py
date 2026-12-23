# SPDX-License-Identifier: MIT
#
# Security tests for XVideo extension vulnerabilities.

import ctypes
import struct

import pytest
from proto import shm, x11, xv
from xclient import BadAccess, BadValue, Extension, X11Error, X11Reply


# SysV IPC constants
IPC_CREAT = 0o1000
IPC_PRIVATE = 0
IPC_RMID = 0


@pytest.fixture
def xv_nv12_port(xclient):
    """Return an image-capable Xv port whose NV12 size calculation overflows."""
    ext = xclient.query_extension(Extension.XVIDEO)
    if not ext:
        pytest.skip("XVideo extension not available")

    xclient.send_request(
        xv.QueryAdaptorsRequest(opcode=ext.opcode, window=xclient.root_window)
    )
    resp = xclient.recv_response(timeout=5.0)
    if not isinstance(resp, X11Reply):
        pytest.skip("XvQueryAdaptors failed")

    bo = xclient._byte_order
    num_adaptors = struct.unpack_from(f"{bo}H", resp.data, 8)[0]
    body = resp.data[32:]
    offset = 0

    for _ in range(num_adaptors):
        if offset + 12 > len(body):
            break
        base_id, name_size, num_ports, num_formats, atype, _ = struct.unpack_from(
            f"{bo}IHHHBB", body, offset
        )
        offset += 12 + ((name_size + 3) & ~3) + num_formats * 8
        if offset > len(body):
            break
        if not (atype & xv.XvInputMask and atype & xv.XvImageMask):
            continue

        for port in range(base_id, base_id + num_ports):
            xclient.send_request(
                xv.QueryImageAttributesRequest(
                    opcode=ext.opcode,
                    port=port,
                    id=xv.FOURCC_NV12,
                    width=2,
                    height=2,
                )
            )
            image = xclient.recv_response(timeout=5.0)
            if not isinstance(image, X11Reply):
                continue

            xclient.send_request(
                xv.QueryImageAttributesRequest(
                    opcode=ext.opcode,
                    port=port,
                    id=xv.FOURCC_NV12,
                    width=xv.OVERFLOW_WIDTH,
                    height=xv.OVERFLOW_HEIGHT,
                )
            )
            overflow = xclient.recv_response(timeout=5.0)
            if isinstance(overflow, X11Error) and overflow.error_code == BadValue:
                return ext.opcode, port

    pytest.skip("No Xv NV12 port with the expected overflow behavior found")


class TestXvShmPutImage:
    def test_offset_wrap(self, xserver, xclient, xv_nv12_port):
        """
        A negative image size plus a crafted offset bypassed the SHM bounds
        check when signed and unsigned arithmetic were mixed.  The request
        must now be rejected before the shared-memory address is used.
        """
        opcode, port = xv_nv12_port
        wid = xclient.create_window(width=64, height=64)
        gcid = xclient.alloc_id()
        xclient.send_request(x11.CreateGCRequest(cid=gcid, drawable=wid))
        xclient.flush_responses(timeout=0.2)

        shm_ext = xclient.query_extension(Extension.MIT_SHM)
        if not shm_ext:
            pytest.skip("MIT-SHM extension not available")

        libc = ctypes.CDLL(None, use_errno=True)
        try:
            shmget = libc.shmget
            shmctl = libc.shmctl
        except AttributeError:
            pytest.skip("SysV shared memory is not available in libc")

        shmget.argtypes = [ctypes.c_int, ctypes.c_size_t, ctypes.c_int]
        shmget.restype = ctypes.c_int
        shmctl.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_void_p]
        shmctl.restype = ctypes.c_int

        shmid = shmget(IPC_PRIVATE, 4096, IPC_CREAT | 0o600)
        if shmid < 0:
            pytest.skip(f"SysV shared memory unavailable (errno {ctypes.get_errno()})")

        shmseg = xclient.alloc_id()
        attached = False
        try:
            xclient.send_request(
                shm.AttachRequest(
                    opcode=shm_ext.opcode,
                    shmseg=shmseg,
                    shmid=shmid,
                )
            )
            xclient.send_request(shm.QueryVersionRequest(opcode=shm_ext.opcode))
            attach_reply = xclient.recv_response(timeout=5.0)
            if isinstance(attach_reply, X11Error):
                pytest.skip(f"ShmAttach failed: {attach_reply}")
            assert isinstance(attach_reply, X11Reply), (
                f"Expected ShmQueryVersion reply after ShmAttach, got {attach_reply}"
            )
            attached = True

            xclient.send_request(
                xv.ShmPutImageRequest(
                    opcode=opcode,
                    port=port,
                    drawable=wid,
                    gc=gcid,
                    shmseg=shmseg,
                    id=xv.FOURCC_NV12,
                    offset=4,
                    width=xv.OVERFLOW_WIDTH,
                    height=xv.OVERFLOW_HEIGHT,
                )
            )
            resp = xclient.recv_response(timeout=5.0)

            assert xserver.is_alive, "Server crashed on XvShmPutImage overflow"
            assert isinstance(resp, X11Error), f"Expected BadAccess, got {resp}"
            assert resp.error_code == BadAccess, (
                f"Expected BadAccess ({BadAccess}), got {resp.error_code}"
            )
        finally:
            if attached:
                try:
                    xclient.send_request(
                        shm.DetachRequest(opcode=shm_ext.opcode, shmseg=shmseg)
                    )
                    xclient.send_request(shm.QueryVersionRequest(opcode=shm_ext.opcode))
                    xclient.recv_response(timeout=5.0)
                except OSError:
                    pass
            if shmctl(shmid, IPC_RMID, None) != 0:
                raise OSError(ctypes.get_errno(), "shmctl(IPC_RMID) failed")
