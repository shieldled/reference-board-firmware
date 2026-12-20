---
name: verify-restart
description: Model-checks that no restart cuts a factory reset's NVS erase short, that an erase asked for during a restart is still performed, and that one task owns the restart. Use when a change touches http_restart_now, http_schedule_reboot or http_schedule_factory_reset in main/http_util.c, main/http_util.h, the factory reset in main/button.c or h_factory_reset in main/http_api.c, or adds any call that restarts the chip or erases NVS.
---

# verify-restart

## Promise

1. **NoCut**: after boot, `esp_restart` never runs while `config_factory_reset` (`nvs_flash_erase`, `main/config.c`) is inside its erase. Harm: a cut erase leaves some NVS pages intact, so the old device key, admin password or Wi-Fi credentials survive a reset whose purpose is that they do not.
2. **Honoured**: an erase requested before the owner's SD unmount has returned (the button's `http_restart_now(true)` exchange, or `http_schedule_factory_reset`'s `s_erase` store) is done before the restart. Harm: a 5 s hold or `POST /api/factory-reset` during a pending restart answers as reset but the board restarts unchanged.
3. **OneOwner**: at most one task wins the `s_restart_owned` exchange, so only one task unmounts, erases and restarts.

Intent: the header comment of `http_restart_now` in `main/http_util.h`, and the "Factory reset" section of `docs/partitions.md`.

## Run

`sh verification/restart/check.sh` first (about 1 min; Java 11+, `TLA2TOOLS_JAR` optional). One cfg at a time: `sh verification/restart/run.sh verification/restart/Restart.tla verification/restart/<cfg>.cfg`.

| cfg | expected | time |
|---|---|---|
| P1 NoCut | exit 0 | seconds |
| P2 Honoured | exit 0 | seconds |
| P3 OneOwner | exit 0 | seconds |
| W1 Strict (every erase request is honoured, whenever made) | exit 12, `Invariant Strict is violated`: documented limitation, expected by design | seconds |
| M1 (no owner exchange, the scheduled restart never erases: the old shape) | exit 12, NoCut | seconds |
| M2 (the owner erases only for its own request) | exit 12, Honoured | seconds |
| M3 (`s_erase` stored after the exchange) | exit 12, Honoured | seconds |
| M4 (the exchange split into a load and a store) | exit 12, OneOwner | seconds |
| M5 (`s_erase` loaded before the unmount) | exit 12, Honoured | seconds |

W1 is violated by design: a request whose store comes after the owner's load of `s_erase` is lost, the board restarts unreset and never half-erased. `docs/partitions.md` says so ("hold the button again"). M1-M5 are broken variants that must stay violated; they show the properties can fail.

## When the code changes

Diff the covered files against the sync commit, update each affected action from the code, rerun. Replay a new violation against the real code before believing it. Never weaken a property, a bound or the model.

## Model map

| Action | Code | Atomic unit | Guarded state |
|---|---|---|---|
| StartB | `main/button.c` (the `http_restart_now(true)` call), `main/http_util.c` `http_restart_now` first statement | `atomic_store(&s_erase, true)` | `s_erase` |
| StartF | `main/http_util.c` `http_schedule_factory_reset` | `atomic_store(&s_erase, true)`, request point of the HTTP reset | `s_erase` |
| StartR | `main/http_util.c` `reboot_task` (also `http_schedule_reboot`'s inline fallback on the httpd task) | local: enters `http_restart_now(false)` | none |
| XchgAtomic | `main/http_util.c` `http_restart_now` | `atomic_exchange(&s_restart_owned, true)` | `s_restart_owned` |
| Unm | `main/http_util.c` `http_restart_now` | the SD unmount, one abstract step (model: verify-sd-users) | unmounted flag |
| Ld, Br | `main/http_util.c` `http_restart_now` | `atomic_load(&s_erase)` | `s_erase` |
| EraseBegin, EraseEnd | `main/config.c` `config_factory_reset` | two steps inside `nvs_flash_erase` | erase state |
| Restart | `main/http_util.c` `http_restart_now` | `esp_restart` | the chip |
| Cas, Fin, Wait, After | the old code: unmount's compare-exchange and the loser's wait (`main/sd_card.c`) | mutant M1 only | unmount state |

## Bounds and assumptions

Four tasks, one run each: two reboot tasks (the second covers the `s_reboot_pending` guard in `http_schedule_reboot` being removed), the button task, and the HTTP reset followed by its reboot task. Atomics are sequentially consistent (`stdatomic.h` default). `s_reboot_pending` is not modelled: it only gates new requests (503) and `http_schedule_reboot`'s first-call-wins, and the owner exchange alone gives OneOwner. The SD unmount is one step; its own correctness is the verify-sd-users model. Parking losers never run again. After `esp_restart` nothing runs. A task may be absent (its first step never taken). `config_factory_reset` failing only logs and goes on to the restart; the model counts the erase as done when the call returns, failed or not. The boot-time erase in `config_init` runs alone before any task here and is out of scope.

## Not covered

Memory ordering below sequential consistency; a restart that does not go through `http_restart_now` (any new one is flagged by the name set, see Coverage); the `xTaskCreate` failure itself (its fallback is the same steps on the httpd task, which is the StartR action); the time between reset and the next boot. A new writer in a file git does not track is not covered.

## Coverage

Covered files: `main/http_util.c`, `main/http_util.h`, `main/button.c`, `main/http_api.c`. Functions: `http_restart_now`, `reboot_task`, `http_schedule_reboot`, `http_schedule_factory_reset`, the factory reset call in `act` (run by `button_task`), `h_factory_reset`. Sync commit `3c5e52c873d69a4fc815b2f7b2d536066d070eed`. `check.sh` also fails when the set of files that mention `esp_restart`, `nvs_flash_erase`, `config_factory_reset`, `s_restart_owned`, `http_restart_now`, `http_schedule_reboot` or `http_schedule_factory_reset` changes.

## Changing the promise on purpose

Cite the evidence for the new wording (the `http_restart_now` header comment and the "Factory reset" section of `docs/partitions.md`) and record the old and new text here.
