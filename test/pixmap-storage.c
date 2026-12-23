/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */

#undef NDEBUG

#include <dix-config.h>

#include <assert.h>
#include <stdlib.h>

#include "include/pixmapstr.h"
#include "dix/pixmap_storage_priv.h"
#include "include/privates.h"
#include "tests-common.h"

typedef struct {
    unsigned int *destroy_count;
} PixmapStorageTestPrivateRec;

static void
pixmap_storage_test_private_destroy(void *data)
{
    PixmapStorageTestPrivateRec *private = data;

    (*private->destroy_count)++;
    free(private);
}

static PixmapPtr
pixmap_storage_test_create_pixmap(void)
{
    PixmapPtr pixmap;

    pixmap = dixAllocateScreenObjectWithPrivates(NULL, PixmapRec,
                                                  PRIVATE_PIXMAP);
    assert(pixmap);
    return pixmap;
}

static void
pixmap_storage_test_init(void)
{
    dixResetPrivates();
    assert(PixmapStorageInit());
}

static void
test_pixmap_storage_replacement_preserves_retained_identity(void)
{
    unsigned int destroy_count = 0;
    PixmapStorageTestPrivateRec *private;
    PixmapStorageRec *old_storage;
    PixmapStorageRec *new_storage;
    PixmapPtr pixmap;
    uint64_t old_generation;

    pixmap_storage_test_init();
    pixmap = pixmap_storage_test_create_pixmap();
    old_storage = PixmapStorageCreate(pixmap);
    assert(old_storage);
    old_generation = PixmapStorageGeneration(old_storage);

    private = calloc(1, sizeof(*private));
    assert(private);
    private->destroy_count = &destroy_count;
    assert(PixmapStorageSetPrivate(old_storage, private,
                                   pixmap_storage_test_private_destroy));
    assert(PixmapStorageRef(old_storage) == old_storage);

    assert(PixmapStorageReplace(pixmap));
    new_storage = PixmapStorageGet(pixmap);
    assert(new_storage && new_storage != old_storage);
    assert(PixmapStorageGeneration(new_storage) > old_generation);
    assert(PixmapStorageGetPrivate(old_storage) == private);
    assert(destroy_count == 0);

    assert(PixmapStorageGetPrivate(new_storage) == NULL);

    FreePixmap(pixmap);
    assert(destroy_count == 0);
    assert(PixmapStorageGetPrivate(old_storage) == private);

    PixmapStorageUnref(old_storage);
    assert(destroy_count == 1);
    assert(!dixPrivatesCreated(PRIVATE_PIXMAP));
}

static void
test_pixmap_storage_share_and_exchange_preserve_ownership(void)
{
    unsigned int destroy_count = 0;
    PixmapStorageTestPrivateRec *private;
    PixmapStorageRec *shared_storage;
    PixmapPtr first;
    PixmapPtr second;

    pixmap_storage_test_init();
    first = pixmap_storage_test_create_pixmap();
    second = pixmap_storage_test_create_pixmap();

    shared_storage = PixmapStorageCreate(first);
    assert(shared_storage);
    private = calloc(1, sizeof(*private));
    assert(private);
    private->destroy_count = &destroy_count;
    assert(PixmapStorageSetPrivate(shared_storage, private,
                                   pixmap_storage_test_private_destroy));

    assert(PixmapStorageShare(first, second));
    assert(PixmapStorageGet(first) == shared_storage);
    assert(PixmapStorageGet(second) == shared_storage);

    assert(PixmapStorageReplace(first));
    assert(PixmapStorageGet(first) != shared_storage);
    assert(PixmapStorageGet(second) == shared_storage);
    assert(destroy_count == 0);

    PixmapStorageExchange(first, second);
    assert(PixmapStorageGet(first) == shared_storage);
    assert(PixmapStorageGet(second) != shared_storage);

    FreePixmap(first);
    assert(destroy_count == 1);
    FreePixmap(second);
    assert(!dixPrivatesCreated(PRIVATE_PIXMAP));
}

static void
test_pixmap_storage_private_requires_destroy_proc(void)
{
    PixmapStorageRec *storage;
    PixmapPtr pixmap;
    void *private_data;

    pixmap_storage_test_init();
    pixmap = pixmap_storage_test_create_pixmap();
    storage = PixmapStorageCreate(pixmap);
    assert(storage);

    private_data = malloc(1);
    assert(private_data);
    assert(!PixmapStorageSetPrivate(storage, private_data, NULL));
    free(private_data);
    FreePixmap(pixmap);
    assert(!dixPrivatesCreated(PRIVATE_PIXMAP));
}

static void
test_pixmap_storage_private_destroyed_with_last_pixmap(void)
{
    unsigned int destroy_count = 0;
    PixmapStorageTestPrivateRec *private;
    PixmapStorageRec *storage;
    PixmapPtr pixmap;

    pixmap_storage_test_init();
    pixmap = pixmap_storage_test_create_pixmap();
    storage = PixmapStorageCreate(pixmap);
    assert(storage);

    private = calloc(1, sizeof(*private));
    assert(private);
    private->destroy_count = &destroy_count;
    assert(PixmapStorageSetPrivate(storage, private,
                                   pixmap_storage_test_private_destroy));
    assert(PixmapStorageSetPrivate(storage, private,
                                   pixmap_storage_test_private_destroy));
    assert(!PixmapStorageSetPrivate(storage, NULL,
                                    pixmap_storage_test_private_destroy));

    FreePixmap(pixmap);
    assert(destroy_count == 1);
    assert(!dixPrivatesCreated(PRIVATE_PIXMAP));
}

const testfunc_t *
pixmap_storage_test(void)
{
    static const testfunc_t testfuncs[] = {
        test_pixmap_storage_replacement_preserves_retained_identity,
        test_pixmap_storage_share_and_exchange_preserve_ownership,
        test_pixmap_storage_private_destroyed_with_last_pixmap,
        test_pixmap_storage_private_requires_destroy_proc,
        NULL,
    };

    return testfuncs;
}
