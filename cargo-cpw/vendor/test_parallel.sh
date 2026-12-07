#!/bin/sh
# Tests for std/parallel (threads, atomics, sync, chunked parallel-for,
# reductions): exact atomic counts, deterministic ordered reductions, and
# seed-vs-self behavioral parity (roadmap Part IV).
cd "$(dirname "$0")"
[ -x ./truck ] || { echo "build the seed first (./build.sh)"; exit 2; }
fail=0
for f in tests/parallel/*.truck; do
  ./truck "$f" -o /tmp/truck_par_a -lm -l:libatomic.so.1 > /tmp/truck_par_ca.txt 2>&1 \
    || { echo "COMPILE-FAIL $f"; cat /tmp/truck_par_ca.txt; fail=1; continue; }
  /tmp/truck_par_a > /tmp/truck_par_a.txt 2>&1; ra=$?
  [ $ra = 0 ] || { echo "RUN-FAIL $f (rc=$ra)"; cat /tmp/truck_par_a.txt; fail=1; }
  grep -q "all ok" /tmp/truck_par_a.txt || { echo "ASSERT-FAIL $f"; cat /tmp/truck_par_a.txt; fail=1; }

  if [ -x ./truck2 ]; then
    ./truck2 "$f" -o /tmp/truck_par_b -lm -l:libatomic.so.1 > /tmp/truck_par_cb.txt 2>&1 \
      || { echo "SELF COMPILE-FAIL $f"; cat /tmp/truck_par_cb.txt; fail=1; continue; }
    /tmp/truck_par_b > /tmp/truck_par_b.txt 2>&1; rb=$?
    if ! cmp -s /tmp/truck_par_a.txt /tmp/truck_par_b.txt || [ "$ra" != "$rb" ]; then
      echo "SELF BEHAVIOR $f (rc $ra/$rb)"; fail=1
    fi
  fi
done

if [ -x ./truck2 ]; then
  ./truck std/parallel.truck --dump-diags > /tmp/truck_pa.txt 2>&1; ta=$?
  ./truck2 std/parallel.truck --dump-diags > /tmp/truck_pb.txt 2>&1; tb=$?
  if ! cmp -s /tmp/truck_pa.txt /tmp/truck_pb.txt || [ "$ta" != "$tb" ]; then
    echo "SELF DUMP std/parallel.truck"; fail=1
  fi
fi

[ $fail = 0 ] && echo "parallel: all suites pass" || echo "parallel: FAILURES"
exit $fail
