--!strict
-- An IK chain of three bones reaching for a part, solved by hand.

local rig = Instance.new("SkinnedMeshPart")
rig.Name = "Arm"
rig.Anchored = true
rig.CanCollide = false
rig.Position = Vector3.new(0, 1, 0)
rig.Parent = workspace

local bones: { Bone } = {}
local parent: Instance = rig
for index = 1, 3 do
	local bone = Instance.new("Bone")
	bone.Name = `Joint{index}`
	bone.RestCFrame = CFrame.new(0, if index == 1 then 0 else 2, 0)
	bone.Parent = parent
	parent = bone
	bones[index] = bone
end

local target = Instance.new("Part")
target.Anchored = true
target.Size = Vector3.one * 0.5
target.Position = Vector3.new(2, 3, 0)
target.Parent = workspace

local arm = Instance.new("IKHierarchyBoneController")
arm.RootBone = bones[1]
arm.Target = target
arm.Solver = Enum.IKSolver.TwoBone
arm.AutoTick = false
arm.Parent = workspace

task.wait(0.2)
print(`solved: {arm:Solve()}, chain of {#arm:GetChain()}, error {arm:GetTargetError()} m`)
print(`hand now at {bones[3].TransformedWorldCFrame.Position}`)
