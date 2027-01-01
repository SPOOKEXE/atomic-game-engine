# Cloth: what is still open

**Status: the remake, the pieces and the speed work are built. Open are the one thread of a large sheet, the solver cases that were
stopped after two failed tries, two missed budgets and some smaller gaps. No version is set.** Checked against `5c03d76bb` on
2027-01-02. How cloth works, its rules, its standard scenes and what was refused: [CLOTH.md](../engine/CLOTH.md).

Tags: `[M]` measured here, `[C]` read in our code, `[D]` deduced, `[G]` a guess, `[U]` the user said it. The readings are from
2026-12-19 to 2026-12-31, on the optimised build unless a row says otherwise. "XPBD" and "VBD" are the two solvers of a `ClothGroup`.

## Decisions that bind this work

| decision | consequence |
|---|---|
| The solver is mended, not written anew | a change must keep the bits of every scene it is not about: `just cloth-capture` on both builds, then `diff -r` |
| Cloth that pushes parts stays on the processor | a server has no card, and both sides must agree where the ball is |
| A `Fixed` lattice is a stopping net | only groups of `Spring` lattices fling and carry. A high `Bounciness` on a `Fixed` net is not promised |
| An unset `Bounciness` and the fabric `Custom` change no bit | new terms are set by a new value, never by a new default |
| Free pieces stay in their group and sleep there | no split into systems of their own |
| A script removes scraps, with `DropPiece` | no lifetime or most scraps as properties. The step itself drops only lone particles |
| Scripts poll for a tear | an event `PieceTorn` only if a game needs one. It is a new signal in both script languages |
| The weight ladder follows the user's video `[U]` | its thresholds are the test's, and the bench station uses the same |

## Speed

| # | what | now | idea | watch for |
|---|---|---|---|---|
| C1 | One large sheet that meets parts is solved on one thread | the trampoline of ClothBench: 12.4 ms a 30 tick step, and the tick waits for it. Without it the tick is 16.4 ms and not 19.4 `[M]`. At 60 ticks about 7 ms, as the roadmap has it | colours or fixed shares inside a pass, as VBD's sweeps and contact search have. Most to win: faces against bricks 4.1, the stretch limit 2.5 in 41 passes a substep, links against bricks 2.3 | no two of its passes may overlap. Same bits on no pool, 1, 3 and all workers. Links of a smaller sheet over workers lost: 0.5 ms became 0.65 to 1.0 from the joins `[M]` |
| C2 | Two of the trampoline's loops run four wide | | eight wide may save 0.5 ms `[G]`. It needs code chosen by the kind of processor. It is F5 of [the bottleneck list](BIG_BOTTLENECKS_BRIEF.md) | the answer must stay the same to the bit |
| C3 | The soft ball and the cover worn on it are one chain on one worker | 10.3 ms, next after the trampoline, so C1 alone wins about 2 ms `[D]` | none tried that helped: its volumes share a centre, and the cover's links in colours hurt other `MeshCloth` | most of the cover's time is real contact |
| C4 | An elastic cap on a hard throw | 1.33 times the uncapped step under XPBD at 40 studs a second, both rates. The limit was 1.15 `[M]` | not known whether the caps or the different motion cost it: step the same motion with and without the pass | four at a time in `LinkBatches` is in already |
| C5 | VBD costs 7 times XPBD (64 x 64: 12.5 against 1.8 ms at a load of 60) `[M]` | | a solve of cloth and rigid bodies as one becomes worth a look when VBD is under twice XPBD | its contact search is in shares since; measure first |
| C6 | `ShowStress` converts the whole mesh in each tick | 40 to 63 us for 30 x 30, 0.9 ms for the ladder of ClothBench `[M]` | F7 of the bottleneck list | colours decide the runs a mesh is drawn in |
| C7 | Edge contact on the card is 4 coloured dispatches a substep, point contact 1 | about 0.15 ms against 0.01 for 64 flags `[M]` | a form of one dispatch without an order | inside its budget today |

Drawing cloth on the card from positions sent once is slice S7 of [the card plan](card-simulation.md), and slower time for
cloth its slice S5. They are not repeated here.

## Solver cases stopped after two tries

Each has numbers for why it stopped, in "Tried and refused" of the guide. Begin only with the thing named under "opens again".

| # | case | now | wanted | opens again with |
|---|---|---|---|---|
| C8 | VBD `Spring` trampoline under bricks. The one test marked `[!mayfail]` in the suite | none passes, but at 10 to 120 studs a second 28 to 31 of 31 or 32 are thrown back, and the heap's fastest brick goes 0.42 studs a second after 20 s unset, 2.0 to 2.7 at `Bounciness` 1 `[M]` | all thrown back, under 0.4 | a damping on approach that rests a carried heap |
| C9 | VBD elastic sheet, `Bounciness` unset | a ball back at 0.66 of its speed | 0.7 | C8 first, then soft links without their held lag, which gave 0.84 `[M]` |
| C10 | VBD elastic sheet, low `Bounciness` | never under 0.50 (`SPRING_FLOOR`) | 0.05 at 0 | a VBD contact solve that holds cups on a dead cloth |
| C11 | A heap on an elastic sheet, `Bounciness` unset | its fastest brick after 5 s: XPBD 2.47 (60 ticks) and 1.30 (30), VBD 0.51 and 0.47 at `StretchStrength` 10 `[M]` | under 0.3 | wanted only if a heap must settle unset. It is the sheet's own rebound |
| C12 | The same at `Bounciness` 0 | 0.54 for XPBD at 30 ticks and 0.37 for VBD at 60. The other two pass, and all pass at `StretchStrength` 100 `[M]` | under 0.3 | as C8 |
| C13 | An XPBD solve that converges a stiff sheet against a heavy part in about three iterations | bricks need up to 64 substeps each 1/60 s | fewer substeps, and a dashpot could then work under XPBD too | a new link solve. It would close the cause of most rows here `[D]` |
| C14 | The heap test on a stiff `Spring` sheet has little room | XPBD at 30 ticks walked 0.0725 studs in 5 s against a limit of 0.08 `[M]`, before the contact loss came in | any change to the link pass may tip it, so read the number, not only the verdict | C13 |
| C15 | A yanked `Spring` tablecloth drags its cups | 0.6 to 3.2 studs under XPBD, up to 10.8 under VBD `[M]`. Not judged by the test | not decided: a soft cloth stretches before it slides | a game that needs it |

## Gaps

| # | gap | evidence | to do |
|---|---|---|---|
| C16 | Cloth, soft bodies and strands meet a hull, mesh or compound as its box | `PartColliders.cpp`, the default of the shape switch `[C]` | a hull test for the near list only. First time `physics::ClosestPointOn` in the optimised build: 2.3 us a call was the unoptimised one, and the bar is 0.2 us |
| C17 | A `Fixed` group, a group with one `Fixed` lattice and `MeshCloth` do not carry what they push | `ClothSystem.cpp`, `springs` `[C]` | by decision for the catch net. Open only if a mixed group or `MeshCloth` has to fling |
| C18 | A stretch limit loses momentum on a sheet that nothing holds | lab readings `[M]` | none planned. Note it if a game pushes loose cloth |
| C19 | Does a client push a ball it only replicates? | never tried. The gather gives mass to a dynamic part with `Simulated` `[C]`. `Simulated` is not among what `mono.engine/replication/src/Defaults.cpp` keeps from replicas `[C]`, so a replica probably has it and is pushed `[D]` | a host test with one ball in one net. If it pushes, cloth takes parts that this side does not simulate as kinematic |
| C20 | The hole of the ladder is a slit or 4 particles wide, and no flap hangs from the rim as in the video `[U]` | both solvers, lab and engine `[M]` | not tried: a weaker sheet, a tear that runs on from a torn side |
| C21 | A scrap of 4 particles at the tear wall still moves at up to 164 studs a second, 2 s after the tear | XPBD, 30 ticks, ball at 15 studs a second `[M]`. Only lone particles are dropped | find what drives it before dropping small scraps too |
| C22 | A ball of 16 kg on the held rim under VBD: the running sum of energy peaked at +0.24 to +0.88 of the drop over 8 s in some runs, though each first hit loses | not traced `[M]` | trace one run with `test.cloth-energy` |
| C23 | A small still scrap with a ball beside it never sleeps | ladder (4 particles), tear wall (2) `[M]`. A part that may be pushed and is in reach keeps it awake `[G]` | log why `QuietReach` marks it. Worth it only if many such scraps pile up |
| C24 | The second reading of ClothBench's rubbing station changes with the pace of the client | 3 of 26 runs `[M]`. The card solves the strip until a script first reads it `[D]` | read the strip at the start, which keeps it off the card |
| C25 | 2 to 5 of 480 trampoline steps are not judged by the energy meter, where a substep changed with no part in reach | `[M]` | none needed unless a fault hides there |
| C26 | `ClothBench stations pass` took 47.8 to 50.0 s against a limit of 50 | `[M]` at a load under 2, and up to 61 s on a busy machine | a new station stays out of it, or brings its own time |
| C27 | A native row that grew is read from an old `Store` snapshot at the new size, with no check | read on 2026-12-19, not checked again. Worlds saved as files are safe: they go by property name | belongs to the store, not to cloth |

## Code to mend

- `mono.engine/deform/src/LinkBatches.cpp:134` to `:145` (`LinkOrder::Ready`) has a union-find of its own: a root with path halving
  and a join under the lower root. That is `FindRoot` and `JoinLower` of `UnionFind.hpp`, and the module's rules forbid a third copy.
  It matters because both must keep the lower root for the bits to hold. Replace it and compare captures.
- `mono.engine/deform/AGENTS.md` calls several long cases `[slow]`. Those in `ClothSystem.cpp` of the suite are tagged `[sims]` now, and
  an unoptimised build hides them. Who follows the note runs none of them.

## Not doing

- Pieces for soft bodies and strands. Saving or sending pieces or tears.
- A tear setting for a `ClothSeam`.
- Tearing by energy. For links of one stiffness and rest the stretch rule is the same test `[D]`. Look again when one energy has to
  tear a stiff seam and a soft sheet alike. The meter's sums by kind are then the probe.
- Cloth across the border of a shard. An island is the unit that would move whole.
- Energy meter or `Bounciness` for soft bodies, `MeshCloth` and strands.
- A round lattice. The ladder uses a square sheet.

## Order

C1 is the one that shortens a tick, and C3 bounds what it can win. C19 and C16 come next, as a game can meet both today. C8 to C15 wait for
a game that needs VBD on elastic sheets, or for a new idea for C13.
