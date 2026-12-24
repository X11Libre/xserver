#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>

set -euo pipefail

: "${DISPLAY:?GPU-backed Xorg DISPLAY is required}"
: "${MESON_BUILDDIR:?MESON_BUILDDIR is required}"
: "${HDR_INTEROP_LOG:?HDR_INTEROP_LOG is required}"

build=${MESON_BUILDDIR}
client="$build/test/iris-xephyr-hdr-client"
consumer="$build/test/iris-xephyr-hdr-consumer"
server="$build/hw/kdrive/ephyr/Xephyr-hdr-integration-test"
simple_xinit="$build/test/simple-xinit"

for binary in "$client" "$consumer" "$server" "$simple_xinit"; do
    if [[ ! -x "$binary" ]]; then
        echo "Missing HDR integration binary: $binary" >&2
        exit 1
    fi
done

mkdir -p "$(dirname "$HDR_INTEROP_LOG")"
unset LIBGL_ALWAYS_SOFTWARE GALLIUM_DRIVER
export IRIS_XEPHYR_HDR_REQUIRE_DMA=1
export IRIS_XEPHYR_HDR_CONSUMER="$consumer"
machine=$(gcc -dumpmachine)
prefix=${X11_PREFIX:-/opt/x11}
export LD_LIBRARY_PATH="$prefix/lib/$machine:$prefix/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

status=0
timeout 90s "$simple_xinit" "$client" -- "$server" \
    -glamor -schedMax 2000 -screen 640x480x24 \
    >"$HDR_INTEROP_LOG" 2>&1 || status=$?
cat "$HDR_INTEROP_LOG"
if ((status != 0)); then
    echo "HDR hardware integration exited with status $status" >&2
    exit "$status"
fi

if ! grep -Fq 'Xephyr HDR producer:' "$HDR_INTEROP_LOG" ||
   ! grep -Fq 'HDR consumer: GL_VENDOR=' "$HDR_INTEROP_LOG"; then
    echo "Producer/consumer EGL diagnostics are incomplete" >&2
    exit 1
fi

if grep -Eiq 'GL_RENDERER=.*(llvmpipe|softpipe|swrast|software rasterizer)' "$HDR_INTEROP_LOG"; then
    echo "Software renderer detected; this is not a hardware interoperability pass" >&2
    exit 1
fi

producer_node=$(sed -n 's/.*DRM render node \(\/dev\/dri\/renderD[0-9][0-9]*\).*/\1/p' "$HDR_INTEROP_LOG" | head -n 1)
consumer_node=$(sed -n 's/.*HDR consumer: DISPLAY=.*DRM node \(\/dev\/dri\/renderD[0-9][0-9]*\).*/\1/p' "$HDR_INTEROP_LOG" | head -n 1)
if [[ -z "$producer_node" || -z "$consumer_node" ]]; then
    echo "Producer/consumer did not both report a DRM render node" >&2
    exit 1
fi
if [[ "$producer_node" != "$consumer_node" ]]; then
    echo "Producer used $producer_node but consumer used $consumer_node" >&2
    exit 1
fi

if ! grep -Fxq 'ok 2 - independent EGL DMA-BUF import and bidirectional native-fence handoff' "$HDR_INTEROP_LOG"; then
    echo "The strict DMA-BUF and bidirectional native-fence TAP assertion did not pass" >&2
    exit 1
fi

printf 'HDR hardware interoperability passed on %s.\n' "$producer_node"
