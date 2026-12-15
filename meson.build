project('xstans', 'c',
        default_options: [
            'buildtype=debugoptimized',
            'c_std=gnu17',
            'warning_level=1',
        ],
        version: '0.9.0-dev',
        meson_version: '>= 0.61.0',
)
release_date = '2026-12-14'

if host_machine.system() != 'linux'
    error('xstans targets Linux only (ADR-004); unsupported host system: ' + host_machine.system())
endif

cc = meson.get_compiler('c')

add_project_arguments('-fno-strict-aliasing', language : 'c')
add_project_arguments('-fvisibility=hidden', '-D_X_EXPORT=', language : 'c')
add_project_arguments('-fno-common', language: 'c')
add_project_arguments('-Wchar-subscripts', language: 'c')

add_project_link_arguments('-fvisibility=hidden', language : 'c')

# global config data -- needs to be declared early
conf_data = configuration_data()
conf_data.set('_DIX_CONFIG_H_', '1')

if cc.get_id() in ['gcc', 'clang']
    test_wflags = [
        '-Wchar-subscripts',
        '-Wpointer-arith',
        '-Wmissing-declarations',
        '-Wformat=2',
        '-Wstrict-prototypes',
        '-Wmissing-prototypes',
        '-Wnested-externs',
        '-Wbad-function-cast',
        '-Wold-style-definition',
        '-Wunused',
        '-Wuninitialized',
        '-Wshadow',
        '-Wmissing-noreturn',
        '-Wmissing-format-attribute',
        '-Wredundant-decls',
        '-Werror=implicit',
        '-Werror=nonnull',
        '-Werror=init-self',
        '-Werror=main',
        '-Werror=missing-braces',
        '-Werror=sequence-point',
        '-Werror=return-type',
        '-Werror=trigraphs',
        '-Werror=array-bounds',
        '-Werror=write-strings',
        '-Werror=address',
        '-Werror=int-to-pointer-cast',
        '-Werror=pointer-to-int-cast',
        '-Woverride-init',
        '-Wshift-negative-value',
        '-Wvla',
        '-Wincompatible-pointer-types',
    ]
else
    test_wflags = []
endif

common_wflags = []
foreach wflag: test_wflags
    if cc.has_argument(wflag)
        common_wflags += [ wflag ]
    endif
endforeach

add_project_arguments(common_wflags, language : 'c')

libdrm_req = '>= 2.4.104'
xext_req = '>= 1.0.99.4'
xproto_req = '>= 7.0.31'
gbm_req = '>= 10.2'
xshmfence_req = '>= 1.1'

x11_dep = dependency('x11')
xproto_dep = dependency('xproto', version: xproto_req, fallback: ['xorgproto', 'ext_xorgproto'])
randrproto_dep = dependency('randrproto', version: '>= 1.6.0', fallback: ['xorgproto', 'ext_xorgproto'])
renderproto_dep = dependency('renderproto', version: '>= 0.11', fallback: ['xorgproto', 'ext_xorgproto'])
xextproto_dep = dependency('xextproto', version: '>= 7.2.99.901', fallback: ['xorgproto', 'ext_xorgproto'])
inputproto_dep = dependency('inputproto', version: '>= 2.3.99.1', fallback: ['xorgproto', 'ext_xorgproto'])
kbproto_dep = dependency('kbproto', version: '>= 1.0.3', fallback: ['xorgproto', 'ext_xorgproto'])
fontsproto_dep = dependency('fontsproto', version: '>= 2.1.3', fallback: ['xorgproto', 'ext_xorgproto'])
fixesproto_dep = dependency('fixesproto', version: '>= 6.1', fallback: ['xorgproto', 'ext_xorgproto'])
damageproto_dep = dependency('damageproto', version: '>= 1.1', fallback: ['xorgproto', 'ext_xorgproto'])
xcmiscproto_dep = dependency('xcmiscproto', version: '>= 1.2.0', fallback: ['xorgproto', 'ext_xorgproto'])
bigreqsproto_dep = dependency('bigreqsproto', version: '>= 1.1.0', fallback: ['xorgproto', 'ext_xorgproto'])
presentproto_dep = dependency('presentproto', version: '>= 1.4', fallback: ['xorgproto', 'ext_xorgproto'])

compositeproto_dep = dependency('compositeproto', version: '>= 0.4', fallback: ['xorgproto', 'ext_xorgproto'])
recordproto_dep = dependency('recordproto', version: '>= 1.13.99.1', fallback: ['xorgproto', 'ext_xorgproto'])
scrnsaverproto_dep = dependency('scrnsaverproto', version: '>= 1.1', fallback: ['xorgproto', 'ext_xorgproto'])
resourceproto_dep = dependency('resourceproto', version: '>= 1.2.0', fallback: ['xorgproto', 'ext_xorgproto'])
dri3proto_dep = dependency('dri3proto', version: '>= 1.4', fallback: ['xorgproto', 'ext_xorgproto'], required: get_option('dri3') == 'true')
xineramaproto_dep = dependency('xineramaproto', fallback: ['xorgproto', 'ext_xorgproto'])
xshmfence_dep = dependency('xshmfence', version: xshmfence_req, required: false)
dpmsproto_dep = dependency('dpmsproto', version: '>= 1.2', required: get_option('dpms'))

pixman_dep = dependency('pixman-1')
libbsd_dep = dependency('libbsd-overlay', required: false)
xkbcomp_dep = dependency('xkbcomp', required: false)
xkbfile_dep = dependency('xkbfile')
xfont2_dep = dependency('xfont2', version: '>= 2.0')

dbus_required = get_option('systemd_logind') == 'true'
dbus_dep = dependency('dbus-1', version: '>= 1.0', required: dbus_required)

seat_libseat_required = get_option('seatd_libseat') == 'true'
seat_libseat_dep = dependency('libseat', version: '>= 0.9.1', required: seat_libseat_required)

build_systemd = get_option('systemd_notify') == 'true'
# libsystemd-daemon was moved into libsystemd in version 209
libsystemd_daemon_dep = dependency('libsystemd', version: '>= 209', required: false)
if not libsystemd_daemon_dep.found()
    libsystemd_daemon_dep = dependency('libsystemd-daemon', required: false)
endif

build_hashtable = false

# Resolve default values of some options
xkb_dir = get_option('xkb_dir')
if xkb_dir == ''
    if xkbcomp_dep.found() and xkbcomp_dep.type_name() == 'pkgconfig'
        xkb_dir = xkbcomp_dep.get_variable(pkgconfig : 'xkbconfigdir')
    endif
    if xkb_dir == ''
        xkb_dir = join_paths(get_option('prefix'), 'share/X11/xkb')
    endif
endif

xkb_output_dir = get_option('xkb_output_dir')
if xkb_output_dir == ''
    xkb_output_dir = join_paths(xkb_dir, 'compiled')
endif

xkb_bin_dir = get_option('xkb_bin_dir')
if xkb_bin_dir == ''
    if xkbcomp_dep.found() and xkbcomp_dep.type_name() == 'pkgconfig'
        xkb_bin_dir = xkbcomp_dep.get_variable(pkgconfig : 'bindir')
    endif
    if xkb_bin_dir == ''
        xkb_bin_dir = join_paths(get_option('prefix'), get_option('bindir'))
    endif
endif

dfp = get_option('default_font_path')
if dfp == ''
    fontrootdir = get_option('fontrootdir')
    if fontrootdir == ''
        fontutil_dep = dependency('fontutil', required: false)
        if fontutil_dep.found()
            fontrootdir = fontutil_dep.get_variable(pkgconfig : 'fontrootdir')
        else
            fontrootdir = join_paths(get_option('prefix'), get_option('datadir'), 'fonts', 'X11')
        endif
    endif
    dfp_elements = [
        join_paths(fontrootdir, 'misc'),
        join_paths(fontrootdir, 'TTF'),
        join_paths(fontrootdir, 'OTF'),
        join_paths(fontrootdir, 'Type1'),
        join_paths(fontrootdir, '100dpi'),
        join_paths(fontrootdir, '75dpi'),
    ]
    default_font_path = ','.join(dfp_elements)
else
    default_font_path = dfp
endif

glamor_option = get_option('glamor')

udev_option = get_option('udev')
udev_kms_option = get_option('udev_kms')
if not dependency('libudev', required: (udev_option == 'true' or udev_kms_option == 'true')).found()
    udev_option = 'false'
    udev_kms_option = 'false'
endif

build_udev = (udev_option != 'false')
build_udev_kms = (udev_kms_option != 'false')

if get_option('seatd_libseat') == 'auto'
    build_seatd_libseat = build_udev_kms and seat_libseat_dep.found()
else
    build_seatd_libseat = get_option('seatd_libseat') == 'true'
endif

if get_option('systemd_logind') == 'auto'
    build_systemd_logind = build_udev_kms and dbus_dep.found() and not build_seatd_libseat
else
    build_systemd_logind = get_option('systemd_logind') == 'true'
endif

if build_systemd_logind and build_seatd_libseat
    error('Support for systemd-logind and seatd-libseat are mutually exclusive: choose either.')
endif

if get_option('xorg') == 'auto'
    build_xorg = true
else
    build_xorg = get_option('xorg') == 'true'
endif

if build_xorg
    libxcvt_dep = dependency('libxcvt', fallback: ['libxcvt', 'libxcvt_dep'], required: build_xorg)
    libinput_dep = dependency('libinput', version: '>= 1.19', required: build_xorg)
    libdisplay_info_dep = dependency('libdisplay-info', version: '>= 0.2.0', required: true)
endif

build_xvfb = get_option('xvfb')

build_xserver = (build_xorg or build_xvfb)

summary({
        'Xorg': build_xorg,
        'Xvfb': build_xvfb,
    },
    section: 'DDX',
    bool_yn: true,
)

# IPv6 support
have_AF_INET6 = cc.compiles('''
#include <sys/socket.h>
int main(void) { int foo = AF_INET6; return foo; }''')
if get_option('ipv6') == 'auto'
    build_ipv6 = cc.has_function('getaddrinfo') and have_AF_INET6
else
    build_ipv6 = get_option('ipv6') == 'true'
endif
if build_ipv6 and not have_AF_INET6
    error('ipv6 support needs AF_INET6')
endif
message('IPv6 support: ' + (build_ipv6 ? 'YES' : 'NO'))

build_dbus = build_systemd_logind

udev_dep = dependency('', required:false)
if build_udev or build_udev_kms
    udev_dep = dependency('libudev', version: '>= 143')
endif

log_dir = get_option('log_dir')
if log_dir == ''
    log_dir = join_paths(get_option('prefix'), get_option('localstatedir'), 'log')
endif

module_dir = join_paths(get_option('libdir'), get_option('module_dir'))

if glamor_option == 'auto'
    build_glamor = build_xorg
else
    build_glamor = glamor_option == 'true'
endif

gbm_dep = dependency('gbm', version: gbm_req, required: false)
epoxy_dep = dependency('', required: false)
if build_glamor
    epoxy_dep = dependency('epoxy', required: false)
endif

gbm_option = get_option('gbm')
if gbm_option == 'auto'
    build_gbm = gbm_dep.found()
else
    build_gbm = (gbm_option == 'true')
endif

if build_gbm and not gbm_dep.found()
    error('libgbm support requested, but libgbm is not available')
endif

# Don't even link to libgbm
if not build_gbm
    gbm_dep = dependency('', required: false)
endif

# Lots of sha1 options, because Linux is about choice :)

# The idea behind the ordering here is that we should first prefer system
# builtin providers, and then smaller implementations of over larger ones.
test_sha1 = [
    'libc',
    'libmd',
    'libsha1',
    'libnettle',
    'libgcrypt',
    'libcrypto',
]

if get_option('sha1') != 'auto'
    test_sha1 = [get_option('sha1')]
endif

sha1_found = false
foreach t : test_sha1
    if t == 'libc'
        if cc.has_function('SHA1Init')
            sha1_found = true
            sha1_dep = dependency('', required: false)
        endif
    elif t == 'libmd'
        md_dep = cc.find_library('md', required: false)
        if md_dep.found()
            sha1_found = true
            sha1_dep = md_dep
        endif
    elif t == 'libsha1'
        libsha1_dep = dependency('libsha1', required: false)
        if libsha1_dep.found()
            sha1_found = true
            sha1_dep = libsha1_dep
        endif
    elif t == 'libnettle'
        nettle_dep = dependency('nettle', version: '>= 2.6', required: false)
        if nettle_dep.found()
            sha1_found = true
            sha1_dep = nettle_dep
        endif
    elif t == 'libgcrypt'
        gcrypt_dep = dependency('libgcrypt', required: false)
        if gcrypt_dep.found()
            sha1_found = true
            sha1_dep = gcrypt_dep
        endif
    elif t == 'libcrypto'
        # we don't need all of OpenSSL, just libcrypto
        libcrypto_dep = cc.find_library('crypto', required: false)
        openssl_dep = dependency('openssl', required: false)
        if libcrypto_dep.found() or openssl_dep.found()
            sha1_found = true
            if libcrypto_dep.found()
               sha1_dep = libcrypto_dep
            else
               sha1_dep = openssl_dep
            endif
        endif
    endif

    if sha1_found
        sha1 = t
        break
    endif
endforeach

if sha1_found
    message('Using @0@ SHA1 functions'.format(sha1))
else
    if get_option('sha1') != 'auto'
        error('@0@ SHA1 requested, but not found'.format(get_option('sha1')))
    else
        error('No suitable SHA1 implementation found')
    endif
endif

build_glx = get_option('glx')
if build_glx
    build_hashtable = true
endif

dri_dep = dependency('dri', required: false)

glx_dri_opt = get_option('glx_dri')
build_glx_dri = (glx_dri_opt != 'false')
if not dri_dep.found()
    if glx_dri_opt == 'auto'
        build_glx_dri = false
    endif

    if glx_dri_opt == 'true'
        error('DRI glx backends requested, but dri.pc was not found')
    endif
endif

libdrm_dep = dependency('libdrm', version: libdrm_req, required: false)

epoll_dep = []
epoll_inc = ''

have_eventfd = cc.has_header('sys/eventfd.h', dependencies: epoll_dep)
if get_option('dri3') == 'auto'
    build_dri3 = dri3proto_dep.found() and xshmfence_dep.found() and libdrm_dep.found() and have_eventfd
else
    build_dri3 = get_option('dri3') == 'true'
    if build_dri3
       if not xshmfence_dep.found()
           error('DRI3 requested, but xshmfence not found')
       endif
       if not have_eventfd
           error('DRI3 requested, but sys/eventfd.h not found')
       endif
    endif
endif

libdrm_required = build_dri3 and get_option('drm') == true
if not libdrm_dep.found() and libdrm_required
    error('DRI3 requested, but LIBDRM not found')
endif

build_modesetting = libdrm_dep.found() and build_gbm

build_dpms = get_option('dpms')

build_screensaver = get_option('screensaver')
build_res = get_option('xres')
if build_res
    build_hashtable = true
endif

build_namespace = get_option('namespace')

build_acpi = false
if get_option('linux_acpi')
    if host_machine.cpu_family() in ['x86', 'x86_64']
        build_acpi = true
    endif
endif

build_mitshm = false
if get_option('mitshm') == 'auto'
    build_mitshm = cc.has_header('sys/shm.h')
elif get_option('mitshm') == 'true'
    build_mitshm = true
endif

m_dep = cc.find_library('m', required : false)
dl_dep = cc.find_library('dl', required : false)

common_dep = [
    xproto_dep,
    randrproto_dep,
    renderproto_dep,
    xextproto_dep,
    inputproto_dep,
    kbproto_dep,
    fontsproto_dep,
    fixesproto_dep,
    damageproto_dep,
    xcmiscproto_dep,
    bigreqsproto_dep,
    presentproto_dep,
    libsystemd_daemon_dep,

    compositeproto_dep,
    recordproto_dep,
    scrnsaverproto_dep,
    resourceproto_dep,
    dri3proto_dep,
    xineramaproto_dep,
    dpmsproto_dep,

    pixman_dep,
    libbsd_dep,
    xkbfile_dep,
    xfont2_dep,
]

inc = include_directories(
    '.',
    'Xext',
    'fb',
    'glamor',
    'mi',
    'miext/damage',
    'miext/shadow',
    'miext/sync',
    'msutil',
    'dix',
    'include',
    epoll_inc,
)

if get_option('libunwind')
    common_dep += dependency('libunwind', required: true)
endif

top_dir_inc = include_directories('.')
xstans_public_inc = include_directories('include')

serverconfigdir = get_option('serverconfigdir')
if serverconfigdir == ''
    serverconfigdir = join_paths(get_option('prefix'), get_option('libdir'), get_option('xorg_compat_symlink') ? 'xorg' : 'xstans')
endif

subdir('man')

require_docs = get_option('docs') == 'true'
require_devel_docs = get_option('devel-docs') == 'true'
require_docs_pdf = (require_docs or require_devel_docs) and get_option('docs-pdf') == 'true'

sgml_doctools_dep = dependency('xorg-sgml-doctools',
                               required: require_docs or require_devel_docs)
xmlto = find_program('xmlto', required: require_docs or require_devel_docs)
xsltproc = find_program('xsltproc', required: require_docs or require_devel_docs)
fop = find_program('fop', required: require_docs_pdf)

build_docs = (get_option('docs') != 'false' and
    sgml_doctools_dep.found() and
    xmlto.found())

build_docs_devel = (get_option('devel-docs') != 'false' and
    sgml_doctools_dep.found() and
    xmlto.found())

build_docs_pdf = (get_option('docs-pdf') != 'false' and
    (build_docs or build_docs_devel) and
    fop.found())

if build_docs or build_docs_devel
    doc_sgml_path = sgml_doctools_dep.get_variable(pkgconfig : 'sgmlrootdir')
    doc_stylesheet_srcdir = join_paths(doc_sgml_path, 'X11')

    # Meson does not and will not support functions so we are copy-pasting
    # documentation build code around which is unfortunate
    # See https://mesonbuild.com/FAQ.html#why-doesnt-meson-have-user-defined-functionsmacros

    docs_xmlto_search_flags = [
        '--searchpath', doc_stylesheet_srcdir,
        '--searchpath', meson.project_build_root(),
    ]

    docs_xslt_search_flags = [
        '--path', doc_stylesheet_srcdir,
        '--path', meson.project_build_root(),
    ]
endif

module_abi_tag = 'xlibre-25'

# Include must come first, as it sets up dix-config.h
subdir('include')

subdir('doc')

# X server core and architectural subsystem libraries
if build_xserver
    subdir('xstans/core')
    subdir('xstans/cap')
    subdir('xstans/render')
    subdir('config')
    subdir('dix')
    subdir('fb')
    subdir('mi')
    subdir('os')
    subdir('miext/damage')
    subdir('miext/shadow')
    subdir('miext/sync')
    subdir('Xext')
    if build_glamor
        subdir('glamor')
    endif
    if build_namespace
        subdir('Xext/namespace')
    endif

    # Subsystem 1: xstans-core (C17 context handles, DIX, OS event loop & sockets)
    libxstans_core = static_library(
        'xstans_core',
        link_whole: [
            xstans_core_ctx,
            xstans_core_server,
            libxserver_dix,
            libxserver_os,
        ],
        dependencies: [
            common_dep,
            xstans_cap_dep,
            m_dep,
            dl_dep,
            sha1_dep,
            dependency('xau'),
        ],
    )

    # Subsystem 2: xstans-compat-x11 (X11 protocol extensions & GLX/GLVND)
    xstans_compat_x11_parts = [
        libxserver_composite,
        libxserver_damageext,
        libxserver_dbe,
        libxserver_randr,
        libxserver_render,
        libxserver_present,
        libxserver_xres,
        libxserver_xext,
        libxserver_xcmisc,
        libxserver_sync,
        libxserver_xfixes,
        libxserver_xi,
        libxserver_xkeyboard,
        libxserver_record,
        libxserver_dri3,
        libxserver_shm,
        libxserver_dpms,
        libxserver_xtest,
        libxserver_shape,
        libxserver_saver,
        libxserver_bigreq,
        libxserver_geext,
        libxserver_xstans_display,
        libxserver_xstans_cap,
        libxserver_xstans_surface,
        libxserver_xstans_input,
        libxserver_xstans_lock,
    ]
    if build_namespace
        xstans_compat_x11_parts += libxserver_namespace
    endif
    if build_glx
        xstans_compat_x11_parts += [libxserver_glx, libglxvnd]
    endif
    xstans_compat_x11_deps = [
        common_dep,
        libdrm_dep,
        xshmfence_dep,
        dl_dep,
        xstans_cap_dep,
    ]
    if build_glx
        xstans_compat_x11_deps += dependency('gl', version: '>= 1.2')
    endif
    libxstans_compat_x11 = static_library(
        'xstans_compat_x11',
        link_whole: xstans_compat_x11_parts,
        dependencies: xstans_compat_x11_deps,
    )

    # Subsystem 3: xstans-render (glamor GPU acceleration + color math + mi/fb/damage/sync/shadow)
    xstans_render_parts = [
        xstans_render_color,
        xstans_render_sw_scene,
        libxserver_mi,
        libxserver_fb,
        libxserver_miext_damage,
        libxserver_miext_sync,
        libxserver_miext_shadow,
    ]
    if build_glamor
        xstans_render_parts += [glamor, glamor_ddxcomp_internal]
    endif
    xstans_render_deps = [common_dep, m_dep]
    if build_glamor
        xstans_render_deps += [epoxy_dep, libdrm_dep, gbm_dep]
    endif
    libxstans_render = static_library(
        'xstans_render',
        link_whole: xstans_render_parts,
        dependencies: xstans_render_deps,
    )

    # Common subsystem group shared by xstans and Xvfb
    libxserver = [
        libxstans_core,
        libxstans_compat_x11,
        libxstans_render,
    ]
endif

if build_xorg
    subdir('xstans/kms')
    subdir('xstans/input')
endif
subdir('hw')
subdir('tools')

# Install public pure-C17 headers, example policy, and pkg-config metadata
install_headers(
    'include/xstans/buffer.h',
    'include/xstans/cap.h',
    'include/xstans/cap_client.h',
    'include/xstans/cap_proto.h',
    'include/xstans/client.h',
    'include/xstans/color.h',
    'include/xstans/compositor.h',
    'include/xstans/display_client.h',
    'include/xstans/drm_topology.h',
    'include/xstans/edid.h',
    'include/xstans/output.h',
    'include/xstans/pageflip.h',
    'include/xstans/plane_alloc.h',
    'include/xstans/proto.h',
    'include/xstans/scene.h',
    'include/xstans/server.h',
    'include/xstans/surface.h',
    'include/xstans/surface_proto.h',
    'include/xstans/input_proto.h',
    'include/xstans/lock_proto.h',
    subdir: 'xstans',
)

install_data(
    'docs/cap-policy.conf.example',
    install_dir: join_paths(get_option('datadir'), 'xstans'),
)

pkg = import('pkgconfig')
pkg.generate(
    name: 'xstans',
    filebase: 'xstans',
    version: meson.project_version(),
    description: 'xstans modular Linux display server public C17 protocol & capability headers',
    variables: [
        'bindir=${prefix}/' + get_option('bindir'),
        'cap_abi_version=3',
        'display_protocol=1.0',
        'surface_protocol=2.0',
        'cap_protocol=1.0',
    ],
)

if (get_option('tests') and build_xserver)
    subdir('test')
endif

if build_docs or build_docs_devel
    docxmlconfig = configuration_data()
    docxmlconfig.set('PACKAGE_VERSION', meson.project_version())
    docxmlconfig.set('RELEASE_DATE', release_date)
    configure_file(
        input: 'xserver.ent.in',
        output: 'xserver.ent',
        configuration: docxmlconfig
    )
endif

# finally write config files. doing that very late, so other subdirs still
# have a chance to add config items
configure_file(output : 'dix-config.h',
               configuration : conf_data)

# deprecated, but still supported for a while
configure_file(output : 'xorg-server.h',
               input : 'hw/xfree86/xlibre-server.h.meson.in',
               configuration : conf_data,
               install: false)

# new config include file for drivers
configure_file(output : 'xlibre-server.h',
               input : 'hw/xfree86/xlibre-server.h.meson.in',
               configuration : conf_data,
               install: false)

configure_file(output : 'xorg-config.h',
               input : 'hw/xfree86/xorg-config.h.meson.in',
               configuration : xorg_data)
