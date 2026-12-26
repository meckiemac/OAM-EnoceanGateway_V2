#!/bin/sh
# Host-Tests ohne Hardware und ohne PlatformIO, braucht nur einen C++17-Compiler.
set -e
cd "$(dirname "$0")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
${CXX:-c++} -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined -o "$out/test_a52004" test_a52004.cpp
"$out/test_a52004"
