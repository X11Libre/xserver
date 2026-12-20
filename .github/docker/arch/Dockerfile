# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>
# Preinstall the Xserver PKGBUILD dependencies into the base image consumed
# by callmetango/archlinux-build-package-action.
FROM archlinux:multilib-devel

LABEL org.opencontainers.image.source="https://github.com/X11Libre/xserver"

RUN pacman -Syu --needed --noconfirm \
    git pacman-contrib \
    libepoxy libpciaccess libunwind libx11 libxaw libxcvt libxfont2 libxi \
    libxkbfile libxmu libxrender libxres libxshmfence libxtst libxv \
    mesa mesa-libgl meson pixman systemd xcb-util xcb-util-image \
    xcb-util-keysyms xcb-util-renderutil xcb-util-wm xorg-font-util \
    xorg-util-macros xorg-xkbcomp xorgproto xtrans \
    && pacman -Scc --noconfirm
