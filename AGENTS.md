<!--
SPDX-FileCopyrightText: 2025-2026 Предраг Јовановић
SPDX-License-Identifier: Apache-2.0
-->

# AGENTS.md

Guidance for AI coding agents working on cpolyfill. Read
[README.md](README.md) for what the library is; this file is about how
to change it. For adding or changing a module, follow
[.claude/skills/cpolyfill-module/SKILL.md](.claude/skills/cpolyfill-module/SKILL.md).

## Working with the maintainer

- **Propose before you build.** For a new module, or a change to a public
  API, write the proposed declarations and behaviour first, and wait for
  approval. Implement only what was approved; say so when you deviate,
  and why.
- **Small fixes** (a bug, a test, docs) need no proposal.
- **Commits:** a conventional-commit subject line only, such as
  `feat(log): ...`, `fix(socket): ...`, `docs: ...`, `build: ...`,
  `test: ...`, `style: ...`. No body, and no co-author or other
  trailers. One commit for each coherent piece of work, and each should
  build and pass its tests on its own.
- Do not commit or push unless asked.

## Layout

```
include/cpolyfill/*.h        public headers (C99 and C++), installed
include/cpolyfill/config.h.in    build-time facts, filled in by Meson
src/*.c                      the library (C11)
src/posix/, src/win32/       platform halves of a module, where a split helps
src/internal.h               helpers shared by the sources, never installed
src/allocator.h              vendored copy of github.com/pjjov/allocator_t;
                             keep it identical to upstream
src/*_impl.h                 a module's internals shared between its files
test/<suite>.c               one test suite for each module
test/main.c                  the list of suites
examples/                    small programs built against the dependency, as C99
```

## Conventions

- **Names:** functions are `pf_snake_case`, types are `pf_name_t`, and
  internal names start with `pf__` / `PF__`. Objects have
  `pf_<x>_init` / `pf_<x>_free`.
- **Macros are upper case** (`PF_*`), function-like ones included. The
  exceptions are the standard names under the `PF_STD_NAMES` opt-in, and
  the level macros of `log.h` (`pf_info`, `pf_error`, ...), which the
  maintainer chose to keep lower case.
- **Errors:** `pf_*` functions return `int`: `0` (`PF_OK`) or a count on
  success, and a negative `PF_E*` code on failure. Stand-ins for a
  standard function (`pf_strdup`, `pf_fopen`, ...) keep that function's
  convention. Map system errors with `pf_error_from_errno`,
  `pf_error_last_win32` and `pf_error_from_wsa`.
- **Strings and paths are UTF-8.** On Windows, convert with `pf__wstr`
  or `pf__wpath` (`src/internal.h`) and call the `W` APIs.
- **Memory:** functions that allocate an object's state take
  `struct allocator_t *` (NULL: the default) and use `allocate` /
  `deallocate` from `src/allocator.h`. Public headers forward-declare
  `struct allocator_t;` and never include `allocator.h`. Memory handed
  to the caller to `free()` comes from `malloc`.
- **Detection macros** (`PF_OS_*`, `PF_CC_*`, `PF_HAS_THREADS`,
  `PF_CONFIG_*`, ...) are always defined as `0` or `1`. Test them with
  `#if`, never `#ifdef`; the tests build with `-Werror=undef`.
- **Headers:**
  - Include public headers as `<cpolyfill/name.h>`, never `"name.h"`,
    because names like `string.h` and `time.h` would shadow the system's.
  - Wrap declarations in `PF_BEGIN_DECLS` / `PF_END_DECLS` and mark them
    `PF_API`.
  - Attributes such as `PF_PRINTF(fmt, args)` go before `PF_API`; in
    C23 they become standard attributes.
  - Anything that affects layout or ABI comes from `config.h`, not from
    the compiler that includes the header.
- **Opaque state:** a public struct holds `void *pf__impl` or private
  fields marked `/* Private. */`.
- **Documentation lives in the header's top comment**, which starts
  `/** cpolyfill - Filling the gaps between C standards and compilers`.
  It has a short usage example, every function with its return values
  and errors, platform differences, and SPDX lines at the end. Write it
  in the same plain style as the existing headers. The README's header
  tables have one line per header.
- **License headers:** every source, header and Meson file starts with
  `SPDX-FileCopyrightText: 2025-2026 Предраг Јовановић` and
  `SPDX-License-Identifier: Apache-2.0`. Copy them from a neighbouring
  file.
- **Formatting:** run `clang-format -i` with the repository's
  `.clang-format` on every C file you touch.

## Building and testing

```sh
meson setup build && meson test -C build
build/test/cpolyfill-test-default --list               # suites and tests
build/test/cpolyfill-test-default log lookup           # some suites
build/test/cpolyfill-test-default log:file --no-isolate
```

Before finishing a change, run the tests in the variants of the README's
"Testing" section (`build-asan`, `build-tsan`, `build-m32`,
`build-static`, `build-nothreads`). Each one catches what the others
miss. Reconfigure an existing build directory with
`meson setup <dir> --reconfigure`.

Known failures on Linux that predate current work; don't chase them
unless asked:

- `build-tsan`: the `assert`, `exception`, `test`, `overflow` and
  `std_names` suites, and `cxx11`/`cxx20` (ThreadSanitizer cannot follow
  `longjmp`).
- `build-m32`: `cpolyfill/headers` (`check_headers.py` links without
  `-m32`).

Compare against `git stash` before you blame or claim a failure.

Windows, macOS and the BSDs cannot be tested from a Linux machine. Keep
code that only runs there small, follow the existing patterns in
`src/win32/` and the `#if PF_OS_*` branches, and say in your report that
it has not been compiled or run.
