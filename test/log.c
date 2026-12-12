/*
    SPDX-FileCopyrightText: 2025-2026 Предраг Јовановић
    SPDX-License-Identifier: Apache-2.0
*/

/* <cpolyfill/log.h>. The calls below PF_LOG_DEBUG are compiled out here,
   which `min_level` checks. */

#define PF_LOG_MIN_LEVEL PF_LOG_DEBUG

#include <cpolyfill/errno.h>
#include <cpolyfill/fs.h>
#include <cpolyfill/log.h>
#include <cpolyfill/threads.h>

#include <stdio.h>
#include <string.h>

#include "check.h"
#include "files.h"

/* What a capturing sink saw. */
typedef struct capture {
    int count;
    int level;
    char message[4096];
    size_t length;
    char file[256];
    int line;
    char func[64];
    long long sec;
} capture_t;

static void capture_sink(const pf_log_record_t *r, void *user) {
    capture_t *c = (capture_t *)user;
    c->count++;
    c->level = r->level;
    c->length = r->length;
    snprintf(c->message, sizeof(c->message), "%s", r->message);
    snprintf(c->file, sizeof(c->file), "%s", r->file ? r->file : "");
    c->line = r->line;
    snprintf(c->func, sizeof(c->func), "%s", r->func ? r->func : "");
    c->sec = (long long)r->time.tv_sec;
}

/* Puts the process-wide state back, for runs without isolation. */
static void reset(const int *ids, int n) {
    int i;
    for (i = 0; i < n; i++)
        if (ids[i] > 0)
            pf_log_remove_sink(ids[i]);
    pf_log_set_level(PF_LOG_INFO);
    pf_log_set_name(NULL);
}

static int test_levels(int seed, int i) {
    (void)seed, (void)i;
    PF_ASSERT_ALWAYS_STR_EQ(pf_log_level_name(PF_LOG_CRIT), "crit");
    PF_ASSERT_ALWAYS_STR_EQ(pf_log_level_name(PF_LOG_ERR), "error");
    PF_ASSERT_ALWAYS_STR_EQ(pf_log_level_name(PF_LOG_WARNING), "warning");
    PF_ASSERT_ALWAYS_STR_EQ(pf_log_level_name(PF_LOG_TRACE), "trace");
    PF_ASSERT_ALWAYS_NULL(pf_log_level_name(PF_LOG_OFF));
    PF_ASSERT_ALWAYS_NULL(pf_log_level_name(9));

    PF_ASSERT_ALWAYS_EQ(pf_log_level(), PF_LOG_INFO);
    PF_ASSERT_ALWAYS(pf_log_enabled(PF_LOG_INFO));
    PF_ASSERT_ALWAYS(!pf_log_enabled(PF_LOG_DEBUG));
    pf_log_set_level(PF_LOG_OFF);
    PF_ASSERT_ALWAYS(!pf_log_enabled(PF_LOG_CRIT));
    pf_log_set_level(PF_LOG_TRACE);
    PF_ASSERT_ALWAYS(pf_log_enabled(PF_LOG_TRACE));
    PF_ASSERT_ALWAYS(!pf_log_enabled(PF_LOG_OFF));

    PF_ASSERT_ALWAYS_EQ(pf_log_level_from_args(0, false), PF_LOG_INFO);
    PF_ASSERT_ALWAYS_EQ(pf_log_level_from_args(1, false), PF_LOG_DEBUG);
    PF_ASSERT_ALWAYS_EQ(pf_log_level_from_args(5, false), PF_LOG_TRACE);
    PF_ASSERT_ALWAYS_EQ(pf_log_level_from_args(3, true), PF_LOG_ERR);

    pf_log_set_name("prog");
    PF_ASSERT_ALWAYS_STR_EQ(pf_log_name(), "prog");
    reset(NULL, 0);
    PF_ASSERT_ALWAYS_STR_EQ(pf_log_name(), "");
    return 0;
}

static int test_record(int seed, int i) {
    capture_t c;
    int id, line;
    (void)seed, (void)i;
    memset(&c, 0, sizeof(c));
    id = pf_log_add_sink(capture_sink, &c, PF_LOG_TRACE);
    PF_ASSERT_ALWAYS(id > 0);

    line = __LINE__ + 1;
    pf_warning("disk %d%% full\n", 93);
    PF_ASSERT_ALWAYS_EQ(c.count, 1);
    PF_ASSERT_ALWAYS_EQ(c.level, PF_LOG_WARNING);
    PF_ASSERT_ALWAYS_STR_EQ(c.message, "disk 93% full"); /* no newline */
    PF_ASSERT_ALWAYS_EQ(c.length, strlen("disk 93% full"));
    PF_ASSERT_ALWAYS(strstr(c.file, "log.c") != NULL);
    PF_ASSERT_ALWAYS_EQ(c.line, line);
    PF_ASSERT_ALWAYS_STR_EQ(c.func, "test_record");
    PF_ASSERT_ALWAYS(c.sec > 1700000000);

    /* Without a location. */
    pf_logf(PF_LOG_ERR, NULL, 12, NULL, "%s", "plain");
    PF_ASSERT_ALWAYS_EQ(c.count, 2);
    PF_ASSERT_ALWAYS_STR_EQ(c.file, "");
    PF_ASSERT_ALWAYS_EQ(c.line, 0);

    /* Longer than the stack buffer. */
    {
        char big[3000];
        memset(big, 'x', sizeof(big) - 1);
        big[sizeof(big) - 1] = '\0';
        pf_error("<%s>", big);
        PF_ASSERT_ALWAYS_EQ(c.length, sizeof(big) + 1);
        PF_ASSERT_ALWAYS_EQ(c.message[0], '<');
        PF_ASSERT_ALWAYS_EQ(c.message[sizeof(big)], '>');
    }
    reset(&id, 1);
    return 0;
}

static int test_threshold(int seed, int i) {
    capture_t all, warn;
    int ids[2];
    (void)seed, (void)i;
    memset(&all, 0, sizeof(all));
    memset(&warn, 0, sizeof(warn));
    ids[0] = pf_log_add_sink(capture_sink, &all, PF_LOG_TRACE);
    ids[1] = pf_log_add_sink(capture_sink, &warn, PF_LOG_WARNING);
    PF_ASSERT_ALWAYS(ids[0] > 0 && ids[1] > 0 && ids[0] != ids[1]);

    pf_debug("below the threshold"); /* INFO by default */
    PF_ASSERT_ALWAYS_EQ(all.count, 0);
    pf_info("info");
    PF_ASSERT_ALWAYS_EQ(all.count, 1);
    PF_ASSERT_ALWAYS_EQ(warn.count, 0);
    pf_error("error");
    PF_ASSERT_ALWAYS_EQ(all.count, 2);
    PF_ASSERT_ALWAYS_EQ(warn.count, 1);

    pf_log_set_level(PF_LOG_DEBUG);
    pf_debug("now it passes");
    PF_ASSERT_ALWAYS_EQ(all.count, 3);
    pf_log_set_level(PF_LOG_OFF);
    pf_crit("nothing passes");
    PF_ASSERT_ALWAYS_EQ(all.count, 3);

    /* Levels outside the range are ignored. */
    pf_log_set_level(PF_LOG_TRACE);
    pf_logf(PF_LOG_OFF, NULL, 0, NULL, "off");
    pf_logf(42, NULL, 0, NULL, "bad");
    PF_ASSERT_ALWAYS_EQ(all.count, 3);
    reset(ids, 2);
    return 0;
}

static int evaluated;
static int side_effect(void) { return ++evaluated; }

static int test_min_level(int seed, int i) {
    capture_t c;
    int id;
    (void)seed, (void)i;
    memset(&c, 0, sizeof(c));
    id = pf_log_add_sink(capture_sink, &c, PF_LOG_TRACE);
    pf_log_set_level(PF_LOG_TRACE);
    pf_trace("compiled out %d", side_effect());
    PF_ASSERT_ALWAYS_EQ(evaluated, 0);
    PF_ASSERT_ALWAYS_EQ(c.count, 0);
    pf_debug("kept %d", side_effect());
    PF_ASSERT_ALWAYS_EQ(evaluated, 1);
    PF_ASSERT_ALWAYS_EQ(c.count, 1);
    /* The function itself is not limited. */
    pf_logf(PF_LOG_TRACE, NULL, 0, NULL, "direct");
    PF_ASSERT_ALWAYS_EQ(c.count, 2);
    reset(&id, 1);
    return 0;
}

static void nested_sink(const pf_log_record_t *r, void *user) {
    (void)r;
    ++*(int *)user;
    pf_error("from inside a sink"); /* dropped, no deadlock */
}

static int test_nested(int seed, int i) {
    int calls = 0, id;
    (void)seed, (void)i;
    id = pf_log_add_sink(nested_sink, &calls, PF_LOG_TRACE);
    pf_error("outer");
    PF_ASSERT_ALWAYS_EQ(calls, 1);
    pf_error("again");
    PF_ASSERT_ALWAYS_EQ(calls, 2);
    reset(&id, 1);
    return 0;
}

static void null_sink(const pf_log_record_t *r, void *user) {
    (void)r, (void)user;
}

static int test_sinks(int seed, int i) {
    int ids[PF_LOG_MAX_SINKS], k, again;
    (void)seed, (void)i;
    PF_ASSERT_ALWAYS_EQ(pf_log_add_sink(NULL, NULL, PF_LOG_INFO), PF_EINVAL);
    PF_ASSERT_ALWAYS_EQ(pf_log_add_sink(null_sink, NULL, 9), PF_EINVAL);
    PF_ASSERT_ALWAYS_EQ(pf_log_to_stream(NULL, PF_LOG_INFO, 0), PF_EINVAL);
    PF_ASSERT_ALWAYS_EQ(pf_log_remove_sink(0), PF_ENOENT);
    PF_ASSERT_ALWAYS_EQ(pf_log_remove_sink(12345), PF_ENOENT);

    for (k = 0; k < PF_LOG_MAX_SINKS; k++) {
        ids[k] = pf_log_add_sink(null_sink, NULL, PF_LOG_INFO);
        PF_ASSERT_ALWAYS(ids[k] > 0);
    }
    PF_ASSERT_ALWAYS_EQ(
        pf_log_add_sink(null_sink, NULL, PF_LOG_INFO), PF_ENOSPC
    );
    PF_ASSERT_ALWAYS_EQ(pf_log_remove_sink(ids[3]), 0);
    PF_ASSERT_ALWAYS_EQ(pf_log_remove_sink(ids[3]), PF_ENOENT);
    again = pf_log_add_sink(null_sink, NULL, PF_LOG_INFO);
    PF_ASSERT_ALWAYS(again > 0);
    PF_ASSERT_ALWAYS(again != ids[3]); /* ids are not reused soon */
    ids[3] = again;
    reset(ids, PF_LOG_MAX_SINKS);
    return 0;
}

/* The text written to a stream sink by `body`. */
static const char *stream_text(FILE *f) {
    static char buf[1024];
    size_t n;
    rewind(f);
    n = fread(buf, 1, sizeof(buf) - 1, f);
    buf[n] = '\0';
    return buf;
}

static int test_stream(int seed, int i) {
    FILE *f = tmpfile();
    const char *text;
    char expect[128];
    int id, line;
    (void)seed, (void)i;
    if (!f)
        return SKIP("no tmpfile");

    /* Colour is asked for, but a file takes none. */
    id = pf_log_to_stream(f, PF_LOG_INFO, PF_LOG_LOCATION | PF_LOG_COLOR);
    PF_ASSERT_ALWAYS(id > 0);
    pf_log_set_name("prog");
    line = __LINE__ + 1;
    pf_warning("multi\nline");
    pf_debug("filtered by the sink");
    text = stream_text(f);
    snprintf(
        expect,
        sizeof(expect),
        "prog: warning: multi\nline (%s:%d)\n",
        __FILE__,
        line
    );
    PF_ASSERT_ALWAYS_STR_EQ(text, expect);
    PF_ASSERT_ALWAYS_EQ(pf_log_remove_sink(id), 0);
    fclose(f);

    /* Time and thread: "YYYY-MM-DDTHH:MM:SS.mmmZ [id] error: x\n". */
    f = tmpfile();
    PF_ASSERT_ALWAYS(f != NULL);
    pf_log_set_name(NULL);
    id = pf_log_to_stream(f, PF_LOG_TRACE, PF_LOG_TIME | PF_LOG_THREAD);
    pf_error("x");
    text = stream_text(f);
    PF_ASSERT_ALWAYS_EQ(text[4], '-');
    PF_ASSERT_ALWAYS_EQ(text[10], 'T');
    PF_ASSERT_ALWAYS_EQ(text[19], '.');
    PF_ASSERT_ALWAYS_EQ(text[23], 'Z');
    PF_ASSERT_ALWAYS_EQ(text[25], '[');
    PF_ASSERT_ALWAYS(strstr(text, "] error: x\n") != NULL);
    fclose(f);
    reset(&id, 1);
    return 0;
}

static int test_file(int seed, int i) {
    char dir[PF_PATH_MAX], moved[PF_PATH_MAX];
    const char *path;
    int id;
    (void)seed, (void)i;
    test_tmpdir(dir, sizeof(dir));
    path = test_path(0, dir, "app.log");
    snprintf(moved, sizeof(moved), "%s", test_path(1, dir, "app.log.1"));

    PF_ASSERT_ALWAYS_EQ(
        pf_log_to_file(test_path(2, dir, "missing/app.log"), PF_LOG_INFO, 0),
        PF_ENOENT
    );
    id = pf_log_to_file(path, PF_LOG_INFO, PF_LOG_COLOR);
    PF_ASSERT_ALWAYS(id > 0);
    pf_info("first");
    PF_ASSERT_ALWAYS_STR_EQ(test_read(path), "info: first\n");

    /* Rotated away, then reopened. */
    PF_ASSERT_ALWAYS_EQ(pf_rename(path, moved), 0);
    pf_info("second");
    PF_ASSERT_ALWAYS_EQ(pf_log_reopen(), 0);
    pf_info("third");
    PF_ASSERT_ALWAYS_STR_EQ(test_read(moved), "info: first\ninfo: second\n");
    PF_ASSERT_ALWAYS_STR_EQ(test_read(path), "info: third\n");

    /* Appends to what is there. */
    PF_ASSERT_ALWAYS_EQ(pf_log_remove_sink(id), 0);
    id = pf_log_to_file(path, PF_LOG_INFO, 0);
    pf_info("fourth");
    PF_ASSERT_ALWAYS_STR_EQ(test_read(path), "info: third\ninfo: fourth\n");
    reset(&id, 1);
    PF_ASSERT_ALWAYS_EQ(pf_remove_all(dir), 0);
    return 0;
}

static int test_system(int seed, int i) {
    int id;
    (void)seed, (void)i;
    /* Opens and closes the system's log without writing to it. */
    id = pf_log_to_system(PF_LOG_OFF);
    PF_ASSERT_ALWAYS(id > 0);
    pf_crit("not sent: the sink takes nothing");
    reset(&id, 1);
    return 0;
}

#define THREADS 4
#define PER_THREAD 500

static void count_sink(const pf_log_record_t *r, void *user) {
    (void)r;
    ++*(int *)user; /* the sinks run under the log's lock */
}

static int log_thread(void *arg) {
    int k;
    (void)arg;
    for (k = 0; k < PER_THREAD; k++)
        pf_info("message %d", k);
    return 0;
}

static int test_threads(int seed, int i) {
    pf_thrd_t t[THREADS];
    int count = 0, id, k;
    (void)seed, (void)i;
    if (!PF_HAS_THREADS)
        return SKIP("no threads");
    id = pf_log_add_sink(count_sink, &count, PF_LOG_INFO);
    for (k = 0; k < THREADS; k++)
        PF_ASSERT_ALWAYS_EQ(
            pf_thrd_create(&t[k], log_thread, NULL), pf_thrd_success
        );
    for (k = 0; k < THREADS; k++)
        pf_thrd_join(t[k], NULL);
    PF_ASSERT_ALWAYS_EQ(count, THREADS * PER_THREAD);
    reset(&id, 1);
    return 0;
}

pf_test_t suite_log[] = {
    { test_levels, "levels" },
    { test_record, "record" },
    { test_threshold, "threshold" },
    { test_min_level, "min_level" },
    { test_nested, "nested" },
    { test_sinks, "sinks" },
    { test_stream, "stream" },
    { test_file, "file" },
    { test_system, "system" },
    { test_threads, "threads" },
    { 0 },
};
