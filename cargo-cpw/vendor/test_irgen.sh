#!/bin/sh
# IR-generation test: the textual IR emitted by the self-hosted compiler must
# produce the same stdout and exit code as the seed's binary.
cd "$(dirname "$0")"
[ -x ./truck2 ] || { echo "build truck2 first (./run_tests.sh does it)"; exit 2; }
command -v clang >/dev/null 2>&1 || { echo "clang not found"; exit 2; }
fail=0
for f in tests/programs/*.truck tests/lvc/*.truck tests/custody/*.truck \
         tests/dispatch/*.truck demo_dispatch.truck \
         demo.truck example.truck stdtest.truck; do
  [ -f "$f" ] || continue
  case "$f" in *argv_use*) continue;; esac
  ./truck "$f" -o /tmp/ir_seed.bin > /dev/null 2>&1 || { echo "SEED-FAIL $f"; fail=1; continue; }
  ./truck2 "$f" --emit-ll -o /tmp/ir_self.ll > /dev/null 2>&1 || { echo "IR-FAIL $f"; fail=1; continue; }
  clang -O2 -c /tmp/ir_self.ll -o /tmp/ir_self.o > /dev/null 2>&1 || { echo "CLANG-FAIL $f"; fail=1; continue; }
  cc /tmp/ir_self.o -o /tmp/ir_self.bin > /dev/null 2>&1 || { echo "LINK-FAIL $f"; fail=1; continue; }
  /tmp/ir_seed.bin > /tmp/ir_a.txt 2>&1; ea=$?
  /tmp/ir_self.bin > /tmp/ir_b.txt 2>&1; eb=$?
  if ! cmp -s /tmp/ir_a.txt /tmp/ir_b.txt || [ "$ea" != "$eb" ]; then
    echo "BEHAVIOR $f (exit $ea/$eb)"; fail=1
  fi
done
[ "$fail" = 0 ] && echo "irgen: all comparisons passed" || { echo "irgen: FAILURES"; exit 1; }
