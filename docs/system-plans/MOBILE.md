# Android and iOS plan

**Status: proposed, nothing is built.** Branch: harden, from the plan of v0.26.1 that this file held before. Checked
against `ab85f3c2a` on 2026-12-30.

Sources: `[M]` measured here, `[C]` read in the code, `[W]` read on the web, `[U]` asked for, `[G]` a guess with a probe
under Unknown.

## Goal

A game made in Studio becomes an app for Android and for iPhone `[U]`. A player installs it, plays with their thumbs,
and joins the same servers as desktop players.

| budget (proposed) | limit | scene, size, machine, build | today |
|---|---|---|---|
| frame, middle phone | 16.6 ms, still so after 20 minutes | Island demo, 1600 by 720 drawn, release | never run on a phone |
| frame, oldest phone we accept | 33.3 ms, still so after 20 minutes | the same, 1066 by 480 drawn | the same |
| memory of the app | 1.5 GB | Island demo | not measured |
| first picture, second start | 4 s | Cube demo, middle phone | not measured |
| first download | 150 MB | engine, fonts, shaders and one game | client code is 64 MB and shaders 9.6 MB, both before compression `[M]` |

Real uses: a small studio puts its one game in both stores, a developer tries their game on the phone beside the
keyboard, a phone player joins a friend's desktop server.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | what is the app? | **one game, one app.** Scripts, worlds and assets are in the package, and it joins only that game's servers | an app that opens any game, like Roblox. Apple 2.5.2 forbids downloaded code that changes features, 4.7 names HTML5 and JavaScript only, and 1.2 asks for filtering, reporting and blocking `[W]`. That is a moderation service first and an app second |
| D2 | which first? | **Android.** Its emulator and tools run on this Linux PC. iOS starts when the macOS client has drawn a frame, which nobody has seen yet (`D00001`) `[C]` | both at once: iOS faults and Mac faults arrive mixed |
| D3 | oldest phones? | Android with the Vulkan Profile 2022, which is 86.5 % of Android devices with Vulkan `[W]`, and iOS 15, which is MoltenVK's own floor `[C]` | older Android costs a second renderer |
| D4 | the look on a phone? | raster light with upscaling, no traced light. The game's own picture stays the same on desktop | traced light on phones: S3 can measure it, and I expect it to miss the budget `[G]` |
| D5 | hardware and accounts? | one middle and one old Android phone, one iPhone, a paid Apple developer account, a verified Google developer account | without an iPhone, S6 cannot be finished. CI has a Mac but no phone |
| D6 | when? | S1 and S2 beside the browser client in v0.30, since both need the same split of `main.cpp`. The rest in v0.33 as the roadmap says | all in v0.33: the split is designed twice |

Assumed, say if wrong: Studio, server, launcher and CDN stay on desktop. No purchases, ads, push messages or accounts are
added. Landscape is the default, and a game may ask for portrait. A phone never hosts a server for others.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | platform folders | `mono.build/MonoLibrary.cmake` knows `android` and `ios`, both in the `posix` family | the place for all phone code | only `parallel` has files for them. Missing for both: `LinkedBundle` in `assets`; `DriverShaders`, `Executable` and `UserCache` in `core`; an empty `Accessibility.cpp` in `mono.client`, as `web` has |
| K2 | the GPU driver | `mono.engine/render/src/Renderer.cpp:714` asks SDL for `vulkan` on every system, MoltenVK on Apple | one path, one shader form (SPIR-V) | nothing to add for Metal. Line 693 names a `libMoltenVK.dylib`; on iOS the hint must be unset, because SDL looks for a linked-in MoltenVK only without it `[C]` |
| K3 | Vulkan features SDL asks for | SDL's Vulkan driver, at line 12684 of the pinned release | independent blend and cube arrays 100 %, sample rate shading 99.93 % of Android reports `[W]` | clip distance is asked for by default and only 57 % have it `[W]`. No shader of ours uses it `[M]`, so switch it off. Depth clamp 90.9 %: shadow pipelines use it and need a way without |
| K4 | what our shaders need | 284 staged `.spv` files `[M]` | at most 13 storage buffers, 16 textures, 8 storage images a stage. No 64-bit numbers, no subgroups, no clip distance | 2,248 of 2,251 Android reports have 16 buffers or more, and 2,222 have 8 images or more `[W]`. The profile itself promises only 4 of each, so ask the device at the start |
| K5 | block textures | `DeliveryProfile::Mobile`, and `ChosenContentProfile` in `mono.client/src/ClientContent.cpp:73` already picks it on phones | ASTC at a smaller size. 99.93 % of Android reports have ASTC, 36.7 % have BC `[W]` | cooking for `Mobile` has never been read back on a phone |
| K6 | one frame a call | `Client::Step`; `Client::Run` loops round it | what both systems want | 787 lines of start-up live in `mono.client/app/main.cpp` `[M]`. `browser-client.md` S2 needs the same split |
| K7 | app life events | searched `mono.client`, `mono.engine`, `mono.studio` | nothing listens for background, foreground, low memory or terminate `[C]` | all of it |
| K8 | files | a `MONO_SINGLE_FILE` program carries its files and unpacks the small ones once a version (`mono.engine/assets/src/Bundle.cpp`) | every reader of `Paths::Assets()` goes on using plain files | say where to unpack on Android. An iOS bundle is a normal folder and needs no unpacking |
| K9 | touch | `mono.engine/input/src/Translate.cpp`, `docs/engine/INPUT_ACTIONS.md` | fingers, gestures, and a thumbstick and jump button drawn on a touch screen | nothing known. Never tried with a real finger |
| K10 | typing | the client calls `SDL_StartTextInput` for a focused text box, and `Translate.cpp` keeps composed text | the keyboard comes up, accents and Asian input have a path | the keyboard covers the box: SDL is never told where the box is `[C]` |
| K11 | safe areas | `DisplayInsets` in `mono.engine/gui/include/engine/gui/Layout.hpp` | layout round a notch | only `--device` fills it. The window's real insets are never asked for |
| K12 | scripts | Luau and QuickJS interpreters | run anywhere. A joined client never makes native code | `luau_codegen_supported` says yes on every arm64 chip `[C]`, and iOS refuses made code to normal apps `[G]`, S6 shows it. `MayRunNative` must say no on iOS |
| K13 | child processes | `ConfigureComputeWorkerProgram` in `mono.client/app/main.cpp` | with no worker program, processed compute answers with an error `[C]` | phones configure none. Threads do that work |
| K14 | frame pace | `Options::Uncapped` is true | low delay on a desktop | on a phone it empties the battery: VSync is the default there |
| K15 | build tools | `glslc`, `shadercross` and the asset cooker run during a build | the browser build takes these from the native build already | use the same way for phones. `MONO_ACCESSKIT_RUST_TARGET` stays unused |
| K16 | Mac machines | `.github/workflows/build.yml` runs `macos-15` as optional | compiles for iOS without owning a Mac | store uploads need Xcode 26 `[W]`; `macos-26` has it `[W]` |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | does one frame draw right on Adreno and on Mali? | everything stands on it | S1, Cube and Island on a real phone, picture beside desktop | wrong on one maker: a fix at the one node, named with its driver | open |
| U2 | what does the raster frame cost on a phone? | the budgets | S3, GPU ms for each pass | over twice the budget: S3 becomes a new, shorter frame | open |
| U3 | how long do 284 shaders take to become pipelines on a phone? | first start | S1, time to first picture, cold and warm | over 20 s cold: make only what the first world needs | open |
| U4 | do the seven compute shaders with groups of 256 run? | Vulkan promises 128 | S1, print the device's limit for one group | under 256: those systems use their CPU path, or groups of 128 | open |
| U5 | does the client compile for arm64 Android? | S1's size | S1, first day | the client already compiles for the browser, another C++ library and a 32-bit target, so I expect few errors `[G]` | open |
| U6 | does physics give the same bits on a phone? | prediction and shared worlds | run the determinism suites as an arm64 program over `adb` | differences: the server corrects as today, and shared solo replays are refused | open |
| U7 | does MoltenVK draw our frame at all? | S5 and S6 | S5, on a Mac, before any iPhone | no: SDL's Metal driver, and all seven Vulkan patches in `mono.vendor/patches/sdl` need an answer | open |
| U8 | which Android version is the floor in numbers? | the store page | the profile's own check at the start, on phones we own | Android 12 is my guess for the manifest `[G]` | open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | Android or iOS | client | pause, resume, low memory, terminate | the phone host in `mono.mobile` (new) | in SDL's callback, never at the next poll | the system kills the app |
| join | client | GPU | the window's surface | `render` | pause gives it back, resume takes a new one | no surface: tick nothing, draw nothing |
| join | client | server | a session that was silent while paused | `replication` | resume | resume the session, else rejoin, else say why |
| map | game project | app | worlds, scripts, cooked `Mobile` assets, name, icon, orientation | the export recipe | build | the export fails and names what is missing |
| map | built-in GLSL | SPIR-V in the package | words of the native build | `resources` | build | the build fails |
| join | keyboard | text box | the box's rectangle, the part of the screen covered | `gui` | on focus | the box is moved into view |
| join | device | frame choice | GPU name, limits, memory | `render` | start | under the floor: a page with the missing feature's name |
| link | saved data | next version | settings, game saves | app storage | update | read as on desktop. Cache is separate and may vanish |

Not touched: `ecs`, `physics`, `scene`, wire messages, world format, Studio, server, CDN.

## Model

**Rule:** a phone is one more platform of the same client, and the app is a single-file program with one game in it.

```
Android: Gradle, SDL's Activity  \
                                  mono.mobile (new): start, step, pause, resume, stop
iOS: Xcode bundle, static library /        |
                                   Mono::client, unchanged
                                           |
                    SDL Vulkan -> driver on Android, MoltenVK linked in on iOS
```

New cases: a difference between phones goes into a module's `platform/` folder, or into the capability check. It never
goes into a second client, a second input path or a second renderer.

| rival | why it loses |
|---|---|
| the browser client in a web view | no store advantage, slower CPU and GPU, WebGPU still marked experimental in SDL. It stays the free way to try a game on a phone |
| SDL's Metal driver on iOS | the old plan's choice. The engine draws through patched Vulkan on every system, so Metal would be a second driver with its own faults. Reopen with U7 |
| a separate small mobile renderer | two pictures for each game. Reopen only for one node, with a phone, a driver and a number |

### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| NDK r28 or later | always | an older NDK | Play refuses updates without 16 KB pages from 2027-02-01, and r28 lines up by default `[W]` |
| the Android emulator | life cycle, input, packaging, on this PC | trusting its picture or its speed | it draws with the desktop's GPU |
| MoltenVK as a static library | iOS | a dynamic one | its guide says static for iOS `[W]` |
| SDL's own Java and iOS hosts | always | a fork of them | each SDL update would be merged by hand |

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| world replica | app memory | the server | as on the desktop | server decides |
| textures | GPU, 128 MB on a phone instead of 512 (proposed) | `render` | streaming cap of 2 MB instead of 8 (proposed) | only shown |
| compiled pipelines | cache folder | driver and `KeepShaderPrograms` | 0 in a steady frame | only shown |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| step and GPU calls | SDL's main thread | the display | frame |
| jobs | big cores only, count found at the start | jobs | as today |
| pause | the system's callback | the frame in flight, at most 100 ms | event |

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| frame graph and `GpuFrameGraph` | as today, saved in app storage and pulled by a recipe | ms | frame budgets, U2 |
| start marks | process, device, pipelines, first picture | ms | U3 |
| heat and battery | the system's own calls, once a second | state, % | "still so after 20 minutes" |
| app memory | the system's own count, once a second | MB | memory budget |

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| start-up in `mono.client/app/main.cpp` | modernise: start, step, pause, resume, stop, shared with the browser | desktop runs and `just client-exit` pass as before | S1 |
| SDL's clip distance request | delete, on every system | render suites pass | S1 |
| the clear-colour prototype of the old plan | delete | the client draws in S1 itself, and a cleared screen proves little that Cube does not | none |
| "Android, IOS" under Multi-Platform in `README.md` | wrong today. True after S7; until then it should say "planned" | your word is needed to edit that file | S1 |

## Slices

Each slice leaves `dev`, `server` and `ci` building.

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| S1 | the client compiles for Android and draws. Presets for arm64 and for the emulator, K1, K3, the split of `main.cpp`, Gradle package | P1: a clean checkout gives an APK. P2: Cube and Island draw on one real phone, 0 Vulkan validation errors. P3: U3, U4 and U5 have answers | `just android` (new), `just android-run` (new) | 80 MB APK | U1 fails on both phones for a reason inside the driver |
| S2 | it behaves like an app. Pause, resume, rotate, low memory, terminate, safe areas, keyboard, VSync | P4: 100 rounds of pause, resume and rotate with 0 crashes and under 10 MB growth. P5: 0 ticks and 0 frames while paused. P6: the focused box is above the keyboard, and Japanese text can be composed | `just android-lifecycle` (new) | pause in 100 ms | none |
| S3 | the phone frame: picked by capability, drawn at a lower size and upscaled, phone texture limits, fewer shadows | P7: the two frame budgets hold for 20 minutes on two phones. P8: every pass that is off is named in the log | `just android-bench` (new) | the budgets | U2 says over 2 times the budget after the passes are cut |
| S4 | one game becomes an app: name, icon, orientation, worlds, scripts, `Mobile` assets, saves, joining over mobile data | P9: Arena and Rally exported, each played by thumb from start to end. P10: a phone and a desktop on one server for 30 minutes with Wi-Fi switched to mobile data once. P11: works on a network with IPv6 only | `just app-export` (new) | 150 MB | none |
| S5 | Apple ground work. The macOS client draws, closing `D00001`. The same sources compile for iOS in CI | P12: Island on a Mac, picture beside Linux. P13: CI makes an unsigned iOS app | the `macos-arm64` job, `just ios` (new) | 30 minutes of CI | U7 fails: ask before a Metal driver |
| S6 | iPhone: static MoltenVK, no native Luau, Xcode bundle, then all of S2, S3 and S4 again | P14: P4 to P11 on an iPhone | `just ios-run` (new) | the budgets | none |
| S7 | stores: signed app bundle and archive, crash symbols kept, privacy forms, CI for both, a guide | P15: both stores' automatic checks accept an upload to the test track. P16: a forced crash reads back as function names | `just android-release` (new), `just ios-release` (new) | 20 more minutes of CI | none |
| S8 | three rounds against the budgets, then prune this file | every budget is met, or its row has the number and why | `just android-bench` (new) | the budgets | a round gains under 5 % |

Rules for S2, kept from the old plan. Held keys and fingers are let go on pause. Resume treats size, insets, orientation,
sound output and surface as changed, and never reloads the world. Low memory frees caches, never saves. Shutdown happens
once, also after a start that failed half way.

Settings of S4: orientation is landscape, portrait or both, and anything else is refused at export. The package name must
be valid for both stores. The version comes from the project.

The walk for S4 and later: tap the icon, see the game, play with thumbs, take a phone call, come back to the same place,
lose the network, read why, join again.

Store facts to check again at S7, since they move: new apps must target Android 16 (API 36) `[W]`, apps from outside Play
need a verified developer, in four countries since September 2026 and wider in 2027 `[W]`, and Play's base module limit is
500 MB `[W]`.

## Not doing

- An app that opens any game (D1), purchases, ads, push messages, accounts.
- Studio, server or CDN on a phone, consoles, Android TV, 32-bit phones, OpenGL ES.
- Downloading new scripts into an iOS app. New scripts mean a new version there.

## Changed from the note

| old plan | now | why |
|---|---|---|
| Metal through SDL on iOS | MoltenVK | the engine draws through Vulkan on every system (K2) |
| first a cleared screen without engine shaders, then one triangle, then passes one by one | the real client from S1 | the browser port shows that the client moves over as it is, and K4 says the shaders fit |
| a new source for packaged files, and a check of each reader | unpack once, plain files after that | single-file programs brought this on 2026-12-29 (K8) |
| touch contacts and composition to be written | done, needs a real device | K9, K10 |
| "audit every pass" for GPU features | done for the 284 shaders | K3, K4 |
| Android and iOS side by side | Android, then Mac, then iPhone | D2 |
| nothing on store rules for downloaded scripts | D1 | it decides what the product is |

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| none yet | | | |

## How the numbers were made

K4: `spirv-dis` on each `.spv` under the dev build's `shaderstage`, counting capabilities and variables by storage class,
on 2026-12-30. Report shares are counts of uploaded reports, not of phones in use.

## Web sources

- [Android feature share](https://vulkan.gpuinfo.org/listfeaturescore10.php?platform=android), [storage buffers](https://vulkan.gpuinfo.org/displaydevicelimit.php?name=maxPerStageDescriptorStorageBuffers&platform=android), [storage images](https://vulkan.gpuinfo.org/displaydevicelimit.php?name=maxPerStageDescriptorStorageImages&platform=android)
- [Android Vulkan Profiles](https://developer.android.com/ndk/guides/graphics/android-baseline-profile)
- [16 KB pages](https://developer.android.com/guide/practices/page-sizes), [target API level](https://support.google.com/googleplay/android-developer/answer/11926878), [Play size limits](https://support.google.com/googleplay/android-developer/answer/9859372)
- [Developer verification on Android](https://android-developers.googleblog.com/2026/03/android-developer-verification-rolling-out-to-all-developers.html)
- [App Review Guidelines](https://developer.apple.com/app-store/review/guidelines/), [Apple's SDK floor](https://developer.apple.com/news/upcoming-requirements/)
- [macOS 26 runners](https://github.blog/changelog/2026-02-26-macos-26-is-now-generally-available-for-github-hosted-runners/)
- [SDL on Android](https://wiki.libsdl.org/SDL3/README-android), [SDL on iOS](https://wiki.libsdl.org/SDL3/README-ios)
