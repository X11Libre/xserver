# SPDX-License-Identifier: MIT
#
# XVideo extension protocol request builders.

import struct
from dataclasses import dataclass

# Xv minor opcodes (Xvproto.h)
XvQueryAdaptors = 1
XvQueryImageAttributes = 17
XvShmPutImage = 19

# Adaptor type bits (Xv.h)
XvInputMask = 1 << 0
XvImageMask = 1 << 4

# FourCC used by glamor Xv
FOURCC_NV12 = 0x3231564E

# Dimensions that overflow the signed 32-bit NV12 size calculation.
OVERFLOW_WIDTH = 43690
OVERFLOW_HEIGHT = 65534


@dataclass
class QueryAdaptorsRequest:
    """XvQueryAdaptors request."""

    opcode: int
    window: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBH I",
            self.opcode,
            XvQueryAdaptors,
            2,
            self.window,
        )


@dataclass
class QueryImageAttributesRequest:
    """XvQueryImageAttributes request."""

    opcode: int
    port: int
    id: int
    width: int
    height: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBH II HH",
            self.opcode,
            XvQueryImageAttributes,
            4,
            self.port,
            self.id,
            self.width,
            self.height,
        )


@dataclass
class ShmPutImageRequest:
    """XvShmPutImage request (52 bytes / 13 words)."""

    opcode: int
    port: int
    drawable: int
    gc: int
    shmseg: int
    id: int
    offset: int = 0
    src_x: int = 0
    src_y: int = 0
    src_w: int = 1
    src_h: int = 1
    drw_x: int = 0
    drw_y: int = 0
    drw_w: int = 1
    drw_h: int = 1
    width: int = 1
    height: int = 1
    send_event: bool = False

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBH IIIIII hhHHhhHHHH BBxx",
            self.opcode,
            XvShmPutImage,
            13,
            self.port,
            self.drawable,
            self.gc,
            self.shmseg,
            self.id,
            self.offset,
            self.src_x,
            self.src_y,
            self.src_w,
            self.src_h,
            self.drw_x,
            self.drw_y,
            self.drw_w,
            self.drw_h,
            self.width,
            self.height,
            1 if self.send_event else 0,
            0,
        )
