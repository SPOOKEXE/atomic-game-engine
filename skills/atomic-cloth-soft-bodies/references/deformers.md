# Mesh deformers

Children of a part. They run on the GPU each frame after skinning, in `Order` (`WrinkleMesh`
always last), and change only what is drawn. To see one, run a headless client with `--capture out.bmp`.
A part with none pays nothing.

| Class | Does | Key properties |
|---|---|---|
| `Tension` | Writes per vertex (compression, tension, cos 2phi, sin 2phi) to an attribute channel. | `OutputAttribute` 0 to 3. `Source` (`Enum.TensionSource`): `Rest` shape, or `Attribute` for a sewing pattern (`SourceAttribute`, `SourceScale`). `Smoothing`, `Memory` in seconds. `Slack`. |
| `WrinkleMesh` | Splits the drawn mesh and folds it where compressed. | `Subdivision` 0 to 3, `Radius`, `PreStretch`, `Bending`, `Wavelength` (0 derives it from `FabricStiffness`, `SubstrateStiffness`), `Sharpness`, `Iterations`. |
| `SkinContact` | Dents where contactors press, with a rim bulge, then springs back. | `Softness`, `Falloff`, `Bulge`, `Recovery` (seconds), `Overshoot`, `SelfContact`, `PressureAttribute`, `MemoryAttribute`, `MemoryTime`, `ColliderGroup`. |
| `MeshDeformer` | Runs your `ComputeService` graph over the mesh buffers. | `Program` is the graph's name. |

An attribute channel is written `@attribute2.x` in a property.

`SkinContact` also has `GetContacts` (point, normal, depth, pressure), `GetContactors`,
`Touched` and `TouchEnded`, from the last read back. A `MeshPart` with `ContactField` (16 to 64)
presses with its mesh shape and not its box.

Read the result in a script with `GetDeformedPositionsAsync`, `GetDeformedAttributesAsync(channel)`
and `GetDeformedReadTime` (negative before the first read).

The `SkinBench` demo shows `Tension`, `WrinkleMesh` and `SkinContact`.
