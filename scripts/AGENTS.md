# AGENTS.md - scripts

`just` runs most of these. Each script says at its top what it does and how to call
it, so this file says only where a script goes.

## Which folder

Choose by what the script is for, not by its language or by who wrote it.

| Folder | What goes in it |
|---|---|
| `toolchain/` | Fetching, building and cleaning: pinned tools, the build profile, the Luau version, MSVC under Wine |
| `release/` | Archives and AppImages from a built preset |
| `checks/` | One check of the engine or a program, or of a page written from the code |
| `load/` | Many clients, many servers, bad networks |
| `bench/` | `just bench`. A new benchmark is an entry in `entries.toml`, not a new script |
| `assets/` | Downloading or making content |
| `demos/` | Running, capturing and comparing the built-in demos, with their goldens |
| `devices/` | Programs that feed virtual devices |
| `docs-site/` | The generator of the documentation site |
| `neural-upscaler/` | Training the neural upscaler |
| `tests/` | Tests of the scripts themselves, not of the engine |

**Nothing new goes in `scripts/` itself.** What is there has a reason to stay:

| File | Why |
|---|---|
| `build-windows.bat`, `run-studio.sh`, `run-studio.bat`, `run-studio-virtual.sh` | A person starts them by hand in a fresh clone |
| `flamegraph.py` | The help texts of the server and of loadtest name it |
| `vendor-tree.sh` | The patches in `mono.vendor/patches/` name it, and an edit to a patch extracts and builds that vendor again |

## Adding one

- Look for a script or a recipe that already does the job, and extend that.
- Give a new folder to a job with several scripts of its own, not to one script. Do not
  call it `build`: `.gitignore` leaves out every folder of that name.
- Give it a recipe in the `Justfile` when people or CI run it more than once.
- Start with a comment that says what it does, how to call it, and what it needs.
- Find the repository from the script's own place, never from the current folder:
  `root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)`, or
  `Path(__file__).resolve().parents[2]`.
- Write output below `.cache/` or a temporary folder, never beside the script.
- When it decides something, test that in `tests/` with stand-ins for the programs it
  starts, and run the test from the recipe that checks its kind.
- One-off scripts of a single piece of work stay out of the repository.

## Moving or renaming one

- Find every caller first, with `git grep` for the bare file name. Callers are in the
  `Justfile`, `.github/workflows/`, `.githooks/`, `mono.build/`, `mono.installer/`,
  `docs/`, `skills/` and the other scripts. Windows callers write `scripts\name`, and
  Python callers join the path from pieces.
- Correct how the script finds the repository when its depth changes.
- The installer runs `build-windows.bat`, `toolchain/fetch-moltenvk.sh` and
  `release/package-components.sh` in a clone of any version. Once v0.28.0 is out, a
  move of one of them stops older installers from building newer versions.
