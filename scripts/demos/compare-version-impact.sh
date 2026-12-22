#!/usr/bin/env bash
# Collect a baseline and this tree on one host and write how they differ to
# docs/version-impacts/<timestamp>-<version>-version-impact.md. A demo that costs
# more is reported there and does not fail the run; a missing measurement does.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
version=v$(tr -d '[:space:]' < "$root/VERSION")
baseline_ref=${1:-}
if [[ -z "$baseline_ref" ]]; then
	# The release tag that sorts just before this version, tagged yet or not.
	baseline_ref=$({ git -C "$root" tag --list 'v*'; echo "$version"; } | sort -Vu | grep -Fx -B1 -- "$version" | head -1)
	[[ "$baseline_ref" != "$version" ]] || {
		echo "no release tag before $version; run git fetch --tags or name a baseline" >&2
		exit 2
	}
fi
baseline=$(git -C "$root" rev-parse --verify "$baseline_ref^{commit}")
stamp=$(date -u +%Y%m%dT%H%M%SZ)
document="$root/docs/version-impacts/$stamp-$version-version-impact.md"
echo "comparing $version with $baseline_ref into ${document#"$root/"}"
reference="$root/.cache/build/version-impact-reference"
candidate_build="$root/.cache/build/profile"
if [[ ! -d "$reference/.git" && ! -f "$reference/.git" ]]; then
	git -C "$root" worktree add --detach "$reference" "$baseline"
fi
# An earlier run may have left the worktree on another baseline. Git refuses the
# switch when somebody edited files there.
git -C "$reference" checkout --quiet --detach "$baseline"
git -C "$reference" submodule update --init --recursive --jobs 8
if [[ ! -f "$reference/mono.vendor/shaderc/third_party/glslang/CMakeLists.txt" ]]; then
	(cd "$reference" && python3 mono.vendor/shaderc/utils/git-sync-deps)
fi
for source_root in "$reference" "$root"; do
	(cd "$source_root" && cmake --preset profile -DMONO_BUILD_BENCH=ON && cmake --build --preset profile --target client server benchrunner -j "${BUILD_JOBS:-8}")
done
reference_output="$reference/.cache/build/profile/version-impact/$stamp-$$"
candidate_output="$candidate_build/version-impact/$stamp-$$"
# Use the candidate's workload list for both: additions are explicit unavailable
# rows in the old revision, rather than disappearing from coverage.
bash "$root/scripts/demos/version-impact.sh" --root "$reference" --build "$reference/.cache/build/profile" --output "$reference_output" --label "$baseline_ref" --workloads "$root/scripts/demos/version-impact-workloads.tsv" --allow-added-missing
bash "$root/scripts/demos/version-impact.sh" --root "$root" --build "$candidate_build" --output "$candidate_output" --label "$version"
"$candidate_build/tools/benchrunner" --demo-compare "$reference_output" "$candidate_output" --demo-advisory --demo-cost-basis "${DEMO_COST_BASIS:-wall}" --demo-document "$document" > /dev/null || status=$?
[[ ! -f "$document" ]] || echo "wrote ${document#"$root/"}"
exit "${status:-0}"
