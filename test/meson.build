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

endif

subdir('bigreq')
subdir('damage')
subdir('sync')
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
     'fixes.c',
     'input.c',
     'list.c',
     'list_zeroinit.c',
     'misc.c',
     'sha1.c',
     'signal-logging.c',
     'string.c',
     'test_xkb.c',
     'tests-common.c',
     'tests.c',
     'touch.c',
     'xfree86.c',
     'xtest.c',
     'ddc-tests.c',
    ]
    unit_c_args = ['-DXORG_TESTS']
    unit_includes = [inc, xorg_inc]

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
       ]
    else
       ldwraps = []
       message('ld -wrap required for xi1 & xi2 unit tests, skipping')
    endif

    unit = executable('tests',
         unit_sources,
         c_args: unit_c_args,
         dependencies: [x11_dep, pixman_dep, randrproto_dep, inputproto_dep, libxcvt_dep, libinput_dep, libdrm_dep, libdisplay_info_dep, gbm_dep, epoxy_dep, xstans_cap_dep],
         include_directories: unit_includes,
         link_args: ldwraps,
         link_with: xorg_link,
    )

    test('unit', unit)

    input_unit = executable('input-unit',
         ['input-unit.c', '../mi/miinitext.c', '../mi/micmap.c'],
         c_args: unit_c_args,
         dependencies: [x11_dep, pixman_dep, randrproto_dep, inputproto_dep, libxcvt_dep, libinput_dep, libdrm_dep, libdisplay_info_dep, gbm_dep, epoxy_dep, xstans_cap_dep],
         include_directories: unit_includes,
         link_with: xorg_link,
    )

    test('input-unit', input_unit)

    context_unit = executable('context-unit',
         'context-unit.c',
         include_directories: xstans_public_inc,
         link_with: xstans_core_ctx,
    )

    test('context-unit', context_unit)

    scene_object_unit = executable('scene-object-unit',
         'scene-object-unit.c',
         include_directories: xstans_public_inc,
         link_with: [xstans_core_ctx, xstans_kms_edid],
    )

    test('scene-object-unit', scene_object_unit)

    cap_abi = executable('cap-abi',
         'cap-abi.c',
         include_directories: xstans_public_inc,
         link_with: xstans_core_ctx,
         dependencies: [xstans_cap_dep],
    )

    test('cap-abi', cap_abi)

    edid_unit = executable('edid-unit',
         'edid-unit.c',
         include_directories: xstans_public_inc,
         link_with: xstans_kms_edid,
         dependencies: [libdisplay_info_dep, m_dep],
    )

    test('edid-unit', edid_unit)

    kms_state_unit = executable('kms-state-unit',
         'kms-state-unit.c',
         include_directories: xstans_public_inc,
         link_with: xstans_kms_edid,
    )

    test('kms-state-unit', kms_state_unit)

    plane_alloc_unit = executable('plane-alloc-unit',
         'plane-alloc-unit.c',
         include_directories: xstans_public_inc,
         link_with: [xstans_kms_edid, xstans_core_ctx],
    )

    test('plane-alloc-unit', plane_alloc_unit)

    nvidia_kms_policy_unit = executable('nvidia-kms-policy-unit',
         'nvidia-kms-policy-unit.c',
         include_directories: xstans_public_inc,
         link_with: [xstans_kms_edid, xstans_core_ctx],
    )

    test('nvidia-kms-policy', nvidia_kms_policy_unit)

    color_unit = executable('color-unit',
         'color-unit.c',
         include_directories: xstans_public_inc,
         link_with: xstans_render_color,
         dependencies: [m_dep],
    )

    test('color-unit', color_unit)

    compositor_core_unit = executable('compositor-core-unit',
         'compositor-core-unit.c',
         include_directories: xstans_public_inc,
         link_with: [xstans_render_color, xstans_kms_edid, xstans_core_ctx],
         dependencies: [m_dep],
    )

    test('compositor-core-unit', compositor_core_unit)

    if get_option('xvfb')
        display_proto_unit = executable('display-proto-unit',
             'display-proto-unit.c',
             include_directories: xstans_public_inc,
        )

        test('display-proto-unit',
             simple_xinit,
             args: [
                 display_proto_unit,
                 '--',
                 xvfb_server,
                 '-cap-policy',
                 join_paths(meson.current_source_dir(), 'display-proto-policy.conf'),
             ],
        )

        test('display-proto-enforce-deny',
             simple_xinit,
             args: [display_proto_unit, '--expect-output-denied', '--', xvfb_server],
        )

        cap_isolation_unit = executable('cap-isolation-unit',
             'cap-isolation-unit.c',
             include_directories: xstans_public_inc,
        )

        test('cap-isolation-unit',
             simple_xinit,
             args: [
                 cap_isolation_unit,
                 '/tmp/xstans-cap-test-delegate.sock',
                 '--',
                 xvfb_server,
                 '-cap-policy',
                 join_paths(meson.current_source_dir(), 'cap-isolation-policy.conf'),
                 '-cap-delegate',
                 '/tmp/xstans-cap-test-delegate.sock',
             ],
        )

        test('xstans-ctl-smoke',
             simple_xinit,
             args: [xstans_ctl, 'cap-status', '--', xvfb_server],
        )

        output_topology_unit = executable('output-topology-unit',
             'output-topology-unit.c',
             include_directories: xstans_public_inc,
             link_with: xstans_core_ctx,
        )

        test('output-topology-unit',
             simple_xinit,
             args: [
                 output_topology_unit,
                 '--',
                 xvfb_server,
                 '-screen', '0', '3840x2160x24',
                 '-crtcs', '2@1920x1080',
                 '-cap-policy',
                 join_paths(meson.current_source_dir(), 'output-topology-policy.conf'),
             ],
        )

        surface_proto_unit = executable('surface-proto-unit',
             'surface-proto-unit.c',
             include_directories: xstans_public_inc,
        )

        test('surface-proto-external',
             simple_xinit,
             args: [
                 surface_proto_unit,
                 '--',
                 xvfb_server,
                 '-compositor', 'external',
                 '-cap-policy',
                 join_paths(meson.current_source_dir(), 'surface-proto-policy.conf'),
             ],
        )

        test('surface-proto-native',
             simple_xinit,
             args: [
                 surface_proto_unit,
                 '--expect-native',
                 '--',
                 xvfb_server,
                 '-compositor', 'native',
                 '-cap-policy',
                 join_paths(meson.current_source_dir(), 'surface-proto-policy.conf'),
             ],
        )

        compositor_live_unit = executable('compositor-live-unit',
             'compositor-live-unit.c',
             include_directories: xstans_public_inc,
        )

        test('compositor-live',
             simple_xinit,
             args: [
                 compositor_live_unit,
                 '--',
                 xvfb_server,
                 '-compositor', 'native',
                 '-cap-policy',
                 join_paths(meson.current_source_dir(), 'surface-proto-policy.conf'),
             ],
             suite: 'xstans',
        )

        present_buffer_unit = executable('present-buffer-unit',
             'present-buffer-unit.c',
             include_directories: xstans_public_inc,
        )

        test('present-buffer',
             simple_xinit,
             args: [
                 present_buffer_unit,
                 '--',
                 xvfb_server,
                 '-compositor', 'native',
                 '-cap-policy',
                 join_paths(meson.current_source_dir(), 'surface-proto-policy.conf'),
             ],
             suite: 'xstans',
        )

        mixed_dpi_input_unit = executable('mixed-dpi-input-unit',
             'mixed-dpi-input-unit.c',
             include_directories: xstans_public_inc,
        )

        test('mixed-dpi-input',
             simple_xinit,
             args: [
                 mixed_dpi_input_unit,
                 '--',
                 xvfb_server,
                 '-compositor', 'native',
                 '-cap-policy',
                 join_paths(meson.current_source_dir(), 'mixed-dpi-input-policy.conf'),
             ],
             suite: 'xstans',
        )

        input_proto_unit = executable('input-proto-unit',
             'input-proto-unit.c',
             include_directories: xstans_public_inc,
        )

        test('input-proto',
             simple_xinit,
             args: [
                 input_proto_unit,
                 '--',
                 xvfb_server,
                 '-cap-policy',
                 join_paths(meson.current_source_dir(), 'input-proto-policy.conf'),
             ],
             suite: 'xstans',
        )

        lock_proto_unit = executable('lock-proto-unit',
             'lock-proto-unit.c',
             include_directories: xstans_public_inc,
        )

        test('lock-proto',
             simple_xinit,
             args: [
                 lock_proto_unit,
                 '--',
                 xvfb_server,
                 '-cap-policy',
                 join_paths(meson.current_source_dir(), 'lock-proto-policy.conf'),
             ],
             suite: 'xstans',
        )

        test('lock-proto-deny',
             simple_xinit,
             args: [
                 lock_proto_unit,
                 '--expect-denied',
                 '--',
                 xvfb_server,
                 '-cap-mode', 'enforce',
             ],
             suite: 'xstans',
        )

        screencast_unit = executable('screencast-unit',
             'screencast-unit.c',
             include_directories: xstans_public_inc,
        )

        test('screencast-unit',
             simple_xinit,
             args: [
                 screencast_unit,
                 xstans_screencast,
                 '--',
                 xvfb_server,
                 '-compositor', 'native',
                 '-cap-policy',
                 join_paths(meson.current_source_dir(), 'screencast-allow-policy.conf'),
             ],
             depends: [xstans_screencast],
             suite: 'xstans',
        )

        test('screencast-deny',
             simple_xinit,
             args: [
                 screencast_unit,
                 xstans_screencast,
                 '--expect-denied',
                 '--',
                 xvfb_server,
                 '-compositor', 'native',
                 '-cap-mode', 'enforce',
             ],
             depends: [xstans_screencast],
             suite: 'xstans',
        )

        glx_direct_only_unit = executable('glx-direct-only-unit',
             'glx-direct-only-unit.c',
             include_directories: xstans_public_inc,
        )

        test('glx-direct-only',
             simple_xinit,
             args: [
                 glx_direct_only_unit,
                 '--',
                 xvfb_server,
                 '-compositor', 'native',
             ],
             suite: 'xstans',
        )
    endif

    python3_prog = find_program('python3')
    test('subsystem-boundaries',
         python3_prog,
         args: [
             files('check-subsystem-boundaries.py'),
             meson.project_source_root(),
             meson.project_build_root(),
             xserver_exec.full_path(),
         ],
         depends: [
             xserver_exec,
             libxstans_core,
             libxstans_compat_x11,
             libxstans_render,
             libxstans_kms,
             libxstans_ddx_shim,
             libxstans_input,
         ] + xstans_cap_build_targets + (get_option('xvfb') ? [libxstans_headless] : []),
    )
endif
