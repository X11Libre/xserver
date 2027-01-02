srcs_windows_clipboard = [
    'winclipboard.h',
    'textconv.c',
    'thread.c',
    'wndproc.c',
    'xevents.c',
]

xwin_clipboard = static_library(
    'XWinclipboard',
    srcs_windows_clipboard,
    include_directories: inc,
    dependencies: [
        dependency('xcb'),
        dependency('xcb-aux'),
        dependency('xcb-icccm'),
        dependency('xcb-xfixes'),
        socket_dep,
    ],
)

srcs_xwinclip = [
    'xwinclip.c',
    'debug.c',
    '../../../os/ossock.c',
]

executable(
    'xwinclip',
    srcs_xwinclip,
    dependencies: dependency('xcb'),
    include_directories: inc,
    link_with: xwin_clipboard,
    link_args: ['-lgdi32', '-lpthread'],
    override_options: ['unity=off'],
    install: true,
)

xwinclip_man = configure_file(
    input: 'xwinclip.man',
    output: 'xwinclip.1',
    configuration: manpage_config,
)
install_man(xwinclip_man)
