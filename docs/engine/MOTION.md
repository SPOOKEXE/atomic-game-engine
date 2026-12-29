# Motion matching, faces and secondary motion

A character can pick its own clips from a library, keep its feet where they
land, talk, and have hair that swings. Each part works alone, beside the tracks,
masks and IK that [animation.md](../system-plans/characters/animation.md)
describes. The demo `MotionMatching` uses all of them.

**The engine ships no captured motion.** The built-in walking is written in
code: 73 clips of an 18-joint humanoid walking, jogging, running, strafing,
turning, starting and stopping, made from footprints and two-bone legs. It
moves like a mannequin. It is there so matching works before a game has clips of
its own, and for captured motion you need to bring your own files.

## A character that picks its clips

```luau
local database = Instance.new("MotionDatabase")
database.Parent = ReplicatedStorage
database:BuildLocomotion(rig)

local animator = Instance.new("Animator")
animator.Rig = rig
animator.Parent = rig
animator:LoadMotionMatcher(database):Play(0)
```

`BuildLocomotion(rig?, error?)` fills the database with the built-in walking,
moved onto `rig` by its bones' names. Without a rig the clips are for the
joints `GetLocomotionRig()` lists. Those joints stand on a floor 2.5 metres under
their root, where a built-in character's root is. The first build on a rig
works through 73 clips. Another build on the same joints with the same error, in
any world of the same process, takes the finished clips.

A `MotionMatcher` is an `AnimationTrack`, so weight, speed, masks and other
tracks beside it work as usual. It plans a path from what the character is asked
to do, looks for the moment in the library that best goes on from the current
pose along that path, and moves the track there. It reads the humanoid's
`MoveDirection` and `WalkSpeed` and the facing the character's intent asks for.
For a rig with no character, turn `FollowCharacter` off and set
`DesiredVelocity` and `DesiredFacing`.

| Property | What it does |
|---|---|
| `SearchInterval` | Seconds between searches. A clip that runs out searches at once. |
| `TransitionTime` | Seconds a change of clip is carried over. |
| `Responsiveness` | Seconds for the planned path to cover half of a change of direction or speed. |
| `ChangeThreshold` | How much cheaper, as a share, another moment must be than carrying on. |

A humanoid is at its full speed in one tick, and no walk starts that fast, so its
planted feet have to let go. To move the body along the path the clips were
chosen for, steer the matcher and let the body follow it:

```luau
matcher.FollowCharacter = false
matcher.DesiredVelocity = direction * humanoid.WalkSpeed
matcher.DesiredFacing = direction
local planned = matcher:GetMatchInfo().Velocity
CharacterService:SetIntent(character, lease, planned / humanoid.WalkSpeed, false)
```

`GetMatchInfo()` returns the clip, its time, the planned velocity, what the last
choice cost and how many frames it compared. Studio shows the same in the Motion section of a
character's properties.

The search runs on the authority. A client that predicts its own character
moves the body at once and sees the clip change a round trip later. A client may
load a matcher of its own on any animator, and nobody else sees it.

### A library of your own

Parent `Animation` instances to a `MotionDatabase` and call
`BuildFromClips(rig, options)`. `options.Looped` names the clips whose end meets their
start. Joint 0 must carry the clip's travel over the ground, since the path ahead
is read from it. Two curves, `LeftFootContact` and `RightFootContact`, say when
each foot is planted. The feet and hips are found by the names in `LeftFoot`,
`RightFoot` and `Hips`.

The other options are weights from 0 to 100: `TrajectoryPositionWeight`,
`TrajectoryDirectionWeight`, `FootPositionWeight`, `FootVelocityWeight`,
`HipVelocityWeight`, `ContactWeight`, and `EndingWeight`, which prefers a loop to
the tail of a clip that ends. `SampleRate` is the frames kept a second.

A database holds up to 4,096 clips and 1,048,576 frames. The same clips give the
same bytes, and the search returns exactly the frame that reading every row
would.

## Changing clips without a crossfade

Set `Inertial` on a track and its fades become inertial: the pose and its speed
at the change are kept and die away over the fade time, so nothing pops and only
the new clip is sampled. Its curves are carried the same way. A matcher always changes clips this way.

## Feet

A `FootLockController` under the rig holds a planted foot on the spot it landed
on and fits the stride to the body's real speed. It reads the two contact curves,
so clips without them are left alone. `ReleaseDistance` is how far a clip may
pull a held foot before it lets go, and a foot that lets go steps to where the
clip has it. `StrideWarp` from 0 to 1 is how much of the stride is fitted.

A foot counts as landed when its curve says so and its ball is within 0.12 metres
of its height in the rest pose, so the rest pose has to stand on the floor.

Over the demo's 18 second course of 134 metres, planted feet slide 13.7 metres on
the floor as the clips pose them and 1.5 metres held. Fitting the stride alone
leaves 13.4: the matcher already picks clips near the body's speed.

## Clips for another skeleton

```luau
local profile = Instance.new("RetargetProfile")
print(profile:MatchRigs(from, to), "bones matched")
profile:SetBone("Neck", "neck_01")
local walk = profile:RetargetClip(animation, parent)
```

`MatchRigs` pairs bones by the names common rigs use: Roblox R15 and R6, Mixamo,
Unreal's mannequin and Blender's `.L` and `.R`. `SetBone` pairs
one by hand, with an optional `CFrame` correction, or unpairs it with `nil`.
`RetargetClip` makes a new `Animation` for the second rig: turns are carried over with
the difference between the two rest poses taken out, and travel is scaled by leg
length. One bone goes to one bone. It adds no twist bones.

## Smaller clips

`AnimationBuffer:CompressClip(rig?, error?)` packs a clip so that no joint, in the
rig's own space, is more than `error` metres from where it was. It returns the
worst distance it measured. A bound no packing can keep is refused. Any moment
is read without unpacking the rest. The default is 0.01 metres, and
`BuildLocomotion` uses 0.005.

## Morph targets and faces

A mesh asset carries up to 256 named morph targets, and a glTF file's targets
come in with it. `EditableMesh:SetMorphTarget(name, vertices, positions,
normals?)` makes one in a script. `part:SetMorphWeight(name, weight)` sets one,
and a clip's curve of the same name drives it.

A `FaceController` under the part adds expressions, mouth shapes and blinks:

```luau
local face = Instance.new("FaceController")
face.Expression = "Smile"
face.BlinkRate = 14
face.Parent = head
face:SayLine({
	{ Time = 0, Viseme = "aa" },
	{ Time = 0.2, Viseme = "ou", Weight = 0.6 },
}, 0.5)
```

The built-in poses move targets with the ARKit names, such as `jawOpen` and
`mouthSmileLeft`. `GetPoses()` lists them, and `SetPose(name, { [target] =
weight })` changes one or adds your own. A target the mesh does not have moves
nothing.

What is said replicates: the expression's name and the timed cues. The weights do
not, since every machine works out the same ones. The engine does not listen to
recorded speech, so the times come from you.

## Hair and other things that swing

A `SpringBoneController` swings the bones under `RootBone`, with an angle limit
and `DeformCollider` shapes to stay out of. It steps at 60 Hz inside, so it
behaves alike at any frame rate, and a bone keeps its length however fast the body
turns.
