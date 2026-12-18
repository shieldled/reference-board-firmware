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
5. After `sd_card_unmount`'s `slr_play_stop` and `slr_rec_stop` both returned true, no recording file is open, no START is queued and the player holds no file, even with an HTTP `slr_rec_start` racing it (CAS to `SD_CLOSING`, `sd_card_is_mounted` under `s_ctl`; the player refuses a START when the card is not mounted). A false from either stop, or users (`sd_card_acquire` holders) still holding the card after `SD_USERS_WAIT_MS`, sends `sd_card_unmount` to its failure branch (`SD_UNMOUNTED`, no unmount); both stops always run.
6. The recording and the playback slot are never both busy (HtS4's `user_busy(REC) || user_busy(PLAY)` in the same locked region as the open, and the player's swap re-check of REC).

Intent: the header comments of `main/slr_rec.h` (plan 002, merged at `3ae1697`).

## Run

`sh verification/slr-rec/check.sh` first (about 75 s; Java 11+, `TLA2TOOLS_JAR` optional). Then one cfg at a time, `sh verification/slr-rec/run.sh verification/slr-rec/SlrRec.tla verification/slr-rec/<cfg>.cfg`:

| cfg | expected | time |
|---|---|---|
| P1, P2, P3, P4 | exit 0 | about 15 s each |
| P3t | exit 12, `Invariant Inv3t is violated` (a timed-out stop leaves the file open; expected by design, not a bug) | seconds |
| P5 | exit 0 (button task only, player may run) | about 1 min |
| P6 | exit 0 (`Inv6`, no unmounter, player may run) | seconds |
| P5b | exit 0 (button and reboot tasks; run by hand) | about 5 min |

P5b is not in check.sh because it takes about 4 minutes. Inv2 to Inv4 (P1 to P4) are checked only with no unmounter (`Unm = {}`) and no player (`Pl = FALSE`, to keep their state space); only P5, P5b and P6 let the player run, and only P5 and P5b include unmounters.

Do not run two TLC runs at once: the runner shares temporary module files.

## When the code changes

Diff the covered files against the sync commit, update each affected action from the code, rerun. Replay a new violation against the real code before believing it. Never weaken a property, a bound or the model.

## Model map

| Action | Code | Atomic unit | Guarded state |
|---|---|---|---|
| AgOn, AgGen, AgTake, AgSend, AgSendFail | `slr_rec_push` main/slr_rec.c:406 | one atomic load, one queue op | s_on, s_gen, s_free, s_work |
| WrRecv, WrStart, WrFrame, WrErr, WrFin1-3, WrStop1-4 | writer_task, on_start, on_frame, finish main/slr_rec.c:237-382 | one queue receive, one atomic store, close, one locked region | s_on, s_done_ticket, s_stop_queued, busy slot |
| HtS1-HtS7 (HtS3 tests only `s_stop_queued`, not `s_on`; HtS4 tests the REC and PLAY slots, main/slr_rec.c:519), HtS6Fail | `start_locked` main/slr_rec.c:482 | mutex take, one locked region, atomic add, queue send | s_ctl, s_gen, s_work, busy slot |
| T1-T6, RetTrue, RetFalse | `slr_rec_stop_reason` main/slr_rec.c:592 | as above | s_stop_queued, s_done_ticket, s_stop_sem |
| U0-U3, U1P, U3F | `sd_card_unmount` main/sd_card.c:112 (U1P: `slr_play_stop()`, then `slr_rec_stop()`, the wait for `s_users` and the `!p \|\| !r \|\| !u` branch, RetTrue/RetFalse) | one compare-exchange, one player stop (true or timeout) | SD_CLOSING, pbusy, pp |
| PlStart, PlEnd | the player's swap and `end_show` (main/slr_play.c, `start_file`, `end_show`): `slr_files_set_busy(SLR_USER_PLAY, ...)` | one locked region; one task handles START and STOP in order | pbusy |

## Bounds and assumptions

The player is only its busy slot: `PlStart` (needs `sd = M` and no recording busy) and `PlEnd` at any time, as one task handling START and STOP in order (a START in flight when the unmount's compare-exchange happens finishes before the player's STOP is handled, so it is covered by the stop). `slr_play_stop` is abstract: true closes the show, false (5 s timeout) leaves it. One slot (`Slots = {1}`), `Cap = 3`, two recordings, two stop tickets, the stop semaphore capped at 1, one or two unmounters. Sends to `s_free` never fail (its capacity equals the slot count). Allocation and name errors, an existing file and an unsettled upload replace (`sd_replace_pending`) in `start_locked` behave like the HtS2 refusal. The 30 s wait limit of the second `sd_card_unmount` caller is not modelled: that caller waits until `SD_CLOSING` ends. `fgen` is a ghost variable (the gen of the start that opened the file).

## Not covered

File contents, timing (5 s, 1 s sync), PAD and END records (END's time and the counts an ended recording reports: `tools/test_slr_rec.py`), the HTTP handlers and their busy checks (`slr_files_busy`), the player's own logic (see verify-slr-play), the SD hardware. A caller that loses the `SD_CLOSING` race returns while the winner may still be stopping (and, after a stop timeout, the board restarts without unmounting). A new writer in a file git does not track is not covered.

## Coverage

`main/slr_rec.c`, `main/slr_rec.h`, `main/sd_card.c`, `main/slr_files.c`, `main/slr_files.h`. Sync commit `1d13af6520d053276d1699ddd2d8300a58f5ab61`. `check.sh` also fails when the set of files that mention `slr_files_set_busy` changes (`main/slr_play.c` is in that set at the sync commit).

## Changing the promise on purpose

Record the old and new wording here with the evidence (a commit; `plans/` is not tracked, so quote a plan rather than cite it) before editing the model.

- Promise 5, plan 004 (commits `52b0bbd` and `422690f`, merged in `7f5c9ee`). Old: "A false from either stop sends `sd_card_unmount` to its failure branch (`SD_UNMOUNTED`, no unmount); both stops always run." New: the same, with a third trigger: users (`sd_card_acquire` holders) still holding the card after `SD_USERS_WAIT_MS`. Model change: `RetTrue` may send an unmounter to `unmF` even when the player stop returned true (the `!u` case).
