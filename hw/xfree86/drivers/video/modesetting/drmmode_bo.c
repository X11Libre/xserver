/* SPDX-License-Identifier: MIT OR X11
 *
 * Copyright © 2026 stefan11111 <stefan11111@shitposting.expert>
 */

#include <stddef.h>

#include <stdbool.h>
#include <stdint.h>

#include "dix-config.h"

#include "dix.h" /* ARRAY_SIZE() */

#include "dix/dix_priv.h"

#include <drm_fourcc.h>
#include <drm_mode.h>

#include <xf86drm.h>
#include "xf86Crtc.h"

#include "driver.h"
#include "drmmode_bo.h"

typedef struct {
    void* map_data; /* Opaque ptr for the mapped region */
    void* map_addr; /* Address of the map, what we actually want to use */
    bool used_modifiers;
} bo_priv_t;

/**
 * Thin wrapper around gbm_bo_{create,map,unmap}
 * that creates and maps (if necessary) the "best"
 * buffer of a certain type that we can create.
 *
 * Any needed mapping is done when creating the buffer,
 * and unmapping is handeled automatically by the gbm
 * loader through the destroy_user_data callback.
 */

#define TRY_CREATE(proc, data, do_map, ...) \
    do { \
        struct gbm_bo *ret = (proc)(__VA_ARGS__); \
        if (ret && (!(do_map) || gbm_bo_map_or_free(ret, (data)))) { \
            return ret; \
        } \
    } while (0);

static inline uint32_t
get_opaque_format(uint32_t format)
{
    switch (format) {
    case DRM_FORMAT_ARGB8888:
        return DRM_FORMAT_XRGB8888;
    case DRM_FORMAT_ARGB2101010:
        return DRM_FORMAT_XRGB2101010;
    default:
        return format;
    }
}

static void
destroy_user_data(struct gbm_bo *bo, void* _data)
{
    bo_priv_t *data = _data;
    if (!data) {
        return;
    }

    if (data->map_data) {
        gbm_bo_unmap(bo, data->map_data);
    }
    free(data);
}

void*
gbm_bo_get_map(struct gbm_bo *bo)
{
    bo_priv_t *data = gbm_bo_get_user_data(bo);
    return data ? data->map_addr : NULL;
}

Bool
gbm_bo_get_used_modifiers(struct gbm_bo *bo)
{
    bo_priv_t *data = gbm_bo_get_user_data(bo);
    return data ? data->used_modifiers : FALSE;
}

static inline Bool
gbm_bo_map_all(struct gbm_bo *bo, bo_priv_t *data)
{
    uint32_t stride = 0;

    if (!bo || !data) {
        return FALSE;
    }

    if (data->map_addr) {
        return TRUE;
    }

    uint32_t width = gbm_bo_get_width(bo);
    uint32_t height = gbm_bo_get_height(bo);

    /* must be NULL before the map call */
    data->map_data = NULL;

    /* While reading from gpu memory is often very slow, we do allow it */
    data->map_addr = gbm_bo_map(bo, 0, 0, width, height,
                                GBM_BO_TRANSFER_READ_WRITE,
                                &stride, &data->map_data);

    return !!data->map_addr;
}

static inline Bool
gbm_bo_map_or_free(struct gbm_bo *bo, bo_priv_t *data)
{
    if (gbm_bo_map_all(bo, data)) {
        return TRUE;
    }

    if (bo) {
        gbm_bo_destroy(bo);
    }
    return FALSE;
}

static inline struct gbm_bo*
gbm_bo_create_and_map(struct gbm_device *gbm,
                      bo_priv_t *data,
                      bool do_map,
                      uint32_t width, uint32_t height,
                      uint32_t format,
                      const uint64_t *modifiers,
                      const unsigned int count,
                      uint32_t flags)
{
    if (!data) {
        return NULL;
    }

#ifdef GBM_BO_WITH_MODIFIERS
    if (count && modifiers) {
        data->used_modifiers = TRUE;
#ifdef GBM_BO_WITH_MODIFIERS2
        TRY_CREATE(gbm_bo_create_with_modifiers2, data, do_map,
                   gbm, width, height, format, modifiers, count, flags);
#endif
        TRY_CREATE(gbm_bo_create_with_modifiers, data, do_map,
                   gbm, width, height, format, modifiers, count);
    }
#endif

    data->used_modifiers = FALSE;
    TRY_CREATE(gbm_bo_create, data, do_map,
               gbm, width, height, format, flags);
    return NULL;
}

static inline struct gbm_bo*
gbm_bo_create_and_map_with_flag_list(struct gbm_device *gbm,
                                     bo_priv_t *data,
                                     bool do_map,
                                     uint32_t width, uint32_t height,
                                     uint32_t format,
                                     const uint64_t *modifiers,
                                     const unsigned int count,
                                     const uint32_t *flag_list,
                                     unsigned int flag_count)
{
    struct gbm_bo *ret = NULL;
    for (unsigned int i = 0; i < flag_count && !ret; i++) {
        ret = gbm_bo_create_and_map(gbm, data, do_map,
                                    width, height, format,
                                    modifiers, count,
                                    flag_list[i]);
    }

    return ret;
}

static inline struct gbm_bo*
gbm_create_front_bo(drmmode_ptr drmmode, Bool do_map,
                    bo_priv_t *data,
                    unsigned width, unsigned height)
{
    struct gbm_bo *ret = NULL;
    uint32_t format = drmmode_gbm_format_for_depth(drmmode->scrn->depth);

    uint32_t num_modifiers = 0;
    uint64_t *modifiers = NULL;

    static const uint32_t front_flag_list[] = { /* best flags */
                                                GBM_BO_USE_RENDERING | GBM_BO_USE_SCANOUT |
                                                GBM_BO_USE_FRONT_RENDERING,

                                                /* if front_rendering is unsupported */
                                                GBM_BO_USE_RENDERING | GBM_BO_USE_SCANOUT,

                                                /* linear buffers */
                                                GBM_BO_USE_LINEAR | GBM_BO_USE_SCANOUT |
                                                GBM_BO_USE_FRONT_RENDERING,

                                                GBM_BO_USE_WRITE | GBM_BO_USE_SCANOUT,
                                              };

    const int dumb_offset = ARRAY_SIZE(front_flag_list) - 1;
    int offset = 0;

#ifdef GBM_BO_WITH_MODIFIERS
    num_modifiers = get_modifiers_set(drmmode->scrn, format, &modifiers,
                                      FALSE, TRUE, TRUE);
#endif

    if (do_map) {
        offset = dumb_offset;
    }

    ret = gbm_bo_create_and_map_with_flag_list(drmmode->gbm,
                                               data,
                                               do_map,
                                               width, height,
                                               format,
                                               modifiers, num_modifiers,
                                               front_flag_list + offset,
                                               ARRAY_SIZE(front_flag_list) - offset);

#ifdef GBM_BO_WITH_MODIFIERS
    free(modifiers);
#endif

    return ret;
}
static inline struct gbm_bo*
gbm_create_cursor_bo(drmmode_ptr drmmode, Bool do_map,
                     bo_priv_t *data,
                     uint32_t width, uint32_t height)
{
    static const uint32_t cursor_flag_list[] = { /* best flags */
#if 0 /* Seems to have issues for now */
                                                 GBM_BO_USE_CURSOR,
#endif

#if 0 /* Use these ones too if we ever need to */
                                                 GBM_BO_USE_CURSOR | GBM_BO_USE_LINEAR,
                                                 GBM_BO_USE_LINEAR,
#endif

                                                /* For older mesa */
                                                 GBM_BO_USE_CURSOR | GBM_BO_USE_WRITE,
                                               };

    /* Assume whatever bpp we have for the primary plane, we also have for the cursor plane */
    int bpp = drmmode->kbpp;

    /**
     * Assume the depth for the cursor is the same as the bpp,
     * even if this is not true for the primary plane (e.g., even if bpp is 32, but drmmode->scrn->depth is 24).
     */
    uint32_t format = drmmode_gbm_format_for_depth(bpp);

    return gbm_bo_create_and_map_with_flag_list(drmmode->gbm,
                                                data,
                                                do_map,
                                                width, height,
                                                format,
                                                NULL, 0,
                                                cursor_flag_list,
                                                ARRAY_SIZE(cursor_flag_list));
}

static struct gbm_bo*
gbm_create_best_bo(drmmode_ptr drmmode, Bool do_map,
                   uint32_t width, uint32_t height,
                   int type)
{
    struct gbm_bo *ret = NULL;
    bo_priv_t* data = calloc(1, sizeof(*data));
    if (!data) {
        return NULL;
    }

    switch (type) {
    case DRMMODE_FRONT_BO:
        ret = gbm_create_front_bo(drmmode, do_map, data, width, height);
        break;
    case DRMMODE_CURSOR_BO:
        ret = gbm_create_cursor_bo(drmmode, do_map, data, width, height);
        break;
    }

    if (!ret) {
        free(data);
        return NULL;
    }

    gbm_bo_set_user_data(ret, data, destroy_user_data);
    return ret;
}

/* dmabuf import */
static struct gbm_bo*
gbm_back_bo_from_fd_internal(drmmode_ptr drmmode, bo_priv_t *data, Bool do_map, struct gbm_import_fd_data *import_data)
{
    TRY_CREATE(gbm_bo_import, data, do_map,
               drmmode->gbm, GBM_BO_IMPORT_FD, import_data,
               GBM_BO_USE_RENDERING | GBM_BO_USE_SCANOUT);

    TRY_CREATE(gbm_bo_import, data, do_map,
               drmmode->gbm, GBM_BO_IMPORT_FD, import_data,
               GBM_BO_USE_RENDERING | GBM_BO_USE_SCANOUT | GBM_BO_USE_WRITE);

    return NULL;
}

static struct gbm_bo*
gbm_back_bo_from_fd(drmmode_ptr drmmode, Bool do_map, int fd_handle, uint32_t pitch, uint32_t size)
{
    struct gbm_bo *ret;

    /* pitch == width * cpp */
    int width = pitch / drmmode->cpp;
    /* size == pitch * height */
    int height = size / pitch;

    int depth = drmmode->scrn->depth > 0 ?
                drmmode->scrn->depth : drmmode->kbpp;

    uint32_t format = drmmode_gbm_format_for_depth(depth);

    struct gbm_import_fd_data import_data = {.fd = fd_handle,
                                             .width = width,
                                             .height = height,
                                             .stride = pitch,
                                             .format = format,
                                            };

    bo_priv_t* data = calloc(1, sizeof(*data));
    if (!data) {
        return NULL;
    }

    data->used_modifiers = FALSE;

    ret = gbm_back_bo_from_fd_internal(drmmode, data, do_map, &import_data);
    if (!ret) {
        free(data);
        return NULL;
    }

    gbm_bo_set_user_data(ret, data, destroy_user_data);
    return ret;
}

/* A bit of a misnomer, this is a dmabuf export */
int
drmmode_bo_import(drmmode_ptr drmmode, struct gbm_bo *bo,
                  uint32_t *fb_id)
{
    uint32_t width = gbm_bo_get_width(bo);
    uint32_t height = gbm_bo_get_height(bo);

#ifdef GBM_BO_WITH_MODIFIERS
    modesettingPtr ms = modesettingPTR(drmmode->scrn);
    if (bo && ms->kms_has_modifiers &&
        gbm_bo_get_modifier(bo) != DRM_FORMAT_MOD_INVALID) {
        int num_fds;

        num_fds = gbm_bo_get_plane_count(bo);
        if (num_fds > 0) {
            int i;
            uint32_t format;
            uint32_t handles[GBM_MAX_PLANES] = {0};
            uint32_t strides[GBM_MAX_PLANES] = {0};
            uint32_t offsets[GBM_MAX_PLANES] = {0};
            uint64_t modifiers[GBM_MAX_PLANES] = {0};

            format = gbm_bo_get_format(bo);
            format = get_opaque_format(format);
            for (i = 0; i < num_fds; i++) {
                handles[i] = gbm_bo_get_handle_for_plane(bo, i).u32;
                strides[i] = gbm_bo_get_stride_for_plane(bo, i);
                offsets[i] = gbm_bo_get_offset(bo, i);
                modifiers[i] = gbm_bo_get_modifier(bo);
            }

            return drmModeAddFB2WithModifiers(drmmode->fd, width, height,
                                              format, handles, strides,
                                              offsets, modifiers, fb_id,
                                              DRM_MODE_FB_MODIFIERS);
        }
    }
#endif
    return drmModeAddFB(drmmode->fd, width, height,
                        drmmode->scrn->depth, drmmode->kbpp,
                        gbm_bo_get_stride(bo),
                        gbm_bo_get_handle(bo).u32, fb_id);
}

/* Takes ownership of bo->dumb; frees bo on failure */
static drmmode_bo*
drmmode_bo_finish_dumb(drmmode_ptr drmmode, drmmode_bo *bo, Bool do_map)
{
    if (bo->dumb && (!do_map || dumb_bo_map(drmmode->fd, bo->dumb) == 0)) {
        return bo;
    }

    if (bo->dumb) {
        dumb_bo_destroy(drmmode->fd, bo->dumb);
    }
    free(bo);
    return NULL;
}

drmmode_bo*
drmmode_bo_create(drmmode_ptr drmmode, Bool do_map,
                  uint32_t width, uint32_t height,
                  int type)
{
    drmmode_bo *bo = calloc(1, sizeof(*bo));
    if (!bo) {
        return NULL;
    }

    bo->width = width;
    bo->height = height;

    if (!drmmode->gbm) {
        bo->dumb = dumb_bo_create(drmmode->fd, width, height, drmmode->kbpp);
        return drmmode_bo_finish_dumb(drmmode, bo, do_map);
    }

    bo->gbm = gbm_create_best_bo(drmmode, do_map, width, height, type);
    if (!bo->gbm) {
        free(bo);
        return NULL;
    }
    return bo;
}

drmmode_bo*
drmmode_bo_from_fd(drmmode_ptr drmmode, Bool do_map,
                   int fd_handle, uint32_t pitch, uint32_t size)
{
    drmmode_bo *bo = calloc(1, sizeof(*bo));
    if (!bo) {
        return NULL;
    }

    bo->width = pitch / drmmode->cpp;
    bo->height = size / pitch;

    if (!drmmode->gbm) {
        bo->dumb = dumb_get_bo_from_fd(drmmode->fd, fd_handle, pitch, size);
        return drmmode_bo_finish_dumb(drmmode, bo, do_map);
    }

    bo->gbm = gbm_back_bo_from_fd(drmmode, do_map, fd_handle, pitch, size);
    if (!bo->gbm) {
        free(bo);
        return NULL;
    }
    return bo;
}

void
drmmode_bo_destroy(drmmode_ptr drmmode, drmmode_bo *bo)
{
    if (!bo) {
        return;
    }

    if (bo->gbm) {
        gbm_bo_destroy(bo->gbm);
    }
    if (bo->dumb) {
        dumb_bo_destroy(drmmode->fd, bo->dumb);
    }
    free(bo);
}

void*
drmmode_bo_get_map(drmmode_bo *bo)
{
    if (!bo) {
        return NULL;
    }
    if (bo->gbm) {
        return gbm_bo_get_map(bo->gbm);
    }
    return bo->dumb ? bo->dumb->ptr : NULL;
}

uint32_t
drmmode_bo_get_stride(drmmode_bo *bo)
{
    return bo->gbm ? gbm_bo_get_stride(bo->gbm) : bo->dumb->pitch;
}

uint32_t
drmmode_bo_get_handle(drmmode_bo *bo)
{
    return bo->gbm ? gbm_bo_get_handle(bo->gbm).u32 : bo->dumb->handle;
}

uint32_t
drmmode_bo_get_height(drmmode_bo *bo)
{
    return bo->gbm ? gbm_bo_get_height(bo->gbm) : bo->height;
}

int
drmmode_bo_add_fb(drmmode_ptr drmmode, drmmode_bo *bo, uint32_t *fb_id)
{
    if (bo->gbm) {
        return drmmode_bo_import(drmmode, bo->gbm, fb_id);
    }

    return drmModeAddFB(drmmode->fd, bo->width, bo->height,
                        drmmode->scrn->depth, drmmode->kbpp,
                        bo->dumb->pitch, bo->dumb->handle, fb_id);
}
