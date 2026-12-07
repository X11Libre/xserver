shared_module(
    'wfb',
    'fbmodule.c',

    include_directories: [inc, xorg_inc],
    c_args: [ xorg_c_args, wfb_args ],
    dependencies: common_dep,
    link_whole: libxserver_wfb,
    link_with: xorg_server,

    name_suffix: module_suffix,
    install: true,
    install_dir: module_dir,
)

shadow_lib = shared_module(
    'shadow',
    'shmodule.c',

    include_directories: [inc, xorg_inc],
    c_args: xorg_c_args,
    dependencies: common_dep,
    link_whole: libxserver_miext_shadow,
    link_with: xorg_server,

    name_suffix: module_suffix,
    install: true,
    install_dir: module_dir,
)

if build_glx
    glx_lib = shared_module(
        'glx',
        [ 'glxmodule.c', srcs_glxdri2 ],

        include_directories: [ inc, xorg_inc, glx_inc ],
        c_args: [ xorg_c_args, glx_align64 ],
        dependencies: [ common_dep, dl_dep, dri_dep ],
        link_whole: libxserver_glx,
        link_with: xorg_server,

        name_suffix: module_suffix,
        install: true,
        install_dir: module_dir / 'extensions'
    )
endif
