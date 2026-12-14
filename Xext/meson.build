srcs_xext = [
    'xace.c',
]

if build_hashtable
    srcs_xext += 'hashtable.c'
endif

libxserver_xext = static_library('xserver_xext',
    srcs_xext,
    include_directories: inc,
    dependencies: common_dep,
)

subdir('bigreq')
subdir('geext')
subdir('xfixes')
subdir('xinput')
subdir('xkeyboard')
subdir('damage')
subdir('doublebuffer')
subdir('dri3')
subdir('dpms')
subdir('present')
subdir('render')
subdir('composite')
subdir('randr')
subdir('record')
subdir('xcmisc')
subdir('shape')
subdir('saver')
subdir('sync')
subdir('glx')
subdir('shm')
subdir('xres')
subdir('xtest')
subdir('xstans_display')
subdir('xstans_cap')
subdir('xstans_surface')
subdir('xstans_input')
subdir('xstans_lock')
