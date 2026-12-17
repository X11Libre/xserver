/*

Copyright 1998, 1998  The Open Group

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

/***********************************************************************
 *
 * Request to query the state of an extension input device.
 *
 */

#include <dix-config.h>

#include <X11/extensions/XI.h>
#include <X11/extensions/XIproto.h>

#include "dix/dix_priv.h"
#include "dix/exevents_priv.h"
#include "dix/input_priv.h"
#include "dix/request_priv.h"
#include "dix/rpcbuf_priv.h"
#include "handlers.h"

#include "inputstr.h"           /* DeviceIntPtr      */
#include "windowstr.h"          /* window structure  */
#include "xkbsrv.h"
#include "xkbstr.h"

/***********************************************************************
 *
 * This procedure allows frozen events to be routed.
 *
 */

int
ProcXQueryDeviceState(ClientPtr client)
{
    int rc;
    int num_classes = 0;
    KeyClassPtr k;
    ButtonClassPtr b;
    ValuatorClassPtr v;
    DeviceIntPtr dev;

    X_REQUEST_HEAD_STRUCT(xQueryDeviceStateReq);

    rc = dixLookupDevice(&dev, stuff->deviceid, client, DixReadAccess);
    if (rc != Success && rc != BadAccess)
        return rc;

    /* dixLookupDevice() leaves dev NULL on anything other than Success,
     * including BadAccess. The code below intentionally continues on
     * BadAccess to blank out the state, but it cannot do so without a valid
     * device, so bail out rather than dereferencing NULL. */
    if (!dev)
        return rc;

    v = dev->valuator;
    if (v != NULL && v->motionHintWindow != NULL)
        MaybeStopDeviceHint(dev, client);

    k = dev->key;
    b = dev->button;

    x_rpcbuf_t rpcbuf = { .swapped = client->swapped, .err_clear = TRUE };

    if (k != NULL) {
        CARD8 keys[32] = { 0 };
        if (rc != BadAccess)
            memcpy(keys, k->down, sizeof(keys));

        x_rpcbuf_write_CARD8(&rpcbuf, KeyClass);
        x_rpcbuf_write_CARD8(&rpcbuf, sizeof(xKeyState));
        x_rpcbuf_write_CARD8(&rpcbuf,
                             k->xkbInfo->desc->max_key_code -
                             k->xkbInfo->desc->min_key_code + 1);
        x_rpcbuf_write_CARD8(&rpcbuf, 0);
        x_rpcbuf_write_CARD8s(&rpcbuf, keys, sizeof(keys));
        num_classes++;
    }

    if (b != NULL) {
        CARD8 buttons[32] = { 0 };
        if (rc != BadAccess)
            memcpy(buttons, b->down, sizeof(buttons));

        x_rpcbuf_write_CARD8(&rpcbuf, ButtonClass);
        x_rpcbuf_write_CARD8(&rpcbuf, sizeof(xButtonState));
        x_rpcbuf_write_CARD8(&rpcbuf, b->numButtons);
        x_rpcbuf_write_CARD8(&rpcbuf, 0);
        x_rpcbuf_write_CARD8s(&rpcbuf, buttons, sizeof(buttons));
        num_classes++;
    }

    if (v != NULL) {
        CARD8 mode = valuator_get_mode(dev, 0);
        mode |= (dev->proximity && !dev->proximity->in_proximity) ?
            OutOfProximity : 0;

        x_rpcbuf_write_CARD8(&rpcbuf, ValuatorClass);
        x_rpcbuf_write_CARD8(&rpcbuf, sizeof(xValuatorState) +
                             v->numAxes * sizeof(INT32));
        x_rpcbuf_write_CARD8(&rpcbuf, v->numAxes);
        x_rpcbuf_write_CARD8(&rpcbuf, mode);
        for (int i = 0; i < v->numAxes; i++) {
            INT32 value = rc != BadAccess ? (INT32) v->axisVal[i] : 0;
            x_rpcbuf_write_INT32(&rpcbuf, value);
        }
        num_classes++;
    }

    if (rpcbuf.error) {
        return BadAlloc;
    }

    xQueryDeviceStateReply reply = {
        .RepType = X_QueryDeviceState,
        .num_classes = num_classes
    };

    return X_SEND_REPLY_WITH_RPCBUF(client, reply, rpcbuf);
}
