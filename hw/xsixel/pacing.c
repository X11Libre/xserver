/*
 * SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright (C) 2026 by the Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 */
#include "pacing.h"

bool
xsixel_ack_frame(struct xsixel_pacing *pacing, unsigned id)
{
    for (unsigned i = 0; i < pacing->outstanding; ++i) {
        if (pacing->inflight[i].id == id) {
            unsigned acknowledged = i + 1;
            pacing->outstanding -= acknowledged;
            for (unsigned j = 0; j < pacing->outstanding; ++j)
                pacing->inflight[j] = pacing->inflight[j + acknowledged];
            return true;
        }
    }
    return false;
}

uint32_t
xsixel_frame_delay(struct xsixel_pacing *pacing, uint32_t now)
{
    uint32_t elapsed = now - pacing->last_frame;
    if (elapsed < pacing->interval)
        return pacing->interval - elapsed;
    if (pacing->outstanding == XSIXEL_FRAME_WINDOW) {
        pacing->interval = XSIXEL_SLOW_FRAME_MS;
        pacing->recovery_frames = 0;
        uint32_t age = now - pacing->inflight[0].started;
        if (age < XSIXEL_ACK_TIMEOUT_MS)
            return XSIXEL_ACK_TIMEOUT_MS - age;
        /* Missing feedback must not freeze the session. Reclaim one slot. */
        xsixel_ack_frame(pacing, pacing->inflight[0].id);
    }
    return elapsed < pacing->interval ? pacing->interval - elapsed : 0;
}

unsigned
xsixel_begin_frame(struct xsixel_pacing *pacing, uint32_t now, bool feedback)
{
    pacing->last_frame = now;
    if (!pacing->interval)
        pacing->interval = XSIXEL_FAST_FRAME_MS;
    if (pacing->interval > XSIXEL_FAST_FRAME_MS && ++pacing->recovery_frames == 8) {
        pacing->interval -= 4;
        if (pacing->interval < XSIXEL_FAST_FRAME_MS)
            pacing->interval = XSIXEL_FAST_FRAME_MS;
        pacing->recovery_frames = 0;
    }
    if (!feedback)
        return 0;

    if (++pacing->sequence > XSIXEL_MAX_FRAME_ID)
        pacing->sequence = 1;
    unsigned slot = pacing->outstanding++;
    pacing->inflight[slot].id = pacing->sequence;
    pacing->inflight[slot].started = now;
    return pacing->sequence;
}
