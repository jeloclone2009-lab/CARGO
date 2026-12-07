#!/bin/sh
# Heap-balance check for the LCS runtime tests: every allocation the compiled
# program makes (calloc) must be released (free) before exit. An LD_PRELOAD
# counter (tests/heapcheck.c) is built with gcc and prepended to the -O0
# binaries produced by both compilers (no optimisation, so no allocation is
# elided and the counts are exact). Both compilers' binaries must also exit
# with the same code.
cd "$(dirname "$0")"
command -v gcc >/dev/null 2>&1 || { echo "heap: gcc not found, skipped"; exit 0; }
[ -x ./truck2 ] || { echo "build truck2 first (./run_tests.sh does it)"; exit 2; }
gcc -O2 -shared -fPIC tests/heapcheck.c -o /tmp/truck_heapcheck.so -ldl || { echo "heap: cannot build counter, skipped"; exit 0; }
fail=0
prc=""
for f in tests/custody/*.truck tests/lvc/*.truck; do
  [ -f "$f" ] || continue
  prc=""
  for cc in truck truck2; do
    ./$cc "$f" -O0 -o /tmp/truck_heap.bin > /dev/null 2>&1 || { echo "COMPILE-FAIL $cc $f"; fail=1; continue; }
    LD_PRELOAD=/tmp/truck_heapcheck.so /tmp/truck_heap.bin > /tmp/truck_heap_out.txt 2>&1
    rc=$?
    line=$(grep '^HEAPCHECK' /tmp/truck_heap_out.txt | tail -1)
    a=$(echo "$line" | sed 's/.*calloc=\([0-9]*\).*/\1/')
    fr=$(echo "$line" | sed 's/.*free=\([0-9]*\).*/\1/')
    if [ -z "$line" ] || [ "$a" != "$fr" ]; then
      echo "HEAP $cc $f (exit $rc): $line"; fail=1
    fi
    if [ -z "$prc" ]; then prc=$rc; elif [ "$prc" != "$rc" ]; then echo "EXIT-DIFF $f ($prc vs $rc)"; fail=1; fi
  done
done
[ $fail = 0 ] && echo "heap: every allocation in custody and lvc tests is released" || echo "heap: FAILURES"
exit $fail
