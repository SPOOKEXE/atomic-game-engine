--!strict
-- A creature lab on a lawn: soft bodies pressed, poked, spun and torn in the
-- workshop, and rigs with bones, springs, IK and a skeletal clip in the pens.
--
-- Workshop bench (front):
--   press line a Part block and engine.Sphere, engine.Cylinder and
--              engine.Wedge MeshParts each made soft by a MeshSoftBody with
--              its own Stiffness, Rigidity, Recovery and Damping; presses dip
--              into the first three and a pendulum dents the wedge
--   foam       a memory-foam slab (low Recovery and Damping, Resolution 3): a
--              hand rests on it and lifts, and the dent fills back in slowly
--   jelly      a SoftBody that a piston presses into and lifts out of; the
--              part pushes particles out and ShapeRetention pulls them home
--   cushion    a SoftBody whose SoftBodyLayer makes its middle give far more
--              than its rim; PreviewMode Both draws the rest shape as a ghost
--   swing rigs three SkinnedMeshParts playing one AnimationBuffer clip baked
--              from script-written keyframes, through Animator, Animation and
--              looped AnimationTracks at different phases
-- Test track (middle):
--   tissues    a ball, a lathed capsule and a lathed pear with SoftTissue
--              regions (the capsule and pear deform their own EditableMesh in
--              place); every four seconds they dash six studs with a hop and
--              stop dead, their lumps run on and then settle
--   turntable  two SoftBody balls on an arm that swings them past four posts,
--              each standing half a stud into their way; the green one dents
--              and rounds out again, the red one has a TearStretch, splits
--              open post by post and Mends once a turn (GetVolumeRatio
--              reports it)
--   blob       a SoftBody whose Mesh part is carried round a circle, wobbling
--              behind it, and Poked from the side every three seconds
--   tear ball  a MeshSoftBody with a TearStretch struck from above every three
--              seconds and Mended every six
--   vase       a lathed vase drawing its own EditableMesh, deformed in place
--              (KeepVolume off) by a poker pushing into its side
-- Pens (back):
--   ponytail   a SpringBoneController chain hanging from a bobbing, turning
--              head, each joint held within an AngleLimit
--   antenna    a stiff spring chain with its own Gravity on a sliding base
--   tail       a spring chain with a SkinMesh: a tube whose vertices carry
--              Joints and Weights (EditableMesh:SetVertexSkin) to the chain's
--              bones, dual-quaternion skinned onto the swinging chain; two
--              capsule legs (DeformColliders of its ColliderGroup) stand
--              either side of it and the swinging tail stops at them
--   arm        an IKHierarchyBoneController (FABRIK, with a Pole, solved by
--              hand) reaching for a circling ball that turns green while the
--              tip holds it (GetTargetError)
--   track      a closed Catmull-Rom Spline swept into a tube, with a cart
--              riding it by arc length (ParameterAtDistance, FrameAt)
--   tracker    a turning torus with a MeshTracker; markers ride TrackSurface
--              points over it, and a white one reads GetVertexPosition(0)
-- Beads sit on each bone's TransformedWorldCFrame so the chains can be seen.
-- Every soft body here is the soft copy of a mesh built with `math.mesh`.
--
-- Run with `client --script examples/SoftBodies/SoftBodies.luau`. `VIEW` picks
-- the camera: "overview" or "tail".

local VIEW = "overview"

local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

Lighting.ClockTime = 10.5
Lighting.GeographicLatitude = 30
Lighting.Brightness = 2
Lighting.OutdoorAmbient = Color3.fromRGB(125, 140, 165)

local sky = Instance.new("SkyboxCompute")
sky.Name = "Lab Sky"
sky.SunSize = 0.05
sky.Seed = 53
sky.Parent = Lighting

local atmosphere = Instance.new("AtmosphereProcedural")
atmosphere.Name = "Lab Atmosphere"
atmosphere.Density = 0.12
atmosphere.Haze = 0.4
atmosphere.Glare = 0.4
atmosphere.Samples = 12
atmosphere.Parent = Lighting

local clouds = Instance.new("CloudCompute")
clouds.Name = "Lab Clouds"
clouds.Cover = 0.38
clouds.Density = 0.6
clouds.WindSpeed = 8
clouds.Seed = 61
clouds.Parent = Lighting

-- Clear of y = 0 so nothing standing at y = 0 shares a face with the lawn.
local GROUND_LIFT = 0.01
local STONE = Color3.fromRGB(70, 70, 75)

local function Block(name: string, position: Vector3, size: Vector3, color: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.Position = position
	part.Color = color
	part.Parent = workspace
	return part
end

Block("Lawn", Vector3.new(0, -0.5 + GROUND_LIFT, -4), Vector3.new(110, 1, 56), Color3.fromRGB(52, 86, 44))
Block("BenchPad", Vector3.new(0, -0.5 + GROUND_LIFT * 2, 10), Vector3.new(76, 1, 8), Color3.fromRGB(92, 92, 96))
Block("LanePad", Vector3.new(0, -0.5 + GROUND_LIFT * 2, 0), Vector3.new(76, 1, 8), Color3.fromRGB(110, 76, 52))
Block("PenPad", Vector3.new(0, -0.5 + GROUND_LIFT * 2, -14), Vector3.new(76, 1, 14), Color3.fromRGB(120, 110, 90))

-- A sphere mesh of radius 1, from a lathed half circle welded at its poles.
local function SphereMesh(): EditableMesh
	local profile = {}
	for i = 0, 12 do
		local a = -math.pi / 2 + math.pi * i / 12
		table.insert(profile, Vector3.new(math.cos(a), math.sin(a), 0))
	end
	local geometry = math.mesh.weld(math.mesh.lathe(profile, 20), 1e-4)
	local mesh = Instance.new("EditableMesh")
	mesh:SetGeometryFromMesh(geometry)
	mesh.Parent = ReplicatedStorage
	return mesh
end

-- A SoftBody drawing the soft copy of a lathed sphere part.
local function Blob(name: string, position: Vector3, size: Vector3, color: Color3): (MeshPart, SoftBody)
	local part = Instance.new("MeshPart")
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.MeshId = SphereMesh().ContentId
	part.Size = size
	part.Position = position
	part.Color = color
	part.Parent = workspace

	local body = Instance.new("SoftBody")
	body.Name = name .. "Soft"
	body.Mesh = part
	body.Color = color
	body.Gravity = Vector3.zero
	body.Parent = workspace
	return part, body
end

-- A part of `meshId` ("" for a plain Part block), made soft by a MeshSoftBody child.
local function Soft(name: string, meshId: string, position: Vector3, size: Vector3, color: Color3): (BasePart, MeshSoftBody)
	local part: BasePart
	if meshId == "" then
		part = Instance.new("Part")
	else
		local mesh = Instance.new("MeshPart")
		mesh.MeshId = meshId
		part = mesh
	end
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.Size = size
	part.Position = position
	part.Color = color
	part.Parent = workspace
	local soft = Instance.new("MeshSoftBody")
	soft.Name = name .. "Soft"
	soft.Parent = part
	return part, soft
end

-- An anchored block or ball that presses, pokes or rests on something soft.
local function Mover(name: string, shape: "Block" | "Ball", size: number, position: Vector3): BasePart
	local part: BasePart
	if shape == "Ball" then
		local mesh = Instance.new("MeshPart")
		mesh.MeshId = "engine.Sphere"
		mesh.CollisionShape = Enum.ShapeKind.Sphere
		part = mesh
	else
		part = Instance.new("Part")
	end
	part.Name = name
	part.Anchored = true
	part.Size = Vector3.new(size, size, size)
	part.Position = position
	part.Color = STONE
	part.Parent = workspace
	return part
end

local function Marker(name: string, size: number, color: Color3): MeshPart
	local part = Instance.new("MeshPart")
	part.Name = name
	part.MeshId = "engine.Sphere"
	part.CollisionShape = Enum.ShapeKind.Sphere
	part.Anchored = true
	part.CanCollide = false
	part.Size = Vector3.new(size, size, size)
	part.Color = color
	part.Parent = workspace
	return part
end

local BENCH = 10

-- The press line, stiff to loose from left to right.
local _, block = Soft("Block", "", Vector3.new(-32, 1.5, BENCH), Vector3.new(3, 3, 3), Color3.fromRGB(230, 140, 70))
block.Stiffness = 0.9
block.Rigidity = 0.8
block.Recovery = 0.3
local _, sphere = Soft("Sphere", "engine.Sphere", Vector3.new(-26, 1.5, BENCH), Vector3.new(3, 3, 3), Color3.fromRGB(240, 220, 90))
sphere.Stiffness = 0.5
sphere.Rigidity = 0.3
sphere.Recovery = 0.15
-- engine.Sphere is already finely tessellated, so one split is enough.
sphere.Resolution = 1
local _, cylinder = Soft("Cylinder", "engine.Cylinder", Vector3.new(-20, 1.5, BENCH), Vector3.new(3, 3, 3), Color3.fromRGB(110, 200, 150))
cylinder.Stiffness = 0.3
cylinder.Rigidity = 0.1
cylinder.Recovery = 0.1
cylinder.Damping = 0.6
local WEDGE = Vector3.new(-14, 1.5, BENCH)
local _, wedge = Soft("Wedge", "engine.Wedge", WEDGE, Vector3.new(3, 3, 3), Color3.fromRGB(120, 150, 230))
wedge.Stiffness = 0.4
wedge.Recovery = 0.12
wedge.Damping = 0.5
local presses = {}
for i, x in { -32, -26, -20 } do
	table.insert(presses, Mover(`Press{i}`, "Block", 1.2, Vector3.new(x, 5, BENCH)))
end
local pendulum = Mover("Pendulum", "Ball", 1.4, WEDGE + Vector3.new(0, 0.5, 0))
Block("PendulumPivot", WEDGE + Vector3.new(0, 5.9, 0), Vector3.new(0.4, 0.4, 0.4), STONE)

-- The memory-foam slab and the hand that rests on it.
local FOAM = Vector3.new(-6, 0.8, BENCH)
local _, foam = Soft("Foam", "", FOAM, Vector3.new(6, 1.6, 4), Color3.fromRGB(235, 235, 245))
foam.Stiffness = 0.3
foam.Rigidity = 0.15
foam.Recovery = 0.02
foam.Damping = 0.3
foam.Resolution = 3
local hand = Mover("Hand", "Ball", 1.8, FOAM + Vector3.new(0, 3.2, 0))
hand.Color = Color3.fromRGB(200, 150, 120)

-- The jelly, and the piston above it.
local JELLY = Vector3.new(3, 2, BENCH)
local _, jelly = Blob("Jelly", JELLY, Vector3.new(4, 4, 4), Color3.fromRGB(90, 200, 120))
jelly.Stiffness = 0.35
jelly.ShapeRetention = 0.08
local piston = Mover("Piston", "Block", 2, JELLY + Vector3.new(0, 4, 0))

-- The cushion, soft in the middle, drawn with its rest ghost.
local CUSHION = Vector3.new(11, 1.2, BENCH)
local _, cushion = Blob("Cushion", CUSHION, Vector3.new(6, 2.4, 6), Color3.fromRGB(200, 120, 160))
cushion.PreviewMode = Enum.SoftBodyPreview.Both
local middle = Instance.new("SoftBodyLayer")
middle.Name = "SoftMiddle"
middle.Center = Vector3.new(0, 1, 0)
middle.Radius = 0.8
middle.Softness = 0.9
middle.Crease = 0.6
middle.Parent = cushion
local weight = Mover("Weight", "Ball", 1.6, CUSHION + Vector3.new(0, 2.8, 0))
weight.Color = Color3.fromRGB(230, 200, 90)

-- The swing rigs: one procedural clip, written as keyframes into a buffer and
-- baked, played on three rigs at different phases.
local RIG = "examples.SwingRig"
local clip = Instance.new("AnimationBuffer")
clip.Name = "ProceduralSwing"
assert(clip.KeyframeBytes == 36, "unexpected animation keyframe layout")
local records = buffer.create(clip.KeyframeBytes * 3)
-- Keyframe `index` for joint 0 at `time`: no translation, turned `angle` round Y.
local function WriteKeyframe(index: number, time: number, angle: number)
	local offset = index * clip.KeyframeBytes
	buffer.writeu16(records, offset, 0)
	buffer.writeu16(records, offset + 2, 0)
	buffer.writef32(records, offset + 4, time)
	buffer.writef32(records, offset + 8, 0)
	buffer.writef32(records, offset + 12, 0)
	buffer.writef32(records, offset + 16, 0)
	buffer.writef32(records, offset + 20, 0)
	buffer.writef32(records, offset + 24, math.sin(angle * 0.5))
	buffer.writef32(records, offset + 28, 0)
	buffer.writef32(records, offset + 32, math.cos(angle * 0.5))
end
WriteKeyframe(0, 0, -1.1)
WriteKeyframe(1, 1, 1.1)
WriteKeyframe(2, 2, -1.1)
assert(clip:BakeAnimation(2, records), "procedural animation did not bake")
assert(clip.DataSize > 0, "baked animation buffer stayed empty")
clip.Parent = workspace

local function SwingRig(name: string, x: number, color: Color3, phase: number)
	Block(name .. "Pedestal", Vector3.new(x, 1, BENCH), Vector3.new(1.2, 2, 1.2), Color3.fromRGB(56, 64, 82))

	local rig = Instance.new("SkinnedMeshPart")
	rig.Name = name
	rig.Anchored = true
	rig.MeshId = "engine.SkinnedWedge"
	rig.RigId = RIG
	rig.JointCount = 1
	rig.Size = Vector3.new(3.5, 3.5, 3.5)
	rig.CFrame = CFrame.new(x, 4, BENCH)
	rig.Color = color
	rig.Parent = workspace

	local root = Instance.new("Bone")
	root.Name = "Root"
	root.Parent = rig

	local animator = Instance.new("Animator")
	animator.Name = "Animator"
	animator.Rig = rig
	animator.EvaluationThrottled = false
	animator.Parent = rig

	local animation = Instance.new("Animation")
	animation.Name = "Swing"
	animation.AnimationBuffer = clip
	animation.RigId = RIG
	animation.Parent = animator

	local track = Instance.new("AnimationTrack")
	track.Name = "SwingTrack"
	track.Animation = animation
	track.FadeTime = 0
	track.WeightCurrent = 1
	track.WeightTarget = 1
	track.TimePosition = phase
	track.Looped = true
	track.IsPlaying = true
	track.Parent = animator
end
-- The phase offsets keep all three tracks moving while making their sampled
-- poses differ in a still capture.
SwingRig("AnimatedRig", 20, Color3.new(1.0, 0.28, 0.08), 0)
SwingRig("AnimatedRigMiddle", 25, Color3.new(1.0, 0.68, 0.08), 0.67)
SwingRig("AnimatedRigRight", 30, Color3.new(0.25, 0.72, 1.0), 1.33)

-- The tissues: soft regions that lag, sag and jiggle as lumps.
local function Tissue(part: BasePart): SoftTissue
	local tissue = Instance.new("SoftTissue")
	tissue.Name = part.Name .. "Tissue"
	tissue.Gravity = Vector3.new(0, -40, 0)
	tissue.Recovery = 0.03
	tissue.Stiffness = 0.1
	tissue.Damping = 0.95
	tissue.Parent = part
	return tissue
end

local function Region(tissue: SoftTissue, name: string, center: Vector3, radius: number, softness: number, jiggle: number)
	local region = Instance.new("SoftTissueRegion")
	region.Name = name
	region.Center = center
	region.Radius = radius
	region.Softness = softness
	region.Jiggle = jiggle
	region.Parent = tissue
end

local function Place(part: BasePart, name: string, size: Vector3, color: Color3)
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.Size = size
	part.Color = color
	part.Parent = workspace
end

-- The ball: a loose, heavy belly and a small firm lump on its side.
local tissueBall = Instance.new("MeshPart")
tissueBall.MeshId = "engine.Sphere"
Place(tissueBall, "TissueBall", Vector3.new(3, 3, 3), Color3.fromRGB(240, 170, 160))
local ballTissue = Tissue(tissueBall)
Region(ballTissue, "Belly", Vector3.new(0, -0.6, 0), 0.9, 1, 0.4)
Region(ballTissue, "Lump", Vector3.new(0.9, 0.5, 0), 0.6, 0.5, 0.8)

-- The capsule: a half circle, a straight side and a half circle, lathed, with
-- a very soft cap and a springy band round its middle.
local capsuleProfile = {}
for i = 0, 6 do
	local a = -math.pi / 2 + math.pi / 2 * i / 6
	table.insert(capsuleProfile, Vector3.new(math.cos(a), -1.5 + math.sin(a), 0))
end
for i = 1, 4 do
	table.insert(capsuleProfile, Vector3.new(1, -1.5 + 3 * i / 5, 0))
end
for i = 0, 6 do
	local a = math.pi / 2 * i / 6
	table.insert(capsuleProfile, Vector3.new(math.cos(a), 1.5 + math.sin(a), 0))
end
local capsuleMesh = Instance.new("EditableMesh")
capsuleMesh.Name = "CapsuleMesh"
capsuleMesh:SetGeometryFromMesh(math.mesh.weld(math.mesh.lathe(capsuleProfile, 20), 1e-4))
local capsule = Instance.new("MeshPart")
capsule.MeshId = capsuleMesh.ContentId
Place(capsule, "Capsule", Vector3.new(2, 5, 2), Color3.fromRGB(150, 200, 120))
capsuleMesh.Parent = capsule
local capsuleTissue = Tissue(capsule)
Region(capsuleTissue, "Cap", Vector3.new(0, 1.8, 0), 1.0, 1, 0.3)
Region(capsuleTissue, "Band", Vector3.new(0, 0, 0), 0.9, 0.6, 0.7)

-- The pear: a teardrop, narrow at the top, whose heavy bottom swings as one lump.
local pearProfile = {}
for i = 0, 12 do
	local a = -math.pi / 2 + math.pi * i / 12
	local y = math.sin(a)
	table.insert(pearProfile, Vector3.new(math.cos(a) * (0.75 - 0.3 * y), y, 0))
end
local pearMesh = Instance.new("EditableMesh")
pearMesh.Name = "PearMesh"
pearMesh:SetGeometryFromMesh(math.mesh.weld(math.mesh.lathe(pearProfile, 20), 1e-4))
local pear = Instance.new("MeshPart")
pear.MeshId = pearMesh.ContentId
Place(pear, "Pear", Vector3.new(3, 3, 3), Color3.fromRGB(140, 160, 230))
pearMesh.Parent = pear
local pearTissue = Tissue(pear)
Region(pearTissue, "Bottom", Vector3.new(0, -0.7, 0), 1.1, 0.9, 0.6)

-- Each tissue's lane: from `Start`, six studs along +X and back.
local lanes: { { Part: BasePart, Start: Vector3 } } = {
	{ Part = tissueBall, Start = Vector3.new(-36, 2, -1.5) },
	{ Part = capsule, Start = Vector3.new(-27, 3, 0) },
	{ Part = pear, Start = Vector3.new(-18, 2, 1.5) },
}

local function Dash(elapsed: number)
	local beat = math.floor(elapsed / 4)
	-- 0.8 seconds of dash, then still for the rest of the beat.
	local s = math.min((elapsed % 4) / 0.8, 1)
	local along = if beat % 2 == 0 then s * 6 else 6 - s * 6
	local hop = math.sin(math.pi * s) * 1.5
	for _, lane in lanes do
		lane.Part.Position = lane.Start + Vector3.new(along, hop, 0)
	end
end
Dash(0)

-- The turntable: an arm carrying two soft balls past four posts. The posts
-- stand outside the circle the balls' middles go round, so each strikes the
-- side of a ball and lets it by.
local SPIN = Vector3.new(-2, 0, 0)
local carriers: { MeshPart } = {}
local spinners: { SoftBody } = {}
for index, color in { Color3.fromRGB(240, 110, 90), Color3.fromRGB(110, 210, 160) } do
	local part, body = Blob(`Spinner{index}`, SPIN + Vector3.new(if index == 1 then 5 else -5, 2, 0), Vector3.new(3, 3, 3), color)
	body.Stiffness = 0.4
	body.ShapeRetention = 0.06
	body.Damping = 0.8
	if index == 1 then
		body.TearStretch = 1.8
	end
	table.insert(carriers, part)
	table.insert(spinners, body)
end
for k = 0, 3 do
	local a = k * math.pi / 2 + math.pi / 4
	Block(`Post{k}`, SPIN + Vector3.new(6.2 * math.cos(a), 2, 6.2 * math.sin(a)), Vector3.new(0.6, 4, 0.6), STONE)
end
Block("Turntable", SPIN + Vector3.new(0, 0.1, 0), Vector3.new(1.6, 0.2, 1.6), STONE)
local hub = Instance.new("Part")
hub.Name = "Hub"
hub.Anchored = true
hub.CanCollide = false
hub.Size = Vector3.new(10, 0.3, 0.3)
hub.CFrame = CFrame.new(SPIN + Vector3.new(0, 2, 0))
hub.Color = STONE
hub.Parent = workspace

-- The blob, carried round a circle.
local BLOB = Vector3.new(12, 3, 0)
local carrier, blob = Blob("Blob", BLOB + Vector3.new(4, 0, 0), Vector3.new(3, 3, 3), Color3.fromRGB(120, 150, 230))
blob.ShapeRetention = 0.05
blob.Damping = 0.7

-- The ball that tears.
local TEAR = Vector3.new(22, 1.5, 0)
local _, tear = Soft("TearBall", "engine.Sphere", TEAR, Vector3.new(3, 3, 3), Color3.fromRGB(220, 60, 60))
tear.Stiffness = 0.6
tear.Recovery = 0.05
tear.TearStretch = 1.25
tear.Resolution = 1

-- The vase: a lathed profile drawn as its own EditableMesh, deformed in place.
local VASE = Vector3.new(30, 2, 0)
local vaseProfile = {}
for i = 0, 10 do
	local y = -1 + i / 5
	table.insert(vaseProfile, Vector3.new(0.55 + 0.35 * math.sin(y * 2.4 + 0.6), y, 0))
end
local vaseMesh = Instance.new("EditableMesh")
vaseMesh.Name = "VaseMesh"
vaseMesh:SetGeometryFromMesh(math.mesh.lathe(vaseProfile, 24))
local vase = Instance.new("MeshPart")
vase.Name = "Vase"
vase.Anchored = true
vase.CanCollide = false
vase.MeshId = vaseMesh.ContentId
vase.Size = Vector3.new(3, 4, 3)
vase.Position = VASE
vase.Color = Color3.fromRGB(200, 110, 160)
vase.Parent = workspace
vaseMesh.Parent = vase
local vaseSoft = Instance.new("MeshSoftBody")
vaseSoft.Name = "VaseSoft"
vaseSoft.Stiffness = 0.4
vaseSoft.Recovery = 0.1
vaseSoft.KeepVolume = false
vaseSoft.Parent = vase
local poker = Mover("Poker", "Ball", 1, VASE + Vector3.new(2.5, 0, 0))

local PENS = -14

-- A rig (a SkinnedMeshPart, so its bones resolve in its frame) and a chain
-- of `count` bones, each `step` from the one before.
local function Chain(name: string, position: Vector3, count: number, step: Vector3): (SkinnedMeshPart, { Bone })
	local rig = Instance.new("SkinnedMeshPart")
	rig.Name = name .. "Rig"
	rig.Anchored = true
	rig.CanCollide = false
	rig.Transparency = 1
	rig.Position = position
	rig.Parent = workspace
	local bones: { Bone } = {}
	local parent: Instance = rig
	for i = 1, count do
		local bone = Instance.new("Bone")
		bone.Name = `{name}Bone{i}`
		bone.RestCFrame = if i == 1 then CFrame.new() else CFrame.new(step)
		bone.Parent = parent
		parent = bone
		table.insert(bones, bone)
	end
	return rig, bones
end

local beads: { { Bone: Bone, Bead: MeshPart } } = {}
local function Beads(bones: { Bone }, size: number, color: Color3)
	for _, bone in bones do
		table.insert(beads, { Bone = bone, Bead = Marker(bone.Name .. "Bead", size, color) })
	end
end

-- The ponytail, from the back of a head.
local HEAD = Vector3.new(-32, 6, PENS)
local head = Marker("Head", 2.4, Color3.fromRGB(230, 190, 160))
local ponyRig, ponyBones = Chain("Pony", HEAD, 5, Vector3.new(0, -0.8, 0))
Beads(ponyBones, 0.45, Color3.fromRGB(120, 70, 40))
local ponytail = Instance.new("SpringBoneController")
ponytail.Name = "Ponytail"
ponytail.RootBone = ponyBones[1]
ponytail.Stiffness = 0.05
ponytail.Damping = 0.1
ponytail.AngleLimit = 40
ponytail.Parent = workspace
Block("HeadStand", Vector3.new(HEAD.X, 1.5, HEAD.Z + 1.5), Vector3.new(0.4, 3, 0.4), STONE)

-- The antenna, standing on a sliding base.
local ANTENNA = Vector3.new(-22, 0, PENS)
local base = Instance.new("Part")
base.Name = "AntennaBase"
base.Anchored = true
base.CanCollide = false
base.Size = Vector3.new(2, 0.6, 2)
base.Position = ANTENNA + Vector3.new(0, 0.3, 0)
base.Color = STONE
base.Parent = workspace
local antennaRig, antennaBones = Chain("Antenna", ANTENNA + Vector3.new(0, 0.6, 0), 8, Vector3.new(0, 0.7, 0))
Beads(antennaBones, 0.3, Color3.fromRGB(230, 60, 60))
local antenna = Instance.new("SpringBoneController")
antenna.Name = "Antenna"
antenna.RootBone = antennaBones[1]
antenna.Stiffness = 0.25
antenna.Damping = 0.05
antenna.Gravity = Vector3.new(0, -4, 0)
antenna.Parent = workspace

-- The tail: six bones down from the rig, one stud apart, and a tube skinned
-- to them. The tube is built centred on its part (y 2.5 to -2.5), so the
-- part sits 2.5 below the rig and every bone's InverseBind carries that.
local TAIL = Vector3.new(-12, 7, PENS)
local TAIL_LENGTH = 5
local tailRig, tailBones = Chain("Tail", TAIL, 6, Vector3.new(0, -1, 0))
tailRig:SetBones(tailBones :: { any })
local partOffset = CFrame.new(0, -TAIL_LENGTH / 2, 0)
for i, bone in tailBones do
	bone.InverseBindCFrame = CFrame.new(0, -(i - 1), 0):Inverse() * partOffset
end
local tailPath = {}
for i = 0, 20 do
	table.insert(tailPath, Vector3.new(0, TAIL_LENGTH / 2 - TAIL_LENGTH * i / 20, 0))
end
local tailTube = math.mesh.tube(tailPath, 0.35, 10)
local tailMesh = Instance.new("EditableMesh")
tailMesh.Name = "TailMesh"
tailMesh:SetGeometryFromMesh(tailTube)
-- Each vertex t studs down the chain rides bone floor(t), blending into the
-- bone above across the half stud below each joint.
for i, position in tailTube.Positions do
	local t = math.clamp(TAIL_LENGTH / 2 - position.Y, 0, TAIL_LENGTH)
	local joint = math.min(math.floor(t), TAIL_LENGTH - 1)
	local f = t - joint
	if joint > 0 and f < 0.5 then
		tailMesh:SetVertexSkin(i - 1, { joint, joint - 1 }, { 0.5 + f, 0.5 - f })
	else
		tailMesh:SetVertexSkin(i - 1, { joint }, { 1 })
	end
end
local tailPart = Instance.new("MeshPart")
tailPart.Name = "TailSkin"
tailPart.Anchored = true
tailPart.CanCollide = false
tailPart.MeshId = tailMesh.ContentId
tailPart.Size = Vector3.new(0.7, TAIL_LENGTH, 0.7)
tailPart.CFrame = tailRig.CFrame * partOffset
tailPart.Color = Color3.fromRGB(110, 200, 150)
tailPart.Parent = workspace
tailMesh.Parent = tailPart
local tail = Instance.new("SpringBoneController")
tail.Name = "Tail"
tail.RootBone = tailBones[1]
tail.SkinMesh = tailPart
tail.Stiffness = 0.03
tail.Damping = 0.1
tail.AngleLimit = 50
-- Each joint a sphere as wide as the tube, kept out of the legs.
tail.Radius = 0.35
tail.ColliderGroup = "TailLegs"
tail.Parent = workspace
local tailRoot = Marker("TailRoot", 0.8, STONE)
tailRoot.Position = TAIL
-- The legs: two capsules either side of the tail, carried by the rig. They
-- and the chain share a model, which is where a ColliderGroup looks.
local LEG_RADIUS, LEG_LENGTH = 0.4, 3
local LEG_OFFSETS = { CFrame.new(-0.85, -2.6, 0), CFrame.new(0.85, -2.6, 0) }
local tailCreature = Instance.new("Model")
tailCreature.Name = "TailCreature"
tailCreature.Parent = workspace
tailRig.Parent = tailCreature
tailPart.Parent = tailCreature
tail.Parent = tailCreature
local tailLegs: { MeshPart } = {}
for i, offset in LEG_OFFSETS do
	local leg = Instance.new("MeshPart")
	leg.Name = `TailLeg{i}`
	leg.MeshId = "engine.Cylinder"
	leg.Anchored = true
	leg.CanCollide = false
	leg.Size = Vector3.new(LEG_RADIUS * 2, LEG_LENGTH + LEG_RADIUS * 2, LEG_RADIUS * 2)
	leg.CFrame = tailRig.CFrame * offset
	leg.Color = Color3.fromRGB(150, 120, 90)
	leg.Parent = tailCreature
	local collider = Instance.new("DeformCollider")
	collider.Shape = Enum.DeformColliderShape.Capsule
	collider.Radius = LEG_RADIUS
	collider.Length = LEG_LENGTH
	collider.Group = "TailLegs"
	collider.Parent = leg
	table.insert(tailLegs, leg)
end
-- The deepest any tail joint's centre, and its tube, went into a leg since
-- the last print.
local tailDeepest, tailOverlap = -math.huge, -math.huge
local function MeasureTail()
	for _, leg in tailLegs do
		local a, b = leg.CFrame:PointToWorldSpace(Vector3.new(0, -LEG_LENGTH / 2, 0)), leg.CFrame:PointToWorldSpace(Vector3.new(0, LEG_LENGTH / 2, 0))
		local d = b - a
		for i = 2, #tailBones do
			local p = (tailBones[i] :: any).TransformedWorldCFrame.Position
			local t = math.clamp((p - a):Dot(d) / d:Dot(d), 0, 1)
			local distance = (p - (a + d * t)).Magnitude
			tailDeepest = math.max(tailDeepest, LEG_RADIUS - distance)
			tailOverlap = math.max(tailOverlap, LEG_RADIUS + tail.Radius - distance)
		end
	end
end

-- The arm: a rig part and four bones up +Y, two studs apart.
local ARM = Vector3.new(0, 0.5, PENS)
local armRig = Instance.new("SkinnedMeshPart")
armRig.Name = "ArmRig"
armRig.Anchored = true
armRig.CanCollide = false
armRig.Transparency = 1
armRig.Position = ARM
armRig.Parent = workspace
local armBones: { Bone } = {}
local knuckles = {}
local armParent: Instance = armRig
for i = 1, 4 do
	local bone = Instance.new("Bone")
	bone.Name = `ArmBone{i}`
	bone.RestCFrame = CFrame.new(0, if i == 1 then 0 else 2, 0)
	bone.Parent = armParent
	armParent = bone
	table.insert(armBones, bone)
	table.insert(knuckles, Marker(`Knuckle{i}`, 0.6, Color3.fromRGB(240, 240, 240)))
end
Block("ArmBase", ARM - Vector3.new(0, 0.2, 0), Vector3.new(1.4, 0.6, 1.4), STONE)
local target = Marker("ArmTarget", 0.8, Color3.fromRGB(230, 60, 60))
local pole = Marker("ArmPole", 0.4, Color3.fromRGB(60, 60, 230))
pole.Position = ARM + Vector3.new(0, 3.5, -6)
local arm = Instance.new("IKHierarchyBoneController")
arm.Name = "Arm"
arm.RootBone = armBones[1]
arm.Target = target
arm.Pole = pole
arm.Solver = Enum.IKSolver.Fabrik
-- Solved by hand below, so the knuckles read the frame just solved.
arm.AutoTick = false
arm.Parent = workspace

-- The track: a closed spline through eight posts, swept into a tube.
local TRACK = Vector3.new(14, 0, PENS)
local points = {}
for i = 0, 7 do
	local a = i * math.pi / 4
	table.insert(points, TRACK + Vector3.new(6 * math.cos(a), 2 + 1.5 * math.sin(a * 2), 6 * math.sin(a)))
end
local track = Spline.new(points, Enum.SplineKind.CatmullRom, true)
local trackMesh = Instance.new("EditableMesh")
trackMesh.Name = "TrackMesh"
trackMesh:SetGeometryFromMesh(math.mesh.tube(track:Sample(96), 0.25, 10, true))
trackMesh.Parent = ReplicatedStorage
local trackPart = Instance.new("MeshPart")
trackPart.Name = "Track"
trackPart.Anchored = true
trackPart.CanCollide = false
trackPart.MeshId = trackMesh.ContentId
trackPart.Size = Vector3.new(12.5, 3.5, 12.5)
trackPart.Position = TRACK + Vector3.new(0, 2, 0)
trackPart.Color = Color3.fromRGB(180, 140, 60)
trackPart.Parent = workspace
local cart = Instance.new("Part")
cart.Name = "Cart"
cart.Anchored = true
cart.CanCollide = false
cart.Size = Vector3.new(0.8, 0.5, 1.4)
cart.Color = Color3.fromRGB(40, 160, 200)
cart.Parent = workspace

-- The tracker: a torus from a lathed circle, turning, with scattered points.
local TORUS = Vector3.new(28, 4, PENS)
local ring = {}
for i = 0, 15 do
	local a = i * math.pi / 8
	table.insert(ring, Vector3.new(3 + math.cos(a), math.sin(a), 0))
end
table.insert(ring, ring[1])
local torusMesh = Instance.new("EditableMesh")
torusMesh.Name = "TorusMesh"
torusMesh:SetGeometryFromMesh(math.mesh.weld(math.mesh.lathe(ring, 32), 1e-4))
torusMesh.Parent = ReplicatedStorage
local torus = Instance.new("MeshPart")
torus.Name = "Torus"
torus.Anchored = true
torus.CanCollide = false
torus.MeshId = torusMesh.ContentId
torus.Size = Vector3.new(8, 2, 8)
torus.Position = TORUS
torus.Color = Color3.fromRGB(150, 110, 200)
torus.Parent = workspace
local tracker = Instance.new("MeshTracker")
tracker.Name = "TorusTracker"
tracker.Mesh = torus
tracker.TrackColors = false
tracker.Parent = workspace
local tracked = tracker:TrackSurface(24, 3)
local riders = {}
for i in tracked do
	table.insert(riders, Marker(`Rider{i}`, 0.35, Color3.fromRGB(255, 220, 80)))
end
local vertexMarker = Marker("VertexZero", 0.4, Color3.fromRGB(255, 255, 255))

local elapsed, poked, struck, mended, turns, tailPrinted = 0, 0, 0, 0, 0, 0
RunService.Heartbeat:Connect(function(dt: number)
	elapsed += dt

	-- The presses dip 1.2 into their primitives, a beat apart. They start
	-- lifted and rising: a body made round a press that is already down hangs
	-- on it.
	for i, press in presses do
		press.Position = Vector3.new(press.Position.X, 3.8 + 1.4 * math.cos(elapsed * 1.3 + (i - 3) * 0.7), BENCH)
	end
	-- The pendulum swings on a 5-stud arm through the wedge's slope.
	local swing = 1.1 * math.sin(elapsed * 1.6)
	pendulum.Position = WEDGE + Vector3.new(5 * math.sin(swing), 5.9 - 5 * math.cos(swing), 0)
	-- The hand rests on the foam two seconds of every seven.
	hand.Position = FOAM + Vector3.new(0, if elapsed % 7 < 2 then 1.3 else 3.2, 0)
	-- The piston dips 1.5 into the jelly and lifts out, every four seconds.
	piston.Position = JELLY + Vector3.new(0, 2.5 + 1.5 * math.cos(elapsed * math.pi / 2), 0)
	-- The weight settles onto the cushion's middle and lifts away.
	weight.Position = CUSHION + Vector3.new(0, 1.9 + 0.9 * math.cos(elapsed * 0.9), 0)

	Dash(elapsed)

	-- The turntable: a full turn every three seconds.
	local spin = elapsed * 2 * math.pi / 3
	hub.CFrame = CFrame.new(SPIN + Vector3.new(0, 2, 0)) * CFrame.Angles(0, -spin, 0)
	for index, part in carriers do
		local a = spin + (index - 1) * math.pi
		part.Position = SPIN + Vector3.new(5 * math.cos(a), 2, 5 * math.sin(a))
	end

	carrier.Position = BLOB + Vector3.new(4 * math.cos(elapsed), 0, 4 * math.sin(elapsed))
	poker.Position = VASE + Vector3.new(2.2 - 0.8 * math.max(0, math.sin(elapsed * 1.5)), 0.2, 0)
	if elapsed - poked > 3 then
		poked = elapsed
		blob:Poke(carrier.Position + Vector3.new(1.5, 0, 0), 1.5, Vector3.new(-12, 4, 0))
	end
	if elapsed - struck > 3 then
		struck = elapsed
		tear:Poke(TEAR + Vector3.new(0, 1.5, 0), 1.2, Vector3.new(0, -120, 0))
	end
	if elapsed - mended > 6 then
		mended = elapsed
		tear:Mend()
	end
	-- Whole again halfway between two posts, once a turn.
	if elapsed // 3 > turns then
		turns = elapsed // 3
		local split = spinners[1]:Mend()
		if split > 0 then
			print(`spinner: mended {split} edges, volume {string.format("%.2f", spinners[1]:GetVolumeRatio() or 1)}`)
		end
	end

	-- The head bobs and turns; the ponytail hangs from behind it.
	local headFrame = CFrame.new(HEAD + Vector3.new(0, 0.5 + 0.8 * math.sin(elapsed * 2.4), 0))
		* CFrame.Angles(0, 0.9 * math.sin(elapsed * 1.3), 0)
	head.CFrame = headFrame
	ponyRig.CFrame = headFrame * CFrame.new(0, 0, -1.1)
	-- The base slides two seconds, then waits one.
	local slide = 3 * math.sin(math.min((elapsed % 3) / 2, 1) * math.pi * 2)
	base.Position = ANTENNA + Vector3.new(slide, 0.3, 0)
	antennaRig.Position = ANTENNA + Vector3.new(slide, 0.6, 0)
	-- The tail's rig sways and turns, its skin part and legs kept on its
	-- frame. The joints read now were swung with the legs where they were.
	MeasureTail()
	if elapsed - tailPrinted > 2 then
		tailPrinted = elapsed
		local inside = if tailDeepest > 0 then string.format("%.3f", tailDeepest) else "none"
		local spheres = if tailOverlap > 0
			then `joint spheres {string.format("%.3f", tailOverlap)} into a leg`
			else `joint spheres {string.format("%.3f", -tailOverlap)} clear of the legs`
		print(`tail: deepest joint inside a leg {inside}; {spheres} (radius {string.format("%.2f", tail.Radius)})`)
		tailDeepest, tailOverlap = -math.huge, -math.huge
	end
	tailRig.CFrame = CFrame.new(TAIL + Vector3.new(3 * math.sin(elapsed * 2.5), 0, 1.5 * math.sin(elapsed * 0.9)))
		* CFrame.Angles(0, elapsed * 0.5, 0)
	tailPart.CFrame = tailRig.CFrame * partOffset
	for i, leg in tailLegs do
		leg.CFrame = tailRig.CFrame * LEG_OFFSETS[i]
	end
	tailRoot.Position = tailRig.Position
	for _, entry in beads do
		entry.Bead.Position = entry.Bone.TransformedWorldCFrame.Position
	end

	target.Position = ARM + Vector3.new(3.5 * math.cos(elapsed), 3.5 + 1.5 * math.sin(elapsed * 1.3), 3.5 * math.sin(elapsed))
	arm:Solve()
	local reached = (arm:GetTargetError() or math.huge) <= 0.1
	target.Color = if reached then Color3.fromRGB(60, 220, 90) else Color3.fromRGB(230, 60, 60)
	for i, bone in armBones do
		knuckles[i].Position = (bone :: any).TransformedWorldCFrame.Position
	end

	-- Six studs a second along the track, whatever its curvature. The
	-- spline's points are world positions, so its frames are too.
	local distance = (elapsed * 6) % track.Length
	cart.CFrame = track:FrameAt(track:ParameterAtDistance(distance)) * CFrame.new(0, 0.5, 0)

	torus.CFrame = CFrame.new(TORUS) * CFrame.Angles(elapsed * 0.4, elapsed * 0.7, 0)
	for i, point in tracked do
		riders[i].Position = (point :: any).Position + (point :: any).Normal * 0.2
	end
	vertexMarker.Position = torus:GetVertexPosition(0) or vertexMarker.Position
end)

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "LabCamera")
eye:SetAttribute("FieldOfView", 70)
local VIEWS = {
	overview = CFrame.lookAt(Vector3.new(0, 17, 40), Vector3.new(0, 2, -3)),
	tail = CFrame.lookAt(TAIL + Vector3.new(0, 0, 8), TAIL + Vector3.new(0, -2.5, 0)),
}
eye:SetAttribute("CFrame", VIEWS[VIEW] or VIEWS.overview)
