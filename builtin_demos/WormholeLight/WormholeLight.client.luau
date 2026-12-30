--!strict
-- The camera of WormholeLight.luau. `DemoTour`, which the demo hangs under this script, says which
-- keys it takes.
local DemoTour = require((script :: any).DemoTour)

local v = Vector3.new

DemoTour.Show(script, {
	{
		Name = "Gallery",
		Seconds = 12,
		Eye = { v(-3, 3.4, 10.6), v(0, 3.8, 9.6), v(3.4, 3.2, 8.6) },
		Aim = { v(0.6, 2.6, -4), v(0, 2.6, -4), v(-0.6, 2.4, -4) },
		FieldOfView = 78,
	},
	{
		Name = "Into the red room",
		Seconds = 6,
		Eye = { v(7.6, 3.4, 3.6), v(5, 3, 2.6) },
		Aim = { v(-10, 2.6, -0.6) },
		FieldOfView = 58,
	},
	{
		Name = "Into the blue room",
		Seconds = 6,
		Eye = { v(-7.6, 3.4, 3.6), v(-5, 3, 2.6) },
		Aim = { v(10, 2.6, -0.6) },
		FieldOfView = 58,
	},
	{
		Name = "Round and round",
		Seconds = 6,
		Eye = { v(3.6, 3.6, -5.4), v(2.6, 3.2, -7) },
		Aim = { v(-0.4, 2.8, -13) },
		FieldOfView = 64,
	},
}, { Name = "Viewer", Walks = true })
