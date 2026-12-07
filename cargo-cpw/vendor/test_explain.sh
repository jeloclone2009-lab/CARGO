#!/bin/sh
# --explain parity: the seed and the self-hosted compiler must print the same
# text for every error code (the knowledge base lives in both, generated from
# scripts/gen_explain.py).
cd "$(dirname "$0")"
[ -x ./truck ] || { echo "build the seed first (./build.sh)"; exit 2; }
[ -x ./truck2 ] || { echo "build truck2 first (./run_tests.sh does it)"; exit 2; }
fail=0

# full list
./truck --explain > /tmp/expl_a.txt 2>&1; ra=$?
./truck2 --explain > /tmp/expl_b.txt 2>&1; rb=$?
if ! cmp -s /tmp/expl_a.txt /tmp/expl_b.txt || [ "$ra" != "$rb" ]; then
  echo "MISMATCH --explain list (rc $ra/$rb)"
  fail=1
fi
lines=$(grep -c '^  E0' /tmp/expl_a.txt)
[ "$lines" = "45" ] || { echo "expected 45 codes in the list, found $lines"; fail=1; }

# every code, both directions, plus unknown-code handling
for n in $(seq 1 49); do
  code=$(printf "E%03d" $n)
  ./truck --explain "$code" > /tmp/expl_a.txt 2>&1; ra=$?
  ./truck2 --explain "$code" > /tmp/expl_b.txt 2>&1; rb=$?
  if ! cmp -s /tmp/expl_a.txt /tmp/expl_b.txt || [ "$ra" != "$rb" ]; then
    echo "MISMATCH --explain $code (rc $ra/$rb)"
    fail=1
  fi
done
./truck --explain E999 > /tmp/expl_a.txt 2>&1; ra=$?
./truck2 --explain E999 > /tmp/expl_b.txt 2>&1; rb=$?
if ! cmp -s /tmp/expl_a.txt /tmp/expl_b.txt || [ "$ra" != "$rb" ]; then
  echo "MISMATCH --explain E999 (rc $ra/$rb)"
  fail=1
fi
[ "$ra" = "2" ] || { echo "unknown code must exit 2, got $ra"; fail=1; }

# the codes that actually exist in the seed's fail() calls must all be explained
missing=0
for code in $(grep -o 'fail("E0[0-9][0-9]"' truck.cpp | sed 's/fail("//;s/"//' | sort -u); do
  ./truck --explain "$code" 2>/dev/null | head -1 | grep -q "^$code: " || {
    echo "unexplained code $code"; missing=1;
  }
done
[ $missing = 0 ] || fail=1

[ $fail = 0 ] && echo "explain: all 45 codes match between seed and truck2" || echo "explain: FAILURES"
exit $fail
