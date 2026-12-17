#!/bin/sh
# Checks the SlrPlay model against the code it describes. Exit 0 ok, 1 mismatch, 69 a check did not run.
cd "$(git rev-parse --show-toplevel)" || exit 1
SYNC=40d9391d93ca24d16cac2713e936ab6a4eaed5a9
D=verification/slr-play
fail=0

# 1. covered files unchanged since the sync commit
while read -r f h; do
  [ "$(git hash-object "$f")" = "$h" ] || { echo "$f: changed since $SYNC"; fail=1; }
done <<LIST
main/slr_play.c 1eebe706795d2e64767b7bbb196ad6a6ff300b2a
main/slr_play.h bd840b3a1354b91181c3be9d00f7b7ffd545128e
main/leds.c 820ed4e2d82152fde57b5bba5280e5340fccbc04
main/leds.h c5d0084ced78d099f26fc989afa62d3b1248e2a2
main/config.c e882f148fd6b1575d44c16e2a8dd91c803791966
main/config.h 47dd7edbba90eed620360ae8ffb130bdbf98cbf5
main/sd_card.c b395a407894e04b43b81a9212097207676219970
main/slr_rec.c 903c1673c805b45adcaa7a464dbc9c3a00fe95c7
main/slr_files.c 8f96af7aa200cc701c655f49f3c66a455d687ab1
main/slr_files.h 65cd89f3d59f24e39b3ea277a8185fa82356451d
main/http_api.c 9e4241656a1d7445584ef910ba6b5df6d5168498
main/button.c 12ba4148a295ef689836343ecd8d146ad60bd67e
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
