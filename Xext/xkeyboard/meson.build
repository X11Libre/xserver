srcs_xkb = [
    'ddxBeep.c',
    'ddxCtrls.c',
    'ddxLEDs.c',
    'ddxLoad.c',
    'maprules.c',
    'xkmread.c',
    'xkbtext.c',
    'xkbfmisc.c',
    'xkbout.c',
    'xkb.c',
    'xkbUtils.c',
    'xkbEvents.c',
    'xkbAccessX.c',
    'xkbLEDs.c',
    'xkbInit.c',
    'xkbActions.c',
    'xkbPrKeyEv.c',
    'XKBMisc.c',
    'XKBAlloc.c',
    'XKBGAlloc.c',
    'XKBMAlloc.c',
]

libxserver_xkeyboard = static_library('xserver_xkeyboard',
    srcs_xkb,
    include_directories: inc,
    dependencies: common_dep,
    override_options: ['unity_size=4'],
)

srcs_xkb_stubs = [
    'ddxKillSrv.c',
    'ddxPrivate.c',
    'ddxVT.c',
]

libxserver_xkeyboard_stubs = static_library('xserver_xkeyboard_stubs',
    srcs_xkb_stubs,
    include_directories: inc,
    dependencies: common_dep,
    override_options: ['unity_size=4'],
)
