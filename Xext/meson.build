srcs_xext = [
    'xace.c',
    'bigreq/bigreq.c',
    'geext/geext.c',
    'dpms/dpms.c',
    'xcmisc/xcmisc.c',
    'xtest/xtest.c',
    'damage/byteswap.c',
    'damage/damageext.c',
    'doublebuffer/dbe.c',
    'doublebuffer/midbe.c',
    'record/record.c',
    'record/set.c',
    'sync/byteswap.c',
    'sync/sync.c',
]

if build_xsecurity
    srcs_xext += 'security/security.c'
endif

if build_res
    srcs_xext += 'xres/xres.c'
endif


if build_hashtable
    srcs_xext += 'hashtable.c'
endif


libxserver_xext = static_library('xserver_xext',
    srcs_xext,
    include_directories: inc,
    dependencies: common_dep,
)

subdir('xfixes')
subdir('xinput')
subdir('xkeyboard')

if build_xselinux
    subdir('xselinux')
endif

subdir('dri2')
subdir('dri3')
subdir('panoramiX')
subdir('present')
subdir('render')
subdir('composite')
if build_xwin or build_xquartz
    subdir('pseudoramiX')
endif
subdir('randr')
subdir('shape')
subdir('saver')
subdir('glx')
subdir('shm')
subdir('xv')
