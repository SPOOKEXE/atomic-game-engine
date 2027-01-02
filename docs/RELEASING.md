# Releasing

How a version number is chosen, where it is written down, and what happens when
a tag is pushed.

---

## The version number

`v<major>.<minor>.<patch>`, and every published tag has all three parts.
`v0.18` is a branch name, not a release; `v0.18.0` is a release.

| Part | Bumped when |
|---|---|
| **major** | `0` until the engine is something a person can ship a game on. After that, a break in the scripting API, the save format or the network protocol. |
| **minor** | A milestone lands. This is what `ROADMAP.md` counts, and what the working branch is named after. |
| **patch** | A fix, a packaging change or a build repair on top of a released minor. No new milestone work. |

While the major is `0` every release is marked pre-release on GitHub, and there
is no compatibility promise: the `.agame` save format, the wire protocol and the
Luau surface all still move, and a minor bump may break any of them.

Roadmap milestone headings are development labels. `v0.18` in `ROADMAP.md` is a
body of work; `v0.18.0` is the first build cut from it, and `v0.18.1` is the
next one, with no roadmap heading of its own.

---

## Where the version lives

**`VERSION`, in the repository root.** One line, `major.minor.patch`, and the
only place the number is written down. Everything else derives from it:

| Derives | How |
|---|---|
| `project(atomic VERSION ...)` | `CMakeLists.txt` reads `VERSION` before `project()`, and refuses a value that is not `major.minor.patch` |
| `engine::core::Version()` | `MONO_VERSION`, set from `PROJECT_VERSION` on `mono.engine/core/src/Version.cpp` alone |
| `<program> --version` | `Arguments::VersionLine()`, so every program prints the same shape |
| Artifact names | the `version` job in `.github/workflows/build.yml` reads `VERSION` |
| The `VERSION` file inside each archive | `scripts/release/package-stage.sh` writes it |

Editing `VERSION` re-runs the configure (`CMAKE_CONFIGURE_DEPENDS` names it) and
rebuilds one translation unit, so there is no reason to put off bumping it.

Two things do *not* derive and are kept in step by hand:

- The git tag, `vx.y.z`, on the commit carrying the matching `VERSION`.
- `README.md`'s `Current Version:` line. Prose, not a source of truth.

The `version` job compares the tag against `VERSION` and stops the run before
any platform compiles if they differ.

```console
$ client --version
client 0.18.0
```

The program's name comes first because every program shares one version and a
pasted line has to say which one wrote it.

---

## Cutting a release

```sh
# 1. Bump the declared version, and README.md's "Current Version: **v0.18.1**".
echo 0.18.1 > VERSION

# 2. Regenerate the schema files a release attaches, and check the API docs.
just schema-dump
just docs-check

# 3. Check everything from a clean tree: the pull-request gate plus every [slow]
#    case. Install node_modules first: without node_modules/.bin/tsc the build
#    skips the TypeScript example scenes and says so in one STATUS line.
bun install        # or: npm install
just check

# 4. Commit, tag, push. The pre-push hook runs `just preset=ci check-pr`.
git commit -am "v0.18.1"
git tag v0.18.1
git push origin <branch> --follow-tags
```

The tag is what triggers the build. Branch pushes start no workflow, so
`just check` and the pre-push hook are the only verification a release tree
gets before the tag.

To see what the workflow produces without publishing, run `build` from the
Actions tab. A `workflow_dispatch` run builds and uploads artifacts, names them
`<version>+<short sha>`, and never creates a release, except with `replace_release` (below). Its `domain_benchmarks`
input also builds the `bench` preset and runs
`scripts/checks/verify-domain-benchmarks.py`.

**Warm the caches before a tag.** A tag restores caches of the default branch
and no other's, so one that follows a build of another branch compiles
everything again: 31 minutes for v0.27.0, against 9 for a run with caches. Merge
first, then run `gh workflow run build.yml --ref main -f dev_flavour=true`, and
push the tag when it has passed. `dev_flavour` adds the dev builds, which a
manual run leaves out.

**Repair a published release.** With the fix on main and `VERSION` still the number of the
release, build once to test the result and warm the caches, then build again over it:

```sh
gh workflow run build.yml --ref main -f dev_flavour=true
gh workflow run build.yml --ref main -f replace_release=true
```

The second run builds every flavour under the released names and replaces the files. The tag does
not move, so say in the release notes which commit the files are from. A platform that fails to
build keeps the files it had.

---

## What the workflow does

`.github/workflows/build.yml`, three jobs:

1. **`version`** reads `VERSION`, checks it against the tag, decides
   pre-release (`0.*`), and emits the build matrix.
2. **`build`**, one entry per platform and flavour: configure and build
   `client studio server cdn launcher installer` (with `-k 0`, so one run reports every
   file that fails to compile), build `release-tests` and run
   `test_testrunner "[process]"` (shipped flavour only), then
   `scripts/release/package-release.sh` and upload `dist-<platform>-<flavour>`. The shipped
   Linux entry then builds the browser client and packs it with
   `scripts/release/package-browser.sh`. ccache
   and the AccessKit Cargo build are cached between runs with
   `actions/cache`; `scripts/toolchain/build-profile.py` reports cache behaviour and the
   raw logs upload as `build-profile-*`.
3. **`publish`**, tags only: downloads every `dist-*` artifact, adds
   `docs/schema.toml`, `docs/schema-data.toml`, `LICENSE` and
   `THIRD_PARTY_NOTICES.md`, and runs
   `gh release create --generate-notes` (or `gh release upload --clobber` if the
   release already exists).

Demo benchmarks are compared locally, not in CI. `just bench --keep vX.Y.Z` at a
release keeps its programs, and `just bench @core --against vX.Y.Z` later says
what changed since. No check needs it.

---

## What comes out

Two flavours of the same tree, per platform.

**Shipped**, from the `release` preset: `RelWithDebInfo` with line tables,
first-party code at `-O3` (`MONO_OPTIMISE=ON`), asserts off, no heap profiler,
tests off, Tracy compiled in. This is what a player downloads.

**Dev**, from the `dist-dev` preset: the same code at `-O1`
(`MONO_OPTIMISE_LEVEL=1`), asserts on, full debug info, and
`MONO_HEAP_PROFILE=ON`. `-dev` on the end of the file name.

The dev archive exists because the allocator hooks behind `--heap-report` are a
compile-time decision for the whole program: a block allocated without the
profiler header and freed through the tracking `operator delete` would read
somebody else's memory. The shipped build answers `--heap-report` with "this
build has no allocator hooks". `-O1` rather than `-O0` because a build nobody
can play is a build nobody reports from.

### One program is one file

`atomic-<program>-<version>-<platform>`, with `.exe` on Windows, for `client`,
`studio`, `server`, `cdn`, `launcher` and `installer`. Nothing goes beside it: SDL is
linked in, so is the C++ runtime except on macOS, which has one, and what the program
reads is packed inside it.
On Linux and macOS a downloaded file needs `chmod +x` first.

| Inside | How a program reads it |
|---|---|
| Shaders as GLSL, fonts, icon, demo worlds, Studio's plugins, licences, MoltenVK on macOS | unpacked at the first start of a version into `~/Documents/atomic-game-engine/program-files/` |
| Demo assets, in `client`, `studio` and `server` | from the program itself, one file at a time when a world names it |

The machine compiles the shaders when a program first needs them and keeps the
result in `~/Documents/atomic-game-engine/shaders-compiled/`. Delete either folder
at any time: the next start makes it again.

`MONO_SINGLE_FILE` turns this on. The `release`, `profile`, `dist-dev` and
`windows-cross` presets set it. The others leave the files beside the program, where
a changed shader is picked up without a link. `mono.build/Bundle.cmake` does the
packing and `engine::assets::OpenBundle` the reading.

What a program still needs from the machine: a Vulkan driver, and on Linux glibc at
least as new as the one of the build machine.

### The other files

| Platform | Files |
|---|---|
| Every platform | `atomic-<component>-<version>-<platform>.tar.gz` or `.zip` with a `.sha256`, and `manifest-<platform>.json`: what the installer downloads |
| Linux x86_64 | `atomic-<version>-linux-x86_64.tar.gz`, `atomic-<version>-linux-x86_64-dev.tar.gz`, `atomic-client-<version>-linux-x86_64.AppImage`, `atomic-studio-<version>-linux-x86_64.AppImage`, `atomic-launcher-<version>-linux-x86_64.AppImage` |
| Windows x86_64 | `atomic-<version>-windows-x86_64.zip`, `atomic-<version>-windows-x86_64-dev.zip` |
| macOS arm64 | `atomic-<version>-macos-arm64.tar.gz`, `atomic-<version>-macos-arm64-dev.tar.gz` |
| Any platform | `atomic-browser-<version>.zip`: the browser client's page with its demos, and `serve.py`, which serves it on `localhost` |
| Once | `schema.toml`, `schema-data.toml`, `LICENSE`, `THIRD_PARTY_NOTICES.md` |

**The dev flavour is built for a tag, and on request.** It doubles the matrix.
The `version` job emits a shorter matrix on a manual run without `dev_flavour`, because
`jobs.<id>.if` cannot read the `matrix` context.

Each archive holds all six programs, each in a folder of its name, beside `LICENSE`,
`THIRD_PARTY_NOTICES.md`, `README.md` and `VERSION`.

**The launcher finds the others in two places**, with `core::Paths::Sibling`: at
`<root>/client/client` beside its own folder, which is the shape of an archive, and as
a single file download of the same version in its own folder. With neither it greys
out the mode.

`unified_tests` is not shipped. `RUNNING.md` describes it.

### What packaging does

`scripts/release/package-stage.sh` stages one program for every script: it refuses a build
without `MONO_SINGLE_FILE` and a program that holds a test hook, and it strips the
copy.

**Debug information is stripped.** `--strip-debug` (`-S` on macOS; a
PE-aware `x86_64-w64-mingw32-strip` for a cross-built Windows tree), so
`.symtab` survives and a backtrace still names functions. No debug archive is
published: the tag rebuilds the same binary with the same symbols.

**Demo assets are most of a download.** `client`, `studio` and `server` each carry
them, so an archive with all three holds them three times.

### Platform status

Linux is the development platform, and a failure there fails the release.
Windows (`scripts/build-windows.bat`, MSVC on `windows-2022`) and macOS
(`macos-15`, Apple clang) build in the same matrix, and releases carry their
archives. CI compiles and packages them; it does not run a client on either.
`CMakeLists.txt` warns when a client configures on Darwin, and
`docs/DEFERRED.md` D00001 lists what still needs a Mac.

Both are `optional: true` in the matrix, so the `build` job is
`continue-on-error` for them: they upload what they build and do not hold up a
Linux release. Drop `optional: true` when a person has run one and it works.

### Building for Windows from Linux

The `windows-msvc` preset (`mono.build/Toolchain-msvc-wine.cmake`) runs the compiler
of the Windows job under Wine and finds the errors that job would. RUNNING.md has its
two commands. Run it before you start the workflow.

The `windows-cross` preset (`mono.build/Toolchain-mingw64.cmake`) cross-compiles
every program with mingw-w64. It is not the supported path, but it is the
way to find out on Linux whether a change compiles and links for Windows.

```sh
# The native glslc first: the cross build's own shaderc cannot run here, so the
# preset's MONO_GLSLC points at the release preset's glslc.
cmake --preset release
cmake --build --preset release --target glslc_exe

cmake --preset windows-cross
cmake --build --preset windows-cross
scripts/release/package-release.sh .cache/build/windows-cross <version> windows-x86_64 dist
```

Needs `mingw-w64` and `wine`. Wine runs the Windows builds of the build-time
tools `shadercross` and `assetc`; it tests nothing. The toolchain file's header
has the rest. Under wine the bare
`client` draws a demo with its assets and `server` runs a world, each alone in an empty
folder. No cross-built program has run on Windows itself.

### AppImage

`client`, `studio` and `launcher` get one, shipped flavour only (a second
flavour would collide on the name). They add an icon and a menu entry to the bare
file. `server` and `cdn` are flag-driven daemons and get none. `scripts/release/package-release.sh`
calls `scripts/release/package-appimage.sh` on the stripped staged copy, downloading
`appimagetool` unless `APPIMAGETOOL` names one.

No wrapper is needed: each program is one file, and `AppRun` forwards `"$@"`.

**The launcher's image carries the other four.** Each stage goes to
`usr/<program>/`, the same shape as the tarball. That makes it the single-file way
to get everything.

Known limit: the mount is read only. `client --profile-snapshot` writes
`frame-graph-snapshot.txt` beside the binary and fails inside an AppImage; use
the tarball for profiling. The studio is unaffected, because its configuration
root is `~/Documents/atomic-game-engine/studio`.

---

## What the workflow does not do

- **It does not run the test suites.** The `release` preset sets
  `MONO_BUILD_TESTS=OFF`; only the `[process]` isolation case of
  `test_testrunner` runs. The pre-push hook runs `just preset=ci check-pr`,
  which skips `[slow]` cases. `just check` adds them, so it is the gate before
  tagging.
- **It does not build on pull requests or branch pushes.** A cold clone
  compiles shaderc, SDL, Luau, QuickJS and Crypto++ from source.
- **It does not sign or notarise anything.** The macOS archive is unsigned and
  Gatekeeper says so.
