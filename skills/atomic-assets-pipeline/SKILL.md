---
name: atomic-assets-pipeline
description: Getting files into the Atomic engine - cooking with assetc, content names, demo assets, bake pipelines, signed manifests, the CDN, launcher, installer, Discord presence. Use when adding a mesh, picture, sound or video, or serving content.
---

# Assets and delivery

A source file is cooked into a runtime format, published into a signed store and named by a script
with a content name. `mono.engine/assets` defines formats and manifests, `mono.engine/bake` reads
foreign files, `mono.engine/delivery` fetches.

## How a file becomes a name

| Route | Command or place | Name a script uses |
|---|---|---|
| A built-in demo | Put it in `builtin_demos/<Demo>/assets/{mesh,image,audio,video}/`, build | `demoassets/<Demo>/mesh/x.amesh`. No server, no signature. |
| A folder, by hand | Put files in the store's `raw/`, then `contentimport --publish` | The path under `raw/` with the cooked extension: `props/plate.amesh`. |
| A folder to a folder | `just cook IN OUT` (`assetc`), then `cdn --publish OUT --store S --signing-key HEX` | The path under `IN`. |
| `just content-cook DIR`, Studio drop or Add | Imports into `raw/`, cooks, publishes | Files are renamed to `<hash><extension>`, flat: `<hash>.amesh`. |
| A block texture pack | `contentimport --resource-pack PACK --publish` | `packs/<pack>/<block>.amat`. |

The default store is `~/Documents/atomic-game-engine/cdn` with `raw/`, `baked/`, `processed/` and a
log. `--root` names another. `contentimport` signs with the development key unless `--key` is given.
A client with no other source reads the default store.

## What each kind accepts

| Kind | Sources | Becomes |
|---|---|---|
| Mesh, with skins, morphs, materials | `.glb`, `.gltf`, `.fbx` 7.0+, `.blend` 2.63+ (Blender not needed), `.obj` with `.mtl`, `.pmx` | `.amesh`, plus `.amat` and `.atex` |
| Picture | `.png` `.jpg` `.bmp` `.gif` `.svg` `.psd` `.psb` | `.atex` |
| Material, graph, procedural | `.mat`, `.imagegraph`, `.rga` | `.amat`, `.atex` per output |
| Flipbook settings | `.flipbook` beside a picture (`side`, `frames`, `fps`) | |
| Sound | `.wav`, `.mp3` play. Demo assets also copy `.ogg` and `.flac` | as is |
| Video | `.mpg` (MPEG-1 with MPEG audio) | as is |

Animation clips are not read from any model format above. `.blend` modifiers are not applied.

## Capabilities

| You want | Use | Facts |
|---|---|---|
| Cook only what changed | `assetc --cache DIR` | Same input and tools give the same bytes. |
| Copies for phones | `--profiles desktop,mobile,vr` | BC on desktop, ASTC 4x4 on mobile. Clients pick by `client.content-profile`. |
| Levels of detail | `--mesh-lods` | |
| Sizes | `--model-size` (default 4 m longest axis, 0 keeps), `--max-texture` (2048) | |
| Findings for CI | `--report FILE` | Errors fail the run, other sources still cook. |
| A custom format | `engine::bake::ImporterRegistry` | C++. Bytes in, mesh or picture out. |
| A bake pipeline as nodes | Studio Asset Pipeline panel, `studio --asset-pipeline NAME` | Document format in `mono.engine/bakegraph`: `source`, `builtin`, `import`, `fit`, `scale`, `smooth`, `resize`, `opaque`, `mipmap`, `retime`, `rasterize`, `decimate`, `flipbook`, `write`. A world saves them. |
| What is published | `ContentService:GetPublishedMeshes` | `GetMeshes` lists only what the world has named. |

## Programs

| Program | What it does | Facts |
|---|---|---|
| `mono.cdn` (`cdn`) | Serves a store over HTTP, or publishes into it | `--publish` needs `--signing-key`. Serving needs `--grant-key`, `--port` 9080. Also upstream proxy, `--ingest-key` uploads, `--advertise`, `--gui`. |
| `mono.launcher` (`launcher`) | Window that builds a command line and starts a program | Modes `play`, `join`, `host`, `studio`, `cdn` (`--mode`). Play has a list of the built-in demos. `just launch`. |
| `mono.installer` (`installer`) | Downloads verified components from a GitHub release | `runtime`, `client`, `server`, `cdn`, `studio`, `launcher`. `--repo`, `--root`, and without a window `--list`, `--install`, `--remove`, `--release`. |
| `mono.discord` | Discord rich presence library, linked by client, server, Studio and cdn | Off by default. `--flag discord.enabled=true --flag discord.app-id=ID`, `discord.hide-names`. |

## Content sources

- Client: `--cdn dir:STORE` or `--cdn HOST:PORT`, repeatable in priority order, with
  `--publisher-key HEX`. `dir:` takes a published folder (`processed/`, or what `cdn --publish` wrote).
- Server: `--content-store DIR` serves its disk. `server.content-mode` is `relay` (default, bytes go
  over the game link) or `redirect` (client fetches from `server.content-sources`, with a grant).
- Trust is the publisher's signature on the manifest, whatever source delivered the bytes.

## Rules that catch mistakes

- A content name keeps its extension and case. A path on disk does nothing.
- Set a `.amat` on `Material.MaterialId`. `Part.Material` is `Enum.Material` and refuses a name.
- Content arrives over frames. Sizes and counts are zero until then. A server with a
  `--content-store` reads collision shapes, clips and sound lengths for itself, but `ContentService` answers nothing there.
- A server or source cannot supply a `demoassets/` name. It ships with the programs.
- Redirect origins must be numeric addresses. A host name is skipped.
- Keep the signing key off machines that serve.
- A missing name is logged once and draws the missing-content marker.

## Examples

- [ByName.luau](examples/ByName.luau): load a packaged mesh and sound by name and read their facts.
- [ListContent.luau](examples/ListContent.luau): what a world knows and what was published.
- [publish-and-play.sh](examples/publish-and-play.sh): cook, publish, play from disk and through a CDN.

## Read next

- Guides: [ASSET_PIPELINE.md](../../docs/engine/ASSET_PIPELINE.md),
  [DEMO_ASSETS.md](../../docs/engine/DEMO_ASSETS.md),
  [mono.cdn](../../mono.cdn/docs/index.md), `RUNNING.md` for every flag.
- Demos: `Assets` (a bay for each content kind), `IceThrone` (its own Blender models).
- Related: `atomic-parts-meshes-materials`, `atomic-audio-video`.
