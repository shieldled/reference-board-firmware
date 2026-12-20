#!/bin/sh
# Copyright (c) 2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
# Checks the SlrPlay model against the code it describes. Exit 0 ok, 1 mismatch, 69 a check did not run.
cd "$(git rev-parse --show-toplevel)" || exit 1
SYNC=3c5e52c873d69a4fc815b2f7b2d536066d070eed
D=verification/slr-play
fail=0

# 1. covered files unchanged since the sync commit
while read -r f h; do
  [ "$(git hash-object "$f")" = "$h" ] || { echo "$f: changed since $SYNC"; fail=1; }
done <<LIST
main/slr_play.c fc3e0d0e6acbf3134a09a6098929966d1f6fd8ef
main/slr_play.h bd840b3a1354b91181c3be9d00f7b7ffd545128e
main/leds.c f88406c584608ade015194c1505efd1195c0b318
main/leds.h 8c93ce8012fff51a2cae818f0e693fe7c6afefb1
main/config.c c7c54cb7dd91d1ece1adab5d2cb409ecaee4bc6c
main/config.h 5d2a4ebafb5f5196c76542ba990044187f0838cc
main/sd_card.c 3474fc924152b0c5ff36b1ebfb2313aa441e5538
main/slr_rec.c 84eb9ec84a9756cf1acd8c42f038ecdee19200aa
main/slr_files.c 0cc269de477a8bacccfe823c5535cb347e67395e
main/slr_files.h 65cd89f3d59f24e39b3ea277a8185fa82356451d
main/http_api.c 2725f9c314206f37f2de10a6a4ce26d1e73ca6d5
main/button.c 30a03b8773f6c4c3ab88ba7a63156b6ae4bbe5eb
main/sd_replace.c 5cf49dd6bef8446d69338a0803f42661411b51f0
LIST

# 2. no other tracked file mentions the guarded state
while IFS='|' read -r id files; do
  now=$(git grep --no-color -l -F -e "$id" -- . ':(exclude)verification/' ':(exclude).claude/skills/verify-slr-play' ':(exclude).claude/skills/verify-slr-rec' | sort | tr '\n' ' ')
  old=$(git grep --no-color -l -F -e "$id" "$SYNC" -- . ':(exclude)verification/' ':(exclude).claude/skills/verify-slr-play' ':(exclude).claude/skills/verify-slr-rec' | sed "s/^$SYNC://" | sort | tr '\n' ' ')
  [ "$now" = "$old" ] || { echo "$id: files changed since $SYNC"; fail=1; }
done <<LIST
s_playback|
SLR_USER_PLAY|
leds_publish_playback|
leds_set_playback|
config_update_apply|
slr_play_stop|
slr_play_start|
LIST
[ "$fail" = 0 ] || exit 1

# 3. the model checks
rc=0
run() { # cfg expected(holds|violated) pattern
  out=$(sh "$D/run.sh" "$D/SlrPlay.tla" "$D/$1.cfg" 2>&1); e=$?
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
run P4w violated "Invariant Inv4w is violated"
run P5 holds "Invariant Inv5 is violated"
run P6 holds "Invariant Inv6 is violated"
run P7 holds "Invariant Inv7 is violated"
run P8 holds "Invariant Inv8 is violated"
exit $rc
