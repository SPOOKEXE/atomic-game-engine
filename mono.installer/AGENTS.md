# installer - module invariants

L13, `client` tier. A window that picks components, downloads their archives from a GitHub release, verifies
them, and installs them as `<root>/<component>/<component>` - the staged tree every other program expects.
Configured only under `MONO_BUILD_CLIENT`, because it links a renderer and Dear ImGui.

## It links none of the programs it installs

No `Mono::client`, `Mono::server`, `Mono::cdn`, `Mono::studio` or `Mono::launcher`, and no `ALLOW_TIER_ESCAPE`.
A component is a file on disk and a row in the manifest; the installer never needs its symbols. If a component
needs something new, change the packager, not this module.

## Nothing is installed unverified

- Every archive is SHA-256 verified before extraction, against the digest in the release `manifest.json` or a
  `.sha256` sidecar. A component with no digest is not offered - an unverified download is worse than none.
- Extraction is in-process (miniz for zip, hand-parsed gzip + raw deflate + tar). No system `tar` or `unzip`
  is invoked, so the installer is one binary on every platform. Zip members and tar members are checked for
  absolute paths and `..`; tar link members are refused.
- Install state is `<root>/.atomic-install.json`, written atomically after each component lands, so a
  half-finished install records exactly what is there.

## The headless core carries the decisions

- `Catalogue`, `Releases`, `Archives`, `Installer`, `Shortcuts` and `BuildFromSource` draw nothing and are
  covered by `tests/` without a window. Only `InstallerApp.cpp` draws. Network and child processes are
  injected (`Downloader`, `TextFetcher`, `CommandRunner`) so the flows are tested with fakes, not the network
  or a compiler.
- A source build ends in `ManifestFromLocalArchives` plus `MakeLocalDownloader`, which feed the ordinary
  `Install` path. A source build is recorded in the state file exactly like a downloaded one - do not grow a
  second install path.

## The UI

- The panel fills the whole window: one borderless window sized to `ImGui::GetIO().DisplaySize`, with an
  `Install` tab and a `Build from Source` tab. A floating card over an empty desktop is not a design.
- The version selector lists release tags newest first, with `Latest` first. Changing the repository clears
  the cached tags - a list fetched for one repository must not be offered for another.
- Jobs run on one worker thread behind `Working`. `Draw` only reads the job state under `JobMutex` and
  reports it; never fetch, download, build or install from the draw loop.
