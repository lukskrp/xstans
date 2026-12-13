srcs_xorg_os_support = [
    'bus/nobus.c',
    'shared/posix_tty.c',
    'shared/sigio.c',
    'shared/vidmem.c',
    'linux/lnx_bell.c',
    'linux/lnx_init.c',
    'linux/lnx_kmod.c',
    'linux/lnx_video.c',
    'misc/SlowBcopy.c',
    'shared/VTsw_usl.c',
]

os_dep = []
os_c_args = []

if get_option('pciaccess')
    srcs_xorg_os_support += 'bus/Pci.c'
endif

if get_option('agp') == 'auto'
    build_agp = cc.has_header('linux/agpgart.h')
else
    build_agp = get_option('agp') == 'true'
endif

if libdrm_dep.found()
    srcs_xorg_os_support += 'shared/drm_platform.c'
else
    srcs_xorg_os_support += 'shared/platform_noop.c'
endif

if build_agp
    srcs_xorg_os_support += 'linux/lnx_agp.c'
else
    srcs_xorg_os_support += 'shared/agp_noop.c'
endif

if build_systemd_logind
    srcs_xorg_os_support += 'linux/systemd-logind.c'
endif

if build_apm or build_acpi
    srcs_xorg_os_support += 'linux/lnx_apm.c'
    if build_acpi
        srcs_xorg_os_support += 'linux/lnx_acpi.c'
    endif
else
    srcs_xorg_os_support += 'shared/pm_noop.c'
endif

if build_seatd_libseat
    srcs_xorg_os_support += 'shared/seatd-libseat.c'
    os_dep += seat_libseat_dep
endif

xorg_os_support = static_library('xorg_os_support',
    srcs_xorg_os_support,
    include_directories: [inc, xorg_inc],
    dependencies: [
        common_dep,
        dbus_dep,
        libdrm_dep,
        os_dep,
    ],
    c_args: xorg_c_args + os_c_args,
)
