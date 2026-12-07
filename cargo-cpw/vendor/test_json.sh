#!/bin/sh
# JSON stdlib tests:
#   1. unit suite (types, navigation, escapes, strict errors, number text,
#      builders, round trips, depth limit) — pure parsing, no network
#   2. the same suite under the heapcheck preload: every allocation released
#   3. the demo program (json_smoke-style walkthrough)
cd "$(dirname "$0")"

fail=0

./truck tests/json_unit.truck -I. -o /tmp/truck_json_unit || { echo "json: compile failed"; exit 1; }
/tmp/truck_json_unit > /tmp/truck_json_out.txt 2>&1
rc=$?
cat /tmp/truck_json_out.txt
grep -q "json tests done, fails=0" /tmp/truck_json_out.txt || { echo "json: unit FAILED"; fail=1; }
[ "$rc" = 0 ] || { echo "json: unit exit $rc"; fail=1; }

# heap balance of the same suite
if command -v gcc >/dev/null 2>&1; then
  gcc -O2 -shared -fPIC tests/heapcheck.c -o /tmp/truck_heapcheck.so -ldl 2>/dev/null \
    && LD_PRELOAD=/tmp/truck_heapcheck.so /tmp/truck_json_unit > /tmp/truck_json_heap.txt 2>&1
  line=$(grep '^HEAPCHECK' /tmp/truck_json_heap.txt | tail -1)
  a=$(echo "$line" | sed 's/.*calloc=\([0-9]*\).*/\1/')
  fr=$(echo "$line" | sed 's/.*free=\([0-9]*\).*/\1/')
  if [ -z "$line" ] || [ "$a" != "$fr" ]; then
    echo "json: heap imbalance: $line"; fail=1
  fi
fi

# demo walkthrough
./truck demo_json.truck -I. -o /tmp/truck_json_demo || { echo "json: demo compile failed"; fail=1; }
/tmp/truck_json_demo > /tmp/truck_json_demo.txt 2>&1
drc=$?
head -5 /tmp/truck_json_demo.txt
grep -q "smoke ok" /tmp/truck_json_demo.txt || { echo "json: demo FAILED"; fail=1; }
[ "$drc" = 0 ] || { echo "json: demo exit $drc"; fail=1; }

[ "$fail" = 0 ] && echo "json: all tests passed" || { echo "json: FAILURES"; exit 1; }
