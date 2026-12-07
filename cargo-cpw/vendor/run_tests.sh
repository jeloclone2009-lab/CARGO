#!/bin/sh
# Full regression: build the seed, bootstrap the self-hosted compiler, compare
# every dump mode on the whole corpus, then compare program behavior.
cd "$(dirname "$0")"

./build.sh || exit 1
# -O0 builds the compiler binaries ~6x faster; it does not affect the quality
# of the code they emit (user programs always compile at the same -O level).
./truck self/truck.truck -O0 -o truck1 || exit 1
./truck1 self/truck.truck -O0 -o truck2 || exit 1

echo "== dump modes =="
fail=0
for f in demo.truck example.truck stdtest.truck \
         self/*.truck std/*.truck tests/programs/*.truck tests/lvc/*.truck \
         tests/custody/*.truck tests/errors/*.truck tests/lvc/errors/*.truck \
         tests/custody/errors/*.truck tests/dispatch/*.truck tests/dispatch/errors/*.truck \
         demo_dispatch.truck; do
  [ -f "$f" ] || continue
  for mode in --dump-tokens --dump-ast --dump-diags --dump-typed; do
    ./truck "$f" "$mode" > /tmp/truck_a.txt 2>&1; ra=$?
    ./truck2 "$f" "$mode" > /tmp/truck_b.txt 2>&1; rb=$?
    if ! cmp -s /tmp/truck_a.txt /tmp/truck_b.txt || [ "$ra" != "$rb" ]; then
      echo "MISMATCH $f $mode (seed=$ra self=$rb)"
      fail=1
    fi
  done
done

echo "== behavior =="
for f in tests/programs/*.truck tests/lvc/*.truck tests/custody/*.truck \
         tests/dispatch/*.truck demo_dispatch.truck \
         demo.truck example.truck stdtest.truck; do
  [ -f "$f" ] || continue
  case "$f" in *argv_use*) continue;; esac
  ./truck "$f" -o /tmp/truck_seed.bin > /tmp/truck_ca.txt 2>&1 || { echo "COMPILE-FAIL $f"; fail=1; continue; }
  ./truck2 "$f" -o /tmp/truck_self.bin > /tmp/truck_cb.txt 2>&1 || { echo "COMPILE-FAIL $f"; fail=1; continue; }
  /tmp/truck_seed.bin > /tmp/truck_oa.txt 2>&1; ea=$?
  /tmp/truck_self.bin > /tmp/truck_ob.txt 2>&1; eb=$?
  if ! cmp -s /tmp/truck_oa.txt /tmp/truck_ob.txt || [ "$ea" != "$eb" ]; then
    echo "BEHAVIOR $f (exit $ea/$eb)"
    fail=1
  fi
done

if [ "$fail" = 0 ]; then
  echo "all comparisons passed"
else
  echo "FAILURES"
  exit 1
fi
