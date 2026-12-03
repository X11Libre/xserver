#!/bin/bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>

# libdrm main with omap, for xf86-video-omap; everything else uses Ubuntu's libdrm

set -e

. .github/scripts/util.sh

mkdir -p $X11_BUILD_DIR
cd $X11_BUILD_DIR
build_meson   drm               $(fdo_mirror drm)                          $PKG_LIBDRM_REF   -Domap=enabled
