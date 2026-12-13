/*
 * SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright (C) 2026 by the Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 */
#pragma once

#include <stdint.h>
#include <string.h>

enum { max_shift = 96, max_rows = 4096, copies = 4 };

typedef struct {
    int first, rows, shift;
} Span;

static uint32_t fingerprint(const unsigned char *row, int width)
{
    uint32_t code = 2166136261u;
    int count = width < 200 ? width : 200;
    for (int i = 0; i < 24; ++i) {
        const unsigned char *p = row + (i * (count - 1) / 23) * 3;
        code = (code ^ ((uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2])) * 16777619u;
    }
    return code;
}

static Span verified_span(const unsigned char *old, const unsigned char *image, int old_stride,
                          int stride, int height, int shift, Span best)
{
    int first = shift > 0 ? 0 : -shift;
    int limit = shift > 0 ? height - shift : height;
    int run = first, changed = 0;
    for (int row = first; row < limit; ++row) {
        const unsigned char *destination = image + row * stride;
        if (memcmp(destination, old + (row + shift) * old_stride, stride)) {
            run = row + 1;
            changed = 0;
            continue;
        }
        changed += memcmp(destination, old + row * old_stride, stride) != 0;
        int length = row - run + 1;
        if (changed >= 8 && length >= 16 && length * 10 >= height * 3 && length > best.rows)
            best = (Span){run, length, shift};
    }
    return best;
}

static Span search(const unsigned char *old, const unsigned char *image, int old_stride,
                   int width, int height)
{
    Span best = {0};
    if (!old || width < 100 || height < 64 || height > max_rows)
        return best;

    uint32_t prior[max_rows];
    int votes[2 * max_shift + 1] = {0};
    int stride = width * 3;
    for (int row = 0; row < height; ++row)
        prior[row] = fingerprint(old + row * old_stride, width);

    for (int sample = 0; sample < 32; ++sample) {
        int row = sample * (height - 1) / 31;
        uint32_t current = fingerprint(image + row * stride, width);
        if (current == prior[row])
            continue;
        int first = row < max_shift ? 0 : row - max_shift;
        int last = row + max_shift + 1 < height ? row + max_shift + 1 : height;
        for (int source = first; source < last; ++source)
            votes[max_shift + source - row] += prior[source] == current;
    }
    for (int candidate = 0; candidate < copies; ++candidate) {
        int choice = max_shift;
        for (int i = 0; i < 2 * max_shift + 1; ++i)
            if (votes[i] > votes[choice])
                choice = i;
        if (votes[choice] < 2)
            break;
        best = verified_span(old, image, old_stride, stride, height, choice - max_shift, best);
        votes[choice] = 0;
    }
    return best;
}
