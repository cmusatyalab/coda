project(
    'rpc2',
    'c',
    'cpp',
    version: '2.43',
    license: 'LGPL-2.0-only',
    default_options: [
        'warning_level=1',
        'cpp_std=c++17',
    ],
    meson_version: '>= 1.1.0',
)

# libtool versioning - this applies to librpc2 and libse
#
# - when any library source has changed, increment lt_revision
# - when interfaces were added/removed/changed, increment lt_current and set
#   lt_revision to 0
# - if any interfaces were added, increment lt_age
# - if any interfaces were removed or changed, set lt_age to 0
#
lt_revision = 5
lt_current = 15
lt_age = 9
lt_version = '@0@.@1@.@2@'.format(lt_current - lt_age, lt_age, lt_revision)

conf = configuration_data()
compiler = meson.get_compiler('c')

lwp_dep = dependency(
    'lwp',
    version: '>= 2.22',
    fallback: ['lwp', 'lwp_dep'],
)

# for codatunnel. File fds are handed to the daemon via SCM_RIGHTS, which
# needs uv_pipe_pending_type() to report UV_FILE for regular files; that
# only works with libuv >= 1.44.2. Use the pinned subproject when the
# system libuv is older.
libuv_dep = dependency(
    'libuv',
    version: '>= 1.44.2',
    fallback: ['libuv', 'libuv_dep'],
)
gnutls_dep = dependency('gnutls')

# lua for network emulation scripts. Prefer an installed system Lua, else
# build the vendored subproject so it is always available.
build_lua = get_option('with-lua')
lua_lib = disabler()
if not build_lua.disabled()
    lua_lib = dependency('lua5.1', required: false)
    if not lua_lib.found()
        lua_lib = dependency('lua', required: true, fallback: ['lua', 'lua_dep'])
    endif
endif
if lua_lib.found()
    libm = compiler.find_library('m')
    lua_dep = [lua_lib, libm]
    conf.set('USE_LUA', 1)
else
    lua_dep = []
endif

# checks for headers
check_headers = [
    ['sys/stream.h', 'HAVE_SYS_STREAM_H'],
    ['arpa/inet.h', 'HAVE_ARPA_INET_H'],
    ['netdb.h', 'HAVE_NETDB_H'],
]
foreach h : check_headers
    if compiler.has_header(h[0])
        conf.set(h[1], 1)
    endif
endforeach

# checks for types
check_types = [
    ['socklen_t', 'HAVE_SOCKLEN_T'],
    ['struct sockaddr_in6', 'HAVE_STRUCT_SOCKADDR_IN6'],
    ['struct sockaddr_storage', 'HAVE_STRUCT_SOCKADDR_STORAGE'],
]
foreach t : check_types
    if compiler.sizeof(
        t[0],
        prefix: '#include <sys/types.h>\n#include <sys/socket.h>\n#include <netinet/in.h>',
    ) != -1
        conf.set(t[1], 1)
    endif
endforeach

# checks for functions
check_functions = [
    ['ffs', 'HAVE_FFS'],
    ['iopen', 'HAVE_IOPEN'],
    ['getaddrinfo', 'HAVE_GETADDRINFO'],
    ['gai_strerror', 'HAVE_GAI_STRERROR'],
    ['getipnodebyname', 'HAVE_GETIPNODEBYNAME'],
    ['inet_aton', 'HAVE_INET_ATON'],
    ['inet_ntoa', 'HAVE_INET_NTOA'],
    ['inet_pton', 'HAVE_INET_PTON'],
    ['inet_ntop', 'HAVE_INET_NTOP'],
]
foreach f : check_functions
    if compiler.has_function(f[0])
        conf.set(f[1], 1)
    endif
endforeach

configure_file(output: 'config.h', configuration: conf)
add_project_arguments('-DHAVE_CONFIG_H', language: 'c')
config_h_include = include_directories('.')

# installed binaries/libraries must find the libraries in the (non-standard)
# libdir without relying on the system loader search path; only when requested
# so a normal install into a standard libdir stays clean
if get_option('rpath')
    add_project_link_arguments(
        '-Wl,-rpath,' + (get_option('prefix') / get_option('libdir')),
        language: ['c', 'cpp'],
    )
endif

subdir('include')
subdir('codatunnel')
subdir('secure')
subdir('rp2gen')
subdir('rpc2-src')
subdir('scripts')

rp2gen_path = '${prefix}' / get_option('bindir') / 'rp2gen'

pkg = import('pkgconfig')
pkg.generate(
    rpc2_lib,
    description: 'Remote Procedure Call library',
    libraries: libse_lib,
    variables: {'RP2GEN': rp2gen_path},
    uninstalled_variables: {'RP2GEN': rp2gen.full_path()},
    url: 'http://coda.cs.cmu.edu',
)

# The rpc2 package provides rpc2+se, matching rpc2.pc
rpc2_dep = declare_dependency(
    include_directories: [config_h_include, rpc2_inc],
    dependencies: [lwp_dep],
    link_with: [rpc2_lib, libse_lib],
)
# Expose the combined rpc2+se package as dependency('rpc2').
meson.override_dependency('rpc2', rpc2_dep)

subdir('test-src')
