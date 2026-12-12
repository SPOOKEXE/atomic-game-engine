#!/usr/bin/env bash
#
# Move `mono.vendor/luau-lsp` and `mono.vendor/luau` to one Luau revision.
#
#   luau-bump.sh [REF]           REF is a luau-lsp tag, branch or full commit.
#                                `latest`, the default, is its newest release tag.
#   luau-bump.sh --check [REF]   Compare the pins with REF and change nothing.
#
# luau-lsp decides the Luau revision: it nests the one it compiles against, and
# this pins the engine to the same commit. Both pins are staged, because
# `vendor-tree.sh` restores a checkout that does not match the index. The version
# column of docs/THIRD_PARTY_NOTICES.md is rewritten and left for review.
#
# Both commits are fetched before anything changes, so a network failure or a bad
# REF leaves the pins alone. A second run at the same REF changes nothing.
# `just luau-bump` runs this and then the validation suite.
set -euo pipefail

check=no
if [ "${1:-}" = --check ]; then
    check=yes
    shift
fi
ref=${1:-latest}

cd "$(git rev-parse --show-toplevel)"
# A Git hook exports variables that would point `git -C` at the superproject.
unset $(git rev-parse --local-env-vars)

lsp=mono.vendor/luau-lsp
luau=mono.vendor/luau
notices=docs/THIRD_PARTY_NOTICES.md

fail() {
    echo "luau-bump: $1" >&2
    exit 1
}

pin() { git ls-files --stage -- "$1" | cut -d' ' -f2; }

# The release tag at commit $2 of submodule $1, or the short commit.
# The peeled `^{}` line is what names the commit of an annotated tag.
version() {
    local tag
    tag=$(git -C "$1" ls-remote --tags origin |
        sed -nE "s|^$2[[:space:]]+refs/tags/([0-9]+(\.[0-9]+)+)(\^\{\})?$|\1|p" | sort -V | tail -1)
    echo "${tag:-${2:0:7}}"
}

# Rewrite the version cell of the notices row that starts with `| [$1](`.
set_notice() {
    sed -i -E "s/^(\| \[$1\]\([^)]*\) \| )\`[^\`]*\`/\1\`$2\`/" "$notices"
}

# `just setup` skips luau-lsp, so the first run clones it at its current pin.
for path in "$lsp" "$luau"; do
    [ -e "$path/.git" ] || git submodule update --init --checkout --depth 1 -- "$path"
done

if [ "$ref" = latest ]; then
    ref=$(git -C "$lsp" ls-remote --tags --refs origin |
        sed -nE 's|.*refs/tags/([0-9]+\.[0-9]+\.[0-9]+)$|\1|p' | sort -V | tail -1)
    [ -n "$ref" ] || fail "luau-lsp has no release tag."
    newest=yes
fi

old_lsp=$(pin "$lsp")
old_luau=$(pin "$luau")

git -C "$lsp" fetch --quiet --depth 1 origin "$ref" || fail "luau-lsp has no '$ref' to fetch."
new_lsp=$(git -C "$lsp" rev-parse --verify 'FETCH_HEAD^{commit}')
new_luau=$(git -C "$lsp" rev-parse --verify "$new_lsp:luau")

echo "luau-lsp  $(version "$lsp" "$old_lsp") -> $(version "$lsp" "$new_lsp")"
echo "luau      $(version "$luau" "$old_luau") -> $(version "$luau" "$new_luau")"

# An interrupted bump leaves the index ahead of the checkouts, so both are read.
head() { git -C "$1" rev-parse HEAD 2> /dev/null || true; }
pins="$old_lsp $old_luau"
checkouts="$(head "$lsp") $(head "$lsp/luau") $(head "$luau")"
if [ "$pins" = "$new_lsp $new_luau" ] && [ "$checkouts" = "$new_lsp $new_luau $new_luau" ]; then
    echo "luau-bump: already pinned to $ref."
    exit 0
fi

# A pin taken from a branch can be newer than the last release. `latest` must not
# move it back; a REF given by name may.
if [ "${newest:-}" = yes ]; then
    git -C "$lsp" cat-file -e "$old_lsp^{commit}" 2> /dev/null ||
        git -C "$lsp" fetch --quiet --depth 1 origin "$old_lsp"
    if [ "$(git -C "$lsp" show -s --format=%ct "$old_lsp")" -gt \
         "$(git -C "$lsp" show -s --format=%ct "$new_lsp")" ]; then
        echo "luau-bump: the pin is newer than release $ref. Name a REF to move it back."
        exit 0
    fi
fi

if [ "$check" = yes ]; then
    echo "luau-bump: the pins can move. Run: just luau-bump $ref"
    exit 0
fi

for path in "$lsp" "$lsp/luau" "$luau"; do
    [ -e "$path/.git" ] || continue
    git -C "$path" diff --quiet --ignore-submodules=all HEAD ||
        fail "$path has local edits. Move them to mono.vendor/patches/ or discard them."
done

for name in luau-lsp Luau; do
    grep -qF "| [$name](" "$notices" || fail "$notices has no row for $name."
done

git -C "$luau" fetch --quiet --depth 1 origin "$new_luau"

git update-index --cacheinfo "160000,$new_lsp,$lsp" --cacheinfo "160000,$new_luau,$luau"
git submodule --quiet update --init --recursive --checkout --depth 1 -- "$lsp" "$luau"
set_notice luau-lsp "$(version "$lsp" "$new_lsp")"
set_notice Luau "$(version "$luau" "$new_luau")"

echo ""
echo "luau-bump: both pins are staged and $notices is updated."
echo "To go back:"
echo "    git restore --staged --worktree -- $notices"
echo "    git restore --staged -- $lsp $luau"
echo "    git submodule update --recursive --checkout -- $lsp $luau"
