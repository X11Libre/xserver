xorg_exa = static_library('xorg_exa',
    'examodule.c',
    include_directories: [inc, xorg_inc],
    dependencies: common_dep,
    c_args: xorg_c_args,
)

install_man(configure_file(
    input: 'man/exa.man',
    output: 'exa.4',
    configuration: manpage_config,
))
