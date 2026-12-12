/*
    SPDX-FileCopyrightText: 2025-2026 Предраг Јовановић
    SPDX-License-Identifier: Apache-2.0
*/

/* Looks up several host names at once, with a time limit: lookups that
   do not block, the poller, and logging.

       resolve [-v] HOST...

   Each name is looked up on the resolver's worker threads; the poller
   reports each one as it finishes, and a timer ends the wait after two
   seconds. Results go to stdout, progress and errors to the log
   (stderr; -v adds debug messages).
*/

#include <cpolyfill/errno.h>
#include <cpolyfill/log.h>
#include <cpolyfill/lookup.h>
#include <cpolyfill/poller.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TIMEOUT_NS 2000000000LL

typedef struct query {
    const char *host;
    pf_lookup_t *lookup;
    int id; /* the poller registration, 0 once reported */
} query_t;

static char timer_tag;

static void report(query_t *q) {
    pf_sockaddr_t addrs[16];
    int i, n = pf_lookup_result(q->lookup, addrs, 16);
    if (n < 0) {
        /* PF_ENOENT is "no such name" here, not a missing file. */
        pf_error(
            "%s: %s", q->host, n == PF_ENOENT ? "unknown host" : pf_strerror(n)
        );
        return;
    }
    for (i = 0; i < n; i++) {
        char text[128];
        pf_sockaddr_format(&addrs[i], text, sizeof(text));
        printf("%s\t%s\n", q->host, text);
    }
    pf_debug("%s: %d address(es)", q->host, n);
}

int main(int argc, char **argv) {
    int first = 1, pending = 0, status = 0, i;
    query_t *queries;
    pf_poller_t p;

    pf_log_set_name("resolve");
    if (argc > 1 && strcmp(argv[1], "-v") == 0) {
        pf_log_set_level(PF_LOG_DEBUG);
        first = 2;
    }
    if (first >= argc) {
        fprintf(stderr, "usage: resolve [-v] HOST...\n");
        return 2;
    }
    queries = (query_t *)calloc((size_t)(argc - first), sizeof(*queries));
    if (!queries || pf_poller_init(&p, NULL) < 0) {
        pf_crit("out of memory");
        return 1;
    }

    for (i = first; i < argc; i++) {
        query_t *q = &queries[i - first];
        int rc;
        q->host = argv[i];
        rc = pf_lookup_start(
            &q->lookup, q->host, NULL, AF_UNSPEC, SOCK_STREAM, 0
        );
        if (rc == 0)
            rc = q->id = pf_poller_add_lookup(&p, q->lookup, q);
        if (rc < 0) {
            pf_error("%s: %s", q->host, pf_strerror(rc));
            status = 1;
            q->id = 0;
            continue;
        }
        pending++;
        pf_debug("%s: started", q->host);
    }
    pf_poller_add_timer(&p, TIMEOUT_NS, 0, &timer_tag);

    while (pending > 0) {
        pf_poll_event_t ev[16];
        int n = pf_poller_wait_ns(&p, ev, 16, -1), k;
        if (n < 0) {
            pf_error("wait: %s", pf_strerror(n));
            status = 1;
            break;
        }
        for (k = 0; k < n; k++) {
            query_t *q = (query_t *)ev[k].data;
            if (ev[k].data == &timer_tag) {
                pending = 0; /* the time is up */
                break;
            }
            pf_poller_remove(&p, q->id);
            q->id = 0;
            pending--;
            report(q);
        }
        fflush(stdout);
    }

    for (i = 0; i < argc - first; i++) {
        query_t *q = &queries[i];
        if (q->id) {
            pf_warning("%s: no answer in time", q->host);
            pf_poller_remove(&p, q->id); /* before freeing the lookup */
            status = 1;
        } else if (q->lookup && pf_lookup_count(q->lookup) < 0) {
            status = 1; /* failed, and reported */
        }
        pf_lookup_free(q->lookup); /* cancels the ones still running */
    }
    pf_poller_free(&p);
    free(queries);
    return status;
}
