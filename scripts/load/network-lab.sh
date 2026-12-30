#!/usr/bin/env bash
#
# The network lab: whole games on simulated bad networks, and what must still
# hold on each.
#
#   scripts/load/network-lab.sh .cache/build/release-tests 200 1
#
# Three parts, one report directory beside the build:
#
#   netlab      in one process on a simulated clock: prediction, steering,
#               congestion, streaming, interruption, events and a crowd. The
#               same seed gives the same report, byte for byte.
#   teleport    clients on mixed networks walk between worlds that are each a
#               server process. Every one has to arrive, every time.
#   failover    the machine a world runs on is killed under players on a poor
#               network. The others play on and the world comes back.
#
# The last two run on a wall clock, so what repeats is what they check and not
# their numbers.

set -euo pipefail

build=${1:?usage: network-lab.sh BUILD CLIENTS SEED}
clients=${2:?}
seed=${3:?}

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
out="$build/network-lab"
mkdir -p "$out"
failed=()

echo "== scenarios on a simulated clock"
"$build/tools/netlab" --clients "$clients" --net-seed "$seed" --report "$out/scenarios.json" \
	| tee "$out/scenarios.txt" || failed+=(scenarios)

echo "== teleports between server processes"
"$root/scripts/load/portal-crowd-test.sh" "$build" 16 3 180 "wifi mobile poor satellite" \
	| tee "$out/teleport.txt" || failed+=(teleport)
cp "$root"/.cache/portal-crowd/*_clients.txt "$out/" 2>/dev/null || true

echo "== a host that dies"
timeout 300 "$build/tests/test_unified_tests" "[failover]" 2>&1 \
	| tee "$out/failover.txt" || failed+=(failover)

if [ "${#failed[@]}" -ne 0 ]; then
	echo "FAIL: ${failed[*]} - $out"
	exit 1
fi
echo "network lab ok - $out"
