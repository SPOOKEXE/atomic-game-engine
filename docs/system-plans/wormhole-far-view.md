# Wormhole far view plan

**Status: the core is built** (FV1 to FV6, on v0.27.0, 2026-12-22). A flat
doorway to another world shows that world, drawn on the player's machine from a
copy of the 128 studs round the far side, with the doors inside it showing
theirs. The camera and the body cross it apart. Open: tickets (part of FV2),
FV7, FV8, D6, and Studio, which does not draw other worlds through doors yet.
"Built" below says how it was done where that differs from the plan. Tags: [M]
measured here, [C] read in code, [D] deduced from code and not run, [U] the user
said it, [G] a guess with a probe. Arithmetic is shown where it is used.
Related: [`wormholes.md`](wormholes.md), [`portals.md`](portals.md),
[`world-streaming.md`](world-streaming.md).

## Goal

A player whose worlds live in different server processes looks through a
doorway and sees the live far world, sharp and with correct parallax, at the
frame rate of the near one. Their camera may pass the throat before, with or
without their body. They pay for one bounded ball of the far world, never a
second whole copy.

| budget | limit | scene, size, machine, build | before |
|---|---|---|---|
| far picture age | drawn in the same frame, from the same eye | WormholeLoop, 1920x1080 | cube faces of about 147 texels, no parallax (K8) |
| far draw, GPU | at most 1.25 times the far world drawn as the main view at the same pixels | door fills the screen, RTX 4090, `release` | not measured (U1) |
| far draw, CPU | 1.0 ms a region, 2.5 ms for all far views | WormholeLoop, `release` | not measured (U2) |
| first live picture | before the body is 20 studs from the door | walking at 16 studs/s, 100 ms RTT | never opens at most doors (K3) |
| steady data | 20 KB/s a region | about 700 entities, 30 ticks/s | whole world: 22,400 B a tick, 672 KB/s [M] |
| server, 64 viewers | 1.0 ms a tick over the same 64 players without viewers | far server, 30 ticks/s | not measured (U4) |
| eye crossing | worst frame change over its neighbours at most 4, no black frame | 30, 60, 144, 240 FPS | that bound passes for same-world mouths only [M] |

Real uses [U]: a hub with several doors; two worlds joined by A, B, C, D and
walked four times round (`WormholeLoop.luau`); a third-person camera whose arm
is still in world 1 when the body is in world 2.

## Built

| part | where | how it differs from the plan |
|---|---|---|
| Pictures of doors | `DoorwayPictures` in `mono.engine/render/src/portal/`, `mono.client/src/ClientDoorways.cpp` | Named for pictures, not regions. Each door keeps one picture, over its own pixels |
| Doors in doors | `PlanDoorways` | No depth limit: a door inside a picture shows its last picture, and two of them are redrawn each frame, oldest first. At most 12 doors keep one |
| Copies of far worlds | `Client::PortalCopies` | Up to three, asked for by the near server at 64 studs, nearest first. The client does not ask |
| Region | `mono.server/src/ViewerRegion.cpp` | In at 128 studs, out at 160, for viewers only. The same connection widens when its player comes through |
| Edge | `View::EdgeFade` | Dissolves into the far world's sky from 96 to 128. Fading to the fog colour drew a dark band where fog and sky differ |
| Viewer places | `--max-viewers`, 64 | As planned. No ticket yet: anyone who can dial the server may look |
| The eye away | `scene::EyeWorld` | As planned. The ear is at the near mouth instead of in the far world |
| The camera's arm over a hand-over | `scene.CarriedCamera` | New: the camera keeps its distance behind the body until a camera script runs in the new world |
| A body half through | `Guest` in `ClientDoorways.cpp` | New: drawn in the far picture and, mapped back, on the near side |

Not there: a far world's lamps no longer light the near floor through a door that
shows a picture; bent mouths still use cube faces; a camera that follows nobody
can be one door away, not two.

## Verdict on 128 x 128 with a fog barrier

Right idea: bound the copy. The size, shape and wall need changing.

- **Use a ball of radius 128 around the far mouth, not a square of side 128.** A
  square centred on the door reaches only 64 studs past it. In WormholeLoop the
  far ground runs 80 studs past door B (from z 20 to -60), and its farthest
  corner is sqrt(60^2 + 80^2) = 100 studs away. In WormholeHub it is
  sqrt(60^2 + 76^2) = 97. 64 cuts both islands; 128 holds both whole.
- **Width is cheap and depth is short.** From 10 studs before a door 5 wide, the
  view 64 studs past it is 2 x 2.5 x 74 / 10 = 37 studs wide. A 128 wide square
  wastes most of its width there and still ends too near.
- **No wall.** Fade with the far world's own fog colour over the last quarter
  (96 to 128 studs), and only when the server says it cut something off. A
  world that fits in the ball gets no added fog. A thing 10 studs tall at the
  edge, seen from 10 studs before the door, is 56 pixels at 1080p and 70 degrees
  (771 x 10 / 138), so an edge without fog would pop.
- **It is not a wall for the player.** On crossing, the same connection widens to
  the normal range and the added fog lifts as the cells land.

## Decisions for you

| # | question | recommended | if not |
|---|---|---|---|
| D1 | region size | radius 128, kept to 160. Built; no shrinking on a bad link | 64 cuts the demo islands; 256 holds up to 4 times the ground |
| D2 | who may look into a world | only through a door that the far world has itself, with a ticket its server issued | anyone who can dial the address gets public rows, as today (K6) |
| D3 | connection slots | `MaximumViewers`, 64, apart from the 64 players. Built | viewers lock players out of a full server (K5) |
| D4 | doors seen through doors | answered [U]: as deep as it looks, each inner door showing its last picture | two levels, then a closed door |
| D5 | 3D clicks while the camera is in the other world | ignored; ScreenGui and movement keep working | needs a remote-pick protocol and authority rules |
| D6 | the server-made cube images (`--presentation-program`) | delete in FV8 if nobody ships with them | two ways to draw one door stay alive |

Assumed, say if wrong: a door farther than 64 studs may look closed; a client
holds at most three regions; a camera that flies more than 128 studs past the
door sees fog, not more world; far sounds are not heard through the door.

## Known

| # | part | where | gives | must change |
|---|---|---|---|---|
| K1 | A replica of the far world already exists twice over: before a crossing (approach) and after it (retained room). The approach becomes the player's connection without a second join. | `mono.client/src/ClientPortal.cpp:643`, `:69`, `:494` | sockets, content, world, adoption [C] | one of each at a time; make both the same thing |
| K2 | `PreparePortalWorldView` draws any replica as the whole display, with its lighting, shaders and interface. | `mono.client/src/ClientPortal.cpp:120` | the camera crossing primitive [C] | today it serves one held frame |
| K3 | **Fixed.** The server sent the approach with `Through.Origin` zero; the client compared the character's distance to that origin with 16 studs, so a replica opened near the world's (0, 0, 0) and not near the door. | `mono.server/src/PortalApproach.cpp:24`, `mono.client/src/ClientPortal.cpp:656` | [C] | done |
| K4 | A client with no player is a visitor. All visitors share one interest: every cross-world mouth of the world at the full streaming range. With streaming off, the default, a visitor got the whole world. **Fixed**, 128 studs. | `mono.server/src/CellInterest.hpp:76`, `mono.server/src/CellInterest.cpp:271`, `:346` | a ready place to narrow [C] | done, one shared region for all doors; a world that streams keeps its own range |
| K5 | **Fixed.** The listener turned a connection away once 64 peers were in, whatever they were. | `mono.engine/replication/src/Listener.cpp:382`, `:557` | [C] | done |
| K6 | A visitor cannot move or own anything and is not sent player-only or owner-only rows. Nothing checks that it was invited. | `mono.server/src/Server.cpp:2626`, `:3859` | safe input rules [C] | ticket and consent |
| K7 | A cross-world camera already has the right pose: the arm marches out through the stand-in, which sits where the far mouth is in far coordinates. **Fixed:** the near world was still the one drawn there, and a free camera could leave and not come back. | `mono.engine/physics/src/Wormholes.cpp:1173`, `:703`, `:443` | pose [C] | done, `scene::EyeWorld` |
| K8 | Far pictures are six cube faces from the mouth's centre, imported without depth. Half of 512 x 512 pixels is split over all mouths: sqrt(262,144 / 2 / 6) = 147 texels a face with one mouth, 73 with four. A 90 degree face needs 2 x 771 = 1,542 at 1080p. | `mono.client/src/Scene.cpp:420`, `mono.engine/render/src/nodes/WormholeNodes.cpp:1005` | far light on the near floor [C] | keep for light only |
| K9 | A same-world flat doorway is drawn as a hole at full view resolution, from the eye carried through, clipped at the far plane. Cross-world mouths are excluded. | `mono.engine/render/src/portal/WormholeLens.cpp:384`, `ViewThroughDoorway` | exact parallax [C] | done |
| K10 | A queued resident capture is drawn by `RenderViews` and adopted with no copy to the CPU. Capped at 512 x 512, six in flight. | `mono.engine/render/src/resources/ResourceImageQueue.hpp`, `mono.engine/render/src/portal/PortalImageProducerPump.cpp:694` | HDR colour with far sky, fog, shadows [C] | lift the cap for resident images only |
| K11 | WormholeWorlds doors still bend, so they use cube faces. Flat means at most 5% of the opening. WormholeHub, WormholeLoop and WormholeDoors are flat. | `mono.engine/examples/assets/scripts/` | [C] | FV7 |
| K12 | A capture of a replica draws that world's own mouths, whose far faces nobody fills. | `mono.engine/render/src/nodes/WormholeNodes.cpp:1010` | black door inside a door [D] | done for flat doors |
| K13 | The sound listener and the interface both use `InterfaceWorld()`, the body's world. | `mono.client/src/Client.cpp:1660`, `:2424` | [C] | done for the ear: while the eye is away it hears from the near mouth |
| K14 | Cost figures. 100 clients over 25,600 entities: 611 B a tick with cells (704 entities), 0.008 ms a client to publish, 0.18 ms to choose cells for all. StreamedTown join: 129,374 B, of which 120,693 is script source, 1.0 s. Travel to another process: 950 ms. A link under about 64 KB/s cannot join. | [`world-streaming.md`](world-streaming.md) | [M] | none |
| K15 | `loadtest --travel` walks virtual clients through cross-world doors. Uncommitted, another agent's. | `mono.tools/loadtest/src/Travel.cpp` | 64-client harness [C] | add viewers that only look |
| K16 | The far world is found by the pair whose stand-in is nearest the source mouth. | `AdmitWormholeCarry`, `mono.engine/scene/src/portals/Wormhole.cpp:621` | names the far mouth with no new id [C] | reuse for views |

## Unknown

| # | question | matters because | probe | settles | answer |
|---|---|---|---|---|---|
| U1 | Can a second world be captured at full size and shown in the same frame inside the GPU budget? | the whole design rests on it | FV1: two local worlds, door filling 1920x1080, GPU timings on | over 1.25 times: far view at 0.7 scale; still over: half rate with the image reused | open |
| U2 | What does collecting a second world cost the render thread each frame? | three regions multiply it | spans in FV1 at 26, 450 and 12,816 entities | over 1.0 ms at 450: keep rows of unchanged ticks | open |
| U3 | What does one region cost the client in memory? | three are held | process and device bytes before and after opening in FV3 | over 64 MB beside shared assets: hold two | open |
| U4 | What do 64 viewers cost a far server at once? Two joins a tick means at least 32 ticks, 1.07 s. A 10,000 entity join took about 113 ms [M]; 450 may take about 5 ms [G, linear]. | a stalled tick hurts players | FV8, 64 viewers through one door | over budget: one viewer join a tick, players first | open |
| U5 | Does an established connection take thousands of entering rows without a fresh snapshot? | widening on arrival relies on it | FV2 test: widen from 450 to 12,816 entities | if it resnapshots: widen in steps of cells | yes: 40 to 4,040 parts on one connection, no second snapshot [M] |
| U6 | Do a far world's LocalScripts run in an approach replica? | a room only looked at must not run code | FV3 test with a counting LocalScript | either way the heartbeat is stopped until adoption, as `RetainPortalObservation` does | open |

## Joins

| kind | from | to | what crosses | owner | when | if missing or stale |
|---|---|---|---|---|---|---|
| join | client eye and its mouths | near server | "open this door", by route name | client picks, server allows | when the wish changes, renewed every 2 s | no answer: the door stays closed |
| join | near server | far server | approach request with mouth place and source world | far server | on request | refused with a reason; asked again after 10 s |
| join | far server | client | address, identity, range, "cut" flag, 64-bit ticket | far server | in the answer | ticket dies after 10 s unused |
| join | client | far server | ticket, first message on the new connection | far server | once | no or bad ticket: no rows, dropped after 5 s |
| link | region | far mouth | mouth entity on the far server, checked each publish | far server | each publish | mouth gone or retargeted: view ends, door closes |
| join | region | primary world | socket, connection, content, world | client | at transfer | as today; a cold join if the region is missing |
| join | primary world | region | the same, back again | client | at adoption | the old room becomes a region of the mouth just used |
| join | camera system | client display | which world the eye is in | `scene::EyeWorld` (new) | each frame, before collection | no drawable copy: the eye stops in the throat |
| join | body world | every view of the body | predicted body rows, clipped at the mouth plane | body world | each frame | body hidden in the other copy by `BodyKey` |
| map | far pose | near picture | stand-in frame; scale is 1 across worlds | near world | each frame | a stand-in off its far mouth shows and arrives there, as today |

Not touched: physics across the door, chat, voice, DataStores, the transfer
fences and journal, split worlds, travel by teleport.

## Model

**Rule: a picture of another world is drawn on this machine, in this frame, from
a copy held here, through the eye that sees it. With no copy, the door is
closed.** Nothing waits, nothing shows an old eye, and an eye never enters a
world it cannot draw.

```
near server --ask--> far server --ticket--> client --ticket--> far server
                                              |
        FarRegion (new): socket + world, ball of 128 round the far mouth
           |  look      : drawn through the door, deepest door first
           |  eye in    : drawn as the whole display (PreparePortalWorldView)
           |  body in   : becomes the primary world, range widens in place
           '  body left : narrows to the ball round the door just used
```

**Region.** Range 128 to enter and 160 to leave, in 32 stud cells when the world
does not stream, else the world's own cells and the smaller of the two ranges.
It is the existing `SpatialInterest` with one shared key for each viewed mouth, so 64
viewers of one door cost one choice of cells, not 64. Encoding stays per client,
because acknowledgements are. `SpatialPressure` shrinks a mouth's range only for
its slow viewers: they move to a second key at the smaller range.

**Open and close.** The client decides, since only it knows the eye. It opens a
door at 64 studs from the lens edge (4.0 s of walking at 16 studs/s; the present
20 studs give 1.25 s against a measured 950 ms travel) and closes at 80 after
5 s. Nearest three win; a region that holds the eye or a transfer is never
dropped. Doors are only opened from the world the body or the eye is in. The server
refuses a mouth that the client is not being sent, and more than three new asks a second.

**What shows when.** Live region: the far world, its sky and its light. No region
yet, or refused: a closed door in the far world's fog colour, or the near one's
until the first answer. Live arrives as a 150 ms fade over that colour.

**Camera.** `TraverseWormholeCameras` writes `scene::EyeWorld`: the far world once
the eye passes w = 0 or leaves by the stand-in, the body's world otherwise. For
cameras only, a stand-in then lets the eye back in.

- Display: eye world is the body world: as today. Otherwise the region is the
  main view, and the body's world is what its doors show.
- Lighting, sky, fog, wetness and post effects come from the eye's world and
  change at the frame it crosses. No blend: the door already showed them.
- Sound: the ear and the world heard follow the eye, with a 100 ms crossfade.
- Interface, input, prediction and movement stay with the body's world.
- Adoption changes which copy is primary, not what is on screen. The eye's world
  and pose are the same before and after.
- The local body is drawn by its own world's prediction in both views, clipped at
  the mouth plane, so it is whole from either side.

**Recursion.** Built otherwise, see "Built": the rest of this paragraph is the depth
limit it replaced. A planner lists doors deepest first. From world 1 through A it
needs world 2 (the region), and through C it needs world 1, which is the copy
already held. So A, B, C, D, A costs two copies, not five. In WormholeLoop from
10 studs before A, door C is 50 studs away: 77 x 108 pixels, 0.4% of 1080p. Door
A again is 90 away: 43 x 60. Loops are cut by depth 2, by at most four far draws
a frame, and by the cover limit streaming uses, 1/4096 of the view. They are not
cut by world name, since the same world from a new eye is a new picture. A third
world behind a second door is closed. If world 1 streams and D is outside the
player's range, C shows what is held, with fog.

**Rivals.**

- Images made by the far server: a round trip late, a GPU on the server, 16
  players at most (`mono.server/src/ServerPresentation.cpp:29`). Fails parallax.
- Far rows added to the near world's draw list: one pass and no second collect,
  but the worlds share coordinates and overlap, and get one sky, sun and fog.
- Two whole copies: today's behaviour near the origin. Data and memory double.

### Use and avoid

| use | pays when | avoid | because |
|---|---|---|---|
| `RenderViews` with a resident capture | the copy is on this machine | the image mailbox for local copies | 512 limits, retries and one request in flight for each picture |
| the flat doorway composition (K9) | the door bends 5% or less | cube faces for flat doors | 147 texels where 1,542 are needed |
| the same connection for look, enter and leave | always | a second join on crossing | 950 ms measured |

## Limits for 64 players at doors

| item | now | with this plan |
|---|---|---|
| far connections for each player | 1, often a whole world | up to 3 balls |
| slots on a far server | shared with players | 64 players and 64 viewers; a crossing changes a viewer into a player on the same slot |
| choosing cells | one shared key | one for each viewed mouth, at most 16 (`MAX_SCENE_WORMHOLES`): about 16 / 100 x 0.18 = 0.03 ms |
| publishing | not separate | 64 x 0.008 = 0.51 ms if spread like K14 [D] |
| data out, one far server | up to 64 x 672 KB/s = 43 MB/s | 64 x 611 x 30 = 1.2 MB/s |
| joins | 2 a tick, any kind | players first, then viewers |

A player who arrives when all 64 player places are taken is refused as today, and
keeps looking. A full viewer table closes the door for the newest viewer.
Three regions need 3 x 18.3 = 55 KB/s, near the 64 KB/s join floor, so a client
whose link is behind holds only the nearest.

## Security and authority

- A viewer learns the public replicated rows within the ball, including script
  source sent to clients. It gets no player-only or owner-only rows, no input, no
  ownership and no user messages except the ticket, locale and content requests.
- Consent is authored: the far world must own a real mouth that names the source
  world, with its stand-in within 1 stud of the asking mouth (K16). No such mouth: refused.
- The far server issues the ticket for one mouth. The near server passes it
  over the player's own authenticated connection. It works once and dies with the view.
- In a world that admits players, a connection gets no rows until it is a player,
  holds a ticket or holds a transfer lease (it then sees the ball round its
  arrival mouth). The server's own image process is exempt while it exists.
- A game may refuse a view, and private or full worlds do by default. The door is
  closed; it does not say why, beyond a log line on both servers.
- A client that opens doors it is not near learns only what those doors' balls
  hold. Games that hide rooms behind doors must refuse views.

## Failure

| event | what happens |
|---|---|
| slow far server | closed door until live; walking in works as today, through the transfer |
| refused or no mouth back | closed door; asked again after 10 s |
| far server restarts | the picture holds for 1 s, then closes. An eye inside returns to the near side of the throat in one cut; a body inside follows the existing lost-session path |
| packet loss | last received state, as any replica; pressure shrinks the ball after 20 publishes behind |
| mouth moved | near side: the same frame. Far side: the ball follows the far mouth each publish |
| mouth retargeted or deleted | the route name or destination differs: that region closes and a new one opens |
| crossing during a join | the transfer takes the half-joined region over, as it takes the approach now |

## Placement

| data | lives | who marks change | crosses, bytes a frame | decides or only shown |
|---|---|---|---|---|
| viewed mouths and tickets | far server, world thread | far server | none | decides who sees |
| region world | client, one `Universe` world | the connector | 611 B a tick each at K14's size | only shown |
| far picture | device, RGBA16F | redrawn each frame | 0 to the CPU; 16.6 MB of device memory at 1080p, plus 8.3 MB depth | only shown |
| eye world | near store resource | camera system | none | decides what is drawn |

| stage | thread or queue | may wait for | grain |
|---|---|---|---|
| receive and apply regions | client main thread, as the approach now | nothing | a region |
| plan far views | client main thread | camera system | a frame |
| collect a far world | client main thread, after `Present` | that world's present | once a world, however many doors show it |
| draw far views, then the display | the same graphics queue, in order | nothing on the CPU | a door |
| choose cells for mouths | far server world thread, before publish | nothing | a mouth |

## Instruments

| counter or span | at which dispatch point | unit | proves |
|---|---|---|---|
| `client.far.regions`, `client.far.opened_ms` (new) | region pump | count, ms | open in time (P5) |
| `client.far.bytes` | region connection | bytes a second | steady data |
| `client.far.views`, `client.far.pixels`, `client.far.depth` | far view planner | a frame | recursion limits |
| `client.far.closed` with a reason | far view planner | count | no silent black doors |
| `client.eye.world_changes` (new), `client.eye.stopped` | display choice | count | one change a crossing |
| `client far view`, `far view collect`, `far view draw` spans | client frame, `Portals` category | ms | CPU budget |
| GPU timing `far.view` | `RenderViews` call for a door | ms | GPU budget |
| `server.views.open`, `server.views.refused`, `server.views.mouths` | ticket check | count | slots and consent |
| `Server::PrepareViews` (new) span | cell choice for mouths | ms | server budget |

Counters are always on; spans follow the profiler's own switch. All names in this
table are new. `just demo-profile only="WormholeLoop"` prints the report.

## Goes away

| old part | keep, modernise, replace, delete | proof | in slice |
|---|---|---|---|
| `PortalApproachReplica`, `PortalObservation` and their pumps | replace with `FarRegion` (new) | `client.portalsession` passes | FV3 |
| `NearestApproach` and the server's distance loop | delete, the client asks | `server.portalapproach` rewritten for asks | FV3 |
| the single `VISITOR` interest | replace with a key for each mouth | `server.cellinterest` | FV2 |
| `HoldDisplayEye` and its one held frame | delete | P8 | FV5 |
| `AdmittedPortalCaptureWorld`, `PORTAL_TRAILING_VIEW` | delete with the local use of the image mailbox | no caller left | FV5 |
| local six-face capture for flat doors | keep at 32 texels, one face a frame, for light on the near floor | `scripts/demos/capture-wormholes.sh` | FV1 |
| `--presentation-program` cube images and the capture-tree wire format | delete if D6 agrees, else keep as they are | nobody passes the option | FV8 |
| transfer protocol, leases, journal | keep | untouched | none |

## Slices

FV1 to FV6 are built, except the ticket and consent of FV2; they were
checked by the suites and by frames of a walking client. The P numbers below were not
all measured as written.

One suite list for every slice: `just test-pre-commit`, plus `just test-pr` when
the GPU is touched. Suite names are given so a failure can be found.

| id | what | done when | command | cost limit | stop when |
|---|---|---|---|---|---|
| FV1 | **Riskiest first.** Two worlds in one client. A flat cross-world door shows a full-size resident capture of the other world, drawn before the display in the same frame, cropped to the opening and clipped at the far mouth. New `FarDoorViews` (new) in `mono.engine/render/src/portal/`, client caller `ClientFarView.cpp` (new); `IsFlatDoorway` accepts a pair with a picture; Hub, Loop and Worlds demos take K11's flat values. | P1: the opening matches the same scene built as one world with a same-world door, mean difference at most 2/255 over 64 eye poses. P2: a picture's camera is the current frame's in 64 of 64 frames. P3: U1 and U2 have numbers | `just test-pr` (`client.wormhole.render`, `engine.render.wormholelens`) | GPU 1.25 times, CPU 1.0 ms | 0.7 scale and half rate both miss the GPU budget: come back to the user |
| FV2 | Server regions: interest by mouth, also with streaming off; ticket, consent, viewer slots, players join first. `mono.server/src/CellInterest.cpp`, `Server.cpp`, `Listener.cpp`, `PortalSession.cpp`. | P4: a visitor of a 12,816 entity world gets only the ball's rows; a wrong, used or missing ticket gets 0 rows; 64 viewers leave 64 player places free; on commit the same connection holds the full set with no second snapshot, or U5's fallback | `just test-pre-commit` (`server.cellinterest`, `server.portalapproach`, `engine.game.portalsession`) | 0.1 ms a publish for 16 mouths | over 0.5 ms with streaming off |
| FV3 | Client regions: `FarRegion` replaces both structs, up to three, opened by the client at 64 studs and closed at 80. This removes the origin bug (K3). Lands after FV2, or every opened door is a whole world in a player's slot. | P5: at doors 0, 100 and 300 studs from the origin the first live picture comes before 20 studs, walking at 16 studs/s, RTT 100 ms. P6: walking to and fro across 64 studs for 60 s opens one region. P7: U3 and U6 have answers | `just test-pre-commit` (`client.portalsession`, `client.portalreadiness`, `server.wormholewalk`) | 20 KB/s, 64 MB a region | a region over 64 MB: hold two |
| FV4 | Region edge: far fog over the last quarter when cut, lifted as cells land after arrival; closed door colour and fade. | P9: in a cut world no row appears or disappears nearer than 96 studs; in the Hub, fog values equal the far world's own | `just test-pr` (`client.wormhole.render`) | 0 extra draws | none |
| FV5 | The eye crosses: `scene::EyeWorld`, stand-in lets cameras back in, eye stops with no copy, ear follows the eye, body drawn on both sides. `mono.engine/physics/src/Wormholes.cpp`, `mono.client/src/Client.cpp`, `mono.client/src/ClientPortal.cpp`. | P8: arm behind the body, arm ahead of it, free camera, stop and turn at w = 0, at 30, 60, 144 and 240 FPS: one display change a crossing, no black frame, worst change at most 4 over its neighbours, eye pose equal within 0.01 studs across adoption, one copy of the body | `just sims-test suites="physics"`, `just test-e2e` (`engine.physics.wormholes`, `client.camera`, `client.sounds`, `engine.render.e2e.wormholetravel`) | no more far draws than FV1 | none |
| FV6 | Recursion: the planner, two levels, closed last door. | P10: WormholeLoop shows world 1 through A then C; walking A, B, C, D, A four times holds two worlds, never opens a third, draws at most four far views a frame | `just test-pr` (`client.wormhole.render`), `just demo-check` | far views 2.5 ms CPU in total | the second level costs over 1.0 ms CPU: default depth 1 |
| FV7 | Bent mouths: cube faces drawn locally from the region at the same-world size (up to 512) and with depth, two faces a frame. | P11: a bent cross-world door matches the same-world one, mean difference at most 4/255, for an eye that moves 1 stud | `just test-pr` (`engine.render.wormholegpu`) | 2 faces a frame | over FV1's GPU budget: one face a frame |
| FV8 | 64 viewers and faults: lookers added to `loadtest`, far server restart, 0, 1 and 5% loss, retargeted mouth. Then D6, three rounds against the budgets, and this file pruned to what is true. | P12: 64 players at one door and 64 on the far server: U4 within 1.0 ms a tick, 0 players refused for slots, 0 stalls over 33 ms. P13: every row of the Failure table has a test | `just test-pre-commit` (`tools.loadtest.travel`, `server.wormholewalk`), `just check-server-is-headless` | 1.2 MB/s out | over 2.0 ms a tick: hold two regions a client |

Visible slices. Actors: a walking player, a watcher, a free camera. Settings:
`client.far-regions` (new) 0 to 3, default 3, 0 closes every cross-world door;
`client.far-depth` (new) 0 to 4, default 2, 0 closes them too;
`server.max-viewers` (new) 0 to 1,024, default 64, 0 refuses all views;
`server.view-range` (new) 32 to 512, default 128. Values outside are clamped
with one log line. The walk: `server --game WormholeLoop.luau --remote-world
loop.one --remote-world loop.two`, connect, stand by A, look at C through it, go
round four times, then again with the camera zoomed to its longest arm.

## Not doing

- Physics, bullets, picking or prompts through the door before the body crosses.
- Sound heard through a cross-world door.
- Scaled cross-world doors; the pair's scale stays 1.
- A camera that roams beyond the ball.
- Sharing encoded packets between viewers. Reopen if publishing is over half of
  the server budget in FV8.

## Tried and rejected

| idea | number | why | reopen when |
|---|---|---|---|
| a 128 x 128 square | 64 studs past the door | cuts both demo islands, wastes width | never; the radius does the same job |
| a hard fog wall | 56 pixel objects at the edge | reads as a wall, even in worlds that fit | never |
| only fixing the approach origin | whole world, one player slot for each looker | makes a full far server refuse players | not alone; FV2 comes first |
| sending only a view cone | the ball is about 700 rows | turning the head would show holes for a round trip | a dense world where the ball is over 5,000 rows |
| far images streamed as video | a round trip | no parallax, server GPU | clients too weak to draw two worlds |
