/*
 * SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright (C) 2026 by the Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 */
#include "pacing.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "line %d: %s\n", __LINE__, #condition); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

int main(void)
{
    struct xsixel_pacing pacing = {0};
    CHECK(!xsixel_frame_delay(&pacing, UINT32_MAX - 10));
    CHECK(!xsixel_begin_frame(&pacing, UINT32_MAX - 10, false));
    CHECK(xsixel_frame_delay(&pacing, 5) == 18);
    CHECK(!xsixel_frame_delay(&pacing, 23));
    CHECK(pacing.outstanding == 0);

    pacing = (struct xsixel_pacing){0};
    unsigned first = xsixel_begin_frame(&pacing, 0, true);
    CHECK(xsixel_frame_delay(&pacing, 33) == 1);
    CHECK(!xsixel_frame_delay(&pacing, 34));
    unsigned second = xsixel_begin_frame(&pacing, 34, true);
    CHECK(first && second != first);
    CHECK(xsixel_frame_delay(&pacing, 68) == XSIXEL_ACK_TIMEOUT_MS - 68);
    CHECK(!xsixel_ack_frame(&pacing, second + 1));
    CHECK(xsixel_ack_frame(&pacing, first));
    CHECK(!xsixel_ack_frame(&pacing, first));
    CHECK(xsixel_frame_delay(&pacing, 68) == 33);
    CHECK(!xsixel_frame_delay(&pacing, 101));
    unsigned third = xsixel_begin_frame(&pacing, 101, true);
    CHECK(xsixel_ack_frame(&pacing, third));
    CHECK(pacing.outstanding == 0);

    uint32_t now = 101;
    for (unsigned i = 0; i < 80; ++i) {
        uint32_t delay = xsixel_frame_delay(&pacing, now);
        CHECK(delay >= XSIXEL_FAST_FRAME_MS && delay <= XSIXEL_SLOW_FRAME_MS);
        now += delay;
        CHECK(!xsixel_frame_delay(&pacing, now));
        CHECK(xsixel_ack_frame(&pacing, xsixel_begin_frame(&pacing, now, true)));
    }
    CHECK(xsixel_frame_delay(&pacing, now) == XSIXEL_FAST_FRAME_MS);

    pacing = (struct xsixel_pacing){0};
    first = xsixel_begin_frame(&pacing, 0, true);
    second = xsixel_begin_frame(&pacing, XSIXEL_FAST_FRAME_MS, true);
    CHECK(xsixel_frame_delay(&pacing, XSIXEL_ACK_TIMEOUT_MS - 1) == 1);
    CHECK(!xsixel_frame_delay(&pacing, XSIXEL_ACK_TIMEOUT_MS));
    CHECK(pacing.outstanding == 1 && !xsixel_ack_frame(&pacing, first));
    CHECK(xsixel_ack_frame(&pacing, second));
    /* Both sides of the wrap can be outstanding at once. */
    pacing = (struct xsixel_pacing){.sequence = XSIXEL_MAX_FRAME_ID - 1};
    first = xsixel_begin_frame(&pacing, 0, true);
    second = xsixel_begin_frame(&pacing, XSIXEL_FAST_FRAME_MS, true);
    CHECK(first == 999999 && second == 1);
    CHECK(xsixel_ack_frame(&pacing, first));
    CHECK(!xsixel_ack_frame(&pacing, first));
    CHECK(!xsixel_ack_frame(&pacing, 0));
    CHECK(pacing.outstanding == 1 && pacing.inflight[0].id == second);
    CHECK(xsixel_ack_frame(&pacing, second) && !pacing.outstanding);
    return 0;
}
