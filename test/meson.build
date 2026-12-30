simple_xinit = executable(
    'simple-xinit',
    'simple-xinit.c',
    include_directories: inc,
    dependencies: [ xproto_dep ],
)

piglit_env = environment()
piglit_env.set('XSERVER_DIR', meson.project_source_root())
piglit_env.set('XSERVER_BUILDDIR', meson.project_build_root())

gles20_env = environment()
gles20_env.set('XSERVER_DIR', meson.project_source_root())
gles20_env.set('XSERVER_BUILDDIR', meson.project_build_root())
gles20_env.set('MESA_GLES_VERSION_OVERRIDE', '2.0')

some_ops = ' -o clear,src,dst,over,xor,disjointover'
gles2_working_formats = ' -f '+ ','.join(['a8',
                                          'a8r8g8b8',
                                          'x8r8g8b8',
                                          'b8g8r8a8',
                                          'b8g8r8x8',
                                          'r8g8b8',
                                          'r5g5b5',
                                          'b5g5r5',
                                          'r5g6b5',
                                          'b5g6r5',
                                          'b8g8r8',
                                          'x8b8g8r8',
                                          'x2r10g10b10',
                                          'x2b10g10r10'])
rendercheck_tests_noblend = [
    ['blend/All/a8r8g8b8', '-t blend -f a8r8g8b8'],
    ['blend/All/x8r8g8b8', '-t blend -f a8r8g8b8,x8r8g8b8'],
    ['blend/All/a2r10g10b10', '-t blend -f a8r8g8b8,a2r10g10b10'],
    ['composite/Some/a8r8g8b8', '-t composite -f a8r8g8b8' + some_ops],
    ['composite/Some/x8r8g8b8', '-t composite -f a8r8g8b8,x8r8g8b8' + some_ops],
    ['composite/Some/a2r10g10b10', '-t composite -f a8r8g8b8,a2r10g10b10' + some_ops],
    ['ca composite/Some/a8r8g8b8', '-t cacomposite -f a8r8g8b8' + some_ops],
    ['ca composite/Some/x8r8g8b8', '-t cacomposite -f a8r8g8b8,x8r8g8b8' + some_ops],
    ['ca composite/Some/a2r10g10b10', '-t cacomposite -f a8r8g8b8,a2r10g10b10' + some_ops],
    ['fill', '-t fill'],
    ['bug7366', '-t bug7366'],
    ['destination coordinates', '-t dcoords'],
    ['source coordinates', '-t scoords'],
    ['mask coordinates', '-t mcoords'],
    ['translated source coordinates', '-t tscoords'],
    ['translated mask coordinates', '-t tmcoords'],
    ['LibreOffice xRGB', '-t libreoffice_xrgb'],
    ['GTK ARGB vs xBGR', '-t gtk_argb_xbgr'],
]

if get_option('test_rendercheck_triangles')
    message('testsuite: rendercheck triangles enabled - expected to fail on Xephyr')
    rendercheck_tests_noblend += [ ['triangles', '-t triangles'] ]
else
    message('testsuite: rendercheck triangles disabled')
endif

rendercheck_blend = [
    ['blend/Clear', '-t blend -o clear'],
    ['blend/Src', '-t blend -o src'],
    ['blend/Over', '-t blend -o over'],
]
#A8 test failing on GLES 2.0 llvmpipe before mesa 23.
rendercheck_a8 = [
    ['ca composite/Some/a8', '-t cacomposite -f a8r8g8b8,a8' + some_ops],
]
#Exclude 15bpp for now due to GLES limitation (see glamor.c:470)
rendercheck_blend_gles2 = [
    ['blend/Clear', '-t blend -o clear' + gles2_working_formats],
    ['blend/Src', '-t blend -o src' + gles2_working_formats],
    ['blend/Over', '-t blend -o over' + gles2_working_formats],
]
rendercheck_tests = rendercheck_blend + rendercheck_tests_noblend + rendercheck_a8
rendercheck_tests_gles2_success = rendercheck_blend_gles2 + rendercheck_tests_noblend
rendercheck_tests_gles3 = rendercheck_blend_gles2 + rendercheck_tests_noblend + rendercheck_a8
rendercheck = find_program('rendercheck', required:false)

subdir('info')

if build_xsixel
    xsixel_python = find_program('python3')
    test('SIXEL display and input', xsixel_python,
         args: [files('scripts/xsixel.py'), xsixel_server],
         suite: 'xsixel', is_parallel: false)
    test('SIXEL+ negotiation', xsixel_python,
         args: [files('scripts/xsixel_protocol.py'), xsixel_server],
         suite: 'xsixel', is_parallel: false)
    foreach protocol : ['SIXEL', 'SIXEL+']
        test(protocol + ' framebuffer', xsixel_python,
             args: [files('scripts/xsixel_frames.py'), xsixel_server, protocol],
             suite: 'xsixel', is_parallel: false)
    endforeach
    test('SIXEL+ frame pacing', executable('xsixel-pacing-test',
         ['xsixel-pacing.c', '../hw/xsixel/pacing.c'],
         include_directories: include_directories('../hw/xsixel')), suite: 'xsixel')
endif

if get_option('xvfb')
    xvfb_args = [
        xvfb_server.full_path(),
        '-screen',
        'scrn',
        '1280x1024x24',
    ]

    test('XTS',
        find_program('scripts/xvfb-piglit.sh'),
        env: piglit_env,
        timeout: 1200,
        suite: 'xvfb'
    )

    test('go-xts',
        find_program('scripts/run-xts-go.sh'),
        env: piglit_env,
        timeout: 300,
        suite: 'xvfb'
    )

    if meson.get_compiler('c').has_link_argument('-Wl,-wrap')
        test('iris-xvfb-integration',
            xvfb_iris_integration_server,
            args: [
                '-displayfd', '1',
                '-nolisten', 'tcp',
                '-screen', 'scrn', '1280x1024x24',
            ],
            timeout: 60,
            suite: 'xvfb',
        )

        if get_option('xinerama')
            test('iris-xvfb-integration-xinerama',
                xvfb_iris_integration_server,
                args: [
                    '-displayfd', '1',
                    '-nolisten', 'tcp',
                    '-screen', '0', '640x480x24',
                    '-screen', '1', '640x480x24',
                    '+xinerama',
                ],
                timeout: 60,
                suite: 'xvfb',
            )
        endif
    endif

    if rendercheck.found()
        foreach rctest: rendercheck_tests
            test(rctest[0],
                 simple_xinit,
                 # Use full_path so people can copy and paste the
                 # command line from testlog.txt easily.
                 args: [
                     rendercheck.full_path(),
                     rctest[1].split(' '),
                     '--',
                     xvfb_args,
                 ],
                 suite: 'xvfb'
                )
        endforeach
    endif

    if get_option('xephyr') and build_glamor
        glamor_tests = ['']
        if get_option('test_xephyr_gles')
            glamor_tests += ['-gles2','-gles3']
        endif
        foreach testsuite : glamor_tests
            test_env = piglit_env
            if(testsuite == '-gles2')
                test_env = gles20_env
            endif
            test('XTS',
                find_program('scripts/xephyr-glamor' + testsuite + '-piglit.sh'),
                env: piglit_env,
                timeout: 1200,
                suite: 'xephyr-glamor' + testsuite,
            )

            test('go-xts',
                find_program('scripts/run-xts-go-xephyr.sh'),
                env: piglit_env,
                timeout: 300,
                suite: 'xephyr-glamor' + testsuite,
            )
        endforeach

        if host_machine.system() == 'linux' and libdrm_dep.found()
            iris_xephyr_hdr_consumer = executable(
                'iris-xephyr-hdr-consumer',
                'iris-xephyr-hdr-consumer.c',
                include_directories: inc,
                dependencies: [ epoxy_dep, libdrm_dep ],
                install: false,
            )
            iris_xephyr_hdr_client = executable(
                'iris-xephyr-hdr-client',
                'iris-xephyr-hdr-client.c',
                include_directories: inc,
                dependencies: [ dependency('xcb') ],
                install: false,
            )
            iris_xephyr_hdr_env = environment()
            iris_xephyr_hdr_env.set('IRIS_XEPHYR_HDR_CONSUMER',
                                    iris_xephyr_hdr_consumer.full_path())
            test('Xephyr HDR transform smoke (optional DMA-BUF)',
                simple_xinit,
                args: [
                    simple_xinit.full_path(),
                    iris_xephyr_hdr_client.full_path(),
                    '----',
                    xephyr_hdr_integration_server.full_path(),
                    '-glamor',
                    '-schedMax', '2000',
                    '-screen', '640x480x24',
                    '--',
                    xvfb_server.full_path(),
                    '-screen', 'scrn', '1280x1024x24',
                ],
                env: iris_xephyr_hdr_env,
                protocol: 'tap',
                suite: 'xephyr-glamor',
                timeout: 60,
            )
        endif

        # GLAMOR setup must also work when the host X server has no GLX.
        # The nested simple-xinit starts Xephyr on an Xvfb with GLX disabled,
        # then connects a trivial client to ensure Xephyr became available.
        test('Xephyr without host GLX',
            simple_xinit,
            args: [
                simple_xinit.full_path(),
                'xdpyinfo',
                '----',
                xephyr_server.full_path(),
                '-glamor',
                '-schedMax', '2000',
                '-screen', '640x480x24',
                '--',
                xvfb_server.full_path(),
                '-extension', 'GLX',
                '-screen', 'scrn', '1280x1024x24',
            ],
            env: piglit_env,
            suite: 'xephyr-glamor',
            timeout: 60,
        )

        test_parameters = [
                [rendercheck_tests, '', piglit_env, '', false],
                [rendercheck_tests_gles2_success, '_gles2', gles20_env, '-gles2', false],
                [rendercheck_a8, '_gles2', gles20_env, '-gles2', true],
                [rendercheck_tests_gles3, '_gles2', piglit_env, '-gles3', false]
            ]

        if rendercheck.found()
            foreach testsuite : test_parameters
                foreach rctest : testsuite[0]
                    test(rctest[0],
                        simple_xinit,
                        args: [simple_xinit.full_path(),
                                rendercheck.full_path(),
                                rctest[1].split(' '),
                                '----',
                                xephyr_server.full_path(),
                                '-glamor' + testsuite[1],
                                '-glamor-skip-present',
                                '-schedMax', '2000',
                                '--',
                                xvfb_args,
                            ],
                        env: testsuite[2],
                        suite: 'xephyr-glamor' + testsuite[3],
                        should_fail: testsuite[4],
                        timeout: 300,
                        )
                endforeach
            endforeach
        endif
    endif
endif

subdir('bigreq')
subdir('damage')
subdir('sync')
subdir('bugs')
subdir('pyxtest')

if build_xorg
# Tests that require at least some DDX functions in order to fully link
# For now, requires xf86 ddx, could be adjusted to use another
    unit_sources = [
     '../mi/miinitext.c',
     '../mi/miinitext.h',
     '../mi/micmap.c',
     '../include/micmap.h',
     'dri3.c',
     'iris-buffer-export.c',
     'iris-generation-registry.c',
     'iris-lease-state.c',
     'pixmap-storage.c',
     'fixes.c',
     'input.c',
     'list.c',
     'list_zeroinit.c',
     'listener.c',
     'modesetting-pageflip-state.c',
     'misc.c',
     'sha1.c',
     'signal-logging.c',
     'string.c',
     'test_xkb.c',
     'tests-common.c',
     'tests.c',
     'touch.c',
     'xfree86.c',
     'xtrans-fd.c',
     'xtest.c',
     'ddc-tests.c',
    ]
    unit_c_args = ['-DXORG_TESTS']
    unit_includes = [inc, xorg_inc]
    unit_deps = [x11_dep, pixman_dep, randrproto_dep, inputproto_dep, libxcvt_dep]

    if build_res
        unit_sources += ['hashtabletest.c']
        unit_c_args += ['-DRES_TESTS']
    endif

    if meson.get_compiler('c').has_link_argument('-Wl,-wrap')
       # LTO breaks with -Wl,-wrap on certain configurations
       unit_c_args += ['-fno-lto']
       unit_sources += [
        'xi1/protocol-xchangedevicecontrol.c',
        'xi2/protocol-common.c',
        'xi2/protocol-xiqueryversion.c',
        'xi2/protocol-xiquerydevice.c',
        'xi2/protocol-xiselectevents.c',
        'xi2/protocol-xigetselectedevents.c',
        'xi2/protocol-xisetclientpointer.c',
        'xi2/protocol-xigetclientpointer.c',
        'xi2/protocol-xiquerypointer.c',
        'xi2/protocol-xipassivegrabdevice.c',
        'xi2/protocol-xiwarppointer.c',
        'xi2/protocol-eventconvert.c',
        'xi2/xi2.c',
        'writefd-error.c',
        'iris-client-state.c',
       ]
       unit_c_args += ['-DLDWRAP_TESTS']
       unit_includes += [include_directories('xi1', 'xi2')]
       ldwraps = [
        '-Wl,-wrap,dixLookupWindow',
        '-Wl,-wrap,dixLookupResourceOwner',
        '-Wl,-wrap,dixWriteToClient',
        '-Wl,-wrap,dixLookupWindow',
        '-Wl,-wrap,XISetEventMask',
        '-Wl,-wrap,AddResource',
        '-Wl,-wrap,GrabButton',
        '-Wl,-wrap,_XSERVTransSendFd',
        '-Wl,-wrap,GrabKey',
        '-Wl,-wrap,CloseDownConnection',
       ]
       if build_xdmcp
           unit_sources += ['xdmcp.c']
           unit_c_args += ['-DXDMCP_TESTS']
           unit_deps += [xdmcp_dep]
           ldwraps += [
            '-Wl,-wrap,XdmcpReallocARRAY16',
            '-Wl,-wrap,XdmcpReallocARRAYofARRAY8',
           ]
       endif
    else
       ldwraps = []
       message('ld -wrap required for xi1 & xi2 unit tests, skipping')
    endif

    unit = executable('tests',
         unit_sources,
         c_args: unit_c_args,
         dependencies: unit_deps,
         include_directories: unit_includes,
         link_args: ldwraps,
         link_with: xorg_link,
    )

    test('unit', unit)
endif

iris_color_test_deps = [xproto_dep]
if m_dep.found()
    iris_color_test_deps += [m_dep]
endif

iris_color_test = executable(
    'iris-color-test',
    'iris-color.c',
    '../Xext/iris/iris_color.c',
    include_directories: inc,
    dependencies: iris_color_test_deps,
)

test('iris-color', iris_color_test)

if build_glamor and epoxy_dep.found()
    hdr_shader_test_deps = [epoxy_dep, xproto_dep]
    if m_dep.found()
        hdr_shader_test_deps += [m_dep]
    endif
    hdr_shader_test = executable(
        'glamor-hdr-shader-test',
        'glamor-hdr-shader.c',
        '../Xext/iris/iris_color.c',
        include_directories: inc,
        dependencies: hdr_shader_test_deps,
    )
    test('glamor-hdr-shader', hdr_shader_test,
         protocol: 'tap', suite: 'glamor',
         env: ['EGL_PLATFORM=surfaceless'])
endif
