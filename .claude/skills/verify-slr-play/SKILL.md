---
name: verify-slr-play
description: Model-checks LED source arbitration (demo / playback / controller), the player command handshake and the SD file guard. Use when a change touches main/slr_play.c, main/leds.c, main/config.c (config_update_apply), main/sd_card.c, main/slr_rec.c, main/slr_files.c, main/http_api.c or main/button.c.
---

# verify-slr-play

## Promise

1. Never `s_demo && s_playback` (both set under `s_fb_lock` in `leds_set_demo` / `leds_set_playback`, main/leds.c:432-466).
2. `leds_publish_playback` never returns OK while `s_demo` is set (main/leds.c:504).
3. When `slr_play_stop` (reason other than "demo") returns true, the reply it consumed answers its own command (seq match) and the player had closed the file and cleared playback when it sent it (main/slr_play.c:556 `call`, :379 `handle_cmd`). A false return (5 s timeout) promises nothing (3t, expected violated).
4. No `remove`/`rename` over a file the recorder or the player holds open and has marked busy (`slr_files_lock` around busy check and remove/rename: sd_delete, sd_put in main/http_api.c, where the rename is `sd_replace_commit` in main/sd_replace.c; set_busy in `slr_rec_start` main/slr_rec.c:518-530 and the player's swap main/slr_play.c:321-337). The player's candidate fd (open, not yet busy) can be removed under it: accepted window (4w, expected violated).
5. Recording and playback never both have a file marked busy (PLAY check in `slr_rec_start`'s open section; REC re-check in the player's swap).
6. With no demo update in flight and no NVS write failure so far, saved demo equals live demo (live state set in `config_update_apply`'s apply hook under the config lock: h_demo_put, toggle_demo, the player's START).
7. A show started after a demo-on request is not ended by that request's "demo" STOP (`leds_get_demo()` guard, main/slr_play.c:384).
8. After `sd_card_unmount`'s `slr_play_stop` returned true the player holds no file, now or later (START refuses when the card is not mounted, main/slr_play.c:234).

Intent: the header comments of `main/slr_play.h` and `main/leds.h` (plan 003, merged at `b9e1060`).

## Run

`sh verification/slr-play/check.sh` first (about 7 min; Java 11+, `TLA2TOOLS_JAR` optional). Then one cfg at a time, `sh verification/slr-play/run.sh verification/slr-play/SlrPlay.tla verification/slr-play/<cfg>.cfg`:

| cfg | property | expected | time |
|---|---|---|---|
| P1 | Inv1 | exit 0 | about 40 s |
| P2 | Inv2 | exit 0 | about 40 s |
| P3 | Inv3 (timeouts on) | exit 0 | about 1 min |
| P3t | Inv3t | exit 12, `Invariant Inv3t is violated` (a timed-out stop leaves the file open; by design, not a bug) | seconds |
| P4 | Inv4 (file operations on) | exit 0 | about 2 min |
| P4w | Inv4w | exit 12, `Invariant Inv4w is violated` (the accepted candidate-fd window: a DELETE there removes the file under the player) | seconds |
| P5 | Inv5 | exit 0 | about 2 min |
| P6 | Inv6 | exit 0 | about 25 s |
| P7 | Inv7 | exit 0 | about 25 s |
| P8 | Inv8 (unmount on) | exit 0 | seconds |

Do not run two TLC runs at once: the runner shares temporary module files.

## When the code changes

Diff the covered files against the sync commit, update each affected action from the code, rerun. Replay a new violation against the real code before believing it. Never weaken a property, a bound or the model. `SlrPlay.tla` was generated from a list of actions (each action's comment cites its code); edit the .tla directly.

## Model map

| Action | Code | Atomic unit | Guarded state |
|---|---|---|---|
| HBegDemo, BBegToggle, U1-U4, U4f | `h_demo_put`, `toggle_demo` via `config_update_apply` (main/config.c:163) | config lock take; store (NVS); apply (`leds_set_demo`, main/leds.c:432, under `s_fb_lock`); release + decision to stop | config lock, saved demo, `s_demo`, `s_playback` |
| HBegStart, BBegStart, HBegStop, BBegStop, TBeg, Take, Send, SendTO, RecvOk, RecvSkip, RecvTO, Ret | `slr_play_start/stop_reason` callers, `call` main/slr_play.c:556, `sd_card_unmount` main/sd_card.c:112 | API mutex, one queue send, one queue receive | `s_api`, `s_cmd`, `s_reply`, `s_seq` |
| PRecv, PHandle, PReply | `player_task`, `handle_cmd` main/slr_play.c:379 | one queue receive; one test of fd and `leds_get_demo()`; `xQueueOverwrite` | `s_cmd`, `s_reply`, `s_fd` |
| E1-E4 | `end_show` main/slr_play.c:181 | close; one locked region (PLAY busy); `leds_set_playback(false)` | `s_fd`, PLAY busy slot, `s_playback` |
| PPub, PNat | `play_step` main/slr_play.c:456, `leds_publish_playback` main/leds.c:504 | one locked region | `s_playback` |
| S0-S3 | `start_file` main/slr_play.c:228 | mounted check; first locked section (REC check, open); scan; swap locked section | REC/PLAY busy slots, candidate fd |
| S4a-S5 | `do_start` main/slr_play.c:344 (`config_update_apply`, `leds_set_playback(true)`) | as the demo updater | saved demo, `s_demo`, `s_playback` |
| HDel, HPut1, HPut2 | `sd_delete`, `sd_put` (wrapped by `h_sd_delete`, `h_sd_put`; the rename is `sd_replace_commit`, main/sd_replace.c) main/http_api.c:793-815, 708-781 | one locked region each | busy slots, files |
| HRec, RecClose, RecClear | `start_locked` main/slr_rec.c:518-530, `finish` main/slr_rec.c | one locked region; close; one locked region | REC busy slot |

## Bounds and assumptions

Two files, `MaxSeq = 3` player commands per trace, `MaxD = 2` demo-on requests, callers H (HTTP), B (button), optionally T (unmount); one player. Each cfg turns on only the shape its property needs (DemoOps, Timeouts, FileOps, Unm): P1, P2, P6, P7 demo updates only; P3, P3t player commands with timeouts; P4, P4w, P5 file operations; P8 the unmounter. Timeouts are free choices at any point of a call. `nvsFail` is a ghost that, once set, switches Inv6 off for the rest of the trace. The player's layout/natural/read-error ends are one abstract step (PNat). Inv7's `badEnd` counts only a show that is still live (`s_playback` set), so it cannot fail alone: only with the guard deleted. Inv2 follows from Inv1 plus the `s_playback` check; its mutant removes that check.

## Not covered

Boot autoplay as a separate caller (it is one more `slr_play_start` caller; its `!s.demo` check uses a stale snapshot); the controller path `leds_publish` (`s_demo || s_playback` under the lock); the `s_fb` save and restore contents; the CRC, timing and loop logic of the player; the h_config_put layout stop (modelled only as an extra "stopped"-class STOP); the API-mutex wait timeout; `config_factory_reset` without the config lock; the recorder's rollback remove in `start_locked`; `slr_play_stop` before `slr_play_init` (returns true); (toggle_demo now sends no stop after a failed store, as U4f). A new writer in a file git does not track is not covered. The recorder ring is verify-slr-rec. Crash consistency of the upload replace (journal `~upload.jnl`), and its recovery at mount (`sd_card_init`, before the card is visible): covered by `tools/test_sd_replace.py`. The recovery inside HPut1 and HDel is not modelled: it only gives an absent name back its file from `~upload.old`, which touches no open file; while it reports STUCK, HDel and the upload are refused.

## Coverage

`main/slr_play.c`, `main/slr_play.h`, `main/leds.c`, `main/leds.h`, `main/config.c`, `main/config.h`, `main/sd_card.c`, `main/slr_rec.c`, `main/slr_files.c`, `main/slr_files.h`, `main/http_api.c`, `main/button.c`, `main/sd_replace.c`. Sync commit `f90075f59c836140716225ba9ff1957ad4ff2bbf`.

## Changing the promise on purpose

Record the old and new wording here with the evidence (a commit; `plans/` is not tracked, so quote a plan rather than cite it) before editing the model.
