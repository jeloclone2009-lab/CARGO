#!/bin/sh
# Sema-only differential test: --dump-diags and --dump-typed must be identical
# between the seed and the self-hosted compiler.
cd "$(dirname "$0")"
[ -x ./truck2 ] || { echo "build truck2 first (./run_tests.sh does it)"; exit 2; }
fail=0
for f in tests/errors/*.truck tests/lvc/errors/*.truck tests/custody/errors/*.truck \
         tests/programs/*.truck tests/lvc/*.truck tests/custody/*.truck \
         tests/dispatch/*.truck tests/dispatch/errors/*.truck demo_dispatch.truck \
         self/*.truck std/*.truck demo.truck example.truck stdtest.truck; do
  [ -f "$f" ] || continue
  for mode in --dump-diags --dump-typed; do
    ./truck "$f" "$mode" > /tmp/sema_a.txt 2>&1; ra=$?
    ./truck2 "$f" "$mode" > /tmp/sema_b.txt 2>&1; rb=$?
    if ! cmp -s /tmp/sema_a.txt /tmp/sema_b.txt || [ "$ra" != "$rb" ]; then
      echo "MISMATCH $f $mode"; fail=1
    fi
  done
done
[ "$fail" = 0 ] && echo "sema: all comparisons passed" || { echo "sema: FAILURES"; exit 1; }
