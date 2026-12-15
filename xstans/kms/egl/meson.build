xstans_glamor_egl = static_library(
    'xstans_glamor_egl',
    'glamor_xf86_egl.c',
    include_directories: [inc, xorg_inc],
    c_args: xorg_c_args,
    dependencies: [
        common_dep,
        libdrm_dep,
        gbm_dep,
    ],
    link_with: [glamor, glamor_ddxcomp_internal],
)
