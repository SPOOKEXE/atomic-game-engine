# sky

Six faces of a sky for `SkyboxTextures`: a fair day in flat colours, 512 pixels a side. `Environment.luau`
keeps them ready next to its computed sky. `source/make.py` draws every pixel from the direction it is seen
in, so the faces meet with no seam. No photograph or downloaded picture is in them, so the pack is ours and
under the repository's MIT licence.

| face | looks along |
|---|---|
| `front` | -Z |
| `back` | +Z |
| `right` | +X |
| `left` | -X |
| `up` | +Y |
| `down` | -Y |

Name one as `demoassets/sky/front.atex`.

## Draw them again

```sh
uv run --with numpy --with pillow DemoAssets/sky/source/make.py
```
