#!/bin/sh
# Run every automated test suite. Exits non-zero on the first failure.
set -e
cd "$(dirname "$0")"
./build.sh
rc=0
./build/cpw_test  || rc=1
./build/grad_test || rc=1
./build/test_all  || rc=1
if [ $rc -eq 0 ]; then echo "ALL TEST SUITES PASSED"; else echo "TEST SUITES FAILED"; fi
exit $rc
