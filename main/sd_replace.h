/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* Replacing a file in one directory of a FAT card so that after a power cut
 * at any point, sd_replace_recover() leaves either the old or the new file
 * under its name. FAT rename does not overwrite, so the old file is moved to
 * SD_REPLACE_OLD first; SD_REPLACE_JNL names the target while a temporary
 * name may hold the only copy. Portable C: also built on the host by
 * tools/test_sd_replace.py. Not thread-safe: the caller serializes (under
 * slr_files_lock, or before the card is mounted for anyone else). */
#pragma once

#include <stdbool.h>

#define SD_REPLACE_TMP "~upload.tmp" /* the caller writes and closes the new file here */
#define SD_REPLACE_OLD "~upload.old"
#define SD_REPLACE_JNL "~upload.jnl"

typedef enum {
    SD_REPLACE_OK,        /* commit: replaced. recover: nothing was interrupted */
    SD_REPLACE_RECOVERED, /* recover: finished an interrupted commit */
    SD_REPLACE_FAILED,    /* commit: not replaced; the old file keeps its name; temporary file removed
                           * (before any rename: no journal left) */
    SD_REPLACE_NOT_FILE,  /* commit: the name is a directory; nothing changed; temporary file removed */
    SD_REPLACE_STUCK,     /* the journal stays: commit: a rename reported failure (it may have taken
                           * effect; nothing is removed, recover settles it); recover: an operation
                           * failed (retried), or a cut inside a FAT rename left two names on one
                           * file (check the card on a PC) */
} sd_replace_result_t;

/* dir/SD_REPLACE_TMP becomes dir/name (1-64 of [A-Za-z0-9._-], no leading dot). */
sd_replace_result_t sd_replace_commit(const char *dir, const char *name);
/* Finishes an interrupted commit, and removes stray temporary files (including
 * SD_REPLACE_TMP: never call it while that file is being written). */
sd_replace_result_t sd_replace_recover(const char *dir);
/* A replace is not settled: SD_REPLACE_JNL exists (sd_replace_recover has not
 * finished it), and its target name may be free while the old file waits under
 * SD_REPLACE_OLD. Nothing may create a file meanwhile: recovery would then find
 * the target and both temporary names, and stay STUCK. Removes nothing. */
bool sd_replace_pending(const char *dir);
