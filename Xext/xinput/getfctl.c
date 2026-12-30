/************************************************************

Copyright 1989, 1998  The Open Group

Permission to use, copy, modify, distribute, and sell this software and its
documentation for any purpose is hereby granted without fee, provided that
the above copyright notice appear in all copies and that both that
copyright notice and this permission notice appear in supporting
documentation.

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
OPEN GROUP BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN
AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

Except as contained in this notice, the name of The Open Group shall not be
used in advertising or otherwise to promote the sale, use or other dealings
in this Software without prior written authorization from The Open Group.

Copyright 1989 by Hewlett-Packard Company, Palo Alto, California.

			All Rights Reserved

Permission to use, copy, modify, and distribute this software and its
documentation for any purpose and without fee is hereby granted,
provided that the above copyright notice appear in all copies and that
both that copyright notice and this permission notice appear in
supporting documentation, and that the name of Hewlett-Packard not be
used in advertising or publicity pertaining to distribution of the
software without specific, written prior permission.

HEWLETT-PACKARD DISCLAIMS ALL WARRANTIES WITH REGARD TO THIS SOFTWARE, INCLUDING
ALL IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS, IN NO EVENT SHALL
HEWLETT-PACKARD BE LIABLE FOR ANY SPECIAL, INDIRECT OR CONSEQUENTIAL DAMAGES OR
ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS,
WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION,
ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS
SOFTWARE.

********************************************************/

/********************************************************************
 *
 *  Get feedback control attributes for an extension device.
 *
 */

#include <dix-config.h>

#include <X11/extensions/XI.h>
#include <X11/extensions/XIproto.h>

#include "dix/dix_priv.h"
#include "dix/request_priv.h"
#include "dix/rpcbuf_priv.h"
#include "handlers.h"

#include "inputstr.h"           /* DeviceIntPtr      */

/***********************************************************************
 *
 * This procedure copies KbdFeedbackClass data, swapping if necessary.
 *
 */

/***********************************************************************
 *
 * This procedure copies PtrFeedbackClass data, swapping if necessary.
 *
 */

/***********************************************************************
 *
 * This procedure copies IntegerFeedbackClass data, swapping if necessary.
 *
 */

/***********************************************************************
 *
 * This procedure copies StringFeedbackClass data, swapping if necessary.
 *
 */

/***********************************************************************
 *
 * This procedure copies LedFeedbackClass data, swapping if necessary.
 *
 */

/***********************************************************************
 *
 * This procedure copies BellFeedbackClass data, swapping if necessary.
 *
 */

/***********************************************************************
 *
 * Get the feedback control state.
 *
 */

int
ProcXGetFeedbackControl(ClientPtr client)
{
    int rc;
    DeviceIntPtr dev;
    KbdFeedbackPtr k;
    PtrFeedbackPtr p;
    IntegerFeedbackPtr i;
    StringFeedbackPtr s;
    BellFeedbackPtr b;
    LedFeedbackPtr l;

    X_REQUEST_HEAD_STRUCT(xGetFeedbackControlReq);

    rc = dixLookupDevice(&dev, stuff->deviceid, client, DixGetAttrAccess);
    if (rc != Success)
        return rc;

    xGetFeedbackControlReply reply = {
        .RepType = X_GetFeedbackControl,
    };

    x_rpcbuf_t rpcbuf = { .swapped = client->swapped, .err_clear = TRUE };

    for (k = dev->kbdfeed; k; k = k->next) {
        reply.num_feedbacks++;
        x_rpcbuf_write_CARD8(&rpcbuf, KbdFeedbackClass);
        x_rpcbuf_write_CARD8(&rpcbuf, k->ctrl.id);
        x_rpcbuf_write_CARD16(&rpcbuf, sizeof(xKbdFeedbackState));
        x_rpcbuf_write_CARD16(&rpcbuf, k->ctrl.bell_pitch);
        x_rpcbuf_write_CARD16(&rpcbuf, k->ctrl.bell_duration);
        x_rpcbuf_write_CARD32(&rpcbuf, k->ctrl.leds);
        x_rpcbuf_write_CARD32(&rpcbuf, k->ctrl.leds);
        x_rpcbuf_write_CARD8(&rpcbuf, (CARD8) k->ctrl.autoRepeat);
        x_rpcbuf_write_CARD8(&rpcbuf, (CARD8) k->ctrl.click);
        x_rpcbuf_write_CARD8(&rpcbuf, (CARD8) k->ctrl.bell);
        x_rpcbuf_write_CARD8(&rpcbuf, 0);
        x_rpcbuf_write_CARD8s(&rpcbuf, k->ctrl.autoRepeats, 32);
    }
    for (p = dev->ptrfeed; p; p = p->next) {
        reply.num_feedbacks++;
        x_rpcbuf_write_CARD8(&rpcbuf, PtrFeedbackClass);
        x_rpcbuf_write_CARD8(&rpcbuf, p->ctrl.id);
        x_rpcbuf_write_CARD16(&rpcbuf, sizeof(xPtrFeedbackState));
        x_rpcbuf_write_CARD8(&rpcbuf, 0);
        x_rpcbuf_write_CARD8(&rpcbuf, 0);
        x_rpcbuf_write_CARD16(&rpcbuf, p->ctrl.num);
        x_rpcbuf_write_CARD16(&rpcbuf, p->ctrl.den);
        x_rpcbuf_write_CARD16(&rpcbuf, p->ctrl.threshold);
    }
    for (s = dev->stringfeed; s; s = s->next) {
        reply.num_feedbacks++;
        x_rpcbuf_write_CARD8(&rpcbuf, StringFeedbackClass);
        x_rpcbuf_write_CARD8(&rpcbuf, s->ctrl.id);
        x_rpcbuf_write_CARD16(&rpcbuf, sizeof(xStringFeedbackState) +
                              s->ctrl.num_symbols_supported * sizeof(KeySym));
        x_rpcbuf_write_CARD16(&rpcbuf, s->ctrl.max_symbols);
        x_rpcbuf_write_CARD16(&rpcbuf, s->ctrl.num_symbols_supported);
        x_rpcbuf_write_CARD32s(&rpcbuf, (CARD32 *) s->ctrl.symbols_supported,
                               s->ctrl.num_symbols_supported);
    }
    for (i = dev->intfeed; i; i = i->next) {
        reply.num_feedbacks++;
        x_rpcbuf_write_CARD8(&rpcbuf, IntegerFeedbackClass);
        x_rpcbuf_write_CARD8(&rpcbuf, i->ctrl.id);
        x_rpcbuf_write_CARD16(&rpcbuf, sizeof(xIntegerFeedbackState));
        x_rpcbuf_write_CARD32(&rpcbuf, i->ctrl.resolution);
        x_rpcbuf_write_INT32(&rpcbuf, i->ctrl.min_value);
        x_rpcbuf_write_INT32(&rpcbuf, i->ctrl.max_value);
    }
    for (l = dev->leds; l; l = l->next) {
        reply.num_feedbacks++;
        x_rpcbuf_write_CARD8(&rpcbuf, LedFeedbackClass);
        x_rpcbuf_write_CARD8(&rpcbuf, l->ctrl.id);
        x_rpcbuf_write_CARD16(&rpcbuf, sizeof(xLedFeedbackState));
        x_rpcbuf_write_CARD32(&rpcbuf, l->ctrl.led_mask);
        x_rpcbuf_write_CARD32(&rpcbuf, l->ctrl.led_values);
    }
    for (b = dev->bell; b; b = b->next) {
        reply.num_feedbacks++;
        x_rpcbuf_write_CARD8(&rpcbuf, BellFeedbackClass);
        x_rpcbuf_write_CARD8(&rpcbuf, b->ctrl.id);
        x_rpcbuf_write_CARD16(&rpcbuf, sizeof(xBellFeedbackState));
        x_rpcbuf_write_CARD8(&rpcbuf, (CARD8) b->ctrl.percent);
        x_rpcbuf_write_CARD8(&rpcbuf, 0);
        x_rpcbuf_write_CARD8(&rpcbuf, 0);
        x_rpcbuf_write_CARD8(&rpcbuf, 0);
        x_rpcbuf_write_CARD16(&rpcbuf, b->ctrl.pitch);
        x_rpcbuf_write_CARD16(&rpcbuf, b->ctrl.duration);
    }

    if (!reply.num_feedbacks) {
        return BadMatch;
    }
    if (rpcbuf.error) {
        return BadAlloc;
    }

    X_REPLY_FIELD_CARD16(num_feedbacks);

    return X_SEND_REPLY_WITH_RPCBUF(client, reply, rpcbuf);
}
