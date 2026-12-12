# SPDX-FileCopyrightText: 2025-2026 Предраг Јовановић
# SPDX-License-Identifier: Apache-2.0

# The examples are built as a user would build them: against the
# dependency, as C99, with nothing but the public headers.
example_options = is_msvc ? [] : ['c_std=c99']

examples = {'count_lines': true, 'echo_server': have_poller}
examples += {'watch_dir': have_watch and have_argparse}
examples += {'resolve': have_poller}

foreach name, wanted : examples
    if wanted
        exe = executable(
            name,
            name + '.c',
            dependencies: cpolyfill_dep,
            override_options: example_options,
            install: false,
        )
        set_variable(name + '_exe', exe)
    endif
endforeach

# Smoke tests: the examples run and handle their arguments.
if have_threads
    test(
        'count_lines',
        count_lines_exe,
        args: [meson.project_source_root() / 'LICENSE'],
        suite: 'examples',
    )
endif
test(
    'count_lines-usage',
    count_lines_exe,
    should_fail: true,
    suite: 'examples',
)
if have_watch and have_argparse
    test('watch_dir-help', watch_dir_exe, args: ['--help'], suite: 'examples')
    test(
        'watch_dir-missing',
        watch_dir_exe,
        args: ['does-not-exist'],
        should_fail: true,
        timeout: 5,
        suite: 'examples',
    )
endif
if have_poller
    # Numeric and local names only: no network needed.
    test(
        'resolve',
        resolve_exe,
        args: ['-v', '127.0.0.1', '::1', 'localhost'],
        suite: 'examples',
    )
    test(
        'resolve-bad-name',
        resolve_exe,
        args: ['no such host.invalid'],
        should_fail: true,
        suite: 'examples',
    )
endif
