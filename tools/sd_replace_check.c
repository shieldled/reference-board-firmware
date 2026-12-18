/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* Host harness for main/sd_replace.c, driven by tools/test_sd_replace.py.
 *   sd_replace_check commit <dir> <name>
 *   sd_replace_check recover <dir>
 * Prints the result name. Linked with --wrap=rename,--wrap=remove,--wrap=fclose:
 * rename refuses an existing destination, as FatFs does; with CRASH_AT=k the
 * k-th rename, remove or fclose is not done and the process ends at once
 * (_exit: no stdio flush), as at a power cut between two FatFs operations.
 * With SDR_LIE_AT=n the n-th rename is done and then reported as failed. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "sd_replace.h"

int __real_rename(const char *from, const char *to);
int __real_remove(const char *path);
int __real_fclose(FILE *f);

static long s_ops, s_crash_at = -1, s_renames, s_lie_at = -1, s_lied;

static void op(void)
{
    if (++s_ops == s_crash_at) {
        _exit(3);
    }
}

int __wrap_rename(const char *from, const char *to)
{
    op();
    if (access(to, F_OK) == 0) {
        errno = EEXIST;
        return -1;
    }
    if (++s_renames == s_lie_at) {
        __real_rename(from, to); /* done, but reported as failed: a disk error at FatFs's sync */
        s_lied = 1;
        errno = EIO;
        return -1;
    }
    return __real_rename(from, to);
}

int __wrap_remove(const char *path)
{
    op();
    return __real_remove(path);
}

int __wrap_fclose(FILE *f)
{
    op();
    return __real_fclose(f);
}

int main(int argc, char **argv)
{
    static const char *const names[] = {"OK", "RECOVERED", "FAILED", "NOT_FILE", "STUCK"};
    const char *c = getenv("CRASH_AT");
    if (c != NULL) {
        s_crash_at = atol(c);
    }
    c = getenv("SDR_LIE_AT");
    if (c != NULL) {
        s_lie_at = atol(c);
    }
    sd_replace_result_t r;
    if (argc == 4 && strcmp(argv[1], "commit") == 0) {
        r = sd_replace_commit(argv[2], argv[3]);
    } else if (argc == 3 && strcmp(argv[1], "recover") == 0) {
        r = sd_replace_recover(argv[2]);
    } else {
        fprintf(stderr, "usage: sd_replace_check commit <dir> <name> | recover <dir>\n");
        return 2;
    }
    printf("%s ops=%ld lied=%ld\n", names[r], s_ops, s_lied);
    return 0;
}
