# Third-party notices

Each third-party dependency, build-time download, shipped asset and ported piece
of code the engine uses, with its licence, pinned version, and whether it
reaches a shipped binary. Every release archive has a copy of this file, a release
publishes it beside the bare programs, and a program with files inside carries it too.

The engine is licensed under the Atomic Game Engine License, Version 1.0
(see `LICENSE`). Every entry below is under its own licence, and all of
them are permissive and compatible with that license. **Nothing here is
copyleft beyond the engine license's own scope**, and that is a condition
of adding a dependency (`mono.vendor/AGENTS.md`). The full licence texts ship with each
submodule; `mono.vendor/THIRD_PARTY_NOTICES.md` reproduces the notices.

Versions are the pinned submodule commit as `git describe --tags` reports it,
or the short commit where upstream has no tag at that commit.

---

## Submodules in `mono.vendor/`

| Library | Version | Licence | Used for | In a shipped game |
|---|---|---|---|---|
| [SDL3](https://github.com/libsdl-org/SDL) | `release-3.4.16` | Zlib | window, input, GPU abstraction; built from a patched copy (see below) | statically linked into client, Studio, launcher and installer |
| [MoltenVK](https://github.com/KhronosGroup/MoltenVK) | `v1.4.2` | Apache-2.0 | Vulkan portability over Metal | inside the Apple client, Studio and launcher |
| [glm](https://github.com/g-truc/glm) | `6f14f47` | MIT or Happy Bunny | the maths under `core/types` | yes |
| [spdlog](https://github.com/gabime/spdlog) | `v1.17.0` | MIT (bundled fmt is MIT) | logging behind `core::Log` | yes |
| [Tracy](https://github.com/wolfpld/tracy) | `v0.14.1` | BSD-3-Clause | the engine profiler; patched copy on Linux | yes, on demand only |
| [Catch2](https://github.com/catchorg/Catch2) | `v3.16.0` | BSL-1.0 | the test framework | no, tests only |
| [shaderc](https://github.com/google/shaderc) | `v2026.4-2-ga8abeb0` | Apache-2.0 | `glslc` at build time, `libshaderc` at runtime | client, Studio and launcher |
| [SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross) | `vulkan-sdk-1.4.357.0` | Apache-2.0 | SPIR-V to MSL: `mono.tools/shadercross` at build time, `Engine::msl` at runtime | client, if `nm` finds it (below) |
| [Dear ImGui](https://github.com/ocornut/imgui) | `v1.92.9b-docking-106-g3bae66c` | MIT | Studio UI, the client debug panel (`Engine::ui`); built from a patched copy | client and Studio |
| [asio](https://github.com/chriskohlhoff/asio) | `asio-1-38-2` | BSL-1.0 | sockets under `net` | yes, where `net` is linked |
| [Crypto++](https://github.com/weidai11/cryptopp) | `7824259` | BSL-1.0 (files public domain) | X25519, HKDF-SHA256, ChaCha20-Poly1305, HMAC-SHA256 in `net`; Ed25519 and HMAC in `assets`; CRC in `imagecodec`; deterministic hashing | yes |
| [cryptopp-cmake](https://github.com/abdes/cryptopp-cmake) | `bc994d9` | BSD-3-Clause | the CMake build for Crypto++ | no, build system only |
| [BLAKE3](https://github.com/BLAKE3-team/BLAKE3) | `1.8.7-2-g6aab490` | CC0-1.0, or Apache-2.0, or Apache-2.0 with LLVM exception | content hash under `assets` | yes |
| [Zstandard](https://github.com/facebook/zstd) | `v1.5.7` | **BSD-3-Clause** (dual-licensed; we do not take GPLv2) | content-delivery compression | yes |
| [miniz](https://github.com/richgel999/miniz) | `3.1.2` | MIT | ZIP project-package reading and deterministic writing; DEFLATE of PNG in `imagecodec` | client, server and Studio through `Engine::game` and `Engine::imagecodec` |
| [doxygen-awesome-css](https://github.com/jothepro/doxygen-awesome-css) | `v2.5.0` | MIT | the API reference stylesheet | no, `just docs` only |
| [Luau](https://github.com/luau-lang/luau) | `0.740` | MIT (and MIT for the Lua 5.1 it forks) | Luau VM and compiler; analysis behind `mono.tools/scriptcheck` | yes, where the Luau runtime is linked |
| [luau-lsp](https://github.com/JohnnyMorganz/luau-lsp) | `1.70.1` | MIT | the editor's Luau language server; built from a patched copy | no, `just luau-lsp` builds it separately |
| [nlohmann/json](https://github.com/nlohmann/json) | `v3.12.0` | MIT | MCP control messages, glTF import, launcher, cdn, discord and tool JSON | client, server, Studio, cdn, launcher |
| [roblox-files](https://github.com/SPOOKEXE/roblox-files) | `v0.1.0-14-gfa8b043` | MIT | Roblox place and model containers for offline import (`Engine::bake`) | no, Studio and content tooling only |
| [toml++](https://github.com/marzer/tomlplusplus) | `1e8829b` | MIT | the Rojo sync's `*.toml` row | Studio only |
| [QuickJS-ng](https://github.com/quickjs-ng/quickjs) | `v0.17.0` | MIT | the JavaScript/TypeScript script VM | yes, where the JavaScript runtime is linked |
| [minimp3](https://github.com/lieff/minimp3) | `ea99364` | CC0-1.0 | MP3 decoding in `Engine::audiocodec` | client, Studio and server, through `Engine::audio` and `Engine::game` |
| [pl_mpeg](https://github.com/phoboslab/pl_mpeg) | `c871f2b` | MIT | MPEG-1 picture decoding in `Engine::videocodec` | client and Studio |
| [ngtcp2](https://github.com/ngtcp2/ngtcp2) | `v1.25.0-102-g4822893` | MIT | QUIC transport under `engine::net::quic` | yes, where `net` is linked |
| [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) | `v4.1.2` | **Apache-2.0** (dual-licensed; we do not take GPL-2.0-or-later) | TLS 1.2 and 1.3 client and certificate checks for scripts' `https://` and `wss://` in `net`; nested TF-PSA-Crypto `v1.1.2` | yes, where `net` is linked and dead-stripping keeps it |
| [SQLiteCpp](https://github.com/SRombauts/SQLiteCpp) | `3.4.0` | MIT; bundled SQLite is public domain | durable DataStore files; only the bundled SQLite amalgamation is compiled | server and Studio |
| [FreeType](https://github.com/freetype/freetype) | `VER-2-13-3` | FreeType License | TrueType and OpenType table access for GUI shaping | yes, where `Engine::gui` is linked |
| [HarfBuzz](https://github.com/harfbuzz/harfbuzz) | `11.5.1` | MIT ("Old MIT") | OpenType shaping for GUI text | as above |
| [utf8proc](https://github.com/JuliaStrings/utf8proc) | `03cb134` | MIT, plus the Unicode data licence for its tables | UTF-8 validation and grapheme segmentation | as above |
| [SheenBidi](https://github.com/Tehreer/SheenBidi) | `9c048a3` | Apache-2.0 | Unicode bidirectional resolution | as above |
| [libunibreak](https://github.com/adah1972/libunibreak) | `libunibreak_8_0` | Zlib | Unicode line-break opportunities | as above |
| [AccessKit C](https://github.com/AccessKit/accesskit-c) | `0.23.0` | MIT or Apache-2.0 | native assistive-technology adapters, built with Cargo | client and Studio |

---

## Fetched at configure or build time

Not in the repository; fetched from the network by a build step.

| Source | Licence | Fetched by | In a shipped game |
|---|---|---|---|
| shaderc `DEPS`: glslang, SPIRV-Tools, SPIRV-Headers | BSD-3-Clause / Apache-2.0 (glslang carries several licences in one file), Apache-2.0, MIT-style Khronos | `mono.vendor/shaderc/utils/git-sync-deps` (`just setup`, CI) into `mono.vendor/shaderc/third_party/` | with shaderc |
| shaderc `DEPS`: abseil-cpp, effcee, googletest, re2 | Apache-2.0, Apache-2.0, BSD-3-Clause, BSD-3-Clause | same | no; shaderc tests are off (`SHADERC_SKIP_TESTS`) |
| AccessKit's Rust crates (`mono.vendor/accesskit-c/Cargo.lock`) | mostly MIT or Apache-2.0; the crate licences are in Cargo's registry | `cargo` from `mono.build/MonoVendor.cmake` | statically linked into client and Studio |
| [naga](https://github.com/gfx-rs/wgpu) `31.0.1` and its crates (`mono.browserclient/wgsl/Cargo.lock`) | MIT or Apache-2.0; its crates also Zlib, BSD-2-Clause and Unicode-3.0 | `cargo` from `mono.browserclient/CMakeLists.txt` | the browser client only, as `wgsl.wasm` |
| [Emscripten](https://github.com/emscripten-core/emscripten) `7.0.5`, with the musl, libc++ and Dawn's `emdawnwebgpu` it brings | MIT or University of Illinois/NCSA; musl MIT, libc++ Apache-2.0 with LLVM exception, `emdawnwebgpu` BSD-3-Clause | `scripts/toolchain/browser-setup.sh` | the browser client only: its C++ runtime and the JavaScript that loads it |
| SDL at `280c04af1645`, for its WebGPU driver, built from a patched copy | Zlib | `scripts/toolchain/browser-setup.sh` | the browser client only |
| [Corrosion](https://github.com/corrosion-rs/corrosion) `v0.6.1` | MIT | `FetchContent` in `mono.vendor/accesskit-c/CMakeLists.txt`, only if that file is used directly | no; the engine build drives Cargo itself |
| [sentry-native](https://github.com/getsentry/sentry-native) `0.11.0` | MIT | `FetchContent` in luau-lsp when `LSP_BUILD_WITH_SENTRY=ON` | no; off by default and `just luau-lsp` does not enable it |
| [appimagetool](https://github.com/AppImage/appimagetool) `continuous` | MIT | `scripts/release/package-release.sh` on Linux unless `APPIMAGETOOL` is set | the AppImage runtime it embeds is in each `.AppImage` |
| [TypeScript](https://github.com/microsoft/TypeScript) `7.0.2` | Apache-2.0 | `package.json` `devDependencies`, via `bun install` or `npm install` | no; it compiles the TypeScript example scenes and runs `just typecheck` |

---

## Local patches to third-party code

A vendor is patched when `mono.vendor/patches/<name>/` holds a `.patch`. The
submodule is never written to: the pinned commit is `git archive`d into
`.cache/vendor/`, patched there, and the build uses the copy. Each patch file
opens with why it exists and when it stops applying.

| Patch | Vendor | What it does | Applied by |
|---|---|---|---|
| `sdl/vulkan-compute-samplers.patch` | SDL | Widens the sampler barrier stage mask to `ALL_COMMANDS` so compute-shader sampler reads are inside the dependency | `mono.build/MonoSdlQueues.cmake`, every client build |
| `sdl/vulkan-texture-cancellation.patch` | SDL | When a command buffer is cancelled, re-records the `UNDEFINED`-to-default layout transitions of freshly cycled texture backings, so they are not left `UNDEFINED` | same |
| `sdl/vulkan-defrag-off.patch` | SDL | Turns Vulkan defragmentation off unless `SDL_GPU_VULKAN_DEFRAGMENT` asks for it, because it corrupts live textures | same |
| `sdl/vulkan-fence-release.patch` | SDL | A fence released before its command completed stays with that command, so the pool does not hand it to the next submission, which would then seem complete too early | same |
| `sdl/vulkan-sampled-swizzle.patch` | SDL | A texture create property says which stored component each sampled channel reads, so an image with repeated channels stores them once | same |
| `sdl/wayland-framebuffer.patch` | SDL | Gives the Wayland driver a shared-memory window framebuffer, so `SDL_GetWindowSurface` works without `SDL_Renderer` and Studio's startup window can open | same |
| `sdl/vulkan-refusals.patch` | SDL | Gives finished command buffers and their fences back at a steady rate, takes a fence over when the driver refuses a new one, and rebuilds the swapchain after a refused submission or rebuild | same |
| `sdl/vulkan-queues.patch` | SDL | Project-private compute and transfer queue submissions on the same `VkDevice` (`ATOMIC_GPU_QUEUE_EXTENSION`, header `mono.build/private/AtomicGpuQueues.h`). Not for upstream | same, when `MONO_SDL_VULKAN_QUEUES=ON` (the default) |
| `tracy/defer-linux-kernel-symbols.patch` | Tracy | Defers the `/proc/kallsyms` scan from startup until a profiler connects | `scripts/vendor-tree.sh tracy` from `MonoVendor.cmake`, Linux with `MONO_TRACY` only |
| `tracy/rpmalloc-no-transparent-huge-pages.patch` | Tracy | `MADV_NOHUGEPAGE` on rpmalloc's queue regions, so an idle process does not keep about 8 MiB resident under `transparent_hugepage=always` | same |
| `imgui/before-input-callback.patch` | Dear ImGui | Adds an opt-in callback before text input is processed, reporting caret and selection, so Studio's script editor can own undo history | `mono.build/PreparePatchedImgui.cmake` into `.cache/vendor/imgui/objects/<key>`, client tier. `just patched-imgui-check` (`scripts/tests/patched_imgui_test.py`) tests the cache publication |
| `imgui/webgpu-shaders.patch` | Dear ImGui | Gives the SDL GPU backend WGSL shaders, so the debug panel draws in a browser | `mono.build/PreparePatchedImgui.cmake`, browser build only |
| `luau-lsp/dotted-enum-types.patch` | luau-lsp | Registers dotted type prefixes so `local face: Enum.NormalId` resolves in the editor, matching `mono.tools/scriptcheck` | `just luau-lsp` via `scripts/vendor-tree.sh luau-lsp` |
| `luau-lsp/definitions-string-require.patch` | luau-lsp | Keeps string `require` typed when the definitions file declares `require`, matching `mono.tools/scriptcheck` | same |
| `luau-lsp/call-hierarchy-function-name-copy.patch` | luau-lsp | Copies a named `FunctionName` instead of moving a temporary, so GCC 13 builds with upstream `-Wall -Werror` | same |
| `luau-lsp/codegen-null-logger-guards.patch` | luau-lsp (its bundled Luau) | Guards Luau CodeGen lowering output on a non-null logger, silencing GCC 13 `-Wnonnull` without disabling warnings | same |

Patched SDL, Tracy and ImGui ship inside the client-tier binaries; MIT, Zlib and
BSD-3-Clause all permit modification. The luau-lsp build is local and never
redistributed.

Build-configuration choices that are not source patches (options forced in
`mono.build/MonoVendor.cmake`) are listed under each library below.

---

## What actually ships

- **Catch2 is test-only.** No test framework is in a client or server binary.
- **shaderc is two halves.** `glslc` compiles built-in shaders during the build, as a
  check, and goes nowhere near a binary. `libshaderc` is inside every program that
  draws: programs carry their shaders as GLSL and `engine::render::ShaderCompiler`
  compiles them on the player's machine.
- **SPIRV-Cross is the build-time MSL cross-check.** The renderer feeds SPIR-V
  to Vulkan or MoltenVK; `mono.tools/shadercross` still translates built-in
  shaders during the build so an unsupported Metal construct fails early.
  Whether `Engine::msl`'s objects survive dead-stripping is a question for `nm`
  against a release build. Only the parser, GLSL and MSL emitters are built;
  HLSL, C++, reflection, C API and CLI are off in `MonoVendor.cmake`.
- **SDL3, MoltenVK, shaderc, SPIRV-Cross, Dear ImGui and AccessKit are
  client-tier.** The `server` preset does not configure them.
- **Tracy is compiled in but on demand.** It collects nothing until a profiler
  attaches, listens on localhost only, and does not broadcast.
- **Crypto++ ships in client and server.** `net`, `assets` and `bake` all pull
  archive members, so there is no tier split. BSL-1.0 exempts object code from
  attribution; a source distribution owes `License.txt` whole.
  `cryptopp-cmake` produces no object code and is listed because the rule is
  one entry per submodule.
- **BLAKE3 can be taken under CC0.** Only `mono.vendor/blake3/c/` is built; the
  Rust crate is not compiled. It ships wherever `assets` is linked, which is
  every program.
- **ngtcp2 is transport only.** Its crypto is a callback table filled in from
  `net/quic/Crypto.hpp` over Crypto++, so QUIC links no TLS library.
  `ENABLE_LIB_ONLY` is forced on: upstream's OpenSSL, GnuTLS, wolfSSL,
  picotls and BoringSSL helpers and its examples are never configured.
- **Mbed TLS is taken under Apache-2.0**, with its nested TF-PSA-Crypto. Only
  the library sources are built, listed in `MonoVendor.cmake`, with the
  configuration in `mono.build/mbedtls/`: no programs, no tests, and neither
  `everest` nor `p256-m`, which carry other notices. The patch in
  `mono.vendor/patches/mbedtls/` adds two files upstream generates.
- **Zstandard is taken under BSD-3-Clause.** Upstream ships `LICENSE`
  (BSD-3-Clause) and `COPYING` (GPLv2); the GPLv2 option would be
  incompatible with shipping inside a game binary. Only the library is built
  (`ZSTD_BUILD_PROGRAMS` and `ZSTD_BUILD_TESTS` off), and legacy 0.x frame
  support is off.
- **utf8proc carries two notices.** Its MIT code and the Unicode data licence
  for the tables it compiles in; both are in its `LICENSE.md`.
- **AccessKit pulls a Rust dependency tree.** The static library Cargo builds
  contains every crate in `Cargo.lock` for the target platform; their licences
  are MIT, Apache-2.0 or both, and `cargo` records each in the registry copy.
  `LICENSE.chromium` in the submodule covers code AccessKit derives from
  Chromium.
- **doxygen-awesome-css is a stylesheet.** `just docs` copies it beside the
  generated HTML; it is never compiled, linked or staged.
- **luau-lsp is not part of the build.** It brings its own
  Luau and declares the same targets ours does, so `just luau-lsp` builds it in
  `.cache/build/luau-lsp`; `.gitmodules` has the reasoning.

---

## Fonts

`mono.vendor/fonts/` holds four unmodified variable `.ttf` files, each with the
OFL text upstream ships beside it, which is the whole obligation OFL 1.1 places
on a binary distribution. They are files rather than submodules because each
upstream repository is tens of megabytes of sources to obtain one font. Being
unmodified, the OFL reserved-name clause is not engaged. They are used at their
default (regular) instance.

| Font | Licence | Used for | In a shipped game |
|---|---|---|---|
| [Inter](https://github.com/rsms/inter) | SIL OFL 1.1 | interface text in the editor and game UI | staged beside programs linking `engine::ui` or `engine::render` |
| [JetBrains Mono](https://github.com/JetBrains/JetBrainsMono) | SIL OFL 1.1 | the script editor's monospace face | as above |
| [Roboto](https://github.com/googlefonts/roboto-classic) | SIL OFL 1.1 | the display face | as above |
| [Noto Sans](https://github.com/notofonts/latin-greek-cyrillic) | SIL OFL 1.1 | fallback coverage, loaded as a separate face | as above |
| [Noto Sans Symbols and Symbols 2](https://github.com/notofonts/symbols) | SIL OFL 1.1 | symbols and dingbats in game text | as above |

---

## Art and audio

**`mono.engine/render/src/resources/DefaultTexture.inl` is content compiled in.** One
channel of ambientCG's *Plastic 013 A* colour map, box-filtered from 1024 to 64
and lifted so its brightest texel is white, as a C array. It is what every part
with no material draws as. **CC0-1.0**; recorded because provenance of a shipped
asset is recorded whether or not a licence requires it.

`scripts/assets/fetch-materials.py` downloads material sets into `.cache/`, never into
the repository:

| Source | Licence | What comes from it |
|---|---|---|
| [ambientCG](https://ambientcg.com/) | CC0-1.0 | PBR material sets, and the compiled-in default above |
| [Poly Haven](https://polyhaven.com/) | CC0-1.0 | PBR material sets |
| [cgbookcase](https://www.cgbookcase.com/) | CC0-1.0 | PBR material sets |

The `BlockValley` demo wears three resource packs that a person downloads by the
commands in `docs/engine/TEXTURE_PACKS.md`. They are not in the repository or in a
release:

| Source | Licence | What comes from it |
|---|---|---|
| [Mosque v0.7](https://github.com/Null-MC/Mosque) | CC0-1.0 | Stone, brick, tile and glass blocks with LabPBR maps |
| [Chronos v11](https://github.com/Null-MC/Chronos-RP) | CC0-1.0 | Copper blocks with LabPBR maps |
| [Material Test v0.2](https://github.com/Null-MC/Material-Test) | CC0-1.0 | Metal test blocks with LabPBR maps |

`builtin_demos/*/assets/` is baked into `assets/demoassets/` of every release archive:

| Files | Licence | Where they come from |
|---|---|---|
| `builtin_demos/shared/assets/audio/storm/*.wav` | MIT | The project author's own recordings |
| `builtin_demos/Concert/assets/audio/*`, `assets/image/fire/*` | MIT | Computed by the scripts in `builtin_demos/Concert/source`. The voices of the song are spoken by [Kokoro-82M](https://huggingface.co/hexgrad/Kokoro-82M) (Apache-2.0), which is not shipped |
| `builtin_demos/Concert/assets/mesh/people/*`, `assets/image/people/*` | CC0-1.0 | Bodies, clothes, hair and skins of MakeHuman and MPFB, fitted by `builtin_demos/Concert/source/people`. The packs are listed in the demo's README |
| `builtin_demos/Reef/assets/audio/*.wav` | MIT | Computed by `builtin_demos/Reef/source/sound.py`. Nothing in them was recorded |
| `builtin_demos/Assets/assets/video/test-card.mpg` | Not recorded | The picture is ffmpeg's `testsrc2` test pattern. Nobody wrote down how the clip and its sound were made |
| `builtin_demos/Particles/assets/image/fox_jump.png`, `fox_backflip.png` | May be given away, says the project's owner | Cut from two clips the owner supplied, `source/fox_jump.gif` and `source/fox_backflip.gif`. Who made the clips is not recorded |

Record the origin of `test-card.mpg` before the next release, or replace it.

**`builtin_demos/Rally/assets/audio/*.wav`** (60 files) ship with the Rally demo's assets.
`scripts/assets/make-rally-audio.py` makes them out of numbers, with nothing recorded
or downloaded, so they are the project's own work under the repository's
licence.

`assets/icon.png`, `assets/small-icon.png` and `assets/small-icon.ico` are the
project's own icons (the AppImage icon comes from `small-icon.png`), under the
repository's licence.

---

## Ported code

**The simplex kernels, analytical-derivative algebra and Worley cell search in
`builtin_demos/shared/libraries/TerrainCore/Noise.luau` were
ported from [Atlas](https://github.com/shmeatley/atlas) (MIT)**, a procedural
generation toolkit for Roblox. The file names it at the top and says which
parts.

| Source | Licence | What came from it | In a shipped game |
|---|---|---|---|
| [Atlas](https://github.com/shmeatley/atlas) | MIT | simplex, Worley and derivative kernels in the `TerrainCore` example library | only if a game ships that example |

Only the maths was kept: Atlas's samplers depend on Roblox types. Its shuffled
256-entry permutation table was deliberately not ported, because it repeats the
field every 256 units; the kernels use `Noise.luau`'s arithmetic hash instead,
and a test asserts the difference.

**The `fsr1` and `fsr2` upscaling methods are AMD's FidelityFX Super Resolution
shaders**, from [FidelityFX-FSR2](https://github.com/GPUOpen-Effects/FidelityFX-FSR2)
2.2.1 (commit `1680d1e`), which carries FSR 1 as well. Copyright (c) 2022-2023
Advanced Micro Devices, Inc., MIT; each file keeps its own notice.

| Source | Licence | What came from it | In a shipped game |
|---|---|---|---|
| FSR 1 and FSR 2.2.1 | MIT | the 16 headers in `mono.engine/resources/shaders/fidelityfx/` | yes, as source in the shaders a program carries |

The headers are upstream's bytes but for one line: `ffx_fsr1.h` declared the
result of a comparison (`zro`) as `FfxUInt32`, which GLSL refuses, and it is
`FfxBoolean` here. `fsr2-callbacks.glsl` and the `fsr2-*.comp` and
`upscale-easu.frag` passes that call them are the engine's own. They keep the
reconstructed depth in a buffer, because SDL_GPU has no atomic images, and work
out brightness and exposure in passes of their own. AMD's later FSR kits ship
signed Windows libraries, and Intel XeSS is a closed library for Windows, so neither
is here.

**NVIDIA DLSS is not here either.** A build configured with `MONO_DLSS_SDK` links a copy
of NVIDIA's SDK that whoever builds it has fetched, under
[NVIDIA's own licence](https://developer.download.nvidia.com/gameworks/NVIDIA-RTX-SDKs-License-23Jan2023.pdf), which is
no open source licence. A release of such a build has duties of its own; see
[RENDERING_PRESETS.md](engine/RENDERING_PRESETS.md#dlss).

---

## If you add one

1. Check the licence is compatible with the Atomic Game Engine License, Version 1.0 **before** anything else.
2. Add it as a submodule under `mono.vendor/`, pinned to a release branch or
   tag.
3. Add a row here with its version, its use and whether it reaches a shipped
   binary, and its notice to `mono.vendor/THIRD_PARTY_NOTICES.md`.
4. Configure it in `mono.build/MonoVendor.cmake`, not in the module that
   consumes it.
5. If it needs a source change, put the patch in `mono.vendor/patches/<name>/`
   and add it to the patch table above.

`mono.vendor/AGENTS.md` has the rest.
