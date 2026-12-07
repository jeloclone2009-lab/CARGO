#!/bin/sh
# Tests for std/ml (losses, tape AD gradient check, XOR training with AdamW,
# checkpoint save/load/resume, memory budgets): roadmap Phase 5 acceptance
# criteria — gradients pass numerical verification, training reduces loss,
# training resumes from a checkpoint, inference loads an exported model.
cd "$(dirname "$0")"
[ -x ./truck ] || { echo "build the seed first (./build.sh)"; exit 2; }
fail=0
for f in tests/ml/*.truck; do
  ./truck "$f" -o /tmp/truck_ml_a -lm -l:libatomic.so.1 > /tmp/truck_ml_ca.txt 2>&1 \
    || { echo "COMPILE-FAIL $f"; cat /tmp/truck_ml_ca.txt; fail=1; continue; }
  /tmp/truck_ml_a > /tmp/truck_ml_a.txt 2>&1; ra=$?
  [ $ra = 0 ] || { echo "RUN-FAIL $f (rc=$ra)"; cat /tmp/truck_ml_a.txt; fail=1; }
  grep -q "all ok" /tmp/truck_ml_a.txt || { echo "ASSERT-FAIL $f"; cat /tmp/truck_ml_a.txt; fail=1; }

  if [ -x ./truck2 ]; then
    ./truck2 "$f" -o /tmp/truck_ml_b -lm -l:libatomic.so.1 > /tmp/truck_ml_cb.txt 2>&1 \
      || { echo "SELF COMPILE-FAIL $f"; cat /tmp/truck_ml_cb.txt; fail=1; continue; }
    /tmp/truck_ml_b > /tmp/truck_ml_b.txt 2>&1; rb=$?
    if ! cmp -s /tmp/truck_ml_a.txt /tmp/truck_ml_b.txt || [ "$ra" != "$rb" ]; then
      echo "SELF BEHAVIOR $f (rc $ra/$rb)"; fail=1
    fi
  fi
done

if [ -x ./truck2 ]; then
  for m in std/ml/losses.truck std/ml/autodiff.truck std/ml/optimizers.truck std/ml/training.truck std/ml/checkpoint.truck; do
    ./truck "$m" --dump-diags > /tmp/truck_ml_da.txt 2>&1; ta=$?
    ./truck2 "$m" --dump-diags > /tmp/truck_ml_db.txt 2>&1; tb=$?
    if ! cmp -s /tmp/truck_ml_da.txt /tmp/truck_ml_db.txt || [ "$ta" != "$tb" ]; then
      echo "SELF DUMP $m"; fail=1
    fi
  done
fi

[ $fail = 0 ] && echo "ml: all suites pass" || echo "ml: FAILURES"
exit $fail
