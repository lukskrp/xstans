# Quarantined legacy XFree86 DDX / RandR12 / xorg.conf compatibility shim.
# All Linux DRM/KMS, GBM/EGL, seat/VT platform, input drivers, and the bin/xstans
# executable now live under xstans/ (Phase 10 Wave 10C).

module_abi_dir = join_paths(module_dir, module_abi_tag)

xorg_inc = include_directories(
    'common',
    'ddc',
    'modes',
    'parser',
    'ramdac',
    '../../xstans/kms/platform',
    '../../xstans/kms/platform/bus',
    '../../xstans/kms/platform/linux',
    '../../xstans/input',
)

xorg_c_args = []
xorg_c_args += '-DHAVE_XORG_CONFIG_H'
xorg_c_args += '-DXORG_NO_SDKSYMS'
xorg_c_args += ('-DXORG_MODULE_ABI_TAG="' + module_abi_tag + '"')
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

subdir('common')
subdir('ddc')
subdir('modes')
subdir('parser')
subdir('ramdac')
subdir('xkb')

libxstans_ddx_shim = static_library(
    'xstans_ddx_shim',
    link_whole: [
        xorg_common,
        xorg_ddc,
        xorg_xkb,
        xorg_modes,
        xorg_parser,
        xorg_ramdac,
        libxserver_config,
    ],
    dependencies: [
        common_dep,
        libxcvt_dep,
        libdrm_dep,
        pciaccess_dep,
        config_dep,
    ],
)

subdir('doc')
