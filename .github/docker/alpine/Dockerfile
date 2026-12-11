# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>
# Alpine xserver CI builder image. Keep package declarations in install-pkg.sh;
# both files participate in the content-addressed image tag.
FROM alpine:3.23

LABEL org.opencontainers.image.source="https://github.com/X11Libre/xserver"

COPY .github/scripts/alpine/install-pkg.sh /usr/local/src/install-pkg.sh
RUN chmod +x /usr/local/src/install-pkg.sh && /usr/local/src/install-pkg.sh
