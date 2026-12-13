/* SPDX-License-Identifier: MIT OR X11
 *
 * Copyright © 2026 stefan11111 <stefan11111@shitposting.expert>
 */

#ifndef DRMMODE_BO_H
#define DRMMODE_BO_H

#include <gbm.h>

#include "drm_defines.h"
#include "drmmode_display.h"

enum {
    DRMMODE_FRONT_BO = 1 << 0,
    DRMMODE_CURSOR_BO = 1 << 1,
};

void*
gbm_bo_get_map(struct gbm_bo *bo);

Bool
gbm_bo_get_used_modifiers(struct gbm_bo *bo);

/* Create the best bo of a given type */
drmmode_bo*
drmmode_bo_create(drmmode_ptr drmmode, Bool do_map,
                  uint32_t width, uint32_t height,
                  int type);

/* dmabuf import */
drmmode_bo*
drmmode_bo_from_fd(drmmode_ptr drmmode, Bool do_map,
                   int fd_handle, uint32_t pitch, uint32_t size);

void
drmmode_bo_destroy(drmmode_ptr drmmode, drmmode_bo *bo);

void*
drmmode_bo_get_map(drmmode_bo *bo);

uint32_t
drmmode_bo_get_stride(drmmode_bo *bo);

uint32_t
drmmode_bo_get_handle(drmmode_bo *bo);

uint32_t
drmmode_bo_get_height(drmmode_bo *bo);

int
drmmode_bo_add_fb(drmmode_ptr drmmode, drmmode_bo *bo, uint32_t *fb_id);

/* A bit of a misnomer, this is a dmabuf export */
int
drmmode_bo_import(drmmode_ptr drmmode, struct gbm_bo *bo,
                  uint32_t *fb_id);

static inline uint32_t
drmmode_gbm_format_for_depth(int depth)
{
    switch (depth) {
    case 8:
        return GBM_FORMAT_R8;
    case 15:
        return GBM_FORMAT_ARGB1555;
    case 16:
        return GBM_FORMAT_RGB565;
    case 24:
        return GBM_FORMAT_XRGB8888;
    case 30:
        /* XXX Is this format right? https://github.com/X11Libre/xserver/pull/1396/files#r2523698616 XXX */
        return GBM_FORMAT_ARGB2101010;
    case 32:
        return GBM_FORMAT_ARGB8888;
    }

    /* Unsupported depth */
    return GBM_FORMAT_ARGB8888;
}

#endif /* DRMMODE_BO_H */
