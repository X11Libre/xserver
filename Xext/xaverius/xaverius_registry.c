/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
 *
 * Copyright © 2026 Enrico Weigelt, metux IT consult <info@metux.net>
 *
 * Xaverius process-wide PhysicalDevice registry implementation.
 *
 * Phase A: DDX-wide discovery vs Screen setup separation.
 *
 * The registry owns the process-wide inventory of PhysicalDevices served
 * by any DDX. Registration is driven by the DDX directly (through
 * XaveriusRegisterDeviceDirect), not through ScreenPtr/Screen-private
 * records or lazy client-request discovery.
 *
 * Identity resolution and duplicate-claim policy remain governed by the
 * normative registry spec; Phase A must not invent a local alternative.
 */

#include "xaverius_registry.h"
#include "xaverius_device.h"

#include <string.h>

#include "dix.h"
#include "dixstruct.h"
#include "os/fmt.h"
#include "extnsionst.h"
#include "globals.h"

/* Process-wide device registry. */
struct xorg_list xaverius_devices;
uint32_t xaverius_device_count = 0;

/*
 * Canonical identity comparison. Phase A uses a strict comparison
 * against the normative evidence hierarchy: PCI domain/bus/device/function
 * plus optional Vulkan device UUID. Two devices are the same incarnation
 * only if their PCI coordinates match and, when both report UUIDs, the
 * UUIDs match as well.
 */
static bool
xaverius_identity_equal(const XaveriusDeviceIdentity *a,
                        const XaveriusDeviceIdentity *b)
{
    if (a->domain != b->domain || a->bus != b->bus ||
        a->device != b->device || a->function != b->function)
        return false;

    if (a->has_device_uuid && b->has_device_uuid &&
        memcmp(a->device_uuid, b->device_uuid, 16) != 0)
        return false;

    return true;
}

static XaveriusDevicePtr
xaverius_find_device_locked(const XaveriusDeviceIdentity *identity)
{
    XaveriusDevicePtr dev;

    xorg_list_for_each_entry(dev, &xaverius_devices, list) {
        if (xaverius_identity_equal(&dev->identity, identity))
            return dev;
    }

    return NULL;
}

void
XaveriusRegistryInit(void)
{
    xorg_list_init(&xaverius_devices);
    xaverius_device_count = 0;
}

void
XaveriusRegistryFini(void)
{
    XaveriusDevicePtr dev, next;

    xorg_list_for_each_entry_safe(dev, next, &xaverius_devices, list) {
        xorg_list_del(&dev->list);
        free(dev->caps.device_name);
        free(dev->caps.queue_families);
        free(dev->caps.memory_types);
        free(dev->caps.memory_heaps);
        free(dev);
    }

    xaverius_device_count = 0;
}

bool
XaveriusRegisterDeviceDirect(const XaveriusDeviceIdentity *identity,
                             const XaveriusProviderCapabilities *caps)
{
    XaveriusDevicePtr dev;

    if (identity == NULL || caps == NULL)
        return false;

    /* Idempotency: an already-registered device with the same identity
     * is not re-registered or overwritten. */
    dev = xaverius_find_device_locked(identity);
    if (dev != NULL)
        return true;

    dev = calloc(1, sizeof(*dev));
    if (dev == NULL)
        return false;

    dev->xid = 0; /* assigned by XID resource allocation at publication */
    dev->identity = *identity;
    dev->status = XAVERIUS_DEVICE_STATUS_AVAILABLE;
    dev->generation = 0;
    dev->caps = *caps;  /* Phase A: metadata snapshot; ops/generation added in Phase B */

    /* Deep-copy dynamically owned fields from the snapshot. */
    if (caps->queue_families != NULL && caps->queue_family_count > 0) {
        dev->caps.queue_families =
            calloc(caps->queue_family_count, sizeof(xavQueueFamilyInfo));
        if (dev->caps.queue_families == NULL) {
            free(dev);
            return false;
        }
        memcpy(dev->caps.queue_families, caps->queue_families,
               caps->queue_family_count * sizeof(xavQueueFamilyInfo));
    }

    if (caps->memory_types != NULL && caps->memory_type_count > 0) {
        dev->caps.memory_types =
            calloc(caps->memory_type_count, sizeof(xavMemoryTypeInfo));
        if (dev->caps.memory_types == NULL) {
            free(dev->caps.queue_families);
            free(dev);
            return false;
        }
        memcpy(dev->caps.memory_types, caps->memory_types,
               caps->memory_type_count * sizeof(xavMemoryTypeInfo));
    }

    if (caps->memory_heaps != NULL && caps->memory_heap_count > 0) {
        dev->caps.memory_heaps =
            calloc(caps->memory_heap_count, sizeof(xavMemoryHeapInfo));
        if (dev->caps.memory_heaps == NULL) {
            free(dev->caps.queue_families);
            free(dev->caps.memory_types);
            free(dev);
            return false;
        }
        memcpy(dev->caps.memory_heaps, caps->memory_heaps,
               caps->memory_heap_count * sizeof(xavMemoryHeapInfo));
    }

    if (caps->device_name != NULL) {
        dev->caps.device_name = strdup(caps->device_name);
        if (dev->caps.device_name == NULL) {
            free(dev->caps.queue_families);
            free(dev->caps.memory_types);
            free(dev->caps.memory_heaps);
            free(dev);
            return false;
        }
    }

    xorg_list_append(&dev->list, &xaverius_devices);
    xaverius_device_count++;

    return true;
}

XaveriusDevicePtr
XaveriusFindDeviceByXid(XID xid)
{
    XaveriusDevicePtr dev;

    xorg_list_for_each_entry(dev, &xaverius_devices, list) {
        if (dev->xid == xid)
            return dev;
    }

    return NULL;
}

XaveriusDevicePtr
XaveriusFirstDevice(void)
{
    if (xorg_list_is_empty(&xaverius_devices))
        return NULL;

    return xorg_list_first_entry(&xaverius_devices,
                                 XaveriusDeviceRec, list);
}

XaveriusDevicePtr
XaveriusNextDevice(XaveriusDevicePtr device)
{
    struct xorg_list *next;

    if (device == NULL)
        return XaveriusFirstDevice();

    next = device->list.next;
    if (next == &xaverius_devices)
        return NULL;

    return xorg_list_first_entry(next, XaveriusDeviceRec, list);
}

uint32_t
XaveriusDeviceCount(void)
{
    return xaverius_device_count;
}

void
XaveriusSetDeviceStatus(XaveriusDevicePtr device,
                        XaveriusDeviceStatus status)
{
    if (device != NULL)
        device->status = status;
}
