# Copyright 2025-2026 Предраг Јовановић
# SPDX-FileCopyrightText: 2025-2026 Предраг Јовановић
# SPDX-License-Identifier: Apache-2.0

project(
    'cpolyfill',
    'c',
    version: '2.2.0',
    license: 'Apache-2.0',
    meson_version: '>= 1.3.0',
    default_options: ['c_std=gnu11,c11', 'warning_level=2'],
)

cc = meson.get_compiler('c')
is_msvc = cc.get_argument_syntax() == 'msvc'
is_windows = host_machine.system() == 'windows'

# ThreadSanitizer's longjmp decodes the saved stack pointer itself, and with
# some C libraries (glibc 2.44, which moved its pointer guard) it does so
# wrongly and ends the program: "can't find longjmp buf". It does not
# intercept _longjmp, which does the same jump; only stack traces after one
# may show functions that were left.
sanitize = get_option('b_sanitize')
if meson.version().version_compare('>= 1.8')
    sanitize = ','.join(sanitize)
endif
if 'thread' in sanitize.split(',') and meson.can_run_host_binaries()
    longjmp_test = '''
        #include <setjmp.h>
        static jmp_buf env;
        int main(void) {
            if (setjmp(env) == 0)
                longjmp(env, 1);
            return 0;
        }'''
    tsan_args = ['-fsanitize=thread']
    if cc.run(
        longjmp_test,
        args: tsan_args,
        name: 'longjmp works with ThreadSanitizer',
    ).returncode() != 0 and cc.run(
        longjmp_test,
        args: tsan_args + '-Dlongjmp=_longjmp',
        name: '_longjmp works with ThreadSanitizer',
    ).returncode() == 0
        add_project_arguments('-Dlongjmp=_longjmp', language: 'c')
    endif
endif

# System libraries the library needs (src/meson.build). They are passed on
# to everything that depends on cpolyfill, so users never list them.
sys_deps = []

# The public headers, the optional modules and the generated
# <cpolyfill/config.h>, with what the C library has.
subdir('include/cpolyfill')

inc = include_directories('include')

# The library itself.
subdir('src')

cpolyfill_dep = declare_dependency(
    link_with: lib,
    include_directories: inc,
    dependencies: sys_deps,
)
meson.override_dependency('cpolyfill', cpolyfill_dep)

install_headers(public_headers, subdir: 'cpolyfill')

pkg = import('pkgconfig')
pkg.generate(
    lib,
    name: 'cpolyfill',
    filebase: 'cpolyfill',
    description: 'Filling the gaps between C standards and compilers',
)

if not meson.is_subproject() and get_option('tests')
    if have_test_module
        subdir('test')
    else
        warning('The tests are not built: they need the test module (-Dtest).')
    endif
endif

if not meson.is_subproject() and get_option('examples')
    subdir('examples')
endif
