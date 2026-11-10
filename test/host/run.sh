#!/usr/bin/env bash
# Host unit tests for src/core.{h,cpp} (pure logic, no Arduino). Usage: test/host/run.sh
set -euo pipefail
cd "$(dirname "$0")/../.."
out=$(mktemp -d)
g++ -std=c++17 -Wall -Wextra -O1 -g -fsanitize=address,undefined -Isrc \
    src/core.cpp test/host/test_core.cpp -o "$out/test_core"
"$out/test_core"
