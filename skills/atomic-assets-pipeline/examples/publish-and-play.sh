#!/usr/bin/env bash
# Cooks one model and one picture, publishes them into a store, then plays from it
# twice: straight from disk, and through a server and a content origin.
# Run from the repository root after `just build assetc cdn server client`.
set -euo pipefail
build=$PWD/.cache/build/dev
work=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null || true; rm -rf "$work"' EXIT

mkdir -p "$work/art/props"
printf 'v -1 0 -1\nv -1 0 1\nv 1 0 1\nv 1 0 -1\nf 1 2 3\nf 1 3 4\n' >"$work/art/props/plate.obj"
echo '<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32"><rect width="32" height="32" fill="#f80"/></svg>' \
	>"$work/art/props/badge.svg"
cat >"$work/show.luau" <<'LUAU'
local plate = Instance.new("MeshPart")
plate.MeshId = "props/plate.amesh"
plate.Parent = workspace
task.delay(1.5, function()
	local content = game:GetService("ContentService")
	print(`triangles {content:GetTriangleCount("props/plate.amesh")}`)
end)
LUAU

signing=$(openssl rand -hex 32)
"$build/tools/assetc" --input "$work/art" --output "$work/cooked" --cache none
"$build/cdn/cdn" --store "$work/store" --publish "$work/cooked" --signing-key "$signing" 2>&1 |
	tee "$work/publish.log"
publisher=$(grep -oiP 'publisher key[^0-9a-f]*\K[0-9a-f]{64}' "$work/publish.log" | head -1)

echo "== from disk"
"$build/client/client" --script "$work/show.luau" --headless --frames 180 --max-fps 60 \
	--cdn "dir:$work/store" --publisher-key "$publisher" 2>&1 | grep -E 'content|\[script\]'

echo "== from a server and an origin"
grant=$(openssl rand -hex 32)
"$build/cdn/cdn" --store "$work/store" --grant-key "$grant" --port 9180 --seconds 40 >"$work/cdn.log" 2>&1 &
"$build/server/server" --game "$work/show.luau" --listen 9181 --ticks 900 \
	--content-store "$work/store" --content-port 0 --content-grant-key "$grant" \
	--flag server.content-mode=redirect --flag server.content-sources=127.0.0.1:9180 \
	--flag server.content-publisher-key="$publisher" >"$work/server.log" 2>&1 &
sleep 3
"$build/client/client" --connect 127.0.0.1:9181 --headless --frames 300 --max-fps 60 2>&1 |
	grep 'content:' # expect "1 mesh(es) ... registered" from 127.0.0.1:9180
