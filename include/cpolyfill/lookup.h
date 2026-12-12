/** cpolyfill - Filling the gaps between C standards and compilers

    Name lookups that do not block: the system's resolver (as pf_resolve
    and pf_getnameinfo in <cpolyfill/socket.h>, with the hosts file, NSS
    and the rest) runs on a small pool of worker threads, and the program
    waits for the result with a deadline, polls it, or drops it.

        pf_lookup_t *l;
        pf_sockaddr_t addrs[8];
        struct timespec deadline;
        int n;
        pf_lookup_start(&l, "example.org", "443", AF_UNSPEC, SOCK_STREAM,
                        0);
        pf_deadline_ns(&deadline, 2000000000);     // two seconds
        if (pf_lookup_wait(l, &deadline) == 0)
            n = pf_lookup_result(l, addrs, 8);     // count or PF_E* code
        pf_lookup_free(l);                         // cancels if running

    Starting (0 or a PF_E* code; `*l` is set on success):

        int pf_lookup_start(pf_lookup_t **l, const char *host,
                            const char *service, int family, int type,
                            unsigned flags)
                The addresses of `host`, as pf_resolve: family AF_UNSPEC,
                AF_INET or AF_INET6; type SOCK_STREAM, SOCK_DGRAM or 0;
                flags PF_RESOLVE_PASSIVE, PF_RESOLVE_NUMERIC.
        int pf_lookup_name_start(pf_lookup_t **l, const pf_sockaddr_t *a,
                                 int flags)
                The host and service names of `a`, as pf_getnameinfo
                (`flags` are the system's NI_*).

    Results:

        int pf_lookup_wait(pf_lookup_t *l, const struct timespec *deadline)
                Blocks until the lookup is done: 0, or PF_ETIMEDOUT once
                the absolute UTC `deadline` (NULL: none) passes.
        bool pf_lookup_done(const pf_lookup_t *l)
        int pf_lookup_result(pf_lookup_t *l, pf_sockaddr_t *out, size_t max)
                The addresses into `out[0..max)`: how many (at least 1),
                PF_EAGAIN while the lookup runs, or its error (PF_ENOENT:
                no such host, PF_EAGAIN... as pf_resolve). PF_EINVAL for
                a reverse lookup.
        int pf_lookup_count(pf_lookup_t *l)
                How many addresses were found (a size for `out`), or as
                pf_lookup_result.
        int pf_lookup_name(pf_lookup_t *l, char *host, size_t hostlen,
                           char *serv, size_t servlen)
                The names of a reverse lookup (either buffer may be NULL):
                0, PF_EAGAIN while it runs, PF_ERANGE if a buffer is too
                small, or the lookup's error. PF_EINVAL for a forward one.
        void pf_lookup_free(pf_lookup_t *l)
                Releases the lookup, and cancels it if it is still queued
                or running. Never waits: a running system call finishes on
                its worker, and its result is dropped. Remove the lookup
                from a poller first.

        int pf_poller_add_lookup(pf_poller_t *p, pf_lookup_t *l,
                                 void *data)
                Registers the lookup with a poller (<cpolyfill/poller.h>,
                option `poller`): PF_POLL_FIRED once, when it is done (at
                the next wait if it already is). A lookup can be
                registered with one poller at a time.

    The pool has at most 4 threads; they start when lookups are waiting
    and end after a few idle seconds. Where threads are not available
    (the `threads` option), pf_lookup_start resolves before it returns.

    `pf_resolve_until` (<cpolyfill/socket.h>) is pf_resolve with a
    deadline, built on this.

    SPDX-FileCopyrightText: 2025-2026 Предраг Јовановић
    SPDX-License-Identifier: Apache-2.0
*/

#ifndef CPOLYFILL_LOOKUP_H
#define CPOLYFILL_LOOKUP_H

#include <cpolyfill/platform.h>
#include <cpolyfill/socket.h>
#include <cpolyfill/time.h>

#include <stddef.h>
#ifndef __cplusplus
    #include <stdbool.h>
#endif

PF_BEGIN_DECLS

typedef struct pf_lookup_t pf_lookup_t;
struct pf_poller_t;

PF_API int pf_lookup_start(
    pf_lookup_t **l,
    const char *host,
    const char *service,
    int family,
    int type,
    unsigned flags
);
PF_API int pf_lookup_name_start(
    pf_lookup_t **l, const pf_sockaddr_t *a, int flags
);
PF_API int pf_lookup_wait(pf_lookup_t *l, const struct timespec *deadline);
PF_API bool pf_lookup_done(const pf_lookup_t *l);
PF_API int pf_lookup_result(pf_lookup_t *l, pf_sockaddr_t *out, size_t max);
PF_API int pf_lookup_count(pf_lookup_t *l);
PF_API int pf_lookup_name(
    pf_lookup_t *l, char *host, size_t hostlen, char *serv, size_t servlen
);
PF_API void pf_lookup_free(pf_lookup_t *l);

PF_API int pf_poller_add_lookup(
    struct pf_poller_t *p, pf_lookup_t *l, void *data
);

PF_END_DECLS

#endif /* CPOLYFILL_LOOKUP_H */
