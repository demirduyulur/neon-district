#!/bin/bash
# Checks the parts of the game that work without the engine. Needs only a C++ compiler.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
c++ -std=c++17 -Wall -Wextra -Werror "$here/frame_stats_test.cpp" -o "$out/frame_stats_test"
"$out/frame_stats_test"
