modesetting_srcs = [
    'driver.c',
    'drmmode_bo.c',
    'drmmode_display.c',
    'dumb_bo.c',
    'pageflip.c',
    'present.c',
    'vblank.c',
    'xstans_kms_present.c',
]

xstans_modesetting = static_library(
    'xstans_modesetting',
    modesetting_srcs,
    include_directories: [inc, xorg_inc],
    c_args: xorg_c_args,
    dependencies: [
        common_dep,
        udev_dep,
        libdrm_dep,
        gbm_dep,
    ],
)

install_man(configure_file(
    input: 'modesetting.man',
    output: get_option('xorg_compat_symlink') ? 'modesetting.4' : 'xstans-modesetting.4',
    configuration: manpage_config,
))
