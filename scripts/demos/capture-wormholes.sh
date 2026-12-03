#!/usr/bin/env bash
#
# Fixed views of the wormhole demos and the doorway scenes built on them
# (Tunnels, Hallway, Portals-1-world, NonEuclidean), for golden image checks.
#
#   scripts/demos/capture-wormholes.sh                    # every shot
#   scripts/demos/capture-wormholes.sh doors-square lab   # shots whose name starts with these
#   OUT=/tmp/shots scripts/demos/capture-wormholes.sh
#   GOLDENS=dir scripts/demos/capture-wormholes.sh        # compare against dir/<shot>.bmp
#
# Each shot stages a copy of its scene beside a camera script that holds one
# view (`client/DemoCameras/<scene>.client.luau`, which the client mounts
# instead of the demo's own), runs the client headless at a capped frame rate
# and writes `<shot>.bmp` near the end of the run. With GOLDENS set, each
# capture is compared with the golden of the same name: the shot fails when
# more than MAX_CHANGED of its pixels differ by more than 24 in any channel.
# A missing golden is reported, not failed, so a new shot can seed one.

set -euo pipefail

here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
root=$(cd -- "$here/../.." && pwd)

preset=${PRESET:-dev}
build="$root/.cache/build/$preset"
out=${OUT:-$build/captures/wormholes}
width=${WIDTH:-960}
height=${HEIGHT:-540}
fps=${FPS:-30}
capture_timeout=${CAPTURE_TIMEOUT:-120}
skip_build=${SKIP_BUILD:-0}
goldens=${GOLDENS:-}
max_changed=${MAX_CHANGED:-0.02}

for setting in width height fps capture_timeout; do
	if ! [[ "${!setting}" =~ ^[1-9][0-9]*$ ]]; then
		echo "${setting^^} must be a positive integer" >&2
		exit 1
	fi
done
if [ "$skip_build" != 0 ] && [ "$skip_build" != 1 ]; then
	echo "SKIP_BUILD must be 0 or 1" >&2
	exit 1
fi

if [ "$skip_build" = 0 ]; then
	cmake -S "$root" --preset "$preset" > /dev/null
	nice -n 19 cmake --build "$build" --target client example_scenes -j "${JOBS:-4}"
elif [ ! -x "$build/client/client" ]; then
	echo "no prebuilt client at $build/client/client" >&2
	exit 1
fi
scripts="$build/assets/examples/scripts"

# name|scene|frames|eye|target|field of view. An empty eye keeps the demo's own
# camera script (the flythrough's camera is the shot).
shots=(
	"doors-hub|WormholeDoors|40|0, 4, 16|0, 1.5, 0|70"
	"doors-square|WormholeDoors|40|-8, 2.2, 5|-8, 1.2, 0|70"
	"doors-circle|WormholeDoors|40|0, 2.2, 5|0, 1.2, 0|70"
	"doors-triangle|WormholeDoors|40|8, 2.2, 5|8, 1.1, 0|70"
	"doors-shed|WormholeDoors|40|-24, 2, 26|-24, 1.5, 18|70"
	"doors-hall|WormholeDoors|40|2000, 6, -2|2000, 3, -30|70"
	"doors-hallway|WormholeDoors|40|35, 1.7, 24|30, 1.5, 24|70"
	"lab-sphere|WormholeLab|40|3, 9.5, 16|0, 8, 0|60"
	"lab-close|WormholeLab|40|0.5, 8.6, 4.5|0, 8, 0|60"
	"balls-row|WormholeBalls|40|14, 13, -22|20, 4, 0|60"
	"breath-side|WormholeBreath|40|9, 5, -9|0, 2.4, 0|60"
	"flythrough-middle|WormholeFlythrough|330||||"
	"light-near|WormholeLight|40|-6, 5, 9|0, 0, 2|70"
	"light-through|WormholeLight|40|0, 2.5, 8|0, 2.5, 0|70"
	"tunnels-long|Tunnels|40|-20, 4, 28|-20, 4, 16|70"
	"tunnels-short|Tunnels|40|20, 4, 14|20, 4, 2|70"
	"hallway-short|Hallway|40|20, 4, 14|20, 4, 2|70"
	"portals-garden|Portals-1-world|40|30, 6, 20|0, 6, 20|70"
	"noneuclidean-house|NonEuclidean|40|88, 5, 16|88, 4, 0|70"
)

selected() {
	local name=$1
	shift
	[ $# -eq 0 ] && return 0
	local prefix
	for prefix in "$@"; do
		[[ "$name" == "$prefix"* ]] && return 0
	done
	return 1
}

# Pixels whose largest channel difference is over 24, as a fraction.
compare() {
	python3 -I - "$1" "$2" <<'PYTHON'
import struct, sys

def pixels(path):
    data = open(path, "rb").read()
    offset, = struct.unpack_from("<I", data, 10)
    width, height, _, bits = struct.unpack_from("<iiHH", data, 18)
    step = bits // 8
    stride = (width * step + 3) & ~3
    rows = []
    for row in range(abs(height)):
        start = offset + row * stride
        rows.append(data[start:start + width * step])
    return width, abs(height), step, rows

first = pixels(sys.argv[1])
second = pixels(sys.argv[2])
if first[:2] != second[:2]:
    print("size")
    sys.exit(0)
width, height = first[:2]
changed = 0
for a, b in zip(first[3], second[3]):
    for x in range(width):
        pa = a[x * first[2]:x * first[2] + 3]
        pb = b[x * second[2]:x * second[2] + 3]
        if max(abs(pa[c] - pb[c]) for c in range(3)) > 24:
            changed += 1
print(changed / float(width * height))
PYTHON
}

mkdir -p "$out"
failed=0
for shot in "${shots[@]}"; do
	IFS='|' read -r name scene frames eye target fov <<< "$shot"
	selected "$name" "$@" || continue
	stage="$out/fixtures/$name"
	rm -rf "$stage"
	mkdir -p "$stage/client/DemoCameras"
	if [ ! -f "$scripts/$scene.luau" ]; then
		echo "no staged scene at $scripts/$scene.luau" >&2
		exit 1
	fi
	cp "$scripts/$scene.luau" "$stage/$scene.luau"
	if [ -n "$eye" ]; then
		cat > "$stage/client/DemoCameras/$scene.client.luau" <<LUAU
--!strict
-- One fixed view for capture-wormholes.sh.
local view = Instance.new("Camera")
view.FieldOfView = $fov
view.Parent = workspace
workspace.CurrentCamera = view
view.CameraType = Enum.CameraType.Scriptable
view.CFrame = CFrame.lookAt(Vector3.new($eye), Vector3.new($target))
LUAU
	else
		cp "$scripts/client/DemoCameras/$scene.client.luau" "$stage/client/DemoCameras/"
	fi
	echo "capturing $name"
	if ! timeout "$capture_timeout" nice -n 19 "$build/client/client" \
		--headless --max-fps "$fps" --width "$width" --height "$height" \
		--script "$stage/$scene.luau" --frames "$frames" \
		--capture "$out/$name.bmp" > "$stage/runtime.log" 2>&1; then
		echo "capture failed for $name; see $stage/runtime.log" >&2
		failed=1
		continue
	fi
	if [ -n "$goldens" ]; then
		if [ ! -f "$goldens/$name.bmp" ]; then
			echo "  no golden for $name"
			continue
		fi
		fraction=$(compare "$goldens/$name.bmp" "$out/$name.bmp")
		echo "  $name: $fraction of pixels changed"
		if [ "$fraction" = size ] || python3 -c "import sys; sys.exit(0 if float('$fraction') > float('$max_changed') else 1)"; then
			echo "  $name differs from its golden" >&2
			failed=1
		fi
	fi
done

echo "captures in $out"
exit "$failed"
