# Capture the fixed demo set in three independent fifteen-second processes each.
[group('bench')]
demo-bench label="current":
    cmake --preset profile -DMONO_BUILD_BENCH=ON
    cmake --build --preset profile --target client server benchrunner
    bash scripts/demos/version-impact.sh --label "{{label}}" --output ".cache/build/profile/version-impact/$(date -u +%Y%m%dT%H%M%SZ)-$$"

# Build this tree and a baseline, run every demo on both, and write what changed
# to docs/version-impacts/, which git ignores. Without a baseline it compares
# with the newest release tag before VERSION.
[group('bench')]
[doc("Compare every demo with the last release and write docs/version-impacts/.")]
version-impact baseline="":
    bash scripts/demos/compare-version-impact.sh "{{baseline}}"
