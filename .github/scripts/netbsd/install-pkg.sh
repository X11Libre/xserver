#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>

set -ex

. .github/scripts/util.sh

export PATH="$PATH:/usr/sbin:/sbin:/usr/local/sbin"

NETBSD_RELEASE="11.0"
NETBSD_ARCH="amd64"
# Keep the release, architecture and quarterly branch selected by the VM
# image, but do not assume its CDN hostname is reachable from the runner.
pkg_repos=$(sed -n 's/^PKG_PATH=//p' /etc/pkg_install.conf | tail -n 1)
if [ -z "$pkg_repos" ]; then
    echo "ERROR: no NetBSD package repository configured"
    exit 1
fi

# Strip the configured host and try the official pkgsrc mirrors with the
# exact same package tree. A repository is usable only if its summary can
# actually be fetched.
pkg_repo=${pkg_repos%%;*}
case "$pkg_repo" in
    https://*) pkg_path=${pkg_repo#https://*/} ;;
    *)
        echo "ERROR: unexpected NetBSD PKG_PATH: $pkg_repo"
        exit 1
        ;;
esac
if [ -z "$pkg_path" ] || [ "$pkg_path" = "$pkg_repo" ]; then
    echo "ERROR: cannot extract package path from PKG_PATH: $pkg_repo"
    exit 1
fi

PKGSRC_MIRRORS="
https://ftp.NetBSD.org
https://mirrorservice.org/sites/ftp.netbsd.org
https://ftp.jaist.ac.jp
https://mirror.planetunix.net
https://cdn.NetBSD.org
"

selected_repo=
for base in $PKGSRC_MIRRORS; do
    url="$base/$pkg_path"
    echo "Checking NetBSD package repository $url"
    if ! ftp -o /dev/null -q 30 "$url/pkg_summary.gz"; then
        echo "Repository unavailable: $url"
        continue
    fi

    if ! command -v pkgin >/dev/null 2>&1; then
        echo "Installing pkgin from $url..."
        if ! PKG_PATH="$url" pkg_add -v pkgin; then
            echo "Could not install pkgin from $url"
            continue
        fi
    fi

    selected_repo=$url
    break
done

if [ -z "$selected_repo" ]; then
    echo "ERROR: no official NetBSD package mirror serves $pkg_path"
    exit 1
fi

# pkgin must use one working repository; a single stale mirror makes
# pkgin update fail even when another repository is healthy.
unset PKG_PATH
rm -f /usr/pkg/etc/pkgin/repositories.conf
rm -f /etc/pkgin/repositories.conf
mkdir -p /usr/pkg/etc/pkgin
mkdir -p /etc/pkgin
echo "$selected_repo" > /usr/pkg/etc/pkgin/repositories.conf
cp /usr/pkg/etc/pkgin/repositories.conf /etc/pkgin/repositories.conf
unset PKG_REPOS

echo "Updating pkgin from $selected_repo"
pkgin update

# X11 binary sets
SETS_MIRRORS="
https://ftp.netbsd.org/pub/NetBSD/NetBSD-$NETBSD_RELEASE/$NETBSD_ARCH/binary/sets
https://ftp.us.netbsd.org/pub/NetBSD/NetBSD-$NETBSD_RELEASE/$NETBSD_ARCH/binary/sets
https://cdn.netbsd.org/pub/NetBSD/NetBSD-$NETBSD_RELEASE/$NETBSD_ARCH/binary/sets
"

echo "Downloading and installing X11 sets..."
for i in xbase xetc xfont xcomp xserver; do
    ok=0
    for urlbase in $SETS_MIRRORS; do
        url="$urlbase/$i.tar.xz"
        echo "Fetching $url"
        if ftp -o "/$i.tar.xz" -q 60 "$url"; then
            ok=1
            break
        fi
    done
    if [ $ok -ne 1 ]; then
        echo "ERROR: Failed to download $i.tar.xz"
        exit 1
    fi
    tar --unlink -xJf "/$i.tar.xz" -C /
    rm -f "/$i.tar.xz"
done

# Install build dependencies
echo "Installing build dependencies..."
pkgin -y install \
    bash git pkgconf autoconf automake libtool xorgproto meson pixman xtrans \
    libxkbfile libxcvt libpciaccess font-util libepoll-shim libepoxy nettle \
    xkbcomp xcb-util libXcursor libXScrnSaver spice-protocol fontconfig \
    mkfontscale python311 gmake curl || true

mkdir -p "$X11_BUILD_DIR"
cd "$X11_BUILD_DIR"

export X11_INSTALL_PREFIX=/usr/pkg

build_ac xorg-macros $(fdo_mirror xorg-macros) refs/tags/util-macros-1.20.2
build_ac libxcb-wm   $(fdo_mirror libxcb-wm)   refs/tags/xcb-util-wm-0.4.2
