#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>

set -euo pipefail

if ((EUID != 0)); then
    exec sudo -E "$0" "$@"
fi

command -v modprobe >/dev/null
command -v modetest >/dev/null

module_was_loaded=false
if [[ -d /sys/module/vkms ]]; then
    module_was_loaded=true
fi

cleanup()
{
    if [[ "$module_was_loaded" != true ]]; then
        modprobe -r vkms 2>/dev/null || true
    fi
}
trap cleanup EXIT

modprobe vkms
udevadm settle

printf '%s\n' '=== Kernel and VKMS device'
uname -a
modinfo vkms || true
ls -l /dev/dri

printf '%s\n' '=== Connectors, encoders, CRTCs and planes'
modetest -M vkms -e -c -p

connector_id=$(modetest -M vkms -c | awk '$3 == "connected" { print $1; exit }')
if [[ -z "$connector_id" ]]; then
    echo "VKMS exposes no connected connector" >&2
    exit 1
fi

run_pageflip()
{
    local label=$1
    shift
    local output

    printf '=== %s pageflip test on connector %s\n' "$label" "$connector_id"
    if ! output=$(sleep 4 | timeout 10s modetest -M vkms "$@" 2>&1); then
        printf '%s\n' "$output" >&2
        return 1
    fi
    printf '%s\n' "$output"
    if ! grep -Eq 'freq: [0-9]' <<<"$output"; then
        echo "$label pageflip test produced no vblank/pageflip frequency report" >&2
        return 1
    fi
}

run_pageflip legacy -s "$connector_id:#0" -v
run_pageflip atomic -a -s "$connector_id:#0" -v

printf '%s\n' 'VKMS legacy and atomic modeset/pageflip tests passed.'
