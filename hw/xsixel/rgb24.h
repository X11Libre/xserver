/*
 * SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright (C) 2026 by the Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 */
#pragma once
#include <stdio.h>
enum { XSIXEL_RGB_LIMIT = 4096 };
/* The wire bound must be independent of the local zlib implementation. */
static inline size_t xsixel_rgb24_compressed_limit(size_t raw_bytes)
{
    return raw_bytes + raw_bytes / 4 + 128;
}
int xsixel_write_rgb24(FILE *out, int x, int y, int width, int height,
                       const unsigned char *rgb);
