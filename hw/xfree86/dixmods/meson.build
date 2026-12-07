shared_module(
    'wfb',
    'fbmodule.c',

    include_directories: [inc, xorg_inc],
    c_args: [ xorg_c_args, wfb_args ],
    dependencies: common_dep,
    link_whole: libxserver_wfb,
    link_with: xserver_exec,

    name_suffix: module_suffix,
    install: true,
    install_dir: module_abi_dir,
)

shared_module(
    'shadow',
    'shmodule.c',

    include_directories: [inc, xorg_inc],
    c_args: xorg_c_args,
    dependencies: common_dep,
    link_whole: libxserver_miext_shadow,
    link_with: xserver_exec,

    name_suffix: module_suffix,
    install: true,
    install_dir: module_abi_dir,
)

if build_glx
    shared_module(
        'glx',
        [ 'glxmodule.c', srcs_glxdri2 ],

        include_directories: [ inc, xorg_inc ],
        c_args: [ xorg_c_args, glx_align64 ],
        dependencies: [ common_dep, dl_dep, dri_dep ],
        link_whole: libxserver_glx,
        link_with: xserver_exec,

        name_suffix: module_suffix,
        install: true,
        install_dir: join_paths(module_abi_dir, 'extensions')
    )
endif
