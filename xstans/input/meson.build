xstans_input_inc = include_directories(
    '.',
    '../../hw/xfree86/common',
    '../../hw/xfree86/os-support',
    '../../hw/xfree86/parser',
)

xstans_libinput = static_library(
    'xstans_libinput',
    'xstans_libinput.c',
    include_directories: [inc, xstans_input_inc],
    c_args: ['-DHAVE_XORG_CONFIG_H', '-DXORG_NO_SDKSYMS'],
    dependencies: [
        common_dep,
        libinput_dep,
        udev_dep,
        m_dep,
    ],
)
