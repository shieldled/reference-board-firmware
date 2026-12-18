/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/*
 * How long each LED frame goes out on the wire. The LEDs latch: one the data
 * no longer reaches keeps its last colour. So after a frame shorter than one
 * the strips may still show (fewer LEDs, RGBW to RGB, the first frame after a
 * restart), the next LEDS_TAIL_PADS frames sent with OE enabled go out at
 * that older length, black after their own bits: with one or two of them lost
 * on the wire (noise, a loose connector, a PSRAM stall) the LEDs past the new
 * end still go dark. Counted in bits, not LEDs: the bits per LED change with
 * the LED type.
 * No ESP-IDF here: tools/leds_tail_check.c builds it on the host.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

/* Frames sent at the older length after each shrink (two may be lost). */
#define LEDS_TAIL_PADS 3u

/* The render task's memory of what the strips may show. Always
 * lit_bits >= nbits; equal between shrinks, when pads is not used. */
typedef struct {
    size_t lit_bits; /* LEDs out to this many bits may be lit */
    size_t nbits;    /* bits of the last frame sent with OE enabled */
    unsigned pads;   /* while lit_bits > nbits: padded frames still to send */
} leds_tail_t;

/* After a restart: the strips may show any length up to max_bits, as if the
 * last frame had been that long, so the first shorter frame is a shrink. */
static inline leds_tail_t leds_tail_boot(size_t max_bits)
{
    return (leds_tail_t){ .lit_bits = max_bits, .nbits = max_bits, .pads = 0 };
}

/* Bits to send for a frame of nbits; reach: OE is enabled while it goes out.
 * Never fewer than lit_bits, the bits past nbits black. A frame sent with OE
 * released reaches no LED: it goes out at nbits, so the buffers keep one
 * template instead of being cleared for every frame. */
static inline size_t leds_tail_send_bits(const leds_tail_t *t, size_t nbits, bool reach)
{
    return reach && t->lit_bits > nbits ? t->lit_bits : nbits;
}

/* True when a DMA buffer whose template is for layout bits must be cleared
 * and re-templated before a frame of nbits goes out as send_bits: the
 * length differs, or its bits past nbits may hold an older frame. */
static inline bool leds_tail_retemplate(size_t layout, size_t send_bits, size_t nbits)
{
    return layout != send_bits || send_bits != nbits;
}

/* After a frame of nbits; reached: tx_color accepted it with OE enabled
 * (it may still be lost on the wire: nothing here can tell). Not reached:
 * nothing changes, so the next frame is padded as this one was. A frame at
 * least lit_bits long covered every LED that may be lit. A shorter one went
 * out padded; shorter than the last frame, it is a new shrink and (re)starts
 * the count, lit_bits staying the longest length. When the count runs out,
 * lit_bits drops to nbits. */
static inline void leds_tail_after(leds_tail_t *t, size_t nbits, bool reached)
{
    if (!reached) {
        return;
    }
    if (nbits >= t->lit_bits) {
        t->lit_bits = nbits;
    } else {
        t->pads = (nbits < t->nbits ? LEDS_TAIL_PADS : t->pads) - 1;
        if (t->pads == 0) {
            t->lit_bits = nbits;
        }
    }
    t->nbits = nbits;
}
