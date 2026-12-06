/*
 * Copyright © 2009 Red Hat, Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice (including the next
 * paragraph) shall be included in all copies or substantial portions of the
 * Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 *
 * Authors: Peter Hutterer
 *
 */

/**
 * @file Protocol handling for the XIQueryDevice request/reply.
 */

#include <dix-config.h>

#include <stdbool.h>
#include <X11/X.h>
#include <X11/Xatom.h>
#include <X11/extensions/XI2proto.h>

#include "dix/devices_priv.h"
#include "dix/dix_priv.h"
#include "dix/exevents_priv.h"
#include "dix/input_priv.h"
#include "dix/inpututils_priv.h"
#include "dix/request_priv.h"
#include "dix/rpcbuf_priv.h"
#include "os/fmt.h"
#include "handlers.h"

#include "inputstr.h"
#include "xkbstr.h"
#include "xkbsrv.h"
#include "xserver-properties.h"
#include "exglobals.h"
#include "privates.h"
#include "xiquerydevice.h"

static Bool ShouldSkipDevice(ClientPtr client, int deviceid, DeviceIntPtr d);
static int
 ListDeviceInfo(ClientPtr client, DeviceIntPtr dev, xXIDeviceInfo * info);
static int SizeDeviceInfo(DeviceIntPtr dev);
static void ButtonInfoData(xXIButtonInfo *info, int *mask_words,
                           unsigned char **mask, Atom **atoms);

static bool
WriteDeviceInfo(x_rpcbuf_t *rpcbuf, const xXIDeviceInfo *info)
{
    const CARD8 *name = (const CARD8 *) &info[1];
    if (!x_rpcbuf_write_CARD16(rpcbuf, info->deviceid) ||
        !x_rpcbuf_write_CARD16(rpcbuf, info->use) ||
        !x_rpcbuf_write_CARD16(rpcbuf, info->attachment) ||
        !x_rpcbuf_write_CARD16(rpcbuf, info->num_classes) ||
        !x_rpcbuf_write_CARD16(rpcbuf, info->name_len) ||
        !x_rpcbuf_write_CARD8(rpcbuf, info->enabled) ||
        !x_rpcbuf_write_CARD8(rpcbuf, info->pad) ||
        !x_rpcbuf_write_binary_pad(rpcbuf, name, info->name_len)) {
        return false;
    }

    CARD8 *any = (CARD8 *) name + pad_to_int32(info->name_len);
    for (int i = 0; i < info->num_classes; i++) {
        xXIAnyInfo *any_info = (xXIAnyInfo *) any;

        switch (any_info->type) {
        case XIButtonClass: {
            xXIButtonInfo *button = (xXIButtonInfo *) any;
            unsigned char *mask;
            Atom *labels;
            int mask_words;

            ButtonInfoData(button, &mask_words, &mask, &labels);
            x_rpcbuf_write_CARD16(rpcbuf, button->type);
            x_rpcbuf_write_CARD16(rpcbuf, button->length);
            x_rpcbuf_write_CARD16(rpcbuf, button->sourceid);
            x_rpcbuf_write_CARD16(rpcbuf, button->num_buttons);
            x_rpcbuf_write_CARD8s(rpcbuf, mask, (size_t) mask_words * 4);
            x_rpcbuf_write_CARD32s(rpcbuf, (CARD32 *) labels, button->num_buttons);
            break;
        }
        case XIKeyClass: {
            xXIKeyInfo *key = (xXIKeyInfo *) any;
            CARD32 *keycodes = (CARD32 *) &key[1];

            x_rpcbuf_write_CARD16(rpcbuf, key->type);
            x_rpcbuf_write_CARD16(rpcbuf, key->length);
            x_rpcbuf_write_CARD16(rpcbuf, key->sourceid);
            x_rpcbuf_write_CARD16(rpcbuf, key->num_keycodes);
            x_rpcbuf_write_CARD32s(rpcbuf, keycodes, key->num_keycodes);
            break;
        }
        case XIValuatorClass: {
            xXIValuatorInfo *valuator = (xXIValuatorInfo *) any;

            x_rpcbuf_write_CARD16(rpcbuf, valuator->type);
            x_rpcbuf_write_CARD16(rpcbuf, valuator->length);
            x_rpcbuf_write_CARD16(rpcbuf, valuator->sourceid);
            x_rpcbuf_write_CARD16(rpcbuf, valuator->number);
            x_rpcbuf_write_CARD32(rpcbuf, valuator->label);
            x_rpcbuf_write_CARD32(rpcbuf, valuator->min.integral);
            x_rpcbuf_write_CARD32(rpcbuf, valuator->min.frac);
            x_rpcbuf_write_CARD32(rpcbuf, valuator->max.integral);
            x_rpcbuf_write_CARD32(rpcbuf, valuator->max.frac);
            x_rpcbuf_write_CARD32(rpcbuf, valuator->value.integral);
            x_rpcbuf_write_CARD32(rpcbuf, valuator->value.frac);
            x_rpcbuf_write_CARD32(rpcbuf, valuator->resolution);
            x_rpcbuf_write_CARD8(rpcbuf, valuator->mode);
            x_rpcbuf_write_CARD8(rpcbuf, valuator->pad1);
            x_rpcbuf_write_CARD16(rpcbuf, valuator->pad2);
            break;
        }
        case XIScrollClass: {
            xXIScrollInfo *scroll = (xXIScrollInfo *) any;

            x_rpcbuf_write_CARD16(rpcbuf, scroll->type);
            x_rpcbuf_write_CARD16(rpcbuf, scroll->length);
            x_rpcbuf_write_CARD16(rpcbuf, scroll->sourceid);
            x_rpcbuf_write_CARD16(rpcbuf, scroll->number);
            x_rpcbuf_write_CARD16(rpcbuf, scroll->scroll_type);
            x_rpcbuf_write_CARD16(rpcbuf, scroll->pad0);
            x_rpcbuf_write_CARD32(rpcbuf, scroll->flags);
            x_rpcbuf_write_CARD32(rpcbuf, scroll->increment.integral);
            x_rpcbuf_write_CARD32(rpcbuf, scroll->increment.frac);
            break;
        }
        case XITouchClass: {
            xXITouchInfo *touch = (xXITouchInfo *) any;

            x_rpcbuf_write_CARD16(rpcbuf, touch->type);
            x_rpcbuf_write_CARD16(rpcbuf, touch->length);
            x_rpcbuf_write_CARD16(rpcbuf, touch->sourceid);
            x_rpcbuf_write_CARD8(rpcbuf, touch->mode);
            x_rpcbuf_write_CARD8(rpcbuf, touch->num_touches);
            break;
        }
        case XIGestureClass: {
            xXIGestureInfo *gesture = (xXIGestureInfo *) any;

            x_rpcbuf_write_CARD16(rpcbuf, gesture->type);
            x_rpcbuf_write_CARD16(rpcbuf, gesture->length);
            x_rpcbuf_write_CARD16(rpcbuf, gesture->sourceid);
            x_rpcbuf_write_CARD8(rpcbuf, gesture->num_touches);
            x_rpcbuf_write_CARD8(rpcbuf, gesture->pad0);
            break;
        }
        default:
            return false;
        }

        if (rpcbuf->error) {
            return false;
        }
        if (!any_info->length) {
            return false;
        }
        any += any_info->length * 4;
    }

    return !rpcbuf->error;
}

int
ProcXIQueryDevice(ClientPtr client)
{
    X_REQUEST_HEAD_STRUCT(xXIQueryDeviceReq);
    X_REQUEST_FIELD_CARD16(deviceid);

    DeviceIntPtr dev = NULL;
    int rc = Success;
    int i = 0, len = 0;
    char *info;
    Bool *skip = NULL;

    if (stuff->deviceid != XIAllDevices &&
        stuff->deviceid != XIAllMasterDevices) {
        rc = dixLookupDevice(&dev, stuff->deviceid, client, DixGetAttrAccess);
        if (rc != Success) {
            client->errorValue = stuff->deviceid;
            return rc;
        }
        len += SizeDeviceInfo(dev);
    }
    else {
        skip = calloc(inputInfo.numDevices, sizeof(Bool));
        if (!skip)
            return BadAlloc;

        for (dev = inputInfo.devices; dev; dev = dev->next, i++) {
            skip[i] = ShouldSkipDevice(client, stuff->deviceid, dev);
            if (!skip[i])
                len += SizeDeviceInfo(dev);
        }

        for (dev = inputInfo.off_devices; dev; dev = dev->next, i++) {
            skip[i] = ShouldSkipDevice(client, stuff->deviceid, dev);
            if (!skip[i])
                len += SizeDeviceInfo(dev);
        }
    }

    x_rpcbuf_t rpcbuf = { .swapped = client->swapped, .err_clear = TRUE };

    char *info_buf = calloc(len ? len : 1, 1);
    if (!info_buf) {
        free(skip);
        return BadAlloc;
    }
    info = info_buf;

    xXIQueryDeviceReply reply = {
        .RepType = X_XIQueryDevice,
    };

    if (dev) {
        len = ListDeviceInfo(client, dev, (xXIDeviceInfo *) info);
        if (!WriteDeviceInfo(&rpcbuf, (xXIDeviceInfo *) info)) {
            x_rpcbuf_clear(&rpcbuf);
            free(info_buf);
            free(skip);
            return BadAlloc;
        }
        info += len;
        reply.num_devices = 1;
    }
    else {
        i = 0;
        for (dev = inputInfo.devices; dev; dev = dev->next, i++) {
            if (!skip[i]) {
                len = ListDeviceInfo(client, dev, (xXIDeviceInfo *) info);
                if (!WriteDeviceInfo(&rpcbuf, (xXIDeviceInfo *) info)) {
                    x_rpcbuf_clear(&rpcbuf);
                    free(info_buf);
                    free(skip);
                    return BadAlloc;
                }
                info += len;
                reply.num_devices++;
            }
        }

        for (dev = inputInfo.off_devices; dev; dev = dev->next, i++) {
            if (!skip[i]) {
                len = ListDeviceInfo(client, dev, (xXIDeviceInfo *) info);
                if (!WriteDeviceInfo(&rpcbuf, (xXIDeviceInfo *) info)) {
                    x_rpcbuf_clear(&rpcbuf);
                    free(info_buf);
                    free(skip);
                    return BadAlloc;
                }
                info += len;
                reply.num_devices++;
            }
        }
    }

    free(info_buf);
    free(skip);

    X_REPLY_FIELD_CARD16(num_devices);

    return X_SEND_REPLY_WITH_RPCBUF(client, reply, rpcbuf);
}

/**
 * @return Whether the device should be included in the returned list.
 */
static Bool
ShouldSkipDevice(ClientPtr client, int deviceid, DeviceIntPtr dev)
{
    /* if all devices are not being queried, only master devices are */
    if (deviceid == XIAllDevices || InputDevIsMaster(dev)) {
        int rc = dixCallDeviceAccessCallback(client, dev, DixGetAttrAccess);
        if (rc == Success)
            return FALSE;
    }
    return TRUE;
}

/**
 * @return The number of bytes needed to store this device's xXIDeviceInfo
 * (and its classes).
 */
static int
SizeDeviceInfo(DeviceIntPtr dev)
{
    int len = sizeof(xXIDeviceInfo);

    /* 4-padded name */
    len += pad_to_int32(strlen(dev->name));

    return len + SizeDeviceClasses(dev);

}

/*
 * @return The number of bytes needed to store this device's classes.
 */
int
SizeDeviceClasses(DeviceIntPtr dev)
{
    int len = 0;

    if (dev->button) {
        len += sizeof(xXIButtonInfo);
        len += dev->button->numButtons * sizeof(Atom);
        len += pad_to_int32(bits_to_bytes(dev->button->numButtons));
    }

    if (dev->key) {
        XkbDescPtr xkb = dev->key->xkbInfo->desc;

        len += sizeof(xXIKeyInfo);
        len += (xkb->max_key_code - xkb->min_key_code + 1) * sizeof(uint32_t);
    }

    if (dev->valuator) {
        int i;

        len += (sizeof(xXIValuatorInfo)) * dev->valuator->numAxes;

        for (i = 0; i < dev->valuator->numAxes; i++) {
            if (dev->valuator->axes[i].scroll.type != SCROLL_TYPE_NONE)
                len += sizeof(xXIScrollInfo);
        }
    }

    if (dev->touch)
        len += sizeof(xXITouchInfo);

    if (dev->gesture)
        len += sizeof(xXIGestureInfo);

    return len;
}

/**
 * Get pointers to button information areas holding button mask and labels.
 */
static void
ButtonInfoData(xXIButtonInfo *info, int *mask_words, unsigned char **mask,
               Atom **atoms)
{
    *mask_words = bytes_to_int32(bits_to_bytes(info->num_buttons));
    *mask = (unsigned char*) &info[1];
    *atoms = (Atom*) ((*mask) + (*mask_words) * 4);
}

/**
 * Write button information into info.
 * @return Number of bytes written into info.
 */
int
ListButtonInfo(DeviceIntPtr dev, xXIButtonInfo * info, Bool reportState)
{
    unsigned char *bits;
    Atom *labels;
    int mask_len;
    int i;

    if (!dev || !dev->button)
        return 0;

    info->type = ButtonClass;
    info->num_buttons = dev->button->numButtons;
    ButtonInfoData(info, &mask_len, &bits, &labels);
    info->length = bytes_to_int32(sizeof(xXIButtonInfo)) +
        info->num_buttons + mask_len;
    info->sourceid = dev->button->sourceid;

    memset(bits, 0, mask_len * 4);

    if (reportState)
        for (i = 0; i < dev->button->numButtons; i++)
            if (BitIsOn(dev->button->down, i))
                SetBit(bits, i);

    memcpy(labels, dev->button->labels, dev->button->numButtons * sizeof(Atom));

    return info->length * 4;
}

/**
 * Write key information into info.
 * @return Number of bytes written into info.
 */
int
ListKeyInfo(DeviceIntPtr dev, xXIKeyInfo * info)
{
    int i;
    XkbDescPtr xkb = dev->key->xkbInfo->desc;
    uint32_t *kc;

    info->type = KeyClass;
    info->num_keycodes = xkb->max_key_code - xkb->min_key_code + 1;
    info->length = sizeof(xXIKeyInfo) / 4 + info->num_keycodes;
    info->sourceid = dev->key->sourceid;

    kc = (uint32_t *) &info[1];
    for (i = xkb->min_key_code; i <= xkb->max_key_code; i++, kc++)
        *kc = i;

    return info->length * 4;
}

/**
 * List axis information for the given axis.
 *
 * @return The number of bytes written into info.
 */
int
ListValuatorInfo(DeviceIntPtr dev, xXIValuatorInfo * info, int axisnumber,
                 Bool reportState)
{
    ValuatorClassPtr v = dev->valuator;

    info->type = ValuatorClass;
    info->length = sizeof(xXIValuatorInfo) / 4;
    info->label = v->axes[axisnumber].label;
    info->min.integral = v->axes[axisnumber].min_value;
    info->min.frac = 0;
    info->max.integral = v->axes[axisnumber].max_value;
    info->max.frac = 0;
    info->value = double_to_fp3232(v->axisVal[axisnumber]);
    info->resolution = v->axes[axisnumber].resolution;
    info->number = axisnumber;
    info->mode = valuator_get_mode(dev, axisnumber);
    info->sourceid = v->sourceid;

    if (!reportState)
        info->value = info->min;

    return info->length * 4;
}

int
ListScrollInfo(DeviceIntPtr dev, xXIScrollInfo * info, int axisnumber)
{
    ValuatorClassPtr v = dev->valuator;
    AxisInfoPtr axis = &v->axes[axisnumber];

    if (axis->scroll.type == SCROLL_TYPE_NONE)
        return 0;

    info->type = XIScrollClass;
    info->length = sizeof(xXIScrollInfo) / 4;
    info->number = axisnumber;
    switch (axis->scroll.type) {
    case SCROLL_TYPE_VERTICAL:
        info->scroll_type = XIScrollTypeVertical;
        break;
    case SCROLL_TYPE_HORIZONTAL:
        info->scroll_type = XIScrollTypeHorizontal;
        break;
    default:
        ErrorF("[Xi] Unknown scroll type %d. This is a bug.\n",
               axis->scroll.type);
        break;
    }
    info->increment = double_to_fp3232(axis->scroll.increment);
    info->sourceid = v->sourceid;

    info->flags = 0;

    if (axis->scroll.flags & SCROLL_FLAG_DONT_EMULATE)
        info->flags |= XIScrollFlagNoEmulation;
    if (axis->scroll.flags & SCROLL_FLAG_PREFERRED)
        info->flags |= XIScrollFlagPreferred;

    return info->length * 4;
}

/**
 * List multitouch information
 *
 * @return The number of bytes written into info.
 */
int
ListTouchInfo(DeviceIntPtr dev, xXITouchInfo * touch)
{
    touch->type = XITouchClass;
    touch->length = sizeof(xXITouchInfo) >> 2;
    touch->sourceid = dev->touch->sourceid;
    touch->mode = dev->touch->mode;
    touch->num_touches = dev->touch->num_touches;

    return touch->length << 2;
}

static Bool ShouldListGestureInfo(ClientPtr client)
{
    /* libxcb 14.1 and older are not forwards-compatible with new device classes as it does not
     * properly ignore unknown device classes. Since breaking libxcb would break quite a lot of
     * applications, we instead report Gesture device class only if the client advertised support
     * for XI 2.4. Clients may still not work in cases when a client advertises XI 2.4 support
     * and then a completely separate module within the client uses broken libxcb to call
     * XIQueryDevice.
     */
    XIClientPtr pXIClient = XIClientPriv(client);
    if (pXIClient->major_version) {
        return version_compare(pXIClient->major_version, pXIClient->minor_version, 2, 4) >= 0;
    }
    return FALSE;
}

/**
 * List gesture information
 *
 * @return The number of bytes written into info.
 */
static int
ListGestureInfo(DeviceIntPtr dev, xXIGestureInfo * gesture)
{
    gesture->type = XIGestureClass;
    gesture->length = sizeof(xXIGestureInfo) >> 2;
    gesture->sourceid = dev->gesture->sourceid;
    gesture->num_touches = dev->gesture->max_touches;

    return gesture->length << 2;
}

int
GetDeviceUse(DeviceIntPtr dev, uint16_t * attachment)
{
    DeviceIntPtr master = GetMaster(dev, MASTER_ATTACHED);
    int use;

    if (InputDevIsMaster(dev)) {
        DeviceIntPtr paired = GetPairedDevice(dev);

        use = IsPointerDevice(dev) ? XIMasterPointer : XIMasterKeyboard;
        *attachment = (paired ? paired->id : 0);
    }
    else if (!InputDevIsFloating(dev)) {
        use = IsPointerDevice(master) ? XISlavePointer : XISlaveKeyboard;
        *attachment = master->id;
    }
    else
        use = XIFloatingSlave;

    return use;
}

static int ListDeviceClasses(ClientPtr client, DeviceIntPtr dev, char *any,
                             uint16_t * nclasses);

/**
 * Write the info for device dev into the buffer pointed to by info.
 *
 * @return The number of bytes used.
 */
static int
ListDeviceInfo(ClientPtr client, DeviceIntPtr dev, xXIDeviceInfo * info)
{
    char *any = (char *) &info[1];
    int len = 0, total_len = 0;

    info->deviceid = dev->id;
    info->use = GetDeviceUse(dev, &info->attachment);
    info->num_classes = 0;
    info->name_len = strlen(dev->name);
    info->enabled = dev->enabled;
    total_len = sizeof(xXIDeviceInfo);

    len = pad_to_int32(info->name_len);
    memset(any, 0, len);
    strncpy(any, dev->name, info->name_len);
    any += len;
    total_len += len;

    total_len += ListDeviceClasses(client, dev, any, &info->num_classes);
    return total_len;
}

/**
 * Write the class info of the device into the memory pointed to by any, set
 * nclasses to the number of classes in total and return the number of bytes
 * written.
 */
static int
ListDeviceClasses(ClientPtr client, DeviceIntPtr dev,
                  char *any, uint16_t * nclasses)
{
    int total_len = 0;
    int len;
    int i;

    /* Check if the current device state should be suppressed */
    int rc = dixCallDeviceAccessCallback(client, dev, DixReadAccess);
    if (dev->button) {
        (*nclasses)++;
        len = ListButtonInfo(dev, (xXIButtonInfo *) any, rc == Success);
        any += len;
        total_len += len;
    }

    if (dev->key) {
        (*nclasses)++;
        len = ListKeyInfo(dev, (xXIKeyInfo *) any);
        any += len;
        total_len += len;
    }

    for (i = 0; dev->valuator && i < dev->valuator->numAxes; i++) {
        (*nclasses)++;
        len = ListValuatorInfo(dev, (xXIValuatorInfo *) any, i, rc == Success);
        any += len;
        total_len += len;
    }

    for (i = 0; dev->valuator && i < dev->valuator->numAxes; i++) {
        len = ListScrollInfo(dev, (xXIScrollInfo *) any, i);
        if (len)
            (*nclasses)++;
        any += len;
        total_len += len;
    }

    if (dev->touch) {
        (*nclasses)++;
        len = ListTouchInfo(dev, (xXITouchInfo *) any);
        any += len;
        total_len += len;
    }

    if (dev->gesture && ShouldListGestureInfo(client)) {
        (*nclasses)++;
        len = ListGestureInfo(dev, (xXIGestureInfo *) any);
        any += len;
        total_len += len;
    }

    return total_len;
}

