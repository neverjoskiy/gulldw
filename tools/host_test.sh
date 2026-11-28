#!/usr/bin/env bash
# Runs the pure-logic unit tests with the host g++ (no PS4 SDK required).
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
g++ -std=gnu++17 -O1 -Wall -o /tmp/gulldw_host_test \
    "$DIR/host_test.cpp" "$DIR/../source/util.cpp" "$DIR/../source/json.cpp"
/tmp/gulldw_host_test
