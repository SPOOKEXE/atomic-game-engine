#!/usr/bin/env bash
#
# `TeleportService` between servers: a lobby, an arena on a server of its own,
# and up to four private arenas started when a party asks for one.
#
#   scripts/demos/run-teleport.sh        # the servers and three clients
#   scripts/demos/run-teleport.sh 1      # one client, alone
#
# Walk onto Solo to go alone. Put several clients on Party or Private to go
# together. "Ask for the arena" sends a client's own request, which the
# server's `TeleportRequested` handler allows; "Ask for the vault" is one it
# refuses. The arena's pad comes back.
#
# PORT and PRESET work as they do for `run-local-server.sh`, which this runs.

set -euo pipefail

here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
export SCENE=Teleport.luau
export SERVER_ARGS="--remote-world TeleportArena --reserved-servers 4 ${SERVER_ARGS:-}"
exec "$here/run-local-server.sh" "${1:-3}"
