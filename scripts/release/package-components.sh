#!/usr/bin/env bash
#
# One archive per component, from a built `release` preset.
#
#   scripts/release/package-components.sh .cache/build/release 0.29.0 linux-x86_64 dist
#   scripts/release/package-components.sh .cache/build/release 0.29.0 linux-x86_64 dist cdn runtime
#
# With component names after the output directory, only those are packaged and
# only those have to be built.
#
# The combined archive from package-release.sh is the whole engine in one
# download. These are the same programs, one component at a time, so a
# client, a server, a CDN host and an editor can each be installed without
# the other three - which is what the installer offers checkboxes for and
# what a CDN-only machine actually wants. Every archive has a top-level
# `<component>/` directory holding the program and its notices, so the
# installer can drop it at `<root>/<component>/` without rearranging anything.
# A person who wants one program takes the bare file instead.
#
# Alongside each archive goes a `.sha256` sidecar, and alongside all of
# them a `manifest-<platform>.json` the installer reads first. The platform is
# in the name because every platform's build uploads into one release. The manifest names
# every component archive with its digest and download URL; the installer
# verifies the digest before it extracts anything, and offers no component
# whose digest it cannot see.
#
# The `installer` itself gets an archive too - a portable copy of the front
# door - but it is not listed in the manifest: the installer does not install
# itself. Finally there is a `runtime` archive holding the client and the
# launcher under one top-level `runtime/` directory: the RPGMV-style bundle,
# one download that installs the pair the launcher expects to find beside
# each other.

set -euo pipefail

build=${1:?build directory}
version=${2:?version}
platform=${3:?platform label, e.g. linux-x86_64}
outdir=${4:?output directory}
shift 4

repo=${ATOMIC_REPO:-SPOOKEXE/atomic-game-engine}
tag="v$version"

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
. "$root/scripts/release/package-stage.sh"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# The products, in catalogue order. `installer` ships but is not offered
# by the installer itself; see the header.
components="client studio server cdn launcher installer"
manifest_components="client studio server cdn launcher"
runtime=yes
if [ $# -gt 0 ]; then
	runtime=""
	selected=""
	for component in "$@"; do
		case " $components runtime " in
			*" $component "*) ;;
			*) echo "no such component: $component" >&2; exit 2 ;;
		esac
		if [ "$component" = runtime ]; then runtime=yes; else selected="$selected $component"; fi
	done
	components=$selected
fi

extension=$(archive_extension "$platform")

sha256_of() {
	if command -v sha256sum > /dev/null 2>&1; then
		sha256sum "$1" | cut -d' ' -f1
	else
		"$(command -v python3 || command -v python)" -c \
			'import hashlib,sys; print(hashlib.sha256(open(sys.argv[1],"rb").read()).hexdigest())' "$1"
	fi
}

# One program with its notices in $1, for a component archive or a half of the runtime one.
stage_tree() {
	stage_program "$build" "$2" "$1" "$platform"
	stage_notices "$1"
}

# Archive the staged tree at $1 under the name for $2, write its digest
# sidecar, and - when $4 is set - append a manifest entry for $2 whose
# `requires` is the JSON array literal in $3.
archive_tree() {
	local directory=$1 id=$2 requires=$3 in_manifest=$4
	local name="atomic-$id-$version-$platform"
	local archive="$absolute/$name.$extension"
	local relative="${directory#"$work"/}"
	archive_stage "$work" "$relative" "$archive"
	local digest
	digest=$(sha256_of "$archive")
	printf '%s  %s\n' "$digest" "$(basename "$archive")" > "$archive.sha256"
	echo "$archive"

	if [ -n "$in_manifest" ]; then
		local size
		size=$(wc -c < "$archive" | tr -d ' ')
		local url="https://github.com/$repo/releases/download/$tag/$name.$extension"
		entries="$entries
    {
      \"id\": \"$id\",
      \"archive\": \"$name.$extension\",
      \"url\": \"$url\",
      \"sha256\": \"$digest\",
      \"size\": $size,
      \"requires\": $requires
    },"
	fi
}

mkdir -p "$outdir"
absolute=$(cd "$outdir" && pwd)

entries=""
for component in $components; do
	stage_tree "$work/$component" "$component"
	case " $manifest_components " in
		*" $component "*) archive_tree "$work/$component" "$component" '[]' manifest ;;
		*)                archive_tree "$work/$component" "$component" '[]' '' ;;
	esac
done

# The runtime: one archive holding the client and the launcher under a
# top-level `runtime/` directory, so a single download installs the pair
# and the launcher finds the client beside it, as it does in any staged
# tree. This is the RPGMV-style bundle: install once, run any game.
if [ -n "$runtime" ]; then
	stage_tree "$work/runtime/client" client
	stage_tree "$work/runtime/launcher" launcher
	archive_tree "$work/runtime" runtime '["client", "launcher"]' manifest
fi

# The leading and trailing commas of the accumulated entries are removed
# by the closing brace of the array: the first entry has a comma after it
# only because the list is built by appending, so trim the last one.
entries=${entries%?}
cat > "$absolute/manifest-$platform.json" <<MANIFEST
{
  "version": "$version",
  "platform": "$platform",
  "repo": "$repo",
  "release_tag": "$tag",
  "components": [$entries
  ]
}
MANIFEST
echo "$absolute/manifest-$platform.json"
