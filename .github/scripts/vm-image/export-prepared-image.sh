#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>

set -eu

os=$1
builder_version=$2
release=$3
context=$4
data_dir="${VM_IMAGE_DATA_DIR:-$RUNNER_TEMP/vmactions-data}"
cache_dir="${VM_IMAGE_CACHE_DIR:-$RUNNER_TEMP/vmactions-cache}"
image_rel="$os/v$builder_version/$os-$release.qcow2"
# data-dir is the writable disk used by the first boot and the prepared
# disk used by the action's snapshot reboot. cache-dir starts as a pristine
# base-image copy; do not export it unless it matches data-dir.
# A cache-after-prepare hit boots the prepared qcow2 directly from cache-dir
# in snapshot mode; no writable data-dir copy is created in that case.
src="$data_dir/$image_rel"
cache_src="$cache_dir/$image_rel"
if [ ! -s "$src" ]; then
    src="$cache_src"
fi
if [ ! -s "$src" ]; then
    echo "Prepared VM image missing from data and cache directories: $data_dir/$image_rel" >&2
    exit 1
fi

test -s "$src"
# vmactions leaves its verification VM running; never inspect or export a live qcow2.
sh ./.github/scripts/vm-image/stop-qemu.sh
echo "Prepared VM image source: $src"
qemu-img --version
qemu-img info "$src"
qemu-img check "$src"
if [ -s "$cache_src" ]; then
    echo "AnyVM base/cache image (diagnostic only): $cache_src"
    qemu-img info "$cache_src"
    if ! qemu-img compare "$src" "$cache_src"; then
        echo "Prepared disk differs from AnyVM base/cache image, as expected after preparation."
    fi
fi
# Preserve the prepared qcow2 byte-for-byte. Re-encoding with qemu-img
# adds another variable to the independent boot test and is not needed here.
mkdir -p "$context"
tmp="$context/vm-image.qcow2.tmp"
cp -- "$src" "$tmp"
cmp -s "$src" "$tmp"
qemu-img info "$tmp"
qemu-img check "$tmp"
mv "$tmp" "$context/vm-image.qcow2"
sha256sum "$context/vm-image.qcow2" | cut -d' ' -f1 > "$context/vm-image.qcow2.sha256"
