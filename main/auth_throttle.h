/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * The admin password throttle, per client address, under a budget shared by
 * all of them. Each address gets AUTH_THR_FREE wrong passwords, then waits a
 * delay that doubles up to AUTH_THR_MAX_DELAY_S before each further attempt,
 * so one host guessing cannot lock out another. Every wrong password also
 * spends a budget shared by all addresses (AUTH_THR_BURST, one more every
 * AUTH_THR_REFILL_S): many addresses together cannot guess faster than that.
 * While it is spent, only addresses that logged in since the restart may try,
 * and those the login window lets in (auth_thr_open_window).
 * A throttled attempt is refused before the password is checked, even the
 * right password.
 * Addresses are 16 bytes: IPv6, or IPv4 mapped (::ffff:a.b.c.d).
 * No ESP-IDF here: tools/auth_throttle_check.c builds it on the host.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define AUTH_THR_SLOTS       8   /* addresses remembered; the least recent goes */
#define AUTH_THR_FREE        3
#define AUTH_THR_MAX_DELAY_S 300
#define AUTH_THR_BURST       24
#define AUTH_THR_REFILL_S    300
#define AUTH_THR_WINDOW_S    120 /* the login window the board button opens */
#define AUTH_THR_WINDOW_TRIES 3  /* wrong passwords it lets past a spent budget */

typedef struct {
    uint8_t addr[16];
    bool    used;
    bool    good;       /* the right password came from here since the restart */
    int     failures;   /* wrong passwords since the last right one */
    int64_t next_try_s; /* no attempt before this */
    int64_t last_s;     /* last checked attempt, for eviction */
} auth_thr_client_t;

/* All zero: no address known, the whole budget left. */
typedef struct {
    auth_thr_client_t c[AUTH_THR_SLOTS];
    /* Each wrong password moves this AUTH_THR_REFILL_S later, from now at the
     * earliest and to AUTH_THR_BURST * AUTH_THR_REFILL_S ahead of now at the
     * most; the budget is spent while it is more than
     * (AUTH_THR_BURST - 1) * AUTH_THR_REFILL_S ahead of now. */
    int64_t budget_s;
    int64_t win_from_s; /* the login window opened at this time */
    int     win_left;   /* wrong passwords it may still let in; 0 = closed */
} auth_thr_t;

static inline auth_thr_client_t *auth_thr_find(auth_thr_t *t, const uint8_t addr[16])
{
    for (int i = 0; i < AUTH_THR_SLOTS; i++) {
        if (t->c[i].used && memcmp(t->c[i].addr, addr, 16) == 0) {
            return &t->c[i];
        }
    }
    return NULL;
}

/* The entry for addr, made if missing: a free one, else the least recently
 * seen address that has not logged in, else the least recently seen. */
static inline auth_thr_client_t *auth_thr_slot(auth_thr_t *t, const uint8_t addr[16])
{
    auth_thr_client_t *c = auth_thr_find(t, addr);
    if (c != NULL) {
        return c;
    }
    int pick = -1;
    for (int i = 0; i < AUTH_THR_SLOTS; i++) {
        auth_thr_client_t *e = &t->c[i];
        if (!e->used) {
            pick = i;
            break;
        }
        if (pick < 0 || (e->good == t->c[pick].good ? e->last_s < t->c[pick].last_s : !e->good)) {
            pick = i;
        }
    }
    c = &t->c[pick];
    memset(c, 0, sizeof(*c));
    c->used = true;
    memcpy(c->addr, addr, 16);
    return c;
}

/* The login window, opened by a double press of the board button: for
 * AUTH_THR_WINDOW_S, up to AUTH_THR_WINDOW_TRIES wrong passwords get past a
 * spent budget, from addresses with no password checked before it opened
 * (those already guessing stay out). The per-address waits still apply. The
 * first right password from an address that had not logged in closes it; a
 * new press opens a new one. */
static inline void auth_thr_open_window(auth_thr_t *t, int64_t now)
{
    t->win_from_s = now;
    t->win_left = AUTH_THR_WINDOW_TRIES;
}

static inline bool auth_thr_window_open(const auth_thr_t *t, int64_t now)
{
    return t->win_left > 0 && now < t->win_from_s + AUTH_THR_WINDOW_S;
}

/* The window lets c (NULL: an address not remembered) past a spent budget. */
static inline bool auth_thr_window_lets(const auth_thr_t *t, const auth_thr_client_t *c, int64_t now)
{
    return auth_thr_window_open(t, now) && (c == NULL || c->last_s >= t->win_from_s);
}

/* Seconds the budget makes an address that has not logged in wait: <= 0 =
 * none, the budget is not spent. */
static inline int64_t auth_thr_budget_wait(const auth_thr_t *t, int64_t now)
{
    return t->budget_s - (int64_t)(AUTH_THR_BURST - 1) * AUTH_THR_REFILL_S - now;
}

/* Seconds before addr may try a password: 0 = now. */
static inline int64_t auth_thr_wait(auth_thr_t *t, const uint8_t addr[16], int64_t now)
{
    const auth_thr_client_t *c = auth_thr_find(t, addr);
    int64_t w = 0;
    if (c != NULL && c->next_try_s > now) {
        w = c->next_try_s - now;
    }
    if ((c == NULL || !c->good) && !auth_thr_window_lets(t, c, now)) {
        int64_t g = auth_thr_budget_wait(t, now);
        if (g > w) {
            w = g;
        }
    }
    return w;
}

/* After a wrong password from addr (only when auth_thr_wait said 0). */
static inline void auth_thr_failed(auth_thr_t *t, const uint8_t addr[16], int64_t now)
{
    /* A spent budget and an address that has not logged in: only the window
     * let this attempt in (the budget wait only shrinks while the password is
     * checked), so it uses a try, even if the window ended during the check. */
    const auth_thr_client_t *was = auth_thr_find(t, addr);
    bool by_window = (was == NULL || !was->good) && auth_thr_budget_wait(t, now) > 0;
    auth_thr_client_t *c = auth_thr_slot(t, addr);
    c->last_s = now;
    c->failures++;
    if (c->failures >= AUTH_THR_FREE) {
        int shift = c->failures - AUTH_THR_FREE;
        int delay = shift > 8 ? AUTH_THR_MAX_DELAY_S : (1 << shift);
        c->next_try_s = now + (delay > AUTH_THR_MAX_DELAY_S ? AUTH_THR_MAX_DELAY_S : delay);
    }
    t->budget_s = (t->budget_s > now ? t->budget_s : now) + AUTH_THR_REFILL_S;
    /* Addresses that logged in are not held to the budget, so their wrong
     * passwords alone could push it days ahead: never more than a whole one. */
    if (t->budget_s > now + (int64_t)AUTH_THR_BURST * AUTH_THR_REFILL_S) {
        t->budget_s = now + (int64_t)AUTH_THR_BURST * AUTH_THR_REFILL_S;
    }
    if (by_window) {
        t->win_left--;
    }
}

/* After the right password from addr. */
static inline void auth_thr_ok(auth_thr_t *t, const uint8_t addr[16], int64_t now)
{
    auth_thr_client_t *c = auth_thr_slot(t, addr);
    if (!c->good) {
        t->win_left = 0; /* the window has let someone in */
    }
    c->last_s = now;
    c->failures = 0;
    c->next_try_s = 0;
    c->good = true;
}
