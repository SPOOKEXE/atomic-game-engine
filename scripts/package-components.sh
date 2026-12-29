#!/usr/bin/env bash
#
# One archive per component, from a built `release` preset.
#
#   scripts/package-components.sh .cache/build/release 0.29.0 linux-x86_64 dist
#   scripts/package-components.sh .cache/build/release 0.29.0 linux-x86_64 dist cdn runtime
#
# With component names after the output directory, only those are packaged and
# only those have to be built.
#
# The combined archive from package-release.sh is the whole engine in one
# download. These are the same staged trees, one component at a time, so a
# client, a server, a CDN host and an editor can each be installed without
# the other three - which is what the installer offers checkboxes for and
# what a CDN-only machine actually wants. Every archive keeps the shape the
# rest of the release keeps: a top-level `<component>/` directory holding
# the binary and everything beside it, so unpacking one anywhere is a
# working program, and the installer can drop it at `<root>/<component>/`
# without rearranging anything.
#
# Alongside each archive goes a `.sha256` sidecar, and alongside all of
# them a `manifest-<platform>.json` the installer reads first. The platform is
# in the name because every platform's build uploads into one release. The manifest names
# every component archive with its digest and download URL; the installer
# verifies the digest before it extracts anything, and offers no component
# whose digest it cannot see.
#
# Scene programs (client, studio, server) carry their `examples/` tree and
# a program-local `assets/demoassets`, because a lone install has no
# sibling programs to borrow them from. `PackagedRoot` looks beside the
# running program first for exactly this reason. The `installer` itself
# gets an archive too - a portable copy of the front door - but it is not
# listed in the manifest: the installer does not install itself. Finally
# there is a `runtime` archive holding the client and the launcher under
# one top-level `runtime/` directory: the RPGMV-style bundle, one download
# that installs the pair the launcher expects to find beside each other.
#
# Debug information is stripped the same way package-release.sh strips it,
# for the same reason: a download is not where DWARF belongs.

set -euo pipefail

build=${1:?build directory}
version=${2:?version}
platform=${3:?platform label, e.g. linux-x86_64}
outdir=${4:?output directory}
shift 4

repo=${ATOMIC_REPO:-SPOOKEXE/atomic-game-engine}
tag="v$version"

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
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

# What has to be built: the components, and the two programs of the runtime.
programs=$components
[ -z "$runtime" ] || programs="$programs client launcher"

# The programs that link `Engine::examples`, and therefore the ones the
# demo scenes and baked demo assets have to travel with.
scene_programs="client studio server"

case $platform in
	windows-*) extension=zip ;;
	*)         extension=tar.gz ;;
esac

case $(uname -s) in
	Darwin) strip_flags="-S" ;;
	*)      strip_flags="--strip-debug" ;;
esac

# A test hook forces a fault or overrides an output, so no archive may hold
# one. The same check package-release.sh makes, per component.
python_command=$(command -v python3 || command -v python)
for component in $programs; do
	if [ ! -d "$build/$component" ]; then
		echo "not staged in $build: $component" >&2
		echo "  Build every program before packaging it." >&2
		exit 1
	fi
	binary="$build/$component/$component"
	[ ! -f "$binary.exe" ] || binary="$binary.exe"
	"$python_command" "$root/scripts/hooks-doc.py" --absent-from "$binary"
done

needs_scenes=""
for program in $scene_programs; do
	case " $programs " in *" $program "*) needs_scenes=yes ;; esac
done
scenes="$build/assets/examples"
if [ -n "$needs_scenes" ] && [ ! -d "$scenes" ]; then
	echo "no example tree at $scenes" >&2
	echo "  Engine::examples stages them during the build; an absent tree is a partial build." >&2
	exit 1
fi
demo_assets="$build/assets/demoassets"
if [ -n "$needs_scenes" ] && [ ! -f "$demo_assets.stamp" ]; then
	echo "no baked demo assets at $demo_assets" >&2
	echo "  Engine::examples bakes them during the build; an absent stamp is a partial build." >&2
	exit 1
fi

sha256_of() {
	if command -v sha256sum > /dev/null 2>&1; then
		sha256sum "$1" | cut -d' ' -f1
	else
		"$python_command" -c 'import hashlib,sys; print(hashlib.sha256(open(sys.argv[1],"rb").read()).hexdigest())' "$1"
	fi
}

# Strip one staged directory in place. Named explicitly rather than found
# by walking the tree, as in package-release.sh: one binary and whatever
# shared libraries were staged beside it.
strip_stage() {
	local directory=$1 program=$2
	case $platform in
		windows-*)
			find "$directory" \( -name '*.pdb' -o -name '*.ilk' \) -delete
			local windows_strip=${STRIP:-}
			if [ -z "$windows_strip" ]; then
				for candidate in x86_64-w64-mingw32-strip strip; do
					if command -v "$candidate" > /dev/null 2>&1; then
						windows_strip=$candidate
						break
					fi
				done
			fi
			if [ -z "$windows_strip" ]; then
				echo "no strip found - shipping $program as it is." >&2
				return 0
			fi
			for binary in "$directory/$program.exe" "$directory"/*.dll; do
				[ -f "$binary" ] || continue
				"$windows_strip" --strip-debug "$binary" ||
					echo "  $windows_strip could not strip $binary" >&2
			done
			;;
		*)
			strip $strip_flags "$directory/$program"
			for library in "$directory"/*.so* "$directory"/*.dylib; do
				[ -f "$library" ] || continue
				[ "${library##*/}" = libMoltenVK.dylib ] && continue
				strip $strip_flags "$library"
			done
			;;
	esac
}

# Stage one program tree into $1 (a fresh directory): the staged program,
# the example scenes and baked demo assets a scene program needs, the
# licence and a version stamp, stripped. The same staging serves a
# single-component archive and each tree of the runtime archive.
stage_tree() {
	local directory=$1 program=$2
	mkdir -p "$directory"
	cp -a "$build/$program/." "$directory/"

	case " $scene_programs " in
		*" $program "*)
			cp -a "$scenes" "$directory/examples"
			mkdir -p "$directory/assets"
			cp -a "$demo_assets" "$directory/assets/demoassets"
			for baked in "$build"/assets/@*/demoassets; do
				[ -d "$baked" ] || continue
				profile=$(dirname "${baked#"$build/assets/"}")
				mkdir -p "$directory/assets/$profile"
				cp -a "$baked" "$directory/assets/$profile/demoassets"
			done
			;;
	esac

	case $platform in
		macos-*) ;;
		*) find "$directory" -path '*/shaders/*' -name '*.msl' -delete ;;
	esac

	# The licence travels with the binaries or the licence is not served.
	cp "$root/LICENSE" "$root/docs/THIRD_PARTY_NOTICES.md" "$directory/"
	printf '%s\n' "$version" > "$directory/VERSION"

	strip_stage "$directory" "$program"
}

# Archive the staged tree at $1 under the name for $2, write its digest
# sidecar, and - when $4 is set - append a manifest entry for $2 whose
# `requires` is the JSON array literal in $3.
archive_tree() {
	local directory=$1 id=$2 requires=$3 in_manifest=$4
	local name="atomic-$id-$version-$platform"
	local archive="$absolute/$name.$extension"
	local relative="${directory#"$work"/}"
	case $platform in
		windows-*)
			(cd "$work" && cmake -E tar cf "$archive" --format=zip -- "$relative")
			;;
		*)
			(cd "$work" && cmake -E tar czf "$archive" -- "$relative")
			;;
	esac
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
