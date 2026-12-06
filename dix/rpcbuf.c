/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2024 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#include <dix-config.h>

#include <stddef.h>

#include "dix/dix_priv.h"
#include "dix/rpcbuf_priv.h"

static inline Bool __x_rpcbuf_write_bin_pad(
    x_rpcbuf_t *rpcbuf, const char *val, size_t len)
{
    const size_t blen = pad_to_int32(len);

    char *reserved = x_rpcbuf_reserve(rpcbuf, blen);
    if (!reserved)
        return FALSE;

    memcpy(reserved, val, len);
    memset(reserved + len, 0, blen - len);
    return TRUE;
}

static void x_rpcbuf_set_error(x_rpcbuf_t *rpcbuf)
{
    rpcbuf->error = TRUE;
    if (rpcbuf->err_clear) {
        free(rpcbuf->buffer);
        rpcbuf->buffer = NULL;
    }
}

Bool x_rpcbuf_makeroom(x_rpcbuf_t *rpcbuf, size_t needed)
{
    /* break out of already broken or errored state */
    if (rpcbuf->error)
        return FALSE;
    if (rpcbuf->wpos > rpcbuf->size || (!rpcbuf->buffer && rpcbuf->size))
        goto err;
    if (needed > SIZE_MAX - rpcbuf->wpos)
        goto err;

    /* still enough space */
    const size_t required = rpcbuf->wpos + needed;
    if (rpcbuf->size > required)
        return TRUE;

    /* Check the chunk rounding before multiplying. */
    if ((required / XLIBRE_RPCBUF_CHUNK_SIZE) >=
        SIZE_MAX / XLIBRE_RPCBUF_CHUNK_SIZE)
        goto err;
    const size_t newsize = ((required / XLIBRE_RPCBUF_CHUNK_SIZE) + 1)
                                * XLIBRE_RPCBUF_CHUNK_SIZE;

    char *newbuf = realloc(rpcbuf->buffer, newsize);
    if (!newbuf)
        goto err;

    rpcbuf->buffer = newbuf;
    rpcbuf->size = newsize;

    return TRUE;

err:
    x_rpcbuf_set_error(rpcbuf);
    return FALSE;
}

_X_EXPORT /* only for GLX, not part of public ABI */
void x_rpcbuf_clear(x_rpcbuf_t *rpcbuf)
{
    free(rpcbuf->buffer);
    memset(rpcbuf, 0, sizeof(x_rpcbuf_t));
}

void x_rpcbuf_reset(x_rpcbuf_t *rpcbuf)
{
    /* no need to reset if never been actually written to */
    if ((!rpcbuf->buffer) || (!rpcbuf->size) || (!rpcbuf->wpos))
        return;

    /* clear memory, but don't free it */
    rpcbuf->wpos = 0;
}

void *x_rpcbuf_reserve(x_rpcbuf_t *rpcbuf, size_t needed)
{
    if (!x_rpcbuf_makeroom(rpcbuf, needed))
        return NULL;

    void *pos = rpcbuf->buffer + rpcbuf->wpos;
    rpcbuf->wpos += needed;

    return pos;
}

static x_rpcbuf_region_t x_rpcbuf_reserve_region(
    x_rpcbuf_t *rpcbuf, size_t count, size_t elem_size)
{
    x_rpcbuf_region_t region = {
        .rpcbuf = rpcbuf,
        .ptr = NULL,
        .offset = rpcbuf->wpos,
        .count = count,
        .elem_size = elem_size
    };

    if (count > SIZE_MAX / elem_size) {
        x_rpcbuf_set_error(rpcbuf);
        return region;
    }

    region.ptr = x_rpcbuf_reserve(rpcbuf, count * elem_size);
    return region;
}

x_rpcbuf_region_t x_rpcbuf_reserve_CARD8s(x_rpcbuf_t *rpcbuf, size_t count)
{
    return x_rpcbuf_reserve_region(rpcbuf, count, sizeof(CARD8));
}

x_rpcbuf_region_t x_rpcbuf_reserve_CARD16s(x_rpcbuf_t *rpcbuf, size_t count)
{
    return x_rpcbuf_reserve_region(rpcbuf, count, sizeof(CARD16));
}

x_rpcbuf_region_t x_rpcbuf_reserve_CARD32s(x_rpcbuf_t *rpcbuf, size_t count)
{
    return x_rpcbuf_reserve_region(rpcbuf, count, sizeof(CARD32));
}

void x_rpcbuf_swap_region(x_rpcbuf_region_t region)
{
    x_rpcbuf_t *rpcbuf = region.rpcbuf;

    if (!rpcbuf || rpcbuf->error)
        return;

    if (!region.ptr || !rpcbuf->buffer ||
        (region.elem_size != sizeof(CARD8) &&
         region.elem_size != sizeof(CARD16) &&
         region.elem_size != sizeof(CARD32)) ||
        region.count > SIZE_MAX / region.elem_size ||
        region.offset > rpcbuf->wpos ||
        region.count * region.elem_size > rpcbuf->wpos - region.offset) {
        x_rpcbuf_set_error(rpcbuf);
        return;
    }

    if (!rpcbuf->swapped || region.elem_size == sizeof(CARD8))
        return;

    void *ptr = rpcbuf->buffer + region.offset;
    if (region.elem_size == sizeof(CARD16))
        SwapShorts(ptr, region.count);
    else
        SwapLongs(ptr, region.count);
}

_X_EXPORT /* only for GLX, not part of public ABI */
void *x_rpcbuf_reserve0(x_rpcbuf_t *rpcbuf, size_t needed)
{
    void *buf = x_rpcbuf_reserve(rpcbuf, needed);
    if (!buf)
        return NULL;

    memset(buf, 0, needed);
    return buf;
}

Bool x_rpcbuf_write_string_pad(x_rpcbuf_t *rpcbuf, const char *str)
{
    if (!str)
        return TRUE;

    return __x_rpcbuf_write_bin_pad(rpcbuf, str, strlen(str));
}

_X_EXPORT /* only for GLX, not part of public ABI */
Bool x_rpcbuf_write_string_0t_pad(x_rpcbuf_t *rpcbuf, const char *str)
{
    if (!str)
        return x_rpcbuf_write_CARD32(rpcbuf, 0);

    return __x_rpcbuf_write_bin_pad(rpcbuf, str, strlen(str)+1);
}

Bool x_rpcbuf_write_CARD8(x_rpcbuf_t *rpcbuf, CARD8 value)
{
    CARD8 *reserved = x_rpcbuf_reserve(rpcbuf, sizeof(value));
    if (!reserved)
        return FALSE;

    *reserved = value;

    return TRUE;
}

Bool x_rpcbuf_write_CARD16(x_rpcbuf_t *rpcbuf, CARD16 value)
{
    CARD16 *reserved = x_rpcbuf_reserve(rpcbuf, sizeof(value));
    if (!reserved)
        return FALSE;

    *reserved = value;

    if (rpcbuf->swapped)
        swaps(reserved);

    return TRUE;
}

_X_EXPORT /* only for GLX, not part of public ABI */
Bool x_rpcbuf_write_CARD32(x_rpcbuf_t *rpcbuf, CARD32 value)
{
    CARD32 *reserved = x_rpcbuf_reserve(rpcbuf, sizeof(value));
    if (!reserved)
        return FALSE;

    *reserved = value;

    if (rpcbuf->swapped)
        swapl(reserved);

    return TRUE;
}

Bool x_rpcbuf_write_CARD64(x_rpcbuf_t *rpcbuf, CARD64 value)
{
    CARD64 *reserved = x_rpcbuf_reserve(rpcbuf, sizeof(value));
    if (!reserved)
        return FALSE;

    *reserved = value;

    if (rpcbuf->swapped)
        swapll(reserved);

    return TRUE;
}

_X_EXPORT /* only for GLX, not part of public ABI */
Bool x_rpcbuf_write_CARD8s(x_rpcbuf_t *rpcbuf, const CARD8 *values,
                           size_t count)
{
    if ((!values) || (!count))
        return TRUE;

    INT16 *reserved = x_rpcbuf_reserve(rpcbuf, count);
    if (!reserved)
        return FALSE;

    memcpy(reserved, values, count);

    return TRUE;
}

Bool x_rpcbuf_write_CARD16s(x_rpcbuf_t *rpcbuf, const CARD16 *values,
                            size_t count)
{
    if ((!values) || (!count))
        return TRUE;

    INT16 *reserved = x_rpcbuf_reserve(rpcbuf, sizeof(CARD16) * count);
    if (!reserved)
        return FALSE;

    memcpy(reserved, values, sizeof(CARD16) * count);

    if (rpcbuf->swapped)
        SwapShorts(reserved, count);

    return TRUE;
}

_X_EXPORT /* only for GLX, not part of public ABI */
Bool x_rpcbuf_write_CARD32s(x_rpcbuf_t *rpcbuf, const CARD32 *values,
                            size_t count)
{
    if ((!values) || (!count))
        return TRUE;

    CARD32 *reserved = x_rpcbuf_reserve(rpcbuf, sizeof(CARD32) * count);
    if (!reserved)
        return FALSE;

    memcpy(reserved, values, sizeof(CARD32) * count);

    if (rpcbuf->swapped)
        SwapLongs(reserved, count);

    return TRUE;
}

Bool x_rpcbuf_write_CARD64s(x_rpcbuf_t *rpcbuf, const CARD64 *values,
                            size_t count)
{
    if ((!values) || (!count))
        return TRUE;

    CARD64 *reserved = x_rpcbuf_reserve(rpcbuf, sizeof(CARD64) * count);
    if (!reserved)
        return FALSE;

    memcpy(reserved, values, sizeof(CARD64) * count);

    if (rpcbuf->swapped)
        for (size_t x=0; x<count; x++)
            swapll(&reserved[x]);

    return TRUE;
}

_X_EXPORT /* only for GLX, not part of public ABI */
Bool x_rpcbuf_write_binary_pad(x_rpcbuf_t *rpcbuf, const void *values,
                               size_t size)
{
    if ((!values) || (!size))
        return TRUE;

    return __x_rpcbuf_write_bin_pad(rpcbuf, values, size);
}
