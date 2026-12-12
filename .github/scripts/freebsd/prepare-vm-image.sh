#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>

set -e

./.github/scripts/freebsd/install-pkg.sh
command -v meson
command -v ninja
command -v git
pkg-config --version
