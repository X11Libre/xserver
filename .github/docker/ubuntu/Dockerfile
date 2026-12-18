# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>
# Base image for the ubuntu xserver / SDK / driver builds.
#
# Bakes in everything those jobs install before building the xserver itself:
#   - the apt build dependencies (.github/scripts/ubuntu/install-pkg.sh)
#   - the from-source prereqs that are otherwise rebuilt/actions-cached each run
#     (.github/scripts/ubuntu/install-prereq.sh: rendercheck, libxcvt,
#      xorgproto, xts, piglit, goxproto)
#
# So CI jobs based on this image skip apt + the prereq build/restore entirely
# and go straight to building the xserver. This is step 1 of the driver-pipeline
# rework; later steps build the xserver+SDK on top of it and feed the driver
# builds from a per-commit image instead of the eviction-prone actions/cache.
#
# Built + pushed to GHCR by the ubuntu-deps-image job in
# .github/workflows/build-xserver.yml. The image tag fingerprints this Dockerfile
# and every script copied below, including their tracked file modes and paths.
FROM ubuntu:26.04

ENV DEBIAN_FRONTEND=noninteractive
# Stable, documented locations for the baked prereqs; consuming jobs point
# X11_PREFIX / X11_BUILD_DIR (and PKG_CONFIG_PATH) here.
ENV X11_PREFIX=/opt/x11
ENV X11_BUILD_DIR=/opt/x11-build

# Copy only the scripts used by the image build. The fingerprint covers
# the Dockerfile and every copied input, so unrelated workflow/action changes
# do not trigger an unnecessary image rebuild.
COPY .github/scripts/ubuntu/install-pkg.sh /src/.github/scripts/ubuntu/install-pkg.sh
COPY .github/scripts/ubuntu/install-prereq.sh /src/.github/scripts/ubuntu/install-prereq.sh
COPY .github/scripts/conf.sh /src/.github/scripts/conf.sh
COPY .github/scripts/util.sh /src/.github/scripts/util.sh
COPY .github/scripts/git-smart-checkout.sh /src/.github/scripts/git-smart-checkout.sh
WORKDIR /src

# apt build dependencies (same list the ubuntu-install-pkg action uses)
RUN apt-get update && \
    bash ./.github/scripts/ubuntu/install-pkg.sh && \
    rm -rf /var/lib/apt/lists/*

# from-source prereqs (rendercheck, libxcvt, xorgproto, xts, piglit,
# goxproto) — installed into $X11_PREFIX, sources/test trees kept in
# $X11_BUILD_DIR (piglit/goxproto/xts are used directly from there at test time)
RUN ./.github/scripts/ubuntu/install-prereq.sh
