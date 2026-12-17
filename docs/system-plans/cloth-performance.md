# Cloth performance

Where a cloth tick goes in `ClothBench.luau` and `Cloth.luau`, which tool
answers which question, and what is worth changing. Figures are from the `bench`
preset on a 12 core, 24 thread Ryzen 9 9900X that other builds kept at a load of
20 to 47. Solver figures are one thread's own CPU time, the least of 20 runs, so
the load moves them little. Frame figures move with it.

## Who steps the cloth

- A client playing a script steps it once, in its one world, and draws it.
- A server steps it too (scripts read it and parts are pushed by it) and draws
  nothing. A client joined to that server steps its own copy as well: cloth is
  simulated on both sides from the same rows and never sent.
- The device solves a group only when nothing but the picture depends on it.
  In `Cloth` that is the flag, the stall and the crane's banner. The rest use
  self collision, tear, or are read by the script. In `ClothBench` it is none:
  every group draws its particles, and most use edge contact, self collision or
  pushed parts. `MeshCloth` is never sent.

## Where a tick goes

Client, headless, ClothBench, 35 frames at load 47: frame 144 ms, of it
`deform.softbody` (every `MeshCloth`) 50, `deform.cloth` 40, the demo's own
checks in Luau 18, strands 2.8, drawing 3. Cloth is the cost, not its picture.

Solver time a tick, one of each cloth (`just cloth-replay-bench`): ClothBench
71.4 ms, Cloth 34.6 ms.

| Phase, ms | ClothBench | Cloth |
|---|---|---|
| links and tethers | 15.9 | 20.7 |
| shapes against faces | 22.7 | 0 |
| shapes against links | 8.5 | 0 |
| shapes against particles | 18.3 | 5.6 |
| stretch limit | 7.7 | 0 |
| self contact | 5.0 | 11.3 |
| volumes and clusters | 1.9 | 0 |

A cloth on a Body also meets its surface after every substep, which the replay
leaves out: about 10% of all samples in ClothBench.

Contact looks at far more than it meets. The net tries 1,039,200 links and
342,240 faces a step against five shapes and moves 0 and 21. A near list is
everything whenever the shape's bounding sphere is as large as the cloth, which
a floor's always is.

Most of it waits in a line. A group that pushes parts is solved alone before
the next is readied, and so is every cloth on a Body.

## Candidates, by expected gain

1. Near lists by distance to the shape and not to its centre: most of the 50 ms
   of contact in ClothBench. Same bits.
2. Links four at a time, in an order that gives the one-by-one answer: half of
   links, tethers and the stretch limit. Same bits.
3. Cloths that cannot meet solved side by side, bodies on surfaces included:
   the frame, not the CPU time. Same bits.
4. Self contact: cheaper rejection of pairs.
5. Cheaper nearest point on a body's surface.
6. One group of many separate sheets split over workers.
7. Wider device rules, sleep for settled cloth, and better convergence change
   what is simulated or drawn, so they come last and need quality figures.

## Tools

| Question | Tool |
|---|---|
| What does each phase of each demo cloth cost, and did a bit change? | `just cloth-capture`, then `just cloth-replay-bench` |
| Do two builds simulate whole demos alike, surfaces and pushed parts too? | `just cloth-capture <directory>` with each, then `diff -r` |
| What does a plain sheet cost at each size and solver? | `just cloth-solver-bench`, `just device-cloth-bench` |
| What is hot in a demo? | `perf record -m 16 -e cycles:u` on the bench server with `--game`, `--ticks` and `--unpaced` |
| What does a frame cost? | `client --script <demo> --headless --frames N --max-fps 60 --profile-snapshot PATH` |
