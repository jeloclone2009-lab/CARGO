#!/bin/sh
# Build CARGO from source with the bundled Logistics compiler.
set -e
cd "$(dirname "$0")"
TRUCK=./vendor/truck
mkdir -p build
$TRUCK src/main.truck        -I vendor -I src -lm -o build/cargo
$TRUCK tests/test_all.truck  -I vendor -I src -lm -o build/test_all
$TRUCK tests/cpw_test.truck  -I vendor -I src -lm -o build/cpw_test
$TRUCK tests/grad_test.truck -I vendor -I src -lm -o build/grad_test
echo "built: build/cargo build/test_all build/cpw_test build/grad_test"
