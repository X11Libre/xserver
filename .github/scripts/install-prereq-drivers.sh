#!/bin/bash

# libdrm main with omap, for xf86-video-omap; everything else uses Ubuntu's libdrm
# (the mirror's master branch is stale, so build main)

set -e

. .github/scripts/util.sh

mkdir -p $X11_BUILD_DIR
cd $X11_BUILD_DIR
build_meson   drm               $(fdo_mirror drm)                          main             -Domap=enabled
