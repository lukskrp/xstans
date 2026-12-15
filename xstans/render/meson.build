# xstans-render pure-C17 color management & scene compositor core (xstans_public_inc only).

xstans_render_color = static_library(
    'xstans_render_color',
    [
        'xstans_color.c',
        'xstans_compositor.c',
    ],
    include_directories: xstans_public_inc,
    dependencies: [m_dep],
)

# Pixman CPU native scene compositor fallback for non-Glamor KMS backends (Wave 9C).
xstans_render_sw_scene = static_library(
    'xstans_render_sw_scene',
    [
        'xstans_sw_scene.c',
    ],
    include_directories: inc,
    dependencies: [common_dep, pixman_dep],
)
