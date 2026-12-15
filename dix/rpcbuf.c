/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2024 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#include <dix-config.h>
#include "os/xrealloc_priv.h"

#include <stddef.h>

#include "dix/dix_priv.h"
#include "dix/rpcbuf_priv.h"
#include "dix/request_priv.h"

struct x_rpcbuf_region {
    size_t offset;
    size_t count;
    size_t elem_size;
};

/*
 * Mark the rpcbuf failed and release its allocations when err_clear is set.
 */
static void x_rpcbuf_set_error(x_rpcbuf_t *rpcbuf)
{
    rpcbuf->error = true;
    if (rpcbuf->err_clear) {
        free(rpcbuf->buffer);
        rpcbuf->buffer = NULL;
        free(rpcbuf->regions);
        rpcbuf->regions = NULL;
        rpcbuf->region_count = 0;
        rpcbuf->region_capacity = 0;
    }
}

/*
 * Register a typed region by offset so later buffer reallocations are safe.
 */
static bool x_rpcbuf_register_region(x_rpcbuf_t *rpcbuf, size_t offset,
                                     size_t count, size_t elem_size)
{
    if (!count || elem_size == sizeof(CARD8)) {
        return true;
    }
    if (count > SIZE_MAX / elem_size) {
        x_rpcbuf_set_error(rpcbuf);
        return false;
    }
    if (rpcbuf->region_count == rpcbuf->region_capacity) {
        size_t capacity = rpcbuf->region_capacity ?
                          rpcbuf->region_capacity * 2 : 4;
        if (capacity < rpcbuf->region_capacity ||
            capacity > SIZE_MAX / sizeof(*rpcbuf->regions)) {
            x_rpcbuf_set_error(rpcbuf);
            return false;
        }
        xrealloc_result result =
            xreallocarrayzero(rpcbuf->regions, rpcbuf->region_capacity,
                              capacity, sizeof(*rpcbuf->regions));

        if (!result.success) {
            x_rpcbuf_set_error(rpcbuf);
            return false;
        }
        rpcbuf->regions = result.ptr;
        rpcbuf->region_capacity = capacity;
    }
    rpcbuf->regions[rpcbuf->region_count++] = (struct x_rpcbuf_region) {
        .offset = offset, .count = count, .elem_size = elem_size
    };
    return true;
}

/* Used by inline rpcbuf append helpers in modules such as GLX. */
_X_EXPORT bool x_rpcbuf_append_regions(x_rpcbuf_t *rpcbuf,
                             const x_rpcbuf_t *source, size_t offset)
{
    if (!source->region_count) {
        return true;
    }
    if (rpcbuf->swapped != source->swapped) {
        x_rpcbuf_set_error(rpcbuf);
        return false;
    }
    if (!source->regions) {
        x_rpcbuf_set_error(rpcbuf);
        return false;
    }
    for (size_t i = 0; i < source->region_count; i++) {
        const struct x_rpcbuf_region *region = &source->regions[i];
        if ((region->elem_size != sizeof(CARD16) &&
             region->elem_size != sizeof(CARD32)) ||
            region->count > SIZE_MAX / region->elem_size ||
            region->offset > source->wpos ||
            region->count * region->elem_size > source->wpos - region->offset ||
            region->offset > SIZE_MAX - offset ||
            (offset + region->offset) % region->elem_size ||
            offset + region->offset > rpcbuf->wpos ||
            region->count * region->elem_size >
                rpcbuf->wpos - (offset + region->offset) ||
            !x_rpcbuf_register_region(rpcbuf, offset + region->offset,
                                      region->count, region->elem_size)) {
            x_rpcbuf_set_error(rpcbuf);
            return false;
        }
    }
    return true;
}

static inline bool __x_rpcbuf_write_bin_pad(
    x_rpcbuf_t *rpcbuf, const char *val, size_t len)
{
    const size_t blen = pad_to_int32(len);

    char *reserved = x_rpcbuf_reserve(rpcbuf, blen);
    if (!reserved)
        return false;

    memcpy(reserved, val, len);
    memset(reserved + len, 0, blen - len);
    return true;
}

bool x_rpcbuf_makeroom(x_rpcbuf_t *rpcbuf, size_t needed)
{
    /* break out of alreay in error state */
    if (rpcbuf->error)
        return false;

    /* still enough space */
    if (rpcbuf->size > rpcbuf->wpos + needed)
        return true;

    const size_t newsize = (((rpcbuf->wpos + needed) / XLIBRE_RPCBUF_CHUNK_SIZE) + 1)
                                * XLIBRE_RPCBUF_CHUNK_SIZE;

    xrealloc_result result = xrealloczero(rpcbuf->buffer, rpcbuf->size, newsize);
    if (!result.success)
        goto err;

    rpcbuf->buffer = result.ptr;
    rpcbuf->size = newsize;

    return true;

err:
    x_rpcbuf_set_error(rpcbuf);
    return false;
}

_X_EXPORT /* only for GLX, not part of public ABI */
void x_rpcbuf_clear(x_rpcbuf_t *rpcbuf)
{
    free(rpcbuf->buffer);
    free(rpcbuf->regions);
    memset(rpcbuf, 0, sizeof(x_rpcbuf_t));
}

void x_rpcbuf_reset(x_rpcbuf_t *rpcbuf)
{
    /* no need to reset if never been actually written to */
    if ((!rpcbuf->buffer) || (!rpcbuf->size) || (!rpcbuf->wpos))
        return;

    /* clear memory, but don't free it */
    rpcbuf->wpos = 0;
    rpcbuf->region_count = 0;
}

void *x_rpcbuf_reserve(x_rpcbuf_t *rpcbuf, size_t needed)
{
    if (!x_rpcbuf_makeroom(rpcbuf, needed))
        return NULL;

    void *pos = rpcbuf->buffer + rpcbuf->wpos;
    rpcbuf->wpos += needed;

    return pos;
}

CARD8 *x_rpcbuf_reserve_CARD8s(x_rpcbuf_t *rpcbuf, size_t count)
{
    return x_rpcbuf_reserve0(rpcbuf, count);
}

CARD16 *x_rpcbuf_reserve_CARD16s(x_rpcbuf_t *rpcbuf, size_t count)
{
    if (count > SIZE_MAX / sizeof(CARD16)) {
        x_rpcbuf_set_error(rpcbuf);
        return NULL;
    }
    size_t offset = rpcbuf->wpos;
    if (offset % sizeof(CARD16)) {
        x_rpcbuf_set_error(rpcbuf);
        return NULL;
    }
    CARD16 *ptr = x_rpcbuf_reserve0(rpcbuf, count * sizeof(CARD16));
    if (!ptr || !x_rpcbuf_register_region(rpcbuf, offset, count, sizeof(CARD16))) {
        return NULL;
    }

    return ptr;
}

CARD32 *x_rpcbuf_reserve_CARD32s(x_rpcbuf_t *rpcbuf, size_t count)
{
    if (count > SIZE_MAX / sizeof(CARD32)) {
        x_rpcbuf_set_error(rpcbuf);
        return NULL;
    }
    size_t offset = rpcbuf->wpos;
    if (offset % sizeof(CARD32)) {
        x_rpcbuf_set_error(rpcbuf);
        return NULL;
    }
    CARD32 *ptr = x_rpcbuf_reserve0(rpcbuf, count * sizeof(CARD32));
    if (!ptr || !x_rpcbuf_register_region(rpcbuf, offset, count, sizeof(CARD32))) {
        return NULL;
    }

    return ptr;
}

static void x_rpcbuf_swap_regions(x_rpcbuf_t *rpcbuf)
{
    if (rpcbuf->error || !rpcbuf->region_count) {
        return;
    }
    if (!rpcbuf->regions) {
        x_rpcbuf_set_error(rpcbuf);
        return;
    }
    for (size_t i = 0; i < rpcbuf->region_count; i++) {
        const struct x_rpcbuf_region *region = &rpcbuf->regions[i];
        if (!rpcbuf->buffer ||
            (region->elem_size != sizeof(CARD16) &&
             region->elem_size != sizeof(CARD32)) ||
            region->count > SIZE_MAX / region->elem_size ||
            region->offset > rpcbuf->wpos ||
            region->count * region->elem_size > rpcbuf->wpos - region->offset) {
            x_rpcbuf_set_error(rpcbuf);
            return;
        }
        if (!rpcbuf->swapped || !region->count) {
            continue;
        }
        void *ptr = rpcbuf->buffer + region->offset;
        if (region->elem_size == sizeof(CARD16)) {
            SwapShorts(ptr, region->count);
        } else {
            SwapLongs(ptr, region->count);
        }
    }
    rpcbuf->region_count = 0;
}

_X_EXPORT int __write_reply_hdr_and_rpcbuf(
    ClientPtr pClient, void *hdrData, size_t hdrLen, x_rpcbuf_t *rpcbuf)
{
    if (rpcbuf->error) {
        x_rpcbuf_clear(rpcbuf);
        return BadAlloc;
    }

    x_rpcbuf_swap_regions(rpcbuf);
    if (rpcbuf->error) {
        x_rpcbuf_clear(rpcbuf);
        return BadAlloc;
    }

    xGenericReply *reply = hdrData;
    reply->type = X_Reply;
    reply->length = (bytes_to_int32(hdrLen - sizeof(xGenericReply)))
                  + x_rpcbuf_wsize_units(rpcbuf);
    reply->sequenceNumber = (CARD16)pClient->sequence; /* shouldn't go above 64k */

    if (pClient->swapped) {
         swaps(&reply->sequenceNumber);
         swapl(&reply->length);
    }

    dixWriteToClient(pClient, (int)hdrLen, hdrData);
    WriteRpcbufToClient(pClient, rpcbuf);

    return Success;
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

bool x_rpcbuf_write_string_pad(x_rpcbuf_t *rpcbuf, const char *str)
{
    if (!str)
        return true;

    return __x_rpcbuf_write_bin_pad(rpcbuf, str, strlen(str));
}

_X_EXPORT /* only for GLX, not part of public ABI */
bool x_rpcbuf_write_string_0t_pad(x_rpcbuf_t *rpcbuf, const char *str)
{
    if (!str)
        return x_rpcbuf_write_CARD32(rpcbuf, 0);

    return __x_rpcbuf_write_bin_pad(rpcbuf, str, strlen(str)+1);
}

bool x_rpcbuf_write_CARD8(x_rpcbuf_t *rpcbuf, CARD8 value)
{
    CARD8 *reserved = x_rpcbuf_reserve(rpcbuf, sizeof(value));
    if (!reserved)
        return false;

    *reserved = value;

    return true;
}

_X_EXPORT /* only for internal server modules, not part of public ABI */
bool x_rpcbuf_write_pascal_string8(x_rpcbuf_t *rpcbuf, const char *data,
                                    size_t count)
{
    if (count > 255 || (count && !data)) {
        x_rpcbuf_set_error(rpcbuf);
        return false;
    }

    if (!x_rpcbuf_write_CARD8(rpcbuf, (CARD8)count))
        return false;

    return x_rpcbuf_write_CARD8s(rpcbuf, (const CARD8 *)data, count);
}

bool x_rpcbuf_write_CARD16(x_rpcbuf_t *rpcbuf, CARD16 value)
{
    CARD16 *reserved = x_rpcbuf_reserve(rpcbuf, sizeof(value));
    if (!reserved)
        return false;

    *reserved = value;

    if (rpcbuf->swapped)
        swaps(reserved);

    return true;
}

_X_EXPORT /* only for GLX, not part of public ABI */
bool x_rpcbuf_write_CARD32(x_rpcbuf_t *rpcbuf, CARD32 value)
{
    CARD32 *reserved = x_rpcbuf_reserve(rpcbuf, sizeof(value));
    if (!reserved)
        return false;

    *reserved = value;

    if (rpcbuf->swapped)
        swapl(reserved);

    return true;
}

bool x_rpcbuf_write_CARD64(x_rpcbuf_t *rpcbuf, CARD64 value)
{
    CARD64 *reserved = x_rpcbuf_reserve(rpcbuf, sizeof(value));
    if (!reserved)
        return false;

    *reserved = value;

    if (rpcbuf->swapped)
        swapll(reserved);

    return true;
}

_X_EXPORT /* only for GLX, not part of public ABI */
bool x_rpcbuf_write_CARD8s(x_rpcbuf_t *rpcbuf, const CARD8 *values,
                           size_t count)
{
    if ((!values) || (!count))
        return true;

    INT16 *reserved = x_rpcbuf_reserve(rpcbuf, count);
    if (!reserved)
        return false;

    memcpy(reserved, values, count);

    return true;
}

bool x_rpcbuf_write_CARD16s(x_rpcbuf_t *rpcbuf, const CARD16 *values,
                            size_t count)
{
    if ((!values) || (!count))
        return true;

    INT16 *reserved = x_rpcbuf_reserve(rpcbuf, sizeof(CARD16) * count);
    if (!reserved)
        return false;

    memcpy(reserved, values, sizeof(CARD16) * count);

    if (rpcbuf->swapped)
        SwapShorts(reserved, count);

    return true;
}

_X_EXPORT /* only for GLX, not part of public ABI */
bool x_rpcbuf_write_CARD32s(x_rpcbuf_t *rpcbuf, const CARD32 *values,
                            size_t count)
{
    if ((!values) || (!count))
        return true;

    CARD32 *reserved = x_rpcbuf_reserve(rpcbuf, sizeof(CARD32) * count);
    if (!reserved)
        return false;

    memcpy(reserved, values, sizeof(CARD32) * count);

    if (rpcbuf->swapped)
        SwapLongs(reserved, count);

    return true;
}

bool x_rpcbuf_write_CARD64s(x_rpcbuf_t *rpcbuf, const CARD64 *values,
                            size_t count)
{
    if ((!values) || (!count))
        return true;

    CARD64 *reserved = x_rpcbuf_reserve(rpcbuf, sizeof(CARD64) * count);
    if (!reserved)
        return false;

    memcpy(reserved, values, sizeof(CARD64) * count);

    if (rpcbuf->swapped)
        for (size_t x=0; x<count; x++)
            swapll(&reserved[x]);

    return true;
}

_X_EXPORT /* only for GLX, not part of public ABI */
bool x_rpcbuf_write_binary_pad(x_rpcbuf_t *rpcbuf, const void *values,
                               size_t size)
{
    if ((!values) || (!size))
        return true;

    return __x_rpcbuf_write_bin_pad(rpcbuf, values, size);
}
