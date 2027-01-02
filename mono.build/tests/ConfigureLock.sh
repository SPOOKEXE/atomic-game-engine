#!/usr/bin/env bash
# Configures one small tree from several sides at once, and checks that no
# compiler check stays answered wrongly. See mono.build/ConfigureLock.cmake.
set -euo pipefail
source_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd -P)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
fail() { echo "configure-lock-check FAILED - $1"; exit 1; }
# Forty checks that hold on any host. LOCK=OFF in the environment leaves the lock
# out and shows the fault. DISTURB=1 does once what a second configure does, and
# caches the "no" that comes of it.
cat > "$tmp/CMakeLists.txt" <<CMAKE
cmake_minimum_required(VERSION 3.24)
if(NOT "\$ENV{LOCK}" STREQUAL "OFF")
	include("$source_root/mono.build/ConfigureLock.cmake")
endif()
project(answers C)
include("$source_root/mono.build/NinjaLock.cmake")
include(CheckCSourceCompiles)
if("\$ENV{DISTURB}")
	file(REMOVE_RECURSE "\${CMAKE_BINARY_DIR}/CMakeFiles/CMakeScratch")
	set(ANSWER_7 "" CACHE INTERNAL "")
endif()
foreach(i RANGE 1 40)
	check_c_source_compiles("int main(void) { return \${i} - \${i}; }" ANSWER_\${i})
endforeach()
add_library(one one.c)
CMAKE
echo 'int one;' > "$tmp/one.c"
build="$tmp/build"
configure() { timeout 120 cmake -G Ninja -S "$tmp" -B "$build"; }
right() { grep -cE '^ANSWER_[0-9]+:INTERNAL=1$' "$build/CMakeCache.txt" || true; }

# A disturbed configure that reaches its end says so, and the next asks again.
DISTURB=1 configure >/dev/null 2>"$tmp/disturbed.log" && fail "a disturbed configure passed"
grep -q 'started during this one' "$tmp/disturbed.log" || fail "no reason given: $(tail -5 "$tmp/disturbed.log")"
configure >/dev/null
[ "$(right)" = 40 ] || fail "after a disturbed configure $(right) of 40 answers are right"
timeout 120 cmake --build "$build" >/dev/null
cmake --build "$build" | grep -q 'no work to do' || fail "an unchanged tree built again"

# Configures that start during another, and are stopped so that they cannot put
# its answers right. The first may fail. The next one alone must end well.
for wait_for in 0.3 0.5 0.7 0.9; do
    rm -rf "$build"
    configure >/dev/null 2>&1 & first=$!
    while kill -0 "$first" 2>/dev/null; do
        sleep "$wait_for"
        timeout 0.2 cmake -G Ninja -S "$tmp" -B "$build" >/dev/null 2>&1 || true
    done
    wait "$first" || true
    configure > "$tmp/next.log" 2>&1 || fail "the next configure failed: $(tail -5 "$tmp/next.log")"
    [ "$(right)" = 40 ] || fail "$(right) of 40 answers are right after others started every $wait_for s"
done

# A build that has to configure and two configures must not wait on each other in
# a circle.
timeout 120 cmake --build "$build" >/dev/null
touch "$tmp/CMakeLists.txt"
timeout 120 cmake --build "$build" >/dev/null 2>&1 & a=$!
configure >/dev/null 2>&1 & b=$!
configure >/dev/null 2>&1 & c=$!
for one in "$a" "$b" "$c"; do
    status=0; wait "$one" || status=$?
    [ "$status" != 124 ] || fail "a build and two configures waited on each other"
done
configure >/dev/null || fail "the configure after them failed"
timeout 120 cmake --build "$build" >/dev/null || fail "the build after them failed"
[ "$(right)" = 40 ] || fail "$(right) of 40 answers are right after a build and two configures"
echo "configure-lock-check ok"
