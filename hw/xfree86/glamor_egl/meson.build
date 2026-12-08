glamoregl_src = [
    'glamor_xf86_egl.c',
    'glamor_eglmodule.c',
    'glamor_xf86_xv.c',
    'glamor_ddxcomp_xf86.c',
]

xorg_glamoregl = static_library(
    'xorg_glamoregl',
    glamoregl_src,

    include_directories: [inc, xorg_inc],
    c_args: xorg_c_args,
    dependencies: [
        common_dep,
        libdrm_dep,
        gbm_dep,
    ],
    link_with: [glamor],
)
