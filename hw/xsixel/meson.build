xsixel_server = executable(
    'Xsixel',
    vfb_sources, 'sixel.c', 'present.c',
    include_directories: inc,
    dependencies: [common_dep, dependency('libsixel'), dependency('ncursesw')],
    c_args: ['-DXSIXEL', '-DVFB_SERVER_NAME="Xsixel"'],
    link_with: [libxserver_miext_shadow, vfb_libs],
    install: true,
)

install_man(configure_file(
    input: 'man/Xsixel.man',
    output: 'Xsixel.1',
    configuration: manpage_config,
))
