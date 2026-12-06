module_abi_dir = join_paths(module_dir, module_abi_tag)

xorg_inc = include_directories(
    'common',
    'ddc',
    'i2c',
    'int10',
    'loader',
    'modes',
    'os-support',
    'os-support/bus',
    'parser',
    'ramdac',
    'vgahw',
)

xorg_c_args = []
xorg_c_args += '-DHAVE_XORG_CONFIG_H'
xorg_c_args += '-DXORG_NO_SDKSYMS'
xorg_c_args += ('-DXORG_MODULE_ABI_TAG="'+module_abi_tag+'"')

pciaccess_dep = []
if get_option('pciaccess')
    pciaccess_dep = dependency('pciaccess', version: '>= 0.12.901')
endif

# subdirs for convenience libraries statically linked into Xorg
subdir('common')
subdir('compat')
subdir('ddc')
if int10 != 'false'
    if int10 == 'x86emu'
        subdir('x86emu')
    endif
    subdir('int10')
endif
subdir('exa')
subdir('fbdevhw')
if build_dri1
    subdir('dri')
endif
subdir('i2c')
subdir('loader')
subdir('modes')
subdir('os-support')
subdir('parser')
subdir('ramdac')
subdir('shadowfb')
if build_glamor and build_gbm
    subdir('glamor_egl')
endif

xorg_wfb = static_library('xorg_wfb',
    'dixmods/fbmodule.c',
    include_directories: [inc, xorg_inc],
    dependencies: common_dep,
    c_args: [xorg_c_args, wfb_args],
)

xorg_shadow = static_library('xorg_shadow',
    'dixmods/shmodule.c',
    include_directories: [inc, xorg_inc],
    dependencies: common_dep,
    c_args: xorg_c_args,
)
if build_vgahw
    subdir('vgahw')
endif
subdir('xext')
subdir('xkb')

srcs_xorg = [
    '../../mi/miinitext.c',
    '../../mi/miinitext.h',
]

# Extract all the objects so that all symbols get brought into the
# server.  This prevents us from needing a global table of all symbols
# that should be exported to Xorg modules, at the expense of all
# symbols being included and public

xorg_link = [
    libxserver,
    libglxvnd,
    xorg_common,
    xorg_compat,
    xorg_loader,
    xorg_ddc,
    xorg_xkb,
    xorg_i2c,
    xorg_modes,
    xorg_os_support,
    xorg_parser,
    xorg_ramdac,
    libxserver_fb,
    libxserver_wfb,
    xorg_wfb,
    libxserver_miext_shadow,
    xorg_shadow,
    libxserver_xext_vidmode,
    libxserver_main,
    libxserver_config,
    libxserver_exa,
    xorg_exa,
]
xorg_link += [xorg_fbdevhw]
xorg_link += [xorg_shadowfb]
if build_vgahw
    xorg_link += [xorg_vgahw]
endif
if int10 != 'false'
    xorg_link += [xorg_int10]
    if int10 == 'x86emu'
        xorg_link += [xorg_x86emu]
    endif
endif
if build_glamor and build_gbm
    xorg_link += [glamor, xorg_glamoregl]
endif
if build_dri1
    xorg_link += xorg_dri
endif

if host_machine.system() in ['cygwin', 'windows']
    linker_export_flags = '-Wl,--export-all-symbols'
elif host_machine.system() in ['sunos', 'darwin']
    linker_export_flags = []
else
    linker_export_flags = '-Wl,--export-dynamic'
endif

xorg_deps = [
    pixman_dep,
    m_dep,
    dl_dep,
    pciaccess_dep,
    sha1_dep,
    dependency('xau'),
    xdmcp_dep,
    xfont2_dep,
    xshmfence_dep,
    config_dep,
    libdrm_dep,
]

if get_option('suid_wrapper')
    xorg_install_dir = get_option('libexecdir')
else
    xorg_install_dir = get_option('bindir')
endif

xserver_exec = executable(
    'Xorg',
    srcs_xorg,
    include_directories: [inc, xorg_inc],
    link_whole: xorg_link,
    dependencies: xorg_deps,
    link_args: linker_export_flags,
    c_args: xorg_c_args,
    install: true,
    install_dir: xorg_install_dir,
    implib: true,
)

# subdirs for modules loadable by Xorg
subdir('dixmods')
subdir('drivers')

install_symlink(
    'X',
    pointing_to: xserver_exec.name(),
    install_dir: join_paths(get_option('prefix'), get_option('bindir'))
    )

if get_option('suid_wrapper')
    executable('Xorg.wrap',
        'xorg-wrapper.c',
        include_directories: [inc, xorg_inc],
        dependencies: xorg_deps,
        c_args: xorg_c_args,
        install: true,
        install_dir: get_option('libexecdir'),
        install_mode: ['r-sr-xr-x', 0, 0],
    )

    # meson gets confused when there are two targets of the same name
    # within the same directory, so we use a different intermediate name.
    xorg_sh = configure_file(
        input: 'Xorg.sh.in',
        output: 'Xorg.sh',
        configuration: conf_data,
    )

    install_data(
        xorg_sh,
        install_mode: 'rwxr-xr-x',
        install_dir: join_paths(get_option('prefix'), get_option('bindir')),
        rename: [xserver_exec.name()]
    )
endif

executable('gtf',
    'utils/gtf/gtf.c',
    include_directories: [inc, xorg_inc],
    dependencies: xorg_deps,
    c_args: xorg_c_args,
    install: true,
)

# For symbol presence testing only
xorgserver_lib = shared_library(
    'xorgserver',
    srcs_xorg,
    include_directories: [inc, xorg_inc],
    link_whole: xorg_link,
    dependencies: xorg_deps,
    link_args: linker_export_flags,
    c_args: xorg_c_args,
    install: false,
)

xorgserver_dep = declare_dependency(link_with: xorgserver_lib)

install_man(configure_file(
    input: 'man/Xorg.man',
    output: 'Xorg.1',
    configuration: manpage_config,
))

if get_option('suid_wrapper')
    install_man(configure_file(
        input: 'man/Xorg.wrap.man',
        output: 'Xorg.wrap.1',
        configuration: manpage_config,
    ))

    install_man(configure_file(
        input: 'man/Xwrapper.config.man',
        output: 'Xwrapper.config.5',
        configuration: manpage_config,
    ))
endif

install_man(configure_file(
    input: 'man/xorg.conf.man',
    output: 'xorg.conf.5',
    configuration: manpage_config,
))

install_man(configure_file(
    input: 'man/xorg.conf.d.man',
    output: 'xorg.conf.d.5',
    configuration: manpage_config,
))

install_man(configure_file(
    input: 'utils/man/gtf.man',
    output: 'gtf.1',
    configuration: manpage_config,
))

subdir('doc')
