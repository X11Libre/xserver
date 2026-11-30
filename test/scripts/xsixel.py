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
except ImportError:
    sys.exit(77)


FRAME = re.compile(rb'\x1bP[^\x1b]*\x1b\\')


def matches(actual, expected):
    """Allow for 5-bit quantization and SIXEL percentage rounding."""
    return all(abs(v - e) <= 8 for v, e in zip(actual, expected))


def main(binary, query_pixels=False, wide=False, colors=None, mouse_status=0,
         attributes=b"\x1b[?65;1;9;4;22c", error=None):
    """Exercise display startup, client rendering, input, and tty restoration."""
    with tempfile.TemporaryDirectory() as folder:
        auth = Path(folder) / "authority"
        # FamilyWild cookie for the display number selected via -displayfd.
        fields = (b"", b"", b"MIT-MAGIC-COOKIE-1", os.urandom(16))
        auth.write_bytes(b"\xff\xff" + b"".join(struct.pack(">H", len(v)) + v for v in fields))
        os.environ["XAUTHORITY"] = str(auth)
        cols, rows = (270, 71) if wide else (40, 12)
        width, height = cols * 9, rows * 18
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
        server = subprocess.Popen([binary, *color_args, "-nolisten", "tcp",
                                   "-auth", str(auth), "-displayfd", str(notify)],
                                  stdin=slave, stdout=slave, stderr=subprocess.PIPE if error else None,
                                  pass_fds=(notify,), preexec_fn=own_terminal,
                                  env={**os.environ, "TERM": term, "COLUMNS": str(cols), "LINES": str(rows)})
        os.close(notify)
        output = queue.Queue()
        stopped = threading.Event()

        def drain_output():
            """Keep draining frames while the client waits for X11 replies."""
            while not stopped.is_set():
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
            if attributes:
                os.write(master, attributes[:3])
                os.write(master, attributes[3:])
            if mouse_status is not None:
                os.write(master, f"\x1b[?1016;{mouse_status}$y".encode())
            if query_pixels:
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
                    png = subprocess.check_output(["sixel2png"], input=frame.group())
                    raw = subprocess.check_output(["ffmpeg", "-loglevel", "error", "-i", "pipe:0",
                                                   "-f", "rawvideo", "-pix_fmt", "rgb24", "pipe:1"], input=png)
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
    main(sys.argv[1])
    main(sys.argv[1], query_pixels=True, colors="adaptive", mouse_status=1)
    main(sys.argv[1], wide=True, mouse_status=None)
    main(sys.argv[1], colors="high", mouse_status=2)
    for attributes in (b"\x1b[?64;14;24c", b"\x1b[?1;4c"):
        main(sys.argv[1], attributes=attributes, error=b"does not advertise SIXEL")
    for attributes in (b"", b"\x1b[?65;4;xc"):
        main(sys.argv[1], attributes=attributes, error=b"Could not confirm SIXEL")
