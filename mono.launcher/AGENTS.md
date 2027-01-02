# launcher - module invariants

Program band (no layer), `client` tier. A window that picks a mode, builds a command line and starts the staged program. Configured only
under `MONO_BUILD_CLIENT`, because it links a renderer and Dear ImGui.

## It links none of the programs it starts

No `Mono::client`, `Mono::server`, `Mono::cdn` or `Mono::studio`, and no `ALLOW_TIER_ESCAPE`. Linking them breaks
presets, lets a fault in one take the launcher down, and makes the displayed command line a fiction. If a mode needs
something from a program, add a flag to that program.

## No option tables

- Types, descriptions and settings come from each program's `--describe` (`core::Arguments::Describe`), read at
  startup. A new option must appear here with no change to this module. A copied table goes stale unseen.
- `Catalogue.cpp` names modes, programs and pinned options only. Pinning is a reading order, not a filter: the All
  options tab shows every declared option, pinned ones too.
- A row is a list when `--describe` gives its option `choices` (`core::Arguments::Choices`). The built-in demos arrive
  that way from the client and Studio, so no demo is named here and the launcher does not link `Engine::examples`.
- `Mode::OneOf` names the options that exclude each other. Every place that turns a row on goes through `TurnOn`.
- A pinned name the program does not declare is silently skipped, so the launcher works beside an older staged tree.
- Engine settings are written as `--flag NAME=VALUE`, the source that outranks the config file and the environment.

## Decisions in `Plan.cpp`, drawing in `Interface.cpp`

- A pure function of a `Mode`, a `Description` or a `Form` goes in `Plan.hpp` with a case in `tests/Plan.cpp`. This
  covers which rows show, grouping, search hits, row add and remove, widget kind and argv. `Interface.cpp` keeps only
  what needs a live ImGui style or id stack. Nothing checks this, so it is a convention.
- The count on a tab and the rows under it come from one function, so they cannot disagree.
- A row loop re-reads `Options.size()` every step. `+`, `-` and a multi-folder pick change it during the draw. See
  `DrawRowsOf`.

## ImGui traps

- A Browse button sets `Launcher::BrowseRequested`, and `DrawBrowseDialogs` opens the popup. `ImGui::OpenPopup` hashes
  against the id stack where it is called, so opening it inside a row highlights the button and shows no dialog.
- `SetNextItemOpen(value, ImGuiCond_Always)` with a usually false value makes a header that cannot be opened. Use
  `ForceHeaderState`.

## Programs and children

- `core::Paths::Sibling` finds the programs: `<stage>/<name>/<name>`, or single file downloads of the same version in
  this program's folder. There is no path setting: one would go stale and start the wrong build. Each mode row shows
  its program's version, so a half-rebuilt tree is visible.
- A missing program greys out its mode and gives the path that was looked at (`Descriptions::Failure`). It is normal:
  not every preset stages every program.
- A child inherits this process's streams. `parallel::Capture` is for `--describe` only.
- Stop asks first and kills later, so a server can close its sockets. Closing the launcher stops a supervised child
  first. `HandOver` modes minimise the window and do not exit, because the launcher has to see the child end.

## Not here on purpose

Saved profiles (every program reads `--config PATH`), a log pane, and a downloader or updater.
