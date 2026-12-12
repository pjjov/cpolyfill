/*
    SPDX-FileCopyrightText: 2025-2026 Предраг Јовановић
    SPDX-License-Identifier: Apache-2.0
*/

/* Counts the lines of a file on another thread: whole-file reading,
   threads and portable error codes.

       count_lines FILE
*/

#include <cpolyfill/errno.h>
#include <cpolyfill/io.h>
#include <cpolyfill/threads.h>

#include <stdio.h>

static int count_lines(void *arg) {
    const char *path = (const char *)arg;
    void *data;
    size_t size, lines = 0;
    int err = pf_read_file(path, &data, &size, NULL);
    if (err < 0) {
        fprintf(stderr, "%s: %s\n", path, pf_strerror(err));
        return -1;
    }
    for (size_t i = 0; i < size; i++)
        lines += ((const char *)data)[i] == '\n';
    pf_read_file_free(data, size, NULL);
    return (int)lines;
}

int main(int argc, char **argv) {
    pf_thrd_t thread;
    int lines;
    if (argc != 2) {
        fprintf(stderr, "usage: %s FILE\n", argv[0]);
        return 2;
    }
    if (pf_thrd_create(&thread, count_lines, argv[1]) != pf_thrd_success) {
        fprintf(stderr, "cannot start a thread\n");
        return 1;
    }
    pf_thrd_join(thread, &lines);
    if (lines < 0)
        return 1;
    printf("%d\n", lines);
    return 0;
}
