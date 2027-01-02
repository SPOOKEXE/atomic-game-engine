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
# REF and its Luau are looked up before anything changes, so a bad REF leaves the
# pins alone. A run cut off after that is finished by running it again: the pins,
# the checkouts and the notices are each brought to REF, whatever state they are
# in. `just luau-bump` runs this and then the validation suite.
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
head_of() { git -C "$1" rev-parse HEAD 2> /dev/null || true; }
have() { git -C "$1" cat-file -e "$2^{commit}" 2> /dev/null; }

# The release tag at commit $2 of submodule $1, or the short commit.
# The peeled `^{}` line is what names the commit of an annotated tag.
version() {
    local tag
    # `set -e` does not reach into `$(...)`, so the failure is passed on by hand.
    tag=$(git -C "$1" ls-remote --tags origin |
        sed -nE "s#^$2[[:space:]]+refs/tags/([0-9]+(\.[0-9]+)+)(\^\{\})?\$#\1#p" | sort -V | tail -1) || return 1
    echo "${tag:-${2:0:7}}"
}

# `just setup` skips luau-lsp, so the first run clones it at its current pin.
for path in "$lsp" "$luau"; do
    [ -e "$path/.git" ] || git submodule update --init --checkout --depth 1 -- "$path"
done

newest=no
if [ "$ref" = latest ]; then
    newest=yes
    ref=$(git -C "$lsp" ls-remote --tags --refs origin |
        sed -nE 's#.*refs/tags/([0-9]+\.[0-9]+\.[0-9]+)$#\1#p' | sort -V | tail -1)
    [ -n "$ref" ] || fail "luau-lsp has no release tag."
fi

old_lsp=$(pin "$lsp")
old_luau=$(pin "$luau")
have "$lsp" "$old_lsp" || git -C "$lsp" fetch --quiet --depth 1 origin "$old_lsp"

git -C "$lsp" fetch --quiet --depth 1 origin "$ref" || fail "luau-lsp has no '$ref' to fetch."
new_lsp=$(git -C "$lsp" rev-parse --verify 'FETCH_HEAD^{commit}')
new_luau=$(git -C "$lsp" rev-parse --verify "$new_lsp:luau")

# A pin taken from a branch can be newer than the last release. `latest` must not
# move it back, and a REF given by name may. Two pins that disagree are no choice
# to protect, so those always move.
if [ "$newest" = yes ] && [ "$old_luau" = "$(git -C "$lsp" rev-parse --verify "$old_lsp:luau")" ] &&
    [ "$(git -C "$lsp" show -s --format=%ct "$old_lsp")" -gt \
      "$(git -C "$lsp" show -s --format=%ct "$new_lsp")" ]; then
    echo "luau-bump: the pin is newer than release $ref. Name a REF to move it back."
    exit 0
fi

lsp_version=$(version "$lsp" "$new_lsp")
luau_version=$(version "$luau" "$new_luau")
old_lsp_version=$(version "$lsp" "$old_lsp")
old_luau_version=$(version "$luau" "$old_luau")
echo "luau-lsp  $old_lsp_version -> $lsp_version"
echo "luau      $old_luau_version -> $luau_version"

if [ "$check" = yes ]; then
    if [ "$old_lsp $old_luau" = "$new_lsp $new_luau" ]; then
        echo "luau-bump: already pinned to $ref."
    else
        echo "luau-bump: the pins can move. Run: just luau-bump $ref"
    fi
    exit 0
fi

for name in luau-lsp Luau; do
    grep -qF "| [$name](" "$notices" || fail "$notices has no row for $name."
done

if [ "$old_lsp $old_luau $(head_of "$lsp") $(head_of "$lsp/luau") $(head_of "$luau")" != \
     "$new_lsp $new_luau $new_lsp $new_luau $new_luau" ]; then
    for path in "$lsp" "$lsp/luau" "$luau"; do
        [ -e "$path/.git" ] || continue
        git -C "$path" diff --quiet --ignore-submodules=all HEAD ||
            fail "$path has local edits. Move them to mono.vendor/patches/ or discard them."
    done
    have "$luau" "$new_luau" || git -C "$luau" fetch --quiet --depth 1 origin "$new_luau"

    git update-index --cacheinfo "160000,$new_lsp,$lsp" --cacheinfo "160000,$new_luau,$luau"
    git submodule --quiet update --init --recursive --checkout --depth 1 -- "$lsp" "$luau"
fi

# The first code span after the link is the version. `sed -i` takes its suffix
# differently on macOS, so the result goes through a variable instead.
text=$(sed -E \
    -e "s#^(\| \[luau-lsp\]\([^)]*\) \| )\`[^\`]*\`#\1\`$lsp_version\`#" \
    -e "s#^(\| \[Luau\]\([^)]*\) \| )\`[^\`]*\`#\1\`$luau_version\`#" "$notices")
if [ "$text" != "$(cat "$notices")" ]; then
    printf '%s\n' "$text" > "$notices"
fi

if [ "$old_lsp $old_luau" = "$new_lsp $new_luau" ]; then
    echo "luau-bump: already pinned to $ref."
    exit 0
fi
echo "luau-bump: both pins are staged and $notices has the new versions."
echo "To go back: scripts/toolchain/luau-bump.sh $old_lsp"
