# Effects

This page covers particles that are solids. A `ParticleEmitter` draws flat pictures
until its `Mesh` is set. Then every particle is that mesh: lit, shadowed and hidden
behind things as a part is, and still one row in the particle pool. Use it for
debris, leaves, shells, shards, coins and sparks.

```luau
local stones = Instance.new("ParticleEmitter")
stones.Mesh = "engine.Cube"
stones.Rate = 30
stones.Speed = NumberRange.new(9, 13)
stones.Acceleration = Vector3.new(0, -17, 0)
stones.RotSpeed = NumberRange.new(-420, 420)
stones.Size = NumberSequence.new(0.7, 0)
stones.Parent = hopper
```

`Mesh` takes an engine mesh, a mesh asset, or the `ContentId` of an `EditableMesh`.

## What the properties mean for a mesh

| Property | For a mesh |
|---|---|
| `Size` | The length of the mesh's longest side in studs, whatever size it was made at. |
| `Squash` | Stretches the mesh along its own Y and narrows it across. |
| `Color` | Multiplies the mesh's own colours and textures. |
| `Texture` | Dresses the whole mesh. Leave it empty to keep the mesh's own. |
| `Transparency` | Dissolves the mesh pixel by pixel. A solid has no blending, so it stays sorted and lit. Shrinking `Size` to 0 often reads better. |
| `LightEmission`, `Brightness` | Their product is how brightly the mesh glows in its own colour. |
| `Rotation`, `RotSpeed` | Turn about `MeshSpinAxis`. With no axis each particle has a random attitude and tumbles about an axis of its own. |
| `Orientation` | `VelocityParallel` points the mesh's top along its flight, for sparks and arrows. `VelocityPerpendicular` points its front (`-Z`) along its flight, for birds and darts. Neither spins. |
| `MeshRoughness`, `MeshMetalness` | The surface, as on a part. |
| `MeshCastShadow` | Whether the sun's shadow includes them. Turn it off for sparks. |
| `FarMesh`, `MeshFarDistance` | A cheaper mesh for emitters further off than this. |
| `MeshMaxDistance` | Beyond this the emitter's particles are not drawn. 0 has no limit. |

The other curves, shapes, forces, noise and limits work as they do for pictures.
`ContentShader`, `Effect`, `Additive`, `ZOffset`, `SoftParticles` and flipbooks are for
pictures and do nothing to a mesh.

## Distance and cost

An emitter picks its near or far mesh, and is left out when it is out of view, as a
whole. It is measured by the box its particles can reach, so many small emitters are
culled better than one that fills a map. A new or edited emitter is drawn whatever the
distance until its first particles have died, because until then the box is not
trusted.

Each particle draws every triangle of its mesh. A thousand stones of twenty triangles
is cheap and a thousand of two thousand is not, so give `Mesh` something light and
`FarMesh` something lighter.

An emitter without a mesh costs what it did before.

## Where they show

| Place | Rule |
|---|---|
| Surfaces and lighting | In the surface images with parts, so decals, ambient occlusion, reflections, fog and all lights treat them as parts. |
| Sun shadow | In the near shadow map. The far map leaves them out. |
| Local lights | Lit by them, but cast no shadow from them. |
| Mirrors and surface cameras | Drawn, and lit as they are drawn. |
| Bent wormhole mouths | Left out of the picture on the sphere. |
| `Highlight`, picking and object labels | Not parts, so never outlined or picked, and their label is 0. |

They are the `particle-meshes` node of a render pipeline, which runs after `foliage`.
An older saved pipeline gets it when it loads. With no mesh particle in view it records
nothing.

Particles are pictures for the player. They do not collide, and nothing in a game's
rules may read them.

The `Effects` demo shows stones, sparks, swarf, leaves and paper darts.
