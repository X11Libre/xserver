/*

Copyright 1993, 1998  The Open Group

Permission to use, copy, modify, distribute, and sell this software and its
documentation for any purpose is hereby granted without fee, provided that
the above copyright notice appear in all copies and that both that
copyright notice and this permission notice appear in supporting
documentation.

The above copyright notice and this permission notice shall be included
in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE OPEN GROUP BE LIABLE FOR ANY CLAIM, DAMAGES OR
OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
OTHER DEALINGS IN THE SOFTWARE.

Except as contained in this notice, the name of The Open Group shall
not be used in advertising or otherwise to promote the sale, use or
other dealings in this Software without prior written authorization
from The Open Group.

*/

#include <dix-config.h>

#include <stdint.h>
#include <stdlib.h>
#include <limits.h>
#include <X11/X.h>
#include <X11/extensions/render.h>

#include "include/misc.h"
#include "include/randrstr.h"
#include "mi/mi_priv.h"
#include "dix/screen_hooks_priv.h"
#include "dix/pixmap_storage_priv.h"

#include "scrnintstr.h"
#include "os.h"
#include "windowstr.h"
#include "resource.h"
#include "dixstruct.h"
#include "gcstruct.h"
#include "servermd.h"
#include "picturestr.h"

struct _PixmapStorageRec {
    unsigned int refcnt;
    uint64_t generation;
    void *private_data;
    PixmapStoragePrivateDestroyProc destroy;
};

static DevPrivateKeyRec pixmap_storage_key;
static uint64_t pixmap_storage_next_generation = 1;

/** Release the storage identity attached to a Pixmap being destroyed. */
static void pixmap_storage_pixmap_destroy(CallbackListPtr *pcbl, ScreenPtr pScreen,
                              PixmapPtr pixmap)
{
    PixmapStorageRec *storage;

    (void) pcbl;
    (void) pScreen;

    storage = dixGetPrivate(&pixmap->devPrivates, &pixmap_storage_key);
    if (storage) {
        dixSetPrivate(&pixmap->devPrivates, &pixmap_storage_key, NULL);
        PixmapStorageUnref(storage);
    }
}

bool PixmapStorageInit(void)
{
    return dixRegisterPrivateKey(&pixmap_storage_key, PRIVATE_PIXMAP, 0);
}

/** Allocate a fresh storage identity with a unique generation. */
static PixmapStorageRec *pixmap_storage_alloc(void)
{
    PixmapStorageRec *storage;

    if (pixmap_storage_next_generation == UINT64_MAX)
        return NULL;

    storage = calloc(1, sizeof(*storage));
    if (!storage)
        return NULL;

    storage->refcnt = 1;
    storage->generation = pixmap_storage_next_generation++;
    return storage;
}

PixmapStorageRec *PixmapStorageGet(PixmapPtr pixmap)
{
    if (!pixmap)
        return NULL;

    return dixGetPrivate(&pixmap->devPrivates, &pixmap_storage_key);
}

PixmapStorageRec *PixmapStorageCreate(PixmapPtr pixmap)
{
    PixmapStorageRec *storage;

    if (!pixmap)
        return NULL;

    storage = PixmapStorageGet(pixmap);
    if (storage)
        return storage;

    storage = pixmap_storage_alloc();
    if (!storage)
        return NULL;

    dixSetPrivate(&pixmap->devPrivates, &pixmap_storage_key, storage);
    return storage;
}

PixmapStorageRec *PixmapStorageRef(PixmapStorageRec *storage)
{
    if (!storage)
        return NULL;

    if (storage->refcnt == 0 || storage->refcnt == UINT_MAX)
        return NULL;

    storage->refcnt++;
    return storage;
}

void PixmapStorageUnref(PixmapStorageRec *storage)
{
    if (!storage)
        return;

    if (storage->refcnt == 0 || --storage->refcnt)
        return;

    if (storage->private_data && storage->destroy)
        storage->destroy(storage->private_data);
    free(storage);
}

bool PixmapStorageReplace(PixmapPtr pixmap)
{
    PixmapStorageRec *storage;
    PixmapStorageRec *old_storage;

    if (!pixmap)
        return false;

    storage = pixmap_storage_alloc();
    if (!storage)
        return false;

    old_storage = PixmapStorageGet(pixmap);
    dixSetPrivate(&pixmap->devPrivates, &pixmap_storage_key, storage);
    PixmapStorageUnref(old_storage);
    return true;
}

bool PixmapStorageShare(PixmapPtr source, PixmapPtr target)
{
    PixmapStorageRec *storage;
    PixmapStorageRec *old_storage;

    if (!source || !target)
        return false;
    if (source == target)
        return true;

    storage = PixmapStorageCreate(source);
    if (!storage)
        return false;

    old_storage = PixmapStorageGet(target);
    if (old_storage == storage)
        return true;

    if (!PixmapStorageRef(storage))
        return false;

    dixSetPrivate(&target->devPrivates, &pixmap_storage_key, storage);
    PixmapStorageUnref(old_storage);
    return true;
}

void PixmapStorageExchange(PixmapPtr a, PixmapPtr b)
{
    PixmapStorageRec *a_storage;
    PixmapStorageRec *b_storage;

    if (!a || !b || a == b)
        return;

    a_storage = PixmapStorageGet(a);
    b_storage = PixmapStorageGet(b);
    dixSetPrivate(&a->devPrivates, &pixmap_storage_key, b_storage);
    dixSetPrivate(&b->devPrivates, &pixmap_storage_key, a_storage);
}

void *PixmapStorageGetPrivate(PixmapStorageRec *storage)
{
    return storage ? storage->private_data : NULL;
}

bool PixmapStorageSetPrivate(PixmapStorageRec *storage, void *private_data,
                             PixmapStoragePrivateDestroyProc destroy)
{
    if (!storage)
        return false;

    if (storage->private_data)
        return storage->private_data == private_data &&
            storage->destroy == destroy;

    if (!private_data)
        return destroy == NULL;

    if (!destroy)
        return false;

    storage->private_data = private_data;
    storage->destroy = destroy;
    return true;
}

uint64_t PixmapStorageGeneration(PixmapStorageRec *storage)
{
    return storage ? storage->generation : 0;
}

/*
 * Scratch pixmap APIs are provided for source and binary compatibility.  In
 * older versions, DIX would store a freed scratch pixmap for future use.  This
 * optimization is not really that impactful on modern systems with decent
 * system heap management and modern CPUs, and it interferes with memory
 * analysis tools such as ASan, malloc history, etc.
 *
 * Now, these entry points just allocte/free pixmaps.
 */

/* callable by ddx */
PixmapPtr
GetScratchPixmapHeader(ScreenPtr pScreen, int width, int height, int depth,
                       int bitsPerPixel, int devKind, void *pPixData)
{
    PixmapPtr pPixmap = (*pScreen->CreatePixmap) (pScreen, 0, 0, depth, 0);
    if (pPixmap) {
        if ((*pScreen->ModifyPixmapHeader) (pPixmap, width, height, depth,
                                            bitsPerPixel, devKind, pPixData))
            return pPixmap;
        dixDestroyPixmap(pPixmap, 0);
    }
    return NullPixmap;
}

/* callable by ddx */
void
FreeScratchPixmapHeader(PixmapPtr pPixmap)
{
    if (pPixmap) {
        pPixmap->devPrivate.ptr = NULL; /* help catch/avoid heap-use-after-free */
        dixDestroyPixmap(pPixmap, 0);
    }
}

Bool
PixmapScreenInit(ScreenPtr pScreen)
{
    unsigned int pixmap_size;

    pixmap_size = sizeof(PixmapRec) + dixScreenSpecificPrivatesSize(pScreen, PRIVATE_PIXMAP);
    pScreen->totalPixmapSize =
        BitmapBytePad(pixmap_size * 8);

    dixScreenHookPixmapDestroy(pScreen, pixmap_storage_pixmap_destroy);

#ifdef CONFIG_LEGACY_NVIDIA_PADDING
    /* This field is used by the 470 and 390 proprietary nvidia DDX driver, and should always be NULL */
    pScreen->reserved_for_nvidia_470_and_390 = NULL;
#endif
    return TRUE;
}

/* callable by ddx */
PixmapPtr
AllocatePixmap(ScreenPtr pScreen, int pixDataSize)
{
    PixmapPtr pPixmap;

    if (!pScreen->totalPixmapSize)
        return NullPixmap;

    if (pScreen->totalPixmapSize > ((size_t) - 1) - pixDataSize)
        return NullPixmap;

    pPixmap = calloc(1, pScreen->totalPixmapSize + pixDataSize);
    if (!pPixmap)
        return NullPixmap;

    dixInitScreenPrivates(pScreen, pPixmap, pPixmap + 1, PRIVATE_PIXMAP);
    return pPixmap;
}

/* callable by ddx */
void
FreePixmap(PixmapPtr pPixmap)
{
    if (pixmap_storage_key.initialized)
        pixmap_storage_pixmap_destroy(NULL, pPixmap->drawable.pScreen, pPixmap);

    dixFiniPrivates(pPixmap, PRIVATE_PIXMAP);
    free(pPixmap);
}

void PixmapUnshareSecondaryPixmap(PixmapPtr secondary_pixmap)
{
    int ihandle = -1;
    ScreenPtr pScreen = secondary_pixmap->drawable.pScreen;

    if (pScreen->SetSharedPixmapBacking(secondary_pixmap, (void *)(long)ihandle))
        pixmap_storage_pixmap_destroy(NULL, pScreen, secondary_pixmap);
}

PixmapPtr PixmapShareToSecondary(PixmapPtr pixmap, ScreenPtr secondary)
{
    PixmapPtr spix;
    int ret;
    void *handle;
    ScreenPtr primary = pixmap->drawable.pScreen;
    int depth = pixmap->drawable.depth;

    spix = secondary->CreatePixmap(secondary, 0, 0, depth,
                                   CREATE_PIXMAP_USAGE_SHARED);
    if (!spix)
        return NULL;

    if (!secondary->ModifyPixmapHeader(spix, pixmap->drawable.width,
                                       pixmap->drawable.height, depth, 0,
                                       pixmap->devKind, NULL)) {
        dixDestroyPixmap(spix, 0);
        return NULL;
    }

    ret = primary->SharePixmapBacking(pixmap, secondary, &handle);
    if (ret == FALSE) {
        dixDestroyPixmap(spix, 0);
        return NULL;
    }

    /* have the secondary pixmap take a reference on the primary pixmap
       later we destroy them both at the same time */
    pixmap->refcnt++;

    spix->primary_pixmap = pixmap;

    ret = secondary->SetSharedPixmapBacking(spix, handle);
    if (ret == FALSE) {
        dixDestroyPixmap(pixmap, 0);
        dixDestroyPixmap(spix, 0);
        return NULL;
    }

    if (!PixmapStorageShare(pixmap, spix)) {
        PixmapUnshareSecondaryPixmap(spix);
        dixDestroyPixmap(pixmap, 0);
        dixDestroyPixmap(spix, 0);
        return NULL;
    }

    return spix;
}

static void
PixmapDirtyDamageDestroy(DamagePtr damage, void *closure)
{
    PixmapDirtyUpdatePtr dirty = closure;

    dirty->damage = NULL;
}

Bool
PixmapStartDirtyTracking(DrawablePtr src,
                         PixmapPtr secondary_dst,
                         int x, int y, int dst_x, int dst_y,
                         Rotation rotation)
{
    ScreenPtr screen = src->pScreen;
    PixmapDirtyUpdatePtr dirty_update;
    RegionPtr damageregion;
    RegionRec dstregion;
    BoxRec box;

    dirty_update = calloc(1, sizeof(PixmapDirtyUpdateRec));
    if (!dirty_update)
        return FALSE;

    dirty_update->src = src;
    dirty_update->secondary_dst = secondary_dst;
    dirty_update->x = x;
    dirty_update->y = y;
    dirty_update->dst_x = dst_x;
    dirty_update->dst_y = dst_y;
    dirty_update->rotation = rotation;
    dirty_update->damage = DamageCreate(NULL, PixmapDirtyDamageDestroy,
                                        DamageReportNone, TRUE, screen,
                                        dirty_update);

    if (rotation != RR_Rotate_0) {
        RRTransformCompute(x, y,
                           secondary_dst->drawable.width,
                           secondary_dst->drawable.height,
                           rotation,
                           NULL,
                           &dirty_update->transform,
                           &dirty_update->f_transform,
                           &dirty_update->f_inverse);
    }
    if (!dirty_update->damage) {
        free(dirty_update);
        return FALSE;
    }

    /* Damage destination rectangle so that the destination pixmap contents
     * will get fully initialized
     */
    box.x1 = dirty_update->x;
    box.y1 = dirty_update->y;
    if (dirty_update->rotation == RR_Rotate_90 ||
        dirty_update->rotation == RR_Rotate_270) {
        box.x2 = dirty_update->x + secondary_dst->drawable.height;
        box.y2 = dirty_update->y + secondary_dst->drawable.width;
    } else {
        box.x2 = dirty_update->x + secondary_dst->drawable.width;
        box.y2 = dirty_update->y + secondary_dst->drawable.height;
    }
    RegionInit(&dstregion, &box, 1);
    damageregion = DamageRegion(dirty_update->damage);
    RegionUnion(damageregion, damageregion, &dstregion);
    RegionUninit(&dstregion);

    DamageRegister(src, dirty_update->damage);
    xorg_list_add(&dirty_update->ent, &screen->pixmap_dirty_list);
    return TRUE;
}

Bool
PixmapStopDirtyTracking(DrawablePtr src, PixmapPtr secondary_dst)
{
    ScreenPtr screen = src->pScreen;
    PixmapDirtyUpdatePtr ent, safe;

    xorg_list_for_each_entry_safe(ent, safe, &screen->pixmap_dirty_list, ent) {
        if (ent->src == src && ent->secondary_dst == secondary_dst) {
            if (ent->damage)
                DamageDestroy(ent->damage);
            xorg_list_del(&ent->ent);
            free(ent);
        }
    }
    return TRUE;
}

void
PixmapDirtyCopyArea(PixmapPtr dst, DrawablePtr src,
                    int x, int y, int dst_x, int dst_y,
                    RegionPtr dirty_region)
{
    ScreenPtr pScreen = src->pScreen;
    int n;
    BoxPtr b;
    GCPtr pGC;

    n = RegionNumRects(dirty_region);
    b = RegionRects(dirty_region);

    pGC = GetScratchGC(src->depth, pScreen);
    if (pScreen->root) {
        ChangeGCVal subWindowMode;

        subWindowMode.val = IncludeInferiors;
        ChangeGC(NULL, pGC, GCSubwindowMode, &subWindowMode);
    }
    ValidateGC(&dst->drawable, pGC);

    while (n--) {
        BoxRec dst_box;
        int w, h;

        dst_box = *b;
        w = dst_box.x2 - dst_box.x1;
        h = dst_box.y2 - dst_box.y1;

        (void) pGC->ops->CopyArea(src,
                                  &dst->drawable,
                                  pGC,
                                  x + dst_box.x1,
                                  y + dst_box.y1,
                                  w,
                                  h,
                                  dst_x + dst_box.x1,
                                  dst_y + dst_box.y1);
        b++;
    }
    FreeScratchGC(pGC);
}

static void
PixmapDirtyCompositeRotate(PixmapPtr dst_pixmap,
                           PixmapDirtyUpdatePtr dirty,
                           RegionPtr dirty_region)
{
    ScreenPtr pScreen = dirty->src->pScreen;
    PictFormatPtr format = PictureWindowFormat(pScreen->root);
    PicturePtr src, dst;
    XID include_inferiors = IncludeInferiors;
    int n = RegionNumRects(dirty_region);
    BoxPtr b = RegionRects(dirty_region);
    int error;

    src = CreatePicture(None,
                        dirty->src,
                        format,
                        CPSubwindowMode,
                        &include_inferiors, serverClient, &error);
    if (!src)
        return;

    dst = CreatePicture(None,
                        &dst_pixmap->drawable,
                        format, 0L, NULL, serverClient, &error);
    if (!dst)
        return;

    error = SetPictureTransform(src, &dirty->transform);
    if (error)
        return;
    while (n--) {
        BoxRec dst_box;

        dst_box = *b;
        dst_box.x1 += dirty->x;
        dst_box.x2 += dirty->x;
        dst_box.y1 += dirty->y;
        dst_box.y2 += dirty->y;
        pixman_f_transform_bounds(&dirty->f_inverse, &dst_box);

        CompositePicture(PictOpSrc,
                         src, NULL, dst,
                         dst_box.x1,
                         dst_box.y1,
                         0, 0,
                         dst_box.x1,
                         dst_box.y1,
                         dst_box.x2 - dst_box.x1,
                         dst_box.y2 - dst_box.y1);
        b++;
    }

    FreePicture(src, None);
    FreePicture(dst, None);
}

/*
 * this function can possibly be improved and optimised, by clipping
 * instead of iterating
 * Drivers are free to implement their own version of this.
 */
Bool PixmapSyncDirtyHelper(PixmapDirtyUpdatePtr dirty)
{
    ScreenPtr pScreen = dirty->src->pScreen;
    RegionPtr region = DamageRegion(dirty->damage);
    PixmapPtr dst;
    SourceValidateProcPtr SourceValidate;
    RegionRec pixregion;
    BoxRec box;

    dst = dirty->secondary_dst->primary_pixmap;
    if (!dst)
        dst = dirty->secondary_dst;

    box.x1 = 0;
    box.y1 = 0;
    if (dirty->rotation == RR_Rotate_90 ||
        dirty->rotation == RR_Rotate_270) {
        box.x2 = dst->drawable.height;
        box.y2 = dst->drawable.width;
    } else {
        box.x2 = dst->drawable.width;
        box.y2 = dst->drawable.height;
    }
    RegionInit(&pixregion, &box, 1);

    /*
     * SourceValidate is used by the software cursor code
     * to pull the cursor off of the screen when reading
     * bits from the frame buffer. Bypassing this function
     * leaves the software cursor in place
     */
    SourceValidate = pScreen->SourceValidate;
    pScreen->SourceValidate = miSourceValidate;

    RegionTranslate(&pixregion, dirty->x, dirty->y);
    RegionIntersect(&pixregion, &pixregion, region);

    if (RegionNil(&pixregion)) {
        RegionUninit(&pixregion);
        return FALSE;
    }

    RegionTranslate(&pixregion, -dirty->x, -dirty->y);

    if (!pScreen->root || dirty->rotation == RR_Rotate_0)
        PixmapDirtyCopyArea(dst, dirty->src, dirty->x, dirty->y,
                            dirty->dst_x, dirty->dst_y, &pixregion);
    else
        PixmapDirtyCompositeRotate(dst, dirty, &pixregion);
    pScreen->SourceValidate = SourceValidate;
    return TRUE;
}
