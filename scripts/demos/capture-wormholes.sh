#!/usr/bin/env bash
#
# Fixed views of the wormhole demos and the doorway scenes built on them
# (Tunnels, Hallway, Portals-1-world, NonEuclidean), for golden image checks.
#
#   scripts/demos/capture-wormholes.sh                    # every shot
#   scripts/demos/capture-wormholes.sh doors-square lab   # shots whose name starts with these
#   OUT=/tmp/shots scripts/demos/capture-wormholes.sh
#   GOLDENS=dir scripts/demos/capture-wormholes.sh        # compare against dir/<shot>.png
#   SEED=1 scripts/demos/capture-wormholes.sh             # write the captures as the goldens
#
# Each shot stages a copy of its scene beside a camera script that holds one
# view and hides the chat bar (`<scene>.client.luau`, which the client mounts
# instead of the demo's own), runs the client headless at a capped frame rate
# and writes `<shot>.bmp` near the end of the run. Each capture is compared
# with the golden PNG of the same name in GOLDENS (default
# scripts/demos/goldens/wormholes, captured at the default size): the shot
# fails when more than MAX_CHANGED of its pixels differ by more than 24 in any
# channel. A missing golden is reported, not failed. SEED=1 writes each
# capture there as its golden instead of comparing.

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
goldens=${GOLDENS:-$here/goldens/wormholes}
seed=${SEED:-0}
max_changed=${MAX_CHANGED:-0.02}

for setting in width height fps capture_timeout; do
	if ! [[ "${!setting}" =~ ^[1-9][0-9]*$ ]]; then
		echo "${setting^^} must be a positive integer" >&2
		exit 1
	fi
done
for setting in skip_build seed; do
	if [ "${!setting}" != 0 ] && [ "${!setting}" != 1 ]; then
		echo "${setting^^} must be 0 or 1" >&2
		exit 1
	fi
done

if [ "$skip_build" = 0 ]; then
	cmake -S "$root" --preset "$preset" > /dev/null
	nice -n 19 cmake --build "$build" --target client example_scenes -j "${JOBS:-4}"
elif [ ! -x "$build/client/client" ]; then
	echo "no prebuilt client at $build/client/client" >&2
	exit 1
fi
demos="$build/assets/examples"

# name|scene|frames|eye|target|field of view. An empty eye keeps the demo's own
# camera script (the flythrough's camera is the shot).
shots=(
	"doors-hub|WormholeDoors|40|0, 10, 40|0, 3.75, 0|70"
	"doors-square|WormholeDoors|40|-20, 5.5, 12.5|-20, 3, 0|70"
	"doors-circle|WormholeDoors|40|0, 5.5, 12.5|0, 3, 0|70"
	"doors-triangle|WormholeDoors|40|20, 5.5, 12.5|20, 2.75, 0|70"
	"doors-shed|WormholeDoors|40|-60, 5, 65|-60, 3.75, 45|70"
	"doors-hall|WormholeDoors|40|5000, 15, -5|5000, 7.5, -75|70"
	"doors-hallway|WormholeDoors|40|87.5, 4.25, 60|75, 3.75, 60|70"
	"lab-sphere|WormholeLab|40|3, 9.5, 16|0, 8, 0|60"
	"lab-close|WormholeLab|40|0.5, 8.6, 4.5|0, 8, 0|60"
	"balls-row|WormholeBalls|40|14, 13, -22|20, 4, 0|60"
	"breath-side|WormholeBreath|40|9, 5, -9|0, 2.4, 0|60"
	"flythrough-middle|WormholeFlythrough|330||||"
	"light-near|WormholeLight|60|-3, 3.4, 10.6|0.6, 2.6, -4|78"
	"light-through|WormholeLight|60|7.6, 3.4, 3.6|-10, 2.6, -0.6|58"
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

# Reads 24 or 32 bit BMPs and 8 bit RGB or RGBA PNGs as rows of RGB bytes,
# top row first.
image_tool='
import struct, sys, zlib

def bmp(data):
    offset, = struct.unpack_from("<I", data, 10)
    width, height, _, bits = struct.unpack_from("<iiHH", data, 18)
    step = bits // 8
    stride = (width * step + 3) & ~3
    rows = []
    for row in range(abs(height)):
        start = offset + row * stride
        line = data[start:start + width * step]
        rows.append(bytes(b for x in range(width) for b in (line[x * step + 2], line[x * step + 1], line[x * step])))
    if height > 0:
        rows.reverse()
    return width, abs(height), rows

def png(data):
    at, idat = 8, b""
    while at < len(data):
        length, kind = struct.unpack_from(">I4s", data, at)
        body = data[at + 8:at + 8 + length]
        if kind == b"IHDR":
            width, height, depth, colour = struct.unpack_from(">IIBB", body)
        elif kind == b"IDAT":
            idat += body
        at += 12 + length
    step = {2: 3, 6: 4}[colour]
    raw = zlib.decompress(idat)
    stride = width * step
    rows, previous = [], bytearray(stride)
    for row in range(height):
        kind = raw[row * (stride + 1)]
        line = bytearray(raw[row * (stride + 1) + 1:(row + 1) * (stride + 1)])
        for i in range(stride):
            left = line[i - step] if i >= step else 0
            up = previous[i]
            corner = previous[i - step] if i >= step else 0
            if kind == 1: line[i] = (line[i] + left) & 255
            elif kind == 2: line[i] = (line[i] + up) & 255
            elif kind == 3: line[i] = (line[i] + (left + up) // 2) & 255
            elif kind == 4:
                p = left + up - corner
                pa, pb, pc = abs(p - left), abs(p - up), abs(p - corner)
                line[i] = (line[i] + (left if pa <= pb and pa <= pc else up if pb <= pc else corner)) & 255
        previous = line
        rows.append(bytes(b for x in range(width) for b in line[x * step:x * step + 3]))
    return width, height, rows

def read(path):
    data = open(path, "rb").read()
    return png(data) if data[:8] == b"\x89PNG\r\n\x1a\n" else bmp(data)

def write_png(path, image):
    width, height, rows = image
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xffffffff)
    raw = b"".join(b"\0" + row for row in rows)
    open(path, "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))

if sys.argv[1] == "png":
    write_png(sys.argv[3], read(sys.argv[2]))
    sys.exit(0)
first, second = read(sys.argv[2]), read(sys.argv[3])
if first[:2] != second[:2]:
    print("size")
    sys.exit(0)
width, height = first[:2]
changed = 0
for a, b in zip(first[2], second[2]):
    for x in range(width):
        if max(abs(a[x * 3 + c] - b[x * 3 + c]) for c in range(3)) > 24:
            changed += 1
print(changed / float(width * height))
'

# Pixels whose largest channel difference is over 24, as a fraction.
compare() {
	python3 -I -c "$image_tool" compare "$1" "$2"
}

mkdir -p "$out"
failed=0
for shot in "${shots[@]}"; do
	IFS='|' read -r name scene frames eye target fov <<< "$shot"
	selected "$name" "$@" || continue
	stage="$out/fixtures/$name"
	rm -rf "$stage"
	mkdir -p "$stage"
	if [ ! -f "$demos/$scene/$scene.luau" ]; then
		echo "no staged scene at $demos/$scene/$scene.luau" >&2
		exit 1
	fi
	cp "$demos/$scene/$scene.luau" "$stage/$scene.luau"
	if [ -n "$eye" ]; then
		cat > "$stage/$scene.client.luau" <<LUAU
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
		cp "$demos/$scene/$scene.client.luau" "$stage/"
	fi
	# The chat bar and a player's body are no part of a view.
	echo 'game:GetService("Players").CharacterAutoLoads = false' >> "$stage/$scene.luau"
	cat >> "$stage/$scene.client.luau" <<'LUAU'

local player = game:GetService("Players").LocalPlayer
while player do
	local gui = player:FindFirstChild("PlayerGui")
	local chat = gui and gui:FindFirstChild("Chat")
	if chat then
		(chat :: any).Enabled = false
	end
	task.wait()
end
LUAU
	echo "capturing $name"
	if ! timeout "$capture_timeout" nice -n 19 "$build/client/client" \
		--headless --max-fps "$fps" --width "$width" --height "$height" \
		--script "$stage/$scene.luau" --frames "$frames" \
		--capture "$out/$name.bmp" > "$stage/runtime.log" 2>&1; then
		echo "capture failed for $name; see $stage/runtime.log" >&2
		failed=1
		continue
	fi
	if [ "$seed" = 1 ]; then
		mkdir -p "$goldens"
		python3 -I -c "$image_tool" png "$out/$name.bmp" "$goldens/$name.png"
		echo "  seeded $goldens/$name.png"
	else
		if [ ! -f "$goldens/$name.png" ]; then
			echo "  no golden for $name"
			continue
		fi
		fraction=$(compare "$goldens/$name.png" "$out/$name.bmp")
		echo "  $name: $fraction of pixels changed"
		if [ "$fraction" = size ] || python3 -c "import sys; sys.exit(0 if float('$fraction') > float('$max_changed') else 1)"; then
			echo "  $name differs from its golden" >&2
			failed=1
		fi
	fi
done

echo "captures in $out"
exit "$failed"
