/*
    SPDX-FileCopyrightText: 2025-2026 Предраг Јовановић
    SPDX-License-Identifier: Apache-2.0
*/

/* A TCP echo server on one thread: sockets, the poller and shutting down
   cleanly on Ctrl+C or SIGTERM.

       echo_server [PORT]          (default 7777, on the loopback address)

   Try it with `nc 127.0.0.1 7777`.

   For brevity, connections are blocking and each event reads once and
   writes back what it read; the poller is level-triggered, so unread data
   is reported again. A real server would use non-blocking connections
   and keep what it could not send yet.
*/

#include <cpolyfill/errno.h>
#include <cpolyfill/poller.h>
#include <cpolyfill/signal.h>
#include <cpolyfill/socket.h>

#include <stdio.h>
#include <stdlib.h>

typedef struct client {
    struct client *next;
    pf_socket_t s;
    int id; /* the poller registration */
} client_t;

/* Markers for the registrations that are not clients. */
static char listener_tag, shutdown_tag;

static client_t *clients;

static int fail(const char *what, int err) {
    fprintf(stderr, "echo_server: %s: %s\n", what, pf_strerror(err));
    return 1;
}

static void drop(pf_poller_t *p, client_t *c) {
    client_t **i = &clients;
    while (*i != c)
        i = &(*i)->next;
    *i = c->next;
    pf_poller_remove(p, c->id); /* before closing the socket */
    pf_socket_close(c->s);
    free(c);
}

static void accept_all(pf_poller_t *p, pf_socket_t listener) {
    for (;;) {
        pf_socket_t s;
        pf_sockaddr_t peer;
        char name[64];
        client_t *c;
        int rc = pf_accept(listener, &s, &peer, 0);
        if (rc == PF_EAGAIN)
            return; /* none left: the listener is non-blocking */
        if (rc < 0) {
            fail("accept", rc);
            return;
        }
        c = (client_t *)malloc(sizeof *c);
        if (!c) {
            pf_socket_close(s);
            continue;
        }
        c->s = s;
        c->id = pf_poller_add_socket(p, s, PF_POLL_IN, c);
        if (c->id < 0) {
            fail("poller", c->id);
            pf_socket_close(s);
            free(c);
            continue;
        }
        c->next = clients;
        clients = c;
        if (pf_sockaddr_format(&peer, name, sizeof name) >= 0)
            printf("connected: %s\n", name);
    }
}

static void echo(pf_poller_t *p, client_t *c) {
    char buf[4096];
    pf_ssize_t n = pf_recv(c->s, buf, sizeof buf, 0);
    if (n > 0 && pf_send(c->s, buf, (size_t)n, 0) == n)
        return;
    /* 0: the peer closed the connection; < 0: an error. */
    drop(p, c);
}

int main(int argc, char **argv) {
    unsigned port = argc > 1 ? (unsigned)strtoul(argv[1], NULL, 10) : 7777;
    pf_socket_t listener;
    pf_sockaddr_t addr;
    pf_poller_t p;
    pf_poll_event_t ev[64];
    char name[64];
    int rc;

    if ((rc = pf_shutdown_init(PF_SHUTDOWN_FORCE_SECOND)) < 0)
        return fail("signals", rc);

    if ((rc = pf_socket(&listener, AF_INET, SOCK_STREAM, 0, PF_SOCK_NONBLOCK))
        < 0)
        return fail("socket", rc);
    pf_socket_set_reuseaddr(listener, true);
    pf_sockaddr_loopback(&addr, AF_INET, port);
    if ((rc = pf_bind(listener, &addr)) < 0
        || (rc = pf_listen(listener, 0)) < 0)
        return fail("listen", rc);
    pf_getsockname(listener, &addr);
    pf_sockaddr_format(&addr, name, sizeof name);
    printf("listening on %s, Ctrl+C to stop\n", name);
    fflush(stdout);

    if ((rc = pf_poller_init(&p, NULL)) < 0)
        return fail("poller", rc);
    pf_poller_add_socket(&p, listener, PF_POLL_IN, &listener_tag);
    pf_poller_add_shutdown(&p, &shutdown_tag);

    for (;;) {
        int i, n = pf_poller_wait_ns(&p, ev, 64, -1);
        if (n < 0) {
            fail("wait", n);
            break;
        }
        for (i = 0; i < n; i++) {
            if (ev[i].data == &shutdown_tag)
                goto done;
            if (ev[i].data == &listener_tag)
                accept_all(&p, listener);
            else
                echo(&p, (client_t *)ev[i].data);
        }
        fflush(stdout);
    }

done:
    printf("shutting down\n");
    while (clients)
        drop(&p, clients);
    pf_poller_free(&p);
    pf_socket_close(listener);
    pf_shutdown_done();
    return 0;
}
