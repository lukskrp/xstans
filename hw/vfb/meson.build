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
    'Xvfb',
    srcs_xvfb,
    include_directories: inc,
    dependencies: [common_dep, xstans_cap_dep],
    link_with: [
        libxstans_headless,
        libxserver_main,
        libxserver,
    ],
    install: true,
)

install_man(configure_file(
    input: 'man/Xvfb.man',
    output: 'Xvfb.1',
    configuration: manpage_config,
))
