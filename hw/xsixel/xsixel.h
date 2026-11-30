/* SPDX-License-Identifier: MIT */
#pragma once
#include "scrnintstr.h"
#include "input.h"

void xsixelOpen(int *width, int *height);
void xsixelClose(void);
Bool xsixelAttach(ScreenPtr screen);
void xsixelInput(DeviceIntPtr keyboard, DeviceIntPtr pointer);
