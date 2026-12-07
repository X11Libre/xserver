xorg_exa = shared_module('exa',
    'examodule.c',
    include_directories: [inc, xorg_inc],
    dependencies: common_dep,
    link_with: [libxserver_exa, xserver_exec],
    c_args: xorg_c_args,
    name_suffix: module_suffix,
    install: true,
    install_dir: module_abi_dir,
)

install_man(configure_file(
    input: 'man/exa.man',
    output: 'exa.4',
    configuration: manpage_config,
))
