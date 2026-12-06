xsixel_server = executable(
    'Xsixel',
    [
        'InitInput.c',
        'InitOutput.c',
        'sixel.c',
        'present.c',
        '../../mi/miinitext.c',
        '../stubs/ddxBeforeReset.c',
    ],
    include_directories: inc,
    dependencies: [common_dep, dependency('libsixel'), dependency('ncursesw')],
    link_with: [
        libxserver_miext_shadow,
        libxserver_main,
        libxserver_fb,
        libxserver,
        libxserver_xkeyboard_stubs,
        libxserver_xi_stubs,
        libxserver_glx,
        libglxvnd,
    ],
    install: true,
)

install_man(configure_file(
    input: 'man/Xsixel.man',
    output: 'Xsixel.1',
    configuration: manpage_config,
))
