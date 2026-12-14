xstans_ctl = executable(
    'xstans-ctl',
    'xstans-ctl.c',
    include_directories: xstans_public_inc,
    install: true,
    install_dir: get_option('bindir'),
)

install_data(
    'xstans-starah-bridge.py',
    rename: 'xstans-starah-bridge',
    install_dir: get_option('bindir'),
    install_mode: 'rwxr-xr-x',
)
