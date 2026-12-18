/* SPDX-License-Identifier: MIT */

/* Test relies on assert() */
#undef NDEBUG

#include <dix-config.h>

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include <X11/X.h>
#include <X11/Xdmcp.h>

#include "os/xdmcp.h"

#include "tests-common.h"

/*
 * XdmcpRegisterConnection() keeps the connection types and the connection
 * addresses in two lists of its own. The tests get these lists from the
 * functions of libXdmcp that make them longer, and can make these functions
 * fail.
 */

static ARRAY16Ptr types;
static ARRAYofARRAY8Ptr addresses;
static bool fail_types;
static bool fail_addresses;

static const char first[4] = { 10, 0, 0, 1 };
static const char second[4] = { 10, 0, 0, 2 };

WRAP_FUNCTION(XdmcpReallocARRAY16, int, ARRAY16Ptr array, int length)
{
    IMPLEMENT_WRAP_FUNCTION_WITH_RETURN(XdmcpReallocARRAY16, array, length);
}

WRAP_FUNCTION(XdmcpReallocARRAYofARRAY8, int,
              ARRAYofARRAY8Ptr array, int length)
{
    IMPLEMENT_WRAP_FUNCTION_WITH_RETURN(XdmcpReallocARRAYofARRAY8,
                                        array, length);
}

static int test_XdmcpReallocARRAY16(ARRAY16Ptr array, int length)
{
    types = array;
    if (fail_types) {
        return 0;
    }
    return __real_XdmcpReallocARRAY16(array, length);
}

static int test_XdmcpReallocARRAYofARRAY8(ARRAYofARRAY8Ptr array, int length)
{
    addresses = array;
    if (fail_addresses) {
        return 0;
    }
    return __real_XdmcpReallocARRAYofARRAY8(array, length);
}

/* The test program runs each test in a new process: the lists are empty */
static void xdmcp_setup(void)
{
    wrapped_XdmcpReallocARRAY16 = test_XdmcpReallocARRAY16;
    wrapped_XdmcpReallocARRAYofARRAY8 = test_XdmcpReallocARRAYofARRAY8;
}

static void assert_length(int length)
{
    assert(types != NULL);
    assert(addresses != NULL);
    assert(types->length == length);
    assert(addresses->length == length);
}

static void assert_entry(int index, const char *address)
{
    assert(types->data[index] == FamilyInternet);
    assert(addresses->data[index].length == sizeof(first));
    assert(memcmp(addresses->data[index].data, address, sizeof(first)) == 0);
}

/* Each address stays in the list, and is in the list one time */
static void xdmcp_register_keeps_each_address(void)
{
    xdmcp_setup();

    XdmcpRegisterConnection(FamilyInternet, first, sizeof(first));
    XdmcpRegisterConnection(FamilyInternet, second, sizeof(second));
    XdmcpRegisterConnection(FamilyInternet, first, sizeof(first));

    assert_length(2);
    assert_entry(0, first);
    assert_entry(1, second);
}

/* The list of types is longer already when the list of addresses fails */
static void xdmcp_register_address_list_failure(void)
{
    xdmcp_setup();

    XdmcpRegisterConnection(FamilyInternet, first, sizeof(first));
    assert_length(1);

    fail_addresses = true;
    XdmcpRegisterConnection(FamilyInternet, second, sizeof(second));
    assert_length(1);
    assert_entry(0, first);

    /* a later registration puts type and address at the same index */
    fail_addresses = false;
    XdmcpRegisterConnection(FamilyInternet, second, sizeof(second));
    assert_length(2);
    assert_entry(0, first);
    assert_entry(1, second);
}

static void xdmcp_register_type_list_failure(void)
{
    xdmcp_setup();

    XdmcpRegisterConnection(FamilyInternet, first, sizeof(first));
    assert_length(1);

    fail_types = true;
    XdmcpRegisterConnection(FamilyInternet, second, sizeof(second));
    assert_length(1);
    assert_entry(0, first);

    fail_types = false;
    XdmcpRegisterConnection(FamilyInternet, second, sizeof(second));
    assert_length(2);
    assert_entry(0, first);
    assert_entry(1, second);
}

const testfunc_t *xdmcp_test(void)
{
    static const testfunc_t testfuncs[] = {
        xdmcp_register_keeps_each_address,
        xdmcp_register_address_list_failure,
        xdmcp_register_type_list_failure,
        NULL,
    };
    return testfuncs;
}
