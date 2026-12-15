# xstans-kms Linux platform, VT, seat (systemd-logind / libseat), and DRM/PCI helpers.
srcs_xstans_kms_platform = [
    'linux/lnx_bell.c',
    'linux/lnx_init.c',
    'linux/lnx_video.c',
    'shared/VTsw_usl.c',
]

kms_plat_dep = []
kms_plat_c_args = []

if get_option('pciaccess')
    srcs_xstans_kms_platform += 'bus/Pci.c'
endif

if libdrm_dep.found()
    srcs_xstans_kms_platform += 'shared/drm_platform.c'
endif

if build_systemd_logind
    srcs_xstans_kms_platform += 'linux/systemd-logind.c'
endif

if build_seatd_libseat
    srcs_xstans_kms_platform += 'shared/seatd-libseat.c'
    kms_plat_dep += seat_libseat_dep
endif

xstans_kms_platform = static_library(
    'xstans_kms_platform',
    srcs_xstans_kms_platform,
    include_directories: [inc, xorg_inc],
    dependencies: [
        common_dep,
        dbus_dep,
        libdrm_dep,
        kms_plat_dep,
    ],
    c_args: xorg_c_args + kms_plat_c_args,
)
