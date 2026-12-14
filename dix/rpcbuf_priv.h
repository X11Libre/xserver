/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2024 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#ifndef _XSERVER_DIX_RPCBUF_PRIV_H
#define _XSERVER_DIX_RPCBUF_PRIV_H

#include <stdbool.h>
#include <stddef.h>

#include "include/misc.h"
#include "include/os.h"

/*
 * buffer for easing RPC payload assembly
 *
 * the structure should be zero-initialized. subsequent operations will
 * automatically allocate enough buffer space under the hood
 *
 * Example:
 *
 * x_rpcbuf_t x_rpcbuf buf = { 0 };
 * x_rpcbuf_write_string(&buf, "hello world");
 * x_rpcbuf_write_CARD1&(&buf, 91126);
 * ...
 * ...
 * do_write_out(buf->buffer, buf->wpos);
 * x_rpcbuf_clear(&buf);
 */

typedef struct x_rpcbuf {
    size_t size;    /* total size of buffer */
    size_t wpos;    /* length of data inside the buffer / next write position */
    char *buffer;   /* pointer to whole buffer */
    bool swapped;   /* true when typed write operation shall byte-swap */
    bool error;     /* true when the last allocation failed */
    bool err_clear; /* set to true if should automatically clear on error */
    struct x_rpcbuf_region *regions; /* typed arrays requiring byte-swapping */
    size_t region_count;     /* number of registered typed arrays */
    size_t region_capacity;  /* allocated number of typed-array entries */
} x_rpcbuf_t;

#define XLIBRE_RPCBUF_CHUNK_SIZE 4096

/*
 * make sure there's enough room for `needed` bytes in the buffer.
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 * @param needed    amount of free space needed in the buffer
 * @return          true if there (now) is enough room, false on alloc failure
 */
bool x_rpcbuf_makeroom(x_rpcbuf_t *rpcbuf, size_t needed)
    _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * clear rpcbuf and free all held memory.
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 */
void x_rpcbuf_clear(x_rpcbuf_t *rpcbuf)
    _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * reset rpcbuf and clear memory, but doesn't free it.
 *
 * this is for reusing existing buffers for different purpose, w/o
 * having to go through new allocatons.
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 */
void x_rpcbuf_reset(x_rpcbuf_t *rpcbuf)
    _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * reserve a piece of buffer and move the buffer pointer forward.
 *
 * the returned poiner can be used to directly write data into the
 * reserved region. buffer pointer is moved right after that region.
 *
 * NOTE: that region is only valid until another operation on this
 * buffer that might affect the allocated memory block: when buffer
 * needs to be resized, it may get a new memory location.
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 * @param needed    amount of bytes needed
 * @return          pointer to reserved region of NULL on allocation failure
 */
void *x_rpcbuf_reserve(x_rpcbuf_t *rpcbuf, size_t needed)
    _X_ATTRIBUTE_NONNULL_ARG(1);

/**
 * @brief reserve and zero-initialize typed arrays, registering multi-byte
 *        elements for reply swapping
 * @param rpcbuf the buffer to reserve space in
 * @param count number of array elements
 * @return pointer to the zero-initialized reserved array, or NULL on failure
 */
CARD8 *x_rpcbuf_reserve_CARD8s(x_rpcbuf_t *rpcbuf, size_t count)
    _X_ATTRIBUTE_NONNULL_ARG(1);
CARD16 *x_rpcbuf_reserve_CARD16s(x_rpcbuf_t *rpcbuf, size_t count)
    _X_ATTRIBUTE_NONNULL_ARG(1);
CARD32 *x_rpcbuf_reserve_CARD32s(x_rpcbuf_t *rpcbuf, size_t count)
    _X_ATTRIBUTE_NONNULL_ARG(1);

/**
 * @brief propagate typed-region metadata when appending another rpcbuf
 * @param rpcbuf destination buffer
 * @param source source buffer whose typed regions are copied
 * @param offset byte offset where source data was appended
 * @return true on success, false if metadata cannot be propagated
 */
_X_EXPORT bool x_rpcbuf_append_regions(x_rpcbuf_t *rpcbuf,
                                       const x_rpcbuf_t *source,
                                       size_t offset)
    _X_ATTRIBUTE_NONNULL_ARG(1) _X_ATTRIBUTE_NONNULL_ARG(2);

/*
 * like x_rpcbuf_reserve(), but additionally clearing the reserved space.
 *
 * the returned poiner can be used to directly write data into the
 * reserved region. buffer pointer is moved right after that region.
 *
 * NOTE: that region is only valid until another operation on this
 * buffer that might affect the allocated memory block: when buffer
 * needs to be resized, it may get a new memory location.
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 * @param needed    amount of bytes needed
 * @return          pointer to reserved region of NULL on allocation failure
 */
void *x_rpcbuf_reserve0(x_rpcbuf_t *rpcbuf, size_t needed)
    _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * write a plain C string to rpc buffer and pad it.
 *
 * allocate a region for the string (padded to 32bits) and copy in the string.
 * if given string is NULL or zero-size, nothing happens.
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 * @param needed    string to plain C string
 * @return          true on success, false on allocation failure
 */
bool x_rpcbuf_write_string_pad(x_rpcbuf_t *rpcbuf, const char *str)
    _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * write a plain C string with terminating 0 to rpc buffer and pad it.
 *
 * allocate a region for the string (padded to 32bits) and copy in the string.
 * if given string is NULL or zero-size, only a (CARD32)0 is written.
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 * @param needed    string to plain C string
 * @return          true on success, false on allocation failure
 */
bool x_rpcbuf_write_string_0t_pad(x_rpcbuf_t *rpcbuf, const char *str)
    _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * write binary data to rpc buffer and pad it.
 *
 * allocate a region for the string (padded to 32bits) and copy in the data.
 * if given data is NULL or size is zero , nothing happens.
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 * @param needed    string to plain C string
 * @return          true on success, false on allocation failure
 */
bool x_rpcbuf_write_binary_pad(x_rpcbuf_t *rpcbuf, const void *data,
                               size_t count) _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * write a CARD8
 *
 * allocate a region for CARD8 and write it into the buffer.
 *
 * doesn't do any padding.
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 * @param value     the CARD16 value to write
 * @return          true on success, false on allocation failure
 */
bool x_rpcbuf_write_CARD8(x_rpcbuf_t *rpcbuf, CARD8 value)
    _X_ATTRIBUTE_NONNULL_ARG(1);

/**
 * @brief write a Pascal string with an 8-bit length
 *        as a length byte followed by raw bytes
 *
 * Writes one CARD8 containing @p count, immediately followed by exactly
 * @p count bytes from @p data. The length byte is always written, including
 * when @p count is zero. The data is not NUL-terminated and no padding or
 * alignment is added; callers must add any protocol-required padding
 * separately.
 *
 * The maximum supported length is 255 bytes. A larger count, a NULL data
 * pointer with a nonzero count, or an allocation failure marks the rpcbuf
 * as failed and returns false.
 *
 * @param rpcbuf destination rpcbuf
 * @param data string to write; may be NULL only when count is zero
 * @param count number of bytes to write, from 0 through 255
 * @return true on success, false on invalid input or allocation failure
 */
_X_EXPORT bool x_rpcbuf_write_pascal_string8(x_rpcbuf_t *rpcbuf,
                                               const char *data,
                                               size_t count)
    _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * write a CARD16 and do byte-swapping (when needed).
 *
 * allocate a region for CARD16, write it into the buffer and do byte-swap
 * if buffer is configured to do so (`swapped` field is true).
 *
 * doesn't do any padding.
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 * @param value     the CARD16 value to write
 * @return          true on success, false on allocation failure
 */
bool x_rpcbuf_write_CARD16(x_rpcbuf_t *rpcbuf, CARD16 value)
    _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * write a INT16 and do byte-swapping (when needed).
 *
 * allocate a region for INT16, write it into the buffer and do byte-swap
 * if buffer is configured to do so (`swapped` field is true).
 *
 * doesn't do any padding.
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 * @param value     the CARD16 value to write
 * @return          true on success, false on allocation failure
 */
static inline bool x_rpcbuf_write_INT16(x_rpcbuf_t *rpcbuf, INT16 value) {
    return x_rpcbuf_write_CARD16(rpcbuf, (CARD16)value);
}

/*
 * write a CARD32 and do byte-swapping (when needed).
 *
 * allocate a region for CARD32, write it into the buffer and do byte-swap
 * if buffer is configured to do so (`swapped` field is true).
 *
 * doesn't do any padding.
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 * @param value     the CARD32 value to write
 * @return          true on success, false on allocation failure
 */
bool x_rpcbuf_write_CARD32(x_rpcbuf_t *rpcbuf, CARD32 value)
    _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * write a INT32 and do byte-swapping (when needed).
 *
 * allocate a region for INT32, write it into the buffer and do byte-swap
 * if buffer is configured to do so (`swapped` field is true).
 *
 * doesn't do any padding.
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 * @param value     the CARD16 value to write
 * @return          true on success, false on allocation failure
 */
static inline bool x_rpcbuf_write_INT32(x_rpcbuf_t *rpcbuf, INT32 value) {
    return x_rpcbuf_write_CARD32(rpcbuf, (CARD32)value);
}

/*
 * write a CARD64 and do byte-swapping (when needed).
 *
 * allocate a region for CARD64, write it into the buffer and do byte-swap
 * if buffer is configured to do so (`swapped` field is true).
 *
 * doesn't do any padding.
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 * @param value     the CARD64 value to write
 * @return          true on success, false on allocation failure
 */
bool x_rpcbuf_write_CARD64(x_rpcbuf_t *rpcbuf, CARD64 value)
    _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * write array of CARD8s and do byte-swapping (when needed).
 *
 * allocate a region for CARD8, write them into the buffer.
 * when `values` or `count` are zero, does nothing.
 *
 * doesn't do any padding.
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 * @param values    pointer to CARD16 array to write
 * @param count     number of elements in the array
 * @return          true on success, false on allocation failure
 */
bool x_rpcbuf_write_CARD8s(x_rpcbuf_t *rpcbuf, const CARD8 *values,
    size_t count) _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * write array of CARD16s and do byte-swapping (when needed).
 *
 * allocate a region for CARD16s, write them into the buffer and do byte-swap
 * if buffer is configured to do so (`swapped` field is true).
 * when `values` or `count` are zero, does nothing.
 *
 * doesn't do any padding.
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 * @param values    pointer to CARD16 array to write
 * @param count     number of elements in the array
 * @return          true on success, false on allocation failure
 */
bool x_rpcbuf_write_CARD16s(x_rpcbuf_t *rpcbuf, const CARD16 *values,
    size_t count) _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * write array of CARD32s and do byte-swapping (when needed).
 *
 * allocate a region for CARD32s, write them into the buffer and do byte-swap
 * if buffer is configured to do so (`swapped` field is true).
 * when `values` or `count` are zero, does nothing.
 *
 * doesn't do any padding.
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 * @param values    pointer to CARD32 array to write
 * @param count     number of elements in the array
 * @return          true on success, false on allocation failure
 */
bool x_rpcbuf_write_CARD32s(x_rpcbuf_t *rpcbuf, const CARD32 *values,
    size_t count) _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * write array of INT32s and do byte-swapping (when needed).
 *
 * allocate a region for INT32s, write them into the buffer and do byte-swap
 * if buffer is configured to do so (`swapped` field is true).
 * when `values` or `count` are zero, does nothing.
 *
 * doesn't do any padding.
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 * @param values    pointer to INT32 array to write
 * @param count     number of elements in the array
 * @return          true on success, false on allocation failure
 */
static inline bool x_rpcbuf_write_INT32s(x_rpcbuf_t *rpcbuf,
                                         const INT32 *values, size_t count)
{
    return x_rpcbuf_write_CARD32s(rpcbuf, (CARD32*)values, count);
}

/*
 * write array of CARD64s and do byte-swapping (when needed).
 *
 * allocate a region for CARD64s, write them into the buffer and do byte-swap
 * if buffer is configured to do so (`swapped` field is true).
 * when `values` or `count` are zero, does nothing.
 *
 * doesn't do any padding.
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 * @param values    pointer to CARD64 array to write
 * @param count     number of elements in the array
 * @return          true on success, false on allocation failure
 */
bool x_rpcbuf_write_CARD64s(x_rpcbuf_t *rpcbuf, const CARD64 *values,
    size_t count) _X_ATTRIBUTE_NONNULL_ARG(1);

/*
 * retrieve number of 4-byte-units (padded) of data written in the buffer
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 * @return          number of 4-byte units (w/ padding) written into the buffer
 */
static inline CARD32 x_rpcbuf_wsize_units(x_rpcbuf_t *rpcbuf) {
    return (CARD32)((rpcbuf->wpos + 3) / 4);
}

/*
 * pad the buffer to 4-byte-units (ie. write extra zeros if necessary)
 *
 * @param rpcbuf    pointer to x_rpcbuf_t to operate on
 */
static inline void x_rpcbuf_pad(x_rpcbuf_t *rpcbuf) {
    x_rpcbuf_reserve0(
        rpcbuf,
        (((rpcbuf->wpos + 3) / 4) * 4) - rpcbuf->wpos);
}

/*
 * write a Pascal-like counted string, starting with CARD16 couter,
 * followed by the char bytes, padded to full protocol units (4-bytes).
 *
 * A NULL str is written as an empty counted string (length 0 + padding, i.e.
 * 4 bytes), NOT omitted: the counted-string wire format always carries the
 * 16-bit length, so a reader (e.g. the XKB geometry reader _GetCountedString)
 * unconditionally consumes those bytes. Omitting them for NULL would desync
 * every following field.
 *
 * @param rpcbuf    pointer to the x_rpcbuf_t to operate on
 * @param str       zero-terminated string to write into the buffer, or NULL
 *
 * Strings longer than 65535 bytes mark the rpcbuf as failed.
 */
static inline void x_rpcbuf_write_counted_string_pad(
        x_rpcbuf_t *rpcbuf, const char *str)
{
    size_t len = str ? strlen(str) : 0;

    if (len > 0xffff) {
        rpcbuf->error = true;
        return;
    }

    x_rpcbuf_write_CARD16(rpcbuf, (CARD16)len);
    if (len)
        x_rpcbuf_write_CARD8s(rpcbuf, (const CARD8 *)str, len);
    x_rpcbuf_pad(rpcbuf);
}

/*
 * write contents of an rpcbuf into another one (padded) and clear the source buffer
 *
 * @param rpcbuf    pointer to the x_rpcbuf_t to operate on
 * @param source    pointer to source x_rpcbuf_t
 */
static inline void x_rpcbuf_write_rpcbuf_pad(
        x_rpcbuf_t *rpcbuf, x_rpcbuf_t *source)
{
    if (!source)
        return;

    if (source->error) {
        rpcbuf->error = true;
        if (rpcbuf->err_clear) {
            free(rpcbuf->buffer);
            rpcbuf->buffer = NULL;
            free(rpcbuf->regions);
            rpcbuf->regions = NULL;
            rpcbuf->region_count = 0;
            rpcbuf->region_capacity = 0;
        }
    } else {
        size_t offset = rpcbuf->wpos;
        if (x_rpcbuf_write_binary_pad(rpcbuf, source->buffer, source->wpos)) {
            x_rpcbuf_append_regions(rpcbuf, source, offset);
        }
    }
    x_rpcbuf_clear(source);
}

/*
 * write an X11 RECTANGLE protocol structure into the buffer
 *
 * @param rpcbuf    pointer to the x_rpcbuf_t to operate on
 * @param x         X value of the rectangle
 * @param y         Y value of the rectangle
 * @param width     WIDTH value of the rectangle
 * @param height    HEIGHT value of the rectangle
 */
static inline void x_rpcbuf_write_rect(
        x_rpcbuf_t *rpcbuf, INT16 x, INT16 y, CARD16 width, CARD16 height)
{
    x_rpcbuf_write_INT16(rpcbuf, x);
    x_rpcbuf_write_INT16(rpcbuf, y);
    x_rpcbuf_write_CARD16(rpcbuf, width);
    x_rpcbuf_write_CARD16(rpcbuf, height);
}

#endif /* _XSERVER_DIX_RPCBUF_PRIV_H */
