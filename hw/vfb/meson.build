# Subsystem 6: xstans-headless (Xvfb headless backend for CI/testing)
libxstans_headless = static_library(
    'xstans_headless',
    [
        'InitInput.c',
        'InitOutput.c',
        '../stubs/ddxBeforeReset.c',
    ],
    include_directories: inc,
    dependencies: common_dep,
    link_whole: [
        libxserver_xkeyboard_stubs,
        libxserver_xi_stubs,
    ],
)

srcs_xvfb = [
    '../../mi/miinitext.c',
    '../../mi/miinitext.h',
]

xvfb_server = executable(
    'xstans-headless',
    srcs_xvfb,
    include_directories: inc,
    dependencies: [common_dep, xstans_cap_dep],
    link_with: [
        libxstans_headless,
        libxserver_main,
        libxserver,
        xstans_kms_edid,
    ],
    install: true,
)

if get_option('xorg_compat_symlink')
    install_symlink(
        'Xvfb',
        pointing_to: xvfb_server.name(),
        install_dir: join_paths(get_option('prefix'), get_option('bindir')),
    )
endif

install_man(configure_file(
    input: 'man/Xvfb.man',
    output: get_option('xorg_compat_symlink') ? 'Xvfb.1' : 'xstans-headless.1',
    configuration: manpage_config,
))
