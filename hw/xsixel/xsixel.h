/* SPDX-License-Identifier: MIT */
#pragma once
#include "scrnintstr.h"
#include "input.h"

void xsixelOpen(int *width, int *height);
void xsixelClose(void);
Bool xsixelAttach(ScreenPtr screen);
void xsixelInput(DeviceIntPtr keyboard, DeviceIntPtr pointer);
Bool xsixelWantsCellSize(void);
void xsixelStartOutput(int width, int height, int cols, int rows, int cw, int ch);
void xsixelStopOutput(void);
