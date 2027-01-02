#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>
#
# Build the X server inside an OpenIndiana (illumos) VM. Mirrors the BSD
# run-xserver-build.sh scripts: install deps, then meson setup/compile/install.
#

set -e

phase() {
    printf '[%s] %s\n' "$(date -u '+%Y-%m-%dT%H:%M:%SZ')" "$*"
}

# The VM action runs this script over SSH. Always request a clean guest
# shutdown when the script exits so the SSH session and QEMU do not linger.
shutdown_vm() {
    phase "requesting VM shutdown"
    nohup shutdown -y -i5 -g0 >/dev/null 2>&1 &
}
trap shutdown_vm EXIT

# Bound long-running guest commands and keep the SSH action log alive. Kill
# the whole command process group on timeout, not just the Meson parent.
run_with_timeout() {
    timeout_seconds=$1
    shift
    python3 - "$timeout_seconds" "$@" <<'PY'
import os
import signal
import subprocess
import sys
import time

timeout = int(sys.argv[1])
command = sys.argv[2:]
started = time.monotonic()
process = subprocess.Popen(command, start_new_session=True)
deadline = started + timeout

while True:
    remaining = deadline - time.monotonic()
    if remaining <= 0:
        print(f"Command timed out after {timeout} seconds: {' '.join(command)}", flush=True)
        try:
            os.killpg(process.pid, signal.SIGTERM)
        except ProcessLookupError:
            pass
        try:
            process.wait(timeout=30)
        except subprocess.TimeoutExpired:
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            process.wait()
        sys.exit(124)
    try:
        status = process.wait(timeout=min(60, remaining))
        sys.exit(status if status >= 0 else 128 - status)
    except subprocess.TimeoutExpired:
        elapsed = int(time.monotonic() - started)
        print(f"Command still running after {elapsed}s: {' '.join(command)}", flush=True)
PY
}

if [ ! -f /etc/xserver-ci-deps-ready ]; then
    phase "dependency installation: begin"
    ./.github/scripts/solaris/install-pkg.sh
    phase "dependency installation: complete"
else
    phase "dependency installation: skipped (prepared-image marker present)"
fi

phase "xserver build: begin"

PATH="/usr/bin:/usr/sbin:/sbin:$PATH"
export PATH

# OpenIndiana installs into the standard /usr layout; build 64-bit (the illumos
# gcc still defaults to 32-bit) and point pkg-config at the amd64 .pc dir plus
# the noarch share/pkgconfig (xorgproto protocol files).
CFLAGS="-m64 ${CFLAGS:-}"
LDFLAGS="-m64 ${LDFLAGS:-}"
PKG_CONFIG_PATH="/usr/lib/amd64/pkgconfig:/usr/lib/pkgconfig:/usr/share/pkgconfig:${PKG_CONFIG_PATH:-}"
export CFLAGS LDFLAGS PKG_CONFIG_PATH

export MESON_BUILDDIR=_build

phase "remove previous build directory: begin"
run_with_timeout 300 rm -rf "$MESON_BUILDDIR"
phase "remove previous build directory: complete"
phase "Meson setup: begin"
run_with_timeout 600 meson setup "$MESON_BUILDDIR" $MESON_ARGS
phase "Meson setup: complete"
phase "Meson configure: begin"
run_with_timeout 300 meson configure "$MESON_BUILDDIR"
phase "Meson configure: complete"
phase "Meson compile: begin"
run_with_timeout 2700 meson compile -v -C "$MESON_BUILDDIR" --jobs=2
phase "Meson compile: complete"
# tests not wired up for this platform yet
# meson test -C "$MESON_BUILDDIR" --print-errorlogs $MESON_TEST_ARGS
phase "Meson install: begin"
run_with_timeout 600 meson install --no-rebuild -C "$MESON_BUILDDIR" $MESON_INSTALL_ARGS
phase "Meson install: complete"

printf 'success\n' > .ci-vm-build-success
phase "xserver build: success"
