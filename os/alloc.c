/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 1987, 1998  The Open Group
 * Copyright © 2024 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#include <dix-config.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "include/os.h"
#include "os/osdep.h"

void *
XNFalloc(unsigned long amount)
{
    void *ptr = calloc(1, amount);

    if (!ptr)
        FatalError("Out of memory");
    return ptr;
}

/* The original XNFcalloc was used with the xnfcalloc macro which multiplied
 * the arguments at the call site without allowing calloc to check for overflow.
 * XNFcallocarray was added to fix that without breaking ABI.
 */
void *
XNFcalloc(unsigned long amount)
{
    return XNFcallocarray(1, amount);
}

void *
XNFcallocarray(size_t nmemb, size_t size)
{
    void *ret = calloc(nmemb, size);

    if (!ret)
        FatalError("XNFcalloc: Out of memory");
    return ret;
}

void *
XNFrealloc(void *ptr, unsigned long amount)
{
    void *ret = realloc(ptr, amount);

    if (!ret)
        FatalError("XNFrealloc: Out of memory");
    return ret;
}

void *
XNFreallocarray(void *ptr, size_t nmemb, size_t size)
{
    void *ret = reallocarray(ptr, nmemb, size);

    if (!ret)
        FatalError("XNFreallocarray: Out of memory");
    return ret;
}

XReallocResult
Xreallocarrayzero(void *ptr, size_t old_nmemb, size_t new_nmemb, size_t size)
{
    XReallocResult result = { .ptr = ptr, .success = FALSE };
    size_t old_size, new_size;
    void *new_ptr;

    if (!size || new_nmemb > SIZE_MAX / size ||
        (ptr && old_nmemb > SIZE_MAX / size))
        return result;

    old_size = ptr ? old_nmemb * size : 0;
    new_size = new_nmemb * size;

    if (!new_size) {
        free(ptr);
        result.ptr = NULL;
        result.success = TRUE;
        return result;
    }

    new_ptr = reallocarray(ptr, new_nmemb, size);
    if (!new_ptr)
        return result;

    if (new_size > old_size)
        memset((char *) new_ptr + old_size, 0, new_size - old_size);

    result.ptr = new_ptr;
    result.success = TRUE;
    return result;
}

XReallocResult
Xrealloczero(void *ptr, size_t old_size, size_t new_size)
{
    return Xreallocarrayzero(ptr, old_size, new_size, 1);
}

void *
Xreallocarrayzero_or_free(void *ptr, size_t old_nmemb, size_t new_nmemb,
                          size_t size)
{
    XReallocResult result =
        Xreallocarrayzero(ptr, old_nmemb, new_nmemb, size);

    if (!result.success)
        free(ptr);
    return result.ptr;
}

void *
Xrealloczero_or_free(void *ptr, size_t old_size, size_t new_size)
{
    return Xreallocarrayzero_or_free(ptr, old_size, new_size, 1);
}

void *
XNFreallocarrayzero(void *ptr, size_t old_nmemb, size_t new_nmemb, size_t size)
{
    XReallocResult result =
        Xreallocarrayzero(ptr, old_nmemb, new_nmemb, size);

    if (!result.success)
        FatalError("XNFreallocarrayzero: Out of memory");
    return result.ptr;
}

void *
XNFrealloczero(void *ptr, size_t old_size, size_t new_size)
{
    return XNFreallocarrayzero(ptr, old_size, new_size, 1);
}
