#!/bin/sh
# Tests for dispatch groups (seed, and the self-hosted compiler when truck2 exists): `dispatch { }` (one at a time) and
# `dispatch ALL { }` (simultaneous). The self-hosted compiler does not know the
# feature in both compilers; run_tests.sh also compares them on this corpus.
cd "$(dirname "$0")"
[ -x ./truck ] || { echo "build the seed first (./build.sh)"; exit 2; }
fail=0

./truck tests/dispatch/groups.truck -o /tmp/truck_dsp || { echo "COMPILE-FAIL groups"; exit 1; }
s=$(date +%s%N); out=$(/tmp/truck_dsp); rc=$?; e=$(date +%s%N)
ms=$(( (e - s) / 1000000 ))
want="first
second
third
joined: 66
rounds: 22"
[ "$out" = "$want" ] && [ $rc = 0 ] || { echo "OUTPUT-FAIL groups (rc=$rc)"; echo "$out"; fail=1; }
# three 300 ms jobs + 3 x 20 ms rounds: ~360 ms in parallel, ~960 ms if serialized
[ $ms -lt 700 ] || { echo "NOT-PARALLEL: ${ms} ms (expected < 700)"; fail=1; }

for f in tests/dispatch/errors/E0*.truck tests/dispatch/errors/all_bad_calls.truck; do
  code=$(basename "$f" | sed -n 's/^\(E0[0-9][0-9]\)_.*/\1/p')
  msg=$(./truck "$f" -o /tmp/truck_dsp_err 2>&1)
  [ -z "$code" ] && code="error"
  echo "$msg" | grep -q "$code" || { echo "MISSING $code for $f"; fail=1; }
done
./truck tests/dispatch/errors/seq_deliver_ok.truck -o /tmp/truck_dsp_ok || { echo "seq deliver should compile"; fail=1; }

# same programs through the self-hosted compiler: identical behavior
if [ -x ./truck2 ]; then
  ./truck2 tests/dispatch/groups.truck -o /tmp/truck_dsp2 || { echo "SELF COMPILE-FAIL groups"; fail=1; }
  s2=$(date +%s%N); out2=$(/tmp/truck_dsp2); e2=$(date +%s%N); ms2=$(( (e2 - s2) / 1000000 ))
  [ "$out2" = "$want" ] || { echo "SELF OUTPUT-FAIL groups"; fail=1; }
  [ $ms2 -lt 700 ] || { echo "SELF NOT-PARALLEL: ${ms2} ms"; fail=1; }
  for f in tests/dispatch/errors/E0*.truck; do
    a=$(./truck "$f" --dump-diags 2>&1); b=$(./truck2 "$f" --dump-diags 2>&1)
    [ "$a" = "$b" ] || { echo "SELF DIAG MISMATCH $f"; fail=1; }
  done
  echo "self-hosted: same output, parallel (${ms2} ms), same diagnostics"
fi

[ $fail = 0 ] && echo "dispatch: groups run in order / in parallel (${ms} ms), diagnostics OK" || echo "dispatch: FAILURES"
exit $fail
