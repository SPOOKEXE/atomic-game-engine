#!/usr/bin/env bash
#
# The browser client as one archive, from a built `browser` preset.
#
#   scripts/release/package-browser.sh .cache/build/browser 0.28.0 dist
#
# Out comes atomic-browser-<version>.zip, the same for every platform: the page with the baked
# assets of its demos, and the script that serves it. `just browser-page` builds the page.

set -euo pipefail

build=${1:?build directory}
version=${2:?version}
outdir=${3:?output directory}

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
. "$root/scripts/release/package-stage.sh"

page="$build/page"
for file in index.html client-page.js client.js client.wasm engine.js engine.data demos.json demoassets; do
	[ -e "$page/$file" ] || package_failed "not in $page: $file" \
		"  Build the target browser_page before packaging it."
done
# The client asks for each of these by name, and a page without one shows a hole.
while read -r name; do
	[ -z "$name" ] || [ -f "$page/$name" ] || package_failed "not in $page: $name"
done < "$build/mono.browserclient/demoassets.txt"

name="atomic-browser-$version"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/$name" "$outdir"
# The assets are a link to those of the native build.
cp -RL "$page" "$work/$name/page"
cp "$root/mono.browserclient/serve.py" "$work/$name/"
stage_notices "$work/$name"
cat > "$work/$name/README.txt" << 'TEXT'
The Atomic client in a web page, for desktop Chrome or Edge 137 and later.

Python 3 serves it to this machine:

    python3 serve.py page 8080

Then open http://localhost:8080 and pick a demo or a server.

Opening index.html as a file does not work. To publish the page, serve it over HTTPS with the two
Cross-Origin headers that serve.py sends.
TEXT

archive="$(cd "$outdir" && pwd)/$name.zip"
archive_stage "$work" "$name" "$archive"
echo "$archive"
