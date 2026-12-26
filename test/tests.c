#include <string.h>
#include "tests.h"
#include "tests-common.h"

int verbose = 0;

int
main(int argc, char **argv)
{
    run_test(list_test);
    run_test(list_zeroinit_test);
    run_test(modesetting_pageflip_state_test);
    run_test(sha1_test);
    run_test(string_test);

#ifdef XORG_TESTS
    run_test(dri3_test);
    run_test(fixes_test);
    run_test(input_test);
    run_test(listener_test);
    run_test(misc_test);
    run_test(signal_logging_test);
    run_test(touch_test);
    run_test(xfree86_test);
    run_test(xtrans_fd_test);
    run_test(xkb_test);
    run_test(xtest_test);
    run_test(ddc_tests);
    run_test(iris_buffer_export_test);
    run_test(iris_generation_registry_test);
    run_test(iris_lease_state_test);
    run_test(pixmap_storage_test);
#ifdef RES_TESTS
    run_test(hashtabletest_test);
#endif

#ifdef LDWRAP_TESTS
    run_test(writefd_error_test);
#ifdef XDMCP_TESTS
    run_test(xdmcp_test);
#endif
    run_test(iris_client_state_test);
    run_test(protocol_xchangedevicecontrol_test);

    run_test(protocol_xiqueryversion_test);
    run_test(protocol_xiquerydevice_test);
    run_test(protocol_xiselectevents_test);
    run_test(protocol_xigetselectedevents_test);
    run_test(protocol_xisetclientpointer_test);
    run_test(protocol_xigetclientpointer_test);
    run_test(protocol_xipassivegrabdevice_test);
    run_test(protocol_xipassivegrabdevice_key_modes_test);
    run_test(protocol_xiquerypointer_test);
    run_test(protocol_xiwarppointer_test);
    run_test(protocol_eventconvert_test);
    run_test(xi2_test);
#endif

#endif /* XORG_TESTS */

    return 0;
}
