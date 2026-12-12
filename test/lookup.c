/*
    SPDX-FileCopyrightText: 2025-2026 Предраг Јовановић
    SPDX-License-Identifier: Apache-2.0
*/

/* <cpolyfill/lookup.h> and pf_resolve_until. Only numeric addresses and
   "localhost" are looked up, so the tests need no network. The workers
   are paused (pf__lookup_pause) where a test needs a lookup that is not
   done yet. */

#include "../src/internal.h"

#if PF_TEST_POLLER
    #include "../src/poller_impl.h"
    #include <cpolyfill/poller.h>
#endif

#include <cpolyfill/errno.h>
#include <cpolyfill/lookup.h>
#include <cpolyfill/socket.h>
#include <cpolyfill/threads.h>
#include <cpolyfill/time.h>

#include <string.h>

#include "check.h"

#define MS 1000000LL

static const char *format(const pf_sockaddr_t *a) {
    static char buf[128];
    PF_ASSERT_ALWAYS(pf_sockaddr_format(a, buf, sizeof(buf)) > 0);
    return buf;
}

static int test_numeric(int seed, int i) {
    pf_lookup_t *l;
    pf_sockaddr_t out[4];
    (void)seed, (void)i;

    PF_ASSERT_ALWAYS_EQ(
        pf_lookup_start(
            &l, "127.0.0.1", "80", AF_INET, SOCK_STREAM, PF_RESOLVE_NUMERIC
        ),
        0
    );
    PF_ASSERT_ALWAYS_EQ(pf_lookup_wait(l, NULL), 0);
    PF_ASSERT_ALWAYS(pf_lookup_done(l));
    PF_ASSERT_ALWAYS_EQ(pf_lookup_count(l), 1);
    PF_ASSERT_ALWAYS_EQ(pf_lookup_result(l, out, 4), 1);
    PF_ASSERT_ALWAYS_STR_EQ(format(&out[0]), "127.0.0.1:80");
    /* Waiting again, with a deadline that passed, is fine once done. */
    {
        struct timespec past = { 0, 0 };
        PF_ASSERT_ALWAYS_EQ(pf_lookup_wait(l, &past), 0);
    }
    PF_ASSERT_ALWAYS_EQ(pf_lookup_result(l, out, 0), PF_EINVAL);
    PF_ASSERT_ALWAYS_EQ(pf_lookup_name(l, NULL, 0, NULL, 0), PF_EINVAL);
    pf_lookup_free(l);

    PF_ASSERT_ALWAYS_EQ(
        pf_lookup_start(&l, "::1", "443", AF_INET6, SOCK_STREAM, 0), 0
    );
    PF_ASSERT_ALWAYS_EQ(pf_lookup_wait(l, NULL), 0);
    PF_ASSERT_ALWAYS_EQ(pf_lookup_result(l, out, 4), 1);
    PF_ASSERT_ALWAYS_STR_EQ(format(&out[0]), "[::1]:443");
    pf_lookup_free(l);
    return 0;
}

/* The lookup gives what pf_resolve gives. */
static int test_same_as_resolve(int seed, int i) {
    static const struct {
        const char *host;
        const char *service;
        int family;
        int type;
        unsigned flags;
    } cases[] = {
        { "localhost", "80", AF_UNSPEC, SOCK_STREAM, 0 },
        { "localhost", NULL, AF_INET, 0, 0 },
        { NULL, "8080", AF_UNSPEC, SOCK_STREAM, PF_RESOLVE_PASSIVE },
        { "not an address", "80", AF_UNSPEC, 0, PF_RESOLVE_NUMERIC },
        { "127.0.0.1", "no-such-service-name", AF_INET, SOCK_STREAM, 0 },
    };
    size_t k;
    (void)seed, (void)i;
    for (k = 0; k < sizeof(cases) / sizeof(cases[0]); k++) {
        pf_sockaddr_t a[16], b[16];
        pf_lookup_t *l;
        int n, m, j;
        n = pf_resolve(
            cases[k].host,
            cases[k].service,
            cases[k].family,
            cases[k].type,
            cases[k].flags,
            a,
            16
        );
        PF_ASSERT_ALWAYS_EQ(
            pf_lookup_start(
                &l,
                cases[k].host,
                cases[k].service,
                cases[k].family,
                cases[k].type,
                cases[k].flags
            ),
            0
        );
        PF_ASSERT_ALWAYS_EQ(pf_lookup_wait(l, NULL), 0);
        m = pf_lookup_result(l, b, 16);
        PF_ASSERT_ALWAYS_EQ(m, n);
        PF_ASSERT_ALWAYS_EQ(pf_lookup_count(l), n);
        for (j = 0; j < n; j++)
            PF_ASSERT_ALWAYS(pf_sockaddr_equal(&a[j], &b[j]));
        pf_lookup_free(l);
    }
    return 0;
}

static int test_reverse(int seed, int i) {
    pf_lookup_t *l;
    pf_sockaddr_t a, out[1];
    char host[64], serv[16], tiny[4];
    (void)seed, (void)i;

    PF_ASSERT_ALWAYS_EQ(pf_sockaddr_ip(&a, "127.0.0.1", 8080), 0);
    PF_ASSERT_ALWAYS_EQ(
        pf_lookup_name_start(&l, &a, NI_NUMERICHOST | NI_NUMERICSERV), 0
    );
    PF_ASSERT_ALWAYS_EQ(pf_lookup_wait(l, NULL), 0);
    PF_ASSERT_ALWAYS_EQ(
        pf_lookup_name(l, host, sizeof(host), serv, sizeof(serv)), 0
    );
    PF_ASSERT_ALWAYS_STR_EQ(host, "127.0.0.1");
    PF_ASSERT_ALWAYS_STR_EQ(serv, "8080");
    PF_ASSERT_ALWAYS_EQ(pf_lookup_name(l, NULL, 0, serv, sizeof(serv)), 0);
    PF_ASSERT_ALWAYS_EQ(
        pf_lookup_name(l, tiny, sizeof(tiny), NULL, 0), PF_ERANGE
    );
    PF_ASSERT_ALWAYS_EQ(pf_lookup_result(l, out, 1), PF_EINVAL);
    PF_ASSERT_ALWAYS_EQ(pf_lookup_count(l), PF_EINVAL);
    pf_lookup_free(l);
    return 0;
}

static int test_args(int seed, int i) {
    pf_lookup_t *l = (pf_lookup_t *)&l;
    pf_sockaddr_t out[1];
    (void)seed, (void)i;
    PF_ASSERT_ALWAYS_EQ(
        pf_lookup_start(NULL, "localhost", NULL, AF_UNSPEC, 0, 0), PF_EINVAL
    );
    PF_ASSERT_ALWAYS_EQ(
        pf_lookup_start(&l, "localhost", NULL, AF_UNIX, 0, 0), PF_EAFNOSUPPORT
    );
    PF_ASSERT_ALWAYS_NULL(l);
    PF_ASSERT_ALWAYS_EQ(pf_lookup_name_start(&l, NULL, 0), PF_EINVAL);
    PF_ASSERT_ALWAYS_EQ(pf_lookup_wait(NULL, NULL), PF_EINVAL);
    PF_ASSERT_ALWAYS_EQ(pf_lookup_result(NULL, out, 1), PF_EINVAL);
    PF_ASSERT_ALWAYS(!pf_lookup_done(NULL));
    pf_lookup_free(NULL);
    PF_ASSERT_ALWAYS_EQ(
        pf_resolve_until("localhost", NULL, AF_UNSPEC, 0, 0, NULL, 1, NULL),
        PF_EINVAL
    );
    return 0;
}

/* While the workers are paused, lookups stay queued. */
static int test_pending(int seed, int i) {
    pf_lookup_t *l, *dropped;
    pf_sockaddr_t out[2];
    struct timespec deadline;
    (void)seed, (void)i;
    if (!PF_HAS_THREADS)
        return SKIP("lookups run at once without threads");

    pf__lookup_pause(true);
    PF_ASSERT_ALWAYS_EQ(
        pf_lookup_start(&l, "127.0.0.1", "1", AF_INET, 0, PF_RESOLVE_NUMERIC), 0
    );
    PF_ASSERT_ALWAYS_EQ(
        pf_lookup_start(&dropped, "::1", "1", AF_INET6, 0, 0), 0
    );
    PF_ASSERT_ALWAYS(!pf_lookup_done(l));
    PF_ASSERT_ALWAYS_EQ(pf_lookup_result(l, out, 2), PF_EAGAIN);
    PF_ASSERT_ALWAYS_EQ(pf_lookup_count(l), PF_EAGAIN);
    PF_ASSERT_ALWAYS_EQ(pf_deadline_ns(&deadline, 30 * MS), 0);
    PF_ASSERT_ALWAYS_EQ(pf_lookup_wait(l, &deadline), PF_ETIMEDOUT);
    PF_ASSERT_ALWAYS_EQ(pf_deadline_ns(&deadline, 30 * MS), 0);
    PF_ASSERT_ALWAYS_EQ(
        pf_resolve_until(
            "127.0.0.1", "1", AF_INET, 0, PF_RESOLVE_NUMERIC, out, 2, &deadline
        ),
        PF_ETIMEDOUT
    );
    /* Cancelled while queued. */
    pf_lookup_free(dropped);

    pf__lookup_pause(false);
    PF_ASSERT_ALWAYS_EQ(pf_deadline_ns(&deadline, 5000 * MS), 0);
    PF_ASSERT_ALWAYS_EQ(pf_lookup_wait(l, &deadline), 0);
    PF_ASSERT_ALWAYS_EQ(pf_lookup_result(l, out, 2), 1);
    pf_lookup_free(l);

    PF_ASSERT_ALWAYS_EQ(pf_deadline_ns(&deadline, 5000 * MS), 0);
    PF_ASSERT_ALWAYS_EQ(
        pf_resolve_until(
            "127.0.0.1", "1", AF_INET, 0, PF_RESOLVE_NUMERIC, out, 2, &deadline
        ),
        1
    );
    return 0;
}

/* Many lookups at once, some freed before they are done (queued,
   running or finished, whichever they reached). */
static int test_many(int seed, int i) {
    enum { N = 64 };
    pf_lookup_t *l[N];
    pf_sockaddr_t out[4];
    int k;
    (void)seed, (void)i;
    for (k = 0; k < N; k++) {
        const char *host = k % 2 ? "localhost" : "127.0.0.1";
        PF_ASSERT_ALWAYS_EQ(
            pf_lookup_start(&l[k], host, "80", AF_UNSPEC, SOCK_STREAM, 0), 0
        );
        if (k % 3 == 0) {
            pf_lookup_free(l[k]);
            l[k] = NULL;
        }
    }
    for (k = 0; k < N; k++) {
        if (!l[k])
            continue;
        PF_ASSERT_ALWAYS_EQ(pf_lookup_wait(l[k], NULL), 0);
        PF_ASSERT_ALWAYS(pf_lookup_result(l[k], out, 4) >= 1);
        pf_lookup_free(l[k]);
    }
    return 0;
}

#if PF_TEST_POLLER
/* Waits up to `ms` for an event of `id`: its events, 0 if none came. */
static unsigned wait_for(pf_poller_t *p, int id, int64_t ms) {
    int64_t end = (int64_t)pf_time_ns() + ms * MS;
    for (;;) {
        pf_poll_event_t ev[8];
        int64_t left = end - (int64_t)pf_time_ns();
        int n, k;
        if (left < 0)
            left = 0;
        n = pf_poller_wait_ns(p, ev, 8, left);
        PF_ASSERT_ALWAYS(n >= 0);
        for (k = 0; k < n; k++)
            if (ev[k].id == id)
                return ev[k].events;
        if (left == 0)
            return 0;
    }
}

static void poller_body(pf_poller_t *p) {
    pf_lookup_t *l;
    int id, tag;

    /* Done while registered. */
    pf__lookup_pause(PF_HAS_THREADS);
    PF_ASSERT_ALWAYS_EQ(
        pf_lookup_start(&l, "127.0.0.1", "1", AF_INET, 0, PF_RESOLVE_NUMERIC), 0
    );
    id = pf_poller_add_lookup(p, l, &tag);
    PF_ASSERT_ALWAYS(id > 0);
    if (PF_HAS_THREADS) {
        PF_ASSERT_ALWAYS_EQ(wait_for(p, id, 30), 0);
        pf__lookup_pause(false);
    }
    PF_ASSERT_ALWAYS_EQ(wait_for(p, id, 5000), PF_POLL_FIRED);
    PF_ASSERT_ALWAYS(pf_lookup_done(l));
    PF_ASSERT_ALWAYS_EQ(wait_for(p, id, 30), 0); /* once */
    PF_ASSERT_ALWAYS_EQ(pf_poller_remove(p, id), 0);

    /* Done before it was registered: reported at once. */
    id = pf_poller_add_lookup(p, l, NULL);
    PF_ASSERT_ALWAYS(id > 0);
    PF_ASSERT_ALWAYS_EQ(wait_for(p, id, 1000), PF_POLL_FIRED);
    PF_ASSERT_ALWAYS_EQ(wait_for(p, id, 30), 0);
    PF_ASSERT_ALWAYS_EQ(pf_poller_remove(p, id), 0);
    pf_lookup_free(l);
}

static int test_poller(int seed, int i) {
    int be;
    (void)seed, (void)i;
    for (be = PF__POLLER_DEFAULT; be <= PF__POLLER_POLL; be++) {
        pf_poller_t p;
        int rc = pf__poller_init_with(&p, NULL, be);
        if (rc == PF_ENOSYS)
            continue;
        PF_ASSERT_ALWAYS_EQ(rc, 0);
        poller_body(&p);
        PF_ASSERT_ALWAYS_EQ(pf_poller_free(&p), 0);
    }
    PF_ASSERT_ALWAYS_EQ(pf_poller_add_lookup(NULL, NULL, NULL), PF_EINVAL);
    return 0;
}
#endif

pf_test_t suite_lookup[] = {
    { test_numeric, "numeric" },
    { test_same_as_resolve, "same_as_resolve" },
    { test_reverse, "reverse" },
    { test_args, "args" },
    { test_pending, "pending" },
    { test_many, "many" },
#if PF_TEST_POLLER
    { test_poller, "poller" },
#endif
    { 0 },
};
