module_abi_dir = join_paths(module_dir, module_abi_tag)

xorg_inc = include_directories(
    'common',
    'ddc',
    'loader',
    'modes',
    'os-support',
    'os-support/bus',
    'parser',
    'ramdac',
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
subdir('loader')
subdir('modes')
subdir('os-support')
subdir('parser')
subdir('ramdac')
subdir('xkb')

xstans_glamor_libs = []
if build_glamor and build_gbm
    subdir('glamor_egl')
    xstans_glamor_libs += [xstans_glamor_egl, glamor, glamor_ddxcomp_internal]
endif

subdir('drivers')

srcs_xorg = [
    '../../mi/miinitext.c',
    '../../mi/miinitext.h',
]

xorg_link = [
    libxserver,
    libglxvnd,
    xorg_common,
    xorg_loader,
    xorg_ddc,
    xorg_xkb,
    xorg_modes,
    xorg_os_support,
    xorg_parser,
    xorg_ramdac,
    libxserver_fb,
    libxserver_miext_shadow,
    libxserver_main,
    libxserver_config,
]
if build_glx
    xorg_link += libxserver_glx
endif
xorg_link += xstans_glamor_libs
xorg_link += xstans_builtin_video_libs
xorg_link += xstans_builtin_input_libs

linker_export_flags = '-Wl,--export-dynamic'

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
]

xserver_exec = executable(
    'xstans',
    srcs_xorg,
    include_directories: [inc, xorg_inc],
    link_whole: xorg_link,
    dependencies: xorg_deps,
    link_args: linker_export_flags,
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
    output: 'Xorg.1',
    configuration: manpage_config,
))

install_man(configure_file(
    input: 'man/xorg.conf.man',
    output: 'xorg.conf.5',
    configuration: manpage_config,
))

install_man(configure_file(
    input: 'man/xorg.conf.d.man',
    output: 'xorg.conf.d.5',
    configuration: manpage_config,
))

subdir('doc')
