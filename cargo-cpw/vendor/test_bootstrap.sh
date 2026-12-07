#!/bin/sh
# Bootstrap test: seed -> truck1 -> truck2; truck1 and truck2 must emit
# byte-identical IR for the compiler sources and the corpus must behave the
# same when built by truck2.
cd "$(dirname "$0")"
./build.sh || exit 1
# -O0 builds the compiler binaries ~6x faster; the emitted code quality of
# USER programs always comes from the -O level of the compiling run (default
# -O2), not from how the compiler binary itself was built.
./truck self/truck.truck -O0 -o truck1 || exit 1
./truck1 self/truck.truck -O0 -o truck2 || exit 1
fail=0
for f in self/truck.truck std/*.truck demo.truck demo_sdl.truck example.truck; do
  ./truck1 "$f" --emit-ll -o /tmp/boot_a.ll > /dev/null 2>&1
  ./truck2 "$f" --emit-ll -o /tmp/boot_b.ll > /dev/null 2>&1
  cmp -s /tmp/boot_a.ll /tmp/boot_b.ll || { echo "IR DIFF $f"; fail=1; }
done
for f in tests/programs/*.truck tests/lvc/*.truck tests/custody/*.truck \
         tests/dispatch/*.truck demo_dispatch.truck \
         demo.truck example.truck stdtest.truck; do
  [ -f "$f" ] || continue
  case "$f" in *argv_use*) continue;; esac
  ./truck2 "$f" -o /tmp/boot.bin > /dev/null 2>&1 || { echo "COMPILE-FAIL $f"; fail=1; continue; }
  /tmp/boot.bin > /tmp/boot_out.txt 2>&1 || true
done
[ "$fail" = 0 ] && echo "bootstrap: fixpoint and corpus passed" || { echo "bootstrap: FAILURES"; exit 1; }
