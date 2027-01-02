#!/usr/bin/env bash
#
# Runs weather on a Mac: every generated MSL file through Apple's Metal
# compiler, the weather suite (which takes the NEON branch on arm64), and the
# GPU weather cases on the Metal device the renderer opens through MoltenVK.
#
#   scripts/checks/weather-metal-test.sh                    builds and runs `release-tests`
#
# `just weather-metal` and .github/workflows/weather-metal.yml both run this, so
# a failure on the runner reproduces on a desk. Logs, test reports and image
# captures land in <build>/weather-metal/.
#
# Every check runs even after one fails, because a remote Mac is slow to ask
# twice. A missing Metal device, a skipped GPU case or a missing Metal compiler
# is a failure: a run that proved nothing must not read as a pass.

set -euo pipefail

if [ "$(uname -s)" != Darwin ]; then
	echo "weather-metal needs a Mac. Elsewhere, \`just weather-neon\` covers the NEON branch" >&2
	echo "and \`just shader-check\` covers the shape of the generated MSL." >&2
	exit 2
fi

cd "$(dirname "${BASH_SOURCE[0]}")/../.."
preset=release-tests
build=.cache/build/$preset
output=$build/weather-metal
# GPU cases that run a weather compute shader or draw what weather drives.
gpu_cases='[gpu][weather],[gpu][weather-stateful],[gpu][rain],[gpu][gpu-field-step]'

failures=""
fail() {
	echo "FAIL: $1" >&2
	failures="$failures
  $1"
}

scripts/toolchain/fetch-moltenvk.sh > /dev/null
cmake --preset "$preset"
# Keep going past a failed file, so one run reports every compile error and
# still runs whatever did link.
cmake --build --preset "$preset" --target test_weather test_render shadercheck -- -k 0 ||
	fail "the build"

rm -rf "$output" "$build/tests/render-failures"
mkdir -p "$output/captures" "$output/air"

echo "== generated MSL"
"$build/tools/shadercheck" --quiet "$build/shaderstage" || fail "shadercheck refused the generated MSL"
if ! xcrun metal --version > "$output/metal-compiler.log" 2>&1; then
	cat "$output/metal-compiler.log" >&2
	fail "no Metal compiler; install Xcode, and on Xcode 26 or later run: xcodebuild -downloadComponent MetalToolchain"
else
	compiled=0
	for source in "$build"/shaderstage/*/*.msl; do
		name=$(basename "$source" .msl)
		# The warnings are about SPIRV-Cross's output, which nobody edits.
		if xcrun metal -w -x metal -c "$source" -o "$output/air/$name.air" 2>> "$output/metal-compiler.log"; then
			compiled=$((compiled + 1))
		else
			fail "Metal compiler refused $source"
		fi
	done
	echo "compiled $compiled MSL file(s)"
	ls "$output"/air/weather-*.air > /dev/null 2>&1 || fail "no weather shader reached the Metal compiler"
	grep -E 'error:' "$output/metal-compiler.log" >&2 || true
fi

# Runs one selection of a test binary and refuses skipped cases.
run_cases() {
	local log=$1 binary=$2
	shift 2
	if [ ! -x "$build/tests/$binary" ]; then
		fail "$binary was not built, so none of its cases ran"
		return
	fi
	if ! "$build/tests/$binary" "$@" --reporter console --reporter "mono::out=$output/$log.tsv" 2>&1 |
		tee "$output/$log.log"; then
		fail "$binary $*"
	fi
	if grep "^case	skip	" "$output/$log.tsv" >&2; then
		fail "$binary $* skipped the cases above"
	fi
}

# Runs each case of a selection in its own process, so a driver that stops
# answering costs one case. A case over `case_seconds` is sampled, so the log
# says what it waited for, and then killed.
case_seconds=300
run_each_case() {
	local log=$1 binary=$2 selection=$3 name number=0 pid started took
	if [ ! -x "$build/tests/$binary" ]; then
		fail "$binary was not built, so none of its cases ran"
		return
	fi
	: > "$output/$log.log"
	"$build/tests/$binary" "$selection" --list-tests --verbosity quiet > "$output/$log.cases"
	while IFS= read -r name; do
		[ -n "$name" ] || continue
		number=$((number + 1))
		local one="$output/$log-$number"
		started=$SECONDS
		# A comma separates filters, so the ones in a name are escaped.
		"$build/tests/$binary" "${name//,/\\,}" --reporter console --reporter "mono::out=$one.tsv" \
			> "$one.log" 2>&1 < /dev/null &
		pid=$!
		while kill -0 "$pid" 2> /dev/null && [ $((SECONDS - started)) -lt "$case_seconds" ]; do
			sleep 1
		done
		took=$((SECONDS - started))
		if kill -0 "$pid" 2> /dev/null; then
			sample "$pid" 3 -file "$one.sample" > /dev/null 2>&1 || true
			kill -9 "$pid" 2> /dev/null || true
			wait "$pid" 2> /dev/null || true
			echo "stuck  ${took}s  $name"
			grep -vE 'mvk-info|^	' "$one.log" | tail -40 || true
			sed -n '/^Call graph/,/^Total number/p' "$one.sample" 2> /dev/null | cut -c1-200 | head -80 || true
			fail "$binary '$name' did not finish in ${case_seconds}s"
		elif wait "$pid"; then
			echo "ok     ${took}s  $name"
		else
			echo "failed ${took}s  $name"
			grep -vE 'mvk-info|^	' "$one.log" | tail -80 || true
			fail "$binary '$name'"
		fi
		if grep "^case	skip	" "$one.tsv" >&2; then
			fail "$binary '$name' was skipped"
		fi
		cat "$one.log" >> "$output/$log.log"
	done < "$output/$log.cases"
	echo "ran $number case(s) of $binary"
	[ "$number" -gt 0 ] || fail "$binary has no case in $selection"
}

echo "== weather suite"
run_cases weather test_weather

echo "== GPU weather cases"
MONO_RENDER_REVISION=$(git describe --always --dirty)
export MONO_RENDER_REVISION
export MONO_WEATHER_PROFILE_PREVIEW="$output/captures"
# MoltenVK prints the Metal device it opened at the info level.
export MVK_CONFIG_LOG_LEVEL=3
# In nanoseconds. MoltenVK otherwise waits for Metal's compiler without end; this
# way the engine names the pipeline that failed and goes on to the next.
export MVK_CONFIG_METAL_COMPILE_TIMEOUT=60000000000
run_each_case gpu-weather test_render "$gpu_cases"
if [ -d "$build/tests/render-failures" ]; then
	cp -R "$build/tests/render-failures" "$output/captures/"
fi
if [ -f "$output/gpu-weather.log" ] &&
	! grep -A 24 'GPU device:' "$output/gpu-weather.log" > "$output/metal-device.txt"; then
	fail "no Metal device: MoltenVK opened none, so no GPU case ran on Metal"
fi

if [ -n "$failures" ]; then
	printf 'weather-metal failed:%s\n' "$failures" >&2
	exit 1
fi
echo "weather-metal ok. Logs and captures: $output"
