#include "xaverius.h"
#include "xaverius_device.h"
#include "xaverius_compute.h"
#include "xaverius_proto.h"
#include "extnsionst.h"
#include "xf86.h"
#include "dixstruct.h"

int XAveriusExtensionMajorOpcode = 0;
static int XAveriusEventBase = 0;

static void
XAveriusExtensionInit(ExtensionEntry *extEntry)
{
    XAveriusExtensionMajorOpcode = extEntry->base;
    XAveriusEventBase = extEntry->eventBase;

    extEntry->base = XAveriusExtensionMajorOpcode;
    extEntry->errorBase = extEntry->errorBase;
    extEntry->eventBase = XAveriusEventBase;

    xaverius_device_init();
    xaverius_compute_init();
}

static void
XAveriusExtensionFini(ExtensionEntry *extEntry)
{
    xaverius_device_fini();
    xaverius_compute_fini();
}

int
xaverius_extension_init(void)
{
    ExtensionEntry *extEntry = AddExtension(XAVERIUS_EXTENSION_NAME, 0, 0,
                                            ProcXAveriusDispatch,
                                            SProcXAveriusDispatch,
                                            XAveriusExtensionFini,
                                            StandardMinorOpcode);
    if (!extEntry)
        return -1;

    XAveriusExtensionInit(extEntry);

    return 0;
}

void
xaverius_extension_fini(void)
{
    XAveriusExtensionFini(NULL);
}