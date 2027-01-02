# Cloth

How the cloth of a `ClothGroup` is solved, how it pushes parts and is pushed by them, how it tears, is mended and falls
asleep, and where its time goes. What a reviewer should refuse is in
[the module's own notes](../../mono.engine/deform/AGENTS.md). How to set cloth up in a game is in
[the tuning page](../../skills/atomic-cloth-soft-bodies/references/tuning.md). What is still open is in
[the cloth plan](../system-plans/cloth.md).

Speeds are studs a second, "a share of its drop" is how high a ball comes back, "a share of its speed" how fast. Numbers were
measured from 2026-12-19 to 2026-12-31 on a Ryzen 9 9900X with 12 cores, unless the text says otherwise.

## Who steps the cloth

Cloth is simulated on both sides from the same rows and is never sent. A server steps it because scripts read it and it pushes
parts. A client joined to that server steps its own copy and draws it. So a tear on the server and a tear on a client may differ.

- Studio's Play steps a server world and a client world. While no panel shows the server world it draws no cloth
  (`deform/Presentation.hpp`). While one does, the link leaves out what the server draws: `Transform`, `Bounds` and
  `EditableMesh` of a drawable cross only when it appears (`mono.engine/replication/src/Defaults.cpp`).
- An overlay or a promotion gives a store a new identity. Cloth keeps its state across it when the clock went on by one tick
  (`WorldLease.hpp`).
- `Substeps` count each 1/60 s (`SubstepsForStep`). A 30 tick server takes twice the substeps a tick, steps as a 60 tick one does,
  and costs about the same a second. With half as many, the cups of the bench's tablecloth were pressed onto the table.

## Islands

Each tick the groups that may touch the same moving part form an island (`ClothIslands.hpp`). Groups that share a
`DeformColliderGroup`, or where one follows cloth another draws, are joined too. Static and anchored parts join nothing. Islands
are solved side by side, and the groups of one island in entity order. They are built afresh each tick, so two nets that catch one
ball join on the tick both may reach it and part later, with nothing to merge. Building them took 43 to 44 us an unoptimised
ClothBench tick. Cloths on one Body are a chain in `SoftBodySystem.cpp`.

The last wave of cloth is solved beside the soft bodies (`ClothHandoff.hpp`). One that is pushed more than 4 studs in a step toward
another cloth, or toward a soft body, is met by that one a step late. The frame graph counts the second case as
`cloth pushed into a soft body late`.

## What is hard and what is soft

A `Fixed` lattice is a stopping net. It has tethers, links that are stiff or hard, and, when it pushes parts and never tears, a
stretch limit. The limit is an inelastic stop by design: it takes about 0.64 of a caught ball's energy. That is why such a net is
dead, and neither the knobs nor the integrator are. A `Spring` lattice has no tethers and no limit. Its springs store what a ball
puts in and give it back.

VBD holds a link as hard when it is stiff for its mass and substep (`HeldHard`). What such a link seems to store is the solver's
leftover error: read as energy it jumped by 0.148 of the scene's energy in one step. So the energy meter counts it as hard under
both solvers.

## Shapes cloth meets

`CollectPartColliders` finds the parts through the physics index, and adds every part written since the index was synced. The
index is older than what a script moved in its heartbeat, and with the index alone 16 particles stayed inside a part that had just
been moved there.

A sphere, a box and a cylinder (as a capsule) are met as they are. A hull, a mesh or a compound is met as its box.
`physics::ClosestPointOn` took 2.3 us a call on a hull of 6 points in an unoptimised build, and a particle may spend about 0.2 us
on a shape in a substep.

Edge contact runs three passes after the links: faces against 27 points of the shape, links against the shape, particles against
the shape. Each keeps to the side it was on as the substep began.

## What cloth tells a part

A part is told its speed with `physics::ApplyImpulse` and put in its place with `scene::BulkMoveTo`. The two are kept apart:

- Only the speed the contacts gave is told. An overlap that was there as a substep began, and what the stretch limit put back,
  move the part and give it no speed. Without this a brick 4 cm inside a taut sheet left it at about 1 stud a second.
- The place cannot be dropped. Without it a heap sinks through a trampoline.
- A part that is welded to others is pushed but not turned by cloth. Its island is not judged by the energy meter.

### A carried part

A part pushed by a group whose lattices are all `Spring` is carried (`Collider::Carried`): it goes through the substeps at the
speed its contacts leave it, and is told its end speed less its start speed. Without that, XPBD tells it about one share in
`Substeps` of what it gave the sheet, and an elastic sheet made up to 10 to 17 times the ball's energy. Carried, a ball and a
free sheet keep their momentum within 1% under both solvers.

- What the scene gave the part since a cloth last told it (`Collider::Gained`: its weight, a floor) is spread over the substeps.
- Under XPBD, what cloth pressed into a fixed shape gives a carried part is told over the step and never carried. Else a cloth
  pulled from under cups rams them along. VBD carries it, as its descent pushes the part against its inertia.
- A `Fixed` group and `MeshCloth` do not carry. Carried, a catch net comes back faster than the tables of `Bounciness.hpp` say,
  and cups on a pulled tablecloth slid 1.8 to 12 studs.

### Fast parts on a stiff sheet

Three iterations of a stiff sheet against a brick as heavy as the sheet do not converge. The links drag a stretched cell into the
brick, and a cut that outlives a substep stays, so the cell slides over the brick. No sweep and no face rule is missing.
`CarriedSubsteps` answers it under XPBD: a part under four cells across moves at most a fifth of a cell a substep, up to 64
substeps each 1/60 s. None of 32 bricks at 10 to 120 studs a second passes. The firing step costs 1.15 times as much at 60 ticks
and 1.07 at 30. Wider parts, the sheet's own fast particles and VBD do not take it: there, more substeps make energy or let
bricks through.

### The held rim

The held particles of a `Spring` group push a carried part under XPBD as a fixed edge would (`Collider::MeetsHeld`). They once
pushed nothing, so a 16 kg ball sank into the rim until a link beside it threw it out with 37 times the energy of its drop. It is
off where an anchor of strength 1 rides a part that physics moves, which would push that part with its own cloth.

## Bounciness

`ClothGroup.Bounciness` is the share of its speed that a ball thrown at 15 studs a second comes back with. Below 0 it is unset, and
the group steps by its typed `Damping` to the bit. It reaches only as far as the material does:

| lattice | solver | reached at 60 ticks | reached at 30 | by |
|---|---|---|---|---|
| `Fixed` (the catch net) | XPBD | 0.033 to 0.172 | 0.026 to 0.149 | `Damping`, from the tables of `Bounciness.hpp` |
| `Fixed` | VBD | 0.083 to 0.269 | 0.075 to 0.220 | the same |
| `Spring` (the elastic sheet) | XPBD | 0 to 0.84 | 0 to 0.84 | a contact loss |
| `Spring` | VBD | 0.50 to 0.71 | 0.50 to 0.71 | a dashpot on each link and 1.5 times the substeps |

- The `Damping` tables are the readings of `just cloth-bounce-sweep`, one a solver and tick rate. They live at `Damping` below 0.01,
  so a low `Bounciness` on a `Fixed` net slows every motion of it.
- The contact loss (`Collider::Bounce`, `ParticleSystem::LoseContact`) takes only speed that contacts give. A way in after the part
  left counts as new only past half the speed it may keep of the last. At the bottom of a dip gravity starts a ball a hair back in,
  and taken as its way in, that hair let a ball of 1.0 kg keep its whole rebound where 0.99 kg did not.
- Unset, an elastic sheet gives a ball back 0.84 of its speed under XPBD and 0.66 under VBD. VBD loses more because it holds back
  the lag of each soft link as a place, not as speed. At 48 substeps it gives back 0.79 to 0.80.
- A thing meant to lie still on an elastic sheet needs a `Bounciness` below 1. Unset, a heap hops on it for about 15 seconds.

## Fabrics and the elastic cap

`MaxStretch` above 1 on a `Spring` lattice is an elastic cap. Half way to it (`CAP_KNEE`) a second spring starts to pull, about 33
times as stiff as the link's own (`CAP_SHARE` 0.03). It stores what it takes and gives it back, where the stretch limit would lose
it. The elastic sheet stretched to 9.7 times its rest under a ball at 40 studs a second, and to under 2.6 with `MaxStretch` 3. The
cap's own work is 1.00 to 1.14 times the step, and the whole sheet up to 1.33 on a hard throw.

A `Fabric` other than `Custom` is read through, as the `Material` of a part is. The lattice steps by the row of
`scene::ClothMaterialOf` and its typed settings stay as they were. A group takes the lowest `Bounciness` of its fabrics while its
own is unset. On [the weight ladder](#the-weight-ladder):

| fabric | what it does | first bounce, share of the drop |
|---|---|---|
| `RubberMat` | never tears, 1.28 to 2.60 times its rest | XPBD 0.67 to 0.92, VBD 0.32 to 0.53 |
| `Net` | never tears, 1.03 times its rest, keeps the ball | under 0.01 |
| `Canvas` | tears under the 16 kg ball alone | XPBD 0.05 to 0.06, VBD 0.24 to 0.34 |
| `Silk` | never tears, folds, keeps the ball | 0.02 to 0.08 |

`Canvas` tears at 1.75 and not at 2, because at 2 VBD did not tear it. `Silk`'s numbers are chosen, not fitted to a real cloth.

## Tearing

A link longer than its rest times `TearStretch` tears as a step ends. The Shear and Bend links whose every way round crosses a
torn side tear with it, so a scrap falls free. A group tears by the smallest `TearStretch` over 1 among its lattices. The test runs
once a step: in each substep it cost 12 times as much and made no better net.

## Pieces

A piece is a set of particles that whole Stretch and Seam links still join. Its id is its lowest particle, so the rest keeps its id
when a scrap leaves. A piece may span lattices that are sewn together, and one lattice may hold several. It is held when an anchor or
a pin holds one of its particles, else free. Shear links add nothing: on each tearing tick measured, labels with and without them
were the same. Pieces are not saved and not sent, so a server script reads the pieces of the server's cloth.

Scripts read them with `ClothGroup:GetPieces()`, `ClothLattice:GetParticlePieces()` and `ClothLattice:GetStretch()`. There is no
event for a tear. A find took 36 us for 128 x 128 particles, against a budget of 50, and a step that tears nothing makes none.

### Each piece gathers for itself

With two or more pieces, each gathers the parts round its own box. With one box round all, a scrap falling from a net gathered all
31 parts it passed. Now it gathers 2 or 3.

### Self contact between pieces

Self contact passes over a pair that a whole link joins, or a pair of one piece that was built close. Two pieces meet however close
they were built. When torn links still counted, a scrap laid back over its rim went through it 27 times in one test.

### Drop

`ClothGroup:DropPiece(id)` takes a free piece out for good: frozen, not drawn, met by nothing, in no piece. A held piece refuses.
A step that tears drops by itself each free particle that no whole Stretch or Seam link holds. Such specks flew off at 117 to 161
studs a second. Larger scraps are a script's to drop.

### Mend

`ClothLattice:Mend()` rejoins torn links, but not those now longer than their rest times `TearStretch`, and none to a dropped
particle. Then it finds the pieces and builds the tethers again. Mending a scrap that had fallen 73 studs changed the speed of
particles by 118 to 438 studs a second. Passing its links over, by 3 to 6.

### Sleep

A free piece of torn cloth sleeps once each of its particles stayed under 0.5 studs a second for 0.5 s and nothing can reach it in
the next step. It stays in its group and keeps its ids and its part of the mesh. A moving or pushable shape in reach, another piece
in reach, a changed shape, other settings, a pin, a drop or a mend wakes it. A 64 x 64 sheet cut into scraps costs 58 to 64% less a
step once they sleep. A woken XPBD scrap moves to the bit as one that never slept. A woken VBD scrap differs by no more than a
nudge of 1e-4 studs makes.

Held pieces and whole cloths never sleep. Of 31 cloths in the demos five were ever still, and none of them was what the tick waits
for.

To look into it: `cloth sleeping particles` on the frame graph, `deform::SleepingOf`, and `deform::SetClothSleep(false)` to compare
a world against one that sleeps.

### The stress tint

`ShowStress` paints strain past rest over the strain allowed, white at rest and red at the limit. One step may take a side from 0.79
of its tear limit past 1, so cloth can tear before it was ever drawn full red. Colours are no patch of vertices, so the renderer
converts the whole mesh again in each tick the tint is on.

## Cloth on the graphics card

The card solves a group only when nothing but the picture depends on it, and its answer is frames late. `DeviceMaySolve` lists what
keeps a group on the processor: pushed parts, tearing, self collision, VBD, a script that reads or pins it, the stress tint, the
inertia block, a dashpot, a cap, dropped particles, unrolled UVs, and a shape that only a face test would stop. In ClothBench it
solves the 64 flags of the flag field: 0.46 to 0.61 ms for the host and 0.40 to 0.64 ms on the card, against about 6 ms of processor
time. Cloth that pushes parts stays on the processor by decision. A server has no card, and the two sides would disagree about
where the ball is.

## The energy meter

`StepEnergy.hpp` and `ClothEnergy.hpp` tell where the energy of an island went in a step: the air, `Damping`, spring damping, torn
links, places given to parts, and a remainder. A remainder above 0 is energy made, below 0 lost. It only reads. The remainder is
judged as a running sum from the start of a run and not step by step: while a closed sheet swings, a single VBD step is off by up
to 0.065 and the next ones give it back. It takes about 1.9% of an XPBD solve of the catch net.

A welded part, an anchor that moves, the inertia block, a script's edit or a new substep leaves a step unjudged. A step whose
substeps `CarriedSubsteps` raised is judged, because the last moves of its particles are scaled to the new substep.

## Standard scenes

Tests and comments name these scenes again and again. Each is built in
`mono.complexsims/suites/deform/tests/ClothSystem.cpp`.

### The catch net

`ThrowIntoNet`: a `Fixed` net of 8 x 6 studs and 32 x 24 particles between posts, and a 1.6 stud ball thrown at 15 and 40 studs a
second. It is judged at `Bounciness` 0, which is how a catch net is set: the edges hold within 0.001 studs, the ball stops within
2.5 studs of the plane and comes back at 15% of its speed or less. At the settings of a new group it comes back at 15.6% under XPBD
and 26.7% under VBD. "Closed" means `Damping` 1, `WindDrag` 0 and `Friction` 0, so that nothing is meant to lose energy.

### The elastic sheet

`FlingSheet`: a `Spring` lattice as large as the catch net, held on all four sides, `StretchStrength` 1, as heavy as the ball,
nothing to slow it, no weight, 12 substeps, 4 iterations. A ball must come back at 0.7 of its speed or more at `Bounciness` 1,
stretch the sheet to twice its rest or more at 15 studs a second, never pass, and the hit must make no energy. Older names call
this sheet P14's.

### The free sheet

A ball thrown at a sheet that nothing holds, without gravity, with a momentum of 50. After 30 steps the two must carry 50 within 1%.

### The weight ladder

`DropOnLadder`: a `Spring` sheet of 30 x 30 particles, 10 studs square, held on four edges 15 studs over a floor, `StretchStrength`
20 and `TearStretch` 3.55. Balls of 0.5, 1, 2, 4, 8 and 16 kg fall on it from 20 studs, half the masses of the video it follows. Each
stretches the sheet more than the last, and only the heaviest tears it and falls through. 3.55 lies in the one gap between the 8 and
the 16 kg ball that both solvers share (3.33 to 3.82). Light balls come back to 0.66 to 0.88 of the drop under XPBD and to 0.30 to
0.36 under VBD, and each solver is held to its own band. ClothBench shows the ladder as a station. It stays out of the test
`ClothBench stations pass`, which has no time left for it.

### The shredder

A hanging sheet of 64 x 64 particles cut into 4 x 4 squares. It shows what still scraps cost: 82% of the step under XPBD and 66%
under VBD before they slept.

## Where the time goes

A server running ClothBench took 19.5 ms a tick at 30 ticks a second and 10.4 at 60, at commit `d4416fffc`. Of it `deform.softbody`
took 13.9 and 6.2, and that span holds the last wave of cloth. The `Cloth` demo took 7.5 and 3.9. Some work was made faster since, so
measure before you compare. Solver time in a replay, one thread, ms a 30 tick step:

| item | ms | of it |
|---|---|---|
| trampoline | 12.4 | faces against bricks 4.1, stretch limit 2.5 (41 passes a substep), links against bricks 2.3, particles 1.3, links 0.8 |
| soft ball and the cover worn on it | 10.3 | 5.3 and 5.0, one after the other on one worker |
| tablecloth | 6.6 | |
| sail pile of `Cloth` | 6.4 | self contact 3.4, two shapes against 2,376 particles 2.4 |
| wring (VBD) | 4.7 | its contact search 2.2 |

ClothBench waits for the trampoline. It is one sheet that meets parts, and the order of its passes matters, so one worker does all
of it. Only parts of a sheet that nothing joins and no shape is near are split over workers (`LinkOrder`), each with 3,000 links or
more. VBD's sweeps are split by colour, and its contact search in fixed shares.

Where an answer differs from solving one by one: soft bodies pull their links in colours, and two cells of the self collision grid
that share a bucket meet in another order. All else gives the same bits at any number of workers.

## Tried and refused

Do not try these again without a new reason.

### In the coupling and the material

| idea | why it was refused |
|---|---|
| The carry in every group | Cups on a pulled tablecloth slide 1.8 to 12 studs, and the catch net bounces more than its tables say |
| A velocity pass on each contact after a substep | Wins the catch, but throws or drags the cups (up to 49 studs), in four variants |
| Giving the lost energy back to the island (FEPR projection) | Back at 0.28 to 0.61 of its speed, not 0.7: most goes to the net beside the ball. With places moved too it made energy |
| A dead catch by damping links under XPBD | A dashpot that strong lets a stiff sheet drop its load, leave cups behind and pass up to 38 bricks. Capped, or with four times the iterations, no better |
| The contact loss under VBD | Cups thrown off the tablecloth, or the ball let out |
| A rest length that creeps | Catches dead, and leaves the sheet bagged 6 to 20 studs deep |
| VBD with no lag held on soft links | Back at 0.84, but a heap on a `Spring` trampoline walks and a cup rides off |
| Twice the substeps for an elastic VBD group | Back at 0.74, but a cup on the yanked `Spring` tablecloth is thrown |
| A stronger face rule, or a face mode of its own | 3 to 5 of 32 bricks pass, as before: the solve lets them through, not the contact |
| More substeps for the sheet's own fast particles | The carry makes energy: links at 18 to 28 times their rest |
| A cap that starts at 0.75, or is stiffer or softer than 0.03 | Links pass `MaxStretch`; 0.01 and 0.1 each blew up in one run, by the rim fault that is mended now |
| Measuring a way out from the substep's start speed | It changes each contact, not only the turn at a dip's bottom |
| Splitting free pieces into systems of their own | It would pay on the shredder alone. They sleep in place instead |

### In speed

| idea | why it was refused |
|---|---|
| The stretch limit begun from the last substep's pulls | Halves its passes, but a yanked cloth drags a cup 1.0 studs for 0.18 |
| A list of self collision pairs kept over steps | The wring 3.8 times slower: cloth moves too far between steps |
| Links of the sail pile split over workers | Its shapes need a join in each iteration: links 0.5 ms became 0.65 to 1.0 |
| Sleep for whole still cloth | 3.3 of 30 ms at most, none of it on what the tick waits for |
| Volumes four at a time | The tetrahedra of a ball share its centre |
| `MeshCloth` links in colours | The skirt's largest stretch error from 20% to 34%: corner order carries a pin's hold down the sheet |
| Stretch limit batches passed over while nothing moved | 2.53 ms for 2.59: most of them have a neighbour that moved |
| Colours of 256 particles a range in VBD | No change |
| The card for groups with self collision and tearing in `Cloth` | Under 1.5 ms of worker time a tick to win |
| Two icosahedra a drawn particle | Twice the corners to send each step. Two octahedra are used |
| Drawing soft bodies inside the joint solve on the stepping thread | `deform.softbody` from 6.3 ms to 12.1 to 12.6: the caller then solved the chains itself |
| Strand sets side by side | 0.55 ms became 0.63: too little work |
| The card's vertices read back in shares | No change |

## Tools

| question | tool |
|---|---|
| What does each phase of a demo's cloth cost, and did a bit change? | `just cloth-capture`, then `just bench suite.engine.deform.bench.cloth-replay` |
| Do two builds step whole demos alike? | `just cloth-capture <directory>` with each, then `diff -r` |
| What does a plain sheet cost? | `just bench suite.engine.deform.bench.cloth-solvers`, and `suite.engine.render.bench.device-cloth` for the card |
| What does a tick of two builds cost? | `just bench --a` |
| How fast does a ball come back at each setting? | `just cloth-bounce-sweep` |
| Do the long cloth cases hold? | `just sims-test deform "[sims]"` |
| A question about the solver without an engine build | the lab in [mono.complexsims](../../mono.complexsims/README.md), a copy from an older commit |

## Short names in tests and comments

Some tests, probes and lab files still carry the short names of the plans this page came from.

| name | means |
|---|---|
| P1, P2, P3 | edges hold within 0.001 studs; the ball stops within 2.5 studs of the plane; it comes back at 15% or less |
| P5 (the bench) | a tear leaves no whole link far too long, and the scrap leaves the ball |
| P7 (pieces) | the promise of [the weight ladder](#the-weight-ladder) |
| P11 | `Bounciness` on the catch net is met within 0.03 |
| P13 | a hit makes no energy: at most 0.01 of the ball's entry energy |
| P14, P15 | the elastic sheet at `Bounciness` 1 (0.7 or more) and at 0 (0.05 or less) |
| S9 to S11, U10 to U13, U15 | [the energy meter](#the-energy-meter), the sweep behind [Bounciness](#bounciness), and the refused projection |
| S12, S13, U16 to U20 | [the carried part](#a-carried-part) under XPBD and VBD, and the readings that led to it |
| S14, S15, D12 to D14 | [Bounciness](#bounciness) on elastic sheets and its tables |
| S19 | [fast parts on a stiff sheet](#fast-parts-on-a-stiff-sheet) and the contact loss |
| S20 | [fabrics and the elastic cap](#fabrics-and-the-elastic-cap) |
| S22 | [the held rim](#the-held-rim), and the two later faults told under Bounciness and the energy meter |
| PS1, PS3, U1, K3 | [pieces](#pieces) and how they are found |
| PS2, PS8, U2, K22, K23 | [the weight ladder](#the-weight-ladder) |
| PS5 to PS7, PS9, PS13, U4, U6, D4, D7 | gather, self contact, [drop](#drop), [mend](#mend) and [sleep](#sleep) of pieces |
| PS10, D3 | [the shredder](#the-shredder) and the refused split |
