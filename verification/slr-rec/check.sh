#!/bin/sh
# Copyright (c) 2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
# Checks the SlrRec model against the code it describes. Exit 0 ok, 1 mismatch, 69 a check did not run.
cd "$(git rev-parse --show-toplevel)" || exit 1
SYNC=1d13af6520d053276d1699ddd2d8300a58f5ab61
D=verification/slr-rec
fail=0

# 1. covered files unchanged since the sync commit
while read -r f h; do
  [ "$(git hash-object "$f")" = "$h" ] || { echo "$f: changed since $SYNC"; fail=1; }
done <<LIST
main/slr_rec.c 84eb9ec84a9756cf1acd8c42f038ecdee19200aa
main/sd_card.c 3474fc924152b0c5ff36b1ebfb2313aa441e5538
main/slr_files.c 0cc269de477a8bacccfe823c5535cb347e67395e
main/slr_rec.h b6b7f0abb15df598f554c086f366341ebac85b23
main/slr_files.h 65cd89f3d59f24e39b3ea277a8185fa82356451d
LIST

# 2. no other tracked file mentions the guarded state
while IFS='|' read -r id files; do
  now=$(git grep --no-color -l -F -e "$id" -- . ':(exclude)verification/' ':(exclude).claude/skills/verify-slr-rec' | sort | tr '\n' ' ')
  old=$(git grep --no-color -l -F -e "$id" "$SYNC" -- . ':(exclude)verification/' ':(exclude).claude/skills/verify-slr-rec' | sed "s/^$SYNC://" | sort | tr '\n' ' ')
  [ "$now" = "$old" ] || { echo "$id: files changed since $SYNC"; fail=1; }
done <<LIST
s_stop_queued|
s_done_ticket|
s_gen|
SD_CLOSING|
atomic_store(&s_on|
s_work|
slr_files_set_busy|
LIST
[ "$fail" = 0 ] || exit 1

# 3. the model checks
rc=0
run() { # cfg expected(holds|violated) pattern
  out=$(sh "$D/run.sh" "$D/SlrRec.tla" "$D/$1.cfg" 2>&1); e=$?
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
run P3t violated "Invariant Inv3t is violated"
run P4 holds "Invariant Inv4 is violated"
run P5 holds "Invariant Inv5 is violated"
run P6 holds "Invariant Inv6 is violated"
exit $rc
