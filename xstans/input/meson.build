# xstans-input subsystem: built-in native Linux libinput backend + test/null drivers.

xstans_input_inc = include_directories(
    '.',
    '../../hw/xfree86/common',
    '../kms/platform',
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

xstans_builtin_input_libs = []
if get_option('xf86-input-inputtest')
    subdir('drivers/inputtest')
    xstans_builtin_input_libs += xstans_inputtest
endif

if get_option('xf86-input-null')
    subdir('drivers/null')
    xstans_builtin_input_libs += xstans_nullinput
endif

# Subsystem 5: xstans-input (built-in native libinput + inputtest/null drivers)
libxstans_input = static_library(
    'xstans_input',
    link_whole: [
        xstans_libinput,
    ] + xstans_builtin_input_libs,
    dependencies: [
        common_dep,
        libinput_dep,
        udev_dep,
        m_dep,
    ],
)
