---
name: atomic-characters-animation
description: Characters and animation in the Atomic engine - Humanoid, CharacterService, tools, rigs, skinned meshes, clips, motion matching, IK, ragdolls, faces, NPC cadence and crowds. Use when building, animating, steering or debugging characters or NPCs.
---

# Characters and animation

A character is a `Model` with an invisible root, six R6 limbs, a `Humanoid` and an `Animator`. It
moves on the authority's fixed tick. Poses are drawn on the client only.

## Characters

| You want | Use | Facts |
|---|---|---|
| Spawn a character or NPC | `CharacterService:CreateCharacter({Name, CFrame, Outfit, Parent})` | Server only. Unknown option raises. `GetOutfits()`: Default, Explorer, Engineer, Medic, Ranger, Courier, Pilot, Gardener. |
| Walk, jump, stats | `Humanoid`: `Move`, `Jump`, `WalkSpeed`, `SwimSpeed`, `CanSwim`, `JumpPower`, `Health`, `HipHeight`, `StepHeight`, `MaxSlopeAngle`, `GroundSnapDistance`, `AutoRotate` | `Grounded`, `GroundNormal`, `RootPart` to read. `Died` fires on death. |
| States | `GetState`, `ChangeState`, `SetStateEnabled`, `StateChanged`, `Jumping`, `FreeFalling`, `Running`, `PlatformStand` | State names are strings: Idle, Running, Jumping, Freefall, Landed, Climbing, Swimming, Seated, PlatformStanding, Ragdoll, Dead. `Enum.HumanoidStateType` also lists Flying; no built-in walk rule enters it. |
| Steer from code | `CharacterService:AcquireDriver(model, "Script"\|"Bot"\|"Replay")`, `SetIntent(model, token, move, jump, facing?)`, `ReleaseDriver`, `GetDriver` | One lease per character, held by the script that asked: another script gets nil. `SetIntent` returns false for a stale token. Repeat it each tick. `Humanoid:Move` takes a script lease by itself. |
| One player, several bodies | `Player:AddCharacter`, `SetActiveCharacter`, `GetCharacters`, `RemoveCharacter` | At most 8 in a roster. |
| Held items | `Tool` with a child part named `Handle`; `Grip`, `Enabled`, `Activated`, `Activate()` | Parent to the character to equip, to `Player.Backpack` to stow. Server only. `ManualActivationOnly` ignores clicks. |
| Worn items | `Accessory` with `Handle`, then `Humanoid:AddAccessory` | An `Attachment` on the Handle and one of the same name on the root or a limb. Returns false when none or several match. |
| Climb, use, take cover | `AffordanceService`; part `AffordanceId`, `AffordanceKind`, `AffordanceEnabled` | `GetNearestInteractable`, `Interact` (fires the part's `Interacted`), `GetClimbing`, `FindAffordance`. |

## Animation

| You want | Use | Facts |
|---|---|---|
| Play a clip | `Animator:LoadAnimation(animation)`, `AnimationTrack:Play(fade, weight, speed)`, `Stop`, `AdjustWeight`, `AdjustSpeed` | Each load makes a new track: keep it. `Priority`, `Looped`, `TimePosition`, `Length`. `Animation.AnimationId` or `AnimationBuffer`, plus `RigId`. |
| Part of the body | `SetMask(boneNames, includeDescendants)`, `GetMask` | An unknown bone name raises. |
| Layers and blending | `BlendMode` (additive is the change from the first keyframe), `SyncGroup`, `Inertial` | Same `SyncGroup` shares one phase. `Inertial` fades carry pose and speed with no crossfade. |
| Events in a clip | `AnimationBuffer:SetMarkers({{Name, Time}})`, `GetMarkerReachedSignal(name)`; `DidLoop`, `Stopped` | Markers fire from the authority clock, headless too. A seek is silent. |
| A clip from code | `AnimationBuffer:BakeAnimation(duration, buffer)`, `SetAnimationData` | 36 byte records (`KeyframeBytes`): u16 joint, u16 0, f32 time, position xyz, quaternion xyzw. Returns false when refused. |
| Smaller clips | `AnimationBuffer:CompressClip(rig?, error?)` | Error in metres, default 0.01. |
| Travel from the clip | `Animator.RootMotion`, `RootMotionWeight`, track `InPlace` | Root motion reads joint 0. |
| Blend graph | `PlayerModule.AnimationGraph`, default `Animate` (`PlayAction`, `SetClip`, `SetGraph`) | Clips, blend spaces, state machines, layers and slots. See CHARACTERS.md under Read next. |
| Pick clips by movement | `MotionDatabase:BuildLocomotion(rig?)` or `BuildFromClips(rig, options)`, `Animator:LoadMotionMatcher` gives a `MotionMatcher` | `DesiredVelocity`, `DesiredFacing`, `FollowCharacter`, `SearchInterval`, `TransitionTime`, `GetMatchInfo`. No captured motion ships: 73 coded clips for an 18 joint rig (`GetLocomotionRig`). |
| Planted feet | `FootLockController` under the rig | `LockFeet`, `ReleaseDistance`, `StrideWarp`. Needs `LeftFootContact` and `RightFootContact` curves. |
| Another skeleton | `RetargetProfile:MatchRigs`, `SetBone`, `RetargetClip` | Knows R15, R6, Mixamo, Unreal and Blender names. One bone to one bone. |

## Rigs, IK and secondary motion

| You want | Use | Facts |
|---|---|---|
| A skinned body | `SkinnedMeshPart` (`RigId`, `JointCount`), `Bone` tree, `SetBones(bones)` | List every `Bone` once, parents first. `RestCFrame`, `InverseBindCFrame`, `Transform`, `TransformedWorldCFrame`. |
| A mesh from code | `EditableMesh:SetVertexSkin`, `SetGeometryFromBuffer` | 4 influences, palette below 256. |
| Named points on a skeleton | `RigKeypoint` (`KeypointId`, `Joint`, `CFrame`) | For data export of a rig's pose, not for gameplay. |
| Reach for a target | `IKHierarchyBoneController` (`RootBone`, `ChainLength`) or `IKCustomBoneController` (`SetChain`, `AddBone`) | `Solver` is `Enum.IKSolver` TwoBone (exactly 3 bones), Fabrik or Ccd. `Target`, `Pole`, `Weight`, `AutoTick` or `Solve()`, `GetTargetError`. |
| Hair, tails, antennae | `SpringBoneController` (`RootBone`, `Stiffness`, `Damping`, `Gravity`, `AngleLimit`, `Radius`) | Steps at 60 Hz. `ColliderGroup` names `DeformCollider` shapes. |
| Fall limp | `RagdollController` under the character; `Active = true` | `Limp`, `Blocked`, `AutoRecover`, `MinimumTime` s, `RestSpeed` m/s, `Mass` kg. |
| Ragdoll another rig | `RagdollLimb` children (`Bone`, `ParentBone`, `Size`, `Shape`, `LowerAngles`, `UpperAngles`, `MassShare`, `Group`) | None given means the R6 limbs. At most 32. Degrees. |
| Face and talk | `FaceController` (`Expression`, `Viseme`, `BlinkRate`, `SayLine`, `SetPose`) | Moves ARKit named morph targets. You time the visemes: no audio analysis. |
| Morph targets | `SetMorphWeight`, `GetMorphTargets`, `EditableMesh:SetMorphTarget` | 256 per mesh. glTF targets import. |

## NPCs and crowds

| You want | Use | Facts |
|---|---|---|
| Cheaper far characters | `CharacterService:SetFidelitySettings` | Defaults in metres: Reduced past 25 (every 2nd tick), Coarse 50 (every 4th, base layer only), Dormant 100 (no script step). `Hysteresis` 3. |
| Keep one at full rate | `SetImportant(model)`, `Promote(model, seconds)` | `GetFidelity` gives tier and reason, `GetStatistics` counts per tier. `Humanoid.SimulationTier` reads it. |
| Thinking on a slower clock | `UpdateCadenceService`: `Configure`, `BeginUpdate`, `CommitPerception`, `CommitBehaviour`, `Cover`, `CombatReady` | Domains are "perception" and "behaviour". You do the raycast and the steering; it decides when they are due and stores the answer. |
| Skip poses when far | `Animator.EvaluationThrottled` | Ignored while `RootMotion` is on. Track time and markers keep running. |

## Rules that catch mistakes

- Gameplay changes (spawn, equip, state, driver) belong to the server. A client may load its own
  tracks, which nobody else sees.
- The motion matcher searches on the authority. A predicted character sees the clip change a round
  trip later.
- A walk at full speed in one tick makes matched feet slide. Steer the matcher and feed
  `GetMatchInfo().Velocity / WalkSpeed` into `SetIntent`.
- A skinned body drawn moved on `Heartbeat` is interpolated between ticks. Poses written in
  `RenderStepped` are drawn as written. A camera on a body uses `GetRenderCFrame`.
- A server plays no poses, so bone transforms there stay at rest unless a script solves them.

## Examples

- [Walker.luau](examples/Walker.luau): spawn, driver lease, states and fidelity.
- [Clip.luau](examples/Clip.luau): a baked wave with a mask and a marker.
- [Matcher.luau](examples/Matcher.luau): motion matching and foot lock on a bone rig.
- [HoldAndFall.luau](examples/HoldAndFall.luau): tool, hat and ragdoll.
- [Reach.luau](examples/Reach.luau): a two bone IK solve.

## Read next

- [MOTION.md](../../docs/engine/MOTION.md): matching, foot lock, retargeting, faces, spring bones.
- [SKINNED_EDITABLE_MESH.md](../../docs/engine/SKINNED_EDITABLE_MESH.md): skinned meshes from buffers.
- [CHARACTERS.md](../../docs/engine/CHARACTERS.md): leases, possession, the sweep, prediction, the player
  scripts and how to replace them, tracks, `AnimationGraph` and tiers.
- Demos: `MotionMatching` (matcher, feet, ponytail, face), `CrowdStress` (many bots and fidelity),
  `SkinBench` (skin deformation), `Tuft` (a film of a creature made in scripts), `Concert` (a band that plays, a crowd moved by its shader), `TownCadence`,
  `SoftBodies` (IK and spring bones), `DrivingRange` (ragdolls).
- `atomic-input-devices` for player controls, `atomic-physics` for bodies and soft bodies.
