# xstans-kms subsystem: pure-C17 EDID/pageflip/plane-alloc helpers, Linux
# seat/VT/DRM platform, GBM/EGL bridge, and built-in DRM/KMS modesetting.

xstans_kms_edid = static_library(
    'xstans_kms_edid',
    [
        'xstans_edid.c',
        'xstans_pageflip.c',
        'xstans_plane_alloc.c',
    ],
    include_directories: xstans_public_inc,
    dependencies: [
        libdisplay_info_dep,
        m_dep,
    ],
)

if build_xorg
    subdir('platform')

    xstans_glamor_egl_libs = []
    if build_glamor and build_gbm
        subdir('egl')
        xstans_glamor_egl_libs += [xstans_glamor_egl]
    endif

    xstans_builtin_video_libs = []
    if build_modesetting
        subdir('modesetting')
        xstans_builtin_video_libs += [xstans_modesetting]
    endif

    # Subsystem 4: xstans-kms (DRM/KMS modesetting, GBM/EGL, EDID, Linux platform/logind)
    libxstans_kms = static_library(
        'xstans_kms',
        link_whole: [
            xstans_kms_edid,
            xstans_kms_platform,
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
endif
