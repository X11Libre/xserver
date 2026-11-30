subdir('kdrive')

if build_xvfb or build_xsixel
    vfb_sources = files(
        'vfb/InitInput.c',
        'vfb/InitOutput.c',
        '../mi/miinitext.c',
        'stubs/ddxBeforeReset.c',
    )
    vfb_libs = [
        libxserver_main,
        libxserver_fb,
        libxserver,
        libxserver_xkeyboard_stubs,
        libxserver_xi_stubs,
        libxserver_glx,
        libglxvnd,
    ]
endif

if build_xvfb
    subdir('vfb')
endif
if build_xsixel
    subdir('xsixel')
endif

if build_xnest
    subdir('xnest')
endif

if build_xorg
    subdir('xfree86')
endif

if build_xquartz
    subdir('xquartz')
endif

if build_xwin
    subdir('xwin')
endif
