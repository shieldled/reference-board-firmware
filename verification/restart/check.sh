#!/bin/sh
# Copyright (c) 2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
# Checks the Restart model against the code it describes. Exit 0 ok, 1 mismatch, 69 a check did not run.
cd "$(git rev-parse --show-toplevel)" || exit 1
SYNC=3c5e52c873d69a4fc815b2f7b2d536066d070eed
D=verification/restart
fail=0

# 1. covered files unchanged since the sync commit
while read -r f h; do
  [ "$(git hash-object "$f")" = "$h" ] || { echo "$f: changed since $SYNC"; fail=1; }
done <<LIST
main/http_util.c 22655763afc1b8b75b4f11e4e210209c7e681abf
main/http_util.h 2d71019a94523026e75bc28d10639180f8096cdb
main/button.c 30a03b8773f6c4c3ab88ba7a63156b6ae4bbe5eb
main/http_api.c 2725f9c314206f37f2de10a6a4ce26d1e73ca6d5
LIST

# 2. no other tracked file mentions the restart and erase calls
for id in esp_restart nvs_flash_erase config_factory_reset s_restart_owned http_restart_now http_schedule_reboot http_schedule_factory_reset; do
  now=$(git grep --no-color -l -F -e "$id" -- . ':(exclude)verification/' ':(exclude).claude/skills/verify-restart' | sort | tr '\n' ' ')
  old=$(git grep --no-color -l -F -e "$id" "$SYNC" -- . ':(exclude)verification/' ':(exclude).claude/skills/verify-restart' | sed "s/^$SYNC://" | sort | tr '\n' ' ')
  [ "$now" = "$old" ] || { echo "$id: files changed since $SYNC"; fail=1; }
done
[ "$fail" = 0 ] || exit 1

# 3. the model checks
rc=0
run() { # cfg expected(holds|violated) pattern
  out=$(sh "$D/run.sh" "$D/Restart.tla" "$D/$1.cfg" 2>&1); e=$?
  case $e in
    0) got=holds ;;
    11|12|13|14) if echo "$out" | grep -q "$3"; then got=violated; else got="other-violation"; fi ;;
    *) got=not-run ;;
  esac
  if [ "$got" = "not-run" ]; then echo "$1: expected $2, got not-run"; [ "$rc" = 1 ] || rc=69
  elif [ "$got" != "$2" ]; then echo "$1: expected $2, got $got"; rc=1
  else echo "$1: $got"; fi
}
run P1 holds "Invariant NoCut is violated"
run P2 holds "Invariant Honoured is violated"
run P3 holds "Invariant OneOwner is violated"
run W1 violated "Invariant Strict is violated"
run M1 violated "Invariant NoCut is violated"
run M2 violated "Invariant Honoured is violated"
run M3 violated "Invariant Honoured is violated"
run M4 violated "Invariant OneOwner is violated"
run M5 violated "Invariant Honoured is violated"
exit $rc
