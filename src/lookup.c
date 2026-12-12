/*
    SPDX-FileCopyrightText: 2025-2026 Предраг Јовановић
    SPDX-License-Identifier: Apache-2.0

    Name lookups on a pool of worker threads.

    Lookups wait in a queue; up to PF__LOOKUP_WORKERS threads take them
    one at a time and run the blocking resolver. One lock guards the queue
    and the state of every lookup. A lookup freed while it runs is marked
    abandoned, and its worker releases it when the system call returns.
    Without threads (or when none can be started), a lookup runs in
    pf_lookup_start itself.
*/

#include "internal.h"

#include <cpolyfill/lookup.h>
#include <cpolyfill/pipe.h>
#include <cpolyfill/socket.h>
#include <cpolyfill/threads.h>
#include <cpolyfill/time.h>

#include <stdlib.h>
#include <string.h>

#if PF_OS_WINDOWS
    #include <windows.h>
#else
    #include <unistd.h>
#endif

#if PF__HAVE_POLLER
    #include "poller_impl.h"
#endif

#ifndef NI_MAXHOST
    #define NI_MAXHOST 1025
#endif
#ifndef NI_MAXSERV
    #define NI_MAXSERV 32
#endif

#define PF__LOOKUP_WORKERS 4
#define PF__LOOKUP_IDLE_NS 5000000000LL

enum { PF__LQ_QUEUED, PF__LQ_RUNNING, PF__LQ_DONE };

struct pf_lookup_t {
    pf_lookup_t *next; /* in the queue */
    int state;
    bool reverse;
    bool abandoned; /* freed while running: the worker releases it */
    /* Forward. */
    char *host;
    char *service;
    int family;
    int type;
    unsigned flags;
    /* Reverse. */
    pf_sockaddr_t addr;
    int ni_flags;
    /* The result. */
    int rc;
    pf_sockaddr_t *addrs;
    int naddrs;
    char *name_host;
    char *name_serv;
    /* Done notification for a poller, made on demand: POSIX a pipe (read
       end `notify`, write end `notify_w`), Windows a manual-reset event;
       -1 if none. */
    intptr_t notify;
    int notify_w;
};

static struct {
    pf_mtx_t mtx;
    pf_cnd_t work; /* lookups were queued */
    pf_cnd_t done; /* a lookup is done */
    pf_lookup_t *head;
    pf_lookup_t *tail;
    int queued;
    int workers;
    int idle;
    bool paused; /* pf__lookup_pause: workers leave the queue alone */
} pf__pool;

static pf_once_flag pf__pool_once = PF_ONCE_FLAG_INIT;

static void pf__pool_init(void) {
    pf_mtx_init(&pf__pool.mtx, pf_mtx_plain);
    pf_cnd_init(&pf__pool.work);
    pf_cnd_init(&pf__pool.done);
}

static void pf__lock(void) {
    pf_call_once(&pf__pool_once, pf__pool_init);
    pf_mtx_lock(&pf__pool.mtx);
}

static void pf__unlock(void) { pf_mtx_unlock(&pf__pool.mtx); }

static char *pf__strdup_opt(const char *s, bool *fail) {
    char *copy;
    size_t n;
    if (!s)
        return NULL;
    n = strlen(s) + 1;
    copy = (char *)malloc(n);
    if (copy)
        memcpy(copy, s, n);
    else
        *fail = true;
    return copy;
}

static void pf__release(pf_lookup_t *l) {
    if (l->notify != -1) {
#if PF_OS_WINDOWS
        CloseHandle((HANDLE)l->notify);
#else
        close((int)l->notify);
        close(l->notify_w);
#endif
    }
    free(l->host);
    free(l->service);
    free(l->addrs);
    free(l->name_host);
    free(l->name_serv);
    free(l);
}

/* Runs the lookup (without the lock). */
static void pf__run(pf_lookup_t *l) {
    if (!l->reverse) {
        int n = pf__resolve_all(
            l->host, l->service, l->family, l->type, l->flags, &l->addrs
        );
        l->rc = n < 0 ? n : PF_OK;
        l->naddrs = n < 0 ? 0 : n;
    } else {
        char host[NI_MAXHOST], serv[NI_MAXSERV];
        bool fail = false;
        l->rc = pf_getnameinfo(
            &l->addr, host, sizeof(host), serv, sizeof(serv), l->ni_flags
        );
        if (l->rc == PF_OK) {
            l->name_host = pf__strdup_opt(host, &fail);
            l->name_serv = pf__strdup_opt(serv, &fail);
            if (fail)
                l->rc = PF_ENOMEM;
        }
    }
}

/* Marks `l` done and tells whoever waits (locked). */
static void pf__finish(pf_lookup_t *l) {
    l->state = PF__LQ_DONE;
    if (l->abandoned) {
        pf__release(l);
        return;
    }
    if (l->notify != -1) {
#if PF_OS_WINDOWS
        SetEvent((HANDLE)l->notify);
#else
        char c = 1;
        ssize_t w = write(l->notify_w, &c, 1);
        (void)w; /* the pipe is empty: it cannot fail */
#endif
    }
    pf_cnd_broadcast(&pf__pool.done);
}

static int pf__worker(void *arg) {
    (void)arg;
    pf_thrd_set_name("pf-lookup");
    pf__lock();
    for (;;) {
        pf_lookup_t *l;
        while (!pf__pool.head || pf__pool.paused) {
            struct timespec deadline;
            int rc;
            pf_deadline_ns(&deadline, PF__LOOKUP_IDLE_NS);
            pf__pool.idle++;
            rc = pf_cnd_timedwait(&pf__pool.work, &pf__pool.mtx, &deadline);
            pf__pool.idle--;
            if (!pf__pool.head && rc == pf_thrd_timedout) {
                pf__pool.workers--;
                pf__unlock();
                return 0;
            }
        }
        l = pf__pool.head;
        pf__pool.head = l->next;
        if (!pf__pool.head)
            pf__pool.tail = NULL;
        pf__pool.queued--;
        l->next = NULL;
        l->state = PF__LQ_RUNNING;
        pf__unlock();
        pf__run(l);
        pf__lock();
        pf__finish(l);
    }
}

/* Queues `l`, starting a worker if the idle ones do not cover the queue,
   or runs it here if no worker can run it. */
static void pf__submit(pf_lookup_t *l) {
    pf__lock();
    l->state = PF__LQ_QUEUED;
    if (pf__pool.tail)
        pf__pool.tail->next = l;
    else
        pf__pool.head = l;
    pf__pool.tail = l;
    pf__pool.queued++;
    if (pf__pool.queued > pf__pool.idle
        && pf__pool.workers < PF__LOOKUP_WORKERS) {
        pf_thrd_t t;
        if (pf_thrd_create(&t, pf__worker, NULL) == pf_thrd_success) {
            pf_thrd_detach(t);
            pf__pool.workers++;
        }
    }
    if (pf__pool.workers == 0) {
        /* No threads: take it back and run it now. */
        pf__pool.head = l->next;
        if (pf__pool.tail == l)
            pf__pool.tail = NULL;
        pf__pool.queued--;
        l->state = PF__LQ_RUNNING;
        pf__unlock();
        pf__run(l);
        pf__lock();
        pf__finish(l);
        pf__unlock();
        return;
    }
    pf_cnd_signal(&pf__pool.work);
    pf__unlock();
}

void pf__lookup_pause(bool paused) {
    pf__lock();
    pf__pool.paused = paused;
    if (!paused)
        pf_cnd_broadcast(&pf__pool.work);
    pf__unlock();
}

static pf_lookup_t *pf__new(void) {
    pf_lookup_t *l = (pf_lookup_t *)calloc(1, sizeof(*l));
    if (l) {
        l->notify = -1;
        l->notify_w = -1;
    }
    return l;
}

PF_API int pf_lookup_start(
    pf_lookup_t **out,
    const char *host,
    const char *service,
    int family,
    int type,
    unsigned flags
) {
    pf_lookup_t *l;
    bool fail = false;
    if (!out)
        return PF_EINVAL;
    *out = NULL;
    if (family != AF_UNSPEC && family != AF_INET && family != AF_INET6)
        return PF_EAFNOSUPPORT;
    l = pf__new();
    if (!l)
        return PF_ENOMEM;
    l->host = pf__strdup_opt(host, &fail);
    l->service = pf__strdup_opt(service, &fail);
    if (fail) {
        pf__release(l);
        return PF_ENOMEM;
    }
    l->family = family;
    l->type = type;
    l->flags = flags;
    pf__submit(l);
    *out = l;
    return PF_OK;
}

PF_API int pf_lookup_name_start(
    pf_lookup_t **out, const pf_sockaddr_t *a, int flags
) {
    pf_lookup_t *l;
    if (!out)
        return PF_EINVAL;
    *out = NULL;
    if (!a)
        return PF_EINVAL;
    l = pf__new();
    if (!l)
        return PF_ENOMEM;
    l->reverse = true;
    l->addr = *a;
    l->ni_flags = flags;
    pf__submit(l);
    *out = l;
    return PF_OK;
}

PF_API int pf_lookup_wait(pf_lookup_t *l, const struct timespec *deadline) {
    int rc = PF_OK;
    if (!l)
        return PF_EINVAL;
    pf__lock();
    while (l->state != PF__LQ_DONE) {
        if (!deadline) {
            pf_cnd_wait(&pf__pool.done, &pf__pool.mtx);
            continue;
        }
        if (pf_cnd_timedwait(&pf__pool.done, &pf__pool.mtx, deadline)
                == pf_thrd_timedout
            && l->state != PF__LQ_DONE) {
            rc = PF_ETIMEDOUT;
            break;
        }
    }
    pf__unlock();
    return rc;
}

PF_API bool pf_lookup_done(const pf_lookup_t *l) {
    bool done;
    if (!l)
        return false;
    pf__lock();
    done = l->state == PF__LQ_DONE;
    pf__unlock();
    return done;
}

/* The state check shared by the result functions (locked): 0 if the
   lookup has a result of the kind asked for. */
static int pf__check(const pf_lookup_t *l, bool reverse) {
    if (l->reverse != reverse)
        return PF_EINVAL;
    if (l->state != PF__LQ_DONE)
        return PF_EAGAIN;
    return l->rc;
}

PF_API int pf_lookup_result(pf_lookup_t *l, pf_sockaddr_t *out, size_t max) {
    int rc;
    if (!l || !out || max == 0)
        return PF_EINVAL;
    pf__lock();
    rc = pf__check(l, false);
    if (rc == PF_OK) {
        size_t n = (size_t)l->naddrs < max ? (size_t)l->naddrs : max;
        memcpy(out, l->addrs, n * sizeof(*out));
        rc = (int)n;
    }
    pf__unlock();
    return rc;
}

PF_API int pf_lookup_count(pf_lookup_t *l) {
    int rc;
    if (!l)
        return PF_EINVAL;
    pf__lock();
    rc = pf__check(l, false);
    if (rc == PF_OK)
        rc = l->naddrs;
    pf__unlock();
    return rc;
}

static int pf__copy_result(char *buf, size_t size, const char *name) {
    size_t n;
    if (!buf)
        return PF_OK;
    n = strlen(name);
    if (n >= size)
        return PF_ERANGE;
    memcpy(buf, name, n + 1);
    return PF_OK;
}

PF_API int pf_lookup_name(
    pf_lookup_t *l, char *host, size_t hostlen, char *serv, size_t servlen
) {
    int rc;
    if (!l)
        return PF_EINVAL;
    pf__lock();
    rc = pf__check(l, true);
    if (rc == PF_OK)
        rc = pf__copy_result(host, hostlen, l->name_host);
    if (rc == PF_OK)
        rc = pf__copy_result(serv, servlen, l->name_serv);
    pf__unlock();
    return rc;
}

PF_API void pf_lookup_free(pf_lookup_t *l) {
    if (!l)
        return;
    pf__lock();
    switch (l->state) {
    case PF__LQ_QUEUED: {
        pf_lookup_t **i = &pf__pool.head, *prev = NULL;
        while (*i != l) {
            prev = *i;
            i = &(*i)->next;
        }
        *i = l->next;
        if (pf__pool.tail == l)
            pf__pool.tail = prev;
        pf__pool.queued--;
        pf__release(l);
        break;
    }
    case PF__LQ_RUNNING:
        l->abandoned = true;
        break;
    default:
        pf__release(l);
        break;
    }
    pf__unlock();
}

/* Makes the notification object of `l` (locked). */
static int pf__notify_make(pf_lookup_t *l) {
    if (l->notify != -1)
        return PF_OK;
#if PF_OS_WINDOWS
    {
        HANDLE e = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (!e)
            return pf_error_last_win32();
        l->notify = (intptr_t)e;
    }
#else
    {
        int fds[2];
        int rc = pf_pipe(fds, PF_PIPE_NONBLOCK);
        if (rc)
            return rc;
        l->notify = fds[0];
        l->notify_w = fds[1];
    }
#endif
    return PF_OK;
}

PF_API int pf_poller_add_lookup(
    struct pf_poller_t *p, pf_lookup_t *l, void *data
) {
#if PF__HAVE_POLLER
    intptr_t h = -1;
    int rc = PF_OK;
    if (!p || !l)
        return PF_EINVAL;
    pf__lock();
    if (l->state != PF__LQ_DONE) {
        rc = pf__notify_make(l);
        h = l->notify;
    }
    pf__unlock();
    if (rc)
        return rc;
    /* Done meanwhile: the pipe or event says so too. */
    return pf__poller_add(p, PF__PK_LOOKUP, h, l, 0, data);
#else
    (void)p, (void)l, (void)data;
    return PF_ENOSYS;
#endif
}

PF_API int pf_resolve_until(
    const char *host,
    const char *service,
    int family,
    int type,
    unsigned flags,
    pf_sockaddr_t *out,
    size_t max,
    const struct timespec *deadline
) {
    pf_lookup_t *l;
    int rc;
    if (!out || max == 0)
        return PF_EINVAL;
    if (!deadline)
        return pf_resolve(host, service, family, type, flags, out, max);
    rc = pf_lookup_start(&l, host, service, family, type, flags);
    if (rc)
        return rc;
    rc = pf_lookup_wait(l, deadline);
    if (rc == PF_OK)
        rc = pf_lookup_result(l, out, max);
    pf_lookup_free(l);
    return rc;
}
