shared_module('shadowfb',
    [ 'shadowfb.c', 'sfbmodule.c'],
    include_directories: [ inc, xorg_inc ],
    dependencies: common_dep,
    c_args: xorg_c_args,
    name_suffix: module_suffix,
    install: true,
    install_dir: module_dir,
    link_with: xorg_server,
)

install_data('shadowfb.h', install_dir: xorgsdkdir)
