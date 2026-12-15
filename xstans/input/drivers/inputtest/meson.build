xstans_inputtest = static_library(
    'xstans_inputtest',
    'xf86-input-inputtest.c',
    include_directories: [inc, xorg_inc],
    c_args: xorg_c_args,
    dependencies: [common_dep],
)

install_man(configure_file(
    input: 'inputtestdrv.man',
    output: get_option('xorg_compat_symlink') ? 'inputtestdrv.4' : 'xstans-inputtestdrv.4',
    configuration: manpage_config,
))
