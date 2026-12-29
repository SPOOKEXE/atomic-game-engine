#!/usr/bin/env bash
# Takes a flame graph, a per-frame CSV and a heap report of one scene, with no window.
# Build first: just preset=profile build client
# `profile` is optimised and keeps the heap hooks. `dev` is -O0 and `release` has no heap hooks.
set -euo pipefail

client=.cache/build/profile/client/client
scene=${1:-skills/atomic-build-test-profile/examples/BenchScene.luau}
out=.cache/profile
mkdir -p "$out"

# --profile-folded-from leaves the loading frames out. --force-serial-compute keeps
# worker spans in the graph: use it to find a stage, not to judge speed.
nice -n 10 "$client" --script "$scene" --headless --frames 900 --max-fps 240 \
	--width 2560 --height 1440 \
	--profile-folded "$out/run.folded" --profile-folded-from 120 \
	--frame-timings "$out/frames.csv" \
	--heap-report "$out/heap.txt" --heap-warmup 1

python3 scripts/flamegraph.py "$out/run.folded" --svg "$out/run.svg" --top "$out/top.txt"
echo "read $out/top.txt, then $out/run.svg, $out/frames.csv.passes.csv and $out/heap.txt"
