#!/bin/sh
# Checks the SlrPlay model against the code it describes. Exit 0 ok, 1 mismatch, 69 a check did not run.
cd "$(git rev-parse --show-toplevel)" || exit 1
SYNC=5f824eecec6261c451f950716122989a4a1e1ce8
D=verification/slr-play
fail=0

# 1. covered files unchanged since the sync commit
while read -r f h; do
  [ "$(git hash-object "$f")" = "$h" ] || { echo "$f: changed since $SYNC"; fail=1; }
done <<LIST
main/slr_play.c fc3e0d0e6acbf3134a09a6098929966d1f6fd8ef
main/slr_play.h bd840b3a1354b91181c3be9d00f7b7ffd545128e
main/leds.c 820ed4e2d82152fde57b5bba5280e5340fccbc04
main/leds.h c5d0084ced78d099f26fc989afa62d3b1248e2a2
main/config.c 5ad9aa25683ba10a786484583f436dde1953c6d4
main/config.h 74ce2af021e98f9c1c683be32f461a9369c2a18c
main/sd_card.c 3474fc924152b0c5ff36b1ebfb2313aa441e5538
main/slr_rec.c 903c1673c805b45adcaa7a464dbc9c3a00fe95c7
main/slr_files.c 8f96af7aa200cc701c655f49f3c66a455d687ab1
main/slr_files.h 65cd89f3d59f24e39b3ea277a8185fa82356451d
main/http_api.c ec1d15ec841abf7ba0ce68415755a866f9e68bae
main/button.c 12ba4148a295ef689836343ecd8d146ad60bd67e
main/sd_replace.c ce1ceff9a028fe0aac6629b07f13d86e0227cc87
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
