#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>

set -eu

os=$1
release=$2
action_commit=$3
builder_version=$4
shift 4

tmp=$(mktemp)
trap 'rm -f "$tmp"' EXIT HUP INT TERM
{
    printf '%s\n' \
        "os=$os" \
        "release=$release" \
        "vmactions=$action_commit" \
        "anyvm-builder=$builder_version" \
        "image-format=4" \
        "prepared-image-mode=writable-data-dir-v2" \
        "refresh-month=$(date -u +%Y-%m)"
    sha256sum "$@"
} > "$tmp"
sha256sum "$tmp" | awk '{print $1}'
