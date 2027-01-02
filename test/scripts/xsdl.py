#!/usr/bin/env python3
# SPDX-License-Identifier: MIT OR X11
#
# Copyright © 2026 Antoni Sawicki
"""Tests for Xsdl. They need no window and no other X program.

usage: xsdl.py PATH-TO-Xsdl [TEST ...]

Each test starts Xsdl with -headless (the clipboard test: with the "dummy"
video driver of SDL) and speaks the X protocol to it. Exit status: 0 = all
tests passed, 1 = a test failed, 77 = the tests cannot run here (meson shows
this as "skipped").
"""
import os
import select
import socket
import struct
import subprocess
import sys
import tempfile
import time

TIMEOUT = 30


class Skip(Exception):
    pass


class Server:
    """One Xsdl without a window. The server selects the display number.

    headless=False: Xsdl makes its window with the "dummy" video driver of
    SDL. No window shows, but the parts that -headless sets to off (the
    clipboard) are in use.
    """

    def __init__(self, xsdl, *args, headless=True):
        rfd, wfd = os.pipe()
        self.log = tempfile.TemporaryFile()
        env = dict(os.environ)
        if not headless:
            env.update(SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy',
                       SDL_VIDEO_DRIVER='dummy', SDL_AUDIO_DRIVER='dummy')
        self.proc = subprocess.Popen(
            [xsdl, *(['-headless'] if headless else []), '-ac', '-nolisten',
             'tcp', '-displayfd', str(wfd), *args],
            pass_fds=[wfd], stdin=subprocess.DEVNULL, stdout=self.log,
            stderr=self.log, env=env)
        os.close(wfd)
        # the server writes the number and then the end of the line: read
        # all of it, or the second write of the server fails
        data = b''
        end = time.time() + TIMEOUT
        while not data.endswith(b'\n'):
            ready, _, _ = select.select([rfd], [], [],
                                        max(0, end - time.time()))
            part = os.read(rfd, 32) if ready else b''
            if not part:
                break
            data += part
        os.close(rfd)
        if not data.strip():
            text = self.output()
            self.stop()
            if 'xkbcomp' in text or 'XKB' in text:
                raise Skip('the X server cannot make a keymap (xkbcomp)')
            if not headless and 'SDL_Init' in text:
                raise Skip('SDL has no "dummy" video driver here')
            raise RuntimeError('Xsdl did not start:\n' + text)
        self.display = int(data)

    def output(self):
        self.log.seek(0)
        return self.log.read().decode(errors='replace')

    def __enter__(self):
        return self

    def __exit__(self, kind, error, trace):
        code = self.stop()
        if kind and kind is not Skip:
            # show why: the status and the last lines of the server
            lines = self.output().strip().split('\n')[-25:]
            sys.stderr.write('--- Xsdl, exit status %r:\n%s\n---\n' %
                             (code, '\n'.join(lines)))
        return False

    def stop(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(TIMEOUT)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        return self.proc.returncode


class X:
    """A very small X client.

    order: '<' = little-endian, '>' = big-endian. All formats for
    struct in this class and in the tests have no byte order character:
    pack() and unpack() of this class add the order of the client.
    """

    def __init__(self, display, order='<', timeout=TIMEOUT):
        self.order = order
        self.events = []
        self.sock = socket.socket(socket.AF_UNIX)
        self.sock.settimeout(timeout)
        self.sock.connect('/tmp/.X11-unix/X%d' % display)
        self.seq = 0
        self.sock.sendall(self.pack('BxHHHHxx', 0x6c if order == '<' else
                                    0x42, 11, 0, 0, 0))
        head = self.read(8)
        ok, _major, _minor, words = self.unpack('BxHHH', head)
        body = self.read(words * 4)
        if ok != 1:
            raise RuntimeError('the X server refused the connection: ' +
                               body[:head[1]].decode(errors='replace'))
        (_release, self.id_base, _id_mask, _motion, vendor_len, _max_req,
         _screens, formats) = self.unpack('IIIIHHBB', body, 0)
        self.vendor = body[32:32 + vendor_len].decode()
        pos = 32 + ((vendor_len + 3) & ~3) + formats * 8
        (self.root, self.colormap, _white, _black, _mask, self.width,
         self.height, self.width_mm, self.height_mm, _min_maps, _max_maps,
         self.root_visual, _bs, _su, self.root_depth, depths) = \
            self.unpack('IIIIIHHHHHHIBBBB', body, pos)
        pos += 40
        self.visuals = {}       # visual id -> (depth, class)
        for _ in range(depths):
            depth, count = self.unpack('BxHxxxx', body, pos)
            pos += 8
            for _ in range(count):
                vid, vclass = self.unpack('IB', body, pos)
                self.visuals[vid] = (depth, vclass)
                pos += 24
        self.next_id = self.id_base

    def pack(self, fmt, *values):
        return struct.pack(self.order + fmt, *values)

    def unpack(self, fmt, data, offset=0):
        return struct.unpack_from(self.order + fmt, data, offset)

    def read(self, count):
        data = b''
        while len(data) < count:
            part = self.sock.recv(count - len(data))
            if not part:
                raise RuntimeError('the X server closed the connection')
            data += part
        return data

    def new_id(self):
        self.next_id += 1
        return self.next_id

    def request(self, opcode, data_byte, body):
        """The bytes of one request. body: the bytes after the header."""
        body += b'\0' * (-len(body) % 4)
        self.seq = (self.seq + 1) & 0xffff
        return self.pack('BBH', opcode, data_byte, 1 + len(body) // 4) + body

    def send(self, opcode, data_byte, body):
        """Send one request. body: the bytes after the 4 byte header."""
        self.sock.sendall(self.request(opcode, data_byte, body))
        return self.seq

    def reply(self, seq):
        """The reply to the request seq. Events go to self.events."""
        while True:
            head = self.read(32)
            kind = head[0]
            if kind == 0:
                code, got = self.unpack('xBH', head)
                raise RuntimeError('X error %d for request %d' % (code, got))
            if kind == 1:
                extra = self.unpack('I', head, 4)[0]
                data = head + self.read(extra * 4)
                if self.unpack('H', head, 2)[0] == seq:
                    return data
            else:
                self.events.append(head)

    def event(self, kind, timeout=TIMEOUT):
        """Wait for the next event of this kind; other events are dropped."""
        end = time.time() + timeout
        while True:
            while self.events:
                head = self.events.pop(0)
                if head[0] & 0x7f == kind:
                    return head
            ready, _, _ = select.select([self.sock], [], [],
                                        max(0, end - time.time()))
            if not ready:
                raise RuntimeError('no event %d in %d s' % (kind, timeout))
            head = self.read(32)
            if head[0] == 0:
                code, got = self.unpack('xBH', head)
                raise RuntimeError('X error %d for request %d' % (code, got))
            if head[0] == 1:
                self.read(self.unpack('I', head, 4)[0] * 4)
            else:
                self.events.append(head)

    def atom(self, name):
        raw = name.encode()
        data = self.reply(self.send(16, 0, self.pack('Hxx', len(raw)) + raw))
        return self.unpack('I', data, 8)[0]

    def window(self, event_mask=0):
        """A new InputOnly window, not mapped."""
        wid = self.new_id()
        self.send(1, 0, self.pack('IIhhHHHHIII', wid, self.root, 0, 0, 1, 1,
                                  0, 2, 0, 0x800, event_mask))
        return wid

    def change_property(self, window, prop, kind, fmt, data, count):
        self.send(18, 0, self.pack('IIIBxxxI', window, prop, kind, fmt,
                                   count) + data)

    def get_property(self, window, prop, delete=False):
        """(type, format, data) of a property, all of it."""
        data = self.reply(self.send(20, 1 if delete else 0, self.pack(
            'IIIII', window, prop, 0, 0, 0x1fffffff)))
        kind, _after, count = self.unpack('III', data, 8)
        fmt = data[1]
        return kind, fmt, data[32:32 + count * (fmt // 8 if fmt else 0)]

    def sync(self):
        """Wait until the server did all requests (GetInputFocus)."""
        self.reply(self.send(43, 0, b''))

    def extension(self, name):
        """The major opcode of an extension, or 0."""
        raw = name.encode()
        data = self.reply(self.send(98, 0, self.pack('Hxx', len(raw)) +
                                    raw))
        present, opcode = self.unpack('BB', data, 8)
        return opcode if present else 0

    def children(self, window):
        """The number of child windows (QueryTree)."""
        data = self.reply(self.send(15, 0, self.pack('I', window)))
        return self.unpack('H', data, 16)[0]

    def geometry(self, drawable):
        data = self.reply(self.send(14, 0, self.pack('I', drawable)))
        return self.unpack('HH', data, 16)

    def fill(self, drawable, pixel, x, y, w, h):
        gc = self.new_id()
        # CreateGC with a foreground (value mask 4)
        self.send(55, 0, self.pack('IIII', gc, drawable, 4, pixel))
        self.send(70, 0, self.pack('IIhhHH', drawable, gc, x, y, w, h))
        self.send(60, 0, self.pack('I', gc))

    def image(self, drawable, x, y, w, h):
        """The pixels of a rectangle, as bytes (ZPixmap)."""
        data = self.reply(self.send(73, 2, self.pack(
            'IhhHHI', drawable, x, y, w, h, 0xffffffff)))
        return data[32:]

    def close(self):
        self.sock.close()


def check(condition, text):
    if not condition:
        raise AssertionError(text)


PSEUDO_COLOR, TRUE_COLOR = 3, 4


def test_depth8(xsdl):
    """The 8 bit mode is a real one: PseudoColor, one byte for each pixel."""
    with Server(xsdl, '-geometry', '320x240x8') as server:
        x = X(server.display)
        check((x.width, x.height) == (320, 240), 'size %dx%d' %
              (x.width, x.height))
        check(x.root_depth == 8, 'root depth %d' % x.root_depth)
        check(x.visuals[x.root_visual] == (8, PSEUDO_COLOR),
              'the default visual is not PseudoColor: %r' %
              (x.visuals[x.root_visual],))

        # a colour cell that the client can change: AllocColorCells,
        # StoreColors, QueryColors
        data = x.reply(x.send(86, 0, struct.pack('<IHH', x.colormap, 1, 0)))
        pixel = struct.unpack_from('<I', data, 32)[0]
        x.send(89, 0, struct.pack('<IIHHHBx', x.colormap, pixel, 0x1200,
                                  0x3400, 0x5600, 7))
        data = x.reply(x.send(91, 0, struct.pack('<II', x.colormap, pixel)))
        rgb = struct.unpack_from('<HHH', data, 32)
        check([c >> 8 for c in rgb] == [0x12, 0x34, 0x56],
              'the colour cell has %r' % (rgb,))

        # the framebuffer holds the pixel number, not a colour
        x.fill(x.root, pixel, 10, 10, 8, 8)
        got = x.image(x.root, 10, 10, 8, 8)
        check(got[:8] == bytes([pixel]) * 8, 'pixels %r' % got[:8])
        # old GTK 2 programs draw wrong text without RENDER
        check(x.extension('RENDER'), 'no RENDER at depth 8')
        x.close()


def test_depth24(xsdl):
    """Depth 24: TrueColor, and the extensions that programs expect."""
    with Server(xsdl, '-geometry', '640x480x24') as server:
        x = X(server.display)
        check(x.root_depth == 24, 'root depth %d' % x.root_depth)
        check(x.visuals[x.root_visual] == (24, TRUE_COLOR),
              'the default visual is not TrueColor')
        # xdm removes all children of the root window before the login
        # and cannot remove a window that the server made
        check(x.children(x.root) == 0, 'the root window has children')
        for name in ('RANDR', 'RENDER', 'XFIXES', 'DAMAGE', 'Composite',
                     'XInputExtension', 'XKEYBOARD', 'SHAPE', 'SYNC',
                     'XTEST', 'BIG-REQUESTS', 'MIT-SHM', 'DOUBLE-BUFFER'):
            check(x.extension(name), 'no extension ' + name)
        x.fill(x.root, 0x123456, 0, 0, 4, 4)
        got = x.image(x.root, 0, 0, 4, 4)
        check(struct.unpack_from('<I', got)[0] & 0xffffff == 0x123456,
              'pixel %r' % got[:4])
        x.close()


def test_depths(xsdl):
    """The other depths start and have the correct root depth."""
    for depth in (1, 15, 16):
        with Server(xsdl, '-geometry', '200x100', '-depth',
                    str(depth)) as server:
            x = X(server.display)
            check(x.root_depth == depth, 'depth %d gives root depth %d' %
                  (depth, x.root_depth))
            check((x.width, x.height) == (200, 100), 'size')
            x.close()


def test_resize(xsdl):
    """A client changes the size of the screen with RandR."""
    with Server(xsdl, '-geometry', '640x480x8') as server:
        x = X(server.display)
        randr = x.extension('RANDR')
        check(randr, 'no RANDR')
        x.reply(x.send(randr, 0, struct.pack('<II', 1, 1)))    # QueryVersion

        for _ in range(3):
            for want in ((800, 600), (1280, 1024), (320, 240), (640, 480)):
                # GetScreenInfo: the list of sizes
                data = x.reply(x.send(randr, 5, struct.pack('<I', x.root)))
                stamp, config_stamp, count = struct.unpack_from('<IIH', data,
                                                                12)
                sizes = [struct.unpack_from('<HH', data, 32 + 8 * i)
                         for i in range(count)]
                check(want in sizes, 'RandR does not offer %dx%d' % want)
                # SetScreenConfig
                data = x.reply(x.send(randr, 2, struct.pack(
                    '<IIIHHHxx', x.root, stamp, config_stamp,
                    sizes.index(want), 1, 0)))
                check(data[1] == 0, 'SetScreenConfig status %d' % data[1])
                check(x.geometry(x.root) == want,
                      'the root window is %r, not %r' %
                      (x.geometry(x.root), want))
                # the new framebuffer works, also in the last pixel
                x.fill(x.root, 9, want[0] - 4, want[1] - 4, 4, 4)
                got = x.image(x.root, want[0] - 4, want[1] - 4, 4, 4)
                check(got[:4] == b'\x09' * 4, 'pixels after the resize')
        x.close()
        # a new client sees the last size
        x = X(server.display)
        check((x.width, x.height) == (640, 480), 'size for a new client')
        x.close()


def test_many_clients(xsdl):
    """Clients come and go; the server stays and stops cleanly."""
    with Server(xsdl, '-geometry', '320x240x8') as server:
        clients = [X(server.display) for _ in range(20)]
        for i, x in enumerate(clients):
            x.fill(x.root, i, i * 4, 0, 4, 4)
            x.sync()
        for x in clients[::2]:
            x.close()
        for x in clients[1::2]:
            x.sync()
            x.close()
        x = X(server.display)
        x.sync()
        x.close()
        check(server.proc.poll() is None, 'the server stopped')
        code = server.stop()
        check(code == 0, 'exit status %r at stop' % code)


def test_big_endian(xsdl):
    """A client with the other byte order: old UNIX computers have it."""
    with Server(xsdl, '-geometry', '320x240x24') as server:
        # Xsdl permits these clients by default
        x = X(server.display, order='>', timeout=5)
        check((x.width, x.height, x.root_depth) == (320, 240, 24),
              'the screen is %dx%d depth %d' % (x.width, x.height,
                                                x.root_depth))
        x.fill(x.root, 0x123456, 0, 0, 4, 4)
        got = x.image(x.root, 0, 0, 4, 4)
        check(got[1:4] == b'\x12\x34\x56' or got[:3] == b'\x56\x34\x12',
              'pixel %r' % got[:4])
        x.close()

    # the option sets this to off
    with Server(xsdl, '-geometry', '320x240x24',
                '-byteswappedclients') as server:
        try:
            X(server.display, order='>', timeout=5).close()
            refused = False
        except RuntimeError:
            refused = True
        check(refused, '-byteswappedclients did not refuse the client')
        X(server.display).close()


SELECTION_REQUEST, SELECTION_NOTIFY, PROPERTY_NOTIFY = 30, 31, 28
PROPERTY_CHANGE_MASK = 1 << 22


def serve_selection(x, text, utf8, targets, count=2):
    """Answer the conversion requests for a selection that x owns."""
    for _ in range(count):
        ev = x.event(SELECTION_REQUEST, 10)
        _time, _owner, requestor, selection, target, prop = \
            x.unpack('IIIIII', ev, 4)
        if target == targets:
            x.change_property(requestor, prop, 4, 32,
                              x.pack('II', targets, utf8), 2)
        elif target == utf8:
            x.change_property(requestor, prop, utf8, 8, text, len(text))
        else:
            prop = 0
        x.send(25, 0, x.pack('II', requestor, 0) + x.pack(
            'BxxxIIIII', SELECTION_NOTIFY, 0, requestor, selection, target,
            prop) + b'\0' * 8)
        x.sync()
        if target == utf8:
            return
    raise RuntimeError('the server did not ask for the text')


def paste(x, selection, target, incr):
    """Get the text of a selection, as a requestor does (ICCCM)."""
    window = x.window(PROPERTY_CHANGE_MASK)
    prop = x.atom('XSDL_TEST')
    x.send(24, 0, x.pack('IIIII', window, selection, target, prop, 0))
    ev = x.event(SELECTION_NOTIFY, 10)
    check(x.unpack('I', ev, 20)[0] == prop, 'the conversion was refused')
    kind, _fmt, data = x.get_property(window, prop, delete=True)
    if kind != incr:
        return data, False
    data = b''
    while True:                 # each part comes after the delete
        while True:
            ev = x.event(PROPERTY_NOTIFY, 10)
            if x.unpack('II', ev, 4) == (window, prop) and ev[16] == 0:
                break
        _kind, _fmt, part = x.get_property(window, prop, delete=True)
        if not part:
            return data, True
        data += part


def test_clipboard(xsdl):
    """Copy and paste: an X program to the host and back to an X program."""
    if sys.platform == 'win32':
        raise Skip('not for Windows')
    with Server(xsdl, '-geometry', '320x240x24', headless=False) as server:
        for text in ('Xsdl \u2713 clipboard'.encode(),
                     bytes(range(0x20, 0x7f)) * 2200):  # 209 kB: in parts
            a = X(server.display)
            clipboard, utf8, targets, incr = (
                a.atom('CLIPBOARD'), a.atom('UTF8_STRING'),
                a.atom('TARGETS'), a.atom('INCR'))
            owner = a.window()
            # the X program "copies": the server asks for the text and
            # gives it to the host
            a.send(22, 0, a.pack('III', owner, clipboard, 0))
            a.sync()
            serve_selection(a, text, utf8, targets)
            a.sync()
            time.sleep(0.3)     # the server gets the property and the text
            a.close()           # the program stops: the host has the text

            b = X(server.display)
            # xdm removes all children of the root window before the
            # login. It cannot remove a window that the server made.
            check(b.children(b.root) == 0, 'the root window has children')
            end = time.time() + 10
            while True:         # the server becomes the owner
                data = b.reply(b.send(23, 0, b.pack('I', clipboard)))
                if b.unpack('I', data, 8)[0]:
                    break
                check(time.time() < end, 'the host text did not come back')
                time.sleep(0.05)
            got, parts = paste(b, clipboard, utf8, incr)
            check(got == text, 'paste gives %d bytes, not %d: %r' %
                  (len(got), len(text), got[:40]))
            check(parts == (len(text) > 128 * 1024),
                  'INCR was %sused for %d bytes' %
                  ('' if parts else 'not ', len(text)))
            # the list of formats
            data, _ = paste(b, clipboard, targets, incr)
            atoms = struct.unpack('<%dI' % (len(data) // 4), data)
            check(utf8 in atoms and 31 in atoms, 'TARGETS: %r' % (atoms,))
            b.close()


TESTS = [test_depth8, test_depth24, test_depths, test_resize,
         test_many_clients, test_big_endian, test_clipboard]


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    xsdl = sys.argv[1]
    only = sys.argv[2:]
    failed = skipped = 0
    for test in TESTS:
        name = test.__name__[5:]
        if only and name not in only:
            continue
        start = time.time()
        try:
            test(xsdl)
            print('ok      %-14s %.1f s' % (name, time.time() - start))
        except Skip as reason:
            skipped += 1
            print('skip    %-14s %s' % (name, reason))
        except Exception as error:      # pylint: disable=broad-except
            failed += 1
            print('FAILED  %-14s %s: %s' % (name, type(error).__name__,
                                            error))
        sys.stdout.flush()
    if failed:
        sys.exit(1)
    if skipped == len(TESTS):
        sys.exit(77)


if __name__ == '__main__':
    main()
