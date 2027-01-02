#!/usr/bin/env bash
#
# What a release offers for one platform, from a built `release` preset.
#
#   scripts/release/package-release.sh .cache/build/release 0.18.0 linux-x86_64 dist
#   scripts/release/package-release.sh .cache/build/dist-dev 0.18.0 linux-x86_64 dist dev
#
# The fifth argument labels the flavour and is empty for the shipped one. `dev`
# is the same tree built from the `dist-dev` preset - optimised at -O1 with the
# heap profiler left in - and it exists so that "it is slow" and "it ran out of
# memory" have an archive somebody can answer them from without building the
# engine. It ships as a second archive rather than as a second release, so the
# version being reported on is the version beside it.
#
# Runs on Linux, macOS and Windows - git-bash on a Windows runner is a bash. That
# is why this is not three scripts.
#
# What comes out, for the shipped flavour:
#
#   atomic-<program>-<version>-<platform>[.exe]   one program, one file, nothing to unpack
#   atomic-<version>-<platform>.tar.gz or .zip    all of them, and what `dev` makes too
#   package-appimage.sh                           desktop images, on Linux
#   package-components.sh                         what the installer downloads

set -euo pipefail

build=${1:?build directory}
version=${2:?version}
platform=${3:?platform label, e.g. linux-x86_64}
outdir=${4:?output directory}
flavour=${5:-}

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
. "$root/scripts/release/package-stage.sh"

# The six products. `unified_tests` is a diagnostic harness rather than
# a product and is deliberately not here; RUNNING.md is where it is described.
programs="client studio server cdn launcher installer"

name="atomic-$version-$platform${flavour:+-$flavour}"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/$name" "$outdir"
absolute=$(cd "$outdir" && pwd)

# One folder for each program: `core::Paths::Sibling` looks for `<name>/<name>`, so the
# launcher of an unpacked archive finds the others.
for program in $programs; do
	stage_program "$build" "$program" "$work/$name/$program" "$platform"
done
stage_notices "$work/$name"
cp "$root/README.md" "$work/$name/"

archive="$absolute/$name.$(archive_extension "$platform")"
archive_stage "$work" "$name" "$archive"
echo "$archive"

# The dev flavour is a diagnostic archive that somebody unpacks, not a set of downloads.
[ -z "$flavour" ] || exit 0

for program in $programs; do
	file=$(program_file "$program" "$platform")
	# The suffix of a Windows program stays last.
	download="$absolute/atomic-$program-$version-$platform${file#"$program"}"
	cp "$work/$name/$program/$file" "$download"
	echo "$download"
done

# Three images, and the third is the whole engine. `client` and `studio` are each one
# windowed program and stand alone. `launcher` carries the other four with it, because a
# launcher that cannot see them is a window with every mode greyed out. `server` and `cdn`
# get none: they are daemons.
case $platform in
	linux-*)
		# All three images share one builder. A supplied tool also lets local
		# rebuilds reuse a validated download.
		appimage_tool=${APPIMAGETOOL:-}
		if [ -z "$appimage_tool" ]; then
			appimage_tool="$work/appimagetool"
			arch=$(uname -m)
			curl -fsSL -o "$appimage_tool" \
				"https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-$arch.AppImage"
			chmod +x "$appimage_tool"
		fi

		# appimagetool extracts into a shared temporary location. Concurrent calls
		# can corrupt that extraction, so the independent AppDirs still run through
		# one tool process at a time.
		image() {
			local program=$1
			shift
			APPIMAGETOOL="$appimage_tool" "$root/scripts/release/package-appimage.sh" \
				"$program" "$work/$name/$program" "$version" "$absolute" "$@"
		}
		image client
		image studio
		image launcher "$work/$name"/{client,studio,server,cdn}
		;;
esac

# Per-component archives and their manifest. The manifest the installer reads must name the
# release the tag points at, and its download URLs name the repository, which the workflow
# passes through ATOMIC_REPO.
"$root/scripts/release/package-components.sh" "$build" "$version" "$platform" "$absolute"
