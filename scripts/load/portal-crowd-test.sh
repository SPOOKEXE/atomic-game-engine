#!/usr/bin/env bash
#
# Real clients walking through the doorways between worlds, one server process
# to a world: first the four worlds of WormholeHub, then the two of
# WormholeLoop, whose four doors lead round for ever.
#
#   scripts/load/portal-crowd-test.sh .cache/build/release 64 6 240
#
# Every client goes through at least CROSSINGS doors in the hub, and four times
# round the loop, which is eight doors. A run passes when all of them did, no
# world still shows a body that left it, every body came out by the right door
# with its name and its health, and each client sees everybody who is with it.
#
# The loop has one path for both directions, so a quarter of the clients walk it.
#
# A fifth argument is a network profile for the clients, as `loadtest
# --net-profile` takes it; more than one, separated by spaces, are handed out in
# turn.
#
# What it leaves behind, in .cache/portal-crowd/: the clients' report and the
# servers' output of each scene.

set -euo pipefail

build=${1:?usage: portal-crowd-test.sh BUILD CLIENTS CROSSINGS SECONDS [NETWORKS]}
clients=${2:?}
crossings=${3:?}
seconds=${4:?}
networks=()
for network in ${5:-}; do networks+=(--net-profile "$network"); done

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
out="$root/.cache/portal-crowd"
server="$build/server/server"
harness="$build/tools/loadtest"
mkdir -p "$out"

for needed in "$server" "$harness"; do
	test -x "$needed" || { echo "FAIL: nothing at $needed - build first"; exit 1; }
done

serverPid=
stop() {
	if [ -n "$serverPid" ]; then
		kill -TERM "$serverPid" 2>/dev/null || true
		wait "$serverPid" || true
		serverPid=
	fi
}
trap stop EXIT

# walk SCENE CLIENTS CROSSINGS WORLD...
walk() {
	local scene=$1 count=$2 doors=$3
	shift 3
	local worlds=() world
	for world in "$@"; do worlds+=(--remote-world "$world"); done
	local log="$out/${scene}_server.log" report="$out/${scene}_clients.txt" store
	store=$(mktemp -d "$out/store.XXXXXX")

	timeout $((seconds + 60)) "$server" \
		--game "$build/assets/examples/$scene/$scene.luau" \
		--listen 0 \
		--max-clients $((count + 16)) \
		--tick-rate 30 \
		--seconds $((seconds + 30)) \
		--datastore-root "$store" \
		"${worlds[@]}" \
		> "$log" 2>&1 &
	serverPid=$!

	local tries=0
	until [ "$(grep -c 'host-ready ' "$log" 2>/dev/null || true)" = "$#" ]; do
		tries=$((tries + 1))
		if [ "$tries" -gt 150 ] || ! kill -0 "$serverPid" 2>/dev/null; then
			echo "FAIL: $scene did not open its $# worlds"
			tail -20 "$log"
			exit 1
		fi
		sleep 0.2
	done
	local ports
	ports=$(sed -n 's/.*host-ready .*port=\([0-9]*\).*/\1/p' "$log" | paste -sd,)

	echo "portal crowd: $count clients through $doors doors of $scene"
	local status=0
	timeout $((seconds + 30)) "$harness" \
		--travel "$doors" --ports "$ports" --clients "$count" --seconds "$seconds" "${networks[@]}" \
		> "$report" 2>&1 || status=$?
	stop
	rm -rf "$store"
	grep -vE '^\[|^$' "$report" || true
	if [ "$status" -ne 0 ]; then
		echo "FAIL: $scene - the harness exited $status (124 means it never exited at all)"
		exit 1
	fi
}

walk WormholeHub "$clients" "$crossings" hub.meadow hub.dunes hub.lagoon hub.starfield
walk WormholeLoop $(((clients + 3) / 4)) 8 loop.one loop.two
echo "portal crowd ok - $out"
