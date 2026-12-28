--!strict
-- The views and the flight of Island.luau, to look at the island and to measure it.
-- `DemoViews`, which the demo hangs under this script, says how they are shown.
local DemoViews = require((script :: any).DemoViews)

-- Where the eye is and what it looks at, in metres from the world's zero. The height of
-- an eye is over the ground or the sea under it, that of an aim is over the sea.
local VIEWS = {
	{ Name = "Pond", Eye = Vector3.new(3266, 1.7, -18566), Aim = Vector3.new(3294, 384, -18423) },
	{ Name = "Fall", Eye = Vector3.new(3312, 1.7, -18452), Aim = Vector3.new(3296, 392, -18423) },
	{ Name = "Meadow", Eye = Vector3.new(9765, 1.7, -17170), Aim = Vector3.new(9830, 163, -17250) },
	{ Name = "Deep wood", Eye = Vector3.new(9842, 1.7, -17092), Aim = Vector3.new(9950, 157, -17040) },
	{ Name = "River", Eye = Vector3.new(9803, 1.7, -17074), Aim = Vector3.new(9862, 154, -17130) },
	{ Name = "Coast", Eye = Vector3.new(47110, 1.7, -43400), Aim = Vector3.new(47343, 12, -42944) },
	{ Name = "Ridge", Eye = Vector3.new(-10500, 30, 13500), Aim = Vector3.new(-9550, 840, 13850) },
	{ Name = "From above", Eye = Vector3.new(26000, 5200, 46000), Aim = Vector3.new(21000, 3600, 37400) },
	{ Name = "Creek", Eye = Vector3.new(3322, 1.7, -18470), Aim = Vector3.new(3290, 386, -18425) },
}

-- The flight: places it goes over, in the same measure, each reached in the same time.
-- Low along the creek, over the wood, along the mountain and down to the river.
local FLIGHT = {
	Vector3.new(3240, 4, -18640),
	Vector3.new(3290, 12, -18480),
	Vector3.new(3330, 30, -18330),
	Vector3.new(3420, 35, -18050),
	Vector3.new(3640, 45, -17650),
	Vector3.new(4300, 90, -17300),
	Vector3.new(5300, 160, -17000),
	Vector3.new(6500, 200, -16850),
	Vector3.new(7800, 160, -16850),
	Vector3.new(8900, 90, -16950),
	Vector3.new(9600, 40, -17020),
	Vector3.new(9850, 12, -17110),
}
local SECONDS_BETWEEN = 5

DemoViews.Show(script, VIEWS, FLIGHT, SECONDS_BETWEEN)
