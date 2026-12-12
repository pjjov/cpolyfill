/*
    SPDX-FileCopyrightText: 2025-2026 Предраг Јовановић
    SPDX-License-Identifier: Apache-2.0
*/

/* Prints the changes to files and directories until Ctrl+C: command line
   parsing, file watching and shutting down cleanly.

       watch_dir [-r | --recursive] PATH...
*/

#include <cpolyfill/argparse.h>
#include <cpolyfill/errno.h>
#include <cpolyfill/signal.h>
#include <cpolyfill/watch.h>

#include <stdio.h>

typedef struct options {
    bool recursive;
} options_t;

static int on_arg(pf_argparser_t *p, void *user) {
    options_t *o = (options_t *)user;
    if (pf_option_common(p, PF_COMMON_HELP))
        return 0;
    if (pf_option_bool(p, "recursive", 'r', &o->recursive))
        return 0;
    return 0; /* a parameter: collected in p->paramv */
}

static const char *kind_name(int kind) {
    switch (kind) {
    case PF_WATCH_CREATED:
        return "created";
    case PF_WATCH_REMOVED:
        return "removed";
    case PF_WATCH_MODIFIED:
        return "modified";
    case PF_WATCH_RENAMED:
        return "renamed";
    case PF_WATCH_OVERFLOW:
        return "overflow";
    case PF_WATCH_GONE:
        return "gone";
    default:
        return "?";
    }
}

int main(int argc, char **argv) {
    options_t opts = { false };
    pf_argparser_t args;
    pf_watcher_t w;
    pf_watch_event_t ev[32];
    int i, rc, watched = 0, status = 0;

    if ((rc = pf_argparser_init(&args, argc, argv)) < 0)
        return 1;
    args.err_prefix = "watch_dir: ";
    rc = pf_argparser_run(&args, on_arg, &opts);
    if (args.help) {
        fprintf(args.out, "usage: watch_dir [OPTION]... PATH...\n\n");
        fprintf(args.out, "  -r, --recursive    watch whole trees\n");
        pf_argparser_help_options(&args, PF_COMMON_HELP);
        pf_argparser_free(&args);
        return 0;
    }
    if (rc < 0 || args.paramc == 0) {
        if (rc >= 0)
            fprintf(stderr, "watch_dir: no path to watch\n");
        pf_argparser_free(&args);
        return 2;
    }

    pf_shutdown_init(0);
    if ((rc = pf_watcher_init(&w, NULL)) < 0) {
        fprintf(stderr, "watch_dir: %s\n", pf_strerror(rc));
        pf_argparser_free(&args);
        return 1;
    }
    for (i = 0; i < args.paramc; i++) {
        unsigned flags = opts.recursive ? PF_WATCH_RECURSIVE : 0;
        rc = pf_watcher_add(&w, args.paramv[i], flags);
        if (rc < 0) {
            fprintf(
                stderr, "watch_dir: %s: %s\n", args.paramv[i], pf_strerror(rc)
            );
            status = 1;
        } else {
            watched++;
        }
    }

    /* Waking up twice a second to check for Ctrl+C keeps this simple; a
       program with more to wait for would register the watcher and the
       shutdown request with a poller (pf_poller_add_watcher). */
    while (watched > 0 && !pf_shutdown_requested()) {
        int n = pf_watcher_read_ns(&w, ev, 32, 500000000);
        if (n < 0) {
            fprintf(stderr, "watch_dir: %s\n", pf_strerror(n));
            status = 1;
            break;
        }
        for (i = 0; i < n; i++) {
            printf("%-8s %s", kind_name(ev[i].kind), ev[i].path);
            if (ev[i].old_path)
                printf(" (was %s)", ev[i].old_path);
            printf("%s\n", ev[i].dir ? " [dir]" : "");
        }
        fflush(stdout);
    }

    pf_watcher_free(&w);
    pf_argparser_free(&args);
    pf_shutdown_done();
    return status;
}
