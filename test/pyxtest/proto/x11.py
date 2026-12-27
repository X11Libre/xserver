# SPDX-License-Identifier: MIT
#
# Core X11 protocol request builders

import struct
from dataclasses import dataclass, field

# Core protocol error codes (from X.h)
BadRequest = 1
BadValue = 2
BadWindow = 3
BadPixmap = 4
BadAtom = 5
BadCursor = 6
BadFont = 7
BadMatch = 8
BadDrawable = 9
BadAccess = 10
BadAlloc = 11
BadColor = 12
BadGC = 13
BadIDChoice = 14
BadName = 15
BadLength = 16
BadImplementation = 17

# Core protocol opcodes
CreateWindow = 1
ChangeWindowAttributes = 2
CreatePixmap = 53
InternAtom = 16
ListFonts = 49
OpenFont = 45
CloseFont = 46
SetFontPath = 51
GetFontPath = 52
CreateGC = 55
ChangeGC = 56
CopyGC = 57
PolyText8 = 74
PolyText16 = 75
ImageText8 = 76
ImageText16 = 77
QueryExtension = 98
ChangeKeyboardMapping = 100
ForceScreenSaverOpcode = 115


ScreenSaverReset = 0
ScreenSaverActive = 1


def _pad(data: bytes) -> bytes:
    """Pad data to a 4-byte boundary."""
    return data + b"\x00" * ((4 - len(data) % 4) % 4)


@dataclass
class CreateWindowRequest:
    """X11 CreateWindow request."""

    wid: int
    parent: int
    x: int
    y: int
    width: int
    height: int
    depth: int
    border_width: int = 0
    window_class: int = 1  # InputOutput
    visual: int = 0
    value_mask: int = 0x0800  # override-redirect
    override_redirect: int = 0

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBH II hhHHHH II I",
            CreateWindow,  # opcode
            self.depth,
            9,  # request length in 4-byte units
            self.wid,
            self.parent,
            self.x,
            self.y,
            self.width,
            self.height,
            self.border_width,
            self.window_class,
            self.visual,
            self.value_mask,
            self.override_redirect,
        )


@dataclass
class ChangeWindowAttributesRequest:
    """X11 ChangeWindowAttributes request."""

    window: int
    values: dict = field(default_factory=dict)

    def to_bytes(self, byte_order: str = "<") -> bytes:
        mask_bits = sorted(self.values.keys())
        value_mask = 0
        value_data = b""
        for bit in mask_bits:
            value_mask |= bit
            value_data += struct.pack(f"{byte_order}I", self.values[bit])

        req_len = (12 + len(value_data)) // 4
        return (
            struct.pack(
                f"{byte_order}BBHII",
                ChangeWindowAttributes,
                0,
                req_len,
                self.window,
                value_mask,
            )
            + value_data
        )


@dataclass
class CreatePixmapRequest:
    """X11 CreatePixmap request."""

    pid: int
    drawable: int
    width: int
    height: int
    depth: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBHIIHH",
            CreatePixmap,  # opcode
            self.depth,
            4,  # request length
            self.pid,
            self.drawable,
            self.width,
            self.height,
        )


@dataclass
class InternAtomRequest:
    """X11 InternAtom request."""

    name: str
    only_if_exists: bool = False

    def to_bytes(self, byte_order: str = "<") -> bytes:
        name_bytes = self.name.encode("ascii")
        padded = _pad(name_bytes)
        req_len = (8 + len(padded)) // 4
        return (
            struct.pack(
                f"{byte_order}BBHHxx",
                InternAtom,  # opcode
                1 if self.only_if_exists else 0,
                req_len,
                len(name_bytes),
            )
            + padded
        )


@dataclass
class QueryExtensionRequest:
    """X11 QueryExtension request."""

    name: str

    def to_bytes(self, byte_order: str = "<") -> bytes:
        name_bytes = self.name.encode("ascii")
        padded = _pad(name_bytes)
        req_len = (8 + len(padded)) // 4
        return (
            struct.pack(
                f"{byte_order}BBHHxx", QueryExtension, 0, req_len, len(name_bytes)
            )
            + padded
        )


@dataclass
class OpenFontRequest:
    """X11 OpenFont request.

    Wire format:
        CARD8    opcode      (45)
        CARD8    unused
        CARD16   length
        CARD32   fid
        CARD16   nbytes
        CARD16   unused
        STRING8  name        (padded to 4 bytes)
    """

    fid: int
    name: str

    def to_bytes(self, byte_order: str = "<") -> bytes:
        name_bytes = self.name.encode("ascii")
        padded = _pad(name_bytes)
        req_len = (12 + len(padded)) // 4
        return (
            struct.pack(
                f"{byte_order}BBH I Hxx",
                OpenFont,
                0,
                req_len,
                self.fid,
                len(name_bytes),
            )
            + padded
        )


@dataclass
class CloseFontRequest:
    """X11 CloseFont request."""

    fid: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBH I",
            CloseFont,
            0,
            2,
            self.fid,
        )


@dataclass
class CreateGCRequest:
    """X11 CreateGC request.

    Wire format:
        CARD8    opcode      (55)
        CARD8    unused
        CARD16   length
        CARD32   cid
        CARD32   drawable
        CARD32   value_mask
        LISTofVALUE values
    """

    cid: int
    drawable: int
    values: dict = field(default_factory=dict)

    # GC value mask bits
    GCFont = 1 << 14
    GCForeground = 1 << 2
    GCBackground = 1 << 3

    def to_bytes(self, byte_order: str = "<") -> bytes:
        # Build value list in mask order
        mask_bits = sorted(self.values.keys())
        value_mask = 0
        value_data = b""
        for bit in mask_bits:
            value_mask |= bit
            value_data += struct.pack(f"{byte_order}I", self.values[bit])

        req_len = (16 + len(value_data)) // 4
        return (
            struct.pack(
                f"{byte_order}BBH III",
                CreateGC,
                0,
                req_len,
                self.cid,
                self.drawable,
                value_mask,
            )
            + value_data
        )


@dataclass
class ImageText8Request:
    """X11 ImageText8 request.

    Wire format:
        CARD8    opcode      (76)
        CARD8    n           (string length)
        CARD16   length
        CARD32   drawable
        CARD32   gc
        INT16    x
        INT16    y
        STRING8  string      (padded to 4 bytes)
    """

    drawable: int
    gc: int
    x: int
    y: int
    string: str

    def to_bytes(self, byte_order: str = "<") -> bytes:
        string_bytes = self.string.encode("latin-1")
        padded = _pad(string_bytes)
        req_len = (16 + len(padded)) // 4
        return (
            struct.pack(
                f"{byte_order}BBH II hh",
                ImageText8,
                len(string_bytes),
                req_len,
                self.drawable,
                self.gc,
                self.x,
                self.y,
            )
            + padded
        )


@dataclass
class ImageText16Request:
    """X11 ImageText16 request (opcode 77)."""

    drawable: int
    gc: int
    x: int
    y: int
    text: bytes

    def to_bytes(self, byte_order: str = "<") -> bytes:
        if len(self.text) % 2:
            raise ValueError(
                "ImageText16 text must contain complete CHAR2B values"
            )
        n_chars = len(self.text) // 2
        if n_chars > 255:
            raise ValueError("ImageText16 text exceeds the protocol limit")
        padded = _pad(self.text)
        req_len = (16 + len(padded)) // 4
        return (
            struct.pack(
                f"{byte_order}BBH II hh",
                ImageText16,
                n_chars,
                req_len,
                self.drawable,
                self.gc,
                self.x,
                self.y,
            )
            + padded
        )


@dataclass
class ChangeKeyboardMappingRequest:
    """X11 ChangeKeyboardMapping request (opcode 100).

    Followed by keyCodes * keySymsPerKeyCode KeySym (CARD32) values.
    """

    first_keycode: int
    keysyms_per_keycode: int
    keycodes: int = 1
    keysyms: list[int] | None = None

    def to_bytes(self, byte_order: str = "<") -> bytes:
        if self.keysyms is None:
            syms = [0] * (self.keycodes * self.keysyms_per_keycode)
        else:
            syms = self.keysyms

        n_syms = len(syms)
        req_len = 2 + n_syms  # 8 bytes header = 2 words, plus 1 word per KeySym
        header = struct.pack(
            f"{byte_order}BBH BB xx",
            ChangeKeyboardMapping,
            self.keycodes,
            req_len,
            self.first_keycode,
            self.keysyms_per_keycode,
        )
        sym_data = b"".join(struct.pack(f"{byte_order}I", s) for s in syms)
        return header + sym_data


@dataclass
class ListFontsRequest:
    """X11 ListFonts request (opcode 49).

    xListFontsReq (8 bytes header):
      reqType(1) + pad(1) + length(2) + maxNames(2) + nbytes(2)
      followed by the pattern string (padded to 4-byte boundary).
    """

    pattern: str
    max_names: int = 65535

    def to_bytes(self, byte_order: str = "<") -> bytes:
        pat_bytes = self.pattern.encode("ascii")
        padded = _pad(pat_bytes)
        req_len = (8 + len(padded)) // 4
        header = struct.pack(
            f"{byte_order}BBH HH",
            ListFonts,
            0,  # pad
            req_len,
            self.max_names,
            len(pat_bytes),
        )
        return header + padded


@dataclass
class SetFontPathRequest:
    """X11 SetFontPath request (opcode 51).

    xSetFontPathReq (8 bytes header):
      reqType(1) + pad(1) + length(2) + nFonts(2) + pad(2)
      followed by LISTofSTR8 (length-prefixed strings).
    """

    paths: list[str]

    def to_bytes(self, byte_order: str = "<") -> bytes:
        # Build LISTofSTR8: each string is preceded by a 1-byte length
        payload = b""
        for p in self.paths:
            p_bytes = p.encode("ascii")
            payload += bytes([len(p_bytes)]) + p_bytes
        padded = _pad(payload)
        req_len = (8 + len(padded)) // 4
        header = struct.pack(
            f"{byte_order}BBH Hxx",
            SetFontPath,
            0,  # pad
            req_len,
            len(self.paths),
        )
        return header + padded


@dataclass
class GetFontPathRequest:
    """X11 GetFontPath request (opcode 52).

    Simple 4-byte request with no parameters.
    """

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBH",
            GetFontPath,
            0,  # pad
            1,  # length = 1 word
        )


@dataclass
class GetFontPathReply:
    """Parsed xGetFontPathReply.

    xGetFontPathReply layout:
      type(1) + pad(1) + sequenceNumber(2) + length(4)
      nPaths(2) + pad(22)
      LISTofSTR8 (each entry: length-byte + string)
    """

    paths: list[str]

    @classmethod
    def from_reply(cls, data: bytes) -> "GetFontPathReply":
        """Parse an X11Reply's raw data into a GetFontPathReply."""
        paths: list[str] = []
        if len(data) < 32:
            return cls(paths)
        n_paths = struct.unpack_from("<H", data, 8)[0]
        offset = 32
        for _ in range(n_paths):
            if offset >= len(data):
                break
            slen = data[offset]
            offset += 1
            if offset + slen > len(data):
                break
            paths.append(data[offset : offset + slen].decode("ascii", errors="replace"))
            offset += slen
        return cls(paths)


@dataclass
class PolyText8Request:
    """X11 PolyText8 request.

    Wire format:
        CARD8    opcode      (74)
        CARD8    unused
        CARD16   length
        CARD32   drawable
        CARD32   gc
        INT16    x
        INT16    y
        TEXTITEM8s           (padded to 4 bytes)

    Each TEXTITEM8: CARD8 len + INT8 delta + STRING8[len]
    """

    drawable: int
    gc: int
    x: int
    y: int
    string: str

    def to_bytes(self, byte_order: str = "<") -> bytes:
        string_bytes = self.string.encode("latin-1")
        # TEXTITEM8: len(1) + delta(1) + string(N)
        text_item = struct.pack("Bb", len(string_bytes), 0) + string_bytes
        padded = _pad(text_item)
        req_len = (16 + len(padded)) // 4
        return (
            struct.pack(
                f"{byte_order}BBH II hh",
                PolyText8,
                0,
                req_len,
                self.drawable,
                self.gc,
                self.x,
                self.y,
            )
            + padded
        )


@dataclass
class PolyText16Request:
    """X11 PolyText16 request (opcode 75)."""

    drawable: int
    gc: int
    x: int
    y: int
    text: bytes

    def to_bytes(self, byte_order: str = "<") -> bytes:
        if len(self.text) % 2:
            raise ValueError(
                "PolyText16 text must contain complete CHAR2B values"
            )
        n_chars = len(self.text) // 2
        if n_chars > 255:
            raise ValueError("PolyText16 text exceeds the protocol limit")
        text_item = struct.pack("Bb", n_chars, 0) + self.text
        padded = _pad(text_item)
        req_len = (16 + len(padded)) // 4
        return (
            struct.pack(
                f"{byte_order}BBH II hh",
                PolyText16,
                0,
                req_len,
                self.drawable,
                self.gc,
                self.x,
                self.y,
            )
            + padded
        )


@dataclass
class DestroyWindowRequest:
    """X11 DestroyWindow request (opcode 4).

    Wire format:
        CARD8    opcode      (4)
        CARD8    unused
        CARD16   length      (2)
        CARD32   window
    """

    window: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBH I",
            4,  # DestroyWindow opcode
            0,
            2,  # length = 2 words
            self.window,
        )

@dataclass
class UnmapWindowRequest:
    """X11 UnmapWindow request (opcode 10)."""

    window: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBH I",
            10,
            0,
            2,
            self.window,
        )



@dataclass
class ChangeSaveSetRequest:
    """X11 ChangeSaveSet request (opcode 6)."""

    window: int
    mode: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBH I",
            6,
            self.mode,
            2,
            self.window,
        )


@dataclass
class GetGeometryRequest:
    """X11 GetGeometry request (opcode 14)."""

    drawable: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBHI",
            14,
            0,
            2,
            self.drawable,
        )


@dataclass
class ConfigureWindowRequest:
    """X11 ConfigureWindow request (opcode 12)."""

    window: int
    values: dict = field(default_factory=dict)

    def to_bytes(self, byte_order: str = "<") -> bytes:
        mask_bits = sorted(self.values.keys())
        value_mask = 0
        value_data = b""
        for bit in mask_bits:
            value_mask |= bit
            value_data += struct.pack(
                f"{byte_order}I", self.values[bit] & 0xFFFFFFFF
            )

        req_len = (12 + len(value_data)) // 4
        return (
            struct.pack(
                f"{byte_order}BBHIHH",
                12,
                0,
                req_len,
                self.window,
                value_mask,
                0,
            )
            + value_data
        )


@dataclass
class MapWindowRequest:
    """X11 MapWindow request (opcode 8).

    Wire format:
        CARD8    opcode      (8)
        CARD8    unused
        CARD16   length      (2)
        CARD32   window
    """

    window: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBH I",
            8,  # MapWindow opcode
            0,
            2,  # length = 2 words
            self.window,
        )

@dataclass
class DestroySubwindowsRequest:
    """X11 DestroySubwindows request (opcode 5)."""

    window: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBH I",
            5,
            0,
            2,
            self.window,
        )

@dataclass
class WarpPointerRequest:
    """X11 WarpPointer request (opcode 41).

    Wire format:
        CARD8    opcode      (41)
        CARD8    unused
        CARD16   length      (6)
        CARD32   srcWindow   (None = 0)
        CARD32   dstWindow   (None = 0)
        INT16    srcX
        INT16    srcY
        CARD16   srcWidth
        CARD16   srcHeight
        INT16    dstX
        INT16    dstY
    """

    dst_window: int = 0
    dst_x: int = 0
    dst_y: int = 0
    src_window: int = 0
    src_x: int = 0
    src_y: int = 0
    src_width: int = 0
    src_height: int = 0

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBH II hh HH hh",
            41,  # WarpPointer opcode
            0,
            6,  # length = 6 words (24 bytes)
            self.src_window,
            self.dst_window,
            self.src_x,
            self.src_y,
            self.src_width,
            self.src_height,
            self.dst_x,
            self.dst_y,
        )


@dataclass
class ForceScreenSaver:
    """X11 ForceScreenSaver request."""

    mode: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBH",
            ForceScreenSaverOpcode,
            self.mode,
            1,  # length = 1 word
        )


@dataclass
class ClearAreaRequest:
    """X11 ClearArea request (opcode 61)."""

    window: int
    x: int
    y: int
    width: int
    height: int
    exposures: bool = False

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBHIhhHH",
            61,
            int(self.exposures),
            4,
            self.window,
            self.x,
            self.y,
            self.width,
            self.height,
        )



@dataclass
class ChangeGCRequest:
    """X11 ChangeGC request (opcode 56)."""

    gc: int
    values: dict = field(default_factory=dict)

    def to_bytes(self, byte_order: str = "<") -> bytes:
        mask_bits = sorted(self.values.keys())
        value_mask = 0
        value_data = b""
        for bit in mask_bits:
            value_mask |= bit
            value_data += struct.pack(f"{byte_order}I", self.values[bit])
        req_len = (12 + len(value_data)) // 4
        return struct.pack(
            f"{byte_order}BBHII", ChangeGC, 0, req_len, self.gc, value_mask
        ) + value_data


@dataclass
class CopyGCRequest:
    """X11 CopyGC request (opcode 57)."""

    src_gc: int
    dst_gc: int
    mask: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBHIII",
            CopyGC,
            0,
            4,
            self.src_gc,
            self.dst_gc,
            self.mask,
        )


@dataclass
class FreeGCRequest:
    """X11 FreeGC request (opcode 60)."""

    gc: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(f"{byte_order}BBHI", 60, 0, 2, self.gc)


@dataclass
class SetDashesRequest:
    """X11 SetDashes request (opcode 58)."""

    gc: int
    dash_offset: int
    dashes: bytes

    def to_bytes(self, byte_order: str = "<") -> bytes:
        padded = self.dashes + b"\0" * ((-len(self.dashes)) & 3)
        req_len = (12 + len(padded)) // 4
        return struct.pack(
            f"{byte_order}BBHIHH",
            58,
            0,
            req_len,
            self.gc,
            self.dash_offset,
            len(self.dashes),
        ) + padded


@dataclass
class SetClipRectanglesRequest:
    """X11 SetClipRectangles request (opcode 59)."""

    gc: int
    x_origin: int
    y_origin: int
    ordering: int
    rectangles: list = field(default_factory=list)

    def to_bytes(self, byte_order: str = "<") -> bytes:
        rect_data = b"".join(
            struct.pack(f"{byte_order}hhHH", x, y, width, height)
            for x, y, width, height in self.rectangles
        )
        req_len = (12 + len(rect_data)) // 4
        return struct.pack(
            f"{byte_order}BBHIhh",
            59,
            self.ordering,
            req_len,
            self.gc,
            self.x_origin,
            self.y_origin,
        ) + rect_data


@dataclass
class CopyAreaRequest:
    """X11 CopyArea request (opcode 62)."""

    src_drawable: int
    dst_drawable: int
    gc: int
    src_x: int
    src_y: int
    dst_x: int
    dst_y: int
    width: int
    height: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBHIIIhhhhHH",
            62, 0, 7,
            self.src_drawable, self.dst_drawable, self.gc,
            self.src_x, self.src_y, self.dst_x, self.dst_y,
            self.width, self.height,
        )


@dataclass
class CopyPlaneRequest:
    """X11 CopyPlane request (opcode 63)."""

    src_drawable: int
    dst_drawable: int
    gc: int
    src_x: int
    src_y: int
    dst_x: int
    dst_y: int
    width: int
    height: int
    bit_plane: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBHIIIhhhhHHI",
            63, 0, 8,
            self.src_drawable, self.dst_drawable, self.gc,
            self.src_x, self.src_y, self.dst_x, self.dst_y,
            self.width, self.height, self.bit_plane,
        )


@dataclass
class PolyFillRectangleRequest:
    """X11 PolyFillRectangle request (opcode 70)."""

    drawable: int
    gc: int
    rectangles: list[tuple[int, int, int, int]]

    def to_bytes(self, byte_order: str = "<") -> bytes:
        payload = b"".join(
            struct.pack(f"{byte_order}hhHH", x, y, width, height)
            for x, y, width, height in self.rectangles
        )
        req_len = (12 + len(payload)) // 4
        return struct.pack(
            f"{byte_order}BBHII", 70, 0, req_len, self.drawable, self.gc
        ) + payload


@dataclass
class PutImageRequest:
    """X11 PutImage request (opcode 72)."""

    drawable: int
    gc: int
    width: int
    height: int
    dst_x: int
    dst_y: int
    data: bytes
    depth: int = 24
    format: int = 2
    left_pad: int = 0

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBHIIHHhhBBH",
            72, self.format, (24 + len(self.data)) // 4,
            self.drawable, self.gc, self.width, self.height,
            self.dst_x, self.dst_y, self.left_pad, self.depth, 0,
        ) + self.data


@dataclass
class GetImageRequest:
    """X11 GetImage request (opcode 73)."""

    drawable: int
    x: int
    y: int
    width: int = 1
    height: int = 1
    plane_mask: int = 0xFFFFFFFF
    format: int = 2

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBHIhhHHI",
            73, self.format, 5, self.drawable,
            self.x, self.y, self.width, self.height, self.plane_mask,
        )


@dataclass
class FreePixmapRequest:
    """X11 FreePixmap request (opcode 54)."""

    pixmap: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBHI",
            54,
            0,
            2,
            self.pixmap,
        )


@dataclass
class CirculateWindowRequest:
    """X11 CirculateWindow request (opcode 13)."""

    window: int
    direction: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBHI",
            13,
            self.direction,
            2,
            self.window,
        )


@dataclass
class TranslateCoordsRequest:
    """X11 TranslateCoords request (opcode 40)."""

    src_window: int
    dst_window: int
    src_x: int
    src_y: int

    def to_bytes(self, byte_order: str = "<") -> bytes:
        return struct.pack(
            f"{byte_order}BBHIIhh",
            40,
            0,
            4,
            self.src_window,
            self.dst_window,
            self.src_x,
            self.src_y,
        )
