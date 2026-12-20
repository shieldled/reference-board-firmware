/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* Host harness for main/auth_throttle.h, driven by tools/test_auth_throttle.py.
 *   auth_throttle_check <case>   runs one case; prints "ok" and exits 0, or
 *                                prints what failed and exits 1
 * try_pw() follows verify_locked in main/auth.c: a throttled attempt is refused
 * before the password is checked; a checked one is recorded as wrong or right.
 * Times are whole seconds, as now_s() in main/auth.c. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "auth_throttle.h"

typedef enum { THROTTLED, BAD, OK } res_t;

static int s_fail;

#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __func__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); s_fail = 1; return; } } while (0)

/* IPv4-mapped address ::ffff:10.0.x.y for client n. */
static void addr_of(uint32_t n, uint8_t a[16])
{
    memset(a, 0, 16);
    a[10] = 0xff;
    a[11] = 0xff;
    a[12] = 10;
    a[13] = (uint8_t)(n >> 16);
    a[14] = (uint8_t)(n >> 8);
    a[15] = (uint8_t)n;
}

static res_t try_pw(auth_thr_t *t, uint32_t who, bool right, int64_t now)
{
    uint8_t a[16];
    addr_of(who, a);
    if (auth_thr_wait(t, a, now) > 0) {
        return THROTTLED;
    }
    if (!right) {
        auth_thr_failed(t, a, now);
        return BAD;
    }
    auth_thr_ok(t, a, now);
    return OK;
}

static int64_t wait_of(auth_thr_t *t, uint32_t who, int64_t now)
{
    uint8_t a[16];
    addr_of(who, a);
    return auth_thr_wait(t, a, now);
}

static void ladder_of(auth_thr_t *t, uint32_t who, int64_t now)
{
    static const int64_t want[] = { 0, 0, 1, 2, 4, 8, 16, 32, 64, 128, 256, 300, 300, 300 };
    for (size_t i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
        CHECK(try_pw(t, who, false, now) == BAD, "address %u attempt %zu not checked", who, i + 1);
        int64_t w = wait_of(t, who, now);
        CHECK(w == want[i], "address %u after %zu wrong: wait %lld, want %lld", who, i + 1, (long long)w,
              (long long)want[i]);
        if (w > 0) {
            CHECK(try_pw(t, who, false, now + w - 1) == THROTTLED, "address %u attempt %zu one second early not refused",
                  who, i + 2);
        }
        now += w;
    }
}

/* One address: 3 free wrong passwords, then waits of 1, 2, 4 ... 256, then 300
 * (the ladder main/auth.c had before this throttle was per address). The same
 * for an address that has logged in. */
static void c_ladder(void)
{
    auth_thr_t t = { 0 };
    ladder_of(&t, 1, 1000);
    auth_thr_t u = { 0 };
    CHECK(try_pw(&u, 2, true, 1000) == OK, "login");
    ladder_of(&u, 2, 1000);
}

/* While one address is throttled, another one logs in at once. */
static void c_other_address(void)
{
    auth_thr_t t = { 0 };
    int64_t now = 1000;
    for (int i = 0; i < 12; i++) {
        CHECK(try_pw(&t, 1, false, now) == BAD, "attacker attempt %d", i + 1);
        now += wait_of(&t, 1, now);
    }
    CHECK(wait_of(&t, 1, now) == 0 && try_pw(&t, 1, false, now) == BAD, "attacker 13th");
    CHECK(try_pw(&t, 1, true, now + 1) == THROTTLED, "attacker's right password not refused while throttled");
    CHECK(wait_of(&t, 2, now + 1) == 0, "admin wait %lld", (long long)wait_of(&t, 2, now + 1));
    CHECK(try_pw(&t, 2, true, now + 1) == OK, "admin refused");
}

/* The right password clears the address's count: the next wrong one is free. */
static void c_reset(void)
{
    auth_thr_t t = { 0 };
    int64_t now = 1000;
    for (int i = 0; i < 5; i++) {
        CHECK(try_pw(&t, 1, false, now) == BAD, "wrong %d", i + 1);
        now += wait_of(&t, 1, now);
    }
    CHECK(try_pw(&t, 1, true, now) == OK, "right password");
    CHECK(try_pw(&t, 1, false, now) == BAD && wait_of(&t, 1, now) == 0, "first wrong after a login not free");
}

/* Every address that has not logged in, guessing as fast as allowed from
 * ever new addresses, a week after the restart: at most AUTH_THR_BURST wrong
 * passwords, then one every AUTH_THR_REFILL_S. An address that logged in
 * before the attack still logs in; one that never did is refused, its right
 * password too. */
static void c_rotate(void)
{
    auth_thr_t t = { 0 };
    const int64_t start = 7 * 24 * 3600, end = start + 24 * 3600;
    CHECK(try_pw(&t, 900000, true, 0) == OK, "admin login at the restart");
    long wrong = 0;
    uint32_t next = 1;
    for (int64_t now = start; now < end; now++) {
        for (int k = 0; k < 50; k++) {
            if (try_pw(&t, next, false, now) == BAD) {
                wrong++;
            }
            next = next % 60000 + 1;
        }
        long cap = AUTH_THR_BURST + (now - start) / AUTH_THR_REFILL_S;
        CHECK(wrong <= cap, "%ld wrong by %lld s, cap %ld", wrong, (long long)(now - start), cap);
    }
    printf("rotate: %ld wrong in %lld s\n", wrong, (long long)(end - start));
    CHECK(wrong == AUTH_THR_BURST + (end - start - 1) / AUTH_THR_REFILL_S, "%ld wrong", wrong);
    CHECK(wait_of(&t, 900000, end - 1) == 0 && try_pw(&t, 900000, true, end - 1) == OK,
          "admin who logged in before is refused");
    CHECK(try_pw(&t, 900001, true, end - 1) == THROTTLED, "new address not refused while the budget is spent");
}

/* One address guessing as fast as allowed for a day never makes a new
 * address wait. */
static void c_one_attacker(void)
{
    auth_thr_t t = { 0 };
    long wrong = 0;
    for (int64_t now = 0; now < 24 * 3600; now++) {
        if (try_pw(&t, 1, false, now) == BAD) {
            wrong++;
        }
        CHECK(wait_of(&t, 2, now) == 0, "new address waits %lld at %lld s", (long long)wait_of(&t, 2, now), (long long)now);
    }
    printf("one attacker: %ld wrong in a day\n", wrong);
}

/* Two addresses that logged in keep sending an old password for a day (they
 * missed a password change). They are not held to the budget, so they get
 * their wrong passwords in, but a new address never waits more than
 * AUTH_THR_REFILL_S. */
static void c_stale_logged_in(void)
{
    auth_thr_t t = { 0 };
    CHECK(try_pw(&t, 1, true, 0) == OK && try_pw(&t, 2, true, 0) == OK, "logins");
    long wrong = 0;
    for (int64_t now = 1; now < 24 * 3600; now++) {
        for (uint32_t who = 1; who <= 2; who++) {
            if (try_pw(&t, who, false, now) == BAD) {
                wrong++;
            }
        }
        CHECK(wait_of(&t, 3, now) <= AUTH_THR_REFILL_S, "new address waits %lld at %lld s",
              (long long)wait_of(&t, 3, now), (long long)now);
    }
    printf("stale logged in: %ld wrong in a day\n", wrong);
}

/* Table full: a new address takes the least recently seen one that has not
 * logged in; an address that logged in keeps its entry. */
static void c_evict(void)
{
    auth_thr_t t = { 0 };
    int64_t now = 1000;
    CHECK(try_pw(&t, 100, true, now) == OK, "admin login");
    for (uint32_t n = 1; n <= 40; n++) {
        now += 1;
        now += wait_of(&t, n, now);
        CHECK(try_pw(&t, n, false, now) == BAD, "address %u", n);
    }
    uint8_t a[16];
    addr_of(100, a);
    const auth_thr_client_t *c = auth_thr_find(&t, a);
    CHECK(c != NULL && c->good, "admin entry evicted by new addresses");
    addr_of(33, a);
    CHECK(auth_thr_find(&t, a) == NULL, "address 33 kept, not the least recent");
    addr_of(34, a);
    CHECK(auth_thr_find(&t, a) != NULL, "address 34 evicted, not the least recent");
    /* All slots logged in: the least recent one goes. */
    for (uint32_t n = 200; n < 200 + AUTH_THR_SLOTS; n++) {
        now += 1;
        now += wait_of(&t, n, now);
        CHECK(try_pw(&t, n, true, now) == OK, "login %u", n);
    }
    addr_of(100, a);
    CHECK(auth_thr_find(&t, a) == NULL, "least recent logged-in address kept with all slots logged in");
}

/* Random traffic from 20 addresses, 5 of which know the password: per
 * address, a wrong password never comes before the wait the previous one set;
 * in total, those not logged in stay within the budget. */
static void c_random(void)
{
    auth_thr_t t = { 0 };
    int64_t next_ok[20] = { 0 };
    long wrong = 0, ok = 0;
    srand(20);
    for (int64_t now = 0; now < 4 * 24 * 3600; now += rand() % 3) {
        uint32_t who = (uint32_t)(rand() % 20);
        bool knows = who < 5;
        bool right = knows && rand() % 4 == 0;
        uint8_t a[16];
        addr_of(who, a);
        const auth_thr_client_t *c = auth_thr_find(&t, a);
        bool good = c != NULL && c->good;
        res_t r = try_pw(&t, who, right, now);
        if (r == BAD) {
            CHECK(now >= next_ok[who], "address %u tried at %lld before %lld", who, (long long)now, (long long)next_ok[who]);
            next_ok[who] = now + wait_of(&t, who, now);
            if (!good) {
                wrong++;
            }
        } else if (r == OK) {
            ok++;
            next_ok[who] = 0;
        }
        CHECK(wrong <= AUTH_THR_BURST + now / AUTH_THR_REFILL_S, "%ld wrong by %lld s", wrong, (long long)now);
    }
    printf("random: %ld wrong, %ld logins\n", wrong, ok);
    CHECK(ok > 100, "only %ld logins", ok);
}

/* Addresses 1 and 2 guess as fast as allowed, each second from from to
 * end - 1, before anyone else: they keep the budget spent. */
static void two_attackers(auth_thr_t *t, int64_t from, int64_t end)
{
    for (int64_t now = from; now < end; now++) {
        try_pw(t, 1, false, now);
        try_pw(t, 2, false, now);
    }
}

/* Two addresses keep the budget spent: a new address is refused, its right
 * password too. The button opens the window: the new address logs in. An
 * address that logged in before keeps logging in without closing it; the
 * first login from an address that had not closes it. */
static void c_window_admin(void)
{
    auth_thr_t t = { 0 };
    const int64_t T = 3600;
    CHECK(try_pw(&t, 50, true, 0) == OK, "earlier login");
    two_attackers(&t, 0, T + 1);
    CHECK(try_pw(&t, 9, true, T) == THROTTLED, "new address not refused while the budget is spent");
    auth_thr_open_window(&t, T);
    CHECK(wait_of(&t, 9, T) == 0, "window open: new address waits %lld", (long long)wait_of(&t, 9, T));
    CHECK(try_pw(&t, 50, true, T + 1) == OK, "earlier login refused");
    CHECK(wait_of(&t, 9, T + 1) == 0, "a login from an address that had logged in closed the window");
    CHECK(try_pw(&t, 9, true, T + 2) == OK, "admin refused in the window");
    CHECK(try_pw(&t, 10, true, T + 3) == THROTTLED, "window still open after the admin logged in");
}

/* Addresses whose passwords were checked before the press stay out: their
 * results in the window are those without it, and it keeps all its tries. */
static void c_window_attackers(void)
{
    auth_thr_t t = { 0 };
    const int64_t T = 3600;
    two_attackers(&t, 0, T + 1);
    auth_thr_t u = t;
    auth_thr_open_window(&t, T);
    for (int64_t now = T + 1; now < T + AUTH_THR_WINDOW_S; now++) {
        for (uint32_t who = 1; who <= 2; who++) {
            res_t a = try_pw(&t, who, false, now), b = try_pw(&u, who, false, now);
            CHECK(a == b, "address %u at %lld s: %d with the window, %d without", who, (long long)(now - T), a, b);
        }
    }
    CHECK(t.win_left == AUTH_THR_WINDOW_TRIES, "attackers spent %d window tries", AUTH_THR_WINDOW_TRIES - t.win_left);
}

/* New addresses guessing as fast as they can in the window get exactly
 * AUTH_THR_WINDOW_TRIES wrong passwords past the spent budget; then even the
 * right password from a new address is refused. */
static void c_window_tries(void)
{
    auth_thr_t t = { 0 };
    const int64_t T = 3600;
    two_attackers(&t, 0, T + 1);
    auth_thr_t u = t;
    auth_thr_open_window(&t, T);
    long extra = 0;
    uint32_t next = 1000;
    for (int64_t now = T + 1; now < T + AUTH_THR_WINDOW_S; now++) {
        for (int k = 0; k < 50; k++, next++) {
            extra += (try_pw(&t, next, false, now) == BAD) - (try_pw(&u, next, false, now) == BAD);
        }
    }
    printf("window tries: %ld wrong past the budget\n", extra);
    CHECK(extra == AUTH_THR_WINDOW_TRIES, "%ld wrong past the budget", extra);
    CHECK(try_pw(&t, 9, true, T + AUTH_THR_WINDOW_S - 1) == THROTTLED, "new address not refused after the window's tries");
}

/* In the window an address still waits its own ladder: 3 wrong passwords
 * spend the last of the budget, then it waits 1 s, not 0 and not the budget. */
static void c_window_ladder(void)
{
    auth_thr_t t = { 0 };
    for (uint32_t n = 1; n <= AUTH_THR_BURST - 3; n++) {
        CHECK(try_pw(&t, 100 + n, false, 0) == BAD, "address %u", 100 + n);
    }
    auth_thr_open_window(&t, 0);
    for (int i = 0; i < 3; i++) {
        CHECK(try_pw(&t, 9, false, 0) == BAD, "wrong %d", i + 1);
    }
    CHECK(auth_thr_budget_wait(&t, 0) > 0, "budget not spent");
    CHECK(wait_of(&t, 10, 0) == 0, "window closed: new address waits %lld", (long long)wait_of(&t, 10, 0));
    CHECK(wait_of(&t, 9, 0) == 1, "address in the window waits %lld, want 1", (long long)wait_of(&t, 9, 0));
}

/* The window lasts AUTH_THR_WINDOW_S from the press. */
static void c_window_expires(void)
{
    auth_thr_t t = { 0 };
    const int64_t T = 3600;
    two_attackers(&t, 0, T + 1);
    auth_thr_open_window(&t, T);
    two_attackers(&t, T + 1, T + AUTH_THR_WINDOW_S + 1);
    CHECK(wait_of(&t, 9, T + AUTH_THR_WINDOW_S - 1) == 0, "window closed early");
    CHECK(wait_of(&t, 9, T + AUTH_THR_WINDOW_S) > 0, "window still open after %d s", AUTH_THR_WINDOW_S);
    /* main/auth.c reads the clock again after the password check, which takes
     * a moment: an attempt let in during the window's last second and checked
     * in the next one still uses a try. */
    auth_thr_t u = { 0 };
    uint8_t a[16];
    addr_of(9, a);
    two_attackers(&u, 0, T + 1);
    auth_thr_open_window(&u, T);
    CHECK(auth_thr_wait(&u, a, T + AUTH_THR_WINDOW_S - 1) == 0, "window closed early");
    auth_thr_failed(&u, a, T + AUTH_THR_WINDOW_S);
    CHECK(u.win_left == AUTH_THR_WINDOW_TRIES - 1, "an attempt checked after the window's end used %d tries",
          AUTH_THR_WINDOW_TRIES - u.win_left);
}

int main(int argc, char **argv)
{
    static const struct { const char *name; void (*fn)(void); } cases[] = {
        { "ladder", c_ladder }, { "other_address", c_other_address }, { "reset", c_reset },
        { "rotate", c_rotate }, { "one_attacker", c_one_attacker }, { "evict", c_evict },
        { "random", c_random }, { "stale_logged_in", c_stale_logged_in },
        { "window_admin", c_window_admin }, { "window_attackers", c_window_attackers },
        { "window_tries", c_window_tries }, { "window_ladder", c_window_ladder },
        { "window_expires", c_window_expires },
    };
    if (argc != 2) {
        fprintf(stderr, "usage: auth_throttle_check <case>\n");
        return 2;
    }
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        if (strcmp(argv[1], cases[i].name) == 0) {
            cases[i].fn();
            if (!s_fail) {
                printf("ok\n");
            }
            return s_fail;
        }
    }
    fprintf(stderr, "unknown case %s\n", argv[1]);
    return 2;
}
