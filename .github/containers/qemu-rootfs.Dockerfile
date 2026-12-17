# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>

FROM scratch
LABEL org.opencontainers.image.source="https://github.com/X11Libre/xserver"
LABEL org.opencontainers.image.description="Reusable Debian QEMU user-mode build rootfs archive for X11Libre CI"
COPY rootfs.tar /rootfs.tar
