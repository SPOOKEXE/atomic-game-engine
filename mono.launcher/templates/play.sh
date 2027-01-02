#!/bin/sh
# Open this game in Atomic.
#
# Copy this script into a game folder, next to its `.agame` or `.aworld`
# file, and double-click it (or run it). It finds the Atomic launcher -
# beside the game first, then where the installer puts it - and opens the
# game in it. The launcher starts the client with the file already chosen,
# so nothing else has to be set up.
#
# The game needs the Atomic runtime installed. If no launcher or client
# turns up, install one from a release: the installer, or the client
# archive on its own.

set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

# Exactly one game file, the same rule the launcher applies to a folder.
game=""
for candidate in "$here"/*.agame "$here"/*.aworld; do
	if [ ! -e "$candidate" ]; then
		continue
	fi
	if [ -n "$game" ]; then
		echo "more than one game file in $here - keep one, or open the launcher and pick" >&2
		exit 1
	fi
	game=$candidate
done
if [ -z "$game" ]; then
	echo "no .agame or .aworld file in $here" >&2
	exit 1
fi

# Beside the game first (a runtime dropped in with it), then the places
# the installer uses, then anything on PATH.
launcher=""
for candidate in \
	"$here/launcher" \
	"$here/../launcher/launcher" \
	"$HOME/.local/share/atomic/launcher/launcher" \
	"$HOME/.local/share/atomic/client/client"; do
	if [ -x "$candidate" ]; then
		launcher=$candidate
		break
	fi
done
if [ -z "$launcher" ]; then
	for name in launcher client; do
		if launcher=$(command -v "$name" 2>/dev/null); then
			break
		fi
		launcher=""
	done
fi
if [ -z "$launcher" ]; then
	echo "Atomic is not installed. Get the launcher or the client from a release first." >&2
	exit 1
fi

exec "$launcher" "$game"
