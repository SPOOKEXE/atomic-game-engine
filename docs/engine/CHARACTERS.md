# Characters

How a body walks, looks, animates and belongs to somebody, and which part of the engine decides what. Motion matching,
held feet, faces and retargeting are in [MOTION.md](MOTION.md). Swimming is in [WATER.md](WATER.md#swimming), walls and
planets in [GRAVITY.md](GRAVITY.md), and keys and touch controls in [INPUT_ACTIONS.md](INPUT_ACTIONS.md). What is not
built is in the [characters plan](../system-plans/characters.md).

## Who owns what

**C++ owns mechanism. Luau owns policy.** What a game may want to change (how the camera orbits, how fast a body speeds
up, which state it is in, which clip plays) is a Luau module that the game can read and edit. What must be fast or the
same on all sides (storage, sweeps, prediction, replication, playback, skinning) is in the engine.

| Concern | Engine | Default script |
|---|---|---|
| Who drives | `CharacterIntent`, the lease, possession | `ControlModule` writes the local player's wish |
| Camera | the `Camera` row, its subject, portal crossings | `CameraController` |
| Movement | `physics::MoveCharacter`, prediction | `CharacterController.Motor` |
| State | the `CharacterState` row and its signals | `CharacterController.States` |
| Animation | tracks, fades, markers, masks, sampling | `AnimationGraph`, `CharacterController.Animate` |
| Spawning | the factory, outfits, `LoadCharacter` | a game calls `CharacterService` |
| Fidelity | a tier for each character | the motor and the graph skip optional work |

There is no second, hidden controller. In a world whose `StarterPlayer.CharacterController` is nil, or fails to load,
or returns no `Step`, characters fall and land. They do not walk, jump, turn or change state.

Rules a change must keep:

- The store owns every saved or replicated fact. No Luau module keeps state between ticks outside the rows it is given.
- The root capsule is the only simulated body. Limbs, accessories and bones follow it.
- Characters know no `Player`. An NPC world needs no `Players` at all.
- State says what is true (`Freefall`). How a body moves in that state is the motor's. Which clip shows it is
  `Animate`'s. Animation never writes the state.
- Movement and state commit on the authority's fixed tick. Drawing may skip poses and never changes gameplay.

## Order of one tick

```text
fixed tick (authority)
  checked inputs -> CharacterIntent
  PreSimulation
    character.link            rig links; then seats, ragdolls and gravity
    character-control         the local player's wish -> intent, where the client is the authority
    animation.clip-timelines  clip lengths and markers
    animation.root-motion     -> ctx.RootMotion
    character.tier            how often each body steps
    character.step            Step: Motor, States, commit
    character.animate         Animate for each body that stepped
  Simulation
    physics                   other bodies; the root is kinematic
    advance-animation-tracks  track time, fades, sync groups, markers
  script beat                 state and marker signals fire
  replication

client frame
  input -> BindToRenderStep by priority (Input 100, Camera 200, Character 300) -> RenderStepped
  sample tracks -> IK -> bones -> limbs -> skin
```

Prediction is no system. It runs inside the client's input submission.

## Intent and leases

`CharacterIntent` on the `Humanoid` is the only input a character takes: a direction of length 1 at most, a facing
(zero lets the motor decide) and a jump that stays set until a step uses it. Players, scripts, bots and replays all
write this row.

One driver at a time holds the lease.

```luau
local CharacterService = game:GetService("CharacterService")

local npc = CharacterService:CreateCharacter({ Name = "Guard", Outfit = "Medic", CFrame = CFrame.new(0, 0, 0) })
local token = CharacterService:AcquireDriver(npc, "Bot")
if token then
	CharacterService:SetIntent(npc, token, Vector3.new(1, 0, 0), false)
end
```

- `AcquireDriver` takes `"Script"`, `"Bot"` or `"Replay"` in the name of the calling script, and returns nil while
  anybody else drives, another script's bot too. The script that holds the lease may ask again: it gets a new token and
  the old one goes stale. A script that is destroyed holds nothing.
- `UpdateCadenceService` steers in the name of the character itself, so it waits for a script's bot and a script's bot
  for it.
- `SetIntent` returns false for a stale token. `ReleaseDriver` makes the intent neutral and gives the lease back.
- `Humanoid:Move` and `Humanoid.Jump` on the server take a script lease by themselves when nobody drives.
  All scripts share that one. `Move` does nothing while another script holds a lease of its own. `Jump` is a property
  write, which does not know its script, and goes through.
- Only possession grants a `Player` lease.
- A player's intent goes neutral 0.25 s after the last input, so a lost connection walks nobody off a ledge. Intent of
  scripts, bots and replays stands until it is written again.
- The row is in snapshots and never on the wire. A client sends `game::MoveInput`.

## Possession

`PlayerCharacters` on a `Player` holds up to 8 bodies, the active one, and a revision. `SetActiveCharacter` takes the
lease from the old body, moves the revision, gives the lease on the new one and fires `CharacterRemoving` and
`CharacterAdded`, all in one change. The old body lives on and may take a bot. A body is in one roster at most. Taking
out the active body picks no other. `CharacterRosterChanged` tells of the roster, and assigning `Player.Character` adds
and possesses.

Every move message carries the revision. The server refuses one that is not the sender's present possession, so a key
pressed for the old body never moves the new one. A body named by a client is never believed.

`scene::UpdateRespawns` brings back only a player's active body, after `Player.RespawnTime`, while
`Players.CharacterAutoLoads` is set. NPCs come back when a script says so.

## Spawning and outfits

`scene::MakeCharacter` builds every body and knows no player. `CharacterService:CreateCharacter`,
`Player:LoadCharacter` and tests call it.

```text
Character [Model]
|-- HumanoidRootPart    invisible capsule, radius 1 m, height 5 m
|   `-- Root > Torso > Head, LeftShoulder, RightShoulder, LeftHip, RightHip    [Bones]
|-- Head, Torso, Left Arm, Right Arm, Left Leg, Right Leg    parts that follow a bone
|-- Humanoid
|   `-- Animator
`-- copies of StarterCharacterScripts, accessories
```

- `Player:LoadCharacter` replaces the possessed body, takes the outfit of `StarterPlayer.CharacterOutfit`, copies
  `StarterCharacterScripts` into the model before `CharacterAdded` fires, and fills the `Backpack` from `StarterGear`.
- An outfit is four colours and at most one accessory. The eight are compiled in, and `GetOutfits()` names them.
- An `Accessory` is a model with a `Handle`. An `Attachment` of the handle meets the one of the same name on the root
  or a limb. None or several is a refusal.
- `CharacterLimbFrame` is the one reading of a limb: `Rest * Transform` up the bones, times the offset. Limbs, held
  tools and accessories all use it. A new reader must too, or they part by rounding.

## The sweep

`ctx:Move(velocity)` calls `physics::MoveCharacter`. It reads the store and writes nothing, so the server, a predicting
client and a test get the same answer. It never decides how fast to go.

It pushes the capsule out of what it starts in, carries it along with the ground it stands on, sweeps, and stops a skin
(a tenth of the radius) before a hit. It tries a step up of `StepHeight`, slides on at most 5 times, and snaps down to
walkable ground within `GroundSnapDistance` unless it rises. It reports at most 8 hits.

- Ground steeper than `MaxSlopeAngle` is a wall going up and a slide coming down. Between steep faces with no steep way
  down, as in a ditch, the body counts as grounded, so it can walk out.
- In the air the level push into a steep face goes first, so a face too steep to climb never lifts a body.
- Rising never snaps, or a jump would not leave the ground.
- Only the first `ctx:Move` of a step rides the ground it stands on.
- `HipHeight` lifts the body over the ground. The sweep takes the gap under it along, so a low wall still stops it.
- Loose bodies that were hit get a push of at most 4 m/s, once in a step, on the authority only.
- Two bodies that walk into each other in one tick are settled in step order.
- `BasePart:ApplyImpulse` on a standing root goes to `Humanoid.ExternalVelocity`, which fades to a tenth in a second.
  In the air it goes to the velocity.
- `PlatformStand` makes the root an ordinary loose body. No `Step` runs, and the client predicts it with the solver's
  own step.

## States

`CharacterState` holds the name, the one before, the seconds in it and a revision. Names are text, and a game may add
its own. `States.List` is read from the top and the first match wins:

`Dead`, `Physics`, a request, `Climbing`, `Jumping`, `Swimming`, `Freefall`, `Landed`, `Running`, `Idle`.

`Seated`, `Ragdoll` and `PlatformStanding` come from what holds the body (`CharacterHold`), and no `Step` runs then. An
entry may have a `Residence` (seconds it is held) and a `Cooldown`. `ChangeState` and `SetStateEnabled` write requests
and flags that `States` reads. They do not set the state.

## The player scripts

```text
StarterPlayer
|-- StarterPlayerScripts
|   |-- PlayerScriptsLoader
|   `-- PlayerModule
|       |-- CameraController
|       |-- ControlModule
|       |-- CharacterController > Motor, States, Animate
|       |-- AnimationGraph
|       `-- Animations
`-- StarterCharacterScripts    empty
```

The sources are in `mono.engine/script/defaults` and are part of the binary. `script::InstallDefaultPlayerScripts` puts
them as ordinary instances into every world a host makes or loads. A place that has a `PlayerModule` keeps its own, so
an engine update never changes a saved copy. Each module's head says what it reads and how to change it.

| You want | Do |
|---|---|
| Other speeds, jumps, turning | Edit the numbers or `Step` of `Motor`. Server and client both run the edited copy. |
| Another state or order | Edit `States.List`. |
| Another controller | Point `StarterPlayer.CharacterController` at a module that returns `{ Step, Animate }`. |
| Other clips or graph | `Animate.SetClip(name, animation)`, `Animate.SetGraph(module)` on the server. |
| Your own camera | `Camera.CameraType = Enum.CameraType.Scriptable`, or `PlayerModule:GetCameras():SetEnabled(false)`. |
| No controls | `PlayerModule:GetControls():Disable()`. |
| One more input source | `ControlModule:AddSource(name, fn)`. `fn` returns a move and whether to jump. |
| None of it | `StarterPlayer.LoadDefaultPlayerScripts = false`. |

`PlayerModule` is a child of the local player's `PlayerScripts`. A client script that needs the body reads
`Player.Character` and `Player.CharacterAdded`.

The engine watches the source of the controller and of every module beside it, and binds again on the tick one changes.
An error in `Step` leaves that body as it was for the tick and is logged once for each binding.

In a JavaScript world the same Luau modules run in a second runtime beside the JavaScript one. A controller has to be
Luau.

**Camera.** `CameraController` follows the drawn root (`GetRenderCFrame`), which for a networked player is the
predicted one. It stays in front of walls, looks through characters, parts tagged `IgnorePoppercam` and nearly clear
parts, and sends its arm through wormholes. An arm into another world is cast there between ticks
(`client::ServeWormholeFarCasts`), so that answer is one frame old. A new subject takes over the camera's present pose,
so a respawn or a crossing does not jump.

**Controls.** `ControlModule` moves nothing. It turns the `Move` and `Jump` actions into `Player:Move` and
`Humanoid.Jump`, which the engine keeps as the local wish, sends each tick and latches so that a short tap is not lost.
Click-to-move walks straight to the point and finds no way round.

### The rules of `Step`

`ctx` is one table, filled again for each body, and read only. `ctx:Move`, `ctx:SetState` and `ctx:Face` stage, and the
engine commits pose, velocity, ground, state and facing together when `Step` returns. The head of `CharacterController`
lists all its fields.

**`Step` must be a pure function of `ctx`.** A client runs it many times for one input. So it writes no instances,
keeps nothing between calls, reads no clock and no unseeded random number, and never yields. Side effects go to
`Animate`, to `StateChanged`, or to a server script. `CharacterControllerBinding::CheckPurity` runs each step twice and
reports a difference. It is off by default.

To `Step`, +Y is always the body's own up. For a ray in the world use `ctx.CFrame.Position` and `ctx.Upright`.

## Prediction

The client runs the same `Step` on a copy of its own body, against its own colliders. When the server answers, the copy
goes back to the server's rows and the inputs not yet answered are run again. With more than 32 of them it snaps.
Nothing is run again when the answer is what the copy already was and no collider near it changed. The drawn root adds
a correction that fades. Other bodies are interpolated.

A seated or limp body goes where the server says.

**Animation is predicted too.** After the newest predicted step, never for a repeated one, the client runs `Animate`.
`LoadAnimation` on a replica makes tracks that are the client's own. They have their own clock and markers, and hide
the server's tracks of the same clips. So a walk starts on the tick of the key. A correction writes no track. It
changes the state, and the graph fades as usual, so a footstep sounds once.

The server's graph and clips reach clients as data in `ReplicatedStorage.AnimateGraph`. Hence:

- Give `SetGraph` a `ModuleScript` in `ReplicatedStorage`. A table made in code cannot cross, and the client then
  predicts its own graph.
- An `Animation` in `ServerStorage` arrives as nil.
- `SetGraph` and `SetClip` on a client change only that client.

## Tracks

An `Animator` names a rig. Each `LoadAnimation` makes a new `AnimationTrack`, so make it once and keep it. Doors and
props can animate too, with no character.

- **Priority**: `Core`, `Idle`, `Movement`, `Action`, `Override`. Inside one, weights are made to sum to one. A higher
  one covers a lower one bone by bone, by its weight.
- **Fades** start from the present weight. Asking again for the weight a fade already goes to does not restart it.
- **Markers** fire from the server's clock, also without a screen, once for each crossing and loop. A seek is silent. A
  track of weight zero still fires.
- **Masks** are bone names. An unknown name raises.
- **Additive** tracks add their change from the clip's first keyframe.
- **Sync groups**: the heaviest track leads and the others take its phase, so walk and run blend with the feet
  together.
- **Root motion** takes the level travel and turn of joint 0 to the body, as `ctx.RootMotion`, and out of the pose, so
  nothing counts twice. It is off on the default body.

A server samples no poses, so its bones stay at rest.

## Animation graphs

`PlayerModule.AnimationGraph` turns parameters into track weights and speeds. It plays nothing itself. `Compile` checks
a graph once and all bodies share the plan. `New` makes a body's tracks. `Update` sends only what changed, so a steady
walker costs no calls. Nodes are `Clip`, `BlendSpace1D`, `BlendSpace2D`, `Select`, `StateMachine`, `Layer`, `Slot`,
`Empty` and `Output`. The module's head is the reference.

The default graph has a locomotion layer, an upper body slot `Action` and a whole body slot `FullBody`:

```luau
Animate.PlayAction(character, "Reload")                      -- over the walk
Animate.PlayAction(character, "Stun", { Slot = "FullBody" }) -- hides the walk and its markers
```

The blend by direction needs a clip in each direction on the outer ring. Without one, the directions beside it leak
into a strafe at full speed.

`PlayerModule.Animations` makes the default clips in code, once for a world, in `ReplicatedStorage.DefaultAnimations`.

## Tiers

`character.tier` decides how often a body steps, by the distance to the nearest viewer: a possessed body, or the camera
where the world has a local player.

| Tier | From | `Step` | `Animate` | Poses drawn |
|---|---|---|---|---|
| `Full` | near | every tick | every tick | every frame |
| `Reduced` | 25 m | every 2nd | every 2nd | every 2nd tick |
| `Coarse` | 50 m | every 4th | every 4th, base layer only | every 4th tick |
| `Dormant` | 100 m | none, it only falls, every 8th | none | every 8th tick |

- `ctx.DeltaTime` covers the ticks since the last step, 8 at most, so a far body covers the same ground.
- A tier changes only 3 m past its border. `SetFidelitySettings` sets the distances.
- Always `Full`: possessed, `SetImportant`, 2 s after damage or after `Dead` or `Physics`, after `Promote`, and in a
  world with no viewer. Prediction too.
- Track time, fades and markers run every tick in every tier, so hit windows do not depend on the distance.
- Damage and death are written when they happen and wait for no tier.
- A replica has no tier rows. It takes the distance from its own camera to choose which poses to draw.
- An authored `UpdateCadence` goes before the tier's.

Studio shows tiers in View > Character Tiers and in the Simulation section of a selected `Humanoid`. `GetStatistics()`
has the counts.

## What it costs

300 walkers, one viewer, headless, `release-tests`, 2026-12-18, on a shared machine (`just preset=release-tests
crowd-tick-cost`):

| Tiers | Whole tick | `character.step` | `character.animate` |
|---|---|---|---|
| off | 4.9 to 5.3 ms | 1.7 to 1.8 ms | 1.8 to 2.0 ms |
| on | 2.7 to 3.0 ms | 0.8 ms | 0.7 to 0.9 ms |

Two shortcuts in `MoveCharacter` carry much of that and have to stay exact: no ledge probe on a contact that looks
straight up, and a closed answer for a sphere that drops on a level box. A test holds the second against the long way.

## Tried and refused

- **Prediction as an overlay on the server's tracks.** It needs a second writer, clock and source of markers, and
  breaks when those tracks have not arrived. Local rows keep one path.
- **Each bone's world frame once, from the root down.** Faster, but the products round differently, and limbs would
  part from `CharacterLimbFrame`.
- **A separating-plane test before the sweep.** 0.5 % fewer instructions. The move's box already leaves those shapes
  out.

## Tests

`engine.scene.characters`, `engine.physics.movecharacter`, `engine.scripthost.characterservice`,
`engine.scripthost.animationgraph`, `engine.game.charactercontroller`, `engine.game.playermodule`,
`engine.game.animate`, `client.replicated`. The demo is `CrowdStress`.
