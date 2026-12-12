/*
    SPDX-FileCopyrightText: 2025-2026 Предраг Јовановић
    SPDX-License-Identifier: Apache-2.0

    Logging: the threshold, the sinks, and the stream, file and system
    sinks.
*/

#include "internal.h"

#include <cpolyfill/atomic.h>
#include <cpolyfill/io.h>
#include <cpolyfill/log.h>
#include <cpolyfill/stdc.h>
#include <cpolyfill/term.h>
#include <cpolyfill/threads.h>
#include <cpolyfill/time.h>

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if PF_OS_WINDOWS
    #include <windows.h>
#else
    #include <syslog.h>
    #include <unistd.h>
#endif
#if PF_OS_LINUX
    #include <cpolyfill/socket.h>
    #define PF__JOURNAL_SOCKET "/run/systemd/journal/socket"
#endif

enum { PF__LS_FREE, PF__LS_CUSTOM, PF__LS_STREAM, PF__LS_FILE, PF__LS_SYSTEM };

typedef struct pf__lsink {
    int id; /* 0 while free */
    int kind;
    int level;
    unsigned flags;
    bool color;
    pf_log_sink_fn fn;
    void *user;
    FILE *f;    /* streams and files */
    char *path; /* files */
#if PF_OS_WINDOWS
    HANDLE source; /* the event source */
#elif PF_OS_LINUX
    pf_socket_t journal; /* PF_SOCKET_INVALID: syslog */
#endif
} pf__lsink;

static struct {
    pf_mtx_t mtx;
    pf__lsink sinks[PF_LOG_MAX_SINKS];
    int next_id;
    char name[64];
} pf__log;

static PF_ATOMIC(int) pf__log_level = PF_LOG_INFO;
static pf_once_flag pf__log_once = PF_ONCE_FLAG_INIT;
/* Set while this thread runs the sinks, to drop what they log. */
static PF_THREAD_LOCAL bool pf__log_busy;

static void pf__log_init(void) { pf_mtx_init(&pf__log.mtx, pf_mtx_plain); }

static void pf__log_lock(void) {
    pf_call_once(&pf__log_once, pf__log_init);
    pf_mtx_lock(&pf__log.mtx);
}

static void pf__log_unlock(void) { pf_mtx_unlock(&pf__log.mtx); }

/* ---- Configuration ----------------------------------------------------- */

PF_API void pf_log_set_level(int level) {
    PF_ATOMIC_STORE(&pf__log_level, level);
}

PF_API int pf_log_level(void) { return PF_ATOMIC_LOAD(&pf__log_level); }

PF_API bool pf_log_enabled(int level) {
    return level > PF_LOG_OFF
        && level
        <= PF_ATOMIC_LOAD_EXPLICIT(&pf__log_level, PF_MEMORY_ORDER_RELAXED);
}

PF_API int pf_log_level_from_args(int verbosity, bool quiet) {
    if (quiet)
        return PF_LOG_ERR;
    if (verbosity <= 0)
        return PF_LOG_INFO;
    return verbosity == 1 ? PF_LOG_DEBUG : PF_LOG_TRACE;
}

PF_API void pf_log_set_name(const char *name) {
    size_t n = name ? pf__utf8_truncate(name, sizeof(pf__log.name) - 1) : 0;
    pf__log_lock();
    memcpy(pf__log.name, name ? name : "", n);
    pf__log.name[n] = '\0';
    pf__log_unlock();
}

PF_API const char *pf_log_name(void) { return pf__log.name; }

PF_API const char *pf_log_level_name(int level) {
    static const char *const names[] = { "crit", "error", "warning", "notice",
                                         "info", "debug", "trace" };
    if (level < PF_LOG_CRIT || level > PF_LOG_TRACE)
        return NULL;
    return names[level - PF_LOG_CRIT];
}

/* ---- Streams and files ------------------------------------------------- */

static const char *pf__level_color(int level) {
    switch (level) {
    case PF_LOG_CRIT:
    case PF_LOG_ERR:
        return "\033[1;31m";
    case PF_LOG_WARNING:
        return "\033[1;33m";
    case PF_LOG_NOTICE:
        return "\033[1;36m";
    case PF_LOG_INFO:
        return "\033[32m";
    default:
        return "\033[2m";
    }
}

static void pf__write_line(pf__lsink *s, const pf_log_record_t *r) {
    FILE *f = s->f;
    if (!f)
        return;
    if (s->flags & PF_LOG_TIME) {
        struct tm tm;
        time_t t = (time_t)r->time.tv_sec;
        if (pf_gmtime_r(&t, &tm))
            fprintf(
                f,
                "%04d-%02d-%02dT%02d:%02d:%02d.%03ldZ ",
                tm.tm_year + 1900,
                tm.tm_mon + 1,
                tm.tm_mday,
                tm.tm_hour,
                tm.tm_min,
                tm.tm_sec,
                (long)(r->time.tv_nsec / 1000000)
            );
    }
    if (s->flags & PF_LOG_THREAD)
        fprintf(f, "[%llu] ", (unsigned long long)r->thread);
    if (pf__log.name[0])
        fprintf(f, "%s: ", pf__log.name);
    if (s->color)
        fprintf(
            f,
            "%s%s:\033[0m ",
            pf__level_color(r->level),
            pf_log_level_name(r->level)
        );
    else
        fprintf(f, "%s: ", pf_log_level_name(r->level));
    fwrite(r->message, 1, r->length, f);
    if ((s->flags & PF_LOG_LOCATION) && r->file)
        fprintf(f, " (%s:%d)", r->file, r->line);
    fputc('\n', f);
    fflush(f);
}

/* ---- The system's log -------------------------------------------------- */

static const char *pf__ident(void) {
    return pf__log.name[0] ? pf__log.name : "cpolyfill";
}

#if PF_OS_LINUX
/* Appends the journal field `key` with `n` bytes of `val` to `buf` (room
   checked by the caller): KEY=value, or the binary form for values with
   a newline. */
static size_t pf__jfield(
    char *buf, size_t at, const char *key, const char *val, size_t n
) {
    size_t k = strlen(key);
    memcpy(buf + at, key, k);
    at += k;
    if (memchr(val, '\n', n)) {
        uint64_t len = n;
        int i;
        buf[at++] = '\n';
        for (i = 0; i < 8; i++)
            buf[at++] = (char)(len >> (8 * i)); /* little-endian */
    } else {
        buf[at++] = '=';
    }
    memcpy(buf + at, val, n);
    at += n;
    buf[at++] = '\n';
    return at;
}

/* 0, or a PF_E* code to fall back to syslog. */
static int pf__journal_send(pf__lsink *s, const pf_log_record_t *r) {
    char num[32], *buf;
    const char *ident = pf__ident();
    size_t size, at = 0;
    pf_sockaddr_t addr;
    pf_ssize_t sent;

    size = r->length + strlen(ident) + (r->file ? strlen(r->file) : 0)
        + (r->func ? strlen(r->func) : 0) + 256;
    buf = (char *)malloc(size);
    if (!buf)
        return PF_ENOMEM;
    snprintf(num, sizeof(num), "%d", r->level > 7 ? 7 : r->level);
    at = pf__jfield(buf, at, "PRIORITY", num, strlen(num));
    at = pf__jfield(buf, at, "SYSLOG_IDENTIFIER", ident, strlen(ident));
    at = pf__jfield(buf, at, "MESSAGE", r->message, r->length);
    if (r->file) {
        at = pf__jfield(buf, at, "CODE_FILE", r->file, strlen(r->file));
        snprintf(num, sizeof(num), "%d", r->line);
        at = pf__jfield(buf, at, "CODE_LINE", num, strlen(num));
    }
    if (r->func)
        at = pf__jfield(buf, at, "CODE_FUNC", r->func, strlen(r->func));
    snprintf(num, sizeof(num), "%llu", (unsigned long long)r->thread);
    at = pf__jfield(buf, at, "TID", num, strlen(num));

    pf_sockaddr_unix(&addr, PF__JOURNAL_SOCKET);
    sent = pf_sendto(s->journal, buf, at, 0, &addr);
    free(buf);
    return sent < 0 ? (int)sent : PF_OK;
}
#endif

#if !PF_OS_WINDOWS
static int pf__syslog_priority(int level) {
    return level > LOG_DEBUG ? LOG_DEBUG : level;
}
#endif

static void pf__system_write(pf__lsink *s, const pf_log_record_t *r) {
#if PF_OS_WINDOWS
    pf__wstr w;
    const wchar_t *strs[1];
    WORD type = r->level <= PF_LOG_ERR ? EVENTLOG_ERROR_TYPE
        : r->level == PF_LOG_WARNING   ? EVENTLOG_WARNING_TYPE
                                       : EVENTLOG_INFORMATION_TYPE;
    if (!s->source || pf__wstr_from_utf8(&w, r->message))
        return;
    strs[0] = (const wchar_t *)w.ptr;
    ReportEventW(s->source, type, 0, 0, NULL, 1, 0, strs, NULL);
    pf__wstr_free(&w);
#else
    #if PF_OS_LINUX
    if (s->journal != PF_SOCKET_INVALID && pf__journal_send(s, r) == PF_OK)
        return;
    #endif
    syslog(pf__syslog_priority(r->level), "%s", r->message);
#endif
}

/* The identifier syslog keeps a pointer to. */
#if !PF_OS_WINDOWS
static char pf__syslog_ident[64];
#endif

static int pf__system_open(pf__lsink *s) {
#if PF_OS_WINDOWS
    pf__wstr w;
    int rc = pf__wstr_from_utf8(&w, pf__ident());
    if (rc)
        return rc;
    s->source = RegisterEventSourceW(NULL, (const wchar_t *)w.ptr);
    pf__wstr_free(&w);
    return s->source ? PF_OK : pf_error_last_win32();
#else
    #if PF_OS_LINUX
    s->journal = PF_SOCKET_INVALID;
    if (access(PF__JOURNAL_SOCKET, W_OK) == 0
        && pf_socket(&s->journal, AF_UNIX, SOCK_DGRAM, 0, 0) == PF_OK) {
        /* A message the journal cannot take in one datagram falls back to
           syslog; a larger send buffer makes that rare. */
        pf_socket_set_send_buffer(s->journal, 8 * 1024 * 1024);
    }
    #endif
    strcpy(pf__syslog_ident, pf__ident());
    openlog(pf__syslog_ident, LOG_PID, LOG_USER);
    return PF_OK;
#endif
}

static void pf__system_close(pf__lsink *s) {
#if PF_OS_WINDOWS
    if (s->source)
        DeregisterEventSource(s->source);
    s->source = NULL;
#else
    #if PF_OS_LINUX
    pf_socket_close(s->journal);
    s->journal = PF_SOCKET_INVALID;
    #endif
    closelog();
#endif
}

/* ---- Sinks ------------------------------------------------------------- */

static bool pf__level_ok(int level) {
    return level >= PF_LOG_OFF && level <= PF_LOG_TRACE;
}

/* Takes a free slot for `kind` (locked): the slot or NULL. */
static pf__lsink *pf__sink_new(int kind, int level) {
    size_t i;
    for (i = 0; i < PF_LOG_MAX_SINKS; i++) {
        pf__lsink *s = &pf__log.sinks[i];
        if (s->id)
            continue;
        memset(s, 0, sizeof(*s));
        if (pf__log.next_id <= 0)
            pf__log.next_id = 1;
        s->id = pf__log.next_id++;
        s->kind = kind;
        s->level = level;
        return s;
    }
    return NULL;
}

static void pf__sink_free(pf__lsink *s) {
    switch (s->kind) {
    case PF__LS_FILE:
        if (s->f)
            fclose(s->f);
        free(s->path);
        break;
    case PF__LS_SYSTEM:
        pf__system_close(s);
        break;
    default:
        break;
    }
    memset(s, 0, sizeof(*s));
}

static bool pf__stream_color(FILE *f, unsigned flags) {
    int fd;
    if (!(flags & PF_LOG_COLOR))
        return false;
    fd = pf_fileno(f);
    if (fd < 0 || pf_term_colors(fd) <= 0)
        return false;
    pf_term_enable_vt(fd);
    return true;
}

PF_API int pf_log_add_sink(pf_log_sink_fn fn, void *user, int level) {
    pf__lsink *s;
    int id;
    if (!fn || !pf__level_ok(level))
        return PF_EINVAL;
    pf__log_lock();
    s = pf__sink_new(PF__LS_CUSTOM, level);
    if (s) {
        s->fn = fn;
        s->user = user;
    }
    id = s ? s->id : PF_ENOSPC;
    pf__log_unlock();
    return id;
}

PF_API int pf_log_to_stream(FILE *f, int level, unsigned flags) {
    pf__lsink *s;
    bool color;
    int id;
    if (!f || !pf__level_ok(level))
        return PF_EINVAL;
    color = pf__stream_color(f, flags);
    pf__log_lock();
    s = pf__sink_new(PF__LS_STREAM, level);
    if (s) {
        s->f = f;
        s->flags = flags;
        s->color = color;
    }
    id = s ? s->id : PF_ENOSPC;
    pf__log_unlock();
    return id;
}

PF_API int pf_log_to_file(const char *path, int level, unsigned flags) {
    pf__lsink *s;
    FILE *f;
    char *copy;
    size_t n;
    int id;
    if (!path || !pf__level_ok(level))
        return PF_EINVAL;
    n = strlen(path) + 1;
    copy = (char *)malloc(n);
    if (!copy)
        return PF_ENOMEM;
    memcpy(copy, path, n);
    f = pf_fopen(path, "ae");
    if (!f) {
        int rc = pf_error_from_errno(errno);
        free(copy);
        return rc;
    }
    pf__log_lock();
    s = pf__sink_new(PF__LS_FILE, level);
    if (s) {
        s->f = f;
        s->path = copy;
        s->flags = flags & ~PF_LOG_COLOR;
    }
    id = s ? s->id : PF_ENOSPC;
    pf__log_unlock();
    if (!s) {
        fclose(f);
        free(copy);
    }
    return id;
}

PF_API int pf_log_to_system(int level) {
    pf__lsink *s;
    int rc;
    if (!pf__level_ok(level))
        return PF_EINVAL;
    pf__log_lock();
    s = pf__sink_new(PF__LS_SYSTEM, level);
    if (!s) {
        pf__log_unlock();
        return PF_ENOSPC;
    }
    rc = pf__system_open(s);
    if (rc) {
        memset(s, 0, sizeof(*s));
        pf__log_unlock();
        return rc;
    }
    rc = s->id;
    pf__log_unlock();
    return rc;
}

PF_API int pf_log_remove_sink(int id) {
    size_t i;
    int rc = PF_ENOENT;
    if (id <= 0)
        return PF_ENOENT;
    pf__log_lock();
    for (i = 0; i < PF_LOG_MAX_SINKS; i++) {
        if (pf__log.sinks[i].id == id) {
            pf__sink_free(&pf__log.sinks[i]);
            rc = PF_OK;
            break;
        }
    }
    pf__log_unlock();
    return rc;
}

PF_API int pf_log_reopen(void) {
    size_t i;
    int rc = PF_OK;
    pf__log_lock();
    for (i = 0; i < PF_LOG_MAX_SINKS; i++) {
        pf__lsink *s = &pf__log.sinks[i];
        if (!s->id || s->kind != PF__LS_FILE)
            continue;
        if (s->f)
            fclose(s->f);
        s->f = pf_fopen(s->path, "ae");
        if (!s->f && rc == PF_OK)
            rc = pf_error_from_errno(errno);
    }
    pf__log_unlock();
    return rc;
}

/* ---- Writing ----------------------------------------------------------- */

static void pf__dispatch(const pf_log_record_t *r) {
    size_t i;
    bool any = false;
    for (i = 0; i < PF_LOG_MAX_SINKS; i++) {
        pf__lsink *s = &pf__log.sinks[i];
        if (!s->id)
            continue;
        any = true;
        if (r->level > s->level)
            continue;
        switch (s->kind) {
        case PF__LS_CUSTOM:
            s->fn(r, s->user);
            break;
        case PF__LS_STREAM:
        case PF__LS_FILE:
            pf__write_line(s, r);
            break;
        case PF__LS_SYSTEM:
            pf__system_write(s, r);
            break;
        default:
            break;
        }
    }
    if (!any) {
        /* The default sink: stderr, coloured where it is a terminal. */
        static int color = -1;
        pf__lsink s;
        if (color < 0)
            color = pf__stream_color(stderr, PF_LOG_COLOR);
        memset(&s, 0, sizeof(s));
        s.f = stderr;
        s.color = color > 0;
        pf__write_line(&s, r);
    }
}

PF_API void pf_vlogf(
    int level,
    const char *file,
    int line,
    const char *func,
    const char *fmt,
    va_list ap
) {
    char small[1024], *msg = small;
    pf_log_record_t r;
    va_list copy;
    int n;

    if (!pf_log_enabled(level) || level > PF_LOG_TRACE || !fmt || pf__log_busy)
        return;

    va_copy(copy, ap);
    n = vsnprintf(small, sizeof(small), fmt, copy);
    va_end(copy);
    if (n < 0)
        return;
    if ((size_t)n >= sizeof(small)) {
        msg = (char *)malloc((size_t)n + 1);
        if (msg)
            vsnprintf(msg, (size_t)n + 1, fmt, ap);
        else
            msg = small, n = (int)sizeof(small) - 1; /* truncated */
    }
    if (n > 0 && msg[n - 1] == '\n')
        msg[--n] = '\0';

    memset(&r, 0, sizeof(r));
    r.level = level;
    r.message = msg;
    r.length = (size_t)n;
    r.file = file;
    r.line = file ? line : 0;
    r.func = func;
    pf_timespec_get(&r.time, PF_TIME_UTC);
    r.thread = pf_thrd_id();

    pf__log_lock();
    pf__log_busy = true;
    pf__dispatch(&r);
    pf__log_busy = false;
    pf__log_unlock();

    if (msg != small)
        free(msg);
}

PF_API void pf_logf(
    int level,
    const char *file,
    int line,
    const char *func,
    const char *fmt,
    ...
) {
    va_list ap;
    va_start(ap, fmt);
    pf_vlogf(level, file, line, func, fmt, ap);
    va_end(ap);
}
