/*
 * SPDX-License-Identifier: MIT
 * Copyright 2026 Enrico Weigelt, metux IT consult
 *
 * Internal zero-initializing realloc helpers.
 *
 * These helpers are deliberately header-local: callers, including in-tree
 * modules, do not introduce new server ABI symbols.
 */
#ifndef _XLIBRE_XSERVER_OS_XREALLOC_PRIV_H
#define _XLIBRE_XSERVER_OS_XREALLOC_PRIV_H

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    void *ptr;
    bool success;
} xrealloc_result;

/*
 * Resize an allocation and zero the newly allocated tail.
 *
 * old_nmemb describes the previous allocation capacity, not the number of
 * elements in use. It is ignored when ptr is NULL. On failure, ptr remains
 * valid and is returned in the result. A zero new count frees ptr and
 * succeeds, regardless of element size. A zero element size for a nonzero
 * count or size overflow fails without changing ptr.
 */
static inline xrealloc_result
xreallocarrayzero(void *ptr, size_t old_nmemb, size_t new_nmemb, size_t size)
{
    xrealloc_result result = { .ptr = ptr, .success = false };
    size_t old_size, new_size;
    void *new_ptr;

    if (!new_nmemb) {
        free(ptr);
        result.ptr = NULL;
        result.success = true;
        return result;
    }

    if (!size || new_nmemb > SIZE_MAX / size ||
        (ptr && old_nmemb > SIZE_MAX / size))
        return result;

    old_size = ptr ? old_nmemb * size : 0;
    new_size = new_nmemb * size;

    new_ptr = realloc(ptr, new_size);
    if (!new_ptr)
        return result;

    if (new_size > old_size)
        memset((char *) new_ptr + old_size, 0, new_size - old_size);

    result.ptr = new_ptr;
    result.success = true;
    return result;
}

static inline xrealloc_result
xrealloczero(void *ptr, size_t old_size, size_t new_size)
{
    return xreallocarrayzero(ptr, old_size, new_size, 1);
}

/*
 * Like xreallocarrayzero(), but free the old allocation on failure.
 * NULL therefore means failure or a successful resize to zero bytes.
 */
static inline void *
xreallocarrayzero_or_free(void *ptr, size_t old_nmemb, size_t new_nmemb,
                          size_t size)
{
    xrealloc_result result =
        xreallocarrayzero(ptr, old_nmemb, new_nmemb, size);

    if (!result.success) {
        free(ptr);
        return NULL;
    }
    return result.ptr;
}

static inline void *
xrealloczero_or_free(void *ptr, size_t old_size, size_t new_size)
{
    return xreallocarrayzero_or_free(ptr, old_size, new_size, 1);
}

#endif /* _XLIBRE_XSERVER_OS_XREALLOC_PRIV_H */
