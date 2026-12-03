--!strict
-- SpringBoneController: bone chains that trail, sag and settle after the rig
-- they hang from.
--
--   a ponytail  five bones hanging from a head that bobs and turns; an
--               AngleLimit of 40 degrees keeps each joint from folding back
--   an antenna  eight short bones standing up from a sliding base, stiff
--               enough to stand, loose enough to whip when the base stops
--   a tail      six bones hanging from a swaying rig, and a SkinMesh: an
--               unskinned MeshPart drawing a tube (GeometryService:Tube along
--               the chain's rest) whose vertices carry Joints and Weights to
--               the chain's bones (EditableMesh:SetVertexSkin). The controller
--               dual-quaternion skins the tube onto the swinging chain
--
-- Beads sit on each bone's resolved frame so the bare chains can be seen.
--
-- Run with `client --script examples/scripts/SpringBones.luau`.

local RunService = game:GetService("RunService")

local floor = Instance.new("Part")
floor.Name = "Floor"
floor.Anchored = true
floor.Size = Vector3.new(50, 1, 24)
floor.Position = Vector3.new(0, -0.5, 0)
floor.Color = Color3.fromRGB(100, 104, 112)
floor.Parent = workspace

local function Ball(name: string, size: number, color: Color3): MeshPart
	local part = Instance.new("MeshPart")
	part.Name = name
	part.MeshId = "engine.Sphere"
	part.Anchored = true
	part.CanCollide = false
	part.Size = Vector3.new(size, size, size)
	part.Color = color
	part.Parent = workspace
	return part
end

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
		table.insert(beads, { Bone = bone, Bead = Ball(bone.Name .. "Bead", size, color) })
	end
end

-- The ponytail, from the back of a head.
local head = Ball("Head", 2.4, Color3.fromRGB(230, 190, 160))
local ponyRig, ponyBones = Chain("Pony", Vector3.new(-12, 6, 0), 5, Vector3.new(0, -0.8, 0))
Beads(ponyBones, 0.45, Color3.fromRGB(120, 70, 40))
local ponytail = Instance.new("SpringBoneController")
ponytail.Name = "Ponytail"
ponytail.RootBone = ponyBones[1]
ponytail.Stiffness = 0.05
ponytail.Damping = 0.1
ponytail.AngleLimit = 40
ponytail.Parent = workspace

-- The antenna, standing on a sliding base.
local base = Instance.new("Part")
base.Name = "AntennaBase"
base.Anchored = true
base.CanCollide = false
base.Size = Vector3.new(2, 0.6, 2)
base.Color = Color3.fromRGB(70, 70, 75)
base.Parent = workspace
local antennaRig, antennaBones = Chain("Antenna", Vector3.new(0, 0.6, 0), 8, Vector3.new(0, 0.7, 0))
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
local TAIL_LENGTH = 5
local tailRig, tailBones = Chain("Tail", Vector3.new(12, 7, 0), 6, Vector3.new(0, -1, 0))
tailRig:SetBones(tailBones :: { any })
local partOffset = CFrame.new(0, -TAIL_LENGTH / 2, 0)
for i, bone in tailBones do
	bone.InverseBindCFrame = CFrame.new(0, -(i - 1), 0):Inverse() * partOffset
end
local path = {}
for i = 0, 20 do
	table.insert(path, Vector3.new(0, TAIL_LENGTH / 2 - TAIL_LENGTH * i / 20, 0))
end
local tube = GeometryService:Tube(path, 0.35, 10)
local tailMesh = Instance.new("EditableMesh")
tailMesh.Name = "TailMesh"
GeometryService:ApplyTo(tube, tailMesh)
-- Each vertex t studs down the chain rides bone floor(t), blending into the
-- bone above across the half stud below each joint.
for i, position in tube.Positions do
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
tail.Parent = workspace
Ball("TailRoot", 0.8, Color3.fromRGB(70, 70, 75)).Position = tailRig.Position

local elapsed = 0
RunService.Heartbeat:Connect(function(dt: number)
	elapsed += dt
	-- The head bobs and turns; the ponytail hangs from behind it.
	local headFrame = CFrame.new(-12, 6.5 + 0.8 * math.sin(elapsed * 2.4), 0) * CFrame.Angles(0, 0.9 * math.sin(elapsed * 1.3), 0)
	head.CFrame = headFrame
	ponyRig.CFrame = headFrame * CFrame.new(0, 0, -1.1)
	-- The base slides two seconds, then waits one.
	local phase = elapsed % 3
	local x = 3 * math.sin(math.min(phase / 2, 1) * math.pi * 2)
	base.Position = Vector3.new(x, 0.3, 0)
	antennaRig.Position = Vector3.new(x, 0.6, 0)
	-- The tail's rig sways and turns, its skin part kept on its frame.
	tailRig.CFrame = CFrame.new(12 + 3 * math.sin(elapsed * 2.5), 7, 1.5 * math.sin(elapsed * 0.9))
		* CFrame.Angles(0, elapsed * 0.5, 0)
	tailPart.CFrame = tailRig.CFrame * partOffset
	for _, entry in beads do
		entry.Bead.Position = entry.Bone.TransformedWorldCFrame.Position
	end
end)
