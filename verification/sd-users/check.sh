#!/bin/sh
# Copyright (c) 2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
# Checks the SdUsers model against the code it describes. Exit 0 ok, 1 mismatch, 69 a check did not run.
cd "$(git rev-parse --show-toplevel)" || exit 1
SYNC=3c5e52c873d69a4fc815b2f7b2d536066d070eed
D=verification/sd-users
fail=0

# 1. covered files unchanged since the sync commit
while read -r f h; do
  [ "$(git hash-object "$f")" = "$h" ] || { echo "$f: changed since $SYNC"; fail=1; }
done <<LIST
main/sd_card.c 3474fc924152b0c5ff36b1ebfb2313aa441e5538
main/sd_card.h a5af614bb528eaf5620165395adb6ce883308723
main/http_api.c 2725f9c314206f37f2de10a6a4ce26d1e73ca6d5
main/slr_play.c fc3e0d0e6acbf3134a09a6098929966d1f6fd8ef
main/button.c 30a03b8773f6c4c3ab88ba7a63156b6ae4bbe5eb
main/http_util.c 22655763afc1b8b75b4f11e4e210209c7e681abf
LIST

# 2. no other tracked file mentions the guarded state
for id in s_users sd_card_acquire sd_card_release SD_USERS_WAIT_MS sd_card_unmount http_restart_now http_schedule_; do
  now=$(git grep --no-color -l -F -e "$id" -- . ':(exclude)verification/' ':(exclude).claude/skills/verify-sd-users' | sort | tr '\n' ' ')
  old=$(git grep --no-color -l -F -e "$id" "$SYNC" -- . ':(exclude)verification/' ':(exclude).claude/skills/verify-sd-users' | sed "s/^$SYNC://" | sort | tr '\n' ' ')
  [ "$now" = "$old" ] || { echo "$id: files changed since $SYNC"; fail=1; }
done
[ "$fail" = 0 ] || exit 1

# 3. the model checks
rc=0
run() { # cfg expected(holds|violated) pattern
  out=$(sh "$D/run.sh" "$D/SdUsers.tla" "$D/$1.cfg" 2>&1); e=$?
  case $e in
    0) got=holds ;;
    11|12|13|14) if echo "$out" | grep -q "$3"; then got=violated; else got="other-violation"; fi ;;
    *) got=not-run ;;
  esac
  if [ "$got" = "not-run" ]; then echo "$1: expected $2, got not-run"; [ "$rc" = 1 ] || rc=69
  elif [ "$got" != "$2" ]; then echo "$1: expected $2, got $got"; rc=1
  else echo "$1: $got"; fi
}
run P1 holds "Invariant Inv1 is violated"
run P2 holds "Invariant Inv2 is violated"
run P3 holds "Invariant Inv3 is violated"
run W3 violated "Invariant NoTimeout is violated"
run M1a violated "Invariant Inv1 is violated"
run M1b violated "Invariant Inv2 is violated"
run M2 violated "Invariant Inv1 is violated"
run M3 violated "Invariant Inv1 is violated"
run M3b violated "Invariant Inv3 is violated"
run M4 violated "Invariant Inv1 is violated"
exit $rc
