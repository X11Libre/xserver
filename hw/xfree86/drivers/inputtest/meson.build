inputtestdrv_srcs = [
    'xf86-input-inputtest.c',
]

shared_module(
    'inputtest_drv',
    inputtestdrv_srcs,
    name_prefix: '',

    include_directories: [inc, xorg_inc],
    c_args: xorg_c_args,
    dependencies: [common_dep],

    name_suffix: module_suffix,
    install: true,
    install_dir: module_dir / 'input',

    link_with: xorg_server,
)

install_man(configure_file(
    input: 'inputtestdrv.man',
    output: 'inputtestdrv.4',
    configuration: manpage_config,
))

install_data('xf86-input-inputtest-protocol.h', install_dir: xorgsdkdir)
