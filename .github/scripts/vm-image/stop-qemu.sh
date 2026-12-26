#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>

set -eu

# The guest run step requests a clean poweroff. Give QEMU time to flush and
# exit on its own before falling back to terminating the host process.
i=0
while pgrep -f 'qemu-system-' >/dev/null 2>&1; do
    i=$((i + 1))
    if [ "$i" -ge 180 ]; then
        echo "Timed out waiting for the guest to power off; terminating QEMU." >&2
        pkill -TERM -f 'qemu-system-' 2>/dev/null || true
        i=0
        while pgrep -f 'qemu-system-' >/dev/null 2>&1; do
            i=$((i + 1))
            if [ "$i" -ge 30 ]; then
                pkill -KILL -f 'qemu-system-' 2>/dev/null || true
                break
            fi
            sleep 1
        done
        break
    fi
    sleep 1
done
