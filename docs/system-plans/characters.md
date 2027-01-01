# Characters: what is left

**Status: the base is built (v0.26 to v0.28). Open: actions on the intent, outfits, masks and baking, tracked poses,
node authoring. No version set beyond the roadmap line.** Checked against `8ef3b6cb4` on 2027-01-02.

How characters work today is in [CHARACTERS.md](../engine/CHARACTERS.md). Motion matching, retargeting, faces and held
feet are in [MOTION.md](../engine/MOTION.md). Navigation and behaviour are in [their own
plan](navigation-ai-system.md). Ragdolls and seats are in the [physics plan](../engine/PHYSICS.md#vehicles-ragdolls-breaking).
Forgiving jumps, hit pauses and local time are in [game feel](camera-and-feel.md) and [card simulation](card-simulation.md).

## Rules the open parts must keep

1. C++ holds mechanism, Luau holds policy. No C++ movement, state or clip choice, and no hidden fallback controller.
2. The store owns every saved or replicated fact. Nothing keeps state between ticks outside rows.
3. The root capsule is the only simulated body of a default character. Limbs, clothes, bones and tracking never become
   physics authorities.
4. One playback path: `Animator` and `AnimationTrack` rows. No second clip player.
5. Animation reads the committed state. It may only ask for a state for the next tick.
6. Characters know no `Player`. `Players` uses characters, never the other way.
7. Names cross files and the wire as text, never as numbers of one process.

## Weak code seen while checking

- **Two bots can hold one body without noticing.** `CharacterService:AcquireDriver` always passes a null holder
  (`mono.engine/script/src/CharacterMethods.cpp:243`), and a lease is open to the same kind and holder (`LeaseOpen` in
  `mono.engine/scene/src/characters/IntentLease.hpp`). So a second script that asks for `"Bot"` takes the body from the
  first, whose token goes stale. `CommitNpcBehaviour` goes further: it finds any bot lease with a null holder and
  writes with its generation (`mono.engine/script/src/UpdateCadenceService.cpp:375`), so it and a script's bot both
  write and the last one wins. The lease promises one driver. Give each holder an identity (the script, the service,
  the `BotController`) before the navigation plan adds a third kind of bot.
- **NPCs with one name pose on the same tick.** `CharacterPoseCadence` phases by the model's name
  (`mono.engine/scene/src/characters/Fidelity.cpp:257`), and every `CreateCharacter` without a `Name` is called
  `Character`. A far crowd of them is then sampled all at once every 2nd, 4th or 8th tick, and not spread over the
  ticks. The step already phases by entity id. Read in code, not measured.

## Intent actions

Movement, facing and jump are the only things a driver can ask for. Wanted: a bounded list of **named action requests**
on `CharacterIntent`.

- A request holds an id, a name, the source tick, the driver's token and the lease generation.
- The character side answers `Accepted`, `Refused`, `Running`, `Completed`, `Cancelled` or `Failed`, with a short
  reason.
- An answer for an unknown id or an old lease generation is dropped.
- An optional `Look` direction for aiming, apart from `FacingDirection`.

Links of the navigation plan (open a door, jump a gap) and behaviour plans need this first.

**Shared control.** A mixer that settles several drivers into one intent before the tick. Today a second driver is
refused.

## Outfits and bodies

- `CharacterService:ApplyOutfit` as one change on the authority: check every reference, then change the parts at one
  barrier. Today an outfit is only chosen when the body is made.
- `RegisterOutfitPreset`. The eight presets are compiled in (`mono.engine/scene/src/characters/CharacterOutfits.cpp`).
- Classic shirt, trousers, T-shirt and face textures, body scale, and a list of accessories where a preset has at most
  one.
- A `StarterCharacter` model under `StarterPlayer` that replaces the preset.
- A default character from a glTF file, in the manner of Unreal's mannequin (a roadmap line, no design yet). It needs
  `StarterCharacter`, and the clips of `PlayerModule.Animations` carried over with a `RetargetProfile`.

### Layered clothing

An inner cage, an outer cage, a fixed order of layers, puffiness, and a link to the character's bone palette. The
mapping is made again when the body mesh, clothing mesh, rig, scale or layer order changes. Drawing uses the kept
mapping and the present palette. A bad cage keeps the last good result. First slice: cage deformation with one answer
for one input. Cloth, wind and tearing come later behind the same data and never add bodies to the default character.

## Humanoid against Roblox

- A checked-in list that says for every Roblox `Humanoid` member whether it is here, differs or is missing.
- `Humanoid:LoadAnimation` and `Humanoid.FloorMaterial`. Neither exists.
- Health that grows back. The old page called it a `Humanoid` property; no such property or script exists.

## Player scripts

- A JavaScript controller module. The binding runs Luau only
  (`mono.engine/scriptluau/src/LuauCharacterController.cpp:12`), so a JavaScript world swaps in a Luau module.
- Studio: "Reset PlayerModule to engine default". Engine updates never overwrite a saved copy, so today an old place
  keeps its old module for good.
- Tests for a controller that fails to load, for one with no `Step`, and for `CheckPurity`. No test turns that check
  on.
- A camera arm that leaves through a wormhole into a world of **another process** is not pulled in, because nobody
  answers the cast there. The remote producer would have to answer casts as it answers cameras.

## Simulation tiers

- A budget of tiers for each world, a budget of promotions for each tick, and waking on contact. Tiers go by distance
  alone.
- A release profile with step time by tier, `ctx:Move` calls and slides, inputs replayed for each correction, refused
  intents and allocations for each tick.

## Animation

- Named masks on the rig. A mask is a list of bone names on each track.
- An additive track measured from another time or another clip. Today it is always the clip's first keyframe.
- Curves and single channels written from a script. Curves arrive only with a clip's bytes.
- The clip's own rig kept inside the clip.
- An `Idle2` variant, a pose for holding a tool, and an `Emote` slot in the default graph.
- The states of a graph's machines shown in Studio. `AnimationGraph.Describe` has them, but only inside the Luau
  runtime.
- Cheaper far characters: throttle by size on the screen, leave out additive layers of little weight, do not upload
  palettes that no view sees, and stop the track clock of `Dormant` bodies. Markers are exact today because the clock
  never stops.
- A release profile: tracks sampled by frame and tier, `Animate` time for each character, updates that changed nothing,
  marker events, skipped samples, palette uploads and allocations.
- **Cost that is left.** In `CrowdStress` (300 bodies, release, 2026-12-18) for each second: about 45 ms in the Luau of
  `Animate`. The modules of `PlayerModule` have neither `--!native` nor `--!optimize 2`, which game scripts can ask for
  since. Try that first. Also `UpdateAccessoryAttachments` still matches every worn accessory again each frame
  (`mono.engine/scene/src/characters/Accessories.cpp:180`).
- A limp body is limp as a whole. A ragdoll of some bones, with animation on the rest, was planned and is not built.

### Procedural animation and baking

Procedural nodes read parameters and write a short-lived pose buffer. A random node needs a seed that is saved. Every
node is bounded and allocates nothing. `AnimationRecorder` bakes: evaluate at a stated rate, take local transforms and
curves, keep markers and the root motion rule, drop keys within stated tolerances, and write a checked
`AnimationBuffer`. Baking is authoring work and may go parallel over bones or ranges with a fixed merge order. Playback
never bakes by itself. [Procedural generation](procedural-generation.md) schedules such a job and owns none of it.

### Tracked character poses

Characters take copied pose targets with a meaning ("left hand"). The [input
plan](vr-and-devices.md#headsets-tracked-sources) owns device samples, and the [VR plan](vr-and-devices.md) owns providers
and calibration. A character never holds a hardware handle and needs no `Player`.

- `TrackingRigProfile`, a versioned asset: points to a `RetargetProfile` and states for each slot its channels, target
  chain, limits, priority, and the times to let go and come back. A missing optional bone turns its entry off. A
  missing needed bone refuses the profile and keeps the last good one.
- `TrackingBinding`, owned by the character: profile, target stream, on or off, weight, and which slots are there.
- A target has slot name, tick, sequence, origin generation and profile revision. Position and turn are valid each by
  itself. Nothing makes up a missing confidence or turn.
- The solve starts from the blended pose: direct turns first, then bounded two-bone IK with pole, limits and a way out
  of singular poses, then limbs and skin. Of several sources one is chosen by a stated rule. They are never averaged.
- Loss fades only what it touched, after a moment of grace. Recentring, a new source or a new rig makes old targets
  void.
- Tracking never moves the capsule. Hands that decide gameplay need a solve on the authority's tick, through the driver
  lease.
- The network carries bounded targets, never the hardware's identity or calibration.

A virtual hand made in Luau ([input plan](../engine/VIRTUAL_DEVICES.md)) uses the same path, so
tests need no headset.

## Graphs drawn in Studio

One editor for two documents, both drawn with `ang` and `angview`.

- **Animation graphs** compile to the same Luau tables that `AnimationGraph` takes.
- **State graphs** (`CharacterStateBlueprint`): named states, exclusive and parallel regions, ordered transitions with
  priority, residence, cooldown and guards over committed facts. They compile to a bounded table that `States` reads.

Rules for both: Studio saves a document that knows no device, and the engine links no `angview` and no ImGui. Node
types are fixed strings, ports are typed, counts are bounded. Compiling happens on an edit, never in a tick, and
results are kept by content, clip, rig and mask revision. An unknown node stays in the document and fails by name.
Where nodes lie never changes the hash. A loop inside one tick is refused. A loop of states over several ticks is fine.
Motion matchers, faces and cloth may add nodes later, and none replaces the track path.

## Tried and refused

- A separating-plane test before the level sweep and the push-out search: 0.5 % fewer instructions.
- Each bone's world frame once from the root down: cuts the limb pass, but rounds differently from
  `CharacterLimbFrame`.
- Predicted animation as an overlay keyed by the authority's tracks: needs a second writer, clock and marker source,
  and breaks when those tracks have not arrived.
