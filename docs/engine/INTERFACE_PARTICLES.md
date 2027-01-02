# Interface particles

`ParticleEmitter2D` is a particle emitter for the interface. Put one under a `Frame`, any
other element, a `ScreenGui`, a `SurfaceGui` or a `BillboardGui`, and its particles are
drawn there, in pixels.

```luau
local sparks = Instance.new("ParticleEmitter2D")
sparks.Shape = Enum.ParticleEmitter2DShape.Border
sparks.EmissionMode = Enum.ParticleEmitter2DMode.Outward
sparks.BlendMode = Enum.ParticleBlendMode.Additive
sparks.Color = ColorSequence.new(Color3.fromRGB(255, 220, 140), Color3.fromRGB(255, 90, 30))
sparks.Speed = NumberRange.new(20, 60)
sparks.Parent = button

button.Activated:Connect(function()
	sparks:Emit(40)
end)
```

`Emit`, `Clear`, `Rate`, `Lifetime`, `Size`, `Color`, `Transparency`, `Squash`, the
flipbook, `Drag`, the noise and the rest of what it shares with `ParticleEmitter` mean what
they mean there. An `EffectEvent` can target one. What differs is below.

## Where particles come from

The emitter has a box in its parent. `Position` is the middle of the box and `EmitterSize`
its size, both `UDim2`, so a new emitter's box is the whole parent. `Shape` says where in
the box a particle is born:

| Shape | Born |
|---|---|
| `Point` | At the middle. |
| `Line` | Across the middle, from side to side. |
| `Rectangle` | Anywhere inside. |
| `Circle` | Anywhere in the ellipse that fits the box. |
| `Ring` | On that ellipse. |
| `Border` | On the outline of the box, round at the corners as the parent's `UICorner` is. |

`EmissionMode` says which way they leave: `Angle` along `EmissionAngle`, `Outward` from the
shape, or `Inward`. `Spread` is how far to either side one may go.

Every angle is in degrees clockwise, as an element's `Rotation` is, and an `EmissionAngle`
of 0 is up. Y is down, so `Acceleration = Vector2.new(0, 400)` is a fall. `RotSpeed` and
`TangentialAcceleration` are clockwise too. `AlignToVelocity` points a particle the way it
moves, and then the top of its texture is its front.

Lengths are in pixels and speeds in pixels a second. A `UIScale` scales them as it does the
element. A parent that is turned turns the box and the directions.

## How they are drawn

`ZIndex` orders the particles among the elements that share the parent, and they are over
the parent itself. A parent with `ClipsDescendants` clips them, and so do the ancestors
that clip it. A `CanvasGroup` above fades and tints them with the rest of the group.

`BlendMode` is one of these:

- `Normal` covers what is below. The oldest particle is drawn first.
- `Additive` adds light. Use it for sparks and glows.
- `Multiply` tints what is below, as ink on paper. White changes nothing. On a canvas the
  scene lights, the light falls on what is below and not on the particles.

In a `CanvasGroup`, particles blend with the group's own picture only.

Without a `Texture` a particle is a soft dot, or a square with `SoftParticles` off. A
texture that has not loaded draws nothing until it has.

The pointer goes through particles to the elements behind.

## Where they do not work

An emitter does nothing in two places, whatever it is asked for:

- Under the template of a `UIVirtualCollection`. The template is drawn once for each
  record, and an emitter has one set of particles.
- In a `NodeCanvas`, which draws its nodes moved and zoomed.

Put the emitter beside the list or the canvas, over it by `ZIndex`, or move it out to
start it.

## When they exist

Each player's machine makes its own. A server has none, and the emitter itself is saved
and replicated as any other instance is.

Particles live only while their element is drawn. One hidden for a quarter of a second
loses them and starts again when it is shown. An `Emit` on an emitter that nobody can see
is dropped after the same time.

They stay where they were born when the element moves. Turn `LockedToParent` on to have
them move with it. `RateOverDistance` emits one for so many pixels moved, spread along the
way, which makes a trail behind a dragged element.

A billboard sized in studs has more pixels the closer the camera is. Its particles keep
their place on it, and an emitter in it has not moved. The same holds for a screen that is
resized.

When two views show the same emitter, as two Studio panels on one world do, there is still
one set of particles. The first view moves it and both draw it.

An emitter has at most 4,096 particles. A world has room for 32,768, which an emitter takes
in powers of two: one that wants 401 takes 512, so 64 of those fill the world. When there
is no room left an emitter makes fewer particles than it was asked for, and the log says
so. A burst that found no room at all is dropped, and does not come later. An emitter
gives back most of the room of a burst once those particles are gone. `MaxParticles` sets
a lower limit, and then the emitter takes no more than that.

`TimeScale` multiplies `Rate`. Particles that are alive keep their own speed.

## What it costs

A moving particle does not lay out, compile or upload the interface again. The particles
go to the device in a buffer of their own each frame, and an interface without an emitter
does no work for them.

Processor time for one frame, measured with the unoptimised `dev` preset on a 24 thread
desktop (Ryzen 9 9900X) that was busy with other builds (load about 65). An optimised build is faster.

| Case | Time |
|---|---|
| 256 panels, no emitter | 0.0004 ms |
| 16 emitters of 20 particles, stepped | 0.17 ms |
| 16 emitters of 250 particles, stepped | 1.3 ms |
| 64 emitters of 400 particles (25,600), stepped | 8.5 ms |
| 8 emitters of 4,096 particles (32,768, a full pool), stepped | 11 ms |
| Quads for 32,768 particles | 4.5 ms |

The rows are in `effects/benchmarks/InterfaceParticles.cpp` and
`render/benchmarks/Interface.cpp`. `Normal` blending also sorts the particles by age;
`Additive` and `Multiply` do not, because they come out the same in any order.

An interface with particles is drawn every frame, where a still one is kept as a picture.

## In Studio

Insert one under any element, set it up in Properties, and it plays in the viewport while
you edit. `View > Debug & Visual > Particle Emitters` hides it with the others.

## What it does not do

- Particles do not collide.
- They do not show inside a `NodeCanvas` or a row of a virtual collection.
- They are not drawn for `ParticleBorn` and `ParticleDied`: an `EffectEvent` can burst a
  `ParticleEmitter2D` but cannot follow its particles.

The demo is `InterfaceEffects`.
