srcs_xstans_cap_ext = [
    'xstans_cap_enforce.c',
    'xstans_cap_ext.c',
    'xstans_cap_delegate.c',
]

libxserver_xstans_cap = static_library(
    'xserver_xstans_cap',
    srcs_xstans_cap_ext,
    include_directories: [inc, xstans_public_inc],
    dependencies: [common_dep, xstans_cap_dep],
)
