# Extreme physics, spatial casts and raycasts

## Build plan

The notes under [Source notes](#source-notes) are ideas, not a design. This
section is what gets built, and where a note was changed to fit this engine.

### Two tiers, one rule

| Tier | Where it runs | What it may decide |
|---|---|---|
| Gameplay bodies | CPU, `physics::PhysicsWorld`, fixed tick | Everything: scripts, replication, replays |
| Device bodies | GPU, `GpuBodyField` | Nothing in a tick: debris, rubble, loose props |

A GPU result arrives frames late and differs between vendors, so a fixed tick
never reads one. That keeps replays byte-identical. Device bodies collide with
the gameplay world; gameplay bodies do not feel device bodies.

### Slices

| Slice | What it is | Done when |
|---|---|---|
| X1 device bodies | `GpuBodyField`: spheres, boxes, capsules and hulls on the GPU. Cell hash with a counting sort in Morton order, indirect narrow phase and solve, sleeping, drawn from the simulated buffer with no readback | 100,000 colliding and 1,000,000 mostly asleep bodies run in `release` with the GPU time stated, and a pile rests without sinking or exploding |
| X2 packed state | 16 to 32 bytes of hot state a body: position quantised to the field's bounds, smallest-three rotation, half-float velocities, flags | The packed and full-float runs rest within a stated tolerance, and bytes a body are reported |
| X3 world proxies | Gameplay colliders near the field uploaded as primitives, hulls and mesh triangles through the R08 trees, changed rows only | Debris rests on terrain, meshes and moving platforms |
| X4 device contact events | Layer and event mask, enter, stay, exit and impulse threshold, atomic append to a bounded ring, delayed readback with a visible overflow count | A burst reports the same events as a CPU check of the same poses |
| X5 batched casts | Flat request buffers for rays and swept spheres against R08 trees and the device body cells, one dispatch, delayed results | GPU and CPU hits agree; rays a second stated for both |
| X6 a million parts | Gameplay world with a million parts, nearly all still: static and sleeping bodies cost nothing a tick, queries stay logarithmic, only awake rows are visited | `release` tick, query and memory figures for 10,000 awake of 1,000,000 |
| X7 compound collision | Convex decomposition of a dynamic mesh at bake, and an enclosing hull used as the early reject | A concave dynamic prop rests and interlocks correctly |
| X8 hydration rings | Full simulation near an interest source, static and query-only further out, nothing beyond. Driven by the interest sources of [world streaming](world-streaming.md) | Bodies cross rings without popping, sinking or losing contact events |
| X9 camera-relative space | Transforms leave the CPU relative to the eye, so far-out worlds do not shake | A scene 1,000 km from the origin renders and simulates like one at the origin |

### Where the slices stand

Timings are of one 1/60 s step on an RTX 4090, from `just bench suite.engine.render.bench.gpu-bodies`
in the `bench` preset, sleep off unless stated.

| Slice | State |
|---|---|
| X1 | Landed: spheres, boxes, capsules and hulls. 100,000 mixed bodies cost 1.3 ms falling, 2.9 ms landing and 6.4 ms piled, and 2.0 ms once asleep; 1,000,000 cost 2.7 ms with 31,000 awake and 2.2 ms with 5,000. A pile rests with its lowest centres 9 cm off the floor and 95 of 100 overlaps under 4 cm. Drawing 100,000 at rest adds 3.0 ms to a 1280 by 720 frame. `Rubble` is the demo |
| X2 | Landed. 32 bytes of state a body packed, 64 as full floats; a ten-box column rests within 6 mm of its full-float twin. Step times match within noise, and work buffers dwarf the state: 246 MB against 249 MB for 100,000 |
| X3 | Landed. Boxes, spheres, cylinders, capsules, baked hulls, compounds and meshes inside a field that collides with the world go to the device as one R08 instance each, rows sent only when they change. Each body finds its colliders through the R08 trees, then its contacts; a moved collider wakes what sleeps near it, and a moving one carries what rests on it. `render/tests/bodies/WorldBodies.cpp` rests 200 boxes on a floor, a ball, a ramp and a hull, 160 bodies in a rippled mesh bowl, and 9 boxes on a sliding platform, none deeper than 3 cm. 100,000 bodies on 18,432 triangles of hills and 64 pillars cost 1.8 ms falling, 3.2 ms landing, 7.2 ms piled and 2.4 ms asleep, and none fell through |
| X4 | Landed. Shapes ask for enter, stay and exit by layer and least push; the device appends to a list of 4,096 that comes back with the report, and what does not fit is counted there, in the log and in `render.device_bodies.lost`. `render/tests/bodies/BodyEvents.cpp` bursts 160 bodies and checks every step's events against the poses that step started from: about 52,000 events and no disagreement, setting aside some 100 pairs within 0.1 mm of a limit. A box is checked against the walls, and against other bodies only to begin before it ends. With every shape of 100,000 bodies asking, a step cost 5.6 ms landing and 12.2 ms piled against 5.6 and 12.7 in silence, on a card a game was using too |
| X5 | Landed. `QueueGpuCasts` takes up to 65,536 rays or swept balls and answers some frames later, through R08's trees for colliders and the bodies' own cells for bodies. `render/tests/bodies/BodyCasts.cpp` builds the same poses as physics colliders: rays agree within 1 mm, and each ball lies between what physics says for balls 2 mm narrower and 3 mm wider, within 1 cm. 65,536 casts from above into 100,000 settled bodies on the terrain, `bench`, beside a running game and builds: rays 30 million a second against 4.4 million from physics on 24 threads, balls of 0.1 m 18 million against 0.05 million, of 0.5 m 14 million against 0.04 million. Physics sweeps a ball by looking at everything in the box around its whole path |
| X6 | Landed. `just bench suite.engine.physics.bench.million-parts` builds a town of 4 m plots, half the parts anchored and half asleep, with 10,000 crates pushed about. On a Ryzen 9 9900X in the `bench` preset a tick costs 10.6 ms with 1,000,000 parts and 7.3 ms with 100,000, and 12.0 and 8.6 ms while 20 sleepers are knocked and 4 anchored parts swapped every tick. No stage walks what is still; the 3 ms between the two are the moving crates looking up neighbours in a bigger index. One query, 1,000,000 against 100,000 parts: a ray down 1.6 and 1.0 us, a level 200 m ray 16.0 and 3.5, a slanted one 7.9 and 3.6, a ball swept 50 m 24.1 and 11.9, a 6 m box 9.0 and 5.8. Memory is 1,330 bytes a part, 641 of them physics. The default limits take the whole town opening awake, and it is asleep after 261 ticks and 23 s |
| X8 | Landed as the cell simulation of [world streaming](world-streaming.md): cells run near an interest source, rest but stay solid further out, and leave the world past that. `mono.complexsims/suites/physics/tests/e2e/SimulationRings.cpp` stops a pile three times, once in mid air, and ends within 1 cm of a twin that never stopped; a resting cell gives the same count of contacts begun and ended. A crate thrown into a resting cell waits at the edge with its velocity and lands when somebody comes. Device bodies do not rest: a field runs until its cell leaves the world |
| X9 | Landed as a world origin that follows; see below. What holds an origin still, and what one world is for, is listed there |

### Changed from the notes

- **Continuous collision on the CPU keeps exact sweeps.** Speculative contacts
  alone are used for device bodies, where a ghost contact is only cosmetic.
- **One acceleration structure is shared by R08, X3 and X5.** Physics keeps its
  own CPU indexes: a fixed tick cannot wait for a device.
- **Hardware ray tracing sits behind a capability.** SDL GPU has to expose it
  first. Compute traversal is the path that always exists.
- **Foliage impostors, scattered vegetation and virtual shadow maps** are the
  v0.28 R5 and v0.29 renderer residency items. They are rendering programs with
  their own roadmap rows, and the notes stay here as their source.

### X9 world origin

The slice row says relative to the eye. What is built is relative to a world
origin that follows the eye and the bodies, which gives the render the same
small numbers and also gives them to physics, the wire and saves. Positions stay
float; nothing switches to double.

**One origin a world.** `world::WorldOrigin` is a resource: a whole number of
steps on each axis and the step, a power of two in metres (1,024 by default). A
place in the world is `Steps * Step + Transform`. Every `Transform` is relative
to it, so everything near the origin has float's full precision: 0.25 mm at
2 km.

**A shift is exact where it matters.** `ShiftWorldOrigin` moves the origin by
whole steps and every root-space position the other way. Taking a multiple of a
power of two away from a float that ends up nearer zero loses no bit, so a body
near the new origin is where it was to the last bit, and a body far away was
already imprecise. The shift runs at the `PreSimulation` barrier, before
physics, and each owner of world-space state moves its own:

| Owner | What moves |
|---|---|
| scene | `Transform`, `PreviousTransform`, attachments pinned to nothing, streaming leases, wetness strokes, wormhole riders, physical particles, stored cells |
| physics | Warm-start contact points, joints pinned to the world; the static index rebuilds; nothing wakes and no contact is lost |
| effects | Particles on the CPU, the noise that pushes every particle, and the points of every trail |
| deform | Cloth, soft bodies with their tissue, strands, and the body surfaces they press on |
| script | Placement tweens, and where a character last saw its target. What a script keeps itself follows `OriginMoved` |
| replication, client | Snapshot history, and the local player's prediction |
| render | Particles on the device: one compute pass adds the move to every row before anything is born |
| world | `CellGrid` adds the origin in double, so a cell keeps its coordinate and name across a shift |

An owner registers its part once with `world::RegisterOriginShift`. State that
is rebuilt from `Transform` each tick needs nothing. What nobody can move
registers a hold with `world::RegisterOriginHold`: while a world has one, its
origin stays, and the log says which feature holds it. The holds are weather, a
device body field, a far model outside the world and a wormhole to another
world. A row a shift leaves more than 4,096 m behind keeps its place in double
(`world::FarPlace`), so a trip out and home gives it back to the bit. `scene::FollowWorldOrigin`
runs as `scene.world-origin`, which every host that registers the cell
simulation gets.

**When it moves.** `WorldStreamingService.OriginDistance` is zero by default,
which means never, so no world changes until its author asks; 2,048 m is a good
value. Then, when the middle of everybody is farther than that from the origin,
the origin moves to the step nearest that middle. Everybody is the players'
characters, or the streaming leases in a world with none, or the active camera
in a world with neither. When they lie as far from their middle as the middle is
from the origin, the origin stays, because moving would take it away from
somebody. `WorldOrigin::Spread` says how far apart they were. Only the authority
decides; a replica follows.

**One world, one origin.** Decided. Players far apart in one world share its
origin, and a region too far off is a world of its own, joined by a portal. An
origin for each island would have given `Transform` two meanings in one store.

- One origin serves 8.2 km: 4,096 m to each side, where a position still holds
  half a millimetre. Keep everybody who is in the world at one time inside that.
- The picture is finer than that inside one thing: the vertices of a part or a
  mesh are placed from the eye, so its own layers keep their order at any
  distance. Two things of their own each stand at a rounded place. Between a
  poster and its wall leave about 0.15 mm at 1.3 km and 0.6 mm at 5 km, or keep
  the origin near by with `OriginDistance`.
- The world itself may be far larger when its players travel together, since the
  origin goes with them. Cells reach 65,536 m of range and any distance in name.
- Players who part for good, such as two planets or two ends of a continent, get
  a world for each region. Build each around its own zero, inside those 4,096 m,
  and put a `Wormhole` with `DestinationWorld` where they meet: a mouth to
  another world keeps both origins where they are.
- The host logs a warning once when players in one world are more than 8.2 km
  apart, or are that far from an origin that cannot follow, and says what to do.
  A player who has fallen that far with no `Workspace.FallenPartsDestroyHeight` to
  end it is told as a fall.
  Validate in the World Streaming panel says the same of spawns and cells, and
  when `OriginDistance` is set where something keeps the origin still.

**Scripts.** Decided. A `Vector3` a script reads is relative to the origin, as
every `Transform` is. `WorldStreamingService` has, in Luau and JavaScript:

- `OriginMoved(shift)`: add `shift` to every position kept in a variable. It
  fires at the head of the script step of the tick the origin moved on, before
  any other signal, task or new script, and before a frame's `RenderStepped` and
  a remote event's handlers. Several moves since the last step are one. A script
  in a resting cell hears it as well. It comes from the difference between two
  origins and nothing else, so a replay fires it on the same ticks.
- `GetOrigin()`, `ToAbsolute(position)` and `FromAbsolute(point)`. An absolute
  place is a table of the numbers `X`, `Y` and `Z`. They are doubles, so it stays
  exact where a `Vector3` would be metres apart.

```luau
local streaming = game:GetService("WorldStreamingService")
local home = streaming:ToAbsolute(workspace.SpawnLocation.Position) -- save or send this
local target = Vector3.new(120, 4, 60)
streaming.OriginMoved:Connect(function(shift)
	target += shift
end)
local back = streaming:FromAbsolute(home) -- where home is now
```

A client's origin follows the server's a little later, so a position in a remote
event or a data store goes as an absolute place.

**Wire.** Every delta and every chunk of a snapshot, both ways, starts with the
origin its positions are relative to, so the two cannot be applied apart. A
replica moves to that origin before it writes a row. The server moves what a
client claims from the client's origin to its own. A position crosses as 16 bits
an axis over 2,048 m either side of the origin. One past that on any axis
crosses as three floats, marked by the one code the grid never uses: 18 bytes a
row for 10, exact, and outside the pose lane. So nothing is clamped, and only
what is out there pays.

**Render.** Draws `Transform` as it is. The camera stays within
`RebaseDistance` of the origin, so no eye-relative pass is needed for this slice.

**Saves and cells.** The origin is saved with the world, in a world document
too. A stored cell and a baked bundle each say which
origin they are relative to and come back moved by the difference. A file made
at the world's zero has the bytes it had before: the origin is in version 2 of
both formats, which is written only away from zero.

**The test.** `mono.complexsims/suites/physics/tests/e2e/WorldOrigin.cpp`: a crate pushed at 18 m/s
slides into a wall beside a sleeping stack, once at zero and once 1,000 km out
with the origin following it in 4 m steps. It crossed 7 shifts. The paths agree
to 0.05 mm, the stack sleeps through every shift, and the same contacts begin
and end. The same scene in plain float drifts 0.46 m, so the test can tell.
`replication/tests/WorldOrigin.cpp` moves a replica with its authority,
`world/tests/WorldOrigin.cpp` checks the shift, the codec and cell names, and
`mono.complexsims/suites/physics/tests/e2e/SimulationRings.cpp` brings a stored pile back after a shift.

**Known limits.**

- The origin of a replica is its host's. A replica that uses a held feature of
  its own, such as weather only it shows, is warned in the log and moved anyway.
- A model stored outside the world holds the origin once a move would leave it
  more than 4,096 m away.
- `replication::Rewind` has no users yet and is not moved. Whoever uses it has to
  register its part.

## Source notes

To handle 100,000 3D collisions in real time:
- combine a GPU-accelerated spatial hash grid with simplified bounding volumes (like spheres or AABBs) and Data-Oriented Design (SoA) to eliminate the O(n²) bottleneck.
- Broad-Phase Culling (The Spatial Partition - divide world into grid, sweep and prune, bounding volume hierarchy) -> Narrow-Phase Simplification (no-square-roots for sphere-to-sphere, axis-aligned bound boxes, avoid mesh colliders since expensive) -> Hardware & Memory Optimization (compute shaders, structure of arrays, bitonic/counting sort, multi-core / multi-shader processing in one call).
- To go even further: GPU using a Z-Order (Morton Code) Radix Sort, 16-bit half-precision math, and atomic bitmask grids to eliminate memory bandwidth bottlenecks.
- Memory Layout: Z-Order Curve + Radix Sort, Half-Precision (fp16) & Quantized Data, Algorithm Shortcuts (Trading Exactness for Speed) via Signed Distance Fields (SDFs),  Position-Based Dynamics (PBD) / Jacobi Solver or Checkerboard / Red-Black Updating.
- Also Wave/Subgroup Intrinsics and Async Compute Queue.


2. Solving the "Custom Meshes + Complex Environments" Problem
Pure spatial hashing fails when dealing with large static world geometry, custom arbitrary meshes, and tiny fast-moving primitives (P03). Split the pipeline into three tiers:
Tier	Geometry Type	Representation & Broad/Narrow Phase
Tier 1: Dynamic Primitives & Debris	100k spheres, capsules, boxes, convex hulls	Morton-Sorted Atomic Hash Grid + Analytic Narrow-Phase (GJK/EPA or SAT for hulls; squared-distance for spheres).
Tier 2: Complex Custom Dynamic Meshes	Non-convex hero props, vehicles, articulated parts	Convex Decomposition (V-HACD / CoACD) into compound hulls, or Local-Space SDFs (32³-64³ fp16 3D textures) queried against neighbor vertices/samples.
Tier 3: Static World & Streaming (World Streaming)	Terrain, architecture, mega-meshes	Hardware Ray-Tracing TLAS/BLAS (shared with R08) + Global Cascaded Clipmap SDF for instant O(1) environment penetration resolution

Also you can simplify complex meshes into a faster check via encircling in a lower-quality but encapsulating convex hull.


P02: Contact Policies & Complete Physical Events

Running 100k bodies on the GPU means you cannot read back every contact to the CPU every frame.
• Bitmask Event Filtering: Assign each body a 32-bit CollisionLayer and EventMask (e.g., ON_ENTER, ON_STAY, IMPULSE_THRESHOLD).
• GPU Ring-Buffer Append: During the AVBD contact solve, only threads where (MaskA & LayerB) != 0 and Impulse > Threshold execute an InterlockedAdd on an atomic counter to write a compact 16-byte ContactEvent struct into a GPU-to-CPU mapped ring buffer.
• Persistent Contact Hashing: Maintain a GPU hash table of active contact pairs from frame N-1 to distinguish ContactEnter, ContactPersist, and ContactExit directly on the GPU before emitting events.


P03: Fast-Body Collision (CCD) & Batched World Queries

• Speculative Contacts over Swept TOI: Traditional Time-of-Impact (TOI) root-finding breaks GPU SIMD parallelism. Instead, expand every dynamic AABB in the broad-phase by its velocity vector (`v * dt`) and generate speculative contacts. AVBD's penalty solver naturally resolves these prevented penetrations within the substep loop without halting the simulation.
• Batched Raycasts / Shape Casts: Expose a compute-shader command buffer where gameplay systems push rays/sweeps into a flat SoA buffer. Dispatch them in a single Async Compute pass against the exact same TLAS/BLAS used by R08.

R08: Real Geometry Ray Queries & Reference Path Tracing

• Unified Acceleration Structure: Do not build separate physics and rendering BVHs. Use hardware-accelerated ray tracing (DXR / Vulkan VK_KHR_acceleration_structure) for both R08 path tracing and P03 batched physics ray/shape queries.
• Refit vs. Rebuild: For the 100k dynamic bodies, perform fast GPU BLAS/TLAS refits each frame rather than full rebuilds, reserving async rebuilds only when world-streaming chunks load/unload.

At 1 million dynamic parts alongside real-time raycasting, spatial queries, and path tracing (R08), moving raw object buffers every frame will saturate VRAM bandwidth (~1-2 TB/s on high-end GPUs).
To scale from 100k to 1,000,000 parts in under 2ms, stop rebuilding everything every frame and shift to Island Sleeping, Hardware RT Acceleration (BLAS/TLAS), and Indirect GPU Execution.

1. Eliminating the 1M Bottleneck: Dynamic Island Sleeping

In a 1-million-part world, 90-98% of objects are resting or moving predictably at any given millisecond. Updating 1M rigid bodies every frame is wasted work.
• GPU Island Detection & Sleeping: Track kinetic energy per body in a bitmask. Bodies below a velocity threshold for N frames are flagged ASLEEP and completely skipped by the integrator, narrow-phase, and AVBD solver.
• Two-Tier LBVH (Static/Sleeping vs. Active):
	• Sleeping Tree: Built once and updated only when bodies wake up or go to sleep.
	• Active Tree: Rebuilt every frame via Morton Radix Sort, containing only awake bodies (typically 10k-50k instead of 1M).
	• Awake bodies query both trees; sleeping bodies query nothing until an awake AABB overlaps them and sets their wake bit via atomic InterlockedOr.


2. Raycasting, Spatial Queries (P03), & Path Tracing (R08) at 1M Scale

At 1M objects, software BVH traversal in compute shaders becomes too slow for dense path tracing and massive query batches. Offload traversal to dedicated RT Cores (DXR / Vulkan VK_KHR_ray_query).
• Unified BLAS / TLAS Architecture:
	• BLAS (Bottom-Level Acceleration Structure): Build one BLAS per unique custom mesh or primitive asset at load time. Instance it 1,000,000 times at near-zero memory cost.
	• TLAS (Top-Level Acceleration Structure): Update the 1M-instance TLAS on the GPU every frame using ALLOW_UPDATE (refit) for moving transforms, only doing a full rebuild when objects spawn/despawn.
• Inline RayQuery (RayQuery in HLSL / rayQueryEXT in GLSL):
	• R08 (Path Tracing & Geometry Rays): Trace against the exact triangle BLAS using hardware RT cores.
	• P03 (Batched Raycasts, Spherecasts, & Overlaps): Instead of writing custom BVH traversal shaders, fire hardware RayQuery rays for all gameplay raycasts in a single compute dispatch. For sphere/box sweeps, trace a fat ray against inflated/Minkowski-summed proxy BLAS or query the LBVH.


3. GPU-Driven Pipeline (ExecuteIndirect / vkCmdDispatchIndirect)

At 1M scale, CPU-to-GPU draw/dispatch overhead and empty threads will stall your pipeline. Make the physics engine 100% GPU-driven:
1. Broad-Phase Culling Pass: Outputs colliding pairs into an AppendStructuredBuffer while atomically incrementing an IndirectArgs counter (DispatchX = ceil(pairCount / 64)).
2. Indirect Narrow-Phase & AVBD: The GPU launches only the exact number of thread groups needed for active collisions, with zero wasted threads on sleeping or isolated objects.
3. Zero-Copy Rendering: Write the final simulated transforms directly into the Renderer's Instance Buffer and RT TLAS Instance Buffer in-place. The CPU never touches the 1M transforms.


4. Extreme Memory Compression (16 Bytes Per Object)

To fit 1M active objects inside L2 cache (typically 32MB-96MB on modern GPUs), shrink each dynamic body's hot state to 16-32 bytes:
• Position: 3 × uint32 fixed-point world coordinates (millimeter precision across ±2,000 km, zero floating-point drift at far distances).
• Rotation: 1 × uint32 using Smallest-Three Quaternion Packing (10 bits per component + 2 bits for largest index).
• Velocity + Flags: 2 × uint32 packing fp16 linear/angular velocity + collision mask + sleep bit.
• Total hot footprint for 1M bodies: 24 MB, which fits entirely inside modern GPU L2 caches.

To render an entire procedurally generated island with all trees, rocks, and props visible from horizon to horizon alongside real-time shadows and 1M-scale physics, use a GPU-Driven Hierarchical Quadtree/Clipmap with Procedural Instancing, Meshlet Culling, and Virtual Shadow Maps (VSMs) / Cascaded Voxel Cone Tracing.
At island scale (millions of trees across tens of kilometers), CPU-side scene graphs and traditional shadow maps collapse. Everything, from terrain tessellation to tree placement and shadow casting, must live permanently on the GPU.

1. Extreme World Streaming: GPU-Driven Quadtree & Procedural Placement

Instead of streaming gigabytes of object transforms from disk/CPU, generate and cull the island directly in VRAM:
• GPU-Driven Quadtree / Clipmap Terrain: Divide the island into nested concentric rings (Geometry Clipmaps) or a GPU-traversed Quadtree centered on the camera.
• Deterministic On-the-Fly Scattering (Zero RAM Footprint): Do not store transforms for millions of distant trees. For each visible terrain quadtree node, run a Compute Scatter Shader that samples your procedural noise/biome maps (height, slope, moisture) and outputs InstanceData directly into an AppendStructuredBuffer / DrawIndexedIndirect buffer.
• Floating Origin (FP64 World → FP32 Camera-Relative): Store world coordinates in double precision (double3) on the CPU/streaming layer, but subtract the camera's world position before uploading to GPU buffers. All GPU physics, raycasting, and rendering stay in high-precision camera-relative FP32.
• Physics Hydration Bubble (LOD-Based Physics):
	• 0m – 150m (Near): Full AVBD rigid bodies + custom mesh colliders/SDFs loaded into the active TLAS.
	• 150m – 1km (Mid): Static proxy colliders only (for long-range P03 ballistics/raycasts).
	• 1km+ (Horizon): Visual-only GPU instances with zero physics memory or solver cost.

2. Rendering Millions of Trees at 120+ FPS

Traditional triangle rendering chokes on dense foliage due to alpha-test overdraw and tiny sub-pixel triangles:
• Two-Pass Hierarchical Z-Buffer (Hi-Z) Occlusion Culling:
	1. Cull instances against the camera frustum and previous frame's Hi-Z depth pyramid in a compute shader.
	2. Render visible geometry, regenerate the Hi-Z pyramid, and run a second pass for newly exposed objects.
• Meshlets & Cluster Culling: Break high-poly hero trees into 64-triangle Meshlets (via Mesh Shaders) to cull individual branches/backfaces on the GPU before vertex shading.
• Geometric LODs → Octahedral Impostors:
	• Near: Full 3D meshlets with wind vertex animation.
	• Mid: Simplified low-poly trunk + cross-cards.
	• Far (Horizon): Octahedral Impostors: a single camera-facing quad per tree sampling a pre-baked 2D texture atlas of the tree viewed from 64+ angles, complete with normal and depth maps for accurate lighting.

3\. Island-Wide Shadows Without Melting the GPU

Rendering 1,000,000 trees into 4 Cascade Shadow Maps every frame will destroy frame times. Split shadows by distance:
• Virtual Shadow Maps (VSM) / Cached Shadow Clipmaps: Divide shadow space into a massive virtual grid (e.g., 16k × 16k equivalent) split into 128×128 physical tiles.
	• Static Caching: Only render shadow tiles where the camera moved or an object inside that tile actually moved (dirty flag from your physics TLAS). Static trees render into the shadow map once and stay cached across frames.
• Screen-Space Contact Shadows (Micro-Shadows): For grass, small rocks, and distant pine needles, march 8–16 steps along the light vector in the Depth Buffer. This gives crisp, pixel-accurate self-shadowing across the entire island for <0.3ms.
• Macro-Shadows (Heightfield / SDF Raymarching): For mountain-to-valley shadows and distant forest canopy shadows (1km+), raymarch the 2D Terrain Heightmap + Canopy Density Map in the lighting shader. It is completely free of shadow-map resolution limits and covers 50km+ effortlessly.

Updated Architecture Integration (world-streaming.md)

Add these hooks directly into your existing engine roadmap:
• S01 (Spatial Layer): Add a Camera-Relative Floating Origin and a 3-Tier Hydration Ring (Full AVBD → Raycast-Only TLAS → Visual Impostor).
• Rendering / World Streaming: Implement a GPU Compute Scatter Pass for procedural biomes, Hi-Z Instance Culling, Octahedral Impostors for distant flora, and Cached Virtual Shadow Tiles + Screen-Space Contact Shadows.

Also, we can use billboards which are 4 quads and bake the image.

we can use images as well and bake the lighting which slowly updates when you walk far enough (further ones update slower since they move less on screen).

That approach (baked image impostors with distance-based, amortized lighting updates) is the exact technique used by AAA open-world engines (like Horizon Forbidden West and Nanite/World Partition pipelines) to render infinite forests at locked frame rates.
By pairing Octahedral/Planar Image Impostors with Parallax-Driven Amortized Baking, you convert millions of dynamic 3D trees and shadows into single textured quads that cost virtually 0ms per frame once cached.

1. Parallax-Based Amortized Update Scheduler (The "Walk Far Enough" Rule)

Instead of updating distant impostor textures on a fixed timer, trigger updates based on angular parallax error: how much the viewing angle or sun angle has actually changed relative to that tree cluster:
• Angular Error Metric: For each tree archetype or world-space cluster, store the BakedViewDir and BakedSunDir. Each frame, compute the angular delta:
`deltaTheta = acos(dot(CurrentViewDir, BakedViewDir))`
• Distance-Scaled Thresholds: Multiply the angular error by screen-space projection size (1 / distance).
	• Near-Mid (150m – 500m): Re-bake when view shifts by > 3° or sun moves > 1°.
	• Far (500m – 2km): Re-bake when view shifts by > 10°.
	• Horizon (2km+): Re-bake only when the sun moves significantly (time-of-day shift), because walking 100 meters shifts a 5km-away tree by less than 1 degree.
• Frame-Budgeted Round-Robin Queue: Push dirty impostors into a GPU priority queue sorted by ErrorScore. Only render 2 to 4 impostor tiles per frame into a persistent Texture Array / Virtual Atlas. This spreads the baking cost evenly, so frame times never spike when you sprint or turn rapidly.

2. What to Bake Into the Impostor Atlas (G-Buffer Cards)

To make image impostors blend seamlessly with your 3D meshes and R08 lighting without looking like flat cardboard cutouts, bake a 3-Texture G-Buffer Card (using BC7 or fp16 atlases) rather than just raw color:
1. Albedo + Alpha Cutout (RGBA8): Base foliage/bark color + crisp alpha mask.
2. World-Space Normal + Self-Shadow (RGBA8): Encoded surface normals + baked ambient occlusion & internal branch self-shadowing. Even when you walk around the tree, dynamic directional sunlight still wraps accurately around the 2D card's normals.
3. Depth Offset (R16F): Stores per-pixel depth relative to the billboard plane. In the pixel shader, offset SV_Depth (conservative depth) so overlapping tree cards intersect cleanly with terrain and other trees without Z-fighting.

3. Hierarchical Cluster Impostors (Scaling to 10M+ Trees)

At extreme distances (2km+), rendering even 1 quad per tree creates too many vertices. Group distant foliage hierarchically:
• 0m – 150m: Full 3D Meshlets + AVBD Physics + Real-time Shadows.
• 150m – 800m (Individual Impostors): 1 camera-aligned quad per tree sampling the Amortized Impostor Atlas.
• 800m – Horizon (Chunk/Forest-Patch Impostors): Bake an entire 64m × 64m terrain tile (terrain + 50 trees + rocks + baked ground shadows) into a single Chunk Impostor Card. Because the ground shadows are baked right into the chunk's albedo/shadow texture, an entire mountainside of 100,000 trees renders in one single quad with full forest canopy shadows included.

4. Integration Into Your Engine Roadmap (world-streaming.md)

Add this directly as the visual tier of your streaming architecture:
markdown
- [ ] **W01: Amortized Impostor & Chunk Baking Pipeline**
      - Persistent GPU Texture Atlas for G-Buffer Impostors (Albedo, Normal+BakedShadow, Depth).
      - Parallax-error priority queue: schedules 2–4 offscreen impostor re-bakes per frame based on camera translation/sun delta.
      - Hierarchical Chunk Impostors for horizon tiles (bakes terrain + foliage + canopy shadows into single cards).
