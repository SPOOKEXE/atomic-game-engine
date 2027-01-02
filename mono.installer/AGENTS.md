# installer - module invariants

Program band (no layer), `client` tier. A window that picks components, downloads their archives from a GitHub release, verifies
them, and installs them as `<root>/<component>/<component>` - the staged tree every other program expects.
Configured only under `MONO_BUILD_CLIENT`, because that is where SDL and Dear ImGui are configured.

## It is one file

- It links neither `Engine::render` nor `Engine::ui`. Either one brings the engine's shaders, fonts and
  their unpacked folder with it, and this is the small download somebody makes first.
- `Window` draws through Dear ImGui's own SDL GPU backend (`Vendor::imgui`), and the
  typeface is embedded by `mono.build/EmbedFile.cmake`. Do not read a file from beside the program.
- The architecture graph checks the first rule: `expected_graph.json` lists what this module may link.

## It links none of the programs it installs

No `Mono::client`, `Mono::server`, `Mono::cdn`, `Mono::studio` or `Mono::launcher`, and no `ALLOW_TIER_ESCAPE`.
A component is a file on disk and a row in the manifest; the installer never needs its symbols. If a component
needs something new, change the packager, not this module.

## Nothing is installed unverified

- Every archive is SHA-256 verified before extraction, against the digest in the release's
  `manifest-<platform>.json` or a `.sha256` sidecar. Every platform uploads into one release, so a manifest for
  another platform is refused. A component with no digest is not offered - an unverified download is worse than none.
- Releases before v0.28.0 have one archive of everything for each platform and no manifest. Their components are
  folders in it (`ManifestComponent::Folder`), and the digest is the one GitHub's API gives for the asset.
- Extraction is in-process (miniz for zip, hand-parsed gzip + raw deflate + tar). No system `tar` or `unzip`
  is invoked, so the installer is one binary on every platform. Zip members and tar members are checked for
  absolute paths and `..`; tar link members are refused. A tar member marked as a program becomes one: without that
  nothing installed on Linux or macOS starts.
- A component is unpacked inside the root and renamed into place. The old one stays until then and comes back when
  the exchange fails.
- Install state is `<root>/.atomic-install.json`, written atomically after each component lands, so a
  half-finished install records exactly what is there.

## Downloads

- `Download` follows redirects, because every GitHub release download is one and `engine::net::fetch` follows none.
  `https` never hands over to `http`.
- A file is fetched in 8 MB pieces over several connections. Do not turn that into one request: the client keeps an
  answer in memory and ends it after a fixed time. One connection is not enough either, as GitHub's file servers
  start every one slowly.
- Test a change against the real releases: `ATOMIC_LIVE_GITHUB=1` runs the live test in `test_installer`, and
  `installer --install client --root DIR` is a whole install with no window.

## The headless core carries the decisions

- `Catalogue`, `Releases`, `Download`, `Archives`, `Installer`, `Shortcuts`, `BuildFromSource` and `Commands` draw nothing and are
  covered by `tests/` without a window. Only `InstallerApp.cpp` draws, into the window
  `Window.cpp` opens. Network and child processes are injected (`Asker`, `Downloader`, `TextFetcher`, `CommandRunner`)
  so the flows are tested with fakes, not the network or a compiler.
- A source build ends in `ManifestFromLocalArchives` plus `MakeLocalDownloader`, which feed the ordinary
  `Install` path. A source build is recorded in the state file exactly like a downloaded one - do not grow a
  second install path.
- `engine::parallel::Process` does not search `PATH`. `MakeProcessRunner` does, collects the output in a log, and
  stops the whole tree of processes a build is.

## The UI

- The panel fills the whole window: one borderless window sized to `ImGui::GetIO().DisplaySize`, with an
  `Install` tab and a `Build from Source` tab. A floating card over an empty desktop is not a design.
- It reads the releases when it starts and lists those with something for this platform, newest first. Changing the
  repository or the release clears what was on offer at once: the rows never show one release under another's name.
- Jobs run on one worker thread through `RunJob`. A job captures copies, touches no member, and returns the
  changes to make; they run under `JobMutex`, which a frame holds while it draws. Never fetch, download, build
  or install from the draw loop, and never hold the mutex across any of them. A job checks `Stopping`, which the
  Cancel button and closing the window set.
