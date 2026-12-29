# Highlights and adornments

Back to [SKILL.md](../SKILL.md). Both draw over the picture and are not in `RenderCamera`
pictures.

## Highlight

`Adornee` (a part or model, with everything under it), `FillColor`, `FillTransparency`,
`OutlineColor`, `OutlineTransparency`, `DepthMode` (`Enum.HighlightDepthMode`:
`AlwaysOnTop` default, or `Occluded`), `Enabled`. At most 31 draw per world; extras are
dropped in a stable order.

## Adornments

All descend from `PVAdornment` (of `GuiBase3d`): `Adornee`, `Color3`, `Transparency`,
`Visible`, `AlwaysOnTop`, `ZIndex`, `InteractionEnabled`.

| Class | Extra properties |
|---|---|
| `SelectionBox`, `SelectionSphere` | `LineThickness`, `SurfaceColor3`, `SurfaceTransparency`. |
| `BoxHandleAdornment` | `Size`. |
| `SphereHandleAdornment` | `Radius`. |
| `CylinderHandleAdornment` | `Radius`, `InnerRadius`, `Height`, `Angle`. |
| `ConeHandleAdornment` | `Radius`, `Height`, `Hollow`. |
| `LineHandleAdornment` | `Length`, `Thickness`. |
| `Handles` | `Faces` (bit mask, 63 is all six). |
| `ArcHandles` | `Axes` (bit mask, 7 is all three). |

- The `HandleAdornment` base gives `CFrame` and `SizeRelativeOffset`. It is not creatable.
- Pointer events only reach the player's client: connect them in a client script.
- Demo `Slide` uses every kind. `Planet` draws one `SelectionBox` per chunk.
