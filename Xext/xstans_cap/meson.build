srcs_xstans_cap_ext = [
    'xstans_cap_enforce.c',
]

libxserver_xstans_cap = static_library(
    'xserver_xstans_cap',
    srcs_xstans_cap_ext,
    include_directories: [inc, xstans_public_inc],
    dependencies: [common_dep, xstans_cap_dep],
)
