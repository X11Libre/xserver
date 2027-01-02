# SPDX-License-Identifier: MIT OR X11

srcs = [
    'sdl.c',
    'sdlclip.c',
    'sdlcursor.c',
    'sdlexec.c',
    'sdlfonts.c',
    'sdlhost.c',
    'sdlinit.c',
    'sdlinput.c',
    '../../stubs/ddxBeforeReset.c',
]

xsdl_c_args = [
    '-DXSDL_XSERVER_VERSION="@0@"'.format(meson.project_version()),
]

xsdl_dep = [
    common_dep,
    dependency('sdl3', version: '>= 3.2.0'),
]

# GLX: OpenGL from remote programs, drawn by the graphics card of this
# computer through SDL (option -Dglx=true). Not for Windows at this time.
if build_glx and host_machine.system() != 'windows'
    srcs += 'sdlglx.c'
    xsdl_c_args += '-DXSDL_GLX'
    xsdl_dep += dependency('gl', version: '>= 1.2')
endif

xsdl_server = executable(
    'Xsdl',
    srcs,
    include_directories: [
        inc,
        include_directories('../src'),
    ],
    dependencies: xsdl_dep,
    c_args: xsdl_c_args,
    # Windows: no console window when the user starts it with a double click
    win_subsystem: 'windows',
    link_with: [
        libxserver_main,
        kdrive,
        libxserver_fb,
        libxserver,
        libxserver_config,
        libxserver_xkeyboard_stubs,
        libxserver_xi_stubs,
        libxserver_glx,
        libglxvnd,
    ],
    install: true,
)

xsdl_man = configure_file(
    input: 'man/Xsdl.man',
    output: 'Xsdl.1',
    configuration: manpage_config,
)
install_man(xsdl_man)
