/** cpolyfill - Filling the gaps between C standards and compilers

    Logging: levels, a process-wide threshold, and sinks that write to a
    stream, a file or the system's log.

        pf_log_set_name("mydaemon");
        pf_log_set_level(pf_log_level_from_args(args.verbosity,
                                                args.silent));
        pf_log_to_system(PF_LOG_INFO);
        pf_info("listening on %s", addr);
        pf_error("%s: %s", path, pf_strerror(rc));

    Without a sink, messages go to stderr (as pf_log_to_stream(stderr,
    PF_LOG_TRACE, PF_LOG_COLOR) would), so logging works with no set-up.

    Levels, with the values of syslog's priorities (lower is more
    severe):

        PF_LOG_CRIT 2, PF_LOG_ERR 3, PF_LOG_WARNING 4, PF_LOG_NOTICE 5,
        PF_LOG_INFO 6, PF_LOG_DEBUG 7, PF_LOG_TRACE 8 (sent to the system
        as debug)
        PF_LOG_OFF 0            as a threshold: nothing passes

    Writing (the macros add the file, line and function):

        pf_log(level, fmt, ...)
        pf_crit(fmt, ...)   pf_error(...)   pf_warning(...)
        pf_notice(...)      pf_info(...)    pf_debug(...)
        pf_trace(...)
        void pf_logf(int level, const char *file, int line,
                     const char *func, const char *fmt, ...)
        void pf_vlogf(int level, const char *file, int line,
                      const char *func, const char *fmt, va_list ap)
                `file` and `func` may be NULL. One trailing newline of the
                message is dropped. Messages of a level beyond the
                threshold are not formatted.
        bool pf_log_enabled(int level)
                Whether a message of `level` passes the threshold, to
                skip preparing costly arguments.

        PF_LOG_MIN_LEVEL        Define it before including this header to
                                compile out the macro calls less severe
                                than it (e.g. PF_LOG_INFO drops
                                pf_debug and pf_trace). Default
                                PF_LOG_TRACE: none.

    Configuration (process-wide; any thread):

        void pf_log_set_level(int level)
        int pf_log_level(void)
                The threshold: messages more severe than or as severe as
                it pass. Default PF_LOG_INFO.
        int pf_log_level_from_args(int verbosity, bool quiet)
                The threshold for <cpolyfill/argparse.h>'s -v / -q:
                quiet PF_LOG_ERR, verbosity 0 PF_LOG_INFO, 1 PF_LOG_DEBUG,
                2 and more PF_LOG_TRACE.
        void pf_log_set_name(const char *name)
        const char *pf_log_name(void)
                The program's name: the prefix of stream lines and the
                identifier in the system's log (NULL or "": none, and the
                system's log uses "cpolyfill"). Copied, up to 63 bytes.
        const char *pf_log_level_name(int level)
                "crit", "error", "warning", "notice", "info", "debug",
                "trace"; NULL for other values.

    Sinks (at most PF_LOG_MAX_SINKS, 8). Each gets the messages that pass
    the threshold and its own `level`. Adding returns the sink's id (> 0)
    or a PF_E* code (PF_ENOSPC when they are all taken).

        pf_log_record_t         level, message (NUL-terminated), length,
                                file, line, func (NULL / 0 if unknown),
                                time (UTC), thread (pf_thrd_id)
        int pf_log_add_sink(pf_log_sink_fn fn, void *user, int level)
                Calls `fn(record, user)` for each message.
        int pf_log_remove_sink(int id)
                0 or PF_ENOENT. A file is closed with its sink.
        int pf_log_to_stream(FILE *f, int level, unsigned flags)
                Lines of "[time ][thread ]name: level: message[ (file:line)]".
                `flags`: PF_LOG_TIME (UTC, to the millisecond),
                PF_LOG_THREAD, PF_LOG_LOCATION, PF_LOG_COLOR (colour the
                level where pf_term_colors says the stream takes it).
                `f` stays open; it is flushed after each line.
        int pf_log_to_file(const char *path, int level, unsigned flags)
                Appends lines, as pf_log_to_stream, to the file `path`
                (UTF-8; created if missing, not inherited by children).
        int pf_log_reopen(void)
                Closes and opens again the files of pf_log_to_file, after
                a tool such as logrotate moved them (call it on SIGHUP):
                0, or the error of the first that failed.
        int pf_log_to_system(int level)
                Linux: the systemd journal, with the file, line, function
                and thread as fields, where it runs; otherwise syslog.
                Other POSIX systems: syslog. Windows: the Application
                event log, under the program's name (without a message
                file registered for it, the Event Viewer adds a note
                before the message).

    Sinks are called one message at a time, under a lock, so lines from
    different threads do not interleave. A message logged from inside a
    sink is dropped. Logging is not async-signal-safe: do not log from a
    signal handler.

    SPDX-FileCopyrightText: 2025-2026 Предраг Јовановић
    SPDX-License-Identifier: Apache-2.0
*/

#ifndef CPOLYFILL_LOG_H
#define CPOLYFILL_LOG_H

#include <cpolyfill/attribute.h>
#include <cpolyfill/platform.h>
#include <cpolyfill/time.h>

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#ifndef __cplusplus
    #include <stdbool.h>
#endif

#define PF_LOG_OFF 0
#define PF_LOG_CRIT 2
#define PF_LOG_ERR 3
#define PF_LOG_WARNING 4
#define PF_LOG_NOTICE 5
#define PF_LOG_INFO 6
#define PF_LOG_DEBUG 7
#define PF_LOG_TRACE 8

#define PF_LOG_MAX_SINKS 8

#define PF_LOG_TIME 0x1u
#define PF_LOG_THREAD 0x2u
#define PF_LOG_LOCATION 0x4u
#define PF_LOG_COLOR 0x8u

#ifndef PF_LOG_MIN_LEVEL
    #define PF_LOG_MIN_LEVEL PF_LOG_TRACE
#endif

PF_BEGIN_DECLS

typedef struct pf_log_record_t {
    int level;
    const char *message;
    size_t length;
    const char *file;
    int line;
    const char *func;
    struct timespec time;
    uint64_t thread;
} pf_log_record_t;

typedef void (*pf_log_sink_fn)(const pf_log_record_t *record, void *user);

PF_PRINTF(5, 6) PF_API void pf_logf(
    int level, const char *file, int line, const char *func, const char *fmt, ...
);
PF_PRINTF(5, 0) PF_API void pf_vlogf(
    int level,
    const char *file,
    int line,
    const char *func,
    const char *fmt,
    va_list ap
);
PF_API bool pf_log_enabled(int level);

PF_API void pf_log_set_level(int level);
PF_API int pf_log_level(void);
PF_API int pf_log_level_from_args(int verbosity, bool quiet);
PF_API void pf_log_set_name(const char *name);
PF_API const char *pf_log_name(void);
PF_API const char *pf_log_level_name(int level);

PF_API int pf_log_add_sink(pf_log_sink_fn fn, void *user, int level);
PF_API int pf_log_remove_sink(int id);
PF_API int pf_log_to_stream(FILE *f, int level, unsigned flags);
PF_API int pf_log_to_file(const char *path, int level, unsigned flags);
PF_API int pf_log_reopen(void);
PF_API int pf_log_to_system(int level);

PF_END_DECLS

#define pf_log(level, ...)                                             \
    ((level) <= PF_LOG_MIN_LEVEL                                       \
         ? pf_logf((level), __FILE__, __LINE__, __func__, __VA_ARGS__) \
         : (void)0)

#define pf_crit(...) pf_log(PF_LOG_CRIT, __VA_ARGS__)
#define pf_error(...) pf_log(PF_LOG_ERR, __VA_ARGS__)
#define pf_warning(...) pf_log(PF_LOG_WARNING, __VA_ARGS__)
#define pf_notice(...) pf_log(PF_LOG_NOTICE, __VA_ARGS__)
#define pf_info(...) pf_log(PF_LOG_INFO, __VA_ARGS__)
#define pf_debug(...) pf_log(PF_LOG_DEBUG, __VA_ARGS__)
#define pf_trace(...) pf_log(PF_LOG_TRACE, __VA_ARGS__)

#endif /* CPOLYFILL_LOG_H */
