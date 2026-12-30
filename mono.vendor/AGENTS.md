# mono.vendor - module invariants

Third-party dependencies, shared by every `mono.X` folder. There is no per-folder vendor directory: with one copy of
SDL, "the server does not link SDL" is a fact about the binary.

## Submodules only

No first-party code and no copied source. A copy drifts from upstream unseen. The fonts under `fonts/` and the patches
under `patches/` are the only files that are not submodules. A fix goes upstream, into a fork whose remote is in
`.gitmodules`, or into a patch. A fix to SDL is always a patch here.

## Patches

- A patch lives at `mono.vendor/patches/<name>/*.patch` and is applied to an archived copy of the pinned commit, never
  to the submodule. The copy is `git archive`, so a local edit in the submodule cannot leak into a build, and a patch
  that no longer applies stops the build.
- Start the patch with a preamble: what it changes, why it lives here, and where to re-point it when upstream moves.
- `scripts/vendor-tree.sh <name>` builds the copy for `luau-lsp` and `tracy`, and applies every patch in the folder.
- SDL and ImGui have their own steps: `mono.build/MonoSdlQueues.cmake` and `mono.build/PreparePatchedImgui.cmake`. Both
  name their patches one by one, and `MonoVendor.cmake` lists them again as configure inputs. A new file in those
  folders does nothing until you add it there. For SDL the configure stops and says so.
- **SDL's patches stay ours. Never open a pull request, an issue or a comment at `libsdl-org/SDL`.** The project takes no
  AI-written code or reports (`mono.vendor/sdl/AGENTS.md`), and closed the three pull requests we sent. When the pin
  moves, re-point each patch, and drop it only if SDL has fixed the fault itself.
- QuickJS and Luau patch only a few files, into the build tree through `mono.build/PreparePatchedSources.cmake`, which
  applies every patch in the folder. `MonoVendor.cmake` lists the files: a patch to another one has to be added there. A
  script's step budget depends on the QuickJS patch. The speed of the value types' methods and the sameness of native
  code and bytecode depend on the Luau ones.
- mbedTLS's patch only creates the two generated files its Git tree leaves out. `MonoVendor.cmake` unpacks it, and stops
  when the submodule's version is not the one it was made for.
- `just typecheck-editor` fails if the luau-lsp patch stops working. `just patched-imgui-check` covers ImGui.

## Who may link what is a tier question

Being in this folder says nothing about who may use a library. Both rules are in `mono_add_library`:

- `VENDOR` keeps the library's headers inside the module. It does not keep its code out of a binary: a static archive
  puts a private vendor on the link line of everything above it.
- `VENDOR_PUBLIC` is for a vendor type that has to appear in a public header. Each use widens what the engine sees, so
  defend it in review. Prefer a forward declaration, as `render` does with `struct SDL_Window;`.

## Declaring a target

- Vendor options are set in `mono.build/MonoVendor.cmake` only. Set in a consumer, they depend on directory order.
- Where upstream has no usable `CMakeLists.txt` (asio, imgui, mbedTLS), declare the target there too, not in the module that
  uses it, or others must link that module to reach it.
- Include directories are `SYSTEM`. The `ci` preset uses `-Werror`, and a vendored header must not fail our build.
- asio needs `ASIO_STANDALONE`, or it looks for Boost.
- A server or CDN build needs CMake, Ninja and a C++ compiler, and a client build adds Cargo, for AccessKit. Refuse a
  dependency that needs one more toolchain.

## Adding one

1. Check that the licence is compatible with the Atomic Game Engine License, Version 1.0.
2. `git submodule add --depth 1 -b <stable branch> <url> mono.vendor/<name>`. Pin a release branch.
3. Configure it in `mono.build/MonoVendor.cmake`, with `EXCLUDE_FROM_ALL` if it has install rules.
4. Add it to `docs/THIRD_PARTY_NOTICES.md` and its notice to `mono.vendor/THIRD_PARTY_NOTICES.md`.

## When to write it ourselves

A submodule is the default. Two parsers are ours: the LZ4 block decoder in `mono.engine/bake/src/RobloxModel.cpp`, and
the XML scanner in `mono.engine/core/include/engine/core/Xml.hpp`, which has no entity expansion to switch on. Each is
allowed while its grammar is small enough to read, every count is checked before use, and the known attacks have tests.
If one of those stops being true, vendor a library.
