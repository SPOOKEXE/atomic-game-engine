# deform - module invariants

L9, `shared` tier. Cloth, soft bodies and strands: particle solvers (XPBD and
VBD) and the scene systems that step them. Server and client run the same code
from the same inputs.

The tests and benchmarks are in `mono.complexsims/suites/deform` and may include
this module's `src/`. `just sims-test deform` builds and runs them without the
rest of the engine.

## Dependencies

- `physics`, for the colliders a particle is pushed out of and the bodies it
  pushes back.
- `assets`, only for the built-in primitive meshes. A published mesh arrives
  through `scene`.
- No script VM. `script` binds its methods and calls down, so a server without
  scripting can still step these.
- No `render`. Particles go into scene rows and the renderer reads them.

## What a reviewer should refuse

- Wall-clock time in a step, or an unordered container walked into a result. The
  solver takes fixed substeps of the tick's delta. `Substeps` count each 1/60 s
  (`SubstepsForStep`), so a tick at any rate keeps each substep within
  1/(60 x Substeps) s and a 30 tick server steps as a 60 tick one does.
- An order that depends on memory layout or on workers. Constraints keep their
  built order, and a parallel pass colours them first so no two in a colour share
  a particle.
- Pinning a particle by its previous position only. Set both, or it gains speed
  when released.
- More compliance to hide an explosion. Look for too few substeps or a
  degenerate rest length.
- A soft body held only by compliance. A body pulled past a part it cannot pass
  hooks on it and is drawn out in spikes, so three limits in
  `SoftBodySystem.cpp` hold after the links: an edge is never longer than its
  rest by more than `EDGE_ROOM` of the body's reach (or its tear length by
  `TEAR_ROOM`), a particle never farther from its place on the Mesh than
  `LEASH` reaches, and a torn end never farther than `TORN_LEASH`. The room is
  a share of the body, not of the edge: a share of the edge lets a fine mesh
  climb a press. The cases `a soft ball swung through posts keeps its size and
  comes with its part` and `a press goes as deep into a finely meshed soft body
  as it is pushed` hold them.
- Work done four at a time or on another worker that does not give the answer of
  one by one, to the bit. `LinkBatches`, `NearLists`, `ShapeCodes`, `SelfGrid`
  and the VBD search's fixed shares (`OffsetContact.cpp`) each have a test that
  holds them to it.
- Two cloths solved side by side that may touch the same part or Body. Each
  step joins cloth groups into islands (`ClothIslands.hpp`): groups whose
  gather reaches one moving part (`SHOVE_REACH` past its margin), whose anchors
  or deform colliders ride one, that read one DeformColliderGroup, or where one
  follows cloth another draws. Static and anchored parts tie nothing. Only
  islands solve side by side; inside one, groups go in entity order, each
  readied after the one before it finished. `test.cloth-islands` keeps the
  islands and a hash of the step, which the island case in
  `mono.complexsims/suites/deform/tests/ClothSystem.cpp` holds equal on no pool, 1, 3 and every worker. Cloths
  on one Body are a chain in `SoftBodySystem.cpp`. The cloth step's last solve
  runs beside the soft bodies (`ClothHandoff.hpp`) only while `ClothMayReach`
  finds no soft body that may meet or read a part it pushes.
- A find of cloth pieces (`ParticleSystem::FindPieces`, cloth-pieces.md) on a
  step where no link changed, or a solve that reads `Pieces` but self contact
  (and the gather before it, below). Pieces are found as a group is built, at the end of
  a step that tore, after a `Mend` and after a drop, never otherwise (the
  `cloth piece finds` count, and the Mend case through `test.cloth-islands`).
  Its `PieceHash` holds them equal on no pool, 1, 3 and every worker. The
  union-find is `UnionFind.hpp`'s, shared with the islands; keep no third
  copy.
- Self contact that skips a pair a torn link joins, or a pair of two pieces
  because they were built close (cloth-pieces.md PS6). XPBD's `CollideSelf`
  skips only a pair a whole link joins (`SelfGrid::Follow` lists those, read
  again when one tears or is mended) or one of one piece built within two
  thicknesses; VBD's `FindSelfContacts` skips a feature built within its
  radius only in one piece. Skipping torn links let a flap laid back over
  the rim it tore from fall through it; the case `a torn flap laid back over
  its rim and pressed by a ball never passes through it` holds it.
- A dropped particle (`ParticleSystem::Dropped`, cloth-pieces.md PS7) that
  anything moves, meets or draws. `Drop` freezes it (inverse mass 0, Previous
  at Positions), tears every link to it and labels it `NO_PIECE`; colliders
  skip it through `Collides` (which `MaskCollisions` rebuilds from `Dropped`
  each step), self contact in `CollideSelf` and `FindSelfContacts`, the
  gather through its label, the spheres as `ParticleLook::Gone`, and `Mend`,
  `Pin` and `Place` refuse it. A drop sets the meter's `Fresh` and bumps no
  `Edits`: what the particles held leaves between steps and the next start is
  read without them, so that step is judged (the case `a dropped piece stays
  where it was, draws and meets nothing and leaves the meter judged`). A step
  that tears drops each free particle it leaves with no whole Stretch or Seam
  link (`DropLoneParticles`, D7); the `[slow]` case `a particle a tear leaves
  alone is dropped where it is, not flung` holds it.
- A sleeping particle (`ParticleSystem::Asleep`, cloth-pieces.md PS13) that a
  step moves, or one left asleep when something can reach it. Only a free
  piece of a torn group of two or more pieces sleeps, once each of its
  particles stayed under `STILL_SPEED` for `SleepAfter` (`Settle`, at a
  step's end); held pieces and untorn groups never do, and keep their bits.
  `WakeTouched`, as a step begins, wakes a piece a moving or pushable shape
  or another piece's particles may reach in the step, or whose still shapes
  changed, and every sleeper under other settings or step length; a write
  that bumps `Edits`, the inertia frame, a drop, a Mend and a find that
  relabels a sleeper wake every one. Sleepers are out of `Collides`, weigh 0
  in both solvers and are skipped by `CollideSelf`, `FindSelfContacts`,
  `NearLists` and VBD's link duals; VBD keeps their contacts in
  `Descent::Dormant`, so a woken one starts warm. The meter counts them as
  held and each sleep or wake sets `Fresh`. Captures append the sleep fields
  only when a particle was still or asleep. The cases `a still scrap of torn
  cloth sleeps, ...` (XPBD, not a bit from a twin never slept) and `a still
  scrap of VBD cloth sleeps, ...` (`[slow]`) hold it.
- A `Mend` that rejoins a link the next step would tear again, or leaves the
  tethers as the tear left them. It skips links now longer than their rest
  times the group's TearStretch (`ParticleSystem::Mend`, as `TearLattice`
  reads them), tears again the Shear and Bend links it rejoined with no
  whole way round, finds the pieces and retethers through ClothSystem's
  `Retether`, never `ParticleSystem::Retether` alone, which would tether
  Spring lattices (cloth-pieces.md PS9). Mending every link of a scrap
  fallen 73 studs changed particle speeds by 118 to 438 studs/s in the step
  after; skipping, by 3.1 to 6.4. The cases `a torn Fixed lattice mended with
  its scrap close by is one piece with its tethers back` and `a scrap
  mended from far off stays torn and throws nothing` hold it.
- A wait inside that joint solve for an item not yet taken. Item 0 readies the
  soft bodies on the stepping thread and the body chains wait only for it;
  under a busy pool the caller is one of few threads, so it must not wait on
  or hoard the chains.
- A second way to find the parts particles meet. Cloth, soft bodies and strands
  all gather through `CollectPartColliders` (`PartColliders.cpp`): the physics
  index (`physics::CollidersInBox`) plus every part written since it was synced,
  since a script's heartbeat moves come after `SyncBroadphase`. A store walk per
  group is what it replaced; it runs only in a world with no physics index.
  A cloth group of two or more pieces gathers round each piece's box
  (`GatherPieces`), so a scrap fallen away does not widen the rim's; one of a
  single piece keeps its one box and its bits, and a dropped particle
  gathers none. The `[slow]` case `a piece falling from a torn net gathers
  only the parts near it` holds the count.
- A meter that writes what a step reads. `ParticleSystem::Profile` and
  `ParticleSystem::Energy` (`StepProfile.hpp`, `StepEnergy.hpp`) and the island
  energy `test.cloth-energy` keeps (`ClothEnergy.hpp`) only read; the case `the
  cloth energy meter changes no bit` holds a metered step to the bits of one
  that is not. A link VBD holds hard (`HeldHard`) is hard to the meter too.
- A write to a group's particles, links or masses between its steps that sets
  neither `StepEnergy::Fresh` nor a mark in `ClothSystem.cpp`'s ready (bump
  `GroupState::Edits`). The meter takes the last step's end as the next start
  and keeps each particle's mass and each link's softness until `Fresh` is set
  or the substep changes (`Weigh`); a checked build reads the start again with
  nothing kept and stops where the two differ. A new substep alone leaves the
  step unjudged; one `CarriedSubsteps` raised, with the particles' last moves
  scaled to it, sets `Fresh` and is judged (`ClothEnergyIsland::Rescaled`,
  cloth-remake.md S22).
- A change that moves the catch net's rebound with `Bounciness.hpp`'s tables
  left as they were. A set ClothGroup `Bounciness` replaces `Settings::Damping`
  by those tables, one a solver and tick rate, the step's length choosing it,
  which are `just cloth-bounce-sweep`'s readings: run it again and rewrite
  them. The `[slow]` case `a ClothGroup's Bounciness is how fast a ball thrown
  into its net comes back` holds them within 0.03 at 60 and 30 ticks. Below 0
  it is unset and the row's `Damping` steps as typed, to the bit.
- A change that moves P14's Spring sheet's rebound with `Bounciness.hpp`'s
  Spring table left as it was, or that lowers `SPRING_FLOOR`, damps an XPBD
  Spring lattice or changes the contact loss, without the Spring rest cases
  (tipped brick, heap, tablecloth, trampolines, each over `Bounciness` unset,
  0, 0.5 and 1) run again. Under XPBD a set `Bounciness` on a group of only
  Spring lattices gives a carried part back at most that share of the
  velocity it came in at (`Collider::Bounce`, `ParticleSystem::LoseContact`,
  cloth-remake.md S19; once it went back out, a way in is new only past half
  the speed it may keep of the last, S22), taking only speed its contacts give
  each substep, never a place; the dead catch (P15) is that loss. XPBD Spring lattices take
  no dashpot: one that changes the rebound lets bricks through the Spring
  trampoline and walks the XPBD Spring heap. Under VBD a set `Bounciness`
  puts a dashpot on each Spring lattice link (`ParticleSystem::LinkDampings`,
  a damping ratio from that table, held to 0.5 and up) and steps a group of
  only Spring lattices at 1.5 times its substeps; a stronger dashpot, or the
  contact loss in its substeps or on the speed told, throws cups off the
  Spring tablecloth. The table is
  the hidden `fling probe: P14's sheet by tick rate and speed` readings, held
  by the `[slow]` cases `a Spring sheet's Bounciness is how fast a ball thrown
  into it comes back under VBD` and `... under XPBD`. XPBD still solves a set
  `LinkDampings` in the link's own update, in `LinkBatches` and one by one
  alike to the bit; VBD adds it to its Rayleigh damping. Unset, it is empty
  and nothing reads it. A step capture appends it only when set, so unset
  captures keep their bytes.
- A change to the elastic cap (`ParticleSystem::LinkCaps`, `ElasticCap`) or to
  a fabric's row (`scene::ClothMaterialOf`) without the `[slow]` cases `a
  MaxStretch stops a thrown ball short of it and gives it back` and `a
  never-tearing fabric takes every ball of the ladder and a Canvas only the
  heaviest` run again. A Spring lattice's `MaxStretch` above 1 gives each of
  its links a one-sided compliant pull from half way to it (`CAP_KNEE`), at
  `CAP_SHARE` of the link's own compliance: XPBD solves it after the links as
  a tether with a compliance, VBD adds it as an energy, and the meter counts
  it in the link's elastic store. A stiffer cap (`CAP_SHARE` 0.1) blew up
  under XPBD at 60 ticks in the lab, and a later knee (0.75) let links past
  `MaxStretch`. Unset, `LinkCaps` is empty, nothing reads it and a capture
  does not write it. A `Fabric` other than `Custom` is read through, as a
  part's `Material` is unless its `PhysicsProperties` are `Custom`: the
  lattice steps by the fabric's row in place of its own typed settings,
  writing none of them, and gives its group a `Bounciness` while the group's
  own is unset (the lowest of its fabrics').
- A pushed part carried through the substeps (`Collider::Carried`) by anything
  but a group whose lattices are all Spring, without the catch, tablecloth and
  heap cases and `just cloth-bounce-sweep` run again. Carried, a part goes on
  at the speed its contacts leave it and is told its end speed less its start
  speed, so an elastic sheet gives back what it took instead of making energy
  (cloth-remake.md S12). A Fixed lattice is a stopping net: carried, its catch
  comes back faster than `Bounciness.hpp`'s tables say. Under XPBD what cloth
  pressed into a fixed shape gives a carried part is told over the step, never
  carried, or a yanked tablecloth rams its cups along; VBD carries it, its
  descent pushing the part against its inertia, and the Spring tablecloth case
  holds the cups to it. MeshCloth keeps the old coupling. Both solvers carry
  (S13): VBD not carried tells a part its contacts' average over the step, not
  its end speed, and a free sheet then gains momentum. Under XPBD a carried
  group takes more substeps while a part under four cells across moves over a
  fifth of a cell a substep (`CarriedSubsteps`, S19), its particles' last
  substep's move scaled to the new length; without it the links drag a
  stretched cell through a fast brick. Raised for a ball on an elastic sheet,
  or for the sheet's own fast particles, XPBD's carry makes energy, and under
  VBD more substeps let bricks through, so neither takes it. Under XPBD a
  carried part is pushed by the group's held particles too
  (`Collider::MeetsHeld`, S22) while every anchor of strength 1 is free or on
  a part the physics does not move; without it a heavy ball sinks into a held
  rim and the links beside it throw it out with 37 times its drop.
- A setting the device's solver lacks, with no line for it in `DeviceMaySolve`
  (`ClothSystem.cpp`). The GPU would draw that cloth as if the setting were off.
- Anything in the simulation that reads what a device returned. It is frames old
  and serves only the drawn box and the hand back to the CPU.
- A cloth draw that writes the Colour stream while its group's `ShowStress`
  is off, but the one white write that clears a tint (cloth-pieces.md PS12).
  A colour write is no vertex patch: the renderer converts the whole mesh
  again (`render::BuildMeshData`, 40 to 63 us for a 30 x 30 lattice on
  `release`). On, the tint reads strain past rest over the strain allowed
  (`TintLimit`), a second output of `ParticleStretches`' one pass, so a
  cloth at rest is white; `StretchOf` keeps its own share. The case
  `ShowStress tints both sheets by each particle's stretch and off leaves the
  mesh white` holds both.
- A drawing write into a mesh the author owns (a soft body in place) without
  `scene::NotePresentedEdit` after it. Replication would send each picture as an
  edit, as it did from a Studio Play server a panel shows. A cloth, strand or
  soft body's own rows need nothing: the link never sends them as changes.

Measure with `just bench suite.engine.deform.bench.cloth-solvers`, and the GPU with `just bench suite.engine.render.bench.device-cloth`.
`just cloth-capture` then `just bench suite.engine.deform.bench.cloth-replay` gives each demo cloth's cost
by phase and a hash of its answer. What limits cloth, and what was refused, is in
[cloth-performance.md](../../docs/system-plans/cloth-performance.md).
