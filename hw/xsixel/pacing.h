/*
 * SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright (C) 2026 by the Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum {
    XSIXEL_FAST_FRAME_MS = 34,
    XSIXEL_SLOW_FRAME_MS = 67,
    XSIXEL_FRAME_WINDOW = 2,
    XSIXEL_ACK_TIMEOUT_MS = 3000,
    XSIXEL_MAX_FRAME_ID = 999999
};

struct xsixel_pacing {
    uint32_t last_frame;
    unsigned interval, sequence, outstanding, recovery_frames;
    struct {
        unsigned id;
        uint32_t started;
    } inflight[XSIXEL_FRAME_WINDOW];
};

uint32_t xsixel_frame_delay(struct xsixel_pacing *pacing, uint32_t now);
unsigned xsixel_begin_frame(struct xsixel_pacing *pacing, uint32_t now, bool feedback);
bool xsixel_ack_frame(struct xsixel_pacing *pacing, unsigned id);
