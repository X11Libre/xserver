#!/usr/bin/env python3
# SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
#
# Copyright (C) 2026 by the Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>

"""Exercise Xsixel's startup negotiation through a real PTY."""

import errno
import fcntl
import os
import re
import select
import struct
import subprocess
import sys
import termios
import time


QUERY = b'\x1b[=1s'
DA_QUERY = b'\x1b[c'
STANDARD_REPLIES = b'\x1b[?1016;0$y\x1b[?63;4c'
SIXEL = re.compile(rb'\x1bP[0-9;]*q.*?\x1b\\', re.DOTALL)
RGB = re.compile(rb'\x1bP=1;[0-9;]+r.*?\x1b\\', re.DOTALL)
SELECTION = re.compile(rb'\x1b\[=1;(\d+)s')
FRAME_ID = re.compile(rb'\x1b\[=\d+n')
POINTER = re.compile(rb'\x1bP=1;[0-9;]+p')
GEOMETRY = b'\x1b[=1;256;320;32;20t'
SCROLL = b'\x1b[=1w'


def read_until(pty, output, ready, timeout=5):
    deadline = time.monotonic() + timeout
    while not ready(output):
        left = deadline - time.monotonic()
        if left <= 0 or not select.select([pty], [], [], left)[0]:
            return False
        try:
            data = os.read(pty, 65536)
        except OSError as error:
            if error.errno == errno.EIO:  # Slave closed.
                return False
            raise
        if not data:
            return False
        output.extend(data)
    return True


def connect(binary, switches=(), offer=b'', expected=None, *, rejected=False,
            legacy=False, query=True):
    master, slave = os.openpty()
    try:
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack('HHHH', 20, 32, 256, 320))
        with subprocess.Popen([binary, '-ac', '-nolisten', 'tcp', '-displayfd', '2', *switches],
                              stdin=slave, stdout=slave, stderr=subprocess.PIPE,
                              env={**os.environ, 'TERM': 'xterm'}) as server:
            os.close(slave)
            slave = None
            try:
                output = bytearray()
                assert read_until(master, output, lambda data: DA_QUERY in data), output[:512]
                assert (QUERY in output) == query, output[:512]
                assert (b'\x1b[=1u' in output) == legacy, output[:512]
                os.write(master, offer + STANDARD_REPLIES)
                if rejected:
                    _, errors = server.communicate(timeout=5)
                    assert server.returncode != 0 and b'did not announce SIXEL+' in errors, errors
                    return

                frame = RGB if expected is not None and expected & 1 else SIXEL
                assert read_until(master, output, frame.search), output[:512]
                read_until(master, output, lambda _: False, timeout=0.1)
                assert server.poll() is None
                selection = SELECTION.search(output)
                assert (int(selection[1]) if selection else None) == (None if legacy else expected)
                assert bool(FRAME_ID.search(output)) == bool(expected is not None and expected & 4)
                assert bool(POINTER.search(output)) == bool(expected is not None and expected & 8)
                assert (SCROLL in output) == bool(expected is not None and expected & 2)
                assert (GEOMETRY in output) == bool(expected is not None and expected & (1 | 16))
                if expected is None or not expected & 1:
                    assert not RGB.search(output)
            finally:
                if server.poll() is None:
                    server.terminate()
                    try:
                        server.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        server.kill()
                        server.wait()
    finally:
        if slave is not None:
            os.close(slave)
        os.close(master)


def main(binary):
    full_offer = b'\x1b[=1;31;96s'
    cases = (
        ('plain terminal', {}),
        ('unknown version falls back to SIXEL', {'offer': b'\x1b[=2;31;96s'}),
        ('automatic SIXEL+', {'offer': full_offer, 'expected': 31}),
        ('require SIXEL+', {'switches': ('-sixel-plus',), 'offer': full_offer, 'expected': 31}),
        ('require SIXEL+ on a plain terminal', {'switches': ('-sixel-plus',), 'rejected': True}),
        ('force plain SIXEL', {'switches': ('-sixel', '-rgb24'), 'query': False}),
        ('client selects its features', {'offer': b'\x1b[=1;5;96s', 'expected': 5}),
        ('disable RGB and its scroll dependency', {'switches': ('-no-rgb24',),
                                                   'offer': full_offer, 'expected': 28}),
        ('disable ACKs and their scroll dependency', {'switches': ('-no-frame-acks', '-no-localcursor'),
                                                       'offer': full_offer, 'expected': 17}),
        ('scroll capability with a fixed canvas', {'switches': ('-no-autoresize', '-no-localcursor'),
                                                   'offer': full_offer, 'expected': 7}),
        ('last feature switch wins', {'switches': ('-no-scroll-copy', '-scroll-copy'),
                                      'offer': full_offer, 'expected': 31}),
        ('legacy RGB opt-in', {'switches': ('-rgb24', '-autoresize', '-frame-acks'),
                               'offer': b'\x1b[=1;1w\x1b[=1;96u', 'expected': 31, 'legacy': True}),
    )
    for label, kwargs in cases:
        print(label, flush=True)
        connect(binary, **kwargs)


if __name__ == '__main__':
    main(sys.argv[1])
