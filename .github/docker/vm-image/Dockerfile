# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>
# Transport image for a prepared VM qcow2. The actual VM image is built by
# vmactions and stored here as an opaque artifact for cross-branch reuse.
FROM scratch

LABEL org.opencontainers.image.source="https://github.com/X11Libre/xserver"
COPY vm-image.qcow2 /vm-image.qcow2
