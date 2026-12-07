#!/bin/sh
# Tests for std/numerics (scalar math, linalg, tensor, quantization):
# behavior must be identical between the seed and the self-hosted compiler,
# and every numerical assertion must hold absolutely (roadmap Part III).
cd "$(dirname "$0")"
[ -x ./truck ] || { echo "build the seed first (./build.sh)"; exit 2; }
fail=0
for f in tests/numerics/*.truck; do
  ./truck "$f" -o /tmp/truck_num_a -lm -l:libatomic.so.1 > /tmp/truck_num_ca.txt 2>&1 \
    || { echo "COMPILE-FAIL $f"; cat /tmp/truck_num_ca.txt; fail=1; continue; }
  /tmp/truck_num_a > /tmp/truck_num_a.txt 2>&1; ra=$?
  [ $ra = 0 ] || { echo "RUN-FAIL $f (rc=$ra)"; cat /tmp/truck_num_a.txt; fail=1; }
  grep -q "all ok" /tmp/truck_num_a.txt || { echo "ASSERT-FAIL $f"; cat /tmp/truck_num_a.txt; fail=1; }

  if [ -x ./truck2 ]; then
    ./truck2 "$f" -o /tmp/truck_num_b -lm -l:libatomic.so.1 > /tmp/truck_num_cb.txt 2>&1 \
      || { echo "SELF COMPILE-FAIL $f"; cat /tmp/truck_num_cb.txt; fail=1; continue; }
    /tmp/truck_num_b > /tmp/truck_num_b.txt 2>&1; rb=$?
    if ! cmp -s /tmp/truck_num_a.txt /tmp/truck_num_b.txt || [ "$ra" != "$rb" ]; then
      echo "SELF BEHAVIOR $f (rc $ra/$rb)"; fail=1
    fi
  fi
done

if [ -x ./truck2 ]; then
  for m in std/numerics/scalar.truck std/numerics/linalg.truck std/numerics/tensor.truck std/numerics/quant.truck; do
    for mode in --dump-diags --dump-typed; do
      ./truck "$m" "$mode" > /tmp/truck_nd_a.txt 2>&1; ta=$?
      ./truck2 "$m" "$mode" > /tmp/truck_nd_b.txt 2>&1; tb=$?
      if ! cmp -s /tmp/truck_nd_a.txt /tmp/truck_nd_b.txt || [ "$ta" != "$tb" ]; then
        echo "SELF DUMP $m $mode"; fail=1
      fi
    done
  done
fi

[ $fail = 0 ] && echo "numerics: all suites pass" || echo "numerics: FAILURES"
exit $fail
