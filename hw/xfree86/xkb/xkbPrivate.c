#include <xorg-config.h>

#include <X11/X.h>

#include "Xext/xkeyboard/xkbsrv_priv.h"

int
XkbDDXPrivate(DeviceIntPtr dev, KeyCode key, XkbAction *act)
{
    (void) dev;
    (void) key;
    (void) act;
    return 0;
}
