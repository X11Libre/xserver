# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>
# MinGW32 cross-builder image. The Dockerfile and all scripts that define or
# resolve cross dependencies participate in the content-addressed image tag.
FROM ubuntu:26.04

LABEL org.opencontainers.image.source="https://github.com/X11Libre/xserver"

ENV DEBIAN_FRONTEND=noninteractive
COPY .github/scripts /src/.github/scripts
WORKDIR /src

RUN apt-get update && apt-get install -y --no-install-recommends \
        bison flex mingw-w64-tools gcc-mingw-w64 gcc-mingw-w64-i686 libz-mingw-w64-dev \
    && bash .github/scripts/ubuntu/install-pkg.sh \
    && rm -rf /var/lib/apt/lists/*

RUN .github/scripts/mingw32/cross-prereqs-build.sh i686-w64-mingw32
