---
name: verify-slr-rec
description: Model-checks the SD recording ring (main/slr_rec.c) and the unmount hand-over (main/sd_card.c). Use when a change touches main/slr_rec.c, main/sd_card.c, main/slr_files.c or their headers.
---

# verify-slr-rec

## Promise

1. A FRAME written to the file of recording k comes from a slot of recording k (the writer's `m->gen != w->gen` discard, `main/slr_rec.c` on_frame).
2. Slots are conserved: each is in `s_free`, held by `slr_rec_push`, queued in `s_work` or held by the writer, one at a time, also when `xQueueSend(s_work)` fails.
3. When `slr_rec_stop` returns true, the file it was asked to close is closed and nothing of it is written afterwards (STOP ticket against `s_done_ticket`). A false return (5 s timeout, or the STOP send failing) promises nothing: the file may still be open (property 3t, expected violated).
4. `s_work` never holds more than `REC_SLOTS + 2` items (guards `s_stop_queued`, the REC busy slot).
5. After `sd_card_unmount`'s `slr_rec_stop` returned true, no recording file is open and no START is queued, even with an HTTP `slr_rec_start` racing it (CAS to `SD_CLOSING`, `sd_card_is_mounted` under `s_ctl`).

Intent: plan 002 "Design" and the header comments of `main/slr_rec.h`.

## Run

`sh verification/slr-rec/check.sh` first (about 75 s; Java 11+, `TLA2TOOLS_JAR` optional). Then one cfg at a time, `sh verification/slr-rec/run.sh verification/slr-rec/SlrRec.tla verification/slr-rec/<cfg>.cfg`:

| cfg | expected | time |
|---|---|---|
| P1, P2, P3, P4 | exit 0 | about 15 s each |
| P3t | exit 12, `Invariant Inv3t is violated` (a timed-out stop leaves the file open; expected by design, not a bug) | seconds |
| P5 | exit 0 (button task only) | about 1 min |
| P5b | exit 0 (button and esp_timer tasks; run by hand) | about 4 min |

P5b is not in check.sh because it takes about 4 minutes. Inv2 to Inv4 (P1 to P4) are checked only with no unmounter (`Unm = {}`); only P5 and P5b include unmounters.

Do not run two TLC runs at once: the runner shares temporary module files.

## When the code changes

Diff the covered files against the sync commit, update each affected action from the code, rerun. Replay a new violation against the real code before believing it. Never weaken a property, a bound or the model.

## Model map

| Action | Code | Atomic unit | Guarded state |
|---|---|---|---|
| AgOn, AgGen, AgTake, AgSend, AgSendFail | `slr_rec_push` main/slr_rec.c:389 | one atomic load, one queue op | s_on, s_gen, s_free, s_work |
| WrRecv, WrStart, WrFrame, WrErr, WrFin1-3, WrStop1-4 | writer_task, on_start, on_frame, finish main/slr_rec.c:221-370 | one queue receive, one atomic store, close, one locked region | s_on, s_done_ticket, s_stop_queued, busy slot |
| HtS1-HtS7 (HtS3 tests only `s_stop_queued`, not `s_on`), HtS6Fail | `start_locked` main/slr_rec.c:465 | mutex take, one locked region, atomic add, queue send | s_ctl, s_gen, s_work, busy slot |
| T1-T6, RetTrue, RetFalse | `slr_rec_stop_reason` main/slr_rec.c:565 | as above | s_stop_queued, s_done_ticket, s_stop_sem |
| U0-U3, U3F | `sd_card_unmount` main/sd_card.c:101 | one compare-exchange | SD_CLOSING |

## Bounds and assumptions

One slot (`Slots = {1}`), `Cap = 3`, two recordings, two stop tickets, the stop semaphore capped at 1, one or two unmounters. Sends to `s_free` never fail (its capacity equals the slot count). Allocation and name errors in `start_locked` behave like the HtS2 refusal. The 30 s wait limit of the second `sd_card_unmount` caller is not modelled: that caller waits until `SD_CLOSING` ends. `fgen` is a ghost variable (the gen of the start that opened the file).

## Not covered

File contents, timing (5 s, 1 s sync), PAD and END records, the HTTP handlers and their busy checks (`slr_files_busy`), playback, the SD hardware. A caller that loses the `SD_CLOSING` race returns while the winner may still be stopping (and, after a stop timeout, the board restarts without unmounting). A new writer in a file git does not track is not covered.

## Coverage

`main/slr_rec.c`, `main/slr_rec.h`, `main/sd_card.c`, `main/slr_files.c`, `main/slr_files.h`. Sync commit `c5ce3cdd35788f6ec1b34055283fa3e401286b51`.

## Changing the promise on purpose

Record the old and new wording here with the evidence (plan or commit) before editing the model.
