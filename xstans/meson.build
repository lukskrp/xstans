# First-class xstans display server assembly (Phase 10 Wave 10C):
# builds libxstans_kms, libxstans_input, and links the bin/xstans executable.

subdir('kms')
subdir('input')

srcs_xstans = [
    '../mi/miinitext.c',
    '../mi/miinitext.h',
]

xorg_link = [
    libxstans_core,
    libxstans_compat_x11,
    libxstans_render,
    libxstans_kms,
    libxstans_ddx_shim,
    libxstans_input,
    libxserver_main,
]

xstans_deps = [
    pixman_dep,
    m_dep,
    dl_dep,
    pciaccess_dep,
    sha1_dep,
    dependency('xau'),
    xfont2_dep,
    xshmfence_dep,
    config_dep,
    libdrm_dep,
    gbm_dep,
    epoxy_dep,
    libinput_dep,
    libdisplay_info_dep,
    xstans_cap_dep,
]

xserver_exec = executable(
    'xstans',
    srcs_xstans,
    include_directories: [inc, xorg_inc],
    link_whole: xorg_link,
    dependencies: xstans_deps,
    c_args: xorg_c_args,
    install: true,
    install_dir: get_option('bindir'),
)

if get_option('xorg_compat_symlink')
    install_symlink(
        'X',
        pointing_to: xserver_exec.name(),
        install_dir: join_paths(get_option('prefix'), get_option('bindir')),
    )
    install_symlink(
        'Xorg',
        pointing_to: xserver_exec.name(),
        install_dir: join_paths(get_option('prefix'), get_option('bindir')),
    )
endif

install_man(configure_file(
    input: '../hw/xfree86/man/Xorg.man',
    output: get_option('xorg_compat_symlink') ? 'Xorg.1' : 'xstans.1',
    configuration: manpage_config,
))

install_man(configure_file(
    input: '../hw/xfree86/man/xorg.conf.man',
    output: get_option('xorg_compat_symlink') ? 'xorg.conf.5' : 'xstans.conf.5',
    configuration: manpage_config,
))

install_man(configure_file(
    input: '../hw/xfree86/man/xorg.conf.d.man',
    output: get_option('xorg_compat_symlink') ? 'xorg.conf.d.5' : 'xstans.conf.d.5',
    configuration: manpage_config,
))
