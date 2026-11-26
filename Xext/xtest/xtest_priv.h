#ifndef XTEST_PRIV_H
#define XTEST_PRIV_H

/* Private helpers for XTest, shared between Xext/xtest/xtest.c and the
 * unit-test harness in test/xtest.c. */

#include <X11/extensions/XIproto.h>

int XTestCopyValuators(int *valuators, int base, int numAxes,
                       deviceValuator *dv);

#endif
