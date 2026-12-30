#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>

set -euo pipefail

if ((EUID != 0)); then
    exec sudo -E "$0" "$@"
fi

command -v modprobe >/dev/null
command -v modetest >/dev/null
command -v timeout >/dev/null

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
topology=$(modetest -M vkms -e -c -p)
printf '%s\n' "$topology"

connector_id=$(awk '$3 == "connected" { print $1; exit }' <<<"$topology")
crtc_id=$(awk '
    /^CRTCs:/ { in_crtcs = 1; next }
    /^Planes:/ { in_crtcs = 0 }
    in_crtcs && /^[0-9]+[[:space:]]/ { print $1; exit }
' <<<"$topology")
plane_id=$(awk '
    /^Planes:/ { in_planes = 1; next }
    in_planes && /^[0-9]+[[:space:]]/ { plane = $1; type_pending = 0; next }
    in_planes && / type:/ { type_pending = 1; next }
    type_pending && /value:/ {
        if ($NF == 1) {
            print plane
            exit
        }
        type_pending = 0
    }
' <<<"$topology")
mode=$(awk -v id="$connector_id" '
    $1 == id && $3 == "connected" { in_connector = 1; next }
    in_connector && $1 == "#0" { print $2; exit }
    in_connector && /^[0-9]+[[:space:]]/ { exit }
' <<<"$topology")

if [[ -z "$connector_id" || -z "$crtc_id" || -z "$plane_id" || -z "$mode" ]]; then
    printf 'Could not identify VKMS topology (connector=%s crtc=%s primary-plane=%s mode=%s)\n' \
        "$connector_id" "$crtc_id" "$plane_id" "$mode" >&2
    exit 1
fi

if [[ ! "$mode" =~ ^([0-9]+)x([0-9]+)$ ]]; then
    printf 'Unexpected VKMS mode: %s\n' "$mode" >&2
    exit 1
fi
mode_width=${BASH_REMATCH[1]}
mode_height=${BASH_REMATCH[2]}

printf 'Selected connector=%s CRTC=%s primary-plane=%s mode=%s\n' \
    "$connector_id" "$crtc_id" "$plane_id" "$mode"

run_legacy_pageflip()
{
    local output

    printf '=== Legacy vblank pageflip test on connector %s\n' "$connector_id"
    if ! output=$(sleep 4 | timeout 10s modetest -M vkms -s "$connector_id@$crtc_id:#0" -v 2>&1); then
        printf '%s\n' "$output" >&2
        return 1
    fi
    printf '%s\n' "$output"
    if ! grep -Eq 'freq: [0-9]' <<<"$output"; then
        echo "Legacy pageflip test produced no vblank frequency report" >&2
        return 1
    fi
}

run_atomic_plane_updates()
{
    local output

    printf '=== Atomic modeset and primary-plane update test on connector %s\n' "$connector_id"
    if ! output=$(sleep 4 | modetest -M vkms -a \
        -s "$connector_id@$crtc_id:#0" \
        -P "$plane_id@$crtc_id:${mode_width}x${mode_height}" -v 2>&1); then
        printf '%s\n' "$output" >&2
        echo "Atomic plane-update loop failed before clean shutdown" >&2
        return 1
    fi
    printf '%s\n' "$output"
    if grep -Fq 'Atomic Commit failed' <<<"$output"; then
        echo "Atomic plane update reported a failed commit" >&2
        return 1
    fi
    if ! grep -Eq 'freq: [0-9]' <<<"$output"; then
        echo "Atomic plane-update loop produced no successful commit frequency report" >&2
        return 1
    fi
}

run_legacy_pageflip
run_atomic_plane_updates

printf '%s\n' 'VKMS legacy vblank pageflip and atomic modeset/plane-update tests passed.'
