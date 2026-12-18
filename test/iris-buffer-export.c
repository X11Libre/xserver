/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 */

#undef NDEBUG

#include <dix-config.h>

#include <stddef.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include "Xext/iris/iris_priv.h"
#include "tests-common.h"

static IrisBufferExportRec valid_export(void)
{
    IrisBufferExportRec export;

    memset(&export, 0, sizeof(export));
    export.width = 1920;
    export.height = 1080;
    export.fourcc = 0x34325258;
    export.plane_count = 1;
    export.object_count = 1;
    export.object_fds[0] = 10;
    export.strides[0] = 7680;
    export.object_index[0] = 0;
    export.producer_fence_fd = 11;
    return export;
}

static void test_export_close_deduplicates_descriptors(void)
{
    int first[2];
    int second[2];
    IrisBufferExportRec export;

    assert(pipe(first) == 0);
    assert(pipe(second) == 0);
    memset(&export, 0, sizeof(export));
    for (unsigned int i = 0; i < IRIS_BUFFER_MAX_OBJECTS; i++) {
        export.object_fds[i] = -1;
    }
    export.object_fds[0] = first[0];
    export.object_fds[1] = first[0];
    export.object_fds[2] = second[0];
    export.producer_fence_fd = first[0];

    IrisBufferExportClose(&export);

    errno = 0;
    assert(fcntl(first[0], F_GETFD) == -1 && errno == EBADF);
    errno = 0;
    assert(fcntl(second[0], F_GETFD) == -1 && errno == EBADF);
    for (unsigned int i = 0; i < IRIS_BUFFER_MAX_OBJECTS; i++) {
        assert(export.object_fds[i] == -1);
    }
    assert(export.producer_fence_fd == -1);

    close(first[1]);
    close(second[1]);
}

static void test_valid_single_plane_export(void)
{
    IrisBufferExportRec export = valid_export();

    assert(IrisBufferExportValidate(&export));
}

static void test_fd_zero_is_valid(void)
{
    IrisBufferExportRec export = valid_export();

    export.object_fds[0] = 0;
    export.producer_fence_fd = 1;
    assert(IrisBufferExportValidate(&export));
}

static void test_valid_multi_plane_export(void)
{
    IrisBufferExportRec export = valid_export();

    export.plane_count = 2;
    export.object_count = 2;
    export.object_fds[1] = 12;
    export.strides[1] = 1920;
    export.offsets[1] = 4096;
    export.object_index[1] = 1;
    assert(IrisBufferExportValidate(&export));

    export.object_index[1] = 0;
    export.object_count = 1;
    assert(IrisBufferExportValidate(&export));
}

static void test_invalid_dimensions_and_format(void)
{
    IrisBufferExportRec export = valid_export();

    export.width = 0;
    assert(!IrisBufferExportValidate(&export));
    export = valid_export();
    export.height = 0;
    assert(!IrisBufferExportValidate(&export));
    export = valid_export();
    export.fourcc = 0;
    assert(!IrisBufferExportValidate(&export));
}

static void test_invalid_plane_and_object_counts(void)
{
    IrisBufferExportRec export = valid_export();

    export.plane_count = 0;
    assert(!IrisBufferExportValidate(&export));
    export = valid_export();
    export.plane_count = IRIS_BUFFER_MAX_PLANES + 1;
    assert(!IrisBufferExportValidate(&export));
    export = valid_export();
    export.object_count = 0;
    assert(!IrisBufferExportValidate(&export));
    export = valid_export();
    export.object_count = IRIS_BUFFER_MAX_OBJECTS + 1;
    assert(!IrisBufferExportValidate(&export));
}

static void test_invalid_fd_ownership_layout(void)
{
    IrisBufferExportRec export = valid_export();

    export.object_fds[0] = -1;
    assert(!IrisBufferExportValidate(&export));
    export = valid_export();
    export.producer_fence_fd = -1;
    assert(!IrisBufferExportValidate(&export));
    export = valid_export();
    export.producer_fence_fd = export.object_fds[0];
    assert(!IrisBufferExportValidate(&export));
    export = valid_export();
    export.object_count = 2;
    export.object_fds[1] = export.object_fds[0];
    assert(!IrisBufferExportValidate(&export));
}

static void test_reject_unreferenced_objects(void)
{
    IrisBufferExportRec export = valid_export();

    export.object_count = 2;
    export.object_fds[1] = 12;
    assert(!IrisBufferExportValidate(&export));

    export.plane_count = 2;
    export.strides[1] = 1920;
    export.object_index[1] = 1;
    assert(IrisBufferExportValidate(&export));
}

static void test_reject_null_export(void)
{
    assert(!IrisBufferExportValidate(NULL));
}

static void test_invalid_plane_metadata(void)
{
    IrisBufferExportRec export = valid_export();

    export.strides[0] = 0;
    assert(!IrisBufferExportValidate(&export));
    export = valid_export();
    export.object_index[0] = export.object_count;
    assert(!IrisBufferExportValidate(&export));
}

const testfunc_t *
iris_buffer_export_test(void)
{
    static const testfunc_t testfuncs[] = {
        test_export_close_deduplicates_descriptors,
        test_valid_single_plane_export,
        test_fd_zero_is_valid,
        test_valid_multi_plane_export,
        test_invalid_dimensions_and_format,
        test_invalid_plane_and_object_counts,
        test_invalid_fd_ownership_layout,
        test_invalid_plane_metadata,
        test_reject_unreferenced_objects,
        test_reject_null_export,
        NULL,
    };

    return testfuncs;
}
