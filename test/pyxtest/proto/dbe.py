# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
#
# DBE extension protocol request builders and reply parser.

import struct
from dataclasses import dataclass


DBEQueryVersion = 0
DBEGetVisualInfo = 6


@dataclass
class QueryVersionRequest:
    """DBEQueryVersion request."""

    opcode: int
    major: int = 1
    minor: int = 0

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBHBBH",
            self.opcode,
            DBEQueryVersion,
            2,
            self.major,
            self.minor,
            0,
        )


@dataclass
class GetVisualInfoRequest:
    """DBEGetVisualInfo request."""

    opcode: int
    drawables: tuple[int, ...] = ()

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBHI",
            self.opcode,
            DBEGetVisualInfo,
            2 + len(self.drawables),
            len(self.drawables),
        ) + b"".join(
            struct.pack(f"{byte_order}I", drawable)
            for drawable in self.drawables
        )


@dataclass
class GetVisualInfoReply:
    """Parsed DBEGetVisualInfo reply."""

    visual_counts: list[int]

    @classmethod
    def from_reply(
        cls, data: bytes, byte_order: str = "<"
    ) -> "GetVisualInfoReply":
        if len(data) < 32:
            raise ValueError("truncated DBEGetVisualInfo reply")

        reply_length = struct.unpack_from(f"{byte_order}I", data, 4)[0]
        if len(data) < 32 + reply_length * 4:
            raise ValueError("truncated DBEGetVisualInfo payload")

        num_screens = struct.unpack_from(f"{byte_order}I", data, 8)[0]
        visual_counts = []
        offset = 32

        for _ in range(num_screens):
            if offset + 4 > len(data):
                raise ValueError("truncated DBE screen visual info")
            count = struct.unpack_from(f"{byte_order}I", data, offset)[0]
            offset += 4 + count * 8
            if offset > len(data):
                raise ValueError("truncated DBE visual info list")
            visual_counts.append(count)

        return cls(visual_counts=visual_counts)
