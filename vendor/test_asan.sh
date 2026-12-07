#!/bin/sh
# Memory-safety check (LCS testing requirements: no double-free, no leak, no
# use-after-free): every custody/lvc runtime program is built with
# AddressSanitizer + LeakSanitizer from the IR of both compilers and must run
# exactly like the plain binary (same stdout, same exit code) with no
# Sanitizer report. Needs clang (IR -> object) and gcc (libasan); skipped
# when either is missing.
cd "$(dirname "$0")"
command -v clang >/dev/null 2>&1 || { echo "asan: clang not found, skipped"; exit 0; }
command -v gcc >/dev/null 2>&1 || { echo "asan: gcc not found, skipped"; exit 0; }
[ -x ./truck2 ] || { echo "build truck2 first (./run_tests.sh does it)"; exit 2; }
fail=0
for f in tests/custody/*.truck tests/lvc/*.truck demo.truck example.truck stdtest.truck; do
  [ -f "$f" ] || continue
  ./truck "$f" -o /tmp/asan_plain.bin > /dev/null 2>&1 || { echo "SEED-FAIL $f"; fail=1; continue; }
  /tmp/asan_plain.bin > /tmp/asan_plain.txt 2>&1
  prc=$?
  for cc in truck truck2; do
    ./$cc "$f" --emit-ll -o /tmp/asan.ll > /dev/null 2>&1 || { echo "EMIT-FAIL $cc $f"; fail=1; continue; }
    clang -fsanitize=address -fno-omit-frame-pointer -O1 -c /tmp/asan.ll -o /tmp/asan.o > /dev/null 2>&1 || { echo "CLANG-FAIL $cc $f"; fail=1; continue; }
    gcc -fsanitize=address /tmp/asan.o -o /tmp/asan.bin > /dev/null 2>&1 || { echo "LINK-FAIL $cc $f"; fail=1; continue; }
    ASAN_OPTIONS=detect_leaks=1 /tmp/asan.bin > /tmp/asan_out.txt 2>&1
    rc=$?
    if [ "$rc" != "$prc" ] || ! cmp -s /tmp/asan_out.txt /tmp/asan_plain.txt || grep -q "Sanitizer" /tmp/asan_out.txt; then
      echo "ASAN $cc $f (exit $rc, plain $prc)"; head -8 /tmp/asan_out.txt; fail=1
    fi
  done
done
[ $fail = 0 ] && echo "asan: no leaks / invalid frees in custody and lvc tests" || echo "asan: FAILURES"
exit $fail
