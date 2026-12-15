xstans_ctl = executable(
    'xstans-ctl',
    'xstans-ctl.c',
    include_directories: xstans_public_inc,
    install: true,
    install_dir: get_option('bindir'),
)

screencast_opt = get_option('screencast')
screencast_deps = []
screencast_c_args = []
if screencast_opt != 'false'
    pw_dep = dependency('libpipewire-0.3', required: screencast_opt == 'true')
    sdbus_dep = dependency('libsystemd', required: screencast_opt == 'true')
    if pw_dep.found() and sdbus_dep.found()
        screencast_deps += [pw_dep, sdbus_dep]
        screencast_c_args += [
            '-DHAVE_PIPEWIRE=1',
            '-DHAVE_SD_BUS=1',
            '-Wno-shadow',
            '-Wno-bad-function-cast',
            '-Wno-pedantic',
        ]
    endif
endif

xstans_screencast = executable(
    'xstans-screencast',
    'xstans-screencast.c',
    include_directories: xstans_public_inc,
    dependencies: screencast_deps,
    c_args: screencast_c_args,
    install: true,
    install_dir: get_option('bindir'),
)

install_data(
    'xstans.portal',
    install_dir: join_paths(get_option('datadir'), 'xdg-desktop-portal', 'portals'),
)

install_data(
    'xstans-starah-bridge.py',
    rename: 'xstans-starah-bridge',
    install_dir: get_option('bindir'),
    install_mode: 'rwxr-xr-x',
)
