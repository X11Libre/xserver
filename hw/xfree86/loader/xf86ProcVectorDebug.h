/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */
#ifndef XF86_PROC_VECTOR_DEBUG_H
#define XF86_PROC_VECTOR_DEBUG_H

#include <inttypes.h>
#include <stdint.h>
#include <string.h>

#ifdef HAVE_DLFCN_H
#include <dlfcn.h>
#endif

#include "dixstruct.h"
#include "os.h"

typedef int (*xf86ProcVectorProc)(ClientPtr);

typedef struct {
    xf86ProcVectorProc proc[256];
    xf86ProcVectorProc swapped[256];
} xf86ProcVectorDebugSnapshot;

/**
 * @brief Save the current core and byte-swapped request dispatch vectors.
 */
static inline void
xf86ProcVectorDebugBegin(xf86ProcVectorDebugSnapshot *snapshot)
{
    memcpy(snapshot->proc, ProcVector, sizeof(snapshot->proc));
    memcpy(snapshot->swapped, SwappedProcVector, sizeof(snapshot->swapped));
}

/**
 * @brief Log request dispatch vector entries changed by an xf86 driver callback.
 *
 * When available, dladdr() resolves the target module and supplies the base
 * used to calculate an offset suitable for locating code in the binary.
 */
static inline void
xf86ProcVectorDebugEnd(const xf86ProcVectorDebugSnapshot *snapshot,
                       const char *driver, const char *callback)
{
    for (unsigned int opcode = 0; opcode < 256; opcode++) {
        xf86ProcVectorProc current = ProcVector[opcode];
        if (current != snapshot->proc[opcode]) {
#ifdef HAVE_DLFCN_H
            Dl_info info = { 0 };
#endif
            LogMessage(X_WARNING,
                       "xf86 ProcVector debug: driver %s callback %s changed opcode %u: %p -> %p\n",
                       driver ? driver : "<unknown>", callback,
                       opcode, (void *)(uintptr_t)snapshot->proc[opcode],
                       (void *)(uintptr_t)current);
#ifdef HAVE_DLFCN_H
            if (current && dladdr((void *)(uintptr_t)current, &info)) {
                uintptr_t offset = (uintptr_t)current - (uintptr_t)info.dli_fbase;
                LogMessage(X_WARNING,
                           "xf86 ProcVector debug: target %s, symbol %s, base %p, offset 0x%" PRIxPTR "\n",
                           info.dli_fname[0] ? info.dli_fname : "<unknown>",
                           info.dli_sname ? info.dli_sname : "<no symbol>",
                           info.dli_fbase, offset);
            }
#endif
        }

        current = SwappedProcVector[opcode];
        if (current != snapshot->swapped[opcode]) {
#ifdef HAVE_DLFCN_H
            Dl_info info = { 0 };
#endif
            LogMessage(X_WARNING,
                       "xf86 SwappedProcVector debug: driver %s callback %s changed opcode %u: %p -> %p\n",
                       driver ? driver : "<unknown>", callback,
                       opcode, (void *)(uintptr_t)snapshot->swapped[opcode],
                       (void *)(uintptr_t)current);
#ifdef HAVE_DLFCN_H
            if (current && dladdr((void *)(uintptr_t)current, &info)) {
                uintptr_t offset = (uintptr_t)current - (uintptr_t)info.dli_fbase;
                LogMessage(X_WARNING,
                           "xf86 SwappedProcVector debug: target %s, symbol %s, base %p, offset 0x%" PRIxPTR "\n",
                           info.dli_fname[0] ? info.dli_fname : "<unknown>",
                           info.dli_sname ? info.dli_sname : "<no symbol>",
                           info.dli_fbase, offset);
            }
#endif
        }
    }
}

#endif /* XF86_PROC_VECTOR_DEBUG_H */
