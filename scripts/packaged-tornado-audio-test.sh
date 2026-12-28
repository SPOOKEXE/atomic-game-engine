#!/usr/bin/env bash
#
# Checks that shipped sounds are read when a world names them and once, then runs
# TornadoSim against an empty local store.

set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
binary=${1:-$root/.cache/build/dev/client/client}

if [ ! -x "$binary" ]; then
	echo "no client at $binary - build it first (just build client)" >&2
	exit 2
fi
build=$(cd -- "$(dirname -- "$binary")/.." && pwd)

store=$(mktemp -d "${TMPDIR:-/tmp}/atomic-empty-content.XXXXXX")
cache=$(mktemp -d "${TMPDIR:-/tmp}/atomic-content-cache.XXXXXX")
log=$(mktemp)
fixtures=$(mktemp -d "${TMPDIR:-/tmp}/atomic-packaged-audio.XXXXXX")
cleanup() {
	rm -rf -- "$store" "$cache" "$fixtures"
	rm -f "$log"
}
trap cleanup EXIT

# The shipped sounds a run decoded, one line each.
decoded() {
	grep -o "content: demoassets/[^ ]* decoded" "$log" || true
}

run_client() {
	if ! SDL_AUDIO_DRIVER=dummy timeout 60s "$binary" \
		--headless --frames 30 --uncapped --max-fps 60 \
		--cdn "dir:$store" \
		--content-cache "$cache" \
		--publisher-key 430f6fbd2ad9d7783aa781eccd5ec4b32c0a7032e86206d806043de24a0319da \
		"$@" > "$log" 2>&1; then
		tail -40 "$log" >&2
		return 1
	fi
}

cat > "$fixtures/silent.luau" <<'LUA'
print("packaged-audio: silent scene")
LUA
run_client --script "$fixtures/silent.luau"
if [ -n "$(decoded)" ]; then
	echo "FAIL: a scene without Sound rows decoded shipped audio" >&2
	tail -40 "$log" >&2
	exit 1
fi

cat > "$fixtures/delayed.luau" <<'LUA'
local workspace = game:GetService("Workspace")
local ticks = 0
game:GetService("RunService").Heartbeat:Connect(function()
	ticks += 1
	if ticks ~= 3 then return end
	print("packaged-audio: requested")
	for index = 1, 2 do
		local sound = Instance.new("Sound")
		sound.SoundId = "demoassets/TornadoSim/audio/wind.wav"
		sound.Looped = true
		sound.Playing = true
		sound.Parent = workspace
	end
end)
LUA
run_client --script "$fixtures/delayed.luau" --worlds 2
if [ "$(decoded)" != "content: demoassets/TornadoSim/audio/wind.wav decoded" ]; then
	echo "FAIL: late duplicate SoundIds did not decode exactly one shipped sound across worlds" >&2
	tail -40 "$log" >&2
	exit 1
fi
requested=$(grep -n -m1 "packaged-audio: requested" "$log" | cut -d: -f1)
arrived=$(grep -n -m1 "content: demoassets/.* decoded" "$log" | cut -d: -f1)
if [ -z "$requested" ] || [ "$arrived" -le "$requested" ]; then
	echo "FAIL: shipped audio was decoded before a world requested it" >&2
	tail -40 "$log" >&2
	exit 1
fi

run_client --game "$build/assets/examples/TornadoSim/TornadoSim.aworld"

if [ "$(decoded | sort -u | wc -l)" -ne 5 ] || [ "$(decoded | wc -l)" -ne 5 ]; then
	echo "FAIL: TornadoSim did not decode its five shipped sounds once each from a clean store" >&2
	tail -40 "$log" >&2
	exit 1
fi

if [ -e "$store/catalogue" ] || [ -e "$store/manifest" ]; then
	echo "FAIL: the audio check unexpectedly published content" >&2
	exit 1
fi

echo "Shipped audio loads once on demand, including TornadoSim's five sounds from an empty store"
