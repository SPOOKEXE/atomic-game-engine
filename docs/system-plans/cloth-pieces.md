# Cloth pieces plan

**Status: PS1 and PS2 done in the lab (U1 equal; U2 a common gap at StretchStrength 20; U4 a far Mend throws cloth); PS3 to PS5, PS7 and PS8 done in the engine (P2 to P5, P8, D7 with PS7, and P7 with PS8 under XPBD and under VBD all but the rebound, as in the lab); PS6 and PS9 next.** Branch: new (hooks into cloth tearing and islands). Checked
against `f5de8912f` on 2026-12-19; line numbers are that commit's (the working
tree holds another agent's uncommitted S14 edits in deform). Tags: [M] measured
here, [C] read in code, [D] deduced from code, [U] the user said it, [W] from a
video or page, [G] a guess with a probe.

## Goal

When cloth tears, the engine knows which particles still hang together: each
connected **piece** has an id, a held or free flag, a particle count and a stress
reading, so a script, the bench and the renderer can tell the ragged hole and the
flaps on the rim from a scrap that fell away, and the solver can treat pieces
apart where that pays.

| budget | limit | scene, size, machine, build | today |
|---|---|---|---|
| piece find | 50 us a tearing step at 128 x 128 particles; 0 on a step with no tear or mend | one group, `release`, Ryzen 9 9900X | does not exist; a scratch union-find over a grid's row and column links: 2.5 us at 32 x 32, 10.3 at 64 x 64, 44 at 128 x 128, 175 at 256 x 256 [M] (a scratch uf.cpp outside the repo, g++ -O2, best of 50, one ring torn) |
| untorn cloth | every captured step and `test.cloth-islands` hash the same bits as before | `just cloth-capture`, island case on 1, 3 and every worker | n/a |
| memory | 4 bytes a particle, only in a group that has torn | any | 0 |
| weight ladder | same drop, ball masses 1, 2, 4, 8, 16: only 16 tears, the ball falls through, the rim keeps the flaps | P7, XPBD and VBD, 60 and 30 ticks | lab ladder (PS2): P7 holds under XPBD; under VBD all but the rebound [M]. Engine ladder (PS8): the same, its peaks within 2.0% of the lab's [M] |
| stress tint | 0 bytes when off; on: one Colour stream write a drawn frame | 30 x 30 lattice: 2 x 900 x 16 B = 28.8 KB a frame [D] | does not exist |

Real uses [U]:
1. A trampoline that takes heavier and heavier balls, bounces them, and tears
   under the heaviest; the ball falls through and the torn edge hangs from the rim.
2. A sail or banner shot through: scripts learn a piece came free (score, sound,
   despawn), the flaps stay on the mast.
3. An assembly of lattices sewn by seams (a tent, a bag) that tears at a seam:
   one piece becomes two, across lattice borders.

Reference [U][W]: the user's video. Take: the ladder of masses at one drop, the
stretch shown as a share of the tear limit, the ragged hole, the ball through,
the edge hanging. Leave: the round rim (a lattice is a rectangular grid,
`deform/include/engine/deform/Lattice.hpp:3-9`); the bench uses a square sheet held
on four edges, which is what the lab and engine trampolines already are.

## Decisions for you

Taken: D1 to D6 as recommended on 2026-12-19. D7 as recommended on 2026-12-20 (the tear step drops lone particles; bigger scraps stay with D4), built with PS7. Build order taken the same day: PS1 and PS2 in the lab now, PS3 to PS9 in the engine once cloth-remake.md S14 lands, before S16.

| # | question | recommended | if not |
|---|---|---|---|
| D1 | The word. `GroupPieces` and `PiecesOf` already name a group's authored rows inside `ClothSystem.cpp` (K9). | Public word "piece"; rename the internal pair and the field `ActiveGroup::Pieces` to `GroupRows` (new), `RowsOf` (new) and `Rows` in PS3 | Call them "scraps" or "fragments" in the API; nothing internal moves |
| D2 | How a script learns of a tear | Polled methods in PS4 (`ClothGroup:GetPieces()` (new), `lattice:GetParticlePieces()` (new), `lattice:GetStretch()` (new)); an event later only if a game needs one | A `PieceTorn` (new) event on ClothGroup in PS4: a new `SignalKind` in both VMs (K15), about twice PS4's work |
| D3 | Split a free piece into its own ParticleSystem (own island, parallel, sleep) | Labels only; split only if PS10's measurement says so | Split up front: index remap, captures, anchors, tethers and the per-lattice mesh (K11) all change before anyone knows it pays |
| D4 | Who removes scraps | A script method `ClothGroup:DropPiece(id)` (new), no new property | Properties on ClothGroup such as `MaxScraps` (new) and `ScrapLifetime` (new): a schema change, and the engine picks which go |
| D5 | Stress tint on screen | `ShowStress` (new) debug toggle on ClothGroup in the spare `Reserved` byte (K1), like `ShowParticles`; a component change, so `just components-check` | Bench text only (HUD lines from `lattice:GetStretch()`), no component change |
| D6 | Where the ladder is judged | A `[slow]` deform case is the gate; the ClothBench station prints PASS or FAIL but stays out of `ClothBench stations pass`, which has no headroom left (K20) | Judged in the e2e too: S17's 50 s budget must be re-earned first |
| D7 | Specks: a free piece with no whole cell (a single particle, or a string). In the engine it draws nothing (every triangle round it has a torn edge, K11 [D]), but it is still solved, and since PS5 gathers round a box of its own (K14). `tear` leaves 2 to 11, flying off at 79 to 90 studs/s (PS2) | Open, proposed by PS2: the tear step drops them itself, as PS7's `DropPiece` does, so no script has to; bigger scraps stay D4's | D4 only: a script finds them with `GetPieces` and drops them |

Assumed, say if wrong:
- Pieces are runtime only. Nothing saves or replicates them; a server and a client
  each tear their own cloth (K2), so a server script reads the server's pieces.
- Piece ids are numbers that live only in the process (rule 4 is about what
  crosses a wire); an id is the lowest particle index in the piece, so a piece
  keeps its id when a scrap leaves it.
- Soft bodies and strands get no pieces.
- `Mend` stays per lattice and rejoins only links whose ends are near enough to
  hold (PS9); far ones stay torn and are not counted.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | Authored rows: ClothGroup, ClothLattice, ClothSeam, ClothAnchor | `mono.engine/scene/include/engine/scene/deform/Cloth.hpp:6-22`, ClothGroup `:108-140` with `ShowParticles` `:133` and `Reserved[1]` `:139`, `TearStretch` `:157`, ClothSeam `:191-200` (no tear setting of its own) | the authored graph: lattices are nodes, seams are edges between two lattices' edges | only D5's toggle |
| K2 | Particles are runtime only, rebuilt when rows change; nothing per tick replicates; server and client may drift | `Cloth.hpp:19-22`; `mono.engine/deform/include/engine/deform/ClothSystem.hpp:13-17` | pieces need no save or wire format | nothing |
| K3 | One ParticleSystem per group; link kinds are Stretch, Shear, Bend, Seam, Tether. There is no Spring kind: Spring is a lattice's stretch mode | `mono.engine/deform/include/engine/deform/ParticleSystem.hpp:70-92`; `Cloth.hpp:84-95` | the live graph: particles are nodes, whole links are edges | add `Pieces` (new) labels |
| K4 | What holds cloth together: `Holds` is whole Stretch, Shear or Seam; Bend and Tether do not | `mono.engine/deform/src/ParticleSystem.cpp:85-88` | the piece rule already exists, used by `Retether`'s Dijkstra `:208-260` | reuse the rule |
| K5 | Tearing: `TearLattice` tears any non-tether link past `TearStretch`, then `TearAcrossCuts` tears each Shear and Bend link whose every way round crosses a torn side; once a step, at its end | `ParticleSystem.cpp:90-148`, called `:478-500`; per substep cost 12 x and was dropped (`:133-135`) | after a tear, Stretch and Seam alone decide connectivity [D] (U1) | call the piece find when `torn > 0` |
| K6 | ClothSystem always sets `TearLattice`; a group's `TearStretch` is the smallest of its lattices'; tearing groups have no stretch limit | `mono.engine/deform/src/ClothSystem.cpp:1519-1537` | one tear setting a group | nothing |
| K7 | `Mend` sets every torn link inside a lattice whole, bumps `Edits` and forces a triangle recount; it does not retether | `ClothSystem.cpp:1885-1902`; tethers rebuilt only on tear (`ParticleSystem.cpp:500`) and retune (`ClothSystem.cpp:460`) | rejoin exists | relabel, retether, skip far links (PS9) |
| K8 | Script surface: `GetTornCount`, `Mend`, `GetParticles`, `LinksOf` | `mono.engine/script/src/ClothMethods.hpp:12-87`; `ClothSystem.hpp:93-104` | the pattern for new methods; bindings in `mono.engine/script/bindings/api-dump.json` | PS4 methods |
| K9 | `GroupPieces` and `PiecesOf`: a group's lattices, seams and anchors by entity | `ClothSystem.cpp:915-930`, used `:943`, `:966` (field `ActiveGroup::Pieces`), `:1385`, `:1459` | name clash with this plan | rename (D1) |
| K10 | Islands: union-find over groups per step, lowest index root, path halving; copied from `physics/src/SolveOrder.cpp` | `mono.engine/deform/src/ClothIslands.hpp:1-20`, `ClothIslands.cpp:11-27`; tied in `TieIslands` `ClothSystem.cpp:1275-1320` | grain is a whole group; islands built 43 to 44 us a `dev` tick on ClothBench (cloth-remake S6) | nothing unless PS10 splits |
| K11 | Drawing: each lattice is one EditableMesh over its contiguous particle range `[First, First + count)`, two sheets; triangles with a torn edge are dropped on the next draw | `ClothSystem.cpp:551-680`, `TriangleLinks` built `:271-290`, recount `:575-590` | torn cells already vanish; a split would break the contiguous range | tint via the Colour stream (`mono.engine/scene/include/engine/scene/editable/EditableMesh.hpp:95-105`) |
| K12 | Triangles are held today as indices: `Lattice::Triangles`, `ParticleSystem::Faces`, each slot's `Drawn` | `Lattice.hpp:51-67`; `mono.engine/deform/src/Lattice.cpp:166-168`; `ClothSystem.cpp:61-79` | the user's "not held in memory" is true of positions, not of index lists | nothing here; S19's Face mode builds quads from corners |
| K13 | Edge mode already keeps shapes off stored triangles (`CollideFaces`); a torn triangle is a hole | `mono.engine/deform/src/ParticleSystem.cpp:1528-1545`, `MarkWholeFaces` `:794-809`; `ParticleSystem.hpp:304-308` | a cell with a torn side is no face, with no piece label needed | nothing |
| K14 | Gather: one box round every particle of a group, plus margin | `mono.engine/deform/src/PartColliders.cpp:94-117` | a scrap 40 studs below widens the box to the rim and ties the group to whatever lies between [D] | per-piece boxes (PS5) |
| K15 | Script signals: `SignalKind`, queued and fired in insertion order; contact signals as the pattern | `mono.engine/script/include/engine/script/Signals.hpp:52`; `mono.engine/script/src/ContactSignals.cpp:1-65` | how an event would be added | only if D2 says event |
| K16 | Self contact skips any linked pair, torn links included, and pairs built close | `mono.engine/deform/src/SelfGrid.cpp:9-37`; `mono.engine/deform/src/ParticleSystem.cpp:1744-1749` | a flap never meets the rim particle it tore from [D] | skip only pairs in one piece (PS6, gated by U6) |
| K17 | Device refuses any group that has torn or may tear | `ClothSystem.cpp:840-860` | labels never reach the GPU | nothing |
| K18 | Step capture archives Links with `Torn` and Faces | `mono.engine/deform/src/StepCapture.cpp:19-55` | labels can be rebuilt from Links on load | rebuild on load, no format change |
| K19 | Energy meter rule: a write between steps bumps `GroupState::Edits` | `mono.engine/deform/AGENTS.md` (meter bullets); `Mend` already bumps | dropping a piece must bump too | PS7 |
| K20 | ClothBench tear wall station; `ClothBench stations pass` takes 47.75 to 50.00 s against a 50 s budget | `mono.engine/examples/assets/scripts/ClothBench.luau:466-509`; cloth-remake.md S17 row | the station shape and HUD print | new station outside the e2e (D6) |
| K21 | Lab: a copy of deform at `e5eed33a9`, one lattice a cloth, no seams; scenarios `tear` and `trampoline`; the viewer colours links by stretch | `mono.complexsims/AGENTS.md`; `mono.complexsims/lab/Cloth.hpp:1-12`; `mono.complexsims/lab/Viewer.cpp:124-129`; `mono.complexsims/lab/Scenarios.cpp:160-200` | where the finder and the ladder are proved first | `lab/Pieces.cpp` (new), a `ladder` (new) scenario, `--ball-mass` (new) |
| K22 | Stretch as a share of the tear limit is already measured in a test | `mono.engine/deform/tests/ClothSystem.cpp:898-990` (`overlong`) | the readout's formula: length / (Rest x TearStretch) | becomes `StretchShare` (new) |
| K23 | The lab trampoline (Spring, 30 x 30, 10 studs, four edges held, ball 1.6 of mass 1, XPBD, carried) tears and lets the ball through | `complexsims_lab trampoline --coupling carried`: untorn peak link stretch 1.393, 1.524, 1.803 at 10, 20, 30 studs/s; `--tear 1.7` at 40 tears 85 links (first at tick 70) and the ball falls to the ground; `--tear 1.5` at 30: XPBD 89 torn, VBD 73 [M] | the ladder's physics works before any piece code | binary built 2026-12-19 23:00 from a tree with uncommitted lab edits, so PS2 measures again |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | Do labels over whole Stretch and Seam links equal labels over `Holds` (adds Shear) on every tear step? | half the links to scan | PS1: both finders on every tear tick of `tear` and `trampoline --tear 1.5`, XPBD and VBD | equal: scan Stretch and Seam only; not equal: use `Holds` | Equal on every tear tick of `tear` and `trampoline --coupling carried --tear 1.5 --speed 30`, XPBD and VBD, 60 and 30 ticks, 1 to 3 tear ticks a run [M] (PS1). Scan Stretch and Seam |
| U2 | Is peak stretch monotone in ball mass at one drop, and is there a gap of 3% or more between masses 8 and 16? | the ladder needs one `TearStretch` between them | PS2: lab `ladder` with `--ball-mass` 1 to 16, both solvers, 60 and 30 ticks | a gap: pick TearStretch in it; no gap: change StretchStrength, then fall back to a speed ladder | Monotone in mass on all four runs [M]. At StretchStrength 10 each solver has a gap but no TearStretch fits all four (VBD's 8 at 30 ticks peaks 5.734 x rest, XPBD's 16 5.341). At 20, one gap: 3.329 to 3.824 (14.9%); TearStretch 3.55. At 40 it closes again (PS2) |
| U3 | What a free scrap costs a group that keeps it: its share of the solve, and how far it widens the gather | decides D3 and PS5's value | PS5 and PS10: `cloth colliders gathered` and a per-piece particle share, before and 2 s after the scrap leaves, ladder and a shredder scene | see PS10's rule | The gather, from PS5: ClothBench's tear wall met 21 colliders with its scraps at 60 ticks (9 at 30) and meets 6 with one box a piece; its replayed step went from 1420 to 1437 us to 1003 to 1011 at 60 ticks and from 2150 to 2157 to 1944 to 1946 at 30 [M]. The solve share is open (PS10) |
| U4 | Mend on a scrap far away: what speed does the yank give particles in the step before the link tears again? | a far Mend may throw cloth | lab: tear, wait 1 s, Mend, read the fastest particle next step | over 50 studs/s: PS9 skips links longer than Rest x TearStretch | Over: mending every link 1 s after `tear` moves particles 77 to 115 studs in one step (2700 to 6600 studs/s) and 23 to 80 links tear again; the ladder's VBD scrap is pulled 11 to 12 studs off the floor in one step, though it ends the step at 11 to 13 studs/s. Skipping links past Rest x TearStretch: no speed changes by over 11.8 studs/s, none tears again [M] (PS2). PS9 skips them |
| U5 | Does a mended Fixed lattice stay untethered? | a mended flap would sag past its tether slack | engine case: tether count before tear, after tear, after Mend | fewer after Mend: PS9 retethers | [D] yes, from K7 |
| U6 | With SelfCollision on, does a flap pass through the rim particle it tore from? | decides whether PS6 is built | engine case after PS3: tear a flap, fold it back with a pushed ball, count crossings | none: PS6 dropped and written in Tried and rejected | [G] yes, from K16 |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | `ParticleSystem::Step` tear (K5) | `Pieces` (new) | labels and piece count | ParticleSystem | step end, after `TearLattice`, only when `torn > 0` | empty `Pieces` means one piece per seam-connected set, as built |
| join | ClothSystem `Build` | `Pieces` | first labels: lattices joined by seams share a piece | ClothSystem | on rebuild | rebuild runs the finder once |
| join | `Mend`, `DropPiece` (new), `Pin` | `Pieces`, tethers, `Edits` | relabel, retether, energy freshness (K19) | ClothSystem, under the caller's tick | between steps | a stale label after Mend: PS9's case fails |
| join | gather (K14) | islands (K10) | boxes per piece, the bodies they reach | ClothSystem | before islands, each step | one piece: the box of today, same bits |
| map | labels | StepCapture (K18) | nothing archived; rebuilt from Links on load | StepCapture | load | replay hash differs: PS3's gate |
| join | labels | Publish (K11) | per-vertex Colour when `ShowStress`; a drop forces the triangle recount (`TornSeen = SIZE_MAX`, as Mend does at `ClothSystem.cpp:1898`), since it tears links without moving `state.Torn` | ClothSystem on the presenting side | each draw, after the finish | off: no stream written; no recount: a dropped piece keeps drawing |
| join | `DropPiece` | `MaskCollisions` (`ClothSystem.cpp:465-477`, run each step `:1497`) | a per-particle `Dropped` (new) mask the step's mask rebuild reads, so the drop survives the rebuild | ClothSystem | each step | written into `System.Collides` alone it is lost next step |
| join | Mend (PS9) | ClothSystem's `Retether(store, state)` (`:377-392`) | tethers rebuilt through `UntetherSprings`, never `ParticleSystem::Retether` alone, which would tether Spring lattices | ClothSystem | between steps | Spring lattices tethered after a Mend |
| join | script `DeformMend` (`mono.engine/script/src/ClothMethods.cpp:332-340`) | cloth Mend | relabel and retether only in the ClothLattice branch; soft bodies share the method | script | call | soft bodies unchanged |
| link | piece id | scripts | lowest particle index in the piece | ClothSystem | valid until the next step that tears or mends | a stale id: `DropPiece` returns false |
| join | `test.cloth-islands` record | island case | per-island piece count and a hash of labels, `PieceHash` (new) | ClothSystem | while armed | not armed: nothing kept |
| join | ClothBench ladder station | `ClothBench stations pass` | nothing (D6) | bench | | |

Not touched: save files and old data (runtime only, K2), replication, input,
audio, editor and undo (no authored row changes, but D5's byte), the GPU kernels
(K17), soft bodies, strands, MeshCloth.

## Model

**Rule:** a piece is a connected set of particles over whole Stretch and Seam
links, labelled by its lowest particle index; labels are recomputed only where
links change (a tear, a mend, a build, a drop) and are only read, never steered,
by anything that decides the tick, except the gather box and, if PS6 earns it,
self contact.

Two graphs, both already in the code:

```
authored:  ClothLattice --ClothSeam--> ClothLattice      (K1; built into Seam links)
live:      particle --whole Stretch/Seam link--> particle (K3, K4)
piece   =  connected component of the live graph; may span lattices through
           seams, and one lattice may hold several pieces
held    =  a piece with an anchored or pinned particle; free otherwise
```

The user's "assembly of lattices that connect at different parts" is the
authored graph, and it exists (ClothGroup plus ClothSeam). What tearing needs is
the live graph's components, which the engine never names today.

Finder: union-find over the links in link order, the lower root kept (as
`ClothIslands.cpp:19-24`), then one pass giving each particle its root. The
result does not depend on order or workers: the root of a set is its lowest
index. It runs inside the group's solve on its island's worker, which is
parallel inside a tick only (rule 5).

Rivals:
- **Split pieces into their own ParticleSystems now.** Loses until measured:
  every array, anchor, tether and capture is remapped, and a lattice's mesh reads
  one contiguous range (K11). PS10 says when it pays.
- **BFS per query.** Each script call would walk the group; a step with ten calls
  does ten walks. Labels once a tear cost 2.5 us at 32 x 32 [M].
- **Per-lattice pieces.** Wrong for sewn assemblies: a tent torn at a seam
  splits across lattices.

### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| `Holds` and the lowest-root union (K4, K10) | always | a third union-find copy | a header `UnionFind.hpp` (new) in deform/src serves islands and pieces |
| the Colour stream (K11) | `ShowStress` on | a new mesh each frame | only positions and colours change |
| the lab (K21) | finder, ladder, Mend probe | lab numbers for the rigid side | the toy world is not AVBD |

## Placement

No per-tick hot path: the finder runs on tearing or mending steps only, inside
the group's solve. The only per-frame work is the optional tint.

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| `Pieces` labels | ParticleSystem, CPU | Step on tear; ClothSystem on build, mend, drop | 0 | decides gather boxes and (PS6) self contact |
| piece list (id, held, count, largest stretch share) | GroupState | recomputed with labels; stretch read on request | 0 | only shown |
| stress colours | EditableMesh Colour stream | Publish | 28.8 KB at 30 x 30, only with `ShowStress` | only shown |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| finder | island worker, inside `Solve` | nothing | a group |
| gather by piece | stepping thread, before islands | nothing | a group |
| script queries | script thread after the step | the step | a call |

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `cloth pieces` (new) `FrameGraph::Count` | after islands (`ClothSystem.cpp:1205`) | pieces in the world | P3, P7 |
| `cloth piece finds` (new) | same | finds this tick | 0 on untorn steps (P2) |
| `StepPhase::Pieces` (new) | `ParticleSystem::Step`'s profile | ns | P2's 50 us |
| `cloth colliders gathered` (exists, `:1196`) | gather | colliders | PS5, U3 |
| `PieceHash` in `test.cloth-islands` | `RecordIslands` | hash | P3 across workers |

Off: one branch on `torn > 0`. Report: `just cloth-solver-bench`, and the island
case under `just test`.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| `GroupPieces`, `PiecesOf` | modernise: renamed `GroupRows`, `RowsOf` | build, no other callers (K9) | PS3 |
| Find and Join in `ClothIslands.cpp` | replace by `UnionFind.hpp` | island case hash equal | PS3 |
| one gather box a group | modernise: one a piece | untorn bits equal | PS5 |
| Mend without relabel or retether | modernise | PS9 case | PS9 |
| self contact skipping torn links | modernise, only if U6 | PS6 case | PS6 |

## Slices

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| PS1 | Lab finder: `lab/Pieces.cpp` with `FindPieces` (new) over a ParticleSystem's links; `tear` and `trampoline` print piece count, held flags and sizes; viewer colours pieces; U1 answered | P1: on every tear tick both finders agree and two runs give identical labels; cost at 32, 64, 128, 256 squared within 2 x the scratch numbers | `.cache/build/complexsims/complexsims_tests`; `complexsims_lab tear --every 1` | 1 day | finders disagree twice: use `Holds` and write why |
| PS2 | Lab ladder: `ladder` scenario, `--ball-mass`, drop from one height onto the trampoline, masses 1 to 16; U2; Mend probe U4 | P7 in the lab: peaks rise with mass, TearStretch set in the 8 to 16 gap, only 16 tears, ball 5 studs below the sheet plane within 2 s, every anchor in a held piece, both solvers, 60 and 30 ticks | `complexsims_lab ladder --ball-mass 16 --tear T` | 1 day | no gap after two StretchStrength tries: a speed ladder at mass 1, written in the row |
| PS3 | Engine labels: `Pieces` in ParticleSystem, `UnionFind.hpp`, finder called on tear, build, mend; capture rebuilds on load; D1 rename; counters; `PieceHash` | P2: 0 finds on untorn steps, at most 50 us at 128 x 128 in `release`. P3: tear wall labels and `PieceHash` equal on no pool, 1, 3 and every worker; every untorn captured step and island hash as before | `just test`; `just cloth-capture` then `just cloth-replay-bench`; `just hooks-check` | finder 2% of the tear step's group solve | hash moves on an untorn scene: find the reader of labels |
| PS4 | Script queries per D2: `ClothGroup:GetPieces()` -> `{ {Id, Held, Particles, Stretch} }`, `lattice:GetParticlePieces()`, `lattice:GetStretch()` (largest whole link length / (Rest x TearStretch), or / Rest when TearStretch is 0) | P4: on the tear wall, before the ball 1 piece held; after, the count equals the engine case's and every id names a particle of that piece; zero, junk and a foreign lattice return nil or empty | `just test`; `just bindings-check`; `just typecheck` | | a count differs from the engine case twice: the method returns what `PieceHash` hashes, and the gap is written |
| PS5 | Gather by piece: one box per piece when there are 2 or more | P5: on the ladder, 2 s after a scrap leaves, colliders gathered at most the untorn count plus those near the scrap; untorn bits equal | `just test`; `just cloth-capture` | gather no slower on ClothBench | slower on ClothBench: boxes only for pieces farther than the margin |
| PS6 | Self contact across pieces, only if U6 says a flap passes through | P6: 0 crossings in U6's case; untorn self-contact bits equal | `just test` | self phase 1.05 x | U6 says none: dropped |
| PS7 | `ClothGroup:DropPiece(id)` (D4): a free piece's links torn; its particles marked in `Dropped`, given inverse mass 0 with `Previous` set to `Positions`, left out of held (so a dropped piece never reads as pinned), of `MaskCollisions` and of the particle spheres; triangle recount forced; `Edits` bumped | P8: dropped piece draws 0 triangles, gathers 0 colliders, meter stays judged; a held piece refuses | `just test` | | the meter goes unjudged twice: the drop becomes a rebuild of the group without the piece |
| PS8 | Engine ladder: `[slow]` case `a trampoline takes heavier balls until one tears through` (new) and a ClothBench station `weight ladder` (new) printing PASS lines with stretch share per drop (D6) | P7 under XPBD and VBD, 60 and 30 ticks; HUD shows the share per drop; `just demo-check` passes | `just test --slow only`; `just demo-check` | station's world 10 s | engine peaks differ from PS2's by over 10%: TearStretch from the engine's numbers, gap written |
| PS9 | Mend across pieces: relabel, retether a Fixed lattice, skip links longer than Rest x TearStretch | P9: tear then Mend gives 1 piece, the tether count before the tear; a far scrap's Mend moves no particle over U4's bound | `just test` | | U4's bound missed twice: Mend refuses across pieces and says so in its doc line |
| PS10 | Split decision, measured: free pieces' share of the group's solve and of gathered colliders on the ladder, the tear wall and a shredder (a 64 x 64 sheet cut into 16 scraps) | Split is built only if free still pieces take over 25% of `deform.cloth` on one of the three, or a split prototype cuts the largest island's time by 20%; else closed with the numbers | `just cloth-replay-bench`; bench server per `cloth-performance.md` | 1 day to measure | under both bars: closed, in Tried and rejected |
| PS11 | After S19: the ladder under Face mode | P7 in Face mode; torn cells are no face | `just test --slow only` | as S19 | Face mode not kept by S19: dropped |
| PS12 | Stress tint (D5): `ShowStress` paints each vertex by its largest link's share, white to the accent at 1 | P10: off writes no Colour stream; on, the tear wall's torn edge shows the accent the tick before the tear | `just components-check`; `just test` | 0.1 ms a frame at 30 x 30 | over budget: write colours every fourth frame |

| id | status | commits | result |
|---|---|---|---|
| PS1 | done | `ef7952fd0` | P1. `lab/Pieces.cpp` with `FindPieces`, `ListPieces` and `PieceWatch`, which runs the finder after each tick whose torn count moved, because the lab cannot hook the step. The two rules gave the same labels on every tear tick of 8 runs (U1), two runs gave the same labels, and the finder ran once as built plus once for each tear tick. Pieces at the end [M]: `tear` XPBD 11 (758 held, 10 free single particles) at 60 ticks and 12 at 30; VBD 3 and 4; the trampoline at tear 1.5 and 30 studs/s, XPBD 4 (887 held, an 11 particle scrap, 2 singles) and 7 at 30; VBD 3 and 5. Cost on a ring sheet, best of 50, Stretch and Seam [M]: 3.3 to 3.5, 13.1 to 15.5, 52.4 to 56.6 and 208 to 214 us at 32, 64, 128 and 256 squared, 1.2 to 1.5 x the scratch numbers; `Holds` 5.0 to 5.3, 21.2 to 21.4, 84.8 to 88.4 and 338 to 341. Scanning the 6 links a particle (20 bytes each) alone takes 1.34, 6.15, 23.05 and 85.66 us [M], which is the gap to the scratch's 2 links a particle [D]. 128 x 128 is over P2's 50 us in the lab's -O2 build: PS3 must either scan fewer links or measure `release` first. One find in a run took 4 to 28 us [M]. The viewer gives each piece but the largest its own colour. Shots are in `.cache/complexsims-shots/pieces/` |
| PS2 | done | `aa3a70d3f` | P7 under XPBD at 60 and 30 ticks; under VBD all but the rebound. `ladder` scenario, `--ball-mass`, `lab/Ladder.cpp` (`RunRung`, `ProbeMend`), carried. The video's 1 to 32 kg map to masses 0.5 to 16 (kg / 2), on the square sheet held on four edges (the lattice builder makes no round sheet). Ball let go at rest 20 studs over the sheet; TearStretch 3.55 at StretchStrength 20 (U2). Peak link stretch, x rest [M], masses 0.5 to 16: XPBD 60 1.279, 1.408, 1.611, 1.995, 2.374, 3.871; XPBD 30 1.278, 1.392, 1.596, 1.995, 2.377, 3.783; VBD 60 1.318, 1.471, 1.729, 2.223, 3.329, 4.338; VBD 30 1.336, 1.456, 1.713, 2.275, 3.075, 4.790. As a share of the tear limit, 36 to 67% under XPBD and 37 to 94% under VBD for 0.5 to 8; as strain past rest over the tear's (which reads 0 at rest, as the video's 8% does [G]) 11 to 54% and 12 to 91%. Only the 16 tears: 17 and 24 links (XPBD 60, 30), 37 and 37 (VBD), 2.4 s after it is let go; the ball is 5 studs under every held particle 0.07 to 0.10 s after the first tear (the sheet plane alone is crossed inside the dip). The rim stays one held piece on every rung. First bounce back to 0.69 to 0.89 of the drop under XPBD, 0.31 to 0.39 under VBD, which fails P7's "most". XPBD's tear is a slit, one piece; VBD's frees one 4 particle scrap; no flap hangs below the rim and no rung leaves a speck. `tear` leaves 10 and 11 specks (XPBD 60, 30) and 2 and 3 (VBD), freed at a median 79.0 to 89.7 studs/s, flying 39 to 61 studs (D7). U4 answered: PS9 skips far links. Lab: no `Cloth::Mend` or `Cloth::DropPiece` hook, so the probe writes links through a `const_cast` and D4's drop is not applied. Tests `tests/Ladder.cpp`; shots in `.cache/complexsims-shots/ladder/` |
| PS3 | done | `2d07e05f0` | P2 and P3. `ParticleSystem::Pieces` (each particle's lowest particle over whole Stretch and Seam links), `PieceCount`, `PieceFinds` and `FindPieces`; `UnionFind.hpp` serves the islands and the pieces, `ClothIslands.cpp`'s Find and Join gone. Found as a group is built, at the end of a step that tore (`StepPhase::Pieces`) and after `Mend`; `ReadSteps` finds a cloth's from its links on load and `CopyInputs` copies them. `LatticeParticles::Pieces` gives them to C++ callers (PS4 binds them). D1 rename: `GroupRows`, `RowsOf`, `ActiveGroup::Rows`. Counters `cloth pieces` and `cloth piece finds`; `test.cloth-islands` keeps `ClothIsland::Pieces`, `PieceHash` and `PieceFinds`, and `--test-cloth-islands` logs pieces, finds and the piece hash. P2, `bench` preset (`release` optimisation, test hooks on), new `pieces found` rows of `just cloth-solver-bench` (a ring cut round the middle half, best of 60 samples, pinned to one core at load 9 to 11) [M]: reading every link, as first built, 4.1, 15.5, 60.5 to 62.2 and 241 us at 32, 64, 128 and 256 squared, over the 50 us; the finder now reads a list of the Stretch and Seam links (`PieceLinks`, made by the first find) and its root search skips stores that change nothing (in a scratch copy 46 to 34 us at 128): 2.3, 9.0, 36.1 to 36.4 and 137.6 to 139.2 us. On ClothBench's tear wall (32 x 24), its 6 tearing steps of the first 60 ticks at 60 captured every tick and replayed: the find 1.9 to 2.6 us of 1525 to 1534 us a step (0.12 to 0.17%, limit 2%). Finds on those 60 ticks: 77 on tick 1 (the builds), 1 on each tearing tick (9, 10, 11, 16, 17, 24), 0 on the other 53. P3 [M]: the island case runs its world again with both nets at TearStretch 1.1 under the ball and a particle of one pinned and placed at (-2, -10, 0) at tick 30 (2 pieces in its island): `Hash` and `PieceHash` the same on no pool, 1, 3 and every worker. Old bits: the tree held S15's uncommitted `Bounciness.hpp` edits, which move CatchNet's 6 captured steps at 30 ticks against a server built on `3c3f3f339`, so PS3 was compared with a server built from the same tree less PS3's hunks: ClothBench and Cloth for 600 ticks at 60 and 30, steps every 100, islands every 50, the 1176 step files the same bytes, the 48 island hashes and the 219 verdict lines (no FAIL) the same; `3c3f3f339`'s ClothBench capture replays to the same 86 hashes on its `bench_deform` and PS3's. ClothBench holds 94 pieces at 60 ticks and 92 at 30 from tick 50 on. Tests: `a lattice pulled past TearStretch tears, and Mend rejoins it` (one piece named 0 as built, 1 find at the build and 0 on an untorn step that may tear, more than one piece after the tear with the dragged particle apart from the anchored corner, one piece after `Mend`, its find counted with the next step; a find on every step fails it, 2 == 1 and 1 == 0); `a ball shot through a net tears it without throwing its particles` (`[slow]`, the labels equal a walk from each particle over whole Stretch links, more than one piece at 80 studs/s; 17.2 s on `dev`); the island case above. Dev deform `~[slow]~[gpu]` 112 of 112 in 3 min 25 s; `just hooks-check` (HOOKS.md made again) and `just typecheck` pass; no component changed. Changed from the plan: the memory row's 4 bytes a particle are in every cloth group, not only one that tore, plus 4 bytes a Stretch or Seam link for `PieceLinks`, since the labels are found as built (the join row) and a group of lattices not sewn is several pieces untorn; a group rebuilt twice in one step counts one find. D7 is not here: no slice holds it, and it needs PS7's `Dropped` mask, inverse mass 0, triangle recount and `Edits` bump, so it goes with PS7 or after it |
| PS4 | done | `7f38b4625` | P4. `ClothGroup:GetPieces()` -> `{ { Id, Held, Particles, Stretch } }` by ascending Id; `lattice:GetParticlePieces()` -> `{ number }`, each particle's piece Id; `lattice:GetStretch()` -> `{ number }`, one a particle (not one a lattice: the tint of PS12 reads it so, and a HUD takes the largest), its most stretched whole link other than a Tether over Rest x the TearStretch the group tears by, or over Rest when none tears, 0 with no whole link. A piece's Stretch is the largest of its particles'. Held: an anchor of any Strength over 0, or a script's Pin (inverse mass 0). C++: `PiecesOf`, `StretchOf`, `ClothPiece`; `TearStretchOf` now gives the step and the queries one tear limit. One table row each, so Luau and JavaScript both have them; `engine.d.luau`, `engine.d.ts` and `api-dump.json` regenerated. Case `both languages read a torn cloth's pieces as the engine finds them` (`scripthost/tests/Cloth.cpp`): the deform Mend case's 6 x 6 sheet built by a script; before the drag 1 piece, Id 0, held, 36 particles, Stretch under 1; after pinning (2, 0) to (0, -10, 0) and two steps, pieces `0,2` from Luau, from JavaScript, from `ParticlesOf` and from the same scene built in C++ alone, the 35 anchored and the 1 pinned both held, each Id a particle of its own piece, counts summing to 36, every share 0 to 1, `StretchOf` equal to shares read again from `LinksOf` [M]. Zero and junk: a group never stepped, a group with no lattice and a lattice under no group return empty; TearStretch 0 and 0.5 never tear, two unsewn lattices are two pieces and their shares read over Rest (over 0.9); a script cannot write NaN (the property refuses it). Changed from the plan: a method on the wrong class raises, as every cloth method beside it does, and does not return nil. Dev `test_scripthost` 492 of 492 in 10 s, deform `~[slow]~[gpu]` 112 of 112 in 3 min 14 s [M]; `just bindings-check`, `just components-check`, `just hooks-check`, `just typecheck` and `just docs-check` pass. `docs/schema-data.toml` was not regenerated: `just schema-dump` also moves rows others changed since it was last written |
| PS5 | done | `f566c89dc` | P5. A group of two or more pieces gathers one box a piece (`GatherPieces` in `ClothSystem.cpp`, `BoxesOf` in `PartColliders.cpp`): one `physics::CollidersInBox` a box, and a part is met, remembered or tied when it comes within reach of any of them; one piece keeps the one box, in the same float operations. P5, `[slow]` case `a scrap torn from a net gathers only the parts near it`: the tear wall net with its ball at 80 studs/s, 28 shelves at x = -5 and 5, z = -3, y = -8 to -60, the counter `cloth colliders gathered` read each step for 2 s after the first tear, against 1 (the ball) plus the shelves within reach of a free piece's box as the last step left it. Untorn the net gathers 2 (the posts; the bar is a trigger). Before the change, at most 31 (posts, ball and every shelf) under XPBD and VBD at 60 and 30 ticks, over the bound on 108, 55, 97 and 47 steps; after, at most 3 and 0 shelves near a scrap on all four, the scrap falling to y -230, -238, -202 and -199, as before the change [M]. Old bits, against a server built on `8b265de36` (the code `bde675773` holds): ClothBench and Cloth for 600 ticks at 60 and 30, steps every 100, islands every 50. Of the 1176 step files 1164 are the same bytes; the 12 that differ are TearWall's, holding 6 colliders a step where they held 21 at 60 ticks and 9 at 30. The 48 island state and piece hashes and the 219 verdict lines (no FAIL) are the same [M]. Replaying those TearWall steps gives the same stretch and depth and another hash, since the replay hashes the per-collider impulse arrays too (`ClothReplay.cpp` `HashOf`) [D]; the island hashes hold its particles equal. Cost, `bench` preset, `just ab-bench` 10 pairs of 300 ticks less 20, `cloth colliders` mean [M]: 0.578 to 0.542 ms at 30 ticks (8 of 10 pairs, not settled), 0.396 to 0.345 at 60 (10 of 10), load 20 to 26; `deform.cloth` at 60 ticks 2.25 to 1.45 ms (10 of 10), which a first build without the boxes' fix below also showed (1.90 to 1.33). Instructions in `GatherPartColliders` (`perf record -e instructions:u`, a sample each 200,000, three runs of 300 ticks a side, means): 2150 and 2125 samples at 30 and 60 ticks before, 2126 and 2190 after, inside a run's spread of up to 11%. Two builds before it were slower and are not kept: boxes grown in place in the vector, 20% and 15% more; each particle's box looked up in locals, 14% and 8% more. The kept one follows runs of one label in locals. S5's 2.9 ms is a `dev` figure and was not measured again on `dev`. The last two builds measured were made from a tree that also held another agent's uncommitted S18 edits to `ParticleSystem.cpp` and `StepEnergy`; the first build, made before them, gave the same island hashes, the same 1164 step files and 6 TearWall colliders at 60 ticks. Tests: dev deform `~[slow]~[gpu]` 112 of 112 in 3 min 21 s; `[slow]` the two tear cases (the old one now builds its scene through `TearWall`, shared with P5's) 2 of 2 in 46 s; `just hooks-check`, `just typecheck` and `just docs-check` pass. Changed from the plan: P5 is judged on the tear wall, since the engine ladder is PS8's. A group of unsewn lattices is several pieces untorn (PS3) and so gathers a box a lattice too. The stop rule's merging of near pieces was not needed |
| PS7 | done | `a2b67afb9` | P8 and D7. `ClothGroup:DropPiece(id)` -> boolean (`deform::DropPiece`, `ParticleSystem::Drop`): the piece's particles marked in `ParticleSystem::Dropped`, given inverse mass 0 with `Previous` at `Positions`, every link with an end among them torn, labelled `NO_PIECE` (in no piece, not counted in `PieceCount`, not listed by `GetPieces`, -1 from `GetParticlePieces`), out of `Collides` (which `MaskCollisions` rebuilds from `Dropped` each step), skipped by XPBD's `CollideSelf` and VBD's `FindSelfContacts`, given no gather box (`BoxesOf` skips `NO_PIECE`; a group of one piece and drops gathers by label), drawn as both spheres shrunk to the centre (`ParticleLook::Gone`), and never read as held; each lattice's triangles recounted. False with nothing done for an id that is not a piece's lowest particle as the last step left them (a dropped one included; a script's -1, 1.5 or 1e12 too) and for a held piece (an anchor of any strength, or a Pin). `Pin` and `Place` refuse a dropped particle, `Push` already did (inverse mass 0), `Mend` leaves its links torn, and the device refuses a group with drops. Captures append `Dropped` after `LinkDampings` only when set. D7: after `TearLattice`, inside the step's `StepPhase::Pieces`, `DropLoneParticles` drops each particle with no whole Stretch or Seam link and no anchor or zero inverse mass holding it, before the step's one find. P8, case `a dropped piece stays where it was, draws and meets nothing and leaves the meter judged`, XPBD and VBD: the case's sheet on a trigger pole beside a loose 4 x 4 lattice on a slab, two pieces; dropped, the lattice's particles keep their places to the bit over 10 steps with speed 0, its mesh holds its 16 x 2 spheres' triangles and no sheet triangle with every sphere corner on its particle, the group gathers 0 colliders where it gathered 1 (the slab) with the slab moved into the lattice's place, one piece is left, and the meter judges every step, the first after the drop too, where the step after a Pin is not [M]. ParticleSystem case `a dropped particle stays where it was and nothing meets it`, both solvers: a particle 0.1 in front of a 3 x 3 sheet's middle, linked to a corner and touching a pushable ball, dropped, tears its link, stays put and moves neither the sheet nor the ball; only pinned, it moves them. D7, `[slow]` case `a particle a tear leaves alone is dropped where it is, not flung`, the tear wall at 80 studs/s from the shot to 1 s after the first tear [M]: before, the most lone free particles a step left were 10 and 10 (XPBD 60, 30 ticks) and 2 and 2 (VBD), the fastest at 133.7, 161.2, 118.2 and 117.2 studs/s, reaching 109.6, 132.6, 78.8 and 77.4 studs from the net's centre; after, none, with 10, 10, 2 and 2 dropped, still to the bit, at most 2.25, 2.23, 2.09 and 2.09 studs from the centre. Found: those specks were all the tear wall ever tore off; with D7 off, the largest free piece 2 s after the tear was 1 particle on all four runs, and balls of radius 1.2, 1.6 and 2 tore off nothing larger [M]. So PS3's and PS5's "scrap" was specks: the ball case now counts dropped particles at 80 studs/s where it counted a scrap, and P5's case, renamed `a piece falling from a torn net gathers only the parts near it`, takes a loose 4 x 4 lattice of the net's group as its falling piece: at most 2 or 3 gathered, 0 shelves near it, falling to y -269 to -273; with `GatherPieces` forced to one box, 31 gathered and over the bound on all four [M]. Old bits: bench servers linked from HEAD's deform and script as of `388bf473d` (unchanged since) with and without the change, the bench tree's other objects shared, ClothBench and Cloth for 600 ticks at 60 and 30, steps every 100, islands every 50: 1170 of 1176 step files the same bytes, the 6 that differ TearWall's at 60 ticks (ticks 100 to 600); island state and piece hashes the same for Cloth at both rates and ClothBench at 30. ClothBench at 60, islands every tick: ticks 1 to 9 the same (9 tears a slit, 92 pieces); tick 10 tears and leaves two lone particles, which D7 drops, so 92 pieces where there were 94, and every state and piece hash from tick 10 on differs; finds the same each tick (77 on tick 1, 1 on ticks 9, 10, 11, 16, 17 and 24). Verdicts 72 and 147 PASS, 0 FAIL, either way; the tear wall's line at 60 reads nearest 7.54 from the ball where it read 8.56, the two specks frozen at the hole [M]. Changed from the plan: a drop sets the meter's `Fresh` and bumps no `Edits`, since a bump marks the next step `Edited` and so unjudged, against P8; what the particles held leaves between steps and the next start is read without them. The stop rule was not needed. Tethers to a dropped piece are not removed: a free piece has none, since tethers run from held particles over whole links [D]. Tests: dev deform `~[slow]~[gpu]` 114 of 114 in 3 min 14 s; `[slow]` the three tear cases 3 of 3 in 61 s; `test_scripthost` 493 of 493 in 14 s, with `both languages drop a free piece of cloth and nothing else` (Luau and JavaScript: the refusals, one drop, -1 labels, one piece left, the lattice frozen) [M]; `just bindings-check`, `just components-check`, `just hooks-check`, `just docs-check` and `just typecheck` pass. ClothBench's tear wall verdict did not change, so `just demo-check` and the e2e were not run |
| PS8 | done | `9621de55b`, `110afafe6` | P7 under XPBD at 60 and 30 ticks; under VBD all but the rebound, as in the lab. `DropOnLadder` and `ClimbLadders` in `deform/tests/ClothSystem.cpp` (`LadderSheet`: solver, rate, StretchStrength, TearStretch, Bounciness and a `Dress` for anything else, which S20's fabric case uses): the lab's rung, a 30 x 30 Spring sheet 10 studs square held on four edges 15 studs over a floor it meets, Edge, PushParts (so carried), 12 substeps, 3 iterations, Thickness 0.08, StretchStrength 20, TearStretch 3.55, a 1.6 stud ball of 0.5 to 16 kg let go at rest 20 studs over it after 1 s; watched 8 s after the drop (two hits: stopping at the first bounce read XPBD's 4 kg ball at 0.522 of the tear limit where its second hit takes the sheet to 0.561) or until 2 s after the first tear; the 24 rungs on 8 threads. `[slow]` case `a trampoline takes heavier balls until one tears through`, 1 min 53 s at loads 4 to 8 (4 min 10 s with a thread a solver and rate) [M]. Peak `StretchOf`, a share of the tear limit, 0.5 to 8 kg [M]: XPBD 60 0.360, 0.396, 0.452, 0.561, 0.669; XPBD 30 0.360, 0.392, 0.441, 0.558, 0.677; VBD 60 0.369, 0.411, 0.484, 0.621, 0.929; VBD 30 0.369, 0.404, 0.474, 0.638, 0.864. Times 3.55, against the lab's link stretch: XPBD 60 1.279, 1.407, 1.605, 1.991, 2.373 for 1.279, 1.408, 1.611, 1.995, 2.374; XPBD 30 1.278, 1.391, 1.567, 1.980, 2.402 for 1.278, 1.392, 1.596, 1.995, 2.377; VBD 60 1.311, 1.460, 1.718, 2.203, 3.298 for 1.318, 1.471, 1.729, 2.223, 3.329; VBD 30 1.309, 1.432, 1.682, 2.266, 3.069 for 1.336, 1.456, 1.713, 2.275, 3.075. The largest gap is 2.0% (VBD 30, 0.5 kg), under the stop rule's 10%, so TearStretch stays 3.55. First bounce, a share of the drop [M]: XPBD 60 0.678, 0.789, 0.831, 0.874, 0.875; XPBD 30 0.666, 0.780, 0.821, 0.859, 0.844; VBD 60 0.304, 0.344, 0.343, 0.347, 0.350; VBD 30 0.299, 0.335, 0.332, 0.335, 0.363. The case holds XPBD to 0.5 (P7's "most") and VBD to 0.25, its band, under "most" as in PS2. 16 kg [M]: 3, 6, 8 and 8 cell sides torn (`TornLinks`; the lab counted every kind of link, 17 to 37) at 2.42, 2.43, 2.40 and 2.43 s after the drop, the most `StretchOf` read 1.000, 0.991, 0.988 and 0.976; the ball over the sheet's square and 5 studs under every held particle 0.10, 0.10, 0.05 and 0.07 s after the tear. Pieces 2 s after the tear: XPBD one held piece of 900 (a slit), VBD 896 held and a free scrap of 4; on every tick of every rung the anchored particles one held piece, no lone free particle and none dropped. No lighter ball tears or goes through. Found [M]: XPBD's 8 kg ball, back up to 0.875 and 0.844, is thrown off over the rim on its second fall at both rates and lands at (-3.2, 0.8, 6.6), beside the sheet, so the case counts a ball through only over the sheet's square. Station `weight ladder` in `ClothBench.luau` at (66, 0, 40) on a floor of its own, a view of its name in V's order (the camera companion takes it from the builder's `Views`): one ball parked beside the frame and moved, its density each rung's mass, the sheet put back a second before each drop, a billboard over the frame reading `N kg ball: fabric stretch P% of tear limit` from `GetStretch` (the kg the video's), a verdict a ball on the case's thresholds, out of `ClothBench stations pass` (D6). A minute on the dev server [M]: every ladder line PASS at 60 and 30 ticks, 450 PASS lines and no FAIL in each run; at 60 ticks 36, 40, 45, 56 and 67% for 0.5 to 8 kg, back up to 0.68, 0.80, 0.84, 0.88 and 0.88, the 16 kg ball tearing 4 cell sides 2.45 s after the drop at 99% and through 0.08 s after; at 30 ticks 36, 39, 45, 55 and 65%, 0.67 to 0.87, the 16 tearing 4 at 2.47 s and through 0.13 s after; one piece of 900 at both. `check-demos --only ClothBench` [M]: 37.0 and 38.0 s with the station, 38.8 and 37.5 without it, alternated, loads 1.75 to 1.92 at the start of each (a first run 39.0 s after a busy minute). `ClothBench stations pass`, where the station builds nothing: 48.03 s with the station and 49.70 s without it, start loads 1.82 and 1.80 (61.1 s with it at loads 3.7 to 6.3), 61 assertions [M]. Dev deform `~[slow]~[gpu]` 115 of 115 in 203 s at loads 5 to 11; the case by name passes in 109 s; `just typecheck` and `just hooks-check` pass. Found and avoided [M]: a ball made and destroyed each rung changed the rest of the bench's rigid bodies; the trampoline station's run was the same to the printed digit for 14 s, then Brick82 (27 studs/s) went under the sheet's edge at z -4.83 and its verdict failed for the rest of the minute at 60 ticks. With one ball moved, every verdict passes, though the trampoline's sag still departs from a run without the station in the second decimal from 20 s on, so its margin against the edge is thin. Changed from the plan: masses 0.5 to 16 (the video's 1 to 32 halved, as PS2), not 1 to 16; tests ran on a tree holding S20's uncommitted deform edits at first, and every rung read the same digits before and after S20 landed. Open: the video's ragged hole and the flaps hanging from the rim are not met (a slit, or a hole of 4 particles, as in the lab) |

Promises: P1 finder agrees and repeats; P2 finder cost; P3 determinism and old
bits; P4 queries; P5 gather; P6 self contact; P7 the ladder; P8 drop; P9 mend;
P10 tint.

Visible slices (PS4, PS8, PS12). Actors: a server script, a client drawing its
own cloth, the bench HUD. Settings: `TearStretch` 0 (never tears, one piece),
1 or less (ignored as today), NaN (ignored); ball mass 0 or negative (refused by
the bench). Walk: ClothBench ladder view, five drops, HUD reads the share each
drop, the fifth tears, the ball falls, flaps hang.

Order against `cloth-remake.md`: S14 is running and holds uncommitted edits in
`ParticleSystem.cpp`, `ClothSystem.cpp` and the lab's `Cloth.cpp`. PS1 and PS2
touch only lab files nobody holds (`lab/Pieces.cpp`, `Scenarios.cpp`,
`main.cpp`, `Viewer.cpp`) and can run now. PS3 to PS9 wait for S14 to land and
then go before S16, whose fling station shares ClothBench and its e2e clock.
S15 and S18 do not touch what pieces touch. Only PS11 needs S19's Face mode;
nothing else depends on it, since a cell with a torn side is no face without any
label (K13).

## Not doing

- Pieces for soft bodies and strands.
- Saving or replicating pieces or tears.
- A round rim; it is a variant of anchors, not of pieces.
- Sleep and GPU for scraps: both need a split (PS10) and the device never tears (K17).
- A ClothSeam tear setting of its own.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| Tear every substep (S3) | 12 x the cost, no better net (`ParticleSystem.cpp:133-135`) | once a step is enough | a piece finder needs per-substep labels |
