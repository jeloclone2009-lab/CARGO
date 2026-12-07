#!/bin/sh
# Tests for std/time.truck (clocks, dates, timers, sleep): behavior must be
# identical between the seed and the self-hosted compiler, and the fixed-point
# calendar assertions must hold absolutely (verified against the Gregorian
# calendar; see "Features to implement/time.MD").
cd "$(dirname "$0")"
[ -x ./truck ] || { echo "build the seed first (./build.sh)"; exit 2; }
fail=0
export TZ=UTC   # date_local.truck asserts local == UTC

for f in tests/time/*.truck; do
  ./truck "$f" -o /tmp/truck_time_a > /tmp/truck_time_ca.txt 2>&1 \
    || { echo "COMPILE-FAIL $f"; cat /tmp/truck_time_ca.txt; fail=1; continue; }
  /tmp/truck_time_a > /tmp/truck_time_a.txt 2>&1; ra=$?
  [ $ra = 0 ] || { echo "RUN-FAIL $f (rc=$ra)"; cat /tmp/truck_time_a.txt; fail=1; }
  grep -q "all ok" /tmp/truck_time_a.txt || { echo "ASSERT-FAIL $f"; cat /tmp/truck_time_a.txt; fail=1; }

  if [ -x ./truck2 ]; then
    ./truck2 "$f" -o /tmp/truck_time_b > /tmp/truck_time_cb.txt 2>&1 \
      || { echo "SELF COMPILE-FAIL $f"; cat /tmp/truck_time_cb.txt; fail=1; continue; }
    /tmp/truck_time_b > /tmp/truck_time_b.txt 2>&1; rb=$?
    if ! cmp -s /tmp/truck_time_a.txt /tmp/truck_time_b.txt || [ "$ra" != "$rb" ]; then
      echo "SELF BEHAVIOR $f (rc $ra/$rb)"; fail=1
    fi
  fi
done

# the demo exercises the walkthrough end to end (its clock lines vary, so only
# compile and run it)
./truck demo_time.truck -o /tmp/truck_time_demo > /tmp/truck_time_cd.txt 2>&1 \
  || { echo "COMPILE-FAIL demo_time.truck"; cat /tmp/truck_time_cd.txt; fail=1; }
/tmp/truck_time_demo > /tmp/truck_time_demo.txt 2>&1 || { echo "RUN-FAIL demo_time.truck"; fail=1; }
grep -q "date round trip: ok" /tmp/truck_time_demo.txt || { echo "DEMO-FAIL"; cat /tmp/truck_time_demo.txt; fail=1; }

# dump-mode parity on the new module (seed vs self-hosted)
if [ -x ./truck2 ]; then
  for mode in --dump-diags --dump-typed; do
    ./truck std/time.truck "$mode" > /tmp/truck_td_a.txt 2>&1; ta=$?
    ./truck2 std/time.truck "$mode" > /tmp/truck_td_b.txt 2>&1; tb=$?
    if ! cmp -s /tmp/truck_td_a.txt /tmp/truck_td_b.txt || [ "$ta" != "$tb" ]; then
      echo "SELF DIAG MISMATCH std/time.truck $mode"; fail=1
    fi
  done
  echo "self-hosted: time corpus behaves identically"
fi

[ $fail = 0 ] && echo "time: clocks, dates, timers, sleep, formatting all ok" || echo "time: FAILURES"
exit $fail
