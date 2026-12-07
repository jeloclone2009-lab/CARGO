#!/bin/sh
# Differential fuzzing: seed vs truck2, all four dump modes.
# usage: ./test_fuzz.sh [rounds] [seed]
set -e
cd "$(dirname "$0")"
[ -x ./truck2 ] || { echo "build truck2 first (./run_tests.sh does it)"; exit 2; }
python3 tests/fuzz.py "${1:-200}" "${2:-1}"
