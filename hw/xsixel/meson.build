# SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later
#
# Copyright (C) 2026 by the Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>

xsixel_server = executable(
    'Xsixel',
    [
        'InitInput.c',
        'InitOutput.c',
        'sixel.c',
        'present.c',
        'rgb24.c',
        'pacing.c',
        '../../mi/miinitext.c',
        '../stubs/ddxBeforeReset.c',
    ],
    include_directories: inc,
    dependencies: [common_dep, dependency('libsixel'), dependency('ncursesw'), dependency('zlib')],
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
    override_options: ['unity=off'],
    install: true,
)

install_man(configure_file(
    input: 'man/Xsixel.man',
    output: 'Xsixel.1',
    configuration: manpage_config,
))
