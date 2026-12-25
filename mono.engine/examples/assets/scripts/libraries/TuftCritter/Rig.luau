--!strict
-- Tuft's joints. Every joint rests with its axes along the model's: +X is Tuft's right, +Y up and
-- -Z the way Tuft faces, from an origin on the ground between the feet, in metres.
--
-- The engine's bones are all children of the part, and `Solve` works the tree out here. Two meshes
-- wear one pose, and a pose comes from a pure function, so nothing is gained by an engine tree.

local Rig = {}

export type Joint = { Name: string, Parent: string?, At: Vector3 }

-- `L` is -X and `R` is +X. A parent stands before its children.
local JOINTS: { Joint } = {
	{ Name = "Hips", Parent = nil, At = Vector3.new(0, 0.22, 0) },
	{ Name = "Chest", Parent = "Hips", At = Vector3.new(0, 0.38, 0) },
	{ Name = "Head", Parent = "Chest", At = Vector3.new(0, 0.5, 0) },
	{ Name = "Belly", Parent = "Hips", At = Vector3.new(0, 0.29, -0.1) },
	{ Name = "BrowTuft", Parent = "Head", At = Vector3.new(0, 0.8, -0.06) },
	{ Name = "Jaw", Parent = "Head", At = Vector3.new(0, 0.56, -0.14) },
	{ Name = "Tail1", Parent = "Hips", At = Vector3.new(0, 0.2, 0.17) },
	{ Name = "Tail2", Parent = "Tail1", At = Vector3.new(0, 0.235, 0.31) },
	{ Name = "Tail3", Parent = "Tail2", At = Vector3.new(0, 0.31, 0.43) },
}
for _, side in { "L", "R" } do
	local x = if side == "L" then -1 else 1
	local function Add(name: string, parent: string, along: number, up: number, back: number)
		table.insert(JOINTS, {
			Name = name .. side,
			Parent = if parent == "Head" or parent == "Chest" or parent == "Hips" then parent else parent .. side,
			At = Vector3.new(along * x, up, back),
		})
	end
	Add("Arm", "Chest", 0.17, 0.44, 0)
	Add("Elbow", "Arm", 0.262, 0.345, -0.012)
	Add("Hand", "Elbow", 0.318, 0.262, -0.025)
	Add("Leg", "Hips", 0.095, 0.19, 0)
	Add("Knee", "Leg", 0.104, 0.12, -0.012)
	Add("Foot", "Knee", 0.106, 0.055, 0)
	Add("Ear", "Head", 0.17, 0.725, 0.01)
	Add("EarTip", "Ear", 0.262, 0.735, 0.015)
	Add("Brow", "Head", 0.088, 0.71, -0.17)
	Add("Mouth", "Head", 0.05, 0.552, -0.23)
end
Rig.Joints = JOINTS

-- Palette slots, from zero, and list places, from one.
local slots: { [string]: number } = {}
local parents: { number } = {}
local steps: { CFrame } = {}
for index, joint in JOINTS do
	slots[joint.Name] = index - 1
	local parent = if joint.Parent ~= nil then slots[joint.Parent] + 1 else 0
	parents[index] = parent
	steps[index] = CFrame.new(joint.At - (if parent > 0 then JOINTS[parent].At else Vector3.zero))
end
Rig.Slots = slots

-- The coat sways by bones and not in its shader: the engine's motion pass knows bones alone, and a hair
-- it does not find where it was drawn gets the ground's motion, so its outline breaks into steps.
-- Each joint with long hair has three twins, a third of a round apart. A tip hangs on two of them
-- by weights that make any phase between, with a small weight and so a far way to go.
local LOOSE = { "Hips", "Chest", "Head", "BrowTuft", "Tail1", "Tail2", "Tail3" }
for _, name in { "Arm", "Elbow", "Leg", "Ear", "EarTip" } do
	table.insert(LOOSE, name .. "L")
	table.insert(LOOSE, name .. "R")
end
local TWINS = 3
Rig.TWINS = TWINS
Rig.TWIN_REACH = 16
-- The palette slot of a joint's first twin.
local twins: { [string]: number } = {}
local coatJoints: { { Name: string, At: Vector3 } } = {}
for _, joint in JOINTS do
	table.insert(coatJoints, joint)
end
for _, name in LOOSE do
	twins[name] = #coatJoints
	for twin = 1, TWINS do
		table.insert(coatJoints, { Name = `{name}Sway{twin}`, At = JOINTS[slots[name] + 1].At })
	end
end
Rig.TwinSlots = twins
Rig.CoatJoints = coatJoints

-- Moves the bones of the coat: the joints as they are, and their twins by `sway(phase)`, which is how
-- far a tip of 7 cm of hair goes in the model's space.
function Rig.WearCoat(bones: { Bone }, frames: { CFrame }, sway: (phase: number) -> Vector3)
	for index = 1, #JOINTS do
		bones[index].Transform = frames[index]
	end
	for twin = 0, TWINS - 1 do
		local shift = sway(twin * 2 * math.pi / TWINS) * Rig.TWIN_REACH
		for name, first in twins do
			bones[first + twin + 1].Transform = frames[slots[name] + 1] + shift
		end
	end
end

-- A pose names only the joints it moves. Each is a turn, and for some a shift, in the parent's space.
export type Pose = { [string]: CFrame }

-- Where every joint is in the model's space, in the order of `Joints`.
function Rig.Solve(pose: Pose, into: { CFrame }): { CFrame }
	for index, joint in JOINTS do
		local parent = parents[index]
		local frame = if parent > 0 then into[parent] * steps[index] else steps[index]
		local moved = pose[joint.Name]
		into[index] = if moved ~= nil then frame * moved else frame
	end
	return into
end

-- Puts a bone for every joint under a skinned part and binds them: Tuft's, or the ones given. `Wear`
-- moves them.
function Rig.Bind(part: SkinnedMeshPart, joints: { { Name: string, At: Vector3 } }?): { Bone }
	local bones: { Bone } = {}
	for index, joint in (joints or JOINTS) :: { { Name: string, At: Vector3 } } do
		local bone = Instance.new("Bone")
		bone.Name = joint.Name
		bone.InverseBindCFrame = CFrame.new(-joint.At)
		bone.Transform = CFrame.new(joint.At)
		bone.Parent = part
		bones[index] = bone
	end
	part:SetBones(bones :: { any })
	return bones
end

function Rig.Wear(bones: { Bone }, frames: { CFrame })
	for index, bone in bones do
		bone.Transform = frames[index]
	end
end

return Rig
