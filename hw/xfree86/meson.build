module_abi_dir = join_paths(module_dir, module_abi_tag)

xorg_inc = include_directories(
    'common',
    'ddc',
    'modes',
    'os-support',
    'os-support/bus',
    'parser',
    'ramdac',
    '../../xstans/input',
)

xorg_c_args = []
xorg_c_args += '-DHAVE_XORG_CONFIG_H'
xorg_c_args += '-DXORG_NO_SDKSYMS'
xorg_c_args += ('-DXORG_MODULE_ABI_TAG="'+module_abi_tag+'"')
if get_option('xf86-input-inputtest')
    xorg_c_args += '-DXSTANS_BUILTIN_INPUTTEST'
endif
if get_option('xf86-input-null')
    xorg_c_args += '-DXSTANS_BUILTIN_NULLINPUT'
endif

pciaccess_dep = []
if get_option('pciaccess')
    pciaccess_dep = dependency('pciaccess', version: '>= 0.12.901')
endif

# Static internal subsystem libraries linked directly into xstans
subdir('common')
subdir('ddc')
subdir('modes')
subdir('os-support')
subdir('parser')
subdir('ramdac')
subdir('xkb')

xstans_glamor_egl_libs = []
if build_glamor and build_gbm
    subdir('glamor_egl')
    xstans_glamor_egl_libs += [xstans_glamor_egl]
endif

subdir('drivers')

# Subsystem 4: xstans-kms (DRM/KMS modesetting, GBM/EGL bridge, EDID, udev/logind)
libxstans_kms = static_library(
    'xstans_kms',
    link_whole: [
        xorg_common,
        xorg_ddc,
        xorg_xkb,
        xorg_modes,
        xorg_os_support,
        xorg_parser,
        xorg_ramdac,
        libxserver_config,
        xstans_kms_edid,
    ] + xstans_glamor_egl_libs + xstans_builtin_video_libs,
    dependencies: [
        common_dep,
        libxcvt_dep,
        libdrm_dep,
        libdisplay_info_dep,
        gbm_dep,
        epoxy_dep,
        pciaccess_dep,
        config_dep,
    ],
)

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

srcs_xorg = [
    '../../mi/miinitext.c',
    '../../mi/miinitext.h',
]

xorg_link = [
    libxstans_core,
    libxstans_compat_x11,
    libxstans_render,
    libxstans_kms,
    libxstans_input,
    libxserver_main,
]

xorg_deps = [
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
    srcs_xorg,
    include_directories: [inc, xorg_inc],
    link_whole: xorg_link,
    dependencies: xorg_deps,
    c_args: xorg_c_args,
    install: true,
    install_dir: get_option('bindir'),
)

if get_option('xorg_compat_symlink')
    install_symlink(
        'X',
        pointing_to: xserver_exec.name(),
        install_dir: join_paths(get_option('prefix'), get_option('bindir'))
    )
    install_symlink(
        'Xorg',
        pointing_to: xserver_exec.name(),
        install_dir: join_paths(get_option('prefix'), get_option('bindir'))
    )
endif

install_man(configure_file(
    input: 'man/Xorg.man',
    output: get_option('xorg_compat_symlink') ? 'Xorg.1' : 'xstans.1',
    configuration: manpage_config,
))

install_man(configure_file(
    input: 'man/xorg.conf.man',
    output: get_option('xorg_compat_symlink') ? 'xorg.conf.5' : 'xstans.conf.5',
    configuration: manpage_config,
))

install_man(configure_file(
    input: 'man/xorg.conf.d.man',
    output: get_option('xorg_compat_symlink') ? 'xorg.conf.d.5' : 'xstans.conf.d.5',
    configuration: manpage_config,
))

subdir('doc')
