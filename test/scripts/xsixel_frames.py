# SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
#
# Copyright (C) 2026 by the Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>

"""Compare Xsixel's terminal output with XGetImage on the same display."""

import base64
import os
import queue
import re
import select
import shutil
import sys
import time
import zlib

import xsixel
from Xlib import X


# The fixture PTY in xsixel.main has a 40x12 grid of 9x18 cells.
CELL_WIDTH, CELL_HEIGHT = 9, 18
MARKER = re.compile(rb'\x1b\[=(\d+)n')
RGB = re.compile(rb'\x1bP=1;(\d+);(\d+);(\d+);(\d+);(\d+)r([A-Za-z0-9+/]+)\x1b\\')
COPY = re.compile(rb'\x1b\[=1;(\d+);(\d+);(\d+);(\d+);(\d+);(\d+);(\d+);(\d+)v')
CURSOR = re.compile(rb'\x1bP=1;(\d+);(\d+);(\d+);(\d+)p([0-9a-f]*)\x1b\\')
SIXEL = re.compile(rb'(?:\x1b\[\?80h\x1b\[H|\x1b\[\?80l\x1b\[(\d+);(\d+)H)'
                   rb'(\x1bP[0-9;]*q"\d+;\d+;(\d+);(\d+)[^\x1b]*\x1b\\)')


class Wire:
    def __init__(self, chunks):
        self.chunks = chunks
        self.pending = b''

    def through(self, pattern):
        deadline = time.monotonic() + 5
        while not (match := pattern.search(self.pending)):
            try:
                self.pending += self.chunks.get(timeout=max(0, deadline - time.monotonic()))
            except queue.Empty:
                raise AssertionError(f'missing {pattern.pattern!r}, tail {self.pending[-100:]!r}') from None
        before = self.pending[:match.start()]
        self.pending = self.pending[match.end():]
        return before, match

    def expect_quiet(self):
        assert not self.pending, self.pending[:100]
        try:
            extra = self.chunks.get(timeout=0.25)
        except queue.Empty:
            return
        raise AssertionError(f'X11 pointer motion generated terminal output: {extra[:100]!r}')


def put_rectangle(canvas, width, x, y, w, h, pixels):
    assert 0 <= x < x + w <= width and 0 <= y < y + h <= len(canvas) // (3 * width)
    assert len(pixels) == 3 * w * h
    row_bytes = 3 * w
    for row in range(h):
        start = 3 * ((y + row) * width + x)
        canvas[start:start + row_bytes] = pixels[row * row_bytes:(row + 1) * row_bytes]


def plain_update(wire, canvas, width):
    before, frame = wire.through(SIXEL)
    assert b'\x1b[=' not in before and b'\x1bP=' not in before
    row, col, image, w, h = frame.groups()
    x = (int(col or 1) - 1) * CELL_WIDTH
    y = (int(row or 1) - 1) * CELL_HEIGHT
    rect = x, y, int(w), int(h)
    put_rectangle(canvas, width, *rect, xsixel.decode_frame(image))
    return rect


def check_plain(wire, canvas, width, rect, expected):
    assert plain_update(wire, canvas, width) == rect
    # Fixed-palette encoding quantizes channels and SIXEL represents them in percent.
    assert max(abs(a - b) for a, b in zip(canvas, expected)) <= 8


def rgb_update(wire, canvas, width, *, reference=None, shift=0, startup=False):
    """Apply one numbered update to a copy. The caller decides whether to commit it."""
    packet, marker = wire.through(MARKER)
    if startup:
        assert b'\x1b[=1;15s' in packet and b'\x1b[=1w' in packet
        geometry = f'\x1b[=1;{width};{len(canvas) // (3 * width)};40;12t'.encode()
        prefix, separator, packet = packet.partition(geometry)
        assert separator and prefix.endswith(b'\x1b[=1w')
    result = canvas.copy()
    pos = 0
    if shift:
        copy = COPY.match(packet)
        assert copy, f'missing scroll copy for shift {shift}'
        ref, x, y, w, h, dst, rows, src = map(int, copy.groups())
        height = len(canvas) // (3 * width)
        assert (ref, x, y, w, h) == (reference, 0, 0, width, height)
        assert (src, dst, rows) == (max(0, shift), max(0, -shift), height - abs(shift))
        stride = 3 * width
        put_rectangle(result, width, 0, dst, width, rows, canvas[src * stride:(src + rows) * stride])
        pos = copy.end()

    rects = []
    while pos < len(packet):
        rect = RGB.match(packet, pos)
        assert rect, f'unexpected bytes in frame at {pos}: {packet[pos:pos+50]!r}'
        x, y, w, h, length = map(int, rect.groups()[:5])
        encoded = rect[6]
        compressed = base64.b64decode(encoded + b'=' * (-len(encoded) % 4), validate=True)
        assert len(compressed) == length
        inflater = zlib.decompressobj()
        pixels = inflater.decompress(compressed)
        assert inflater.eof and not inflater.unused_data
        put_rectangle(result, width, x, y, w, h, pixels)
        rects.append((x, y, w, h))
        pos = rect.end()
    return int(marker[1]), result, rects


def screen_pixels(client):
    screen = client.screen()
    raw = screen.root.get_image(0, 0, screen.width_in_pixels, screen.height_in_pixels,
                                X.ZPixmap, 0xffffff).data
    assert len(raw) == 4 * screen.width_in_pixels * screen.height_in_pixels
    rgb = bytearray(len(raw) // 4 * 3)
    offsets = (2, 1, 0) if client.display.info.image_byte_order == X.LSBFirst else (1, 2, 3)
    for channel, offset in enumerate(offsets):
        rgb[channel::3] = raw[offset::4]
    return rgb


def next_event(client, kind):
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        if not client.pending_events():
            if not select.select([client], [], [], max(0, deadline - time.monotonic()))[0]:
                break
        event = client.next_event()
        if event.type == kind:
            return event
    raise AssertionError(f'missing X11 event {kind}')


def feedback(client, master, number, accepted=True):
    # A key after the reply provides a barrier across the terminal and X11 connections.
    os.write(master, f'\x1b[={number}{"n" if accepted else "x"}a'.encode())
    event = next_event(client, X.KeyPress)
    assert client.keycode_to_keysym(event.detail, 0) == ord('a')


def check_cursor(client, master, wire):
    root = client.screen().root
    source = root.create_pixmap(3, 2, 1)
    mask = root.create_pixmap(3, 2, 1)
    gc = source.create_gc(foreground=0)
    for bitmap in (source, mask):
        bitmap.fill_rectangle(gc, 0, 0, 3, 2)
    gc.change(foreground=1)
    source.fill_rectangle(gc, 0, 0, 1, 1)
    mask.fill_rectangle(gc, 0, 0, 2, 1)
    cursor = source.create_cursor(mask, (65535, 0, 0), (0, 65535, 0), 1, 1)
    root.change_attributes(cursor=cursor)
    client.sync()
    before, shape = wire.through(CURSOR)
    assert not before and tuple(map(int, shape.groups()[:4])) == (3, 2, 1, 1)
    assert bytes.fromhex(shape[5].decode()) == bytes.fromhex('ffff0000 ff00ff00') + bytes(16)

    # Prove motion reached X11 before observing the idle output interval.
    root.change_attributes(event_mask=X.PointerMotionMask | X.KeyPressMask)
    client.sync()
    os.write(master, b'\x1b[<35;23;31M')
    event = next_event(client, X.MotionNotify)
    assert (event.root_x, event.root_y) == (22, 30)
    wire.expect_quiet()


def check_frames(client, master, chunks, plus):
    wire = Wire(chunks)
    screen = client.screen()
    root = screen.root
    width, height = screen.width_in_pixels, screen.height_in_pixels
    full = (0, 0, width, height)
    canvas = bytearray(width * height * 3)
    root.change_attributes(event_mask=X.KeyPressMask)
    root.set_input_focus(X.RevertToParent, X.CurrentTime)
    client.sync()
    if plus:
        number, canvas, rects = rgb_update(wire, canvas, width, startup=True)
        assert rects == [full]
        feedback(client, master, number)
    else:
        assert plain_update(wire, canvas, width) == full

    # Stage the stripes off-screen so the server sees one atomic drawing request.
    backing = root.create_pixmap(width, height, screen.root_depth)
    gc = backing.create_gc(graphics_exposures=False)
    palette = [0xff0000, 0x00ff00, 0x0000ff, 0xffff00, 0xff00ff, 0x00ffff]
    for y in range(height):
        gc.change(foreground=palette[y % len(palette)])
        backing.fill_rectangle(gc, 0, y, width, 1)
        gc.change(foreground=0xffffff)
        backing.fill_rectangle(gc, (17 * y) % (width // 2), y, 13, 1)
    root.copy_area(gc, backing, 0, 0, width, height, 0, 0)
    expected = screen_pixels(client)
    if plus:
        number, canvas, rects = rgb_update(wire, canvas, width)
        assert rects == [full] and canvas == expected
        feedback(client, master, number)
    else:
        check_plain(wire, canvas, width, full, expected)

    patch = (20, 40, 4, 3)
    gc.change(foreground=0x137ba9 if plus else 0xffffff)
    backing.fill_rectangle(gc, *patch)
    root.copy_area(gc, backing, *patch, *patch[:2])
    expected = screen_pixels(client)
    if plus:
        number, canvas, rects = rgb_update(wire, canvas, width)
        assert rects == [patch] and canvas == expected
        feedback(client, master, number)
    else:
        check_plain(wire, canvas, width, (18, 36, 9, 18), expected)

    for shift in (12, -9):
        src, dst = max(0, shift), max(0, -shift)
        rows = height - abs(shift)
        backing.copy_area(gc, backing, 0, src, width, rows, 0, dst)
        exposed = (0, rows if shift > 0 else 0, width, abs(shift))
        gc.change(foreground=0xff0000 if shift > 0 else 0x00ff00)
        backing.fill_rectangle(gc, *exposed)
        root.copy_area(gc, backing, 0, 0, width, height, 0, 0)
        expected = screen_pixels(client)
        if not plus:
            check_plain(wire, canvas, width, full, expected)
            continue

        number, candidate, rects = rgb_update(wire, canvas, width, reference=number, shift=shift)
        assert rects == [exposed] and candidate == expected
        if shift > 0:
            canvas = candidate
            feedback(client, master, number)
        else:
            # Discard this update and require an independent, complete replacement.
            feedback(client, master, number, accepted=False)
            refresh, canvas, rects = rgb_update(wire, bytearray(len(canvas)), width)
            assert refresh != number and rects == [full] and canvas == expected
            feedback(client, master, refresh)

    if plus:
        check_cursor(client, master, wire)


if __name__ == '__main__':
    binary, protocol = sys.argv[1:]
    plus = protocol == 'SIXEL+'
    for tool in (('xauth',) if plus else ('xauth', 'sixel2png', 'ffmpeg')):
        if not shutil.which(tool):
            print(f'Missing {tool}')
            sys.exit(77)
    xsixel.main(binary, mouse_status=1, render_option=None if plus else '-nocursor',
                offer=15 if plus else 0,
                session_check=lambda client, master, chunks: check_frames(client, master, chunks, plus))
