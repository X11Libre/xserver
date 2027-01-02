#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>

set -e

# Proof-of-life markers live in the shared workspace, which vmactions
# synchronizes back to the host after each VM step.
XSBUILD_STARTED="$GITHUB_WORKSPACE/.xsbuild-started"
XSBUILD_COMPLETE="$GITHUB_WORKSPACE/.xsbuild-complete"
XSBUILD_TOKEN="${GITHUB_SHA}:${GITHUB_RUN_ID}:${GITHUB_RUN_ATTEMPT}"
rm -f "$XSBUILD_STARTED" "$XSBUILD_COMPLETE"
# Mark the script start before package installation: setup failures are real
# lane failures, not reasons to retry a VM that did start.
echo "$XSBUILD_TOKEN" > "$XSBUILD_STARTED"

./.github/scripts/DragonFlyBSD/install-pkg.sh

echo "--> running xserver build ...."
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

# Written last: present only if the script completed the full build.
echo "$XSBUILD_TOKEN" > "$XSBUILD_COMPLETE"
