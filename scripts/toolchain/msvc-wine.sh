#!/usr/bin/env bash
# Build with Microsoft's compiler under wine: the `windows-msvc` preset.
#
#   scripts/toolchain/msvc-wine.sh configure            configure the tree
#   scripts/toolchain/msvc-wine.sh --target client      build; arguments go to `cmake --build`
#
# mono.build/Toolchain-msvc-wine.cmake says how to get the compiler.
#
# Wine's services outlive the program that starts them and keep the files it had
# open. Started by a compile, they would hold the build tree's lock and the next
# configure would wait for ever. So one idle program is started here first, with
# nothing open, and every compile joins it. `wineserver -k` with the same
# WINEPREFIX ends it.
set -euo pipefail
cd "$(dirname "$0")/../.."

export WINEPREFIX="${MONO_MSVC_PREFIX:-$HOME/.cache/msvc/prefix}"
export WINEDEBUG=-all
# No windows, and no question about installing .NET.
export WINEDLLOVERRIDES="mscoree,mshtml="
unset DISPLAY WAYLAND_DISPLAY

mkdir -p "$WINEPREFIX"
if ! flock -n "$WINEPREFIX/.idle" true; then
	: # The idle program runs already.
else
	(
		for descriptor in /proc/self/fd/*; do
			descriptor=${descriptor##*/}
			[ "$descriptor" -gt 2 ] && eval "exec $descriptor>&-" 2> /dev/null
		done
		setsid flock "$WINEPREFIX/.idle" sh -c 'sleep infinity | wine cmd.exe' < /dev/null > /dev/null 2>&1 &
	)
	wine cmd.exe /c exit > /dev/null 2>&1 < /dev/null
fi

if [ "${1:-}" = configure ]; then
	shift
	exec just preset=windows-msvc configure "$@"
fi
exec cmake --build --preset windows-msvc "$@"
