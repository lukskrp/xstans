srcs_xstans_surface = [
    'xstans_surface_ext.c',
    'xstans_surface_buffer.c',
]

xstans_surface_deps = [
    common_dep,
    libdrm_dep,
]
if build_gbm
    xstans_surface_deps += gbm_dep
endif

libxserver_xstans_surface = static_library(
    'xserver_xstans_surface',
    srcs_xstans_surface,
    include_directories: inc,
    dependencies: xstans_surface_deps,
)
