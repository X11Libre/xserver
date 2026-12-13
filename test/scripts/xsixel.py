# SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
#
# Copyright (C) 2026 by the Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>

"""PTY smoke test for Xsixel. Requires python-xlib, xauth, sixel2png and ffmpeg."""
import fcntl
import os
import pty
import queue
import re
import select
import shutil
import struct
import subprocess
import sys
import tempfile
import termios
import threading
import time
from pathlib import Path

try:
    from Xlib import X, XK, display
    from Xlib.error import BadMatch, CatchError
    from Xlib.ext import randr
except ImportError:
    sys.exit(77)


FRAME = re.compile(rb'\x1bP[^\x1b]*\x1b\\')


def matches(actual, expected):
    """Allow for 5-bit quantization and SIXEL percentage rounding."""
    return all(abs(v - e) <= 8 for v, e in zip(actual, expected))


def decode_frame(frame):
    """Decode a full screen or patch into packed RGB pixels."""
    png = subprocess.check_output(["sixel2png"], input=frame)
    return subprocess.check_output(["ffmpeg", "-loglevel", "error", "-i", "pipe:0",
                                    "-f", "rawvideo", "-pix_fmt", "rgb24", "pipe:1"], input=png)


def check_physical_size(client, screen):
    """The fixed-size backend must validate millimeters before touching the screen."""
    root = screen.root
    width, height = screen.width_in_pixels, screen.height_in_pixels
    root.xrandr_set_screen_size(width, height, 120, 80)
    rejected = CatchError(BadMatch)
    randr.SetScreenSize(display=root.display, opcode=root.display.get_extension_major(randr.extname),
                        window=root, width=width, height=height, width_in_millimeters=32768,
                        height_in_millimeters=80, onerror=rejected)
    client.sync()
    assert rejected.get_error() is not None
    resources = root.xrandr_get_screen_resources_current()
    info = client.xrandr_get_output_info(resources.outputs[0], resources.config_timestamp)
    assert (info.mm_width, info.mm_height) == (120, 80)


def check_live_resize(slave, output, root, window):
    """Observe grid-only, height-only and two-dimensional resizes on the same display."""
    sample = window.get_image(10, 10, 1, 1, X.ZPixmap, 0xffffff).data
    for width, height, cols, rows in [(360, 216, 45, 12), (360, 252, 45, 14),
                                       (400, 252, 50, 14), (320, 180, 40, 10)]:
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, width, height))
        notice = f"\x1b[=1;{width};{height};{cols};{rows}t".encode()
        received = bytearray()
        deadline = time.monotonic() + 5
        while notice not in received:
            received.extend(output.get(timeout=max(0, deadline - time.monotonic())))
        geometry = root.get_geometry()
        assert (geometry.width, geometry.height) == (width, height)
        assert window.get_image(10, 10, 1, 1, X.ZPixmap, 0xffffff).data == sample


def main(binary, query_pixels=False, wide=False, colors=None, mouse_status=0,
         attributes=b"\x1b[?65;1;9;4;22c", error=None, exercise_damage=False, render_option=None, padded=False, live_resize=False,
         session_check=None, offer=0):
    """Exercise display startup, client rendering, input, and tty restoration."""
    with tempfile.TemporaryDirectory() as folder:
        auth = Path(folder) / "authority"
        # FamilyWild cookie for the display number selected via -displayfd.
        fields = (b"", b"", b"MIT-MAGIC-COOKIE-1", os.urandom(16))
        auth.write_bytes(b"\xff\xff" + b"".join(struct.pack(">H", len(v)) + v for v in fields))
        os.environ["XAUTHORITY"] = str(auth)
        cols, rows = (270, 71) if wide else (40, 12)
        width, height = cols * 9 + int(padded), rows * 18
        term = "screen-256color" if wide else "xterm-256color"
        master, slave = pty.openpty()
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols,
                                                           0 if query_pixels else width,
                                                           0 if query_pixels else height))
        original = termios.tcgetattr(slave)
        ready, notify = os.pipe()
        def own_terminal():
            """Give the child a controlling tty for keyboard interrupts."""
            os.setsid()
            fcntl.ioctl(slave, termios.TIOCSCTTY, 0)

        color_args = ["-colors", colors] if colors else []
        render_args = [render_option] if render_option else []
        server = subprocess.Popen([binary, *render_args, *color_args, "-nolisten", "tcp",
                                   "-auth", str(auth), "-displayfd", str(notify)],
                                  stdin=slave, stdout=slave, stderr=subprocess.PIPE if error else None,
                                  pass_fds=(notify,), preexec_fn=own_terminal,
                                  env={**os.environ, "TERM": term, "COLUMNS": str(cols), "LINES": str(rows)})
        os.close(notify)
        output = queue.Queue()
        stopped = threading.Event()
        pause = threading.Event()
        paused = threading.Event()

        def drain_output():
            """Keep draining frames while the client waits for X11 replies."""
            while not stopped.is_set():
                if pause.is_set():
                    paused.set()
                    stopped.wait(0.01)
                    continue
                if select.select([master], [], [], 0.1)[0]:
                    output.put(os.read(master, 65536))

        reader = threading.Thread(target=drain_output)
        reader.start()
        try:
            request = b""
            while b"\x1b[c" not in request:
                request += output.get(timeout=2)
            assert b"\x1b[?1016h\x1b[?1016$p" in request
            if query_pixels:
                assert b"\x1b[14t" in request
            # Replies may arrive out of order or across more than one read over SSH.
            features = 16 if live_resize else offer
            if features:
                os.write(master, f"\x1b[=1;{features};96s".encode())
            if attributes:
                os.write(master, attributes[:3])
                os.write(master, attributes[3:])
            if mouse_status is not None:
                os.write(master, f"\x1b[?1016;{mouse_status}$y".encode())
            if query_pixels and exercise_damage:
                assert b"\x1b[16t" in request
                os.write(master, b"\x1b[6;18;9t")
            elif query_pixels:
                os.write(master, f"\x1b[4;{height};{width}t".encode())
            assert select.select([ready], [], [], 10)[0], "server startup timeout"
            if error:
                assert os.read(ready, 32) == b"", "unsupported terminal became ready"
                _, message = server.communicate(timeout=3)
                assert server.returncode != 0 and error in message, message
                assert termios.tcgetattr(slave) == original
                stopped.set()
                reader.join()
                while select.select([master], [], [], 0)[0]:
                    request += os.read(master, 65536)
                while not output.empty():
                    request += output.get_nowait()
                assert b"\x1bP" not in request, "SIXEL frame emitted during refusal"
                print(error.decode(), "-> refused before first frame, tty restored")
                return
            number = os.read(ready, 32).strip()
            assert number.isdigit(), "server exited during startup"
            name = ":" + number.decode()
            subprocess.run(["xauth", "-f", str(auth), "add", name, ".", fields[-1].hex()], check=True)
            client = display.Display(name)
            screen = client.screen()
            assert (screen.width_in_pixels, screen.height_in_pixels) == (width, height)
            if session_check:
                try:
                    session_check(client, master, output)
                finally:
                    client.close()
                os.write(master, b"\x03")
                assert server.wait(timeout=5) == 0
                assert termios.tcgetattr(slave) == original
                return

            mask = (X.KeyPressMask | X.KeyReleaseMask | X.PointerMotionMask |
                    X.ButtonPressMask | X.ButtonReleaseMask)
            screen.root.change_attributes(background_pixel=0x0000ff)
            screen.root.clear_area()
            fill = 0x486898 if colors else 0xff0000
            window = screen.root.create_window(8, 8, 256, 128, 0, screen.root_depth,
                                               background_pixel=fill, event_mask=mask)
            screen.root.change_attributes(event_mask=X.PointerMotionMask | X.ButtonPressMask | X.ButtonReleaseMask)
            window.map()
            window.set_input_focus(X.RevertToParent, X.CurrentTime)
            # Force a full repaint after mapping so the first decoded view is complete.
            screen.root.clear_area(0, height - 1, width, 1)
            client.sync()
            data = b""
            startup = b""
            deadline = time.monotonic() + 5
            while True:
                chunk = output.get(timeout=max(0, deadline-time.monotonic()))
                if wide and len(startup) < 4096:
                    startup += chunk[:4096 - len(startup)]
                data += chunk
                painted = False
                for frame in FRAME.finditer(data):
                    raw = decode_frame(frame.group())
                    pixel = (18 * width + 18) * 3
                    if (len(raw) == width * height * 3 and matches(raw[:3], (0, 0, 255))
                            and matches(raw[pixel:pixel+3], fill.to_bytes(3, "big"))):
                        painted = True
                        break
                if painted:
                    break
                end = list(FRAME.finditer(data))
                if end:
                    data = data[end[-1].end():]

            if render_option == "-nodamage" or padded:
                # An interior change must still produce a full frame when patches
                # are disabled or the tty pixel width includes an unknown border.
                gc = window.create_gc(foreground=0x00ff00)
                window.fill_rectangle(gc, 12, 12, 1, 1)
                client.sync()
                data = b""
                deadline = time.monotonic() + 3
                while not (frame := FRAME.search(data)):
                    data += output.get(timeout=max(0, deadline - time.monotonic()))
                raw = decode_frame(frame.group())
                pixel = (20 * width + 20) * 3
                assert len(raw) == width * height * 3 and matches(raw[pixel:pixel+3], (0, 255, 0))

            if colors == "high":
                # Draw 512 distinct 15-bit colors in one X11 image.
                byteorder = "little" if client.display.info.image_byte_order == X.LSBFirst else "big"
                samples = bytearray()
                for i in range(512):
                    pixel = ((i >> 6) * 32 << 16) | ((i >> 3 & 7) * 32 << 8) | ((i & 7) * 32)
                    samples.extend(pixel.to_bytes(4, byteorder))
                gc = window.create_gc()
                window.put_image(gc, 0, 0, 32, 16, X.ZPixmap, 24, 0, bytes(samples))
                client.sync()
                data = b""
                deadline = time.monotonic() + 5
                while True:
                    data += output.get(timeout=max(0, deadline - time.monotonic()))
                    frames = list(FRAME.finditer(data))
                    if any(len(set(re.findall(rb"#\d+;2;(\d+;\d+;\d+)", f.group()))) >= 512
                           for f in frames):
                        break
                    if frames:
                        data = data[frames[-1].end():]
            if wide:
                # screen-256color normally selects the limited legacy mouse encoding.
                assert b"\x1b[?1016l" in startup, "unconfirmed pixel mode left enabled"
                assert re.search(rb"\x1b\[\?(?:[0-9]+;)*1006(?:;[0-9]+)*h", startup), "SGR mouse mode disabled"
            pixels = mouse_status in (1, 3)
            first = (45, 54)
            second = (46, 55) if pixels else (63, 72)
            def mouse(report, cell, pixel, final="M"):
                # Wire coordinates start at one. Pixel cases move within one text cell.
                x, y = (pixel[0] + 1, pixel[1] + 1) if pixels else cell
                os.write(master, f"\x1b[<{report};{x};{y}{final}".encode())

            os.write(master, b"a")
            mouse(0, (6, 4), first)
            mouse(0, (6, 4), first, "m")
            seen = set()
            deadline = time.monotonic() + 5
            while not {X.KeyPress, X.KeyRelease, X.MotionNotify, X.ButtonPress, X.ButtonRelease} <= seen:
                if not client.pending_events():
                    assert select.select([client], [], [], max(0, deadline-time.monotonic()))[0], seen
                event = client.next_event()
                if event.type in (X.KeyPress, X.KeyRelease):
                    assert client.keycode_to_keysym(event.detail, 0) == ord("a")
                if event.type in (X.ButtonPress, X.ButtonRelease):
                    assert event.detail == 1 and (event.root_x, event.root_y) == (45, 54)
                seen.add(event.type)
            def expect_event(kind, detail=None, xy=None):
                """Wait for a matching X event and return it to the caller."""
                deadline = time.monotonic() + 3
                while time.monotonic() < deadline:
                    if not client.pending_events():
                        if not select.select([client], [], [], max(0, deadline - time.monotonic()))[0]:
                            break
                    event = client.next_event()
                    if event.type == kind and (detail is None or event.detail == detail):
                        if xy is None or (event.root_x, event.root_y) == xy:
                            return event
                raise AssertionError((kind, detail, xy))

            mouse(0, (6, 4), first)
            expect_event(X.ButtonPress, 1, (45, 54))
            mouse(32, (8, 5), second)
            assert expect_event(X.MotionNotify, xy=second).state & X.Button1Mask
            mouse(0, (8, 5), second, "m")
            expect_event(X.ButtonRelease, 1, second)
            for report, button in [(64, 4), (65, 5)]:
                mouse(report, (8, 5), second)
                expect_event(X.ButtonPress, button)
                expect_event(X.ButtonRelease, button)

            if wide:
                edge = (width - 1, height - 1)
                # Split the report after the CSI prefix to exercise separate reads.
                os.write(master, b"\x1b[<35;")
                client.sync()
                os.write(master, f"{cols};{rows}M".encode())
                expect_event(X.MotionNotify, xy=edge)
                os.write(master, f"\x1b[<0;{cols};{rows}M".encode())
                expect_event(X.ButtonPress, 1, edge)
                os.write(master, f"\x1b[<0;{cols};{rows}m".encode())
                expect_event(X.ButtonRelease, 1, edge)

            os.write(master, b"\x1bOD")
            expect_event(X.KeyPress, client.keysym_to_keycode(XK.XK_Left))
            if exercise_damage:
                # Hold a noisy packet in flight while X clients keep drawing and typing.
                pause.set()
                assert paused.wait(2)
                gc = window.create_gc()
                window.put_image(gc, 0, 0, 256, 128, X.ZPixmap, 24, 0, os.urandom(256 * 128 * 4))
                client.sync()
                # The large image is still incomplete when we stop reading.
                data = b""
                deadline = time.monotonic() + 3
                while len(data) < 32768:
                    assert select.select([master], [], [], max(0, deadline - time.monotonic()))[0]
                    data += os.read(master, 4096)
                start = data.rfind(b"\x1bP")
                assert start >= 0 and b"\x1b\\" not in data[start:]
                data = data[start:]
                os.write(master, b"b")
                expect_event(X.KeyPress, client.keysym_to_keycode(XK.XK_b))
                for step in range(16):
                    gc.change(foreground=0xff0000 if step % 2 == 0 else 0x00ff00)
                    window.fill_rectangle(gc, 33, 32, 8, 16)
                    client.sync()
                pause.clear()
                deadline = time.monotonic() + 5
                while len(frames := list(FRAME.finditer(data))) < 2:
                    data += output.get(timeout=max(0, deadline - time.monotonic()))
                assert len(frames) == 2
                # Root pixel (41,40) lies within cell (4,2), using zero-based coordinates.
                assert data[frames[0].end():frames[1].start()].endswith(b"\x1b[3;5H")
                patch = frames[1].group()
                assert b'"1;1;18;36' in patch
                raw = decode_frame(patch)
                for y in range(4, 20):
                    for x in range(5, 13):
                        offset = (y * 18 + x) * 3
                        assert matches(raw[offset:offset+3], (0, 255, 0))
                # A patch on the bottom edge must not scroll the existing desktop.
                gc.change(foreground=0xff00ff)
                screen.root.fill_rectangle(gc, width - 1, height - 1, 1, 1)
                client.sync()
                data = data[frames[1].end():]
                deadline = time.monotonic() + 3
                while not (frame := FRAME.search(data)):
                    data += output.get(timeout=max(0, deadline - time.monotonic()))
                raw = decode_frame(frame.group())
                assert len(raw) == width * height * 3 and matches(raw[-3:], (255, 0, 255))
                print("Blocked tty: key delivered, 16 paints merged into one 18x36 final patch")
            if padded:
                check_physical_size(client, screen)
            if live_resize:
                check_live_resize(slave, output, screen.root, window)
            client.close()
            display.Display(name).close()
            assert server.poll() is None
            os.write(master, b"\x03")
            assert server.wait(timeout=5) == 0
            assert termios.tcgetattr(slave) == original
            print(f"{term} {cols}x{rows}, {colors or 'fixed'} colors: geometry, pixels, input and tty restore passed")
        finally:
            if server.poll() is None:
                server.kill()
                server.wait()
            stopped.set()
            reader.join()
            for fd in (master, slave, ready):
                os.close(fd)


if __name__ == "__main__":
    for program in ("xauth", "sixel2png", "ffmpeg"):
        if not shutil.which(program):
            print(f"Missing {program}")
            sys.exit(77)
    main(sys.argv[1], live_resize=True)
    main(sys.argv[1], exercise_damage=True, query_pixels=True)
    main(sys.argv[1], render_option="-nodamage")
    main(sys.argv[1], padded=True)
    main(sys.argv[1], query_pixels=True, colors="adaptive", mouse_status=1)
    main(sys.argv[1], wide=True, mouse_status=None)
    main(sys.argv[1], colors="high", mouse_status=2)
    for attributes in (b"\x1b[?64;14;24c", b"\x1b[?1;4c"):
        main(sys.argv[1], attributes=attributes, error=b"does not advertise SIXEL")
    for attributes in (b"", b"\x1b[?65;4;xc"):
        main(sys.argv[1], attributes=attributes, error=b"Could not confirm SIXEL")
