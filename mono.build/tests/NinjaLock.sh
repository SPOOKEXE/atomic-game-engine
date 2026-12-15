#!/usr/bin/env bash
# Builds a small tree while other Ninja commands hammer it, and checks that no
# object loses its recorded headers. See mono.build/NinjaLock.cmake.
set -euo pipefail
command -v flock >/dev/null || { echo "ninja-lock-check skipped - no flock"; exit 0; }
source_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd -P)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mkdir "$tmp/src"
echo '#pragma once' > "$tmp/src/shared.hpp"
for i in $(seq 200); do printf '#include <string>\n#include "shared.hpp"\nint f%s() { return %s; }\n' "$i" "$i" > "$tmp/src/f$i.cpp"; done
cat > "$tmp/CMakeLists.txt" <<CMAKE
cmake_minimum_required(VERSION 3.25)
project(lock CXX)
include("$source_root/mono.build/NinjaLock.cmake")
file(GLOB sources src/*.cpp)
add_library(all_of_it \${sources})
CMAKE
build="$tmp/build"
ninja="$build/mono-ninja-locked"
cmake -G Ninja -S "$tmp" -B "$build" >/dev/null
cmake --build "$build" -- -j 4 >/dev/null &
first=$!
# What a person or another agent does meanwhile. Configuring rewrites both logs.
while kill -0 "$first" 2>/dev/null; do
    cmake -S "$tmp" -B "$build" >/dev/null
    "$ninja" -C "$build" -t deps >/dev/null 2>&1
    sleep 0.1
done
wait "$first"
out=$("$ninja" -C "$build" -t deps 2>&1)
if grep -q 'recovering' <<<"$out" || [ "$(grep -c '(VALID)' <<<"$out")" != 200 ]; then
    echo "ninja-lock-check FAILED - objects lost their recorded headers"
    exit 1
fi
out=$(cmake --build "$build")
if ! grep -q 'no work to do' <<<"$out"; then
    echo "ninja-lock-check FAILED - an unchanged tree built again: $(tail -1 <<<"$out")"
    exit 1
fi
# Regenerating inside a build must not wait for the build's own lock.
touch "$tmp/CMakeLists.txt"
timeout 60 cmake --build "$build" >/dev/null
cmake --build "$build" | grep -q 'no work to do' || { echo "ninja-lock-check FAILED - a regenerated tree built again"; exit 1; }
# A log that holds one record twice, as two writers leave it, is mended by the
# next build and stays mended.
python3 - "$build/.ninja_deps" <<'PYTHON'
import struct, sys
data = open(sys.argv[1], "rb").read()
size, = struct.unpack_from("<I", data, 16)
open(sys.argv[1], "ab").write(data[16:20 + size])
PYTHON
cmake --build "$build" >/dev/null 2>&1
touch "$tmp/src/shared.hpp"
cmake --build "$build" >/dev/null 2>&1
cmake --build "$build" 2>&1 | grep -q 'no work to do' || { echo "ninja-lock-check FAILED - a damaged log was not mended"; exit 1; }
echo "ninja-lock-check ok"
