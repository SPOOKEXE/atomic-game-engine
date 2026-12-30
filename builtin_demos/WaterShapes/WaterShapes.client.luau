--!strict
-- The views of WaterShapes.luau. `DemoViews`, which the demo hangs under this script, says how they
-- are shown.
local DemoViews = require((script :: any).DemoViews)

-- Where the eye is and what it looks at, in metres. The height of an eye is over the ground under it, or over zero where that is lower.
local VIEWS = {
	{ Name = "All", Eye = Vector3.new(4, 8, 24), Aim = Vector3.new(1, 1.5, 0) },
	{ Name = "Block", Eye = Vector3.new(-9, 2.2, 13), Aim = Vector3.new(-14, 3, 0) },
	{ Name = "In the block", Eye = Vector3.new(-17.5, 2.4, 2), Aim = Vector3.new(-11, 4.4, -1) },
	{ Name = "Ball", Eye = Vector3.new(9, 1.7, 13), Aim = Vector3.new(2, 6.5, -4) },
	{ Name = "In the ball", Eye = Vector3.new(2, 5.5, -2), Aim = Vector3.new(-14, 4, 1) },
	{ Name = "Pool", Eye = Vector3.new(9, 2.6, 12), Aim = Vector3.new(17, -1.2, 2) },
	{ Name = "In the pool", Eye = Vector3.new(14.5, -2.4, 3.5), Aim = Vector3.new(19, -1.4, -2) },
}

local FLIGHT = {
	Vector3.new(30, 6, 24),
	Vector3.new(16, 3, 14),
	Vector3.new(3, 3, 12),
	Vector3.new(-12, 3, 12),
	Vector3.new(-26, 5, 4),
	Vector3.new(-20, 9, -14),
	Vector3.new(2, 11, -16),
	Vector3.new(24, 8, -8),
	Vector3.new(30, 6, 24),
}

DemoViews.Show(script, VIEWS, FLIGHT, 3)
