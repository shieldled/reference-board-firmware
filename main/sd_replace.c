/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
#include "sd_replace.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define NAME_MAX_LEN 64
#define PATH_CAP     128

enum { J_NONE, J_OK, J_TORN, J_UNREADABLE };

/* http_api.c sd_name()'s rule. */
static bool name_ok(const char *s, size_t len)
{
    if (len == 0 || len > NAME_MAX_LEN || s[0] == '.') {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        if (!isalnum((unsigned char)s[i]) && s[i] != '.' && s[i] != '_' && s[i] != '-') {
            return false;
        }
    }
    return true;
}

static bool join(char *out, const char *dir, const char *name, size_t len)
{
    int n = snprintf(out, PATH_CAP, "%s/%.*s", dir, (int)len, name);
    return n > 0 && n < PATH_CAP;
}

static bool fixed_paths(const char *dir, char *tmp, char *old, char *jnl)
{
    return join(tmp, dir, SD_REPLACE_TMP, strlen(SD_REPLACE_TMP)) &&
           join(old, dir, SD_REPLACE_OLD, strlen(SD_REPLACE_OLD)) &&
           join(jnl, dir, SD_REPLACE_JNL, strlen(SD_REPLACE_JNL));
}

static bool exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

/* 'R' (the name existed) or 'N', the name, '\n'. FatFs writes a file's size
 * into its directory entry at close, so a cut leaves the journal absent,
 * empty or whole. */
static bool write_journal(const char *jnl, char mode, const char *name)
{
    FILE *f = fopen(jnl, "wb");
    if (f == NULL) {
        return false;
    }
    bool ok = fprintf(f, "%c%s\n", mode, name) == (int)strlen(name) + 2;
    ok = (fclose(f) == 0) && ok;
    return ok;
}

static int read_journal(const char *jnl, char *mode, char *name)
{
    FILE *f = fopen(jnl, "rb");
    if (f == NULL) {
        return exists(jnl) ? J_UNREADABLE : J_NONE;
    }
    char buf[NAME_MAX_LEN + 3];
    size_t n = fread(buf, 1, sizeof(buf), f);
    bool err = ferror(f) != 0;
    fclose(f);
    if (err) {
        return J_UNREADABLE;
    }
    if (n < 3 || n == sizeof(buf) || buf[n - 1] != '\n' || (buf[0] != 'R' && buf[0] != 'N') ||
        !name_ok(buf + 1, n - 2)) {
        return J_TORN;
    }
    *mode = buf[0];
    memcpy(name, buf + 1, n - 2);
    name[n - 2] = '\0';
    return J_OK;
}

sd_replace_result_t sd_replace_commit(const char *dir, const char *name)
{
    char t[PATH_CAP], tmp[PATH_CAP], old[PATH_CAP], jnl[PATH_CAP];
    if (!fixed_paths(dir, tmp, old, jnl)) {
        return SD_REPLACE_FAILED;
    }
    size_t len = strlen(name);
    if (!name_ok(name, len) || !join(t, dir, name, len)) {
        remove(tmp);
        return SD_REPLACE_FAILED;
    }
    struct stat st;
    bool had = stat(t, &st) == 0;
    if (had && !S_ISREG(st.st_mode)) {
        remove(tmp);
        return SD_REPLACE_NOT_FILE; /* moved aside, a non-empty folder could never be deleted */
    }
    remove(old); /* a stray from firmware older than the journal */
    /* The journal may only say R while SD_REPLACE_OLD is free for the old file. */
    if ((had && exists(old)) || !write_journal(jnl, had ? 'R' : 'N', name)) {
        remove(jnl);
        remove(tmp);
        return SD_REPLACE_FAILED;
    }
    /* A failed rename may still have taken effect (FatFs edits the directory
     * in RAM, then syncs): remove and roll back nothing, leave the journal and
     * both temporary names, and let sd_replace_recover settle which state this is. */
    if (had && rename(t, old) != 0) {
        return SD_REPLACE_STUCK;
    }
    if (rename(tmp, t) != 0) {
        return SD_REPLACE_STUCK;
    }
    remove(old);
    remove(jnl);
    return SD_REPLACE_OK;
}

sd_replace_result_t sd_replace_recover(const char *dir)
{
    char t[PATH_CAP] = "", tmp[PATH_CAP], old[PATH_CAP], jnl[PATH_CAP], name[NAME_MAX_LEN + 1] = "";
    char mode = 'N';
    if (!fixed_paths(dir, tmp, old, jnl)) {
        return SD_REPLACE_STUCK;
    }
    int j = read_journal(jnl, &mode, name);
    if (j == J_NONE || j == J_TORN) {
        /* No journal, or cut while writing it (before any rename): what is
         * left under the temporary names is stray. */
        remove(old);
        remove(tmp);
        if (j == J_NONE) {
            return SD_REPLACE_OK;
        }
        return remove(jnl) == 0 ? SD_REPLACE_RECOVERED : SD_REPLACE_STUCK;
    }
    if (j != J_OK || !join(t, dir, name, strlen(name))) {
        return SD_REPLACE_STUCK;
    }
    bool ht = exists(t);
    bool ho = mode == 'R' && exists(old);
    bool hm = exists(tmp);
    /* Not a state between two whole operations: a cut inside one FatFs rename
     * left two names on one cluster chain, and deleting either would free
     * clusters the other still uses. */
    if (ht && hm && (ho || mode == 'N')) {
        return SD_REPLACE_STUCK;
    }
    /* The old file goes back before ~upload.tmp is removed: a cut inside that
     * rename then leaves two names and a third, not two names and no third. */
    if (!ht && ho) {
        if (rename(old, t) != 0) { /* the new file never took the name: the old one goes back */
            return SD_REPLACE_STUCK;
        }
    } else if (ho && remove(old) != 0) { /* the new file has the name */
        return SD_REPLACE_STUCK;
    }
    if (hm && remove(tmp) != 0) {
        return SD_REPLACE_STUCK;
    }
    return remove(jnl) == 0 ? SD_REPLACE_RECOVERED : SD_REPLACE_STUCK;
}

bool sd_replace_pending(const char *dir)
{
    char jnl[PATH_CAP];
    return !join(jnl, dir, SD_REPLACE_JNL, strlen(SD_REPLACE_JNL)) || exists(jnl);
}
