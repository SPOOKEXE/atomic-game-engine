--!strict
-- Made by builtin_demos/IceThrone/source/queen/queen_wear.py. Do not edit.
--
-- What she wears of the regalia: frames in the joint's axes, metres at scale 1.

local Wear = {}

Wear.Fixed = {
	{ Asset = "queen/crown", Bone = "Head", Offset = CFrame.new(0, 0.17, 0.002, 1, 0, 0, 0, 0.99255, 0.12187, 0, -0.12187, 0.99255) },
	{ Asset = "queen/earring", Bone = "Head", Offset = CFrame.new(0.0735, 0.057, -0.006) },
	{ Asset = "queen/earring", Bone = "Head", Offset = CFrame.new(-0.0735, 0.057, -0.006) },
	{ Asset = "queen/choker", Bone = "Neck", Offset = CFrame.new(0, 0.025, 0.003, 1, 0, 0, 0, 0.99756, -0.06976, 0, 0.06976, 0.99756) },
	{ Asset = "queen/cuff-left", Bone = "LeftForearmTwist", Offset = CFrame.new(0, -0.02, 0, -0.99107, 0, -0.13332, 0, 1, 0, 0.13332, 0, -0.99107) },
	{ Asset = "queen/cuff-right", Bone = "RightForearmTwist", Offset = CFrame.new(0, -0.02, 0, -0.99107, 0, 0.13332, 0, 1, 0, -0.13332, 0, -0.99107) },
	{ Asset = "queen/pauldron-left", Bone = "LeftShoulder", Offset = CFrame.new(0.12, -0.012, -0.006, 0.9703, 0.24192, 0, -0.24192, 0.9703, 0, 0, 0, 1) },
	{ Asset = "queen/pauldron-right", Bone = "RightShoulder", Offset = CFrame.new(-0.12, -0.012, -0.006, 0.9703, -0.24192, 0, 0.24192, 0.9703, 0, 0, 0, 1) },
	{ Asset = "queen/belt-gem", Bone = "Hips", Offset = CFrame.new(0, 0.095, 0.084, 1, 0, 0, 0, 0.99756, 0.06976, 0, -0.06976, 0.99756) },
}

-- These swing on a thread of `Length`, `Size` times as large as they were made.
Wear.Hanging = {
	{ Asset = "queen/star-charm", Bone = "LeftForearmTwist", Offset = CFrame.new(0.012, -0.07, -0.03), Length = 0.03, Size = 1.55 },
	{ Asset = "queen/star-charm", Bone = "RightForearmTwist", Offset = CFrame.new(-0.012, -0.07, -0.03), Length = 0.03, Size = 1.55 },
	{ Asset = "queen/star-charm", Bone = "LeftLowerArm", Offset = CFrame.new(0.04, -0.11, 0.01), Length = 0.1, Size = 1.35 },
	{ Asset = "queen/star-charm", Bone = "RightLowerArm", Offset = CFrame.new(-0.04, -0.11, 0.01), Length = 0.1, Size = 1.35 },
	{ Asset = "queen/star-charm", Bone = "ShawlLeft3", Offset = CFrame.new(0, -0.02, 0.05), Length = 0.04, Size = 1.5 },
	{ Asset = "queen/star-charm", Bone = "ShawlRight3", Offset = CFrame.new(0, -0.02, 0.05), Length = 0.04, Size = 1.5 },
	{ Asset = "queen/star-charm", Bone = "SwagLeft3", Offset = CFrame.new(0, -0.17, 0), Length = 0.04, Size = 1.4 },
	{ Asset = "queen/star-charm", Bone = "SwagRight3", Offset = CFrame.new(0, -0.17, 0), Length = 0.04, Size = 1.4 },
}

return Wear
