# Navigation and AI

**Status: not built, for v0.30.** No navmesh, crowd solver, senses or behaviour runtime exists. Small pieces do, and
they are listed below. Checked against `8ef3b6cb4` on 2027-01-02.

Tags: `[C]` read in code, `[E]` worked out here, `[G]` a guess that a slice must settle. Untagged text is the plan as
decided before.

## Goal

Agents and scripts find routes, notice things, choose goals and drive any character, without pretending to be a player.
First useful result: bake the walkable ground from the colliders, answer bounded path queries, follow the route, and
let a server bot drive a character through `CharacterIntent`. Every later part extends that path.

Roadmap lines this must meet: pathfinding, routes that may climb ("can climb" zones), and click-to-move that walks
round things. Destruction waits for it too: characters find no way through a new opening
([physics](../engine/PHYSICS.md)).

## What is here `[C]`

| piece | where | use |
|---|---|---|
| bot lease and intent | `scene/characters/Intent.hpp`, `CharacterService` | the only way a bot moves a body |
| authored navmesh path | `physics::FindAuthoredNavmeshPath`, `physics/src/Query.cpp:993` | a query over at most 32 level boxes marked `Walkable`, breadth first, no body width. For the data export only, no script call. Let the export use the real query later `[E]`, and keep its rule: an unknown answer is never a clear path |
| affordances | `scene/AuthoredAffordance.hpp`, `AffordanceService` | `Walkable`, `Climbable`, `Interactable`, `Cover` on a part. `Climbable` is the "can climb" zone |
| slow thinking | `UpdateCadenceService`, `scene/UpdateCadence.hpp` | says when `perception` and `behaviour` are due, keeps one seen target and one direction, ranks cover. The script does the looking and steering |
| ray batches | `physics::RaycastBatch`, `workspace:RaycastBatch`, 4,096 rays | sight checks |
| background work | `parallel/Tasks.hpp`, `TaskScope` on the background lane | baking |
| bundles of cells | `assets/CellBundle.hpp`, `world/CellGrid.hpp`, `game/CellStreamer.hpp` | delivery of tiles |
| node graphs | `ang`, `angview` | the behaviour editor |
| click-to-move | `ControlModule:MoveTo` | walks straight today |

**Bad code to fix with slice 0.**

- `FindAuthoredNavmeshPath` puts the waypoint between two boxes at the wrong Z. `physics/src/Query.cpp:1140` takes
  `std::min(left.MaximumZ, right.MinimumZ)` and means `right.MaximumZ`. Boxes side by side along X give a point on the
  corner of the shared edge, and boxes set off against each other give one outside it. The test looks only at X
  (`mono.complexsims/suites/physics/tests/Query.cpp:265`).
- Two bots can hold one body without noticing. See [characters](characters.md#weak-code-seen-while-checking). A
  `BotController` would be the third kind of bot.

## Rules

1. Navigation and AI never hold a `Player`. A bot needs no fake player.
2. They never write transforms, velocities, character state, tracks or bones. Their last word is bounded
   `CharacterIntent` through a bot lease. A `MoveTo` cannot set `Running`.
3. What is saved has stable names. Numbers of tiles, polygons and nodes live inside one published artifact or one
   process.
4. Baking may run over many frames. **A fixed tick never waits for, or depends on, when a worker ends.** Jobs inside a
   tick join before the phase ends.
5. A tick reads one unchanging navigation snapshot. A new one is put in at a barrier, whole.
6. Every queue, query, graph, route, sense and neighbourhood is bounded. Too much is a status that can be seen, never a
   short answer sold as a whole one.
7. Equal costs are settled by stated rules, never by container or worker order. No random jitter.
8. The store owns saved and replicated facts. Indexes and compiled artifacts are caches with a source signature.
9. Studio edits, previews and overlays. Formats, checks, baking, search and meaning are in the engine. There is no
   second pathfinder in Studio.
10. No general virtual machine. Game rules stay scripts or native systems that write typed goals and facts.

Since this plan was first written the engine got two things it has to respect `[C]`:

- **Up is not always +Y** (`workspace:GetUpAt`, [GRAVITY.md](../engine/GRAVITY.md)). First version: flat worlds, and a
  query near a planet answers `OutsideNavigation`. Keep up as a value of the tile, so that a planet's tiles can come
  later `[E]`.
- **The world origin can move** (`WorldStreamingService.OriginMoved`, `scene/streaming/WorldOrigin.hpp`). Tiles keep
  their own name and place, and every stored position (route, memory, obstacle) shifts with the origin `[E]`.

## Where it lives

One shared module `navigation`. It sees `scene`, `spatial`, `collision`, `ecs`, `parallel` and `core`.

| owner | does |
|---|---|
| `scene` | the saved classes, requests, results, agents, senses |
| `physics` | answers ray, overlap and sweep requests |
| `navigation` | bake, tiles, search, following, avoidance, senses, goals, state machines, plans, bot output |
| `assets` | content names and delivery |
| `script` | methods that make requests and read results |
| Studio | bake panel, graph editor, overlays |

**World queries.** Navigation writes a bounded batch of plain request rows to the store. Physics answers the batch, and
navigation reads it later in the same tick. A request has owner, number, kind, shape, mask, a short list of things to
ignore, length and the most results. Hits come back by distance, then entity. The rows are not saved or sent. Neither
module names the other.

The pipeline runs in `PreSimulation` before `character.tier` and `character.step`, so the queries see the index of the
last physics step `[E]`.

## Data

Classes, all registered once and bound in Luau and JavaScript alike:

| class | holds |
|---|---|
| `NavigationService` | on or off, published revision and content, bake state and progress, most queries in a tick, most agents |
| `NavigationPath` | a request and its answer: status, ends, profile, allowed modes, area costs, revision, waypoints, cost, nodes looked at, reason |
| `NavigationAgent` | profile, modes, goal or given path, stopping distance, speed, avoidance group, mask and priority, when to search again. To read: route status, steering, present link |
| `NavigationModifier` | a shape that shuts out, makes dear or cheap, or names an area. Baked when static |
| `NavigationLink` | name, two ends, one way or both, profiles, modes, radii, cost, area, capacity, on or off, an action name, a target world and portal, a revision |
| `NavigationObstacle` | a moving shape: blocks, adds cost, or counts for avoidance only |
| `SightSensor`, `HearingSensor`, `ProximitySensor`, `DamageSensor`, `NavigationSensor` | what an agent can notice |
| `BotController` | a character, an agent, a behaviour. Turned off or destroyed, it writes neutral intent in the same change |
| `AIController` | goal, state machine and plan of an agent, which need not be a character |

**Profile**: radius, height, step, slope, ledge clearance, speed and acceleration hints, modes, area costs, tolerances.
A tile baked for a smaller body never answers for a larger one. One profile for each tile set at first. Several only
after it is measured that sharing the raster pays.

**Ground** is a mesh of convex polygons in tiles, not a height map and not a grid. It handles ramps, stairs, caves,
bridges and floors above each other. A tile has vertices quantised from its own origin, polygons, neighbours, border
edges, clearance, areas, height range and links. The set has version, bake settings, profiles, areas, a coarse graph of
clusters, links, source signatures and messages. A polygon handle is revision, tile and polygon. It is never saved,
sent or shown to scripts.

**Other ways to travel** share the list of typed route parts and not the mesh:

| domain | form |
|---|---|
| climb | links and strips, also made from `Climbable` parts |
| water, air | sparse 3D cells, volumes or authored lanes |
| change of domain | named links: jump, dive, take off, land, portal |

## Baking

1. On the owner thread, copy what matters: shapes, places, masks, static modifiers, links, profiles, settings, source
   names and signatures. A worker never holds a store pointer.
2. For each tile: collect with a halo, raster triangles and hulls to spans, mark slope, headroom, step and ledge, apply
   modifiers, build regions, trace and simplify outlines, cut into convex polygons, join neighbours and clusters,
   attach links, then sort, encode, hash and check.
3. Sort everything by stable keys and quantise before comparing. The same source gives the same bytes with any number
   of workers.
4. A changed source makes dirty only the tiles that its old or new box meets, plus the halo. The cache key is settings
   plus source signatures. A hit does no work.
5. The set is published only when every asked tile is good. A late or cancelled result is dropped by job, revision,
   settings and tile.

**Changes in play** do not bake. A door is a link that is switched. A crate is an obstacle. A game that truly changes
the ground asks for a new artifact, waits outside the tick, and publishes at a barrier with the tick recorded. Until
then all queries read the old one. This is how a wall broken by [destruction](../engine/PHYSICS.md) opens a way.

## Queries

- **Ends** are projected to the mesh inside a bounded radius and height. Ties: distance, height error, area cost, tile
  and polygon key.
- **Long routes**: A* over clusters, then A* over polygons inside that corridor. Short ones skip the first. The open
  list compares estimated cost, paid cost, key, number. Costs are finite, not negative, and quantised.
- **Corners** come from a funnel over the corridor. Links and area changes stay. A point goes only when the straight
  piece stays inside the corridor.
- **Statuses**: `NotComputed`, `Queued`, `Success`, `Partial`, `NoPath`, `OutsideNavigation`, `Unloaded`, `OverBudget`,
  `Stale`, `Invalid`. A part of a route is never called whole.
- **Batches** close at a named phase, are sorted by tick, agent and number, run on jobs above a measured size, and
  commit in order. Thread count changes no route.
- **Repair** when the revision moved, an obstacle blocks the next piece, the agent left the corridor, the goal moved
  too far, a link changed or a tile is gone. First back onto the corridor, then a local search, then a whole one.
  Capped for each agent and world, so a moving goal does not cost one search a frame.

## Links and travel

The follower writes steering. The character decides whether it can step, slide or fall. When it gets less far than
planned, the agent notes that it is blocked and repairs. Far bodies step every 2nd or 4th tick, or not at all
(`CharacterService:GetFidelity`), so "no progress" counts the body's own steps and not the agent's ticks `[E]`.

- **Jumps and drops** are links with entry speed, direction, landing volume and cost. No plain edge means a jump.
- **Climbs** give entry, axis, length and exit. The body climbs when its own rules say so.
- **Doors, lifts, game actions**: on approach the bot sends the named action with link, revision and number. Gameplay
  accepts, refuses or lets wait, and the follower waits a bounded time. A failure makes the link dear or shut for that
  agent. No script runs inside the search.
- **Portals** use the same seam transform as sight and travel. A route into another world holds names and frames, never
  a pointer or an entity of that world. Each world finds its own part.

Named actions need the request and answer rows of [characters](characters.md#intent-actions).

## Obstacles and crowds

Obstacles are an overlay in sorted order on tiles that never change. Taking one away costs no bake.

Avoidance changes the wished velocity for the next tick. It cannot change the route, move a body or skip a link.
Neighbours come from a spatial grid by distance, time to contact, key. Too many keeps the nearest, and is counted.
Solver: a velocity obstacle method with a fixed horizon, neighbour count and number of passes, quantised in and out,
priorities for who gives way, and slowing then stopping as the last way out. Equal cases settle by key. All agents read
one frozen picture and write their own row. Groups may take places on a link and wait at queue points. Agents on two
floors do not avoid each other. Far agents that decide nothing may look at fewer neighbours. Agents of the server keep
their intent and actions on every tick.

## Senses

Four steps, and no behaviour code inside: gather candidates, write world queries, physics answers, reduce to facts. The
whole memory is committed before goals are looked at.

- **Sight**: range, cone, tags, box, and rays only for what is left. A fact has target, last place, speed, sureness,
  first and last tick, and the sense. A bounded set of points on the target for half-hidden ones.
- **Hearing**: gameplay sends `PerceptionSoundEvent` with place, loudness, kind, source and tick. It never comes from
  the audio mixer.
- **Nearness** uses the grid and tags. **Damage** reads the events gameplay already makes.
- **Memory** is bounded and typed: boolean, number, `Vector3`, entity of this world, name, tick. A full one drops by a
  stated rule and counts it. It is what was seen, not what is true.

Use `UpdateCadence` to say when each is due. `NpcPerception` holds one target, and becomes the simple case of this
memory `[E]`.

## Deciding

Three separate things: **AI** says what matters and where to go. **Character state** says whether the body stands,
falls or climbs. **Animation** shows it. None contains another.

- **Blackboard**: bounded, typed keys with default, whether saved or sent, who may write, and range. It copies no
  health and no route. Conditions read those by name.
- **Goals**: name, conditions, bounded score, cooldown, least time held, one entry into a plan. Ties by the author's
  priority, then name. A forced goal still passes the checks.
- **State machine** of an `AIController`: an unchanging asset and one bounded row. Exclusive parents have one live
  child, and parallel ones a bounded set of regions. A transition has source, target, guard (AND, OR, NOT over typed
  conditions), priority, least time, cooldown and reason. Ties: priority, deeper source, name. One transition for each
  region in a tick, all regions decided on one picture and committed together. States may go round over several ticks.
  Going round inside one tick is refused. A missing state never falls to the first in the file.
- **Plan**: sequence, selector, condition, choice by score, wait by ticks, set a key, ask for a path, follow, face,
  stop, send an action, wait for an answer, retry with a bound, call a registered task. No loops, recursion,
  allocation, files, network or direct writes.
- **Goals choose states, never the other way.** A state may pick its own entry into the plan. One plan runs at a time,
  and the old one is cancelled or put aside by its stated rule first.
- **Tasks** answer `Running`, `Succeeded`, `Failed` or `Cancelled` with a reason. They hold no store pointer over
  ticks. A spent budget goes on at the same place next tick.
- **Script logic** reads a copied picture and sends typed requests. They are checked and committed, and seen on the
  next AI tick. No callback runs inside a worker or a solver.
- **Requests** have id, kind, tick and agent generation, and for a character also the lease token and generation.
  Answers come on the next AI tick. Old ones are ignored.
- **When a player takes the body**, the bot's actions are cancelled or put aside, and its lease is dead. The AI stays,
  and the body's state and animation go on.
- **Chance** draws from a stream seeded by world, agent, content and a number. Never by clock, thread or frame rate.

Example:

```text
Patrol -- sees an enemy --> Chase -- in range --> Attack -- out of range --> Chase
Patrol -- hears a sound --> Investigate -- time over --> Return -- home --> Patrol
Chase -- target forgotten --> Investigate -- sees an enemy --> Chase
any of them -- dead or switched off --> Disabled -- switched on --> Patrol
```

`Disabled` is a sibling of them all with the highest priority, so no state has to remember it.

**Sources.** Studio draws with `ang`. The compiler takes a plain document and checks types, cycles, dead nodes, names
and the sum of the bounds, and gives an unchanging artifact with a hash. An unknown node stays in the document and
cannot be published. Studio and a command line tool also write the state tree as SVG and as one HTML file with no
outside parts: true black, white text, the same bytes for the same source, labels escaped, and, when asked, the live
states of one tick marked.

## One tick on the authority

1. Barrier. A finished artifact may go in.
2. Freeze the snapshot and sources.
3. Gather agents, obstacles, senses and events in stable order.
4. Update overlay and grids.
5. Write the sense queries.
6. Physics answers them.
7. Commit memories.
8. Goals, states, plans, from committed facts and last tick's answers.
9. Close and sort path requests.
10. Solve, join.
11. Repair and advance routes.
12. Avoidance.
13. Commit in stable order.
14. Bots write intent.
15. Characters step, and answer actions for the next AI tick.
16. Counters.

## Streaming, saving, sending

- Tile coordinates match the cell grid of [world streaming](../engine/WORLD_STREAMING.md) by an exact stated ratio. Streaming
  owns loading and eviction. Navigation asks for tiles by name and priority, for agents, a short way along routes,
  waiting queries, links and preview cameras.
- The cluster graph stays loaded, so `NoPath` and `Unloaded` differ. A search pins its tiles until its batch ends. A
  route pins its tile and a short way ahead. An agent never walks through ground that is not there.
- Neighbours carry matching border keys. A mismatch is a content error with both hashes.
- **Saved**: settings, profiles, areas, modifiers, links, agents, senses, bots, goals, plan names, marked keys and the
  artifact's name. Polygons are never in a snapshot.
- **Sent**: the artifact's name when a client needs it, public properties, bodies as always, and named actions that
  must be shown. Not sent: paths, memory and plan stacks. Studio gets a diagnostic stream with a byte budget.
- **Recorded for replay**: artifact and publish tick, requests and statuses, goal changes, random numbers, action
  requests and answers, intent, and every budget that bit.
- A client's path request is a wish. Clients publish nothing, lease nothing, set no goals, make up no facts and raise
  no budgets. A path from a client is never believed.

## Script use

```luau
local NavigationService = game:GetService("NavigationService")
local path = NavigationService:CreatePath({ AgentProfile = "Humanoid" })

if path:ComputeAsync(origin, destination) == Enum.NavigationPathStatus.Success then
	for _, waypoint in path:GetWaypoints() do
		moveTo(waypoint.Position)
	end
end
```

`ComputeAsync` waits for the world's batch. `TryCompute` does not wait and may answer `Queued`. A waypoint has
position, mode, area and link. Also: `RequestBake`, `PublishBake`, `CancelBake`, `GetAgentProfile`, `GetArea`,
`GetDebugStatistics`. An agent takes a goal or a path, can be stopped, and tells of blocked, link asked, done and
failed. Senses tell of gained, updated, forgotten and too many. `ControlModule:MoveTo` uses a path when the world has
navigation, and walks straight when it has none.

## Studio

A `View > Navigation` panel: profiles and areas, bake bounds and filters, full or changed tiles, progress and cancel,
counts, messages by tile, publish and go back. Overlays: polygons by area, tile borders, clearance, links, blocked
polygons, routes, avoidance, cones and rays, and the live state with its failed guard. A probe with two ends shows the
same query that scripts use. What is hidden does no work.

## Limits and hostile input

Tiles and behaviour files are hostile. The reader checks sizes, counts, count times stride, finite numbers, winding,
neighbours, costs, links, cycles and types before it builds anything, and both readers get fuzz targets. A bad file
leaves the last good snapshot in place.

Every list named above has a cap with a status and a counter: tiles, polygons, links, obstacles, queries, nodes,
waypoints, routes, neighbours, rays, facts, goals, keys, operations, depth, retries, states, regions, transitions and
actions. Numbers are chosen in slice N0.

## Slices

| slice | makes | done when |
|---|---|---|
| **N0** measure | scenes (flat, stairs, cave, floors, narrow door, moving blocker, crowd) with routes written by hand, query costs, caps, rules for order and rounding. Fixes the two faults above | the module edges pass the architecture check; numbers are written here |
| **N1** bake | tile format and reader, source copy, raster to polygons, seams, changed tiles, cancel, publish | bad files fail and are fuzzed; same bytes for any worker count; untouched tiles do no work; only tiles by the change are baked; seams match; a cancel publishes nothing |
| **N2** routes | projection, A*, funnel, batches, `NavigationPath`, agents, repair, click-to-move | same route for any worker count; every status tested; no cut through a ceiling; caps hold for hostile input; costs for short, middle and long routes noted |
| **N3** bot and links | `BotController`, intent, doors, jumps, drops, climbs, portals, actions, stuck detection | bot and player take turns on one body; a player who takes it stops the bot before the next step; a failed link writes no state; the data export asks the new query |
| **N4** crowds | overlay, avoidance, link places | two groups pass a narrow gate without a lasting jam; same steering for any worker count; nobody is steered through a blocked edge |
| **N5** senses | the sensors, query rows, memory | the same colliders as other queries; hearing works with no audio; too many is seen and repeats |
| **N6** deciding | blackboard, goals, states, plans, editor, exports | rules under Deciding each have a test; a non-character agent runs; runtime holds no editor object; a spent budget loses no task |
| **N7** streaming and more domains | tiles by cell, routes over unloaded ground and worlds, water, air | no tile leaves during its query; a missing tile never makes a whole route; swim and fly test clearance in 3D |

Each slice also shows: both languages have the same names, and a replay gives the same intent. Costs come from release
builds with the scene, agents and workers named. Each parallel path is compared with its serial form.

## Open

- **Layer.** The plan put `navigation` at L8, next to `physics`, which is why queries go through rows. At L9 it could
  call `physics::RaycastBatch` downward, which exists now. Rows keep the two apart and can be recorded. A call is less
  code `[E]`. Settle in N0.
- Tile size, cell size, height step and outline error: from N0's scenes.
- Which velocity obstacle solver: by stable output, flow and cost.
- Whether a normal save keeps live routes and plans, or only live snapshots do.
- The text form of the behaviour source.
- Whether `UpdateCadenceService` stays as the simple way for scripts beside `AIController`, or becomes part of it
  `[G]`.

## Not in the first system

A general AI machine or script language in graphs. Learned navigation. Parkour made up by itself. Squad tactics and
plans over the whole game. A navmesh built again every tick. Paths for cloth, vehicles or ragdolls. Choice of clips.
Flow fields: later, for many agents with one goal, when a need is measured. Cover search beyond
`UpdateCadenceService:Cover`: games build it on the facts.
