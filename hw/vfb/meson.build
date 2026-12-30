srcs = [
    'InitInput.c',
    'InitOutput.c',
    '../../mi/miinitext.c',
    '../../mi/miinitext.h',
    '../stubs/ddxBeforeReset.c',
]

vfb_glamor = []
if build_glamor
    vfb_glamor += [ glamor, glamor_ddxcomp_internal ]
endif

xvfb_server = executable(
    'Xvfb',
    srcs,
    include_directories: inc,
    dependencies: common_dep,
    link_with: [
        vfb_glamor,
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
    input: 'man/Xvfb.man',
    output: 'Xvfb.1',
    configuration: manpage_config,
))

# This second Xvfb is compiled with a test-only static extension.  The normal
# Xvfb target and production server paths do not contain the integration hook.
if meson.get_compiler('c').has_link_argument('-Wl,-wrap')
    xvfb_iris_integration_server = executable(
        'Xvfb-iris-integration-test',
        srcs + ['../../test/iris-xvfb-integration.c'],
        c_args: ['-DIRIS_XVFB_INTEGRATION_TEST'],
        include_directories: inc,
        dependencies: common_dep,
        link_args: ['-Wl,-wrap,CloseDownConnection', '-Wl,-wrap,WriteFdToClient'],
        link_with: [
            vfb_glamor,
            libxserver_main,
            libxserver_fb,
            libxserver,
            libxserver_xkeyboard_stubs,
            libxserver_xi_stubs,
            libxserver_glx,
            libglxvnd,
        ],
    )
endif

