vfb_glamor = []
vfb_args = ['-DVFB_SERVER_NAME="Xvfb"']
if build_glamor
    vfb_glamor += glamor
    vfb_args += '-DVFB_GLAMOR'
endif

xvfb_server = executable(
    'Xvfb',
    vfb_sources,
    include_directories: inc,
    dependencies: common_dep,
    c_args: vfb_args,
    link_with: [vfb_glamor, vfb_libs],
    install: true,
)

install_man(configure_file(
    input: 'man/Xvfb.man',
    output: 'Xvfb.1',
    configuration: manpage_config,
))
