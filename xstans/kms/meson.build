# xstans-kms pure-C17 helpers (compiled strictly against xstans_public_inc).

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
