#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>

set -e

# Bump the action's prepared-cache key and identify this writable-disk mode.
printf 'writable-data-dir-v2\n' > /etc/xserver-ci-image-mode

case "$(uname -s)" in
    DragonFly)
        ./.github/scripts/DragonFlyBSD/install-pkg.sh
        ;;
    NetBSD)
        ./.github/scripts/netbsd/install-pkg.sh
        pkg-config --exists xorg-macros
        pkg-config --exists xcb-ewmh
        ;;
    OpenBSD)
        ./.github/scripts/openbsd/install-pkg.sh
        ;;
    SunOS)
        ./.github/scripts/solaris/install-pkg.sh
        gcc --version
        ;;
    *)
        echo "Unsupported VM image guest: $(uname -s)" >&2
        exit 1
        ;;
esac

command -v meson
command -v ninja
pkg-config --version
# Keep the marker outside /var/tmp: OpenBSD clears that directory on reboot.
: > /etc/xserver-ci-deps-ready
sync
