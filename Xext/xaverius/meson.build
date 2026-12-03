srcs_xaverius = [
    'init.c',
    'dispatch.c',
    'registry.c',
    'screen.c',
]

libxserver_xaverius = static_library('xserver_xaverius',
    srcs_xaverius,
    include_directories: inc,
    link_with: xorg_loader,
    dependencies: common_dep,
)
