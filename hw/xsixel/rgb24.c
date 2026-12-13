/*
 * SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright (C) 2026 by the Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 */
#include "rgb24.h"
#include <stdlib.h>
#include <zlib.h>

/* One zlib stream per rectangle, followed by ST. Unpadded base64 keeps the
 * compressed bytes transparent to PTYs, including C0 and C1 controls. */
int
xsixel_write_rgb24(FILE *out, int x, int y, int width, int height,
                   const unsigned char *rgb)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (width < 1 || height < 1 || x < 0 || y < 0 ||
        x > XSIXEL_RGB_LIMIT - width || y > XSIXEL_RGB_LIMIT - height)
        return 0;
    uLong length = (uLong)width * height * 3;
    uLongf compressed = compressBound(length);
    unsigned char *bytes = malloc(compressed);
    if (!bytes) return 0;
    if (compress2(bytes, &compressed, rgb, length, Z_BEST_SPEED) != Z_OK ||
        compressed > xsixel_rgb24_compressed_limit(length)) {
        free(bytes);
        return 0;
    }
    fprintf(out, "\033P=1;%d;%d;%d;%d;%lur", x, y, width, height, (unsigned long)compressed);
    unsigned bits = 0, count = 0;
    for (uLong i = 0; i < compressed; ++i) {
        bits = (bits << 8) | bytes[i];
        count += 8;
        while (count >= 6) {
            count -= 6;
            putc(alphabet[(bits >> count) & 63], out);
        }
    }
    if (count) putc(alphabet[(bits << (6 - count)) & 63], out);
    free(bytes);
    return fputs("\033\\", out) >= 0 && !ferror(out);
}
