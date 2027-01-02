# Wormholes

How a mouth bends light, carries bodies, shows another world and hands a player to another server. For what an author
sets on a `Wormhole`, read [worlds and streaming](../../skills/atomic-worlds-streaming/SKILL.md). What is still missing
is in [the plan](../system-plans/wormholes.md).

## Why a volume and not a plane

The engine once had flat portals. They cut a body on a plane of no thickness, so drawing, shadows, particles, physics
and the camera all had to agree on that plane to the pixel. A wormhole has no plane. The way through is a volume, light
bends smoothly in it, and a body is in one place at a time. Nothing is split and nothing is drawn twice by physics.

A saved game with an old `Portal` loads without it: the item and its children are left out and the log names it
(`mono.engine/game/src/Game.cpp`).

## Model

Two flat spaces are joined by a smooth throat in a fourth direction `w`. Side A lies at `w = -Depth` and side B at
`w = +Depth`. The throat is the mouth's shape drawn out along `w`, joined to both sides by a smooth union.

- `w = 0` is the middle. It is the only place where a body changes owner.
- Side B's axes are mouth B's frame, reflected, so a trip is a proper rotation and up stays up.
- `PortalTransform` is the one map from side to side, `destination * source^-1`, for places, directions and speeds.
- Light and bodies use the same steps (`mono.engine/wormhole`). So a body goes where the picture showed it would go.

| Number | What it does |
|---|---|
| `Depth` | Half the length of the throat. Long gives a tunnel with repeating worlds. Tiny reads as a flat door |
| `Squash` | Cross-section in the middle. Below 1 pinches, above 1 bulges |
| `Softness` | How soft the rim is, and so how wide the ring of bent light |

Every step and tolerance is a share of the smallest feature of the throat, never metres. A throat of 1 mm is as exact as
one of 1 m. All three numbers may change while somebody is inside: the rider keeps its share of the way.

## Light

### A ball: the table

Space round a ball is the same from every side, so a ray stays in one plane and a small table answers for all of them:
how far the eye is and at what angle it looks, to which side the ray leaves and at what angle. The table is made once on
the processor for each shape and read by the shader.

### Every other shape: the march

`wormhole.frag` walks each ray over the surface. It marches at half size. A pixel blends the four exits round it where
they agree within 0.25 degrees, blends four shaded exits where rays scatter, and marches its own ray elsewhere.

- A ray stops at 96 steps, and at up to 512 in a throat long against its mouth. One that runs out shows the world it was
  heading into.
- A mouth whose camera and shape did not change keeps its exits from the last frame (`render.wormhole.exits_kept`). In
  WormholeBalls that took the pass from 1.67 to 0.26 ms (1280x720, RTX 4090, 2026-12-18).

### What a bent ray sees

1. Each mouth has a cube, six pictures of what lies round it. Where the lit frame already shows what the ray meets, that
   is used instead, so the eye sees the scene bent and not a second picture of it.
2. A cube is right only for things far away. So its depth is searched for the point that the ray really meets: up to ten
   reads, within 6 lens radii. Four reads left walls seen edge-on bent into arcs.
3. Where the depth steps, the sample goes to the side that saw farthest, so an outline is not smeared over the
   background.
4. The ray of a ball that hardly bends fades to the scene. The fade starts where a rider is let go, so neither the edge
   of the lens nor the eye leaving it shows a step.

Cubes are at most 512 texels a face, 1,024 for the pair the eye is in. All live mouths share one budget and the largest
faces halve first. Four pairs are live at once, the nearest. A world has 16 pairs at most.

### A flat door

A thin mouth whose size along its normal, `Depth` and `Softness` together are at most 5 % of the opening, with `Squash`
1, bends nothing that an eye can see. It is a **flat opening**. It is drawn as a hole: the world past the partner is
drawn from the eye, carried through the door, and cut at the far mouth. No cube is used. A cube lacks every side that
the middle of the mouth cannot see, and that put streaks beside a pillar behind a door.

Within one world this is `IsFlatDoorway`. To another world it is a `DoorwayPicture`, see below.

### Light that crosses

Drawn frames let no lamp, sun or shadow through a mouth. A mouth gives the ground round it a glow of the other side, out
to 4 lens radii. It is added before any mouth is drawn, so mouths side by side on one wall add up. Traced frames carry
bounced light through thin doors and balls, see the plan [light through
things](LIGHT_THROUGH_THINGS.md).

### Cost

The lens pass has a gate of 4 ms with four mouths of mixed shape at 4K on an RTX 4090 (`just bench
suite.engine.render.bench.wormholes`). Measured in December 2026: 3.2 to 3.7 ms, 5.64 steps a pixel. The first version
took 43.6 ms, of which 35 ms were extra rays at pixel corners. Half-size exits replaced those.

## Bodies

A body whose reference point comes into a mouth becomes a **rider**. Its physics body is parked: no contacts, no solver.
Its point moves through the throat with the speed it had, and on the far side it gets its body back with speed and spin
turned by the map. The frame round an opening is an ordinary collider on each side.

- Riders step by the size of the throat and not by the frame. A fast body cannot skip a throat of 1 mm.
- Two riders do not touch each other. That is by design.
- A rider is drawn once, where its light would seem to come from, and shrinks toward the throat.
- A part halfway through a flat door that is no rider, such as an anchored one, is drawn at both mouths
  (`AppendDoorwayTwins`). The second has no collider.
- A moving mouth sweeps up what it passes. A body's speed is taken relative to the mouth it enters and given that of the
  one it leaves.
- Frame boxes reach along the normal as far as the frame is wide, at most half a stud. Thinner ones let a ball that was
  driven into resting ones out at the back at 30 Hz.
- A pair that touches at the start of a step still counts for the sweep. Without that, a ball driven into one it rested
  against went through it at 30 Hz.
- A character in a throat is not stepped and is owed no ticks after it.
- Where the cells round the far mouth are not loaded, the rider waits in the throat ([streaming](WORLD_STREAMING.md)).

A client predicts its own character through a throat by the same rule, starting from the server's `WormholeRiding`.

The camera's eye rides too. Inside the lens the whole picture is one pass, so there is no moment when the eye changes
from one way of drawing to another.

## The far view

What a flat door to another world shows is that world, drawn here, in this frame, from a copy this client holds, through
the eye that looks. With no copy the door is closed, in the colour of the fog. Nothing waits and nothing shows an old
eye.

| Part | Where | Facts |
|---|---|---|
| Who offers a copy | `mono.server/src/PortalApproach.cpp` | The near server, within 64 studs of the lens, for the nearest mouth of each world, three worlds at most |
| The copy | `Client::PortalCopies`, `mono.client/src/ClientPortal.cpp` | A connection of its own to the far server. It says `Approach` first, which makes it a viewer |
| What a viewer is sent | `mono.server/src/ViewerRegion.cpp` | What stands within 128 studs of the far world's doors, kept to 160. A character is sent whole or not at all. In a streamed world `CellInterest` decides |
| Viewer places | `--max-viewers`, 64 | Apart from the places of players, so lookers lock nobody out |
| The edge | `DoorwayWorld::Reach` | The picture dissolves into the far world's own sky from 96 to 128. Fading to the fog colour drew a dark band |
| The pictures | `DoorwayPictures`, `mono.client/src/ClientDoorways.cpp` | One for each door, 12 at most. Doors on screen are drawn each frame, over their own pixels |
| Doors in doors | `PlanDoorways` | A door inside a picture shows its last picture, and two of those are drawn anew each frame, oldest first. A loop of doors costs one picture a door |

When the player walks through, the same connection widens from the ball to all they may see. There is no second join and
no second snapshot: 40 to 4,040 parts were added to one connection in the test.

**Why a ball of 128.** The far ground of WormholeLoop has its farthest corner 100 studs from the door, and that of
WormholeHub 97. 64 would cut both. 100 clients over 25,600 entities cost 611 bytes a tick each with cells, where the
whole world cost 22,400.

### The eye and the body cross apart

A third-person camera may be in one world while the body is in the other.

- `scene::EyeWorld` says the eye is away. The display is then the far copy, with its sky, fog and light, and the body's
  world is what its doors show.
- The ear stays at the near mouth. Interface, input and movement stay with the body's world. 3D clicks are ignored while
  the eye is away.
- `scene::CarriedCamera` keeps the camera at its distance behind a body that was handed over, until a camera script runs
  in the new world.
- A body halfway through a flat door is drawn in the far picture and, mapped back, on the near side (`Guest` in
  `ClientDoorways.cpp`).

### Bent mouths between worlds

A bent mouth to another world takes six cube faces, which that world's renderer makes and sends. In one client all is
well. Between servers it needs `--presentation-program`, or the mouth stays black.

## Handing a body to another world

Each world owns one real mouth and a stand-in that stands where the far mouth is. A rider is held at the far edge of the
throat, and `script::PortalTransfer` hands it over (`mono.engine/script/src/PortalTransfer.cpp`).

| Step | From | What |
|---|---|---|
| Offer (prepare) | source | Who comes, through which mouth, with a fence |
| Ready | destination | There is room, and a place is kept |
| Commit | source | The sealed state of the body at tick `H` |
| Done | destination | The body lives there |
| Cancel | source | The body turned back before the commit |

- **The fence** names the topology, the epoch of authority, the revision of the preparation, the baseline and its hash,
  and `H` in both clocks. A message with an older one does nothing.
- **One owner.** The source owns the body up to `H` and seals it there. The destination owns it after. In no tick are
  there two live copies.
- **The band.** Authority moves a quarter of the depth past `w = 0`. So standing in the middle does nothing. Turning
  back before the commit cancels; after it, it is a new crossing.
- **Identity.** `BodyKey` is the name that lasts, with a generation that goes up on each arrival. No handle and no
  `WorldId` crosses.
- **What is carried** is the list in `PortalTransfer.cpp`, tags by name, attributes, and types a game names with
  `RegisterPortalComponent`. Something on no list refuses the body before anything is frozen.
- **A repeat** gets the recorded answer and does nothing twice.

**After a restart.** The server writes its decisions to a journal (`mono.server/src/PortalJournal.cpp`). A restored
decision freezes its body and sends the journalled state again, never a new one. A destination that has it says Done and
the frozen copy goes. One that refuses it gives the body back to the source. The journal is under that host's own
DataStore root, so a transfer that was open on a dead machine is ended and not resumed.

**Input counts once.** Inputs the destination needs are sent on, in order, and acknowledged. They wait there until the
commit says which were used already. For one second after the client speaks to the new server itself, late ones still
count.

**The client** joins the destination before it is let through. What it draws never holds the body up. The picture of the
old world stays until the new one is ready (`mono.client/src/PortalReadiness.hpp`).

The rules that change most easily by mistake are in `mono.engine/script/AGENTS.md`, "Portal transfers".

Shards of one split world do not use this. They hand bodies over inside one tick, see [split worlds](SPLIT_WORLDS.md).

## Limits

- 16 pairs in a world, four of them live in a picture, 32 riders drawn.
- Only the nearest far side that needs it gets a fine map of the sun.
- Doors between worlds have one scale.
- Nothing but a body crosses a door between worlds: no bullet, query, sound or prompt.
- Studio does not draw other worlds through doors.

## Checking a change

| Change | Run |
|---|---|
| Geometry | `engine.wormhole` tests. The library is the reference: shader and physics are checked against it, never the other way round |
| The lens | `[wormhole]` tests in `mono.engine/render/tests`, and `scripts/demos/capture-wormholes.sh`, which compares fixed views with `scripts/demos/goldens/wormholes` (`SEED=1` writes new ones) |
| Riders | `mono.complexsims/suites/physics/tests/Wormholes.cpp` |
| Between worlds | `mono.engine/script/tests/WormholeTransfer.cpp`, `PortalTransferProcess.cpp`, `mono.server/tests/WormholeWalk.cpp` |

Anything that depends on the tick runs at 30, 60, 144 and 240 and gives its times in seconds. The matrix between worlds
has 0, 50, 150 and 300 ms of round trip, 0 and 30 ms of jitter and 0, 1 and 5 % loss, with and without repeated and
swapped messages. The gate for a flat-looking door is a square mouth 1 mm deep against an unbroken room: no row of the
floor missing and none twice.
