#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>

set -e

# Non-login SSH shells on FreeBSD may omit /usr/local/bin from PATH.
export PATH="/usr/local/bin:/usr/local/sbin:$PATH"

echo "--> running xserver build ...."
if ! command -v meson >/dev/null 2>&1; then
    echo "--> prepared VM image lacks Meson; installing FreeBSD build dependencies"
    ./.github/scripts/freebsd/install-pkg.sh
fi
command -v meson
export MESON_BUILDDIR=_build

CFLAGS="$CFLAGS -Wno-typedef-redefinition"

rm -rf "$MESON_BUILDDIR"
meson setup "$MESON_BUILDDIR" $MESON_ARGS
meson configure "$MESON_BUILDDIR"
meson compile -v -C "$MESON_BUILDDIR" $jobcount $ninja_args
# tests not working yet
# meson test -C "$MESON_BUILDDIR" --print-errorlogs $MESON_TEST_ARGS
meson install --no-rebuild  -C "$MESON_BUILDDIR" $MESON_INSTALL_ARGS
# making trouble w/ git tree copied into the VM
# meson dist -C "$MESON_BUILDDIR" $MESON_DIST_ARGS

printf 'success\n' > .ci-vm-build-success
