# Texture packs

A block-game resource pack is a folder or a zip of small pictures, one for each block. Many packs also
carry physically based maps in the LabPBR format. `contentimport` turns such a pack into engine
materials that a `Material` instance names.

## Import a pack

```sh
just build contentimport
.cache/build/dev/tools/contentimport --resource-pack ~/packs/mosque.zip --publish
```

`--resource-pack` takes a folder or a zip. Its name, without `.zip`, becomes the name of the pack.
`--publish` bakes and signs the result into the local content store. `--root FOLDER` uses another store.

Then name a block in a material:

```lua
local material = Instance.new("Material")
material.MaterialId = "packs/mosque/stone.amat"
material.Parent = part
```

The importer reads `textures/block/` of every namespace in the pack, and the numbered tiles of
connected textures. Tile 3 of `stone` is `stone_3`.

A connected texture with `method=repeat` is one picture cut into tiles, 2 by 2 blocks for example. The
importer also puts the tiles together again: `stone_repeat` is the whole picture, named after the first
block that wears it. Use that one on a wall, with texture coordinates that run on from block to block and
cover the picture once in those 2 by 2 blocks. Single tiles show a line at each edge, because the edge of
a tile is blended with the other side of the same tile.

Pictures of items, entities and the interface are
left out.

These files are reported and skipped:

- a file that is not a PNG, or is damaged
- a picture with more than 8192 pixels on a side. One frame counts for an animated picture, and all its
  frames together may have as many pixels as one picture of 8192 by 8192.
- a block whose files another block of the pack already gives, such as `a/b.png` and `a_b.png`
- a block whose name is longer than 200 letters
- a connected texture that repeats, when a tile is missing or its tiles do not fit together. The tiles that
  are there are still imported one by one.
- a link in a folder. What it points to is not part of the pack, and `--publish` would serve it.

Import a newer version under the same name to replace the older one. Files that the new version does not
have are removed. Materials that you added to the folder yourself stay.

## What the maps become

The importer follows [LabPBR 1.3](https://shaderlabs.org/wiki/LabPBR_Material_Standard).

| In the pack | In the engine |
|---|---|
| `<block>.png` | Colour. |
| `<block>_n.png`, red and green | Normal map. LabPBR points y down and the engine points it up, so green is turned over. |
| `<block>_n.png`, blue and alpha | Occlusion and height. |
| `<block>_s.png`, red | Roughness, `(1 - smoothness)²` in LabPBR's terms, stored as the engine's perceptual roughness. |
| `<block>_s.png`, green | Reflectance up to 229. From 230 the block is a metal, and the eight numbered metals get their measured colour. |
| `<block>_s.png`, blue from 65 | Subsurface scattering: a [`ScatterMap`](LIGHT_SCATTERING.md) with `Scattering` at 1, so light shines through leaves and wax. |
| `<block>_s.png`, blue up to 64 | Porosity. The engine has no map for it: the importer reports the mean and does not use it. |
| `<block>_s.png`, alpha | Emission up to 254. 255 means none. |

One material has one reflectance, so a block that mixes dielectrics gets their mean. An animated block
keeps its first frame.

## The BlockValley demo

`BlockValley` is a valley of blocks with four looks: `Day`, `Golden`, `Misty` and `Night`. A button picks
one for everybody. The looks are light, sky, bloom and two passes, all set in the scripts. Its rock,
sand, grass, leaves, plants and lamps are shaders in the script, and the pond is a `WaterBody`. One wind
moves all of them and their shadows: that of `ValleyClouds`, under `Lighting`. The soft edges of the
shadows are the engine's own.

`BlockShafts` draws the shafts of light, which show while the sun is in front of the camera: turn round
in `Golden`, or pick `Misty`. It needs the way to the sun as one camera sees it, so each viewer's camera
script makes that pass. `BlockLight` adds the shafts, then the warm and cool tints and the haze.

The demo uses three packs. All are in the public domain (CC0 1.0), as the `LICENSE.txt` in each says:

| Pack | Files | From |
|---|---|---|
| Mosque v0.7 | `mosque.zip`, 6 MB | <https://github.com/Null-MC/Mosque> |
| Chronos v11 | `chronos.zip`, 10 MB | <https://github.com/Null-MC/Chronos-RP> |
| Material Test v0.2 | `mattest.zip`, 81 KB | <https://github.com/Null-MC/Material-Test> |

Get them, check them, and put them on your local origin:

```sh
mkdir -p .cache/packs
curl -Lo .cache/packs/mosque.zip https://github.com/Null-MC/Mosque/releases/download/v0.7/Mosque-LabPbr-128x.zip
curl -Lo .cache/packs/chronos.zip https://github.com/Null-MC/Chronos-RP/releases/download/v11/Chronos-LabPbr-512x-v11.zip
curl -Lo .cache/packs/mattest.zip https://github.com/Null-MC/Material-Test/releases/download/v0.2/MaterialTest-LabPbr-64x.zip
sha256sum -c <<'SUMS'
6c110c36e18576bcb30501f9b7c7a5ce95dc93beb855277237381fa722fbcd4e  .cache/packs/mosque.zip
9cea38b7b7647d10a804ee2f885674138e36a7960bddcaba6b844df5e6f84c71  .cache/packs/chronos.zip
21fe787f6cf565d59105a1570ce9749495fbd18823aecb5e8198dd7e3aae9d15  .cache/packs/mattest.zip
SUMS
just build contentimport
for pack in mosque chronos mattest; do
	.cache/build/dev/tools/contentimport --resource-pack .cache/packs/$pack.zip
done
.cache/build/dev/tools/contentimport --publish
```

Run the demo. With no other origin named, the client reads that store:

```sh
just run --script builtin_demos/BlockValley/BlockValley.luau
```

Without the packs the demo still runs, and those blocks are white.

`BlockValley.pipeline` is the same frame with a wider glow, more contrast and more colour. Add
`--render-pipeline builtin_demos/BlockValley/BlockValley.pipeline` to use it.

## Serve the packs to players

Players who join a server get the packs from an origin. Make one key to sign the content and one that
the server and the origin share, and publish the packs into a store of their own:

```sh
just build contentimport cdn server client
mkdir -p .cache/valley
openssl rand -hex 32 > .cache/valley/signing-key.txt
openssl rand -hex 32 > .cache/valley/grant-key.txt
for pack in mosque chronos mattest; do
	.cache/build/dev/tools/contentimport --root .cache/valley/content --resource-pack .cache/packs/$pack.zip
done
.cache/build/dev/tools/contentimport --root .cache/valley/content --publish \
	--key "$(cat .cache/valley/signing-key.txt)"
```

The last line it prints is the publisher key. Players trust only content signed by it. Keep both files
secret, and put the publisher key in the third command below. Run each command in its own terminal:

```sh
.cache/build/dev/cdn/cdn --store .cache/valley/content/processed \
	--grant-key "$(cat .cache/valley/grant-key.txt)" --port 9080
```

```sh
PUBLISHER_KEY=...
.cache/build/dev/server/server --game builtin_demos/BlockValley/BlockValley.luau --listen 9100 \
	--content-store .cache/valley/content/processed --content-port 0 \
	--content-grant-key "$(cat .cache/valley/grant-key.txt)" \
	--flag server.content-mode=redirect \
	--flag server.content-sources=127.0.0.1:9080 \
	--flag server.content-publisher-key=$PUBLISHER_KEY
```

```sh
.cache/build/dev/client/client --connect 127.0.0.1:9100
```

The server reads the store too, because a grant names the bundles a player may fetch.

To use your own CDN machine, change three things:

1. Copy the published store there, for example
   `rsync -a .cache/valley/content/processed/ USER@CDN_HOST:valley/`, and copy `grant-key.txt`.
2. Run `cdn --store valley --grant-key "$(cat grant-key.txt)" --port 9080` on that machine.
3. Give the server `--flag server.content-sources=CDN_ADDRESS:9080`. This must be a numeric address:
   clients skip an origin named by host name.

Never copy `signing-key.txt` to that machine. These three steps are untested: only the setup on one
computer has been run.
