#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>

set -eu

image=$1
tag=$2
os=$3
builder_version=$4
release=$5
attempts=$6

cid=$(docker create "$image:$tag" /bin/true)
trap 'docker rm -f "$cid" >/dev/null 2>&1 || true' EXIT

attempt=1
while [ "$attempt" -le "$attempts" ]; do
    data_dir="$RUNNER_TEMP/vmactions-data-$os-$attempt"
    image_path="$data_dir/$os/v$builder_version/$os-$release.qcow2"
    mkdir -p "$(dirname "$image_path")"
    docker cp "$cid:/vm-image.qcow2" "$image_path"
    docker cp "$cid:/vm-image.qcow2.sha256" "$image_path.sha256"
    test -s "$image_path"
    expected=$(cat "$image_path.sha256")
    actual=$(sha256sum "$image_path" | cut -d' ' -f1)
    rm -f "$image_path.sha256"
    if [ "$actual" != "$expected" ]; then
        echo "Prepared $os image checksum mismatch for attempt $attempt" >&2
        exit 1
    fi
    qemu-img check "$image_path"
    echo "Prepared $os image for attempt $attempt: $(stat -c %s "$image_path") bytes (sha256 $actual)"
    attempt=$((attempt + 1))
done
