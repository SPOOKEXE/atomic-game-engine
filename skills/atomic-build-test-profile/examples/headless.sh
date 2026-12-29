#!/usr/bin/env bash
# Runs one scene with no window in client, server and Studio, and keeps a capture.
# Usage, from the repository root, after `just build`: headless.sh [scene.luau]
set -euo pipefail

build=.cache/build/${PRESET:-dev}
scene=${1:-skills/atomic-build-test-profile/examples/BenchScene.luau}
out=.cache/headless
mkdir -p "$out"

# Client: --headless needs --frames. --capture writes a BMP near the end of the run.
"$build/client/client" --script "$scene" --headless --frames 120 --max-fps 60 \
	--width 960 --height 540 --capture "$out/client.bmp"

# Server: has no --script. --game takes a game, a world or a script.
# --unpaced with --wall-clock makes two recordings byte-identical.
"$build/server/server" --game "$scene" --ticks 120 --unpaced --wall-clock 0 --record "$out/server.rec"

# Studio: has no --script either. It opens a .agame or .auniverse, or a bundled demo.
# --capture-world picks the scene: in Play, "NAME (client 1)" is the client's copy.
"$build/studio/studio" --headless --frames 700 --run play --demo MeshGrid.luau \
	--capture-world MeshGrid --capture "$out/studio.bmp" --width 1280 --height 900

test -s "$out/client.bmp" && test -s "$out/server.rec" && test -s "$out/studio.bmp"
echo "captures in $out"
