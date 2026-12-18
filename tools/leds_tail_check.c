/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* Host harness for main/leds_tail.h, driven by tools/test_leds_tail.py.
 *   leds_tail_check cases   named layout changes at real lengths
 *   leds_tail_check sweep   every sequence of up to DEPTH frames over short lengths
 * step() follows render_task in main/leds.c: OE enabled before a lit frame, a
 * buffer cleared and re-templated when leds_tail_retemplate says so, encode
 * writing the frame's own bits, a refused transfer leaving its buffer for the
 * next frame, the rules told only of frames sent with OE enabled, OE released
 * after a black one. A frame tx_color accepted may still be lost on the wire
 * (noise, a PSRAM stall): the strip then keeps what it latched. It starts all
 * lit, as after a restart. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "leds_tail.h"

#define BITS_MAX  24576 /* main/leds.c: 1024 x 24 = 768 x 32 */
#define NBUF_MAX  2
#define DEPTH     5
#define SWEEP_MAX 8
#define PADS      3          /* frames a shrink may pad, at most */
#define LOST_MAX  (PADS - 1) /* lost frames the tail must survive */

typedef enum { REFUSED, SHOWN, LOST } tx_t;

static const char *const TX_NAME[] = { "refused", "shown", "lost" };

typedef struct {
    size_t max;              /* bits the strip and each buffer hold */
    int nbuf, next;          /* NBUF, next_buf */
    bool oe;
    leds_tail_t tail;        /* render_task's tail */
    size_t run_bits;         /* nbits of the last frame sent with OE enabled */
    int run;                 /* such frames in a row at run_bits */
    size_t layout[NBUF_MAX]; /* s_buf_layout */
    uint8_t *buf[NBUF_MAX];  /* byte 1 of each bit: 1 = a lit colour bit */
    uint8_t *strip;          /* what the LEDs latched: 1 = lit */
} sim_t;

static void sim_init(sim_t *m, size_t max, int nbuf)
{
    m->max = max;
    m->nbuf = nbuf;
    m->next = 0;
    m->oe = false;
    m->tail = leds_tail_boot(max);
    m->run_bits = max;
    m->run = 0;
    for (int i = 0; i < NBUF_MAX; i++) {
        m->layout[i] = SIZE_MAX;
        m->buf[i] = calloc(max, 1);
    }
    m->strip = malloc(max);
    if (m->buf[0] == NULL || m->buf[1] == NULL || m->strip == NULL) {
        fprintf(stderr, "no memory\n");
        exit(2);
    }
    memset(m->strip, 1, max);
}

static void sim_free(sim_t *m)
{
    for (int i = 0; i < NBUF_MAX; i++) {
        free(m->buf[i]);
    }
    free(m->strip);
}

/* d = s; both made by sim_init with the same max. */
static void sim_copy(sim_t *d, const sim_t *s)
{
    uint8_t *b0 = d->buf[0], *b1 = d->buf[1], *st = d->strip;
    *d = *s;
    d->buf[0] = b0;
    d->buf[1] = b1;
    d->strip = st;
    memcpy(b0, s->buf[0], s->max);
    memcpy(b1, s->buf[1], s->max);
    memcpy(st, s->strip, s->max);
}

/* One render_task iteration. NULL, or what went wrong. */
static const char *step(sim_t *m, size_t nbits, bool output, tx_t tx)
{
    if (output && !m->oe) {
        m->oe = true;
    }
    const size_t send_bits = leds_tail_send_bits(&m->tail, nbits, m->oe);
    if (send_bits < nbits || send_bits > m->max) {
        return "frame length out of range";
    }
    if (!m->oe && send_bits != nbits) {
        return "frame padded with OE released";
    }
    if (send_bits != nbits && nbits == m->run_bits && m->run >= PADS) {
        return "frame longer than needed";
    }
    uint8_t *b = m->buf[m->next];
    const bool steady = m->layout[m->next] == send_bits && send_bits == nbits;
    if (leds_tail_retemplate(m->layout[m->next], send_bits, nbits)) {
        if (steady) {
            return "template rewritten for a steady layout";
        }
        memset(b, 0, m->max); /* write_template */
        m->layout[m->next] = send_bits;
    }
    memset(b, output ? 1 : 0, nbits); /* encode; dark when the output is off */
    const bool sent = tx != REFUSED;
    leds_tail_after(&m->tail, nbits, sent && m->oe);
    if (!sent) {
        return NULL; /* tx_color refused: the same buffer is used next */
    }
    const bool check = m->oe && tx == SHOWN;
    if (m->oe) {
        m->run = nbits == m->run_bits ? m->run + 1 : 1;
        m->run_bits = nbits;
        if (tx == SHOWN) {
            memcpy(m->strip, b, send_bits);
        }
    }
    m->next = (m->next + 1) % m->nbuf;
    if (!output && m->oe) {
        m->oe = false;
    }
    if (!check) {
        return NULL; /* the strip did not see it */
    }
    const size_t lit_end = output ? nbits : 0;
    for (size_t p = 0; p < m->max; p++) {
        if (m->strip[p] != (p < lit_end)) {
            return p < lit_end ? "frame not shown" : "LED past the frame still lit";
        }
    }
    return NULL;
}

typedef struct {
    const char *name;
    size_t from;  /* bits of the frames before; 0: none (a restart) */
    size_t to;    /* bits of the frames after */
    bool output;  /* output on for the frames after */
    int lost;     /* frames after lost on the wire, the first ones */
    int off;      /* >0: first the output goes off (its black frame, at
                     "from", lost on the wire), then this many frames at "to"
                     with OE released, then the frames after */
} tail_case_t;

static const tail_case_t CASES[] = {
    { "300 RGB -> 100 RGB", 300 * 24, 100 * 24, true, 0, 0 },
    { "300 RGBW -> 300 RGB", 300 * 32, 300 * 24, true, 0, 0 },
    { "300 RGB -> 300 RGBW", 300 * 24, 300 * 32, true, 0, 0 },
    { "1024 RGB -> 1 RGB", 1024 * 24, 1 * 24, true, 0, 0 },
    { "300 RGB -> 100 RGB output off", 300 * 24, 100 * 24, false, 0, 0 },
    { "restart into 100 RGB", 0, 100 * 24, true, 0, 0 },
    { "300 RGB -> 100 RGB, 2 frames lost", 300 * 24, 100 * 24, true, LOST_MAX, 0 },
    { "restart into 100 RGB, 2 frames lost", 0, 100 * 24, true, LOST_MAX, 0 },
    { "300 RGB, output off, -> 100 RGB, output on", 300 * 24, 100 * 24, true, 0, PADS + 2 },
};

static int run_cases(void)
{
    int bad = 0;
    for (size_t c = 0; c < sizeof CASES / sizeof CASES[0]; c++) {
        const tail_case_t *t = &CASES[c];
        sim_t m;
        sim_init(&m, BITS_MAX, NBUF_MAX);
        const char *why = NULL;
        int frame = 0;
        /* The restart's padded frames, then one at "from" in every buffer. */
        for (int i = 0; why == NULL && t->from != 0 && i < PADS + NBUF_MAX; i++) {
            frame++;
            why = step(&m, t->from, true, SHOWN);
        }
        /* Output off: the black frame, then frames the strips never see. */
        for (int i = 0; why == NULL && t->off > 0 && i <= t->off; i++) {
            frame++;
            why = step(&m, i == 0 ? t->from : t->to, false, i == 0 ? LOST : SHOWN);
        }
        /* Then "to" until its frames are no longer padded. */
        for (int i = 0; why == NULL && i <= PADS; i++) {
            frame++;
            why = step(&m, t->to, t->output, i < t->lost ? LOST : SHOWN);
        }
        if (why != NULL) {
            printf("%s, frame %d: %s\n", t->name, frame, why);
            bad = 1;
        } else {
            printf("%s: ok\n", t->name);
        }
        sim_free(&m);
    }
    return bad;
}

static const size_t LENS[] = { 1, 3, 5, SWEEP_MAX };
static sim_t s_lvl[DEPTH + 1];
static size_t s_seq[DEPTH][3];
static unsigned long s_frames;

static int sweep(int d, int lost)
{
    if (d == DEPTH) {
        return 0;
    }
    for (size_t li = 0; li < sizeof LENS / sizeof LENS[0]; li++) {
        for (int out = 0; out < 2; out++) {
            if (d == 0 && !out) {
                continue; /* the first frame after a restart has the output on (s_output starts true) */
            }
            for (int tx = REFUSED; tx <= LOST; tx++) {
                if (tx == LOST && lost == LOST_MAX) {
                    continue;
                }
                sim_copy(&s_lvl[d + 1], &s_lvl[d]);
                s_seq[d][0] = LENS[li];
                s_seq[d][1] = (size_t)out;
                s_seq[d][2] = (size_t)tx;
                s_frames++;
                const char *why = step(&s_lvl[d + 1], LENS[li], out, (tx_t)tx);
                if (why != NULL) {
                    printf("sweep nbuf %d: %s after", s_lvl[0].nbuf, why);
                    for (int i = 0; i <= d; i++) {
                        printf(" [%zu bits, output %zu, %s]", s_seq[i][0], s_seq[i][1], TX_NAME[s_seq[i][2]]);
                    }
                    printf("\n");
                    return 1;
                }
                if (sweep(d + 1, lost + (tx == LOST))) {
                    return 1;
                }
            }
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "cases") == 0) {
        if (run_cases() != 0) {
            return 1;
        }
        printf("ok\n");
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "sweep") == 0) {
        for (int nbuf = 1; nbuf <= NBUF_MAX; nbuf++) {
            for (int i = 0; i <= DEPTH; i++) {
                sim_init(&s_lvl[i], SWEEP_MAX, nbuf);
            }
            s_frames = 0;
            const int bad = sweep(0, 0);
            for (int i = 0; i <= DEPTH; i++) {
                sim_free(&s_lvl[i]);
            }
            if (bad) {
                return 1;
            }
            printf("sweep nbuf %d: %lu frames\n", nbuf, s_frames);
        }
        printf("ok\n");
        return 0;
    }
    fprintf(stderr, "usage: leds_tail_check cases|sweep\n");
    return 2;
}
