# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>
# AlmaLinux 10 dependency image for the RHEL-compatible CI build.
FROM almalinux:10

LABEL org.opencontainers.image.source="https://github.com/X11Libre/xserver"

COPY .github/scripts/rhel/install-pkg.sh /usr/local/src/install-pkg.sh
RUN sh /usr/local/src/install-pkg.sh && dnf clean all && rm -rf /var/cache/dnf
