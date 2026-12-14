# xstans pure-C17 context handle libraries.
# xstans_core_ctx is strictly isolated to xstans_public_inc (include/ only)
# so no legacy DIX/Xorg private headers can leak into xstans client/output/surface.

xstans_core_ctx = static_library(
    'xstans_core_ctx',
    [
        'xstans_buffer.c',
        'xstans_client.c',
        'xstans_drm_topology.c',
        'xstans_output.c',
        'xstans_scene.c',
        'xstans_surface.c',
    ],
    include_directories: xstans_public_inc,
)

xstans_core_server = static_library(
    'xstans_core_server',
    [
        'xstans_server.c',
    ],
    include_directories: inc,
    dependencies: common_dep,
)
