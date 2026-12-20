/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* Host harness for main/button_gesture.h, driven by tools/test_button_gesture.py.
 *   button_gesture_check <case>   runs one case; prints "ok" and exits 0, or
 *                                 prints what failed and exits 1
 * play() polls every 10 ms as main/button.c does, from 0 to 10 s, and lists
 * the actions as "<name>@<ms>". */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "button_gesture.h"

static int s_fail;

#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __func__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); s_fail = 1; return; } } while (0)

static const char *const NAMES[] = { "none", "demo", "login", "play", "reset" };

static void add(char *out, size_t cap, btn_action_t a, uint32_t ms)
{
    if (a != BTN_NONE) {
        size_t n = strlen(out);
        snprintf(out + n, cap - n, "%s%s@%u", n ? " " : "", NAMES[a], (unsigned)ms);
    }
}

/* presses: n pairs of {down_ms, up_ms}, multiples of 10, in order. */
static void play(const uint32_t (*presses)[2], int n, char *out, size_t cap)
{
    btn_gesture_t g = { 0 };
    out[0] = '\0';
    int i = 0;
    bool down = false;
    for (uint32_t ms = 0; ms <= 10000; ms += 10) {
        if (!down && i < n && ms == presses[i][0]) {
            down = true;
            add(out, cap, btn_down(&g, ms), ms);
        } else if (down && ms == presses[i][1]) {
            down = false;
            add(out, cap, btn_up(&g, presses[i][1] - presses[i][0], ms), ms);
            i++;
        }
        if (!down) {
            add(out, cap, btn_idle(&g, ms), ms);
        }
    }
}

#define EXPECT(want, ...) do { static const uint32_t p[][2] = { __VA_ARGS__ }; char got[256]; \
    play(p, (int)(sizeof(p) / sizeof(p[0])), got, sizeof(got)); \
    CHECK(strcmp(got, want) == 0, "got \"%s\", want \"%s\"", got, want); } while (0)

/* One short press toggles demo mode once the gap has passed, not before. */
static void c_tap(void)
{
    EXPECT("demo@500", { 0, 100 });
    EXPECT("demo@1390", { 0, 990 });
}

/* Two short presses open the login window, and do not toggle demo mode. */
static void c_double(void)
{
    EXPECT("login@400", { 0, 100 }, { 300, 400 });
    EXPECT("login@1880", { 0, 990 }, { 1380, 1880 });
}

/* A second press after the gap is another tap. */
static void c_slow_taps(void)
{
    EXPECT("demo@500 demo@1100", { 0, 100 }, { 600, 700 });
    EXPECT("demo@500 demo@1000", { 0, 100 }, { 500, 600 });
    EXPECT("login@590", { 0, 100 }, { 490, 590 });
}

/* Holds: 1 s up to 5 s plays, 5 s or more resets; a tap just before a hold
 * is dropped. */
static void c_holds(void)
{
    EXPECT("play@1000", { 0, 1000 });
    EXPECT("play@4990", { 0, 4990 });
    EXPECT("reset@5000", { 0, 5000 });
    EXPECT("reset@5300", { 0, 100 }, { 300, 5300 });
    EXPECT("play@1500", { 0, 100 }, { 300, 1500 });
}

/* A third short press is a new tap. */
static void c_triple(void)
{
    EXPECT("login@300 demo@900", { 0, 100 }, { 200, 300 }, { 400, 500 });
}

/* A press that comes after the gap but before the next idle poll: the tap
 * still counts. */
static void c_late_down(void)
{
    btn_gesture_t g = { 0 };
    CHECK(btn_down(&g, 0) == BTN_NONE && btn_up(&g, 100, 100) == BTN_NONE, "tap");
    CHECK(btn_down(&g, 100 + BTN_GAP_MS) == BTN_DEMO, "tap lost");
    CHECK(btn_up(&g, 100, 200 + BTN_GAP_MS) == BTN_NONE, "late press counted as a second one");
}

int main(int argc, char **argv)
{
    static const struct { const char *name; void (*fn)(void); } cases[] = {
        { "tap", c_tap }, { "double", c_double }, { "slow_taps", c_slow_taps },
        { "holds", c_holds }, { "triple", c_triple }, { "late_down", c_late_down },
    };
    if (argc != 2) {
        fprintf(stderr, "usage: button_gesture_check <case>\n");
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
