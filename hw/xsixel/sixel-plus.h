/*
 * SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright (C) 2026 by the Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 */
#pragma once

/* Version 1 features, shared by the Xsixel backend and VT client. */
enum {
    SIXEL_PLUS_RGB = 1u << 0,
    SIXEL_PLUS_SCROLL = 1u << 1,
    SIXEL_PLUS_ACKS = 1u << 2,
    SIXEL_PLUS_CURSOR = 1u << 3,
    SIXEL_PLUS_RESIZE = 1u << 4,
    SIXEL_PLUS_ALL = (1u << 5) - 1
};

#define SIXEL_PLUS_QUERY "\033[=1s"
