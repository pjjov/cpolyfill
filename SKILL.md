---
name: cpolyfill
description: Write portable C with the cpolyfill library, so one code base builds with GCC, Clang and MSVC as C99 to C23 and runs the same on Linux, macOS, the BSDs and Windows without #ifdef _WIN32. Use it whenever code includes <cpolyfill/...> headers or links the cpolyfill dependency, and when portable C needs threads, files, processes, sockets, name lookups, an event loop, file watching, logging, argument parsing, checked arithmetic or newer C keywords on old compilers. It maps the usual non-portable calls to cpolyfill's, shows the idioms, and lists the mistakes to avoid.
---

<!--
SPDX-FileCopyrightText: 2025-2026 Предраг Јовановић
SPDX-License-Identifier: Apache-2.0
-->

# Writing C with cpolyfill

cpolyfill gives newer C features to older standards and compilers, and
one API for what differs between operating systems. Code written against
it needs no platform `#ifdef`s.

**The headers are the reference.** Each `<cpolyfill/NAME.h>` starts with
a comment that documents every function, its return values and its
platform differences. Read the header's top comment before using a module
you have not used yet. The summary below is not a substitute for it.

## Setup

With Meson, as an installed library or a subproject:

```meson
cpolyfill_dep = dependency('cpolyfill')
executable('app', 'main.c', dependencies: cpolyfill_dep)
```

With anything else: `cc main.c $(pkg-config --cflags --libs cpolyfill)`.
The system libraries it needs (pthreads, `ws2_32`, ...) come with the
dependency.

Some modules are build options that can be disabled: `argparse`, `cli`,
`daemon`, `poller`, `watch` and `test`. A disabled module has no header
installed. Without threads support, `PF_HAS_THREADS` is 0 and creating a
thread fails at run time.

## Rules that hold everywhere

- **Errors:** `pf_*` functions return `int`: `0` (`PF_OK`) or a count on
  success, a negative `PF_E*` code on failure. Check with `rc < 0`, and
  describe it with `pf_strerror(rc)` (`<cpolyfill/errno.h>`). The
  exception is functions that stand in for a standard one (`pf_fopen`,
  `pf_strdup`, `pf_mkdir`, ...): they keep the standard convention
  (`NULL` or `-1`, with `errno`).
- **Strings and paths are UTF-8** on every platform, Windows included.
  On Windows, call `pf_args_utf8(&argc, &argv)` first thing in `main` to
  get UTF-8 arguments; `pf_argparser_init` does this by itself.
- **Names are prefixed:** use `pf_thrd_create`, `pf_strdup`,
  `pf_dlopen`. To write the standard names instead (`thrd_create`,
  `strdup`), define `PF_STD_NAMES` (or `PF_STD_NAMES_<HEADER>`) before
  the includes. Keywords work the same way: `PF_TYPEOF`,
  `PF_STATIC_ASSERT`, `PF_ALIGNAS`, `PF_THREAD_LOCAL`, `PF_NULLPTR` are
  always there.
- **Memory:**
  - Pass `NULL` for a `struct allocator_t *` argument to use the default
    allocator.
  - Release with the matching function: `pf_read_file_free`,
    `pf_freeaddrinfo`, `pf_lookup_free`, `pf_process_free`, and so on.
  - What a stand-in function returns (`pf_strdup`, `pf_asprintf`,
    `pf_getline`) is released with `free`.
  - To plug in your own allocator, implement the interface of
    [allocator_t](https://github.com/pjjov/allocator_t).
- **Deadlines are absolute UTC times** (`struct timespec`), so a loop of
  retries keeps one deadline. Make one with
  `pf_deadline_ns(&ts, 2000000000)` (two seconds from now). Functions
  ending in `_ns` take a relative timeout instead.
- **Detection macros** (`PF_OS_WINDOWS`, `PF_CC_MSVC`, `PF_HAS_THREADS`,
  ...) are always defined as `0` or `1`: test them with `#if`, not
  `#ifdef`. You should rarely need them.

## What to use instead

| Instead of | Use | Header |
| ---------- | --- | ------ |
| `pthread_*`, `<threads.h>`, `CreateThread` | `pf_thrd_*`, `pf_mtx_*`, `pf_cnd_*`, `pf_rwlock_*` | threads.h |
| `fopen` with a non-ASCII path, `_wfopen` | `pf_fopen(path, "rb")` (add `e` for close-on-exec) | io.h |
| reading a whole file by hand | `pf_read_file`, `pf_write_file(..., PF_WRITE_ATOMIC)` | io.h |
| `mkdir -p`, `rm -rf`, `stat`, `realpath` | `pf_mkdirs`, `pf_remove_all`, `pf_stat`, `pf_realpath` | fs.h |
| `$HOME`, `%APPDATA%`, XDG paths | `pf_known_dir(PF_DIR_CONFIG, buf, size)` | fs.h |
| string path joining | `pf_path_join`, `pf_path_basename`, `pf_path_extension` | fs.h |
| `opendir` / `FindFirstFile` | `pf_opendir`, `pf_readdir` | dirent.h |
| `fork`+`exec`, `popen`, `CreateProcess` | `pf_spawn`, `pf_process_run` | process.h |
| `signal(SIGINT, ...)`, `SetConsoleCtrlHandler` | `pf_shutdown_init`, `pf_shutdown_requested` | signal.h |
| Winsock / BSD socket `#ifdef`s | `pf_socket`, `pf_tcp_connect`, `pf_tcp_listen` | socket.h |
| `unlink` before `bind` on a Unix socket | `pf_unix_listen_replace` (only removes a socket nobody answers on) | socket.h |
| a client's address for logs and limits | `pf_sockaddr_host` (no port; IPv4-mapped as IPv4) | socket.h |
| `sendfile` / `TransmitFile` | `pf_sendfile` (may send less than asked; 0 at the end of the file) | socket.h |
| `getaddrinfo` | `pf_resolve`; with a deadline `pf_resolve_until` | socket.h |
| a lookup that must not block | `pf_lookup_start` + `pf_lookup_wait` or the poller | lookup.h |
| `select`, `epoll`, `kqueue`, IOCP | `pf_poller_*` | poller.h |
| `inotify`, `kqueue` vnodes, `ReadDirectoryChangesW` | `pf_watcher_*` | watch.h |
| `pipe`, named pipes / FIFOs | `pf_pipe`, `pf_pipe_listen`, `pf_pipe_connect` | pipe.h |
| `dlopen` / `LoadLibrary` | `pf_dlopen`, `pf_dlsym`, `pf_dlclose` | dlfcn.h |
| `mmap` / `MapViewOfFile` | `pf_mmap`, `pf_munmap` | mman.h |
| `rand`, `/dev/urandom`, `BCryptGenRandom` | `pf_getrandom`, `pf_random_uniform`, `pf_rng_*` | random.h |
| `clock_gettime`, `usleep`, `Sleep` | `pf_time_ns`, `pf_sleep_ns`, `pf_clock_gettime` | time.h |
| `isatty`, terminal size, raw mode, `NO_COLOR` | `pf_term_is_terminal`, `pf_term_size`, `pf_term_raw`, `pf_term_colors` | term.h |
| CPU count, memory, host name | see the header | sysinfo.h |
| `fprintf(stderr, ...)` diagnostics, syslog | `pf_info`, `pf_error`, ... and sinks | log.h |
| `getopt`, `getopt_long` | `pf_argparser_*` | argparse.h |
| ANSI colour codes, progress bars, prompts | `pf_cli_*` | cli.h |
| PID files, double fork, `sd_notify` | `pf_daemon_*` | daemon.h |
| `__builtin_clz`, `_BitScanReverse`, popcount | `pf_clz*`, `pf_ctz*`, `pf_popcount*` | bitwise.h |
| `__builtin_add_overflow`, `<stdckdint.h>` | `PF_CKD_ADD(&r, a, b)`, `pf_saturated_*` | overflow.h |
| `htonl`, `bswap_32`, unaligned loads | `pf_htobe32`, `pf_bswap32`, `pf_load_le32` | endian.h |
| `<stdatomic.h>` (missing on MSVC C) | `PF_ATOMIC(T)`, `PF_ATOMIC_LOAD`, ... | atomic.h |
| `typeof`, `static_assert`, `alignas`, `nullptr` | `PF_TYPEOF`, `PF_STATIC_ASSERT`, `PF_ALIGNAS`, `PF_NULLPTR` | stdc.h |
| `__attribute__`, `__declspec` | `PF_PRINTF`, `PF_NORETURN`, `PF_UNUSED`, ... | attribute.h |
| `strdup`, `strlcpy`, `asprintf`, `getline`, `qsort_r` | `pf_strdup`, `pf_strlcpy`, `pf_asprintf`, `pf_getline`, `pf_qsort_r` | string.h, stdlib.h |
| `memcmp` on secrets, `timingsafe_bcmp`, `memset_s` | `pf_memequal_ct`, `pf_memset_explicit` | string.h |
| `<uchar.h>`, hand-written UTF-8 code | `pf_utf8_*`, `pf_utf8_to_utf16`, ... | unicode.h |
| `assert` with a custom failure hook | `PF_ASSERT`, `pf_set_assert_handler` | assert.h |
| a unit-test framework | `pf_test_main`, suites of `pf_test_t`; diagnostics with `pf_test_log` | test.h |

Names ending in `_*` or `*` are families; the header lists the
members.

## Idioms

**Check and report an error:**

```c
void *data;
size_t size;
int rc = pf_read_file(path, &data, &size, NULL);
if (rc < 0) {
    pf_error("%s: %s", path, pf_strerror(rc));
    return 1;
}
/* data is NUL-terminated; size does not count the NUL */
pf_read_file_free(data, size, NULL);
```

**Run a program and capture its output:**

```c
const char *argv[] = { "git", "rev-parse", "HEAD", NULL };
pf_spawn_opts_t opts = { 0 };
pf_exit_status_t st;
pf_stream_t out;
int rc;

opts.flags = PF_SPAWN_SEARCH_PATH;
pf_stream_buffer(&out, NULL);
rc = pf_process_run(argv, &opts, NULL, &out, NULL, &st);
if (rc == 0 && st.exited && st.code == 0)
    printf("%s", (const char *)pf_stream_buffer_data(&out, NULL));
pf_stream_close(&out);
```

**Connect with a time limit:**

```c
struct timespec deadline;
pf_socket_t s;
int rc;

pf_deadline_ns(&deadline, 5000000000LL);
rc = pf_tcp_connect(&s, "example.org", "80", &deadline);
if (rc < 0)
    return rc; /* PF_ETIMEDOUT, PF_ECONNREFUSED, PF_ENOENT (no such host) */
pf_send(s, "HEAD / HTTP/1.0\r\n\r\n", 19, 0);
...
pf_socket_close(s);
```

**An event loop.** The poller is level-triggered, reports readiness and
not data, and has no callbacks:

```c
pf_poller_t p;
pf_poll_event_t ev[64];
pf_poller_init(&p, NULL);
pf_poller_add_socket(&p, listener, PF_POLL_IN, &listener); /* data: anything */
pf_poller_add_shutdown(&p, NULL);           /* Ctrl+C, SIGTERM: PF_POLL_FIRED */
pf_poller_add_timer(&p, 1000000000LL, 1000000000LL, &tick); /* every second */
for (;;) {
    int i, n = pf_poller_wait_ns(&p, ev, 64, -1);
    for (i = 0; i < n; i++) {
        /* ev[i].id, ev[i].events (PF_POLL_IN / OUT / ERR / HUP / FIRED),
           ev[i].data */
    }
}
```

Call `pf_shutdown_init(0)` once at start-up for the shutdown
registration to fire. See [examples/echo_server.c](examples/echo_server.c)
for a complete server.

**Look up names without blocking:**

```c
pf_lookup_t *l;
pf_sockaddr_t addrs[8];
struct timespec deadline;
int n = PF_ETIMEDOUT;

pf_lookup_start(&l, host, "443", AF_UNSPEC, SOCK_STREAM, 0);
pf_deadline_ns(&deadline, 2000000000LL);
if (pf_lookup_wait(l, &deadline) == 0)
    n = pf_lookup_result(l, addrs, 8);   /* count, or PF_ENOENT, ... */
pf_lookup_free(l);                       /* never waits; cancels if running */
```

In an event loop, use `pf_poller_add_lookup(&p, l, data)` instead of
waiting; it fires `PF_POLL_FIRED` once. See
[examples/resolve.c](examples/resolve.c).

**Logging, set from the command line:**

```c
pf_log_set_name("myapp");
pf_log_set_level(pf_log_level_from_args(args.verbosity, args.silent));
pf_log_to_system(PF_LOG_NOTICE);  /* journal / syslog / Event Log, optional */
pf_info("listening on %s", name);
pf_debug("state: %d", state);     /* hidden unless -v */
```

With no sink added, messages go to stderr with coloured levels.
`pf_log_to_file` and `pf_log_reopen` (call it on SIGHUP) cover log
files.

**Threads:**

```c
static int worker(void *arg) { ...; return 0; }

pf_thrd_t t;
int result;
if (pf_thrd_create(&t, worker, arg) != pf_thrd_success)
    return 1;
pf_thrd_join(t, &result);
```

The C11 thread functions return `pf_thrd_success` / `pf_thrd_error` /
`pf_thrd_timedout`, not `PF_E*` codes. The library's own additions
(`pf_rwlock_*`, `pf_thrd_set_name`, ...) follow the usual `0` /
`PF_E*` rule.

## Mistakes to avoid

- **Treating a positive return as an error.** Many functions return a
  count (`pf_resolve`, `pf_lookup_result`, `pf_poller_wait`), and
  registrations return an id `> 0`. Only `rc < 0` is an error.
- **Calling `strerror(-rc)`.** The `PF_E*` codes are not portable
  `errno` values; use `pf_strerror(rc)`. Note that `PF_ENOENT` from a
  name lookup means "no such host", although its description says "No
  such file or directory".
- **Closing or freeing before removing from the poller.** Call
  `pf_poller_remove` before closing a socket, pipe or descriptor, and
  before freeing a lookup, process or watcher that is registered.
- **Blocking sockets in an event loop.** Readiness is a hint: use
  non-blocking sockets (`PF_SOCK_NONBLOCK`), and treat `PF_EAGAIN` as
  "try again at the next event".
- **Keeping a `pf_lookup_t` or `pf_process_t` that is registered
  somewhere it can move.** The poller holds a pointer to it.
- **Mixing release functions.** Memory from `pf_read_file` goes to
  `pf_read_file_free`, from `pf_getaddrinfo` to `pf_freeaddrinfo`, and
  from `pf_strdup` to `free`.
- **Logging from a signal handler.** Not async-signal-safe. Use
  `pf_shutdown_*` to notice signals and log from the main loop.
- **Leaving a `PF_TRY` block with `return`, `break` or `goto`**
  (exception.h). Locals changed inside a try block and read after it
  must be `volatile`.
- **Writing `#ifdef PF_OS_WINDOWS`.** It is always defined; use `#if`.
- **Assuming an optional module exists.** If `<cpolyfill/poller.h>` is
  missing, the library was built with `-Dpoller=disabled`.

## Complete programs

[examples/](examples) has small programs that build as C99:

- [count_lines.c](examples/count_lines.c): files and threads.
- [echo_server.c](examples/echo_server.c): sockets, the poller, a clean
  shutdown.
- [watch_dir.c](examples/watch_dir.c): argument parsing and file
  watching.
- [resolve.c](examples/resolve.c): lookups, the poller and logging.

Copy their structure when starting a program of the same shape.
