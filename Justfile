# The engine developer's entry point. The only thing that knows how to drive
# CMake, the submodules and the test runner together.
#
# Game developers use the `atomic` CLI instead, and it never invokes CMake.

# The preset every recipe works against, and the directory it produces.
#
# Override it on the command line, before the recipe name:
#
#   just preset=release build
#   just preset=release run --stats
#   just preset=server test
#
# Not as a recipe parameter. `build` is derived from `preset` at parse time and
# a parameter cannot reach it, so `just test server` used to configure the
# server preset and then run the *dev* preset's binaries - a mismatch nothing
# reported. One override, applied before anything is derived, is the only form
# that cannot go wrong that way.
preset := "dev"

_default:
    @just --list --unsorted

build  := ".cache/build/" + preset

# Every first-party .cpp and .hpp. The directory list is explicit rather than
# `find .` so that mono.vendor/ is never touched - reformatting a submodule
# turns every future update into a conflict.
# Every directory holding first-party C++, and `mono.vendor` is the only one
# left out - their code, their style, and reformatting it would make every
# future bump a merge conflict.
#
# **`mono.studio` was missing until v0.18.0 and that was not deliberate.** It is
# the largest first-party module in the repository and it had never been
# formatted or checked, so the drift had been accumulating for as long as the
# list has existed: 722 violations across 49 files the first time it was asked.
# A list that is a subset of what it claims to cover is worse than a shorter
# claim, because `format-check ok` reads as "the tree is formatted".
mono_sources := "mono.engine mono.complexsims/suites mono.client mono.server mono.studio mono.unified_tests mono.cdn mono.launcher mono.network mono.discord mono.tools mono.build"

# Finding it is two problems, not one.
#
# `.clang-format` sets `BinPackParameters: OnePerLine`, which is an enum
# introduced in clang-format 21. Every older version reads that key as a boolean
# and stops with "invalid boolean" - a message that reads like the config is
# broken rather than the tool being too old, and which sent one person down the
# wrong path already.
#
# And installing clang-format-21 on Ubuntu leaves no unversioned `clang-format`
# on PATH, so looking for that name alone finds nothing on a machine that has
# exactly the right tool sitting next to it.
#
# So: search the versioned names too, and check the version rather than trusting
# whatever answers to the bare name.
#
# **The major is pinned, and "21 or newer" was the bug.** Two majors do not agree
# on the same file - include grouping and the wrapping of a long call are both
# places they differ - so a rule that accepted a range made the formatting a
# property of the machine. A box carrying an unversioned 21 *and* a versioned 23
# formatted with 21 because the bare name was tried first; a box with only 23
# formatted with 23; and the diff between them landed on files nobody had
# touched, which is what everybody was reverting by hand.
#
# One number, in one place, and an escape for somebody who knowingly wants
# another: `CLANG_FORMAT=clang-format-23 just format`. A deliberate override is a
# decision taken out loud, where "whatever answered first" is nobody's decision
# at all.
clang_format_major := "21"

find-clang-format := '''
    cf="${CLANG_FORMAT:-}"
    if [ -n "$cf" ]; then
        command -v "$cf" > /dev/null || { echo "CLANG_FORMAT=$cf is not on PATH." >&2; exit 1; }
    else
        for candidate in clang-format-$CLANG_FORMAT_MAJOR clang-format; do
            command -v "$candidate" > /dev/null || continue
            major=$("$candidate" --version | sed -nE 's/.*version ([0-9]+)\..*/\1/p')
            if [ "$major" = "$CLANG_FORMAT_MAJOR" ]; then cf="$candidate"; break; fi
        done
    fi
    if [ -z "$cf" ]; then
        echo "no clang-format $CLANG_FORMAT_MAJOR on PATH (.clang-format is written for it)." >&2
        echo "  install:  sudo apt install clang-format-$CLANG_FORMAT_MAJOR     # apt.llvm.org" >&2
        echo "  link it:  sudo update-alternatives --install /usr/bin/clang-format \\" >&2
        echo "                clang-format /usr/bin/clang-format-$CLANG_FORMAT_MAJOR 100" >&2
        echo "  or, deliberately:  CLANG_FORMAT=clang-format-NN just <recipe>" >&2
        exit 1
    fi
    cf_major=$("$cf" --version | sed -nE 's/.*version ([0-9]+)\..*/\1/p')
    if [ "$cf_major" != "$CLANG_FORMAT_MAJOR" ]; then
        echo "warning: formatting with clang-format $cf_major, not the pinned $CLANG_FORMAT_MAJOR." >&2
        echo "         expect files you did not touch to reflow." >&2
    fi
'''

# Setup and build.

# Submodules, and anything else a fresh clone needs before it can configure.
[group('setup')]
[doc("Initialize submodules, shader dependencies, and hooks.")]
setup: install-hooks
    git submodule update --init --recursive --depth 1
    # shaderc pins glslang, SPIRV-Tools and SPIRV-Headers in its own DEPS file
    # rather than as submodules, so the line above clones shaderc and leaves
    # third_party/ empty. Without this the client configure stops in
    # MonoVendor.cmake pointing back here.
    python3 mono.vendor/shaderc/utils/git-sync-deps
    if [ "$(uname -s)" = Darwin ]; then scripts/toolchain/fetch-moltenvk.sh; fi
    @echo "vendors ready"

# Point git at the hooks this repository carries. Once per clone.
#
# **`core.hooksPath`, so the hook is a file in the tree rather than a thing
# somebody remembers to copy.** `.git/hooks/` is not cloned and not reviewable;
# `.githooks/` is both. The cost is that the pointer is per-clone local config,
# which is why `just setup` runs this - a fresh clone's first command installs
# it, and nobody has to be told twice.
#
# Safe to re-run, and it refuses rather than silently replacing a hooksPath
# somebody else set - a hook you did not install running on your push is worse
# than no hook.
#
# Installs `.githooks/pre-commit`, a few seconds of checks scoped to the staged
# paths, and `.githooks/pre-push`, which runs `just preset=ci check-pr`.
[group('setup')]
[doc("Install the repository pre-commit and pre-push hooks.")]
install-hooks:
    #!/usr/bin/env bash
    set -euo pipefail
    existing=$(git config --local --get core.hooksPath || true)
    if [ -n "$existing" ] && [ "$existing" != ".githooks" ]; then
        echo "core.hooksPath is already '$existing', not .githooks - leaving it alone." >&2
        echo "  Set it yourself if you meant to:  git config core.hooksPath .githooks" >&2
        exit 1
    fi
    git config --local core.hooksPath .githooks
    chmod +x .githooks/*
    echo "hooks installed - .githooks/pre-commit checks the staged paths, .githooks/pre-push runs 'just preset=ci check-pr'."
    echo "Escape one deliberately with --no-verify on the commit or push"

# Compiler cache status, and its size. The build uses ccache or sccache when
# one is on PATH, shared across every preset - and the ccache default 5 GB cap
# is too small for this tree, so size it once per machine: `just ccache 20G`.
# Bare `just ccache` only reports. Absence is not an error, same as in the
# build itself: it says how to install one and stops.
[group('setup')]
[doc("Show compiler-cache status, or set its size.")]
ccache size="":
    #!/usr/bin/env bash
    set -euo pipefail
    if ! command -v ccache > /dev/null; then
        echo "ccache: none found. sudo apt install ccache (or brew install ccache), then \`just ccache 20G\`."
        exit 0
    fi
    if [ -n "{{size}}" ]; then ccache --max-size "{{size}}"; fi
    ccache -s | grep -E "Cache size|Hits:|Misses:|Cleanups" | awk '!seen[$0]++'

# Configure one preset. Safe to re-run; CMake reuses the cache.
[group('setup')]
[doc("Configure the selected preset.")]
configure: (_configure "always")

# Configures of one tree through `just` queue up here, because a second one that
# merely starts deletes the running one's compiler checks. For those started
# another way see mono.build/ConfigureLock.cmake. `needed` configures only when
# there is no build, or when CMakePresets.json is newer than it.
[private]
_configure when:
    #!/usr/bin/env bash
    set -euo pipefail
    mkdir -p "{{build}}"
    if command -v flock > /dev/null; then
        exec 8> "{{build}}/.configure.queue"
        flock 8
    fi
    if [ "{{when}}" = always ]; then
        cmake --preset {{preset}}
    elif [ ! -f {{build}}/build.ninja ] || [ CMakePresets.json -nt {{build}}/CMakeCache.txt ]; then
        cmake --preset {{preset}} > /dev/null
    fi

# Build everything, or one target. `just build engine_ecs` builds one module.
#
# **The configure runs when there is no build directory, and otherwise Ninja
# decides.** An unconditional `cmake --preset` here would re-configure on every
# build including the ones with nothing to do, which is the whole of what a null
# build appears to cost. It is also unnecessary: `build.ninja` carries a
# regeneration edge over every `CMakeLists.txt`, every `.cmake` module and the
# `CONFIGURE_DEPENDS` glob check, so `cmake --build` re-configures itself the
# moment any of those changes.
#
# `CMakePresets.json` is the one input that edge does not name, and a preset
# that gains a cache variable would otherwise reach nobody who did not know to
# re-configure by hand. Hence the timestamp test rather than a bare existence
# test.
[group('setup')]
[doc("Build the selected preset, optionally one target.")]
build target="": (_configure "needed")
    #!/usr/bin/env bash
    set -euo pipefail
    # ccache appends one comment-delimited outcome per compiler call. Keeping the
    # log in the build tree makes its cumulative history match this preset rather
    # than mixing debug, release and unrelated checkouts. ccache runs from the
    # build directory, so this must be absolute.
    export CCACHE_STATSLOG="$PWD/{{build}}/ccache-stats.log"
    cmake --build --preset {{preset}} {{ if target == "" { "" } else { "--target " + target } }}

# Report only the Ninja edges and ccache outcomes from this build invocation.
# A partial log is still useful after a failed compile, and its exit status wins.
[group('setup')]
[doc("Build and report current-invocation edge, compiler-cache, and wall-clock timing.")]
build-profile target="": (_configure "needed")
    #!/usr/bin/env bash
    set -euo pipefail
    export CCACHE_STATSLOG="$PWD/{{build}}/ccache-stats.log"
    python3 scripts/toolchain/build-profile.py --build-dir "{{build}}" --stats-log "$CCACHE_STATSLOG" --run cmake --build --preset {{preset}} {{ if target == "" { "" } else { "--target " + target } }}

# One program and only its dependencies.
[group('setup')]
[doc("Build the client.")]
client: (build "client")

[group('setup')]
[doc("Build the server.")]
server: (build "server")

[group('setup')]
[doc("Build the content origin.")]
cdn: (build "cdn")

[group('setup')]
[doc("Build Studio.")]
studio: (build "studio")

[group('setup')]
[doc("Build the launcher.")]
launcher: (build "launcher")

# Shows which complete preset trees can be reclaimed without touching sources,
# downloads, the test signature cache or the shared compiler cache. `yes` is
# required to delete. dev and release are kept for the normal edit/ship loop;
# ci and the other checks can be rebuilt from their presets when needed.
[group('setup')]
[doc("Preview reclaimable preset build trees, or delete them with `yes`.")]
build-prune apply="no":
    #!/usr/bin/env bash
    set -euo pipefail
    case "{{apply}}" in
        no|yes) ;;
        *) echo "Use 'just build-prune' to preview or 'just build-prune yes' to delete." >&2; exit 2 ;;
    esac
    root=$PWD
    total=0
    for dir in .cache/build/*/; do
        [ -d "$dir" ] && [ ! -L "$dir" ] || continue
        name=${dir%/}
        name=${name##*/}
        case "$name" in dev|release) continue ;; esac
        cache="$dir/CMakeCache.txt"
        [ -f "$cache" ] || continue
        # A build directory copied from another checkout does not belong to us.
        if ! grep -qxF "CMAKE_HOME_DIRECTORY:INTERNAL=$root" "$cache"; then
            echo "skipping $dir: CMake source is not this checkout"
            continue
        fi
        bytes=$(du -sx --block-size=1 "$dir" | cut -f1)
        total=$((total + bytes))
        printf '%-28s %8d MiB\n' "$dir" "$((bytes / 1048576))"
        if [ "{{apply}}" = yes ]; then
            rm -rf -- "$dir"
        fi
    done
    printf '%s: %d MiB %s\n' build-prune "$((total / 1048576))" "$(if [ "{{apply}}" = yes ]; then echo reclaimed; else echo reclaimable; fi)"

# Preview or remove one build belonging to this checkout.
[group('setup')]
[doc("Preview or remove one build belonging to this checkout.")]
clean-build preset apply="no":
    @bash scripts/toolchain/clean-build.sh {{quote(preset)}} {{quote(apply)}}

[group('setup')]
[doc("Remove build directories.")]
clean:
    rm -rf .cache/build

# Everything derived, including the test cache.
[group('setup')]
[doc("Remove all derived files, including test caches.")]
clean-all:
    rm -rf .cache

# Build system checks.

# The profiler is standalone so it can inspect a build before an engine tool
# exists. Its synthetic fixtures cover Ninja timing, grouping, ccache outcomes
# current-run log deltas and unity-source attribution.
[group('build-check')]
[doc("Test the build-profile tool.")]
build-profile-check:
    python3 scripts/tests/build_profile_test.py

# The real GCC PCH launcher, using an isolated cache under this preset's tree.
[group('build-check')]
[doc("Verify GCC PCH regeneration and compiler-cache hits.")]
compiler-cache-check:
    cmake -DMONO_TEST_ROOT="{{build}}" -P mono.build/tests/CompilerCache.cmake

# Check real linker selection, fallback, pool limits and compile flag isolation.
[group('build-check')]
[doc("Check linker selection, archive formats and object rebuilds in a standalone CMake fixture.")]
linker-check:
    cmake -DMONO_TEST_ROOT="{{build}}" -P mono.build/tests/Linker.cmake

# Build a small tree while other Ninja commands hammer it.
[group('build-check')]
[doc("Check that concurrent Ninja commands keep every object's recorded headers.")]
ninja-lock-check:
    bash mono.build/tests/NinjaLock.sh

# Start configures of a small tree during another one.
[group('build-check')]
[doc("Check that configures of one tree at once leave no compiler check answered wrongly.")]
configure-lock-check:
    bash mono.build/tests/ConfigureLock.sh

# Compile small, PCH and unity targets through the shared batching helper.
[group('build-check')]
[doc("Compile small, PCH and unity targets through the shared batching helper.")]
header-batching-check:
    cmake -DMONO_TEST_ROOT="{{build}}" -P mono.build/tests/HeaderBatching.cmake

# Check patched ImGui cache publication, versioning and failure handling.
[group('build-check')]
[doc("Check patched ImGui cache publication, versioning and failure handling.")]
patched-imgui-check:
    python3 scripts/tests/patched_imgui_test.py

# Check shared shader cache reuse, invalidation and concurrent publication.
[group('build-check')]
[doc("Verify shader-cache reuse, invalidation, corruption recovery and parallel publication.")]
shader-cache-check:
    cmake -DMONO_TEST_ROOT="{{build}}" -P mono.build/tests/ShaderCache.cmake

# Bake a small tree of packs with the built assetc, then edit, relink and remove.
[group('build-check')]
[doc("Check that the bake of the demos' assets bakes only what changed and removes only its own files.")]
demo-assets-check: (build "assetc")
    cmake -DMONO_TEST_ROOT="{{build}}" -P mono.build/tests/DemoAssets.cmake

# Configure the client-only product and verify its publishing-tool dependencies.
[group('build-check')]
[doc("Configure the client-only product and verify its publishing-tool dependencies.")]
client-only-configuration-check:
    cmake -DMONO_TEST_ROOT="{{build}}" -P mono.build/tests/ClientOnlyConfiguration.cmake

[group('build-check')]
[doc("Check clean-build preview and removal rules.")]
clean-build-check:
    @bash scripts/tests/clean-build.sh

# Tests.

# Only the suites a change could have affected, by cascading signature hash.
[group('test')]
[doc("Run suites affected by the current change.")]
test *args: build
    ./{{build}}/tools/testrunner --build {{build}} {{args}}

# Every test, whatever changed.
[group('test')]
[doc("Run every test suite.")]
test-all *args: (test "--all" args)

# **Three tiers, cheapest first.** Pick the one that matches the moment:
#
#   test-fast        while writing a feature  - the TEST_TIER("fast") smoke set, seconds
#   test-e2e         after touching a system  - the TEST_TIER("e2e") end-to-end set, GPU included
#   test-pre-commit  before each commit       - every suite, no GPU, no [slow] cases, minutes
#   test-pr          before a pull request    - test-pre-commit plus headless GPU cases
#
# `[slow]` marks a case that takes ten seconds or more on `dev` (the long
# physics, portal and stress cases). Those run in `test-slow`, which `check`
# adds after `check-pr`. Runs that skip or isolate slow cases keep their own
# cache, so they never mark a suite fully passed for `just test`.

# The TEST_TIER("fast") smoke set, every suite, no GPU. Run while writing a feature.
[group('test')]
[doc('Run the `TEST_TIER("fast")` smoke suites, without GPU cases. Use while writing a feature.')]
test-fast *args: (test "--tier" "fast" "--all" args)

# The TEST_TIER("e2e") end-to-end suites, GPU and [slow] cases included. Each
# one drives a whole system through one goal; they live in `<module>/tests/e2e/`.
[group('test')]
[doc('Run the `TEST_TIER("e2e")` end-to-end suites, GPU and `[slow]` cases included.')]
test-e2e *args: (test "--tier" "e2e" "--all" "--gpu-tests" args)

# Every suite without GPU or [slow] cases. Run before committing.
[group('test')]
[doc("Run every suite without GPU or `[slow]` cases. Use before each commit.")]
test-pre-commit *args: (test "--all" "--slow" "skip" args)

# Every suite including headless GPU cases, still without [slow] cases.
[group('test')]
[doc("Run every suite with headless GPU cases, without `[slow]` cases.")]
test-pr *args: (test "--gpu-tests" "--slow" "skip" args)

# Only the [slow] cases, GPU included: what the faster tiers leave out.
[group('test')]
[doc("Run only the `[slow]` cases, GPU included.")]
test-slow *args: (test "--gpu-tests" "--slow" "only" args)
    @echo "Left out here: the long cloth cases of engine.deform.clothsystem. \`just sims-test deform\` runs them, optimised."

# Physics and deform suites without the rest of the engine.
#
#   just sims-test                        # both, without [slow] cases
#   just sims-test deform "[sims]"        # the long cloth cases, which no `dev` test runs
#   just sims-test deform "[tear]"        # one suite, any Catch2 filter
#   just sims-test physics "[slow]"
#
# The `sims` preset configures the simulation modules and what they link, with
# the engine's own solvers, optimised and with asserts on. No renderer, script
# VM or program is configured or built. The suites are in
# `mono.complexsims/suites`, and `just test` runs the same files.
[group('test')]
[doc("Build only the simulation modules and run the physics and deform suites.")]
sims-test suites="physics deform" filter="~[slow]":
    cmake --preset sims > /dev/null
    cmake --build --preset sims --target sims
    for suite in {{suites}}; do ./.cache/build/sims/tests/test_$suite "{{filter}}" || exit 1; done

# What the runner would run, and why, without running anything.
[group('test')]
[doc("Show selected test suites without running them.")]
test-list: build
    ./{{build}}/tools/testrunner --build {{build}} --list

# Real offscreen render cases through the existing Catch suite. A requested
# unsupported backend fails instead of silently measuring Vulkan under its name.
[group('test')]
[doc("Run GPU render tests.")]
render-check filter="[render][gpu]" backend="vulkan": (build "test_render")
    #!/usr/bin/env bash
    set -euo pipefail
    if [ "{{backend}}" != "vulkan" ]; then
        echo "render-check: backend '{{backend}}' is not implemented by Renderer::Initialise" >&2
        exit 2
    fi
    export MONO_RENDER_REVISION="$(git describe --always --dirty)"
    ./{{build}}/tests/test_render "{{filter}}"

# The weather suite on aarch64, under qemu from an x86_64 machine, so the NEON
# evaluation branch meets the same scalar parity cases the SSE2 one does. That
# branch exists only in optimised builds, hence -O2. The compiler is zig from
# its Python wheel, which needs no root and carries the aarch64 libc.
[group('test')]
[doc("Run the weather suite's NEON branch under qemu-aarch64.")]
weather-neon *args:
    #!/usr/bin/env bash
    set -euo pipefail
    qemu=$(command -v qemu-aarch64 || command -v qemu-aarch64-static || true)
    if [ -z "$qemu" ]; then
        echo "weather-neon skipped: qemu-aarch64 is not installed (Arch: qemu-user, Debian and Ubuntu: qemu-user-static)."
        exit 0
    fi
    if ! command -v uv > /dev/null; then
        echo "weather-neon skipped: uv is not installed. It fetches the cross compiler."
        exit 0
    fi
    zig_version=0.17.1
    zig_root="$PWD/.cache/vendor/zig/$zig_version"
    zig="$zig_root/ziglang/zig"
    [ -x "$zig" ] || uv pip install --quiet --target "$zig_root" "ziglang==$zig_version"
    neon_build=".cache/build/weather-neon"
    cmake --preset server -B "$neon_build" --toolchain mono.build/Toolchain-zig-aarch64.cmake -DMONO_ZIG="$zig" \
        -DCMAKE_BUILD_TYPE=RelWithDebInfo -DMONO_OPTIMISE=ON -DMONO_OPTIMISE_LEVEL=2 -DMONO_DEBUG_INFO=line-tables \
        -DMONO_TRACY=OFF -DMONO_HEAP_PROFILE=OFF -DMONO_CCACHE=OFF
    cmake --build "$neon_build" --target test_weather -j 6
    "$qemu" "$neon_build/tests/test_weather" {{args}}

# Weather on Apple hardware: generated MSL through the Metal compiler, the
# weather suite on native NEON, and the GPU weather cases on the Metal device.
# The same script runs in .github/workflows/weather-metal.yml.
[group('test')]
[doc("Run weather on a Mac's Metal device and arm64 CPU.")]
weather-metal:
    scripts/checks/weather-metal-test.sh

# Static checks and gates.

# Every check except the [slow] cases, in the order to run them, against one preset.
#
# **The pull-request gate, and it is local.** No workflow runs any of it: the one
# workflow on GitHub builds release artefacts from tags and publishes them, and
# that is a decision - `docs/retired/DEFERRED.md` D00005 carries it. So this
# recipe is not "what CI runs". It is what a person runs before a pull request,
# and what `.githooks/pre-push` runs for them on the way out.
#
# The order is cheapest and most likely to fail first, so a misformatted file
# does not wait behind a compile.
#
# Not `preset=ci` by default, because that makes every warning fatal and the
# recipe is meant to be runnable mid-change. Use `just preset=ci check-pr` for
# the strictest configuration this repository has - which is also what the
# hook runs, so a push is held to the strictest configuration by default.

# Every check except the [slow] cases. Run before a pull request; pre-push runs it.
[group('check')]
[doc("Run the pull-request gate: static checks and `test-pr`. The pre-push hook runs it.")]
check-pr: format-check em-dash-check build-profile-check clean-build-check linker-check ninja-lock-check configure-lock-check compiler-cache-check header-batching-check patched-imgui-check luau-bump-check device-feed-check updates-audit-check bench-check shader-cache-check client-only-configuration-check build test-pr test-architecture source-check docs-pages-check skills-check hooks-check shader-check check-one-node-graph bindings-check components-check typecheck typecheck-editor determinism replay-check client-smoke orphan-check apple-library-check
    @echo "check-pr ok - format, em dashes, build profile, build cleanup, compiler cache, header batching, Luau bump, shader cache, client-only configuration, build, tests without [slow], architecture, source rules, skills, shaders, bindings, typecheck, editor, determinism, replay, orphans"

# Every check there is: `check-pr`, then the [slow] cases it leaves out.
# Run before a release or at the end of a milestone; it costs tens of minutes.
[group('check')]
[doc("Run `check-pr`, then `test-slow`. Use before a release.")]
check: check-pr test-slow
    @echo "check ok - check-pr and every [slow] case"

# The architecture test on its own - the target graph against the expectation.
# Needs a configure, not a build: it reads what CMake emitted.
#
# Then the fixtures, and they are the half worth explaining. This check walks an
# expectation and reports what it finds wrong; an expectation it fails to parse
# walks as zero entries and reports success, so the check is the one in the
# repository that can go green by doing nothing. Each directory under
# `mono.tools/architecture/tests/` is a graph and an expectation that must fail,
# with the message it must produce in its own `expect` file, plus one `clean`
# pair that must pass so that "everything fails" is not how the suite goes green.
[group('check')]
[doc("Check declared dependency layers.")]
test-architecture:
    #!/usr/bin/env bash
    set -euo pipefail
    cmake --preset {{preset}} > /dev/null
    cmake -DGRAPH={{build}}/target-graph.json \
          -DEXPECTED=mono.tools/architecture/expected_graph.json \
          -P mono.tools/architecture/CheckTargetGraph.cmake

    failures=0
    for fixture in mono.tools/architecture/tests/*/; do
        name=$(basename "$fixture")
        want=$(cat "$fixture/expect")
        set +e
        out=$(cmake -DGRAPH="$fixture/graph.json" -DEXPECTED="$fixture/expected.json" \
                    -P mono.tools/architecture/CheckTargetGraph.cmake 2>&1)
        code=$?
        set -e

        if [ -z "$want" ]; then
            if [ "$code" -ne 0 ]; then
                echo "fixture '$name' should pass and did not:"
                printf '%s\n' "$out" | sed 's/^/    /'
                failures=$((failures + 1))
            fi
        elif [ "$code" -eq 0 ]; then
            echo "fixture '$name' should fail and passed. The check has stopped catching it."
            failures=$((failures + 1))
        elif ! printf '%s' "$out" | grep -qF "$want"; then
            echo "fixture '$name' failed for the wrong reason. Wanted: $want"
            printf '%s\n' "$out" | sed 's/^/    /'
            failures=$((failures + 1))
        fi
    done

    if [ "$failures" -ne 0 ]; then
        echo "architecture fixtures: $failures wrong"
        exit 1
    fi
    count=$(find mono.tools/architecture/tests -mindepth 1 -maxdepth 1 -type d | wc -l)
    echo "-- architecture fixtures ok - $count fixture(s)"

# The four architecture rules that live in source text rather than in the graph.
#
# **The other half of `test-architecture`.** That one reads CMake's own output
# and checks the module set, the tiers, the link sets and the layer heights.
# These four are invisible there, and `docs/CODE_ARCH.md` §11 listed all four as
# convention until v0.19 - root `AGENTS.md` rule 2 (the ECS owns the storage),
# rule 3 (nothing crossing a world boundary is a pointer), rule 4 (a `Name` is
# serialised as its text) and §3's rule that a public header is one somebody
# outside the module includes.
#
# **The fixtures run before the repository does, and that ordering is the
# point.** `sourcecheck` reads C++ as text, so a tree it fails to read scans as
# zero declarations and reports success - the failure `mono.tools/architecture`
# already has a fixture directory for, with a wider mouth. Three of the four
# rules find nothing at all in this repository, so a green scan means nothing
# until the scanner has been shown to bite. Each fixture names the sentence it
# must produce, and the runner also holds the exit status to `Gating`: a rule
# that found something and did not fail the build is the same bug as a rule that
# found nothing.
#
# `public-header` reports and never gates. Root `AGENTS.md` warns that an
# unwired subsystem is not dead code - `IssueContentGrant` and the viewpoint
# pair are deliberate forward API - so this one prints a list somebody reads
# rather than a verdict, and `// arch-waiver public-header: <reason>` in the
# header takes one off the list.
[group('check')]
[doc("Check source-level architecture rules.")]
source-check: (build "sourcecheck")
    #!/usr/bin/env bash
    set -euo pipefail
    failures=0
    for fixture in mono.tools/sourcecheck/tests/fixtures/*/; do
        [ -f "$fixture/expect" ] || continue
        name=$(basename "$fixture")
        want=$(cat "$fixture/expect")
        set +e
        out=$(./{{build}}/tools/sourcecheck "$fixture/tree" 2>&1)
        code=$?
        set -e

        # The open findings on the rules that gate, which is what the exit
        # status has to agree with.
        gating=$(printf '%s\n' "$out" | awk '/^(ecs-copy|world-pointer|name-id|unity-name|suite-id|depth-sense|environment-read|gpu-transfer|delta-name) - / { total += $3 } END { print total + 0 }')

        if [ -z "$want" ]; then
            if [ "$code" -ne 0 ] || printf '%s\n' "$out" | grep -q '^  open '; then
                echo "fixture '$name' should be clean and is not:"
                printf '%s\n' "$out" | sed 's/^/    /'
                failures=$((failures + 1))
            fi
        elif ! printf '%s' "$out" | grep -qF "$want"; then
            echo "fixture '$name' did not report what it exists to report. Wanted: $want"
            printf '%s\n' "$out" | sed 's/^/    /'
            failures=$((failures + 1))
        elif [ "$gating" -gt 0 ] && [ "$code" -eq 0 ]; then
            echo "fixture '$name' found a gating violation and let the build pass."
            failures=$((failures + 1))
        elif [ "$gating" -eq 0 ] && [ "$code" -ne 0 ]; then
            echo "fixture '$name' failed the build for a rule that only reports."
            failures=$((failures + 1))
        fi
    done

    if [ "$failures" -ne 0 ]; then
        echo "sourcecheck fixtures: $failures wrong"
        exit 1
    fi
    # A glob that matched nothing would leave `failures` at zero and print a
    # tick, which is the exact failure this recipe exists to refuse.
    count=$(find mono.tools/sourcecheck/tests/fixtures -mindepth 1 -maxdepth 1 -type d | wc -l)
    if [ "$count" -lt 20 ]; then
        echo "only $count fixture(s) under mono.tools/sourcecheck/tests/fixtures - there are twenty."
        exit 1
    fi
    echo "-- sourcecheck fixtures ok - $count fixture(s)"

    ./{{build}}/tools/sourcecheck .

# Every first-party object against the header dependencies ninja recorded for it.
#
# **The check for a bug that produced a working build and a broken binary.** At
# v0.15 fifty-seven of four hundred first-party objects had `#deps 0` - no
# recorded headers at all - so a change to a header rebuilt some translation
# units and not others, and the result held two different layouts of one struct.
# `studio::Options` grew a field, `Settings.ControlPort` read as zero instead of
# minus one in the objects that had not been rebuilt, and the studio died in
# `control::Server::Start` on a pimpl that was not there.
#
# **A full `cmake --build` does not find it and no test can.** Ninja believed
# everything was current, so the build was silent and green; the suites link
# whatever the objects say and cannot see that two of them disagree. That is the
# third category `AGENTS.md` rule 6 refuses to allow - a constraint that lives in
# nobody's memory - which is why this is a recipe rather than a paragraph.
#
# The pattern was files added since the deps log was last rebuilt, so this is
# worth running after anything arrives through a `CONFIGURE_DEPENDS` glob.
#
# Fix what it reports by deleting the named objects and building again: a
# rebuilt object records its headers, and only a missing record is the fault.
[group('check')]
[doc("Check dependency records.")]
deps-check: build
    #!/usr/bin/env bash
    set -euo pipefail
    cd {{build}}
    missing=0
    # Through the lock where there is one, so a build in progress is not read halfway.
    ninja=./mono-ninja-locked
    [ -x "$ninja" ] || ninja=ninja
    recorded=$("$ninja" -t deps | sed -nE 's/^([^ ].*): #deps [1-9][0-9]*,.*/\1/p' | sort -u)
    while read -r object; do
        missing=$((missing + 1))
        echo "no recorded headers: $object"
    done < <(comm -23 <(find . -name '*.cpp.o' -path '*mono.*' -printf '%P\n' | sort -u) <(printf '%s\n' "$recorded"))
    total=$(find . -name '*.cpp.o' -path '*mono.*' | wc -l)
    if [ "$missing" -gt 0 ]; then
        echo "deps-check FAILED - $missing of $total first-party object(s) track no headers."
        echo "A header change will not reach them, and the binary will mix struct layouts."
        exit 1
    fi
    echo "deps ok - $total first-party object(s) track their headers"

# Build outputs whose source is gone.
#
# **A stale artefact is not untidiness, it is a wrong answer.** Four separate
# times in one session this repository answered a question with a file that
# should not have existed. An orphaned `test_nodeview` binary, left when that
# module was reverted, was still discovered by the runner and inflated the suite
# count by three. Thirty-five `.spv` files, left when the built-in shaders moved
# from `render` to `resources`, made `shader-check` report 49 modules where
# there are 14. An object for a source `bake` no longer has turned `deps-check`
# red. In every case the artefact was not merely present, it was *consulted*.
#
# Ninja already knows which outputs its current graph produces, so `-t cleandead`
# is the whole check rather than a heuristic over file names. It is why this
# recipe is six lines and not a scanner that has to be kept in step with the
# layout.
#
# This reports and never deletes, so it is safe inside `check`. `orphan-clean`
# is the fix, and it sweeps every configured preset rather than this one,
# because a stale `release` or `bench` tree answers just as loudly and is
# consulted far less often.
[group('check')]
[doc("Find generated files with no owner.")]
orphan-check: build
    #!/usr/bin/env bash
    set -euo pipefail
    ninja={{build}}/mono-ninja-locked
    [ -x "$ninja" ] || ninja=ninja
    listing=$("$ninja" -C {{build}} -n -t cleandead 2>&1 || true)
    # ninja says "N files." when asked and "Cleaning... N files." when doing, so
    # take the count off whichever it printed rather than anchoring on one.
    dead=$(printf '%s\n' "$listing" | grep -oE '[0-9]+ files' | tail -1 | grep -oE '[0-9]+' || true)
    dead=${dead:-0}
    if [ "$dead" -gt 0 ]; then
        printf '%s\n' "$listing" | grep '^Remove ' | sed 's/^Remove /  /' | head -20 || true
        if [ "$dead" -gt 20 ]; then echo "  ... and $((dead - 20)) more"; fi
        echo "orphan-check FAILED - $dead output(s) in {{build}} are no longer produced by the build."
        echo "A file whose source is gone still gets linked, counted and scanned."
        echo "Run 'just orphan-clean' to sweep every configured preset."
        exit 1
    fi
    echo "orphans ok - every output in {{build}} is still produced by the build"

# What this standard library has and Apple's lacks: reading a decimal number with
# `std::from_chars`, and `std::jthread`.
#
# The first is told by the symbol in each object, because the source line looks
# the same for a whole number. `core/Chars.hpp` is the one place that may use it.
[group('check')]
[doc("Check for standard library calls that Apple does not have.")]
apple-library-check: build
    #!/usr/bin/env bash
    set -euo pipefail
    decimals=$(grep -rlE --include='*.o' '_ZSt10from_charsPKcS0_R[fde]' {{build}}/mono.* | grep -v '/src/Chars\.cpp\.o$' || true)
    threads=$(git grep -nE '^[^/]*std::(jthread|stop_token)' -- 'mono.*' ':!mono.vendor' || true)
    if [ -n "$decimals$threads" ]; then
        [ -z "$decimals" ] || printf 'use engine::core::FromChars in:\n%s\n' "$decimals"
        [ -z "$threads" ] || printf 'use std::thread and join it, or engine::testing::JoiningThread:\n%s\n' "$threads"
        exit 1
    fi
    echo "apple library ok - nothing calls what Apple's standard library lacks"

# First-party functions that no program can reach.
#
# Reads the relocations in every object of the preset's build and walks from
# each program's `main` and static initialisers. A report, not a gate: some
# unreached code is kept on purpose. `--list` names every function, `--tests`
# adds code only tests reach, `--filter mono.engine/render` narrows the output,
# `--skip-destructors` hides destructors.
#
# Only an unoptimised build gives a true answer, because an inlined helper has
# no call left to find. The dev preset compiles first-party code at -O0.
[group('check')]
[doc("Report functions no program can reach.")]
dead-code *args: build
    ./{{build}}/tools/deadcode {{build}} {{args}}

# Delete build outputs the graph no longer produces, in every preset.
#
# Safe by construction: ninja removes only what its own graph says is dead, so
# this can never take a file the next build would have wanted. It is a separate
# recipe rather than something `build` does quietly, because a build that
# deletes files nobody asked it to delete is a build people stop trusting.
[group('check')]
[doc("Remove generated orphan files.")]
orphan-clean:
    #!/usr/bin/env bash
    set -euo pipefail
    total=0
    for dir in .cache/build/*/; do
        [ -f "$dir/build.ninja" ] || continue
        ninja="$dir/mono-ninja-locked"
        [ -x "$ninja" ] || ninja=ninja
        removed=$("$ninja" -C "$dir" -t cleandead 2>&1 | grep -oE '[0-9]+ files' | tail -1 | grep -oE '[0-9]+' || true)
        removed=${removed:-0}
        total=$((total + removed))
        printf '  %-12s %s file(s)\n' "$(basename "$dir")" "$removed"
    done
    echo "orphan-clean ok - $total dead output(s) removed"

# Every compiled shader against the resource contract SDL documents.
#
# **The half of `docs/DEFERRED.md` D00001 that does not need a Mac.** That entry
# has said since v0.1 that macOS compiles SPIR-V and not MSL, with no trigger on
# it because nobody here has the machine that would trip it. Most of what that
# machine would find is not about Metal: `SDL_CreateGPUShader` documents one
# resource layout per shader format, and every one of them - MSL, DXIL, DXBC - is
# derived from the descriptor sets and bindings in the SPIR-V. If those are
# wrong, the translation is wrong, and the SPIR-V is here.
#
# So this checks what is checkable from Linux: one entry point per module, named
# what the renderer asks for, at the stage the filename claims; every resource
# explicitly decorated; every resource in the descriptor set SDL's contract names
# for its stage; bindings contiguous within a set, because every other format
# numbers them by counting and a gap shifts everything after it; and no SPIR-V
# capability outside an allowlist of what MSL can express - `double` being the
# one that compiles happily for Vulkan and cannot be translated at all.
#
# **Since v0.15 it also reads the translation back.** The build writes an `.msl`
# beside every `.spv`, and this holds each one to the module it came from: one
# entry point, named `main0` because MSL reserves `main`, qualified for the right
# stage, and every `[[texture]]`, `[[buffer]]` and `[[sampler]]` index the one
# SDL's documented order derives. That last check is not decoration - SPIRV-Cross
# left to itself numbered `opaque.frag`'s textures in id order and put the last
# one in the descriptor set at `[[texture(0)]]`.
#
# **It still proves nothing about a Metal device.** There is no Metal compiler
# here, so "valid MSL" means balanced, prefaced and bound where SDL will look,
# and no more. A check that asserted something this machine cannot observe would
# be the same untested claim D00001 already records, arriving a second time.
#
# `--quiet` here because `just check` runs it. Drop it - `shadercheck
# .cache/build/dev/shaderstage` - for the per-shader table, including the
# `[[texture(n)]]` and `[[buffer(n)]]` index each resource lands on.
[group('check')]
[doc("Check shader resource bindings.")]
shader-check: build
    #!/usr/bin/env bash
    set -euo pipefail
    stage="{{build}}/shaderstage"
    if [ ! -d "$stage" ]; then
        # A server or cdn preset configures no shader compiler and stages no
        # shaders. Said out loud, for `just typecheck`'s reason: a check that
        # passes by having nothing to do is one nobody notices has stopped
        # running.
        echo "shader-check skipped: preset {{preset}} builds no client, so no shader was compiled."
        exit 0
    fi
    ./{{build}}/tools/shadercheck --quiet "$stage"

# There is one node graph library in this repository and it is `ang`, with
# `angview` as its one view.
#
# **The rule `D00113` spent two versions carrying.** A design that exists twice
# accumulates callers in both, and the neglected copy is the one that goes
# wrong, in the half nobody tests: the cycle guard, or the hash. The render
# pipeline, asset pipeline and Image Composer editors, the gui NodeCanvas and
# the script `NodeGraph` library all build on `ang`; a new graph editor does
# the same. AGENTS.md rule 6 says to make that a build check rather than leave
# it in somebody's memory.
#
# The check refuses a first-party file that opens `namespace ang` (or
# `engine::ang`) outside `mono.engine/ang/`, and any that opens a `nodegraph`
# namespace, the name of the retired Studio library.
#
[group('check')]
[doc("Check the node-graph boundary.")]
check-one-node-graph:
    #!/usr/bin/env bash
    set -euo pipefail
    roots="mono.build mono.cdn mono.client mono.complexsims mono.discord mono.engine mono.launcher mono.network mono.server mono.studio mono.tools mono.unified_tests"
    found=$( { grep -rlE 'namespace[[:space:]]+(engine::)?ang[[:space:]]*\{' \
        --include='*.hpp' --include='*.cpp' $roots | grep -v '^mono\.engine/ang/' || true; \
        grep -rlE 'namespace[[:space:]]+(engine::)?nodegraph[[:space:]]*\{' \
        --include='*.hpp' --include='*.cpp' $roots || true; } )
    if [ -n "$found" ]; then
        echo "FAIL: a second node graph implementation, in first-party code:"
        echo "$found" | sed 's/^/  /'
        echo "The one this repository has is mono.engine/ang. Extend it there."
        exit 1
    fi
    echo "one node graph, and it is mono.engine/ang"

# Regenerate the ECS component catalogue.
#
# **Generated because a hand-written list of a hundred and twenty-nine
# components is wrong within a month, and wrong quietly.** Everything mechanical
# about a component - its registered name, its size, whether it is a tag,
# whether it can be saved, whether it has a compact wire form, whether it has
# padding a raw writer would leak into a file - is already in `ecs::Components`.
# The tool walks that table.
#
# What a component is *for* is written in code: an `ecs::ComponentDoc` table
# beside each module's component registration, which Studio also shows on
# hover. **That table is what to edit.** `docs/engine/ECS_COMPONENTS.md` is
# output, and so is `docs/api/properties.json`, which has the same for each class
# property and is what the documentation site shows.
#
# The tool builds in a `server` preset as well as a `dev` one: every module it
# links is `shared`, which is correct rather than incidental - a dedicated
# server holds the same components a client does.
[group('check')]
[doc("Generate component documentation.")]
components: (build "componentdoc")
    ./{{build}}/tools/componentdoc

# The catalogue against the registry.
#
# Two ways to fail, and the second is the one worth having: the checked-in
# catalogue is stale, or a registered component or class property has no
# description, which is what adding one leaves behind. Without the second, adding a component would
# regenerate a row reading "undocumented" and nothing would object.
[group('check')]
[doc("Check component documentation.")]
components-check: (build "componentdoc")
    ./{{build}}/tools/componentdoc --check

# Every component and every class property without a description, with counts,
# failing when any are missing. Property descriptions are `ecs::PropertyDoc`
# tables beside each class's declarations; `components-check` requires both.
[group('check')]
[doc("List components and class properties without a description.")]
component-descriptions: (build "componentdoc")
    ./{{build}}/tools/componentdoc --missing

# Regenerate the scripting manifest, the type declarations and the engine API
# dump (`api-dump.json`), which Studio's completion embeds.
#
# The class table is the source; these are its output. Run this after changing a
# property declaration and review the diff - a change to what the manifest says
# is a change to what every script in every language can name.
[group('check')]
[doc("Generate script-binding documentation.")]
bindings: (build "bindings")
    ./{{build}}/tools/bindings

# The manifest, the declarations and the API dump against what the class table
# actually says.
#
# The same shape as `test-architecture`, and mandatory for the same reason: rule
# 6 says a rule the build does not check is documentation. Without this the
# manifest is a generated artefact nothing consumes, which is the failure this
# repository has already watched twice - `just docs-check` at v0.2 and
# `just preset=ci check` at v0.4, both of which stopped being true while still
# claiming to pass.
[group('check')]
[doc("Check script-binding documentation.")]
bindings-check: (build "bindings")
    ./{{build}}/tools/bindings --check

# Luau examples and Studio's TypeScript panels against the engine declarations.
#
# **The other half of `bindings-check`.** That one asks whether the declarations
# still match the class table; this checks the Luau examples and Studio panels
# against those declarations. A property removed from the class table regenerates
# cleanly and leaves a caller broken, with nothing reporting it until runtime.
#
# Luau examples go through `mono.tools/scriptcheck`, which exists because
# upstream's `luau-analyze` has no way to load a definition file - see
# MonoVendor.cmake. Studio panels go through `tsc` and the checked-in
# `tsconfig.json`, which lists the generated `.d.ts` as its type root.
#
# **The compiler is the pinned one, not whatever `bunx tsc` resolves to.**
# `package.json` names an exact version and this runs `node_modules/.bin/tsc`,
# so an upgrade is a commit rather than a morning. Installing is idempotent and
# offline once the package is cached.
#
# **`tsc` is skipped rather than fatal when no runner is installed.** It is the
# one check here that needs something outside the C++ toolchain, and a
# prerequisite list that grows a Node runtime is a worse trade than a check that
# says out loud when it did not run.
[group('check')]
[doc("Type-check staged scripts.")]
typecheck: (build "scriptcheck")
    #!/usr/bin/env bash
    set -euo pipefail
    ./{{build}}/tools/scriptcheck builtin_demos/*/*.luau mono.engine/script/defaults mono.studio/plugins

    if command -v bun > /dev/null; then
        bun install --silent
    elif command -v npm > /dev/null; then
        npm install --silent --no-audit --no-fund
    else
        echo "typecheck ok - luau. TypeScript skipped: no bun or npm on PATH."
        exit 0
    fi

    ./node_modules/.bin/tsc --noEmit
    echo "typecheck ok - luau and studio typescript $(./node_modules/.bin/tsc --version | cut -d' ' -f2)"

# The same scripts again, through the language server an editor actually runs.
#
# **`just typecheck` and an editor are two frontends over one definitions file,
# and they have disagreed.** `scriptcheck` registers `importedTypeBindings["Enum"]`
# on its own frontend, which is a host-side call no definitions file can make - so
# `local face: Enum.NormalId` compiled, passed, and was underlined in the editor
# for three versions. `docs/retired/DEFERRED.md` D00031 is that gap and the patch
# that closed it; this recipe is what stops it reopening unnoticed, because a
# patch that stops applying and a spelling that stops resolving both land here.
#
# It also enables Luau's feature flags, which `scriptcheck` does not - that is how
# the `declare class` deprecation was caught.
#
# **1.5 s over every example**, so it is in `just check` rather than beside it.
# What is not free is the first run: `luau-lsp` compiles its own copy of Luau -
# 11 minutes of CPU, 39 s wall on 24 cores, once. Afterwards the dependency is a
# no-op.
[group('check')]
[doc("Type-check scripts through the Luau language server.")]
typecheck-editor: luau-lsp
    ./.cache/build/luau-lsp/luau-lsp analyze --settings=luau-lsp.json builtin_demos/*/*.luau
    @echo "typecheck-editor ok - every example agrees with the language server"

# Type-check any folder or file, inside the checkout or not: a plugin folder
# (one holding `plugin.json`), a project folder, or loose files. `--format
# json`, `--serve` (language server on stdio) and `--emit-lsp-config DIR` pass
# through. `docs/engine/SCRIPTCHECK.md` has the details.
[group('check')]
[doc("Type-check a plugin, project or file against the engine declarations.")]
scriptcheck +args: (build "scriptcheck")
    ./{{build}}/tools/scriptcheck {{args}}

# The agent skills in `skills/`: links, size, the types of their examples, and that
# together they name every class, service, module, guide and demo there is. `--run`
# also plays each example headlessly. A skill's name checks that one alone.
[group('check')]
[doc("Check the agent skills against the engine they describe.")]
skills-check *args: (build "scriptcheck")
    python3 scripts/checks/skills-check.py --build {{build}} {{args}}

# Configure and build with no client at all, which is how the tier split is
# proved rather than asserted: the staged server/ gets no shaders/ directory.
[group('check')]
[doc("Confirm the server stages no presentation assets.")]
check-server-is-headless:
    cmake --preset server > /dev/null
    cmake --build --preset server
    @test ! -d .cache/build/server/server/shaders \
        || (echo "FAIL: the server staged a shaders/ directory" && exit 1)
    @test ! -d .cache/build/server/client \
        || (echo "FAIL: the client was built into a server-only preset" && exit 1)
    @echo "server contains no graphics stack"

# The origin on its own, which proves rather than asserts the claim: it
# configures and builds where there is no Vulkan SDK,
# no SDL and no shader compiler.
#
# MONO_VENDORED_GLSLC is left alone deliberately. The preset builds no client,
# so the root CMakeLists never resolves a glslc at all - and if that stops being
# true, this recipe is where it shows up.
[group('check')]
[doc("Confirm the CDN build has no unwanted runtime payload.")]
check-cdn-is-bare:
    cmake --preset cdn > /dev/null
    cmake --build --preset cdn
    @test ! -d .cache/build/cdn/cdn/shaders \
        || (echo "FAIL: the cdn staged a shaders/ directory" && exit 1)
    @test ! -d .cache/build/cdn/client \
        || (echo "FAIL: the client was built into a cdn-only preset" && exit 1)
    @test ! -d .cache/build/cdn/server \
        || (echo "FAIL: the server was built into a cdn-only preset" && exit 1)
    @echo "cdn contains no graphics stack and nothing else's program"

[group('check')]
[doc("Format first-party C++ sources.")]
format:
    #!/usr/bin/env bash
    set -euo pipefail
    # Exported rather than interpolated into `find-clang-format`: a `'''...'''`
    # is a raw string and Just substitutes once, into a recipe body.
    export CLANG_FORMAT_MAJOR={{clang_format_major}}
    {{find-clang-format}}
    # Parenthesised: without it the -o binds loosely and the file set depends
    # on which find you have.
    find {{mono_sources}} \( -name '*.cpp' -o -name '*.hpp' \) -print0 \
        | xargs -0 "$cf" -i
    echo "formatted $(find {{mono_sources}} \( -name '*.cpp' -o -name '*.hpp' \) | wc -l) file(s) with $cf"

# Fails if anything is misformatted, and changes nothing. What CI wants.
#
# Missing tool is a failure, not a skip. A check that exits 0 when it did not
# run is worse than no check at all: CI goes green having verified nothing, and
# everyone downstream reads that green as "formatting is fine".
#
# **It names the tool it used, and the major is pinned so that name is the same
# everywhere.** `.clang-format` carries no version field - the tool has none to
# read - so `clang_format_major` above is where the number lives, and
# `find-clang-format` refuses anything else rather than taking whichever
# candidate answered first. That is what turns "two machines reformat the same
# file differently" from a thing to work around into a thing that cannot
# happen. `CLANG_FORMAT=` overrides it deliberately and warns when it does.
[group('check')]
[doc("Check formatting without modifying files.")]
format-check:
    #!/usr/bin/env bash
    set -euo pipefail
    export CLANG_FORMAT_MAJOR={{clang_format_major}}
    {{find-clang-format}}
    echo "format-check with $cf $("$cf" --version | sed -nE 's/.*version ([0-9.]+).*/\1/p')" >&2
    find {{mono_sources}} \( -name '*.cpp' -o -name '*.hpp' \) -print0 \
        | xargs -0 "$cf" --dry-run --Werror

# Every em dash in first-party prose. The root `AGENTS.md` bans them in capitals,
# and rule 6 there says a rule the build does not check is documentation.
#
# **It reports the character and deliberately offers no replacement.** An em dash
# is doing one of several different jobs - a parenthetical aside, the work of a
# colon, two sentences run together - and each one wants a different rewrite. A
# recipe that printed a substitute would be sed'd across the tree the first time
# somebody was in a hurry, and prose that has been sed'd reads worse than the
# prose it replaced. Rewrite the sentence.
#
# **U+2014 and nothing else.** An en dash spanning a range and a minus sign in
# front of a number are not violations, and `fixtures/clean.md` is full of both
# so that a scanner which started matching them fails here rather than sending
# somebody to rewrite `pages 10-14`.
#
# `mono.vendor/` is out for `format-check`'s reason: their code, their style.
# `mono.tools/emdash/` is out because one file in it holds a planted em dash on
# purpose, and `.claude/` is out because it holds agent skills and Claude Code
# state written elsewhere, which would put the character straight back.
#
# **The seven files agents may not edit are in scope, and that is the point.**
# `AGENTS.md`, `CLAUDE.md`, `CONTRIBUTING.md`, `README.md` and the three
# `docs/CODE_*.md` are the maintainer's own, so the sweep that added this recipe
# excluded them rather than risk editing one. They were measured at zero em
# dashes, so including them costs nothing today and closes the hole: the file
# that bans the character in capitals is now held to its own rule. If one ever
# reports, the fix belongs to whoever owns the file, and that is the correct
# place for it to land rather than in a list that quietly grows.
[group('check')]
[doc("Check first-party prose for em dashes.")]
em-dash-check:
    #!/usr/bin/env bash
    set -euo pipefail

    # Spelled as bytes, so this recipe carries no em dash of its own and the
    # scan of the tree cannot match the scanner.
    dash=$(printf '\xe2\x80\x94')
    fixtures=mono.tools/emdash/fixtures

    # `/dev/null` on the end so grep prints a filename even when handed one file.
    scan() { grep -n -I -F -e "$dash" -- "$@" /dev/null || true; }

    # Untracked-but-not-ignored as well as tracked, so a file is checked before
    # it is added rather than after.
    mapfile -t files < <(
        git ls-files -c -o --exclude-standard -- \
            '*.cpp' '*.hpp' '*.luau' '*.ts' '*.cmake' '*.md' '*CMakeLists.txt' '*Justfile' \
        | grep -Ev '^(mono\.vendor/|mono\.tools/emdash/|\.claude/)' \
        | while IFS= read -r file; do
            # A tracked path deleted in the worktree remains in `git ls-files`
            # until the change is staged. It has no prose left to inspect.
            if [ -f "$file" ]; then
                printf '%s\n' "$file"
            fi
        done
    )

    # --- the check checks itself first ------------------------------------
    #
    # A scan of nothing prints a tick, which is the one way this recipe could
    # be worse than not existing.
    if [ "${#files[@]}" -lt 1200 ]; then
        echo "em-dash-check FAILED - only ${#files[@]} file(s) in scope, so the file list is broken."
        exit 1
    fi
    # A here-string and not a pipe: `grep -q` leaves early, `printf` takes the
    # SIGPIPE, and `pipefail` would read that as the pattern being absent.
    listing=$(printf '%s\n' "${files[@]}")
    for want in '\.cpp$' '\.hpp$' '\.luau$' '\.ts$' '\.cmake$' '\.md$' 'CMakeLists\.txt$' 'Justfile$'; do
        if ! grep -qE "$want" <<< "$listing"; then
            echo "em-dash-check FAILED - nothing in scope matches /$want/, so the pathspec dropped it."
            exit 1
        fi
    done

    expected=$(cat "$fixtures/expect")
    planted=$(scan "$fixtures/planted.md")
    if ! grep -qF "$expected:" <<< "$planted"; then
        echo "em-dash-check FAILED - the planted em dash was not reported at $expected."
        printf '%s\n' "$planted" | sed 's/^/    /'
        exit 1
    fi
    if [ -n "$(scan "$fixtures/clean.md")" ]; then
        echo "em-dash-check FAILED - the clean fixture was reported, so this matches more than U+2014:"
        scan "$fixtures/clean.md" | sed 's/^/    /'
        exit 1
    fi

    # --- and then the tree --------------------------------------------------
    hits=$(scan "${files[@]}")
    if [ -n "$hits" ]; then
        printf '%s\n' "$hits" | sed 's/^/  /'
        echo "em-dash-check FAILED - $(printf '%s\n' "$hits" | wc -l) em dash(es) above."
        echo "AGENTS.md: NEVER USE EM-DASHES. Rewrite the sentence, do not swap the character."
        exit 1
    fi
    echo "em-dash-check ok - no U+2014 in ${#files[@]} first-party file(s)"

# Run products and tools.

# Run the launcher - the window that starts any of the others.
#
# **Builds only itself, and that is worth knowing before the first run.** This
# launcher links none of the programs it starts; it finds them staged beside it
# and asks each one what it accepts. So a `just launch` in a tree where nothing
# else has been built opens a window with every mode greyed out and the reason
# on each row. `just build` first, or build the one program the mode needs.
#
# `just launch --mode cdn` opens straight onto a mode.
[group('run')]
[doc("Run the launcher.")]
launch *args: (build "launcher")
    ./{{build}}/launcher/launcher {{args}}

# Run the client. `just run --stats` passes flags straight through.
[group('run')]
[doc("Run the client.")]
run *args: (build "client")
    ./{{build}}/client/client {{args}}

# Run the ECS demo scene with both debug panels open.
[group('run')]
[doc("Run the client with statistics and frame graph enabled.")]
demo: (build "client")
    ./{{build}}/client/client --stats --graph

# What the page is built with: Emscripten, the pinned SDL and Rust's WebAssembly target. `--chrome`
# also fetches the browser `just browser-check` looks through.
[group('setup')]
[doc("Fetch what the browser client is built with.")]
browser-setup *args:
    scripts/toolchain/browser-setup.sh {{args}}

# The client as a web page. The native build makes what only this machine can: the shaders' words
# and the demos' baked assets.
[group('setup')]
[doc("Build the browser client.")]
browser-page: (build "client")
    cmake --preset browser > /dev/null
    cmake --build --preset browser --target browser_page

# Serves it to this machine alone. A page elsewhere needs HTTPS and the headers in serve.py.
[group('run')]
[doc("Build the browser client and serve it on this machine.")]
browser port="8080": browser-page
    python3 mono.browserclient/serve.py .cache/build/browser/page {{port}}

# Each demo in a headless Chrome: it has to draw, with no error and nothing refused by WebGPU.
# `just browser-check "Playground Lighting" 8126 --card` draws on the graphics card.
[group('integration')]
[doc("Play demos in the browser client, in a headless Chrome.")]
browser-check demos="Playground Empty Slide" port="8126" *args: browser-page
    #!/usr/bin/env bash
    set -euo pipefail
    python3 mono.browserclient/serve.py .cache/build/browser/page {{port}} > /dev/null &
    trap 'kill %1' EXIT
    until curl -sf -o /dev/null http://localhost:{{port}}/; do sleep 0.1; done
    node=$(ls -d .cache/vendor/emsdk/node/*/bin/node | tail -1)
    for demo in {{demos}}; do
        echo "== $demo"
        "$node" mono.browserclient/check.mjs "http://localhost:{{port}}/?demo=$demo" --seconds=60 \
            "--picture=.cache/build/browser/$demo.png" {{args}}
    done

# Run the editor. `just edit --game My.agame` passes flags straight through.
#
# The only program in the repository where `RunService:IsStudio()` is true, and
# the one that writes a `.agame`. `just host --game X.agame` and
# `just run --game X.agame` read the same file back - a dedicated server and a
# single-player client respectively, which is what makes the format a module
# rather than something the editor owns.
[group('run')]
[doc("Run Studio.")]
edit *args: (build "studio")
    ./{{build}}/studio/studio {{args}}

# Run the headless server. `just host --ticks 100` passes flags through.
[group('run')]
[doc("Run the headless server.")]
host *args: (build "server")
    ./{{build}}/server/server {{args}}

# Run the content origin. `just serve --root ./content` passes flags through.
[group('run')]
[doc("Run the content origin.")]
serve *args: (build "cdn")
    ./{{build}}/cdn/cdn {{args}}

# Public-domain PBR materials, downloaded and baked into the local content store.
#
# Two steps: the script writes source art into the store's `raw/`, and
# `contentimport --publish` bakes `raw/` into `baked/` and publishes that. It
# signs with `cdn::DevelopmentSigningKey` unless `--key` says otherwise, which is
# why no key appears here - see `cdn/LocalStore.hpp` for what that identity is
# and is not for.
#
# `just materials count=25` for a smaller pull. Re-running is cheap: the fetcher
# skips what is already on disk and the baker is deterministic.
[group('run')]
[doc("Fetch and publish PBR materials.")]
materials count="100": (build "contentimport")
    python3 scripts/assets/fetch-materials.py \
        --out ~/Documents/atomic-game-engine/cdn/raw --count {{count}}
    ./{{build}}/tools/contentimport --publish

# Cooks a folder of source art into a folder of assets. Only what changed is
# cooked again when a cache is named. See docs/engine/ASSET_PIPELINE.md.
#
#   just cook ~/art baked --cache .cache/cook --profiles all --mesh-lods
[group('run')]
[doc("Cook a folder of source art into engine assets.")]
cook input output *options: (build "assetc")
    ./{{build}}/tools/assetc --input "{{input}}" --output "{{output}}" {{options}}

# Bakes the map of a round body, for `TerrainPlanet.Map`. `--pictures FOLDER` draws it as
# seen from space, and `--side 256` is a quick look at a seed. It runs from the
# optimised `bench` tree: a bake of `dev` code takes many times as long.
#
#   just planet-bake --output aurelia.planet --seed 7 --radius 1000000 --pictures out
[group('run')]
[doc("Bake a planet's map: plates, climate, rivers and lakes.")]
planet-bake *options:
    cmake --preset bench > /dev/null
    cmake --build --preset bench --target planetbake
    nice -n 10 ./.cache/build/bench/tools/planetbake {{options}}

# Brings files into the local content store, cooks what changed and publishes it.
#
#   just content-cook ~/art --profiles all --mesh-lods
[group('run')]
[doc("Import, cook and publish into the local content store.")]
content-cook *options: (build "contentimport")
    ./{{build}}/tools/contentimport --publish {{options}}

# The editor, with its control surface open for a Model Context Protocol client.
#
# **Two processes and one port.** This starts the editor listening on loopback;
# `mono.tools/mcpbridge` is what an MCP client launches, and it pumps bytes
# between the client's stdio and this port. `mono.studio/src/Control.cpp` carries
# why the editor listens rather than being launched.
#
# Off unless asked for: the surface runs scripts, writes properties and saves
# files for whatever connects, so opening it is a decision rather than a default.
# `just mcp` opens 8738 - the port `.mcp.json` and RUNNING.md name for the
# editor, and they have to agree or a client connects to nothing; `just mcp 9001 --game My.agame` picks a port and passes
# the rest through to the editor.
#
# The editor, listening for a Model Context Protocol client.
[group('run')]
[doc("Run Studio's MCP bridge.")]
mcp port="8738" +args="--width 1600": (build "studio") (build "mcpbridge")
    #!/usr/bin/env bash
    set -euo pipefail
    echo "editor: 127.0.0.1:{{port}}"
    echo "client: $(pwd)/{{build}}/tools/mcpbridge --port {{port}}"
    echo ""
    ./{{build}}/studio/studio --mcp-port {{port}} {{args}}

# The editor's language server, built from `mono.vendor/luau-lsp`.
#
# **The one vendor this build never compiles**, which is why it is a recipe of
# its own rather than a target. `just setup` walks past the submodule -
# `update = none` in `.gitmodules`, and the reason is written there - so this
# clones it on first run. Nothing else in the repository needs it: `just
# typecheck` gates on `mono.tools/scriptcheck`, which links our Luau.
#
# It is built in a tree of its own because it brings its own Luau and declares
# the same `Luau.*` target names ours does. Adding it to this build fails at
# configure time; `.gitmodules` carries the full argument.
#
# Copied-tree patches make FunctionName construction and optional codegen logging
# explicit so GCC 13 can check them with upstream warning flags.
# Empty CMAKE_CXX_FLAGS also clears the old warning exemption in existing caches.
#
# **The patch is applied to a copy, never to the submodule.** Applying it in
# place left `mono.vendor/luau-lsp` modified in every `git status` from then on,
# which is noise at best and a submodule pointer committed by accident at worst.
# `scripts/vendor-tree.sh` archives the pinned commit into `.cache/vendor/` and
# patches it there; the contract is that a directory under
# `mono.vendor/patches/<name>/` means "this vendor builds from a copy", and the
# script asserts the submodule is pristine on the way through.
#
# The editor's language server, built from a patched copy of `mono.vendor/luau-lsp`.
[group('run')]
[doc("Build the vendored Luau language server.")]
luau-lsp:
    #!/usr/bin/env bash
    set -euo pipefail
    src=$(scripts/vendor-tree.sh luau-lsp)

    # **The two Luaus must be one Luau.** The editor type-checks with the copy
    # luau-lsp brings and `just typecheck` with `mono.vendor/luau`; if they drift
    # apart, an author gets diagnostics from a language the engine does not run -
    # which is worse than no editor support, because it looks authoritative.
    # Checked rather than written down, because rule 6 says a rule the build does
    # not check is documentation.
    ours=$(git -C mono.vendor/luau rev-parse HEAD)
    theirs=$(git -C mono.vendor/luau-lsp/luau rev-parse HEAD)
    if [ "$ours" != "$theirs" ]; then
        echo "the two vendored Luaus disagree:" >&2
        echo "  mono.vendor/luau          $ours" >&2
        echo "  mono.vendor/luau-lsp/luau $theirs" >&2
        echo "" >&2
        echo "Pin them to one commit with 'just luau-bump'. luau-lsp decides which:" >&2
        echo "the engine takes the revision it compiles against." >&2
        exit 1
    fi

    # **A build tree remembers where its source was**, and CMake stops rather
    # than adapting when that moves - so the first run after the patched tree
    # became a copy has to start over. It costs the eleven minutes of CPU once
    # and then never again; without it the run fails on a CMakeCache mismatch
    # that reads like a broken checkout.
    if [ -f .cache/build/luau-lsp/CMakeCache.txt ] &&
       ! grep -qxF "CMAKE_HOME_DIRECTORY:INTERNAL=$(pwd)/$src" .cache/build/luau-lsp/CMakeCache.txt; then
        echo "luau-lsp: source is now $src, reconfiguring from scratch"
        rm -rf .cache/build/luau-lsp
    fi

    cmake -S "$src" -B .cache/build/luau-lsp -G Ninja \
          -DCMAKE_BUILD_TYPE=Release \
          -DLUAU_BUILD_TESTS=OFF \
          -DCMAKE_CXX_FLAGS="" > /dev/null
    cmake --build .cache/build/luau-lsp --target luau-lsp
    echo ""
    echo "luau-lsp built: $(pwd)/.cache/build/luau-lsp/luau-lsp"
    echo "Point your editor at it - see RUNNING.md, 'Autocomplete while you write one'."

# Whether luau-lsp has moved its Luau since the pins were set. Changes nothing.
[group('setup')]
[doc("Compare the Luau pins with a luau-lsp release.")]
luau-bump-status ref="latest":
    @scripts/toolchain/luau-bump.sh --check {{quote(ref)}}

# Move the engine's Luau and luau-lsp's to one revision, then validate it.
#
# The language server and the two type-checks run before the rest of `check-pr`,
# because a patch that no longer applies or an API that moved fails there first.
# The pins stay staged when a check fails, so fix the cause and run the same
# command again: the bump is then a no-op and only the checks repeat. Nothing is
# committed. `scripts/toolchain/luau-bump.sh` has the rules for choosing a revision.
[group('setup')]
[doc("Bump Luau and luau-lsp together, then run `check-pr`.")]
luau-bump ref="latest": (_luau-pin ref) && typecheck-editor typecheck check-pr

_luau-pin ref:
    @scripts/toolchain/luau-bump.sh {{quote(ref)}}

# The Python side of the device bridge against a small host, with no engine.
[group('check')]
[doc("Check the Python producer for virtual devices and its recorded hands.")]
device-feed-check:
    python3 scripts/tests/device_feed_test.py

# Check the bump against local repositories, with no network.
[group('build-check')]
[doc("Check that a Luau bump moves both pins or neither.")]
luau-bump-check:
    python3 scripts/tests/luau_bump_test.py

# Every arrangement of a client and a server in one process.
#
# The diagnostic for "the replicated world is empty", and the place the modules
# are made to agree with each other. `--arrangement direct` cuts the handshake,
# the socket, the framing, the encryption and the bandwidth budget out of the
# middle and prints a column per stage, so the first column that stops making
# sense is the answer. The other eleven put those back one axis at a time and
# add content and discovery beside them.
#
# Every module's own report is printed underneath, and then the claims that
# span two of them - which is the part no module's suite can check, because no
# module links the other end of its own seams.
#
#   just unified                              # the bisection, one screen of it
#   just unified --all                        # all twelve, one line each
#   just unified --arrangement lossy+relayed  # content over a link that loses
#
# mono.unified_tests/AGENTS.md says how to read it.
[group('run')]
[doc("Run unified client/server arrangements.")]
unified *args: (build "unified_tests")
    ./{{build}}/unified_tests/unified_tests {{args}}

# Open the UI lab in the client. Extra arguments are passed to the client.
[group('run')]
[doc("Open the UI lab in the client.")]
ui-lab *args: (build "client")
    ./{{build}}/client/client --script '{{build}}/assets/examples/UiLab/UiLab.luau' {{args}}

# Runtime and integration checks.

# Run every staged top-level script and world, then validate its BMP capture.
# Large stress scenes get a longer timeout; 4K textures need a larger budget.
[group('integration')]
[doc("Run staged scripts and worlds headlessly, then validate BMP captures.")]
demo-check frames="120": (build "client")
    python3 scripts/demos/check-demos.py --build "{{build}}" --frames "{{frames}}"

# The editor, driven with no display at all.
#
# **What makes the studio checkable by something that is not a person.** It
# loads a game, starts it, renders the world into an offscreen target and writes
# the result - no window, no compositor, no machine that has to be left alone.
# A scripted control or an agent reads the image instead of a screen.
#
# Not part of `just check`: it needs a GPU, and a build container that has none
# would fail a check about the editor for a reason that is not about the editor.
# **And a second shot, of the scene built to show content.** Every headless check
# this editor could run was a count, and a count says the same thing whether the
# models are right, squashed, inside-out, untextured or culled away - all five of
# which have happened. The mesh grid is the one scene whose whole job is to make
# content visible, so photographing it turns "13 placed, 7 meshes, 16 textures"
# into something somebody can actually disagree with.
#
# **Longer than twelve frames, because content arrives over several.** Naming a
# mesh is what fetches it, the fetch spans frames, and the grid grows on
# `Heartbeat` as bundles land - so a capture at frame ten is a picture of an empty
# plate and says nothing.
[group('integration')]
[doc("Headlessly run Studio and capture images.")]
studio-smoke game="" out=".cache/studio-smoke.bmp" meshes=".cache/studio-meshes.bmp": (build "studio")
    @rm -f {{out}} {{meshes}}
    ./{{build}}/studio/studio --headless --frames 60 --run play         {{ if game == "" { "" } else { "--game " + game } }}         --capture {{out}} --width 960 --height 540
    @test -s {{out}} || (echo "FAIL: the headless editor wrote no capture" && exit 1)
    ./{{build}}/studio/studio --headless --frames 700 --run play         --demo MeshGrid.luau --capture-world MeshGrid --capture {{meshes}} --width 1280 --height 900
    @test -s {{meshes}} || (echo "FAIL: the headless editor wrote no mesh capture" && exit 1)
    @echo "studio ok - loaded, played and rendered with no display, into {{out}} and {{meshes}}"

# Press a button in a shipped client, with no display, and read the answer back.
#
# **The check `docs/DEFERRED.md` D00125 asked for, and the bug it names is why.**
# At v0.15 the shipped client did not route interface input at all - the router
# was constructed, read and never `Update`d, so a `TextButton` in a game never
# lit and its `Activated` never fired, while the same tree worked in the editor
# because the studio drives a router of its own. A button that does nothing in
# the shipped build and works in the editor is the worst version of that bug,
# because it is invisible to whoever is authoring.
#
# Closing it needed two things the client did not have: `--headless`, so the run
# needs no display, and `--click NAME`, so something can press. The press is
# synthesised into `input::Translator` as an ordinary SDL event and travels the
# path a real click travels - same translator, same `scene::InputState`, same
# `gui::Router`, same `Runtime::DeliverGuiEvents`. A click that took a shortcut
# past any of those would be a check of the shortcut.
#
# **It found a second one on its first run.** `examples::LoadScene` kept the only
# reference to the VM it created, so `RuntimeOf` answered null for a `--script`
# world and every gui event the router produced was delivered nowhere. The
# router was right, the events were right, and the last hop was missing.
#
# **In `just check` since v0.19, and the reason is the component table.** The
# programs seal it after start-up, so a component registered during a tick now
# aborts rather than quietly taking an id that depends on which world got there
# first. `just determinism` and `just replay-check` already run the *server*, so
# that half was covered; nothing in the umbrella check ran the *client*, and the
# client is where five of the six late registrations found at v0.19 lived.
#
# A suite cannot replace this. `Store` construction and `RegisterSceneComponents`
# happen in a test too, but a lazily-registered resource only appears when the
# pass that uses it runs against a real scene - which is what this recipe does
# and what a unit test deliberately does not.
[group('integration')]
[doc("Headlessly exercise a client UI interaction.")]
client-smoke: (build "client")
    #!/usr/bin/env bash
    set -euo pipefail
    scene="{{build}}/assets/examples/Interface/Interface.luau"
    test -f "$scene" || { echo "FAIL: no staged scene at $scene"; exit 1; }
    log=$(mktemp)
    trap 'rm -f "$log"' EXIT
    # **300 frames, and the margin is the point.** The press lands on frame 0 and
    # the release two frames later, but the script's handler does not run in the
    # same breath - at 60 frames the run ended before it had, about one time in
    # four, which is a flake that would read as the click being broken. The run
    # costs about a third of a second either way.
    # **Bounded, because this recipe cannot report a hang otherwise.** The run
    # takes about a third of a second and the client's teardown is where it has
    # gone wrong before - see `just client-exit`. Without this, a client that
    # never exits stops the build rather than failing it.
    timeout 120 ./{{build}}/client/client --headless --frames 300 --width 960 --height 540 \
        --script "$scene" --click Swatch3 > "$log" 2>&1 \
        || { echo "FAIL: the client exited $? (124 means it never exited at all)"; tail -20 "$log"; exit 1; }
    grep -q "click: pressed 'Swatch3'" "$log" \
        || { echo "FAIL: the client never found or pressed the button"; tail -20 "$log"; exit 1; }
    grep -q "interface: swatch 3 activated" "$log" \
        || { echo "FAIL: the button was pressed and its Activated never reached the script"; tail -20 "$log"; exit 1; }
    echo "client ok - pressed a button with no display and the script heard it"

# Runs the packaged Tornado demo without publishing or serving content. The
# check proves its sound rows resolve from the files beside the client.
[group('integration')]
[doc("Check that the Tornado demo finds its shipped sounds without a content store.")]
packaged-demo-audio: (build "client")
    PRESET={{preset}} ./scripts/checks/packaged-demo-audio-test.sh "./{{build}}/client/client"

# Capture the shipped GUI compositor at two sizes and compare click-driven
# status changes. The report keeps the BMPs beside the build for human review.
[group('integration')]
[doc("Capture and compare client UI output.")]
ui-check: (build "client")
    PRESET={{preset}} ./scripts/demos/ui-visual-check.sh

# Rerun the UI lab contract suite, including after script-only edits.
[group('integration')]
[doc("Rerun the UI lab contract suite, including after script-only edits.")]
ui-test: (build "test_examples")
    ./{{build}}/tests/test_examples '[ui-lab]'

# Exercise the UI lab through the native desktop input path.
[group('integration')]
[doc("Exercise the UI lab through the native desktop input path.")]
ui-live-check *args: (build "client")
    python3 scripts/demos/ui-live-check.py --preset '{{preset}}' {{args}}

# Run the client to a frame budget and check the process actually ends.
#
# **A hang is the one failure a `TEST_CASE` cannot report**, which is why this
# is a script with a `timeout` rather than a case in the suite: Catch2 has no
# way to fail something that never returns, so a hung teardown stops the run
# instead of failing it.
#
# The bug it was written for shipped at v0.15. `Client::Shutdown` released the
# GPU device while `InterfacePass` still held a raw pointer to it, so
# `~InterfacePass` released its glyph atlas through a freed device and blocked
# forever on a mutex that had been freed with it. `Run()` had already drawn its
# frames, printed its statistics and returned 0 - a hung run's log and a
# healthy one's are identical up to the last line.
#
# **And it was invisible because teardown had two paths.** `Renderer::Shutdown`
# was guarded by `if (Window)`, so a headless run skipped the device entirely
# and every check this repository had walked an order the shipped windowed
# client never takes. Both are one path now, and this checks both.
#
# Not part of `just check`, for `client-smoke`'s reason: it needs a GPU. The
# windowed half additionally needs a display, and is skipped rather than failed
# without one.
#
# Draws twenty frames headless and windowed, and fails if either process outlives
# its own run.
[group('integration')]
[doc("Check headless and windowed client shutdown.")]
client-exit: (build "client")
    ./scripts/checks/client-exit-test.sh ./{{build}}/client/client

# Run several scenes for five minutes and fail if the heap keeps climbing.
#
# **The check that turns "the client feels heavier after a while" into an exit
# code.** A leak is not a spike: it is a slope, and no frame profiler can show
# one because every individual frame looks fine. `core::HeapProfile` samples
# live bytes per tag once a second, fits a least-squares line to each tag over
# the run less its warm-up, and the client exits 3 naming any tag whose line
# both climbs faster than `limit` and actually *fits* one - a level load is a
# step, and a step is not a leak.
#
# **Five scenes at a minute each, and it is a minute of wall clock rather than
# of simulation.** Headless the client runs several thousand frames a second,
# so a minute here is a quarter of a million frames and an hour of ordinary
# play in frame terms, while the simulation still ticks a real 60 Hz. Both axes
# are exercised because leaks live on both: a per-frame one and a per-tick one
# are different bugs.
#
# The scenes are chosen to be different from each other rather than to be
# heavy - particles, portals, meshes, interface and physics allocate in
# different places, and a soak of one scene five times is one code path five
# times.
#
# **`--heap-warmup` is not slack in the limit, and raising the limit is not a
# substitute for it.** Content arrives over the first several seconds and the
# world settles after it; fitting a line through that start drags it through
# everything after. If a scene needs longer to settle, give it longer.
#
# Not part of `just check`, for `client-smoke`'s reason: it needs a GPU, and a
# build container with none would fail a check about memory for a reason that
# is not about memory.
#
# The reports are kept in `.cache/heap-<scene>.txt` whether the run passes or
# fails - a soak that went green is the baseline the next one is read against.
#
# Arguments are positional, as every recipe's are here - `seconds=300` after a
# recipe name is a string called "seconds=300", not a named argument, and the
# run that taught that lesson passed it to `--profile-seconds` and soaked for
# however long the timeout was.
#
#   just heap-soak                         # five scenes, a minute each
#   just heap-soak 300                     # five minutes each, so twenty-five
#   just heap-soak 60 8192 15 "Stress"     # one scene, everything spelled out
[group('integration')]
[doc("Detect client heap growth.")]
heap-soak seconds="60" limit="8192" warmup="15" scenes="Rings Particles MeshGrid Interface StressPhysics": (build "client")
    #!/usr/bin/env bash
    set -uo pipefail
    mkdir -p .cache
    failed=""
    for scene in {{scenes}}; do
        path="{{build}}/assets/examples/$scene/$scene.luau"
        if [ ! -f "$path" ]; then
            echo "FAIL: no staged scene at $path"
            exit 1
        fi
        report=".cache/heap-$scene.txt"
        echo "--- $scene: {{seconds}}s, failing above {{limit}} B/s after a {{warmup}}s warm-up"
        # Bounded, because this recipe cannot report a hang otherwise. The frame
        # budget is effectively unreachable; `--profile-seconds` is what ends it.
        timeout $(( {{seconds}} + 120 )) ./{{build}}/client/client \
            --headless --frames 1000000000 --profile-seconds {{seconds}} \
            --width 640 --height 360 --script "$path" \
            --heap-report "$report" --heap-growth-limit {{limit}} --heap-warmup {{warmup}} \
            > ".cache/heap-$scene.log" 2>&1
        status=$?
        if [ $status -eq 3 ]; then
            echo "LEAK in $scene:"
            grep "heap:" ".cache/heap-$scene.log" | tail -20
            failed="$failed $scene"
        elif [ $status -ne 0 ]; then
            echo "FAIL: $scene exited $status (124 means it never exited at all)"
            tail -20 ".cache/heap-$scene.log"
            failed="$failed $scene"
        else
            grep -h "heap: steady\|heap: .* live" ".cache/heap-$scene.log" | tail -2
        fi
    done
    if [ -n "$failed" ]; then
        echo "heap-soak FAILED:$failed - reports in .cache/heap-*.txt"
        exit 1
    fi
    echo "heap ok - every scene reached a steady state, reports in .cache/heap-*.txt"

# Drag the editor's window and check it is still alive afterwards.
#
# **The one bug class a headless run cannot reach.** The viewport shows last
# frame's scene texture, so resizing the panel can replace a scene or retained
# frame texture the interface has already recorded a bind of - a use-after-free
# inside SDL's Vulkan backend, with nothing of ours on the stack. It needs a
# real window, a real swapchain and a window manager, which is exactly what
# `--headless` does not have.
#
# Not part of `just check`, for `studio-smoke`'s reason plus one more: it needs
# a display and `xdotool`, not only a GPU.
[group('integration')]
[doc("Check Studio window resizing.")]
studio-resize: (build "studio")
    ./scripts/checks/studio-resize-test.sh ./{{build}}/studio/studio

# Captures the View-menu virtual-camera position lock, a translation-only free
# inspection view, a recapture and an unlock. The script retains scene BMPs,
# menu XWDs and read-only renderer diagnostics for each phase.
#
# It is not part of `just check`: it requires X11, a Vulkan device and xdotool.
[group('integration')]
[doc("Capture the View-menu virtual-camera lock, inspection view and unlock.")]
studio-virtual-camera-capture: (build "studio")
    ./scripts/checks/studio-virtual-camera-capture-test.sh ./{{build}}/studio/studio

# Every arrangement, soaked, with the heap profiler watching.
#
# **`just heap-soak`'s question asked of the seams rather than of a scene.**
# That one runs the client on five scenes and asks whether drawing a world
# leaks; this runs every way the halves can be wired and asks whether *crossing*
# one does. They find different things: a leak in the relay's reassembly or in
# a session's retransmission buffer is invisible to a client that is not
# connected to anything, and is what this catches.
#
# **One process per arrangement, deliberately.** A single process running all
# twelve in turn has one heap history with twelve different workloads in it, and
# a slope fitted across that is fitted across the changeovers. Separate
# processes give each arrangement a history of its own.
#
# The arrangements come from the program rather than from a list here, so an
# axis added to `unified::Arrangement` is soaked without this recipe changing.
#
# Not part of `just check`: at the default it is five minutes, and a check
# somebody skips is a check that is not run.
#
# Arguments are positional, as every recipe's are here.
#
#   just unified-soak                # twelve arrangements, 25s each
#   just unified-soak 60             # twelve minutes
#   just unified-soak 30 4096 10     # tighter limit, longer warm-up
[group('integration')]
[doc("Detect unified-arrangement heap growth.")]
unified-soak seconds="25" limit="8192" warmup="8" entities="64": (build "unified_tests")
    #!/usr/bin/env bash
    set -uo pipefail
    mkdir -p .cache
    program="{{build}}/unified_tests/unified_tests"
    failed=""
    for arrangement in $("$program" --list-arrangements); do
        report=".cache/heap-unified-$arrangement.txt"
        log=".cache/heap-unified-$arrangement.log"
        echo "--- $arrangement: {{seconds}}s, failing above {{limit}} B/s after a {{warmup}}s warm-up"
        # Bounded, because this recipe cannot report a hang otherwise.
        timeout $(( {{seconds}} + 120 )) "$program" \
            --arrangement "$arrangement" --entities {{entities}} --seconds {{seconds}} --quiet \
            --heap-report "$report" --heap-growth-limit {{limit}} --heap-warmup {{warmup}} \
            > "$log" 2>&1
        status=$?
        if [ $status -eq 3 ]; then
            echo "LEAK in $arrangement:"
            grep "heap:" "$log" | tail -20
            failed="$failed $arrangement"
        elif [ $status -ne 0 ]; then
            echo "FAIL: $arrangement exited $status (124 means it never exited at all)"
            tail -20 "$log"
            failed="$failed $arrangement"
        else
            grep -h "heap: steady\|heap: .* live\|agrees with every other" "$log" | tail -3
        fi
    done
    if [ -n "$failed" ]; then
        echo "unified-soak FAILED:$failed - reports in .cache/heap-unified-*.txt"
        exit 1
    fi
    echo "unified ok - every arrangement reached a steady state, reports in .cache/heap-unified-*.txt"

# Two runs of one scene, compared byte for byte.
#
# The determinism guarantee, checked rather than claimed. A recording is one
# snapshot plus every envelope applied since, and both halves are written in a
# stable order - so two runs of the same scene produce identical files, and any
# difference is a wall clock, a pointer address, or an unordered container that
# reached the simulation.
#
# Same binary, same machine. Cross-machine agreement is deliberately not
# promised: floating point differs between compilers and chips. `--wall-clock 0`
# pins the date scripts read, which two live runs would otherwise disagree on.
[group('integration')]
[doc("Check deterministic server simulation.")]
determinism entities="512" ticks="200": (build "server")
    @rm -f .cache/determinism-a.rec .cache/determinism-b.rec
    ./{{build}}/server/server --entities {{entities}} --ticks {{ticks}} --unpaced --wall-clock 0 --record .cache/determinism-a.rec > /dev/null
    ./{{build}}/server/server --entities {{entities}} --ticks {{ticks}} --unpaced --wall-clock 0 --record .cache/determinism-b.rec > /dev/null
    @cmp .cache/determinism-a.rec .cache/determinism-b.rec         || (echo "FAIL: two runs of the same scene diverged" && exit 1)
    @echo "determinism ok - {{ticks}} ticks over {{entities}} entities, byte-identical"
    @rm -f .cache/determinism-a.rec .cache/determinism-b.rec

# A recorded run, replayed, and the replay recorded again.
#
# Stronger than the above: it proves the *replay* path reproduces the run rather
# than merely that two live runs agree. A snapshot carries state and never code,
# so the replaying process registers the same systems - which it does by being
# the same program. The file ends with a fingerprint of the final state, which is
# the part the replayed simulation has to earn: the traffic is injected.
#
# A `--game` script runs its top level again on replay, so one is checked too.
[group('integration')]
[doc("Check server replay behavior.")]
replay-check entities="256" ticks="120": (build "server")
    #!/usr/bin/env bash
    set -euo pipefail
    source=.cache/replay-source.rec
    again=.cache/replay-again.rec
    check() {
        rm -f "$source" "$again"
        ./{{build}}/server/server "${@:2}" --unpaced --wall-clock 0 --record "$source" > /dev/null
        ./{{build}}/server/server --replay "$source" --wall-clock 0 --record "$again" > /dev/null \
            || { echo "FAIL: $1: the replay ended in another state than the run"; exit 1; }
        test -f "$again" || { echo "FAIL: $1: replaying with --record wrote nothing"; exit 1; }
        cmp "$source" "$again" || { echo "FAIL: $1: the replay did not reproduce the run it replayed"; exit 1; }
        rm -f "$source" "$again"
    }
    check "default scene" --entities {{entities}} --ticks {{ticks}}
    check "JointChainStress" --game {{build}}/assets/examples/JointChainStress/JointChainStress.luau --ticks 30
    echo "replay ok - {{ticks}} barriers of the default scene and 30 of JointChainStress, byte-identical"

# Stress and soak.

# Two hundred real clients against one server, and a flamegraph of what it cost.
#
# **Not part of `just check`.** It is a measurement rather than a gate: it takes
# a minute, its numbers depend on what else the machine is doing, and a gate that
# fails because somebody started a build is a gate people learn to ignore.
#
# The clients are genuine - a socket, a handshake, a cipher, an admission and a
# real `ecs::Store` each - and they all live in one process, because
# `client --headless` still builds a GPU device and two hundred of those measure
# the driver. `mono.tools/loadtest` is the harness and its `CMakeLists.txt` says
# why it is shaped that way.
#
# **Run it against `release` or `bench`.** First-party code is `-O0` under the
# default preset, so a tick cost from `just stress` is a number about the
# compiler. The recipe does not force the preset, for the reason every other
# recipe here does not: one override, applied before anything is derived.
#
#   just preset=release stress
#   just preset=release stress iter1 200 45
#
# Artefacts land in .cache/stress/ - the graph, the folded capture it came from,
# a greppable top-N, both logs, and the commit each was taken at.
[group('stress')]
[doc("Run a server load test.")]
stress label="baseline" clients="200" seconds="45" port="45100": (build "server") (build "loadtest")
    ./scripts/load/stress-test.sh {{build}} {{label}} {{clients}} {{seconds}} {{port}}

# Twenty thousand moving replicated parts and real encrypted clients. One client
# is enough to exercise the full authority-to-replica path without multiplying
# the object workload by a separate client-count experiment. Windowed every
# thirty ticks (one second at 30 Hz), so flamegraph.py --average has enough
# windows across a twenty-second run to make min/max/avg/median mean something.
[group('stress')]
[doc("Run motion load testing.")]
stress-motion label="motion-baseline" clients="1" seconds="20" port="45200" window="30": (build "server") (build "loadtest")
    ./scripts/load/stress-test.sh {{build}} {{label}} {{clients}} {{seconds}} {{port}} ReplicationStress.luau {{window}}

# Two hundred moving clients with a fixed seed, ready to compare across server
# changes. The script records both random-heading arguments beside the capture.
[group('stress')]
[doc("Run fixed-seed random-motion load testing.")]
stress-random-motion label="random-motion" clients="200" seconds="45" port="45300" window="30" seed="1" every="30": (build "server") (build "loadtest")
    ./scripts/load/stress-test.sh {{build}} {{label}} {{clients}} {{seconds}} {{port}} Stress.luau {{window}} {{seed}} {{every}}

# One driver, eight hosted remote worlds, 200 moving clients and a signed CDN
# fetch cohort. Run with `just preset=release integrated-stress`; output stays
# under the selected build directory's integrated-stress/ folder.
[group('stress')]
[doc("Run eight remote worlds, 200 moving clients and a signed CDN cohort. Use the release preset.")]
integrated-stress seconds="45" port="45100": (build "server") (build "cdn") (build "loadtest")
    ./scripts/load/integrated-stress-test.sh ./{{build}} {{seconds}} {{port}}

# Clients walking through the doorways between worlds, each world a server
# process of its own: the four of WormholeHub, then the endless loop of
# WormholeLoop four times round. Reports land in .cache/portal-crowd/.
[group('stress')]
[doc("Walk clients through the doors between four worlds, then four times round a loop of two.")]
portal-crowd clients="64" crossings="6" seconds="300" networks="": (build "server") (build "loadtest")
    ./scripts/load/portal-crowd-test.sh {{build}} {{clients}} {{crossings}} {{seconds}} "{{networks}}"

# Whole games on simulated bad networks: prediction, congestion, streaming,
# interruptions, a crowd of clients on every kind of link, teleports between
# servers and a host that dies. Each one checks what must still be true. The
# report lands in the build's network-lab/ folder. See
# docs/engine/NETWORK_SIMULATION.md.
#
#   just network-lab
#   just preset=release-tests network-lab 500
[group('stress')]
[doc("Run the multiplayer scenarios on simulated bad networks and write a report.")]
network-lab clients="200" seed="1": (build "server") (build "loadtest") (build "netlab") (build "test_unified_tests")
    ./scripts/load/network-lab.sh {{build}} {{clients}} {{seed}}

# One scenario of the lab on any network, for finding out why.
#
#   just network-scenario streaming poor,loss-percent=20
[group('stress')]
[doc("Run one network lab scenario on one simulated network.")]
network-scenario scenario network seed="1": (build "netlab")
    ./{{build}}/tools/netlab --scenario {{scenario}} --net-profile {{network}} --net-seed {{seed}}

# Loads the authored high-count point, spot, fog and environment course, then
# proves its sixteen-volume GPU budget. The light collector's receiver-aware
# sixteen-light cap is exercised by the world-view release test. Each measured
# submission waits for the GPU; no benchmark artifact is written outside build.
[group('stress')]
[doc("Check lighting stress scene, selection costs, and Vulkan fog stress.")]
volume-light-stress frames="120":
    #!/usr/bin/env bash
    set -euo pipefail
    cmake --preset release-tests > /dev/null
    cmake --build --preset release-tests --target test_examples test_scene test_render
    ./.cache/build/release-tests/tests/test_examples "[examples][lighting-stress]"
    ./.cache/build/release-tests/tests/test_scene "[scene][volume]"
    ./.cache/build/release-tests/tests/test_render "[render][lighting-stress]"
    MONO_LIGHT_SELECTION_STRESS_FRAMES={{frames}} ./.cache/build/release-tests/tests/test_render "[render][world-view]"
    MONO_VOLUME_STRESS_FRAMES={{frames}} ./.cache/build/release-tests/tests/test_render "[render][gpu][volume-stress]"

# Runs the authored 256-point, 256-spot and 256-volume course through the
# release renderer. The end-of-run statistics print to the terminal.
[group('stress')]
[doc("Run the 256 point, 256 spot, 256 fog volume scene.")]
lighting-stress-scene frames="720": (build "client")
    ./{{build}}/client/client --headless --script builtin_demos/Lighting/Lighting.luau --flag demo.attributes=Scene=LampField,Panel=false --frames {{frames}} --stats --graph --uncapped

# Runs 4,200 hinge, ball socket and weld chain joints against the 4,096 joint
# cap. The joints past it sit out; the scene prints the active and inactive
# counts and the end-of-run statistics print to the terminal.
[group('stress')]
[doc("Run the joint and weld chains past the 4,096 joint cap.")]
joint-chain-stress frames="600": (build "client")
    ./{{build}}/client/client --headless --script builtin_demos/JointChainStress/JointChainStress.luau --frames {{frames}} --stats

# A plaza of 300 R6 characters under bot leases, half in a skinned body,
# tiered by distance from the camera. The scene prints the characters, each
# tier's count and the last `character.step` time every two seconds.
[group('stress')]
[doc("Run the 300 character crowd with simulation and animation LOD.")]
crowd-stress frames="600": (build "client")
    ./{{build}}/client/client --headless --script builtin_demos/CrowdStress/CrowdStress.luau --frames {{frames}} --stats

# Balls in stacks of biomes on a meadow, thousands of each. `attributes` turns one thing up at a
# time; the scene's first lines say what there is.
[group('stress')]
[doc("Run many parts that wear stacks of biomes.")]
scatter-stress attributes="Balls=4096" frames="600": (build "client")
    ./{{build}}/client/client --headless --script builtin_demos/ScatterStress/ScatterStress.luau --frames {{frames}} --stats --flag "demo.attributes={{attributes}}"

# The crowd's authority tick with 300 walkers and tiers off, then on: prints
# the tick and `character.step` per tick and the tier counts for the preset it
# ran on. Use the release preset for numbers worth quoting.
[group('stress')]
[doc("Measure the 300 character crowd tick with and without simulation LOD.")]
crowd-tick-cost: (build "test_game")
    ./{{build}}/tests/test_game "crowd tick cost with and without simulation LOD"

# The bound Luau controller's step with 300 characters walking on a floor:
# prints microseconds per character per tick for the preset it ran on.
[group('stress')]
[doc("Measure the character controller step per character with 300 walkers.")]
character-step-cost: (build "test_game")
    ./{{build}}/tests/test_game "character step cost with 300 walkers"

# Repeatedly activate and remove the real capture tool provider around a
# synthetic 64 KiB pending ticket, then report live-byte slope and ownership.
[group('stress')]
[doc("Soak the capture tool provider and report live-byte slope and ownership.")]
mcp-capture-hook-soak cycles="128":
    #!/usr/bin/env bash
    set -euo pipefail
    cmake --preset bench > /dev/null
    cmake --build --preset bench --target bench_control
    if ! MONO_MCP_CAPTURE_SOAK=1 MONO_MCP_CAPTURE_SOAK_CYCLES={{cycles}} timeout --foreground --kill-after=10s 180s ./.cache/build/bench/bench/bench_control --suite engine.control.bench.mcp-control --samples 1; then
        echo "mcp-capture-hook-soak failed or exceeded its 180s device deadline" >&2
        exit 1
    fi

# Fuzzing.

# Coverage-guided parsing of cooked shader bytes; no graphics stack or device.
[group('fuzz')]
[doc("Fuzz cooked shader parsing.")]
shader-fuzz runs="10000" compiler="clang++-21":
    #!/usr/bin/env bash
    set -euo pipefail
    fuzz_build=".cache/build/shader-fuzz"
    cmake --preset cdn -B "$fuzz_build" -DCMAKE_CXX_COMPILER="{{compiler}}" -DCMAKE_C_COMPILER="${CC:-clang-21}" -DMONO_BUILD_TESTS=OFF -DMONO_TRACY=OFF -DMONO_HEAP_PROFILE=OFF -DMONO_FUZZ_SHADER=ON
    cmake --build "$fuzz_build" --target fuzz_shader -j 4
    mkdir -p "$fuzz_build/fuzz/corpus" "$fuzz_build/fuzz/artifacts"
    "$fuzz_build/fuzz/fuzz_shader" --write-seeds "$fuzz_build/fuzz/corpus"
    "$fuzz_build/fuzz/fuzz_shader" "$fuzz_build/fuzz/corpus" -runs={{runs}} -max_len=65536 -timeout=10 -rss_limit_mb=1024 -artifact_prefix="$fuzz_build/fuzz/artifacts/"

# Coverage-guided parsing of owned cross-world presentation messages.
[group('fuzz')]
[doc("Fuzz presentation-message parsing.")]
presentation-fuzz runs="10000" compiler="clang++-21":
    #!/usr/bin/env bash
    set -euo pipefail
    fuzz_build=".cache/build/shader-fuzz"
    cmake --preset cdn -B "$fuzz_build" -DCMAKE_CXX_COMPILER="{{compiler}}" -DCMAKE_C_COMPILER="${CC:-clang-21}" -DMONO_BUILD_TESTS=OFF -DMONO_TRACY=OFF -DMONO_HEAP_PROFILE=OFF -DMONO_FUZZ_PRESENTATION=ON
    cmake --build "$fuzz_build" --target fuzz_presentation -j 4
    mkdir -p "$fuzz_build/fuzz/presentation-corpus" "$fuzz_build/fuzz/presentation-artifacts"
    "$fuzz_build/fuzz/fuzz_presentation" --write-seeds "$fuzz_build/fuzz/presentation-corpus"
    "$fuzz_build/fuzz/fuzz_presentation" "$fuzz_build/fuzz/presentation-corpus" -runs={{runs}} -max_len=65536 -timeout=10 -rss_limit_mb=1024 -artifact_prefix="$fuzz_build/fuzz/presentation-artifacts/"

# Coverage-guided hostile messages between the shards of a split world: questions and
# answers of every channel, offers, transfers, cells and the driver's control frames.
[group('fuzz')]
[doc("Fuzz the messages between the shards of a split world with libFuzzer, AddressSanitizer, and UBSan.")]
shard-fuzz runs="10000" compiler="clang++-21":
    #!/usr/bin/env bash
    set -euo pipefail
    fuzz_build=".cache/build/shard-fuzz"
    cmake --preset server -B "$fuzz_build" -DCMAKE_CXX_COMPILER="{{compiler}}" -DCMAKE_C_COMPILER="${CC:-clang-21}" -DCMAKE_CXX_FLAGS="-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer" -DMONO_BUILD_TESTS=OFF -DMONO_TRACY=OFF -DMONO_HEAP_PROFILE=OFF -DMONO_FUZZ_SHARDS=ON
    cmake --build "$fuzz_build" --target fuzz_shard_messages -j 4
    mkdir -p "$fuzz_build/fuzz/corpus" "$fuzz_build/fuzz/artifacts"
    "$fuzz_build/fuzz/fuzz_shard_messages" --write-seeds "$fuzz_build/fuzz/corpus"
    "$fuzz_build/fuzz/fuzz_shard_messages" "$fuzz_build/fuzz/corpus" -runs={{runs}} -max_len=131072 -timeout=20 -rss_limit_mb=4096 -artifact_prefix="$fuzz_build/fuzz/artifacts/"

# Coverage-guided hostile GUI parsing under AddressSanitizer and UBSan. The
# targets generate deterministic canonical documents, markup, a font package,
# binding paths, and a bounded SVG before their bounded smoke run.
[group('fuzz')]
[doc("Fuzz GUI documents, text, bindings, and bake SVGs.")]
fuzz-ui runs="1000" compiler="clang++-21":
    #!/usr/bin/env bash
    set -euo pipefail
    fuzz_build=".cache/build/gui-fuzz"
    cmake --preset server -B "$fuzz_build" -DCMAKE_CXX_COMPILER="{{compiler}}" -DCMAKE_C_COMPILER="${CC:-clang-21}" -DMONO_BUILD_TESTS=OFF -DMONO_TRACY=OFF -DMONO_HEAP_PROFILE=OFF -DMONO_FUZZ_GUI=ON -DMONO_FUZZ_BAKE=ON
    cmake --build "$fuzz_build" --target fuzz_gui_document fuzz_gui_text fuzz_gui_binding fuzz_bake_svg -j 4
    for target in fuzz_gui_document fuzz_gui_text fuzz_gui_binding fuzz_bake_svg; do
        corpus="$fuzz_build/fuzz/$target-corpus"
        artifacts="$fuzz_build/fuzz/$target-artifacts"
        mkdir -p "$corpus" "$artifacts"
        "$fuzz_build/fuzz/$target" --write-seeds "$corpus"
        "$fuzz_build/fuzz/$target" "$corpus" -runs={{runs}} -max_len=65536 -timeout=10 -rss_limit_mb=1024 -artifact_prefix="$artifacts/"
    done

# Coverage-guided input action maps, profiles and event orders, without a window.
[group('fuzz')]
[doc("Fuzz input action maps, their canonical bytes, profiles and evaluation with libFuzzer, AddressSanitizer, and UBSan.")]
input-fuzz runs="10000" compiler="clang++-21":
    #!/usr/bin/env bash
    set -euo pipefail
    fuzz_build=".cache/build/input-fuzz"
    cmake --preset server -B "$fuzz_build" -DCMAKE_CXX_COMPILER="{{compiler}}" -DCMAKE_C_COMPILER="${CC:-clang-21}" -DMONO_BUILD_TESTS=OFF -DMONO_TRACY=OFF -DMONO_HEAP_PROFILE=OFF -DMONO_FUZZ_INPUT_ACTIONS=ON
    cmake --build "$fuzz_build" --target fuzz_input_actions_map fuzz_input_actions_evaluate -j 4
    for target in fuzz_input_actions_map fuzz_input_actions_evaluate; do
        corpus="$fuzz_build/fuzz/$target-corpus"
        artifacts="$fuzz_build/fuzz/$target-artifacts"
        mkdir -p "$corpus" "$artifacts"
        "$fuzz_build/fuzz/$target" --write-seeds "$corpus"
        "$fuzz_build/fuzz/$target" "$corpus" -runs={{runs}} -max_len=8192 -timeout=20 -rss_limit_mb=2048 -artifact_prefix="$artifacts/"
    done

# Coverage-guided hostile lines from a device producer, without a socket.
[group('fuzz')]
[doc("Fuzz the device bridge's message reader and its queue with libFuzzer, AddressSanitizer, and UBSan.")]
device-feed-fuzz runs="10000" compiler="clang++-21":
    #!/usr/bin/env bash
    set -euo pipefail
    fuzz_build=".cache/build/device-feed-fuzz"
    cmake --preset server -B "$fuzz_build" -DCMAKE_CXX_COMPILER="{{compiler}}" -DCMAKE_C_COMPILER="${CC:-clang-21}" -DMONO_BUILD_TESTS=OFF -DMONO_TRACY=OFF -DMONO_HEAP_PROFILE=OFF -DMONO_FUZZ_DEVICE_FEED=ON
    cmake --build "$fuzz_build" --target fuzz_device_feed -j 4
    mkdir -p "$fuzz_build/fuzz/corpus" "$fuzz_build/fuzz/artifacts"
    "$fuzz_build/fuzz/fuzz_device_feed" --write-seeds "$fuzz_build/fuzz/corpus"
    "$fuzz_build/fuzz/fuzz_device_feed" "$fuzz_build/fuzz/corpus" -runs={{runs}} -max_len=66000 -timeout=10 -rss_limit_mb=2048 -artifact_prefix="$fuzz_build/fuzz/artifacts/"

# Coverage-guided hostile weather checkpoint decoding, without graphics.
[group('fuzz')]
[doc("Fuzz complete weather checkpoint decoding with AddressSanitizer and UBSan.")]
weather-fuzz runs="10000" compiler="clang++-21":
    #!/usr/bin/env bash
    set -euo pipefail
    fuzz_build=".cache/build/weather-fuzz"
    cmake --preset server -B "$fuzz_build" -DCMAKE_CXX_COMPILER="{{compiler}}" -DCMAKE_C_COMPILER="${CC:-clang-21}" -DMONO_BUILD_TESTS=OFF -DMONO_TRACY=OFF -DMONO_HEAP_PROFILE=OFF -DMONO_FUZZ_WEATHER=ON
    cmake --build "$fuzz_build" --target fuzz_weather_checkpoint -j 4
    mkdir -p "$fuzz_build/fuzz/corpus" "$fuzz_build/fuzz/artifacts"
    "$fuzz_build/fuzz/fuzz_weather_checkpoint" --write-seeds "$fuzz_build/fuzz/corpus"
    "$fuzz_build/fuzz/fuzz_weather_checkpoint" "$fuzz_build/fuzz/corpus" -runs={{runs}} -max_len=2097152 -timeout=10 -rss_limit_mb=1024 -artifact_prefix="$fuzz_build/fuzz/artifacts/"

# Coverage-guided reading of the saved grids of simulated water. What the reader
# takes is stepped once, so a number that would spread through the water is found.
[group('fuzz')]
[doc("Fuzz the saved water region reader with AddressSanitizer and UBSan.")]
water-fuzz runs="20000" compiler="clang++-21":
    #!/usr/bin/env bash
    set -euo pipefail
    fuzz_build=".cache/build/water-fuzz"
    cmake --preset server -B "$fuzz_build" -DCMAKE_CXX_COMPILER="{{compiler}}" -DCMAKE_C_COMPILER="${CC:-clang-21}" -DMONO_BUILD_TESTS=OFF -DMONO_TRACY=OFF -DMONO_HEAP_PROFILE=OFF -DMONO_FUZZ_WATER=ON
    cmake --build "$fuzz_build" --target fuzz_water_region -j 4
    mkdir -p "$fuzz_build/fuzz/corpus" "$fuzz_build/fuzz/artifacts"
    "$fuzz_build/fuzz/fuzz_water_region" --write-seeds "$fuzz_build/fuzz/corpus"
    "$fuzz_build/fuzz/fuzz_water_region" "$fuzz_build/fuzz/corpus" -runs={{runs}} -max_len=65536 -timeout=10 -rss_limit_mb=1024 -artifact_prefix="$fuzz_build/fuzz/artifacts/"

# Coverage-guided bytes from the servers and clients that scripts talk to: WebSocket
# frames, both halves of the upgrade, and HTTP answers. No socket is opened.
[group('fuzz')]
[doc("Fuzz the WebSocket and HTTP answer readers behind script requests with AddressSanitizer and UBSan.")]
peer-fuzz runs="1000000" compiler="clang++-21":
    #!/usr/bin/env bash
    set -euo pipefail
    fuzz_build=".cache/build/peer-fuzz"
    cmake --preset server -B "$fuzz_build" -DCMAKE_CXX_COMPILER="{{compiler}}" -DCMAKE_C_COMPILER="${CC:-clang-21}" -DMONO_BUILD_TESTS=OFF -DMONO_TRACY=OFF -DMONO_HEAP_PROFILE=OFF -DMONO_FUZZ_PEERS=ON
    cmake --build "$fuzz_build" --target fuzz_net_peers -j 4
    mkdir -p "$fuzz_build/fuzz/corpus" "$fuzz_build/fuzz/artifacts"
    "$fuzz_build/fuzz/fuzz_net_peers" --write-seeds "$fuzz_build/fuzz/corpus"
    "$fuzz_build/fuzz/fuzz_net_peers" "$fuzz_build/fuzz/corpus" -runs={{runs}} -max_len=4096 -timeout=10 -rss_limit_mb=1024 -artifact_prefix="$fuzz_build/fuzz/artifacts/"

# Coverage-guided reading of painted surface masks, as saved and as sent.
[group('fuzz')]
[doc("Fuzz the painted surface mask reader with AddressSanitizer and UBSan.")]
surface-mask-fuzz runs="100000" compiler="clang++-21":
    #!/usr/bin/env bash
    set -euo pipefail
    fuzz_build=".cache/build/surface-mask-fuzz"
    cmake --preset server -B "$fuzz_build" -DCMAKE_CXX_COMPILER="{{compiler}}" -DCMAKE_C_COMPILER="${CC:-clang-21}" -DMONO_BUILD_TESTS=OFF -DMONO_TRACY=OFF -DMONO_HEAP_PROFILE=OFF -DMONO_FUZZ_SURFACE_MASKS=ON
    cmake --build "$fuzz_build" --target fuzz_surface_masks -j 4
    mkdir -p "$fuzz_build/fuzz/corpus" "$fuzz_build/fuzz/artifacts"
    "$fuzz_build/fuzz/fuzz_surface_masks" --write-seeds "$fuzz_build/fuzz/corpus"
    "$fuzz_build/fuzz/fuzz_surface_masks" "$fuzz_build/fuzz/corpus" -runs={{runs}} -max_len=65536 -timeout=10 -rss_limit_mb=2048 -artifact_prefix="$fuzz_build/fuzz/artifacts/"

# Coverage-guided hostile species recipes, without graphics.
[group('fuzz')]
[doc("Fuzz the vegetation species recipe reader with AddressSanitizer and UBSan.")]
vegetation-fuzz runs="20000" compiler="clang++-21":
    #!/usr/bin/env bash
    set -euo pipefail
    fuzz_build=".cache/build/vegetation-fuzz"
    cmake --preset server -B "$fuzz_build" -DCMAKE_CXX_COMPILER="{{compiler}}" -DCMAKE_C_COMPILER="${CC:-clang-21}" -DMONO_BUILD_TESTS=OFF -DMONO_TRACY=OFF -DMONO_HEAP_PROFILE=OFF -DMONO_FUZZ_VEGETATION=ON
    cmake --build "$fuzz_build" --target fuzz_vegetation_species -j 4
    mkdir -p "$fuzz_build/fuzz/species-corpus" "$fuzz_build/fuzz/species-artifacts"
    "$fuzz_build/fuzz/fuzz_vegetation_species" --write-seeds "$fuzz_build/fuzz/species-corpus"
    "$fuzz_build/fuzz/fuzz_vegetation_species" "$fuzz_build/fuzz/species-corpus" -runs={{runs}} -max_len=65536 -timeout=10 -rss_limit_mb=1024 -artifact_prefix="$fuzz_build/fuzz/species-artifacts/"

# Coverage-guided parsing of procedural inputs, descriptions, and script state.
[group('fuzz')]
[doc("Fuzz portable procedural inputs, PRD1 descriptions, and script state snapshots with libFuzzer, AddressSanitizer, and UBSan.")]
procedural-fuzz runs="10000" compiler="clang++-21":
    #!/usr/bin/env bash
    set -euo pipefail
    fuzz_build=".cache/build/procedural-fuzz"
    cmake --preset server -B "$fuzz_build" -DCMAKE_CXX_COMPILER="{{compiler}}" -DCMAKE_C_COMPILER="${CC:-clang-21}" -DMONO_BUILD_TESTS=OFF -DMONO_TRACY=OFF -DMONO_HEAP_PROFILE=OFF -DMONO_FUZZ_PROCEDURAL=ON -DMONO_FUZZ_PROCEDURAL_DESCRIPTION=ON -DMONO_FUZZ_PROCEDURAL_STATE=ON
    cmake --build "$fuzz_build" --target fuzz_procedural_portable fuzz_procedural_description fuzz_procedural_state -j 4
    for target in fuzz_procedural_portable fuzz_procedural_description fuzz_procedural_state; do
        corpus="$fuzz_build/fuzz/$target-corpus"
        artifacts="$fuzz_build/fuzz/$target-artifacts"
        mkdir -p "$corpus" "$artifacts"
        "$fuzz_build/fuzz/$target" --write-seeds "$corpus"
        "$fuzz_build/fuzz/$target" "$corpus" -runs={{runs}} -max_len=1048577 -timeout=10 -rss_limit_mb=1024 -artifact_prefix="$artifacts/"
    done

# Coverage-guided decoding of hostile streaming cell bundles. The target also
# seals each input behind a matching header, so a mutation reaches the fields.
[group('fuzz')]
[doc("Fuzz the streaming cell bundle parser with AddressSanitizer and UBSan.")]
cell-fuzz runs="20000" compiler="clang++-21":
    #!/usr/bin/env bash
    set -euo pipefail
    fuzz_build=".cache/build/cell-fuzz"
    cmake --preset cdn -B "$fuzz_build" -DCMAKE_CXX_COMPILER="{{compiler}}" -DCMAKE_C_COMPILER="${CC:-clang-21}" -DMONO_BUILD_TESTS=OFF -DMONO_TRACY=OFF -DMONO_HEAP_PROFILE=OFF -DMONO_FUZZ_CELL_BUNDLE=ON
    cmake --build "$fuzz_build" --target fuzz_cell_bundle -j 4
    mkdir -p "$fuzz_build/fuzz/corpus" "$fuzz_build/fuzz/artifacts"
    "$fuzz_build/fuzz/fuzz_cell_bundle" --write-seeds "$fuzz_build/fuzz/corpus"
    "$fuzz_build/fuzz/fuzz_cell_bundle" "$fuzz_build/fuzz/corpus" -runs={{runs}} -max_len=65536 -timeout=10 -rss_limit_mb=1024 -artifact_prefix="$fuzz_build/fuzz/artifacts/"

# Coverage-guided reading of what content brings in: FBX, Blender and Photoshop
# files, then cooked clips, pose libraries, meshes and block textures. The seeds
# come from the builders the suites read back.
[group('fuzz')]
[doc("Fuzz the FBX, Blender and Photoshop importers and the clip, pose, mesh and texture readers with AddressSanitizer and UBSan.")]
content-fuzz runs="20000" compiler="clang++-21":
    #!/usr/bin/env bash
    set -euo pipefail
    fuzz_build=".cache/build/content-fuzz"
    cmake --preset server -B "$fuzz_build" -DCMAKE_CXX_COMPILER="{{compiler}}" -DCMAKE_C_COMPILER="${CC:-clang-21}" -DMONO_BUILD_TESTS=OFF -DMONO_TRACY=OFF -DMONO_HEAP_PROFILE=OFF -DMONO_FUZZ_BAKE=ON -DMONO_FUZZ_ASSETS=ON
    cmake --build "$fuzz_build" --target fuzz_bake_importers fuzz_asset_formats -j 4
    # A small stack, so a chain that fits in one input shows a reader that recurses on it.
    ulimit -s 512
    for target in fuzz_bake_importers fuzz_asset_formats; do
        corpus="$fuzz_build/fuzz/$target-corpus"
        artifacts="$fuzz_build/fuzz/$target-artifacts"
        mkdir -p "$corpus" "$artifacts"
        "$fuzz_build/fuzz/$target" --write-seeds "$corpus"
        "$fuzz_build/fuzz/$target" "$corpus" -runs={{runs}} -max_len=131072 -timeout=10 -rss_limit_mb=2048 -artifact_prefix="$artifacts/"
    done

# Coverage-guided decoding of hostile video files. Wrapping arithmetic is what
# the module builds the vendored decoder with, so signed overflow is not a find.
[group('fuzz')]
[doc("Fuzz the MPEG-1 container walk and picture decoder with AddressSanitizer and UBSan.")]
video-fuzz runs="20000" compiler="clang++-21":
    #!/usr/bin/env bash
    set -euo pipefail
    fuzz_build=".cache/build/video-fuzz"
    cmake --preset cdn -B "$fuzz_build" -DCMAKE_CXX_COMPILER="{{compiler}}" -DCMAKE_C_COMPILER="${CC:-clang-21}" -DMONO_BUILD_TESTS=OFF -DMONO_TRACY=OFF -DMONO_HEAP_PROFILE=OFF -DMONO_FUZZ_VIDEO=ON
    cmake --build "$fuzz_build" --target fuzz_video -j 4
    mkdir -p "$fuzz_build/fuzz/corpus" "$fuzz_build/fuzz/artifacts"
    "$fuzz_build/fuzz/fuzz_video" --write-seeds "$fuzz_build/fuzz/corpus"
    "$fuzz_build/fuzz/fuzz_video" "$fuzz_build/fuzz/corpus" -runs={{runs}} -max_len=65536 -timeout=10 -rss_limit_mb=1024 -artifact_prefix="$fuzz_build/fuzz/artifacts/"

# Coverage-guided rows, pipelines, material graphs, planet maps, edited ground and compiled programs,
# as a server or a downloaded game holds them. One tree for all: most of it is the scene.
[group('fuzz')]
[doc("Fuzz the readers of component rows, pipeline and material graphs, planet maps, edited ground and baked shader programs.")]
scene-fuzz runs="20000" compiler="clang++-21":
    #!/usr/bin/env bash
    set -euo pipefail
    fuzz_build=".cache/build/scene-fuzz"
    cmake --preset dev -B "$fuzz_build" -DCMAKE_CXX_COMPILER="{{compiler}}" -DCMAKE_C_COMPILER="${CC:-clang-21}" -DMONO_BUILD_TESTS=OFF -DMONO_TRACY=OFF -DMONO_HEAP_PROFILE=OFF -DMONO_FUZZ_SCENE=ON
    targets="fuzz_component_rows fuzz_pipeline_document fuzz_material_graph fuzz_planet_map fuzz_terrain_edits fuzz_baked_programs"
    cmake --build "$fuzz_build" --target $targets -j 4
    # A small stack, so a chain that fits in one input shows a reader that recurses on it.
    ulimit -s 512
    for target in $targets; do
        corpus="$fuzz_build/fuzz/$target-corpus"
        artifacts="$fuzz_build/fuzz/$target-artifacts"
        mkdir -p "$corpus" "$artifacts"
        "$fuzz_build/fuzz/$target" --write-seeds "$corpus"
        "$fuzz_build/fuzz/$target" "$corpus" -runs={{runs}} -max_len=65536 -timeout=10 -rss_limit_mb=2048 -artifact_prefix="$artifacts/"
    done

# Documentation and schemas.

# The documentation site: guides, the script reference and the C++ API.
#
# `scripts/docs-site` makes every page but the C++ ones, from the Markdown in the
# tree, `docs/site.toml`, `docs/api` and the generated API lists. Doxygen makes
# the C++ ones into `cpp/` of the same folder. It needs `uv` and doxygen, and
# says so when one is missing. `docs-site` alone needs no build and takes seconds.
[group('docs')]
[doc("Generate the documentation site with the C++ API.")]
docs: (build "docgen") && docs-site
    cmake --build --preset {{preset}} --target docs

# A folder that has the C++ pages keeps them.
[group('docs')]
[doc("Generate the documentation site without the C++ API, in seconds.")]
docs-site: _docs-uv
    uv run --quiet --script scripts/docs-site/build.py --out {{build}}/docs/site

_docs-uv:
    @command -v uv > /dev/null || (echo "The documentation site needs uv: https://docs.astral.sh/uv/" && exit 1)

# The site as it is written now, on a local port. Run `docs` first for the C++ API.
[group('docs')]
[doc("Generate the site without the C++ API and serve it.")]
docs-serve port="8000": docs-site
    @echo "http://localhost:{{port}}/"
    uv run --quiet --no-project python -m http.server {{port}} --directory {{build}}/docs/site

# Fails if a public entity is undocumented, or if a comment is malformed.
#
# AGENTS.md rule 6: a rule the build does not check is documentation. "Public
# headers are documented" is a rule, so this is the half that checks it.
#
# Two Doxygen passes, because one cannot do both jobs: `EXTRACT_ALL` puts the
# whole public surface on the site and, in doing so, silently switches off the
# warning about the parts of it nobody documented.
[group('docs')]
[doc("Check the C++ comments, public API coverage and every page of the site.")]
docs-check: docs-pages-check docs
    #!/usr/bin/env bash
    set -euo pipefail
    log={{build}}/docs/warnings.txt
    if [ -s "$log" ]; then
        echo "$(wc -l < "$log") malformed comment(s) or dangling link(s):"
        cat "$log"
        exit 1
    fi
    cmake --build --preset {{preset}} --target docs-check

# Every class, method, event, enum and type has a text, every link and anchor
# leads somewhere, every Markdown file under docs/ and skills/ has a place in the
# sidebar, and every example of the reference type checks. Rule 6: the hand-made
# module list this replaced once fell nineteen modules behind.
[group('docs')]
[doc("Check the pages of the documentation site and the examples in them.")]
docs-pages-check: _docs-uv (build "scriptcheck")
    #!/usr/bin/env bash
    set -euo pipefail
    python3 scripts/tests/docs_site_test.py
    uv run --quiet --script scripts/docs-site/build.py --check
    examples={{build}}/docs/examples
    rm -rf "$examples"
    uv run --quiet --script scripts/docs-site/build.py --examples "$examples"
    ./{{build}}/tools/scriptcheck "$examples"

# The engine hook page, from docs/hooks.toml.
#
# The toml lists every hook of every family: what it records and where it is
# registered. The page is output.
[group('docs')]
[doc("Write `docs/engine/HOOKS.md` from `docs/hooks.toml`.")]
hooks:
    python3 scripts/checks/hooks-doc.py

# The page against the toml, the toml against the hooks registered in code, and
# the shipped presets against the test family.
[group('docs')]
[doc("Check the hook registry, its page and the presets that ship without test hooks.")]
hooks-check:
    python3 scripts/tests/hooks_doc_test.py
    python3 scripts/checks/hooks-doc.py --check

# Reads built programs, so build `release` first. The release workflow runs the
# same check on every program it packages.
[group('docs')]
[doc("Fail when a built `release` program contains a test hook name.")]
hooks-release-check preset="release":
    python3 scripts/checks/hooks-doc.py --absent-from $(find .cache/build/{{preset}}/ -maxdepth 2 -type f -perm -u+x \( -name client -o -name server -o -name studio -o -name cdn -o -name launcher \))

# Dump the ECS schema as TOML.
#
# Outputs docs/schema.toml and docs/schema-data.toml.
[group('docs')]
[doc("Write `docs/schema.toml` and `docs/schema-data.toml`.")]
schema-dump: (build "schemadump")
    ./{{build}}/tools/schemadump --schema docs/schema.toml --data docs/schema-data.toml
    python3 -c 'import tomllib; [tomllib.load(open(f"docs/{name}.toml", "rb")) for name in ("schema", "schema-data")]'

# Advisory scan for the dispatch smells in docs/CODE_BAD_PRACTICES.md:
# string-comparison chains, integer case labels and QuickJS magic numbers.
# `just smellscan mono.engine/scriptjs --strict` exits 1 on any finding.
[group('docs')]
[doc("Scan C++ for string-comparison chains and unnamed integer dispatch.")]
smellscan *args: (build "smellscan")
    @./{{build}}/tools/smellscan {{args}}

# Places in the C++ that may do the same work in every frame although nothing changed.
#
# Reads text, needs no build, and never fails: each line is a place to look at.
# `just updates ID` measures the same in a running demo, and that one decides.
#
#   just updates-audit mono.engine/render --top 20
#   just updates-audit --since v0.27.0 --rule row-walk
[group('docs')]
[doc("List C++ that may update in every frame without a change.")]
updates-audit *args:
    @python3 scripts/checks/updates-audit.py {{args}}

# The audit against small trees with places that it must find and places that it must not.
[group('check')]
[doc("Check that the updates audit finds what it should and respects a guard.")]
updates-audit-check:
    python3 scripts/tests/updates_audit_test.py

# Which input changed when ccache missed an object it had already stored.
#
# Build twice with `CCACHE_DEBUG=1 CCACHE_DEBUGDIR=<dir>` (clean the target in
# between, change nothing), then `just cachemiss <dir>`. A changed key with no
# real change is a cache-miss bug; the top cause in the report is the one to fix.
[group('build-check')]
[doc("Name the hashed input behind repeated ccache misses.")]
cachemiss *args: (build "cachemiss")
    @./{{build}}/tools/cachemiss {{args}}

# Sources compiled more than once, without building: inside each tree, and
# between every pair of trees, with the flags that keep their ccache keys
# apart. No arguments compares every configured tree under .cache/build.
# `--target NAME` narrows the walk; `--causes N` and `--examples N` the report.
# `--check` lists what repeats inside each tree and fails if anything does,
# which a build of `all` also runs on its own tree.
[group('build-check')]
[doc("Find sources compiled more than once, within or across build trees, without building.")]
build-overlap *args: (build "buildoverlap")
    #!/usr/bin/env bash
    set -euo pipefail
    args=({{args}})
    has_tree=0
    for arg in "${args[@]}"; do
        if [[ "$arg" != --* && -f "$arg/build.ninja" ]]; then has_tree=1; fi
    done
    if [ "$has_tree" = 0 ]; then
        for tree in .cache/build/*/; do
            if [ -f "$tree/build.ninja" ]; then args+=("${tree%/}"); fi
        done
    fi
    ./{{build}}/tools/buildoverlap "${args[@]}"

# How much of the repository is code, comment and blank, as markdown.
#
# `just linecount` walks everything except mono.vendor and the dot-directories;
# `just linecount mono.engine/render --files` narrows it and lists every file.
# Redirect it somewhere to keep it: the tool writes to stdout and nothing else,
# so a report that gets checked in is one somebody decided to check in.
[group('docs')]
[doc("Run the source line-count tool.")]
linecount *args: (build "linecount")
    @./{{build}}/tools/linecount {{args}}

# Benchmarks.

# One command measures the engine: demos, a server alone, a server with a client,
# and every function benchmark, each by its id. It keeps each result under
# `.cache/bench/`, compares builds in turns, and never fails on a slow number.
# `scripts/bench/entries.toml` holds what an id cannot say by being there.
#
#   just bench                            the ids and their last results
#   just bench demo.terrain               one minute of a demo, and all it cost
#   just bench @core --against v0.29.0    this build and a kept one in turns
#   just bench @affected                  the function benchmarks a change reaches
[group('bench')]
[doc("Measure demos, servers and functions by id. Without words it lists them.")]
[positional-arguments]
bench *args:
    @python3 scripts/bench/bench.py "$@"

# What a demo updates in each frame and which of it was for nothing, by an id of
# `just bench`. `just updates --help` says how to hold the camera still.
[group('bench')]
[doc("Run a demo without a window and list what it updated for nothing.")]
[positional-arguments]
updates *args:
    @python3 scripts/bench/updates.py "$@"

# The bars of the CPU and the GPU frame graph that cost the most over any number of demos, by
# their longest reading in each of five seconds. `just bottlenecks --help` says how it reads them.
[group('bench')]
[doc("Dump both frame graphs of demos and list their dearest bars.")]
[positional-arguments]
bottlenecks *args:
    @python3 scripts/bench/bottlenecks.py "$@"

# The tool itself, on made-up programs, and that every entry can be read.
[group('check')]
[doc("Check the benchmark tool and its entries. Needs no GPU.")]
bench-check:
    python3 scripts/tests/bench_test.py
    python3 scripts/bench/bench.py --check

# Builds the device-owning benchmark without running it, then proves the source of
# every compiled resource shader was staged beside that benchmark.
[group('build-check')]
[doc("Confirm benchmark shader staging.")]
check-bench-render-shaders:
    #!/usr/bin/env bash
    set -euo pipefail
    cmake --preset bench > /dev/null
    cmake --build --preset bench --target bench_render
    shopt -s nullglob
    compiled=(.cache/build/bench/shaderstage/resources/*.spv)
    if [ "${#compiled[@]}" -eq 0 ]; then
        echo "FAIL: bench shader check found no compiled resource shaders" >&2
        exit 1
    fi
    for shader in "${compiled[@]}"; do
        test -f ".cache/build/bench/bench/shaders/resources/$(basename "$shader" .spv)" \
            || (echo "FAIL: bench_render did not stage $(basename "$shader")" >&2 && exit 1)
    done
    echo "bench_render stages renderer shaders without opening a device"

# The catch net's rebound and where the ball's energy goes, for each group
# Damping by WindDrag at 15 and 40 studs/s, XPBD and VBD, 60 and 30 ticks
# (docs/engine/CLOTH.md), then the rebound each Bounciness gives: the four
# solver and rate runs side by side, the tables printed and kept beside the
# build as `bounce-sweep.md`.
[group('test')]
[doc("Sweep the catch net's rebound over Damping, WindDrag and Bounciness.")]
cloth-bounce-sweep: (build "test_deform")
    #!/usr/bin/env bash
    set -euo pipefail
    out="{{build}}/bounce-sweep"
    mkdir -p "$out"
    pids=()
    for run in "XPBD 60" "XPBD 30" "VBD 60" "VBD 30"; do
        MONO_BOUNCE_SWEEP="$run" ./{{build}}/tests/test_deform "[bounce-sweep]" > "$out/${run// /-}.log" &
        pids+=($!)
    done
    for pid in "${pids[@]}"; do wait "$pid"; done
    columns="| speed | rebound | R | damping | air | place | ball | net | depth |"
    rule="|---|---|---|---|---|---|---|---|---|---|---|---|---|"
    {
        echo "| solver | ticks | WindDrag | Damping $columns"
        echo "$rule"
        cat "$out"/*.log | grep '^| ' | sort -t'|' -k2,2r -k3,3nr -k6,6n -k4,4n -k5,5g
        echo
        echo "| solver | ticks | WindDrag | Bounciness $columns"
        echo "$rule"
        cat "$out"/*.log | grep '^|b ' | sed 's/^|b /| /' | sort -t'|' -k2,2r -k3,3nr -k6,6n -k5,5g
    } | tee "{{build}}/bounce-sweep.md"

# What every cloth and soft body solver step of ClothBench and Cloth is
# given, every hundredth tick for twenty seconds, as files for the replay below.
# Two builds that simulate alike write the same files, so `cmp` of two captures
# checks whole demos to the bit: bodies' surfaces, layers and pushed parts too.
[group('test')]
[doc("Write the solver steps of both cloth demos for `just bench suite.engine.deform.bench.cloth-replay`.")]
cloth-capture directory=".cache/cloth-steps" ticks="600" every="100":
    #!/usr/bin/env bash
    set -euo pipefail
    cmake --preset bench > /dev/null
    cmake --build --preset bench --target server
    for demo in ClothBench Cloth; do
        rm -f "{{directory}}/$demo/"*.step
        mkdir -p "{{directory}}/$demo"
        ./.cache/build/bench/server/server --game "builtin_demos/$demo/$demo.luau" --ticks {{ticks}} --unpaced --wall-clock 0 \
            --test-cloth-step-capture "{{directory}}/$demo" --test-cloth-step-capture-every {{every}} > "{{directory}}/$demo.log"
        echo "$demo: $(ls "{{directory}}/$demo" | wc -l) steps"
    done

# Hostile destruction content, round after round, checked every tick.
[group('stress')]
[doc("Shoot down rounds of walls with hostile limits and welds, and check every destruction limit holds.")]
physics-destruction-soak:
    cmake --preset release-tests > /dev/null
    cmake --build --preset release-tests --target test_physics
    ./.cache/build/release-tests/tests/test_physics '[destruction-soak]'

# Check the same actual CPU domain probes locally and on native CI runners.
[group('check')]
[doc("Build and verify image/audio heap probes and cold/warm procedural delivery against their full output checks.")]
domain-runtime-verify build_preset="bench":
    #!/usr/bin/env bash
    set -euo pipefail
    cmake --preset {{build_preset}} -DMONO_BUILD_BENCH=ON -DMONO_HEAP_PROFILE=ON > /dev/null
    cmake --build --preset {{build_preset}} --target bench_imagegraph bench_audio bench_unified_tests
    unset MONO_B0_LATENCY
    python3 scripts/checks/verify-domain-benchmarks.py --build-dir .cache/build/{{build_preset}}
