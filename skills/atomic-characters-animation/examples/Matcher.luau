--!strict
-- Motion matching on a bone rig with no character: the script says where it wants to go.

local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

local database = Instance.new("MotionDatabase")
database.Parent = ReplicatedStorage
database:BuildLocomotion()

local rig = Instance.new("SkinnedMeshPart")
rig.Name = "Runner"
rig.RigId = "Humanoid"
rig.Anchored = true
rig.CanCollide = false
rig.Position = Vector3.new(0, 2.5, 0)
rig.Parent = workspace

-- A Bone for each joint the built-in clips are made for. Parents come first.
local joints: { { Name: string, Parent: number, Rest: CFrame } } = database:GetLocomotionRig()
local bones: { Bone } = {}
local places: { CFrame } = {}
for index, joint in joints do
	places[index] = if joint.Parent == 0 then joint.Rest else places[joint.Parent] * joint.Rest
	local bone = Instance.new("Bone")
	bone.Name = joint.Name
	bone.RestCFrame = joint.Rest
	bone.InverseBindCFrame = places[index]:Inverse()
	bone.Parent = if joint.Parent == 0 then rig else bones[joint.Parent]
	bones[index] = bone
end
local list: { Instance } = {}
for _, bone in bones do
	table.insert(list, bone)
end
assert(rig:SetBones(list) ~= false)

local animator = Instance.new("Animator")
animator.Rig = rig
animator.Parent = rig
local matcher = animator:LoadMotionMatcher(database) :: MotionMatcher
matcher.FollowCharacter = false
matcher.DesiredVelocity = Vector3.new(0, 0, -3)
matcher.DesiredFacing = Vector3.new(0, 0, -1)
matcher:Play(0)

local feet = Instance.new("FootLockController")
feet.Parent = rig

print(`{#database:GetClips()} built-in clips, {#joints} joints`)
local ticks = 0
RunService.Heartbeat:Connect(function()
	ticks += 1
	if ticks % 40 == 0 then
		local info = matcher:GetMatchInfo()
		print(`clip {info.Clip} at {info.Time} s, speed {info.Velocity.Magnitude} m/s, {info.Compared} frames compared`)
	end
end)
