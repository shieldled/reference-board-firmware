---
name: verify-sd-users
description: Model-checks that the SD card is never unmounted under a FatFs user (HTTP SD handlers, the button's file scan). Use when a change touches main/sd_card.c, main/sd_card.h, the SD handlers in main/http_api.c, slr_play_toggle_default in main/slr_play.c, main/button.c or main/http_util.c.
---

# verify-sd-users

## Promise

1. `esp_vfs_fat_sdcard_unmount` (in `sd_card_unmount`, `main/sd_card.c`) never runs while an `sd_card_acquire()` has returned true and its `sd_card_release()` has not run. Harm: the FatFs volume, its VFS context and lock are freed under a running `fread`/`fwrite`/`readdir`, a crash that can land before `config_factory_reset()`.
2. An acquire whose `s_users` increment came after the unmounter's compare-exchange never does a FatFs call (it sees the state is not mounted, backs out, returns false).
3. When the unmounter's wait for `s_users == 0` ends (`SD_USERS_WAIT_MS`) with users left, it does not unmount: `s_state` goes to unmounted with the VFS still mounted (memory-safe, like a power cut). Expected by design, not a bug.

Intent: the header comment of `sd_card_acquire` in `main/sd_card.h`, and plan 004's design (commits `52b0bbd` and `4300636`, merged in `7f5c9ee`): `sd_card_acquire` increments `s_users` before it loads `s_state`, and `sd_card_unmount`'s compare-exchange comes before its first load of `s_users`, both sequentially consistent (never `memory_order_relaxed`), so either the acquirer sees that the unmount has begun and backs out, or the unmounter sees the count. `s_users` stays in internal RAM (never `EXT_RAM_BSS_ATTR`: the Xtensa atomic instruction does not work on PSRAM). `u` comes from the wait loop's last load, so an acquirer that backs out between two loads cannot turn a finished wait into a skip. Users left after `SD_USERS_WAIT_MS` make the board restart without unmounting: memory-safe (nothing is freed), like a power cut during that call.

## Run

`sh verification/sd-users/check.sh` first (about 1 min; Java 11+, `TLA2TOOLS_JAR` optional). One cfg at a time: `sh verification/sd-users/run.sh verification/sd-users/SdUsers.tla verification/sd-users/<cfg>.cfg`.

| cfg | expected | time |
|---|---|---|
| P1 | exit 0 (promise 1, `Inv1`) | seconds |
| P2 | exit 0 (promise 2, `Inv2`) | seconds |
| P3 | exit 0 (promise 3, `Inv3`) | seconds |
| W3 | exit 12, `Invariant NoTimeout is violated` (the timeout branch is reachable; a witness, expected by design) | seconds |
| M1a, M1b | exit 12, `Inv1` / `Inv2` (mutant: acquire skips its state check) | seconds |
| M2 | exit 12, `Inv1` (mutant: no wait for `s_users`) | seconds |
| M3, M3b | exit 12, `Inv1` / `Inv3` (mutant: unmount after the timeout) | seconds |
| M4 | exit 12, `Inv1` (mutant: acquire loads the state before it increments) | seconds |

The M cfgs are mutants of the guards; they must stay violated (they show the properties can fail).

## When the code changes

Diff the covered files against the sync commit, update each affected action from the code, rerun. Replay a new violation against the real code before believing it. Never weaken a property, a bound or the model. Code that touches `/sdcard` outside the player and recorder tasks must sit between `sd_card_acquire()` and `sd_card_release()`, and must never reach `sd_card_unmount` while holding one.

## Model map

| Action | Code | Atomic unit | Guarded state |
|---|---|---|---|
| Start, Finish | a task begins a round as user or unmounter | none | none |
| AcqInc | `sd_card_acquire`, the `atomic_fetch_add` (`main/sd_card.c`) | one atomic add | s_users |
| AcqLoad | `sd_card_acquire`, the `atomic_load` of `s_state` and its test | one atomic load | s_users |
| AcqBack | `sd_card_acquire`, the back-out `atomic_fetch_sub` | one atomic sub | s_users |
| FsEnd | the FatFs calls between acquire and release (`sd_list/get/put/delete` in `main/http_api.c`, the scan in `slr_play_toggle_default`) | any number of steps (one state) | none |
| Release | `sd_card_release` | one atomic sub | s_users |
| Cas | `sd_card_unmount`, the compare-exchange; a loser goes to Lose | one atomic CAS | s_state |
| Lose | `sd_card_unmount`, the second caller's wait loop | one load per step | s_state |
| WaitLoad, WaitDecide | `sd_card_unmount`, the `s_users` wait loop and its end at `SD_USERS_WAIT_MS` | one atomic load per step; the timeout is a free choice | s_users |
| Skip | `sd_card_unmount`, the `!u` branch (no unmount) | one store | s_state |
| Free, SetU | `esp_vfs_fat_sdcard_unmount`, then the store of the unmounted state | two steps | s_state |

## Bounds and assumptions

Three actors: the HTTP task (user only), the button task (a user or an unmounter, one at a time) and the reboot task (unmounter only; `reboot_task` in `main/http_util.c`, created by `http_schedule_reboot`). Three rounds per actor. Atomics are sequentially consistent (`stdatomic.h` default). The player and recorder tasks are excluded (stopped before the wait), as is `slr_rec_start` (holds the recorder lock that `slr_rec_stop` takes first). The unmounter's earlier stops are assumed to have returned true; a false there is the same skip as Skip. Every unmount goes through `http_restart_now` (`main/http_util.c`), whose first caller alone unmounts, so at most one unmounter runs per boot and the model's two are a superset. That caller is the reboot task, the button task (factory reset), or, when the reboot task cannot be created, the httpd task that called `http_schedule_reboot`; none holds a guard, so each acts as an unmounter actor. The per-chunk `sd_card_is_mounted()` checks in the handlers are not modelled: they shorten the wait, not the safety. An FS call may last any number of steps, so a stalled client is covered.

## Not covered

Memory ordering below sequential consistency; the player and recorder tasks; a new FatFs user that forgets the guard (a code review item); a double or missing release (the sd-users model cannot see handler wrappers: check each handler releases once); the order of a restart and a factory reset's NVS erase (one owner in `http_restart_now`; modelled by the verify-restart skill). The upload recovery `sd_replace_recover` in `sd_card_init` (`main/sd_card.c`) makes FatFs calls without the guard, before `s_state` becomes `SD_MOUNTED`: no unmount can free the volume until then. The ones in `sd_put` and `sd_delete` run under the guard. A new writer in a file git does not track is not covered.

## Coverage

Covered files: `main/sd_card.c`, `main/sd_card.h`, `main/http_api.c`, `main/slr_play.c`, `main/button.c`, `main/http_util.c`. Functions: `sd_card_acquire`, `sd_card_release`, `sd_card_unmount`, `sd_ready` and the four SD handler pairs, `slr_play_toggle_default`, `http_restart_now` (the only caller of `sd_card_unmount`, also for a factory reset), `reboot_task`. Sync commit `f50d8427b31b478117090016bfea439e517d95d5`. `check.sh` also fails when the set of files that mention `s_users`, `sd_card_acquire`, `sd_card_release`, `SD_USERS_WAIT_MS`, `sd_card_unmount`, `http_restart_now` or `http_schedule_` (both schedule functions) changes (the verify-slr-rec skill mentions `s_users`, `sd_card_acquire` and `sd_card_release` at the sync commit).

## Changing the promise on purpose

Record the old and new wording here with the evidence (a commit; `plans/` is not tracked, so quote a plan rather than cite it) before editing the model.
