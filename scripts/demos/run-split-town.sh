#!/usr/bin/env bash
#
# One world of a saved game run by several servers, and clients that walk over the
# borders between them. docs/engine/SPLIT_WORLDS.md says what a game has to know.
#
#   scripts/demos/run-split-town.sh Town.agame Town x:0        # two shards, two clients
#   scripts/demos/run-split-town.sh Town.agame Town z:-4,12 1  # three shards, one client
#   PORT=9100 PRESET=release scripts/demos/run-split-town.sh Town.agame Town x:0
#
# The world has to stream: turn on WorldStreamingService before saving it. Ctrl-C stops
# everything.

set -euo pipefail

here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
root=$(cd -- "$here/../.." && pwd)

if [ $# -lt 3 ]; then
	sed -n '3,12p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//' >&2
	exit 1
fi
game=$(realpath -- "$1")
world=$2
cuts=$3
clients=${4:-2}
port=${PORT:-9099}
hosts_port=${HOSTS_PORT:-$((port + 100))}
preset=${PRESET:-dev}
build="$root/.cache/build/$preset"

cmake -S "$root" --preset "$preset" > /dev/null
cmake --build "$build" --target client server
client="$build/client/client"
server="$build/server/server"

children=()
cleanup() {
	# Clients first, so none of them logs that its server went.
	for ((index = ${#children[@]} - 1; index >= 0; index--)); do
		kill "${children[index]}" 2> /dev/null || true
	done
	wait 2> /dev/null || true
}
trap cleanup EXIT INT TERM

key=$(od -An -N32 -tx1 /dev/urandom | tr -d ' \n')
commas=${cuts//[!,]/}
shards=$((${#commas} + 2))
split="$world=$cuts"

remote=()
for ((shard = 1; shard < shards; shard++)); do
	remote+=(--remote-world "$world~$shard")
done
"$server" --game "$game" --split-world "$split" "${remote[@]}" \
	--accept-hosts "$hosts_port" --host-key "$key" --listen "$port" &
children+=($!)
sleep 0.5
for ((shard = 1; shard < shards; shard++)); do
	"$server" --game "$game" --split-world "$split" --worlds-per-host 1 \
		--join "127.0.0.1:$hosts_port" --host "shard$shard" --host-key "$key" --listen 0 &
	children+=($!)
done
# The hosts read the game first. A client that comes earlier only waits longer.
sleep 2
for ((index = 1; index <= clients; index++)); do
	"$client" --connect "127.0.0.1:$port" --entities 0 --view-spacing 0 --net --stats &
	children+=($!)
	sleep 0.3
done
wait
