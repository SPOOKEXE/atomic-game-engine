# Wormholes plan

**Status: wormholes, the far view and the hand-over between worlds are built. Open: who may look into a world (D2), bent
mouths between worlds (FV7), 64 viewers and faults (FV8), the server-made pictures (D6), Studio, and the limits below.
Checked against 8ef3b6cb4 on 2027-01-02.**

How it works now: [wormholes guide](../engine/WORMHOLES.md). The ids K, U, D, P and FV come from the far view plan of
2026-12-22. Tags: [M] measured, [C] read in code, [D] deduced and not run, [U] said by the user, [G] a guess.

## Decisions

| # | question | answer |
|---|---|---|
| D2 | who may look into a world | proposed: only through a door that the far world has itself, with a ticket its server issued. Not answered yet. Today anyone who can dial the address is sent what stands near its doors |
| D4 | doors seen through doors | answered [U]: as deep as it looks, each inner door showing its last picture. Built |
| D5 | 3D clicks while the camera is in the other world | ignored; ScreenGui and movement keep working. Needs a remote-pick protocol and authority rules to change |
| D6 | the server-made cube images (`--presentation-program`) | proposed: delete in FV8 if nobody ships with them. Until FV7 they are the only thing that fills a bent mouth between servers |

Real uses [U]: a hub with several doors; two worlds joined by A, B, C, D and walked four times round
(`WormholeLoop`); a third-person camera whose arm is still in world 1 when the body is in world 2.

## Budgets still to be proved

| budget | limit | scene, machine | state |
|---|---|---|---|
| far draw, GPU | at most 1.25 times the far world drawn as the main view at the same pixels | door fills 1920x1080, RTX 4090, `release` | no number found (U1) |
| far draw, CPU | 1.0 ms a far world, 2.5 ms for all far views | WormholeLoop, `release` | no number found (U2) |
| first live picture | before the body is 20 studs from the door | walking at 16 studs/s, 100 ms RTT | no number found |
| steady data | 20 KB/s a far world | about 700 entities, 30 ticks/s | no number found |
| server, 64 viewers | 1.0 ms a tick over the same 64 players without viewers | far server, 30 ticks/s | not measured (U4) |
| eye crossing between worlds | worst frame change over its neighbours at most 4, no black frame | 30, 60, 144, 240 FPS | measured for mouths in one world only |

## Unknown

| # | question | matters because | probe | settles |
|---|---|---|---|---|
| U1 | Is a second world drawn at full size in the same frame inside the GPU budget? | the whole design rests on it | door filling 1920x1080, GPU timings on | over 1.25 times: far view at 0.7 scale; still over: half rate with the image reused |
| U2 | What does collecting a second world cost the render thread each frame? | three copies multiply it | spans at 26, 450 and 12,816 entities | over 1.0 ms at 450: keep rows of unchanged ticks |
| U3 | What does one copy cost the client in memory? | three are held | process and device bytes before and after opening | over 64 MB beside shared assets: hold two |
| U4 | What do 64 viewers cost a far server at once? Two joins a tick means at least 32 ticks, 1.07 s. A 10,000 entity join took about 113 ms [M]; 450 may take about 5 ms [G, linear] | a stalled tick hurts players | FV8, 64 viewers through one door | over budget: one viewer join a tick, players first |
| U6 | Do a far world's LocalScripts run in a copy that is only looked at? | a room only looked at must not run code | a test with a counting LocalScript | if they do: stop the heartbeat until adoption, as `RetainPortalObservation` does |

## Slices

| id | what | done when | cost limit | stop when |
|---|---|---|---|---|
| FV2 rest | Ticket and consent, see below. Viewer slots and the bounded ball are built | a wrong, used or missing ticket gets 0 rows; 64 viewers leave 64 player places free | 0.1 ms a publish for 16 mouths | over 0.5 ms with streaming off |
| FV7 | Bent mouths: cube faces drawn on this machine from the copy, at the same-world size (up to 512) and with depth, two faces a frame | P11: a bent door between worlds matches the same-world one, mean difference at most 4/255, for an eye that moves 1 stud | 2 faces a frame | over U1's budget: one face a frame |
| FV8 | 64 viewers and faults: lookers added to `loadtest`, far server restart, 0, 1 and 5% loss, retargeted mouth. Then D6 | P12: 64 players at one door and 64 on the far server: U4 within 1.0 ms a tick, 0 players refused for slots, 0 stalls over 33 ms. P13: every row of Failure has a test | 1.2 MB/s out | over 2.0 ms a tick: hold two copies a client |
| FV9 | Studio draws other worlds through doors. `DoorwayPictures` has no caller in `mono.studio` [C] | a flat door to another open world shows it in the editor and in Play | as the client | none |

FV7 needs no new wire work: `Client::PortalCopies` has the far world already. Today a bent mouth asks for six faces over
the image mailbox, 32 to 256 texels a side, shared out of half the pixel budget (`AppendWormholeFaceDemands`,
`mono.client/src/Scene.cpp:437`), imported without a parallax depth. Without `--presentation-program` it stays black.
The `WormholeWorlds` demo is the scene: its mouths are 0.25 deep and bend.

### Ticket and consent (FV2 rest)

- Consent is authored: the far world must own a real mouth that names the source world, with its stand-in within 1 stud
  of the asking mouth. No such mouth: refused.
- The far server issues a 64-bit ticket for one mouth. The near server passes it over the player's own authenticated
  connection. It works once, dies after 10 s unused, and dies with the view.
- In a world that admits players, a connection gets no rows until it is a player, holds a ticket or holds a transfer
  lease (it then sees the ball round its arrival mouth). Without one it is dropped after 5 s. The server's own image
  process is exempt while it exists.
- A viewer gets no player-only or owner-only rows, no input, no ownership, and no user messages except the ticket,
  locale and content requests.
- A game may refuse a view, and private or full worlds do by default. The door is closed; it does not say why, beyond a
  log line on both servers.
- A client that opens doors it is not near learns only what those doors' balls hold. Games that hide rooms behind doors
  must refuse views.
- Three copies need 3 x 18.3 = 55 KB/s, near the 64 KB/s join floor, so a client whose link is behind should hold only
  the nearest. Not checked whether it does.

Where: the `Approach` branch in `mono.server/src/Server.cpp:2568` puts any caller into `Viewers` with no check [C].

### Failure, the table FV8 has to test

| event | what should happen |
|---|---|
| slow far server | closed door until live; walking in works, through the transfer |
| refused or no mouth back | closed door; asked again after 10 s |
| far server restarts | the picture holds for 1 s, then closes. An eye inside returns to the near side in one cut; a body inside follows the lost-session path |
| packet loss | last received state, as any replica |
| mouth moved | near side: the same frame. Far side: the ball follows the far mouth |
| mouth retargeted or deleted | that copy closes and a new one opens |
| crossing during a join | the transfer takes the half-joined copy over |

Counters planned for it and not in the tree: bytes and open time of each copy, closed doors with a reason, views
refused, and a span for choosing what viewers are sent. Closed doors are counted already
(`RenderCounter::WormholeClosedDoors`), and `server.viewers.far` says how much is kept from viewers.

## Goes away

| old part | do | when |
|---|---|---|
| `PortalObservation` and its pump (`mono.client/src/ClientPortal.cpp:47` to `:119`) | fold into `PortalCopy`: the room just left is one more copy | with FV7 |
| `HoldDisplayEye` and its one held frame (`ClientPortal.cpp:80`, `:328`) | delete once the eye's world decides the display alone | with FV7 |
| `AdmittedPortalCaptureWorld`, `PORTAL_TRAILING_VIEW` | delete with the local use of the image mailbox | FV7 |
| `--presentation-program` cube images and the capture-tree wire format | delete if D6 agrees | FV8 |

## Limits worth lifting

- **Lamps do not shine through a flat door to another world.** A door that shows a picture takes no cube, so it lights
  nothing (`WormholeNodes.cpp:1204` says so) [C]. Before the far view it gave the far world's glow to the near floor.
  Fix: keep small cubes, 32 texels, one face a frame, drawn here from the copy, for light only.
- **A camera that follows nobody** can be one door away from its world, not two. Not checked again.
- **A marched mouth has a small step where the eye leaves its throat**: the throat draw shows the cube for every ray,
  and the marched draw then sends unbent rays to the scene at once. About 0.003 mean per pixel at 240 FPS against
  neighbours near 0.0001. A sphere eases it (`sceneWeight` in `wormhole.frag` is set for `mode == 1` alone). The same
  fade for marched mouths would remove it.
- **Behind a near object in the far world a cube saw nothing**, so a band beside its outline shows background. Left in
  mouths that bend. A flat door has no cube and no band.
- **One far side a frame gets a fine map of the sun**, that of the nearest mouth that needs one. Further ones are shaded
  by the wide maps, with texels of a metre or more.
- A cube holds no ball that is in no plan, and no doorway (`mono.engine/render/AGENTS.md`).
- Bounced light in what the eye sees inside a round mouth: F10 of [light through things](../engine/LIGHT_THROUGH_THINGS.md).

## Bad code

- **The light of a mouth is read from the wrong picture.** `wormhole-ambient.frag:39` asks for the second lowest mip of
  the cube, an average of the far side. `SurfaceSampler` (`RenderTargets.cpp:1354`) leaves `max_lod` at 0, so every
  level reads as level 0: one texel in the middle of each face. The glow therefore follows whatever small thing stands
  there, and `SDL_GenerateMipmapsForGPUTexture` at `WormholeNodes.cpp:1633` and `:1837` is work that changes no pixel.
  Comments there and in the shader describe the light that was meant. Give this read a sampler with `max_lod` above the
  chain. That changes the picture, so it needs new goldens and a look at the gain.
- **`WormholeLightWorlds` no longer shows what it says.** Its comment promises that the near lamp's glow comes back out
  of the far mouth and lights the far floor. Its doors are flat (0.001 deep), so they show a picture and light nothing
  [D, not run]. Mend it with the light cubes above, or change the demo.

## Not doing

- Physics, bullets, picking or prompts through a door to another world before the body crosses.
- Sound heard through a door to another world.
- Scaled doors between worlds; the pair's scale stays 1.
- A camera that roams beyond the ball of 128 studs.
- Contact between two riders in a throat, by design.
- Sharing encoded packets between viewers. Reopen if publishing is over half of the server budget in FV8.

## Tried or thought through, and refused

| idea | why | reopen when |
|---|---|---|
| a square of 128 x 128 round the far door | reaches 64 studs past it, cuts both demo islands, wastes width | never; the radius does the same job |
| a hard fog wall at the edge | a thing 10 studs tall is 56 pixels there at 1080p | never |
| sending only a view cone | turning the head would show holes for a round trip | a dense world where the ball is over 5,000 rows |
| far images streamed as video | a round trip late, no parallax, a GPU on the server | clients too weak to draw two worlds |
| far rows added to the near world's draw list | one sky, sun and fog for both, and overlapping coordinates | never |
| skipping the cube light for cubes no lens shows | the light reads level 0, see Bad code | once the light reads the mips |
| drawing a ball's cube a face a frame | the sand in a ball jumps, for the lens reads a cube by where a ray meets the world | never |
