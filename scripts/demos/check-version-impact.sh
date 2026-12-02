#!/usr/bin/env bash
# Fails unless docs/VERSION_IMPACT.md holds a measurement of this version.
#
# The comparison builds two revisions and runs every demo three times, which is
# too slow for CI, so it runs locally with `just demo-impact` once before a pull
# request. This check is what makes that step required: the document's last
# measured section must be named after `VERSION` and its source commit must be
# part of this branch.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
document=${1:-"$root/docs/VERSION_IMPACT.md"}
version="v$(tr -d '[:space:]' < "$root/VERSION")"
fail() {
	echo "version impact: $1" >&2
	echo "run \`just demo-impact\` and commit docs/VERSION_IMPACT.md before opening a pull request" >&2
	exit 1
}
[[ -f "$document" ]] || fail "no document at $document"
label=$(grep -E '^### ' "$document" | tail -n 1 | cut -c5-)
[[ "$label" == "$version" ]] || fail "last measured section is '${label:-none}', expected '$version'"
source=$(grep -E '^Source: `[0-9a-f]{40}`' "$document" | tail -n 1 | cut -d'`' -f2)
[[ -n "$source" ]] || fail "the $version section names no source commit"
git -C "$root" merge-base --is-ancestor "$source" HEAD 2>/dev/null ||
	fail "measured commit $source is not part of this branch"
echo "version impact ok - $version measured at ${source:0:9}"
